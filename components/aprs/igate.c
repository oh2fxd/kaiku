/* 
 * Copyright (C) 2026 Øyvind Hanssen, LA7ECA
 *
 * Arctic Tracker - Igate
 *
 * Arctic Tracker is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This software is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU General Public License for more details: 
 * <https://www.gnu.org/licenses/>.
 * 
 * 
 * interface: 
 *  igate_init()
 *  igate_on()
 *  igate_off()
 *  igate_status()
 * 
 * Packet queue from receiver and from tracker 
 * 
 * Do we want RF transmission? 
 * If so, packet queue to transmitter
 *
 * Config: 
 *   IGATE_ON
 *   IGATE_HOST
 *   IGATE_PORT
 *   IGATE_PASSCODE
 *   IGATE_FILTER 
 * 
 * Add to config (later?):
 *   IGATE_DIGIPATH
 *   IGATE_RF_ON  
 *   IGATE_OBJ_RADIUS 
 */ 

#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <stdatomic.h>
#include "system.h"
#include "defines.h"
#include "config.h"
#include "ui.h"
#include "fbuf.h"
#include "ax25.h"
#include "hdlc.h"
#include "afsk.h"
#include "aprs.h"
#include "radio.h"
#include "heardlist.h"
#include "tracker.h"
#include "igate.h"
#include "networking.h"


#define INET_NAME_LENGTH 64
#define CRED_LENGTH 32
#define FRAME_LEN 256

static void rf2inet(FBUF *);
static void inet2rf(char *);

typedef enum { IGATE_STOPPED, IGATE_WAITING, IGATE_CONNECTING, IGATE_ONLINE } igate_state_t;
static atomic_bool _igate_on;
static atomic_int igate_state = IGATE_STOPPED;
static atomic_uint generation;
#define _igate_run (atomic_load(&igate_state) == IGATE_ONLINE)
static atomic_uint _icount, _rcvd, _tracker_icount;
static mutex_t activation_lock;
static TaskHandle_t main_task;

/* A delayed worker must never write an old frame/login into a newer session.
 * The activation lock orders generation changes with serialized socket writes. */
static bool write_session(char *data, int len, unsigned session)
{
    mutex_lock(activation_lock);
    bool ok = _igate_on && _igate_run && session == atomic_load(&generation) &&
        inet_write(data, len);
    mutex_unlock(activation_lock);
    return ok;
}

static FBQ rxqueue;           /* Frames from radio or tracker */
extern fbq_t* outframes;      /* Frames to be transmitted on radio */


#define TAG "igate"


bool igate_is_on() 
  { return _igate_on; }


uint32_t igate_icount()
  { return _icount; }
  
uint32_t igate_rxcount()
  { return _rcvd; }
  
uint32_t igate_tr_count()
  { return _tracker_icount; }
  
  
/********************************************
 * Radio thread
 * Listen for incoming packets from radio 
 * (or outgoing packets from tracker)
 ********************************************/

static void igate_radio(void* arg)
{
    for (;;) {
        FBUF frame = fbq_get(&rxqueue);
        if (_igate_on && _igate_run && fbuf_length(&frame) >= AX25_HDR_LEN(0)) {
            _rcvd++;
            rf2inet(&frame);
        }   
        fbuf_release(&frame);
    }
}


/*******************************************
 * Own position to APRS-IS
 *
 * Every IGATE.BEACON minutes the iGate uploads its configured static
 * position straight to the APRS-IS connection. Nothing is transmitted on
 * the radio: the frame carries the TCPIP* path, and the radio stays free
 * for receiving. 0 disables it.
 *******************************************/

#define STACK_IGATE_BEACON  3072

static void igate_beacon(void* arg)
{
    (void) arg;
    uint32_t elapsed = 0;
    bool was_online = false;
    for (;;) {
        sleepMs(60000);
        if (!_igate_on) {
            elapsed = 0;
            was_online = false;
            continue;
        }
        uint16_t period = get_u16_param("IGATE.BEACON", DFL_IGATE_BEACON);
        if (period == 0) {
            elapsed = 0;
            was_online = false;
            continue;
        }
        /* Send the first configured position as soon as APRS-IS is online,
         * rather than waiting a full beacon period after boot. */
        if (!_igate_run) {
            was_online = false;
            continue;
        }
        if (!was_online) {
            elapsed = period;
            was_online = true;
        }
        /* Count while the profile is active, not while the socket happens to
         * be up. Resetting on every disconnect meant that a link which drops
         * now and then never completed the full interval, so the station
         * silently stopped advertising its position. The upload still waits
         * for a live connection, and is sent on the next minute it is up. */
        if (elapsed < 1440)
            elapsed++;
        if (!_igate_run || elapsed < period)
            continue;
        elapsed = 0;

        char line[FRAME_LEN];
        unsigned session = atomic_load(&generation);
        int n = igate_beacon_frame(line, sizeof(line) - 3);
        if (n <= 0) {
            ESP_LOGD(TAG, "No position to upload");
            continue;
        }
        line[n] = '\r';
        line[n + 1] = '\n';
        if (write_session(line, n + 2, session))
            ESP_LOGI(TAG, "Own position uploaded to APRS-IS");
    }
}


/***************************************************************************
 * Send the stored position to APRS-IS now (panel menu, iGate profile).
 * Nothing goes on the radio: this is the same frame the periodic beacon
 * would send.
 ***************************************************************************/

bool igate_send_position(void)
{
    unsigned session = atomic_load(&generation);
    if (!_igate_run)
        return false;
    char line[FRAME_LEN];
    int n = igate_beacon_frame(line, sizeof(line) - 3);
    if (n <= 0)
        return false;
    line[n] = '\r';
    line[n + 1] = '\n';
    if (!write_session(line, n + 2, session)) return false;
    ESP_LOGI(TAG, "Own position uploaded to APRS-IS (manual)");
    return true;
}


/*******************************************
 * Igate main thread. 
 *  connect to aprs-is server
 *  listen for incoming data from server.
 *******************************************/

static void igate_main(void* arg)
{
    (void)arg;
    char host[INET_NAME_LENGTH]; 
    char frame[FRAME_LEN];
    for (;;) {
        atomic_store(&igate_state, IGATE_STOPPED);
        while (!_igate_on)
            ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        unsigned session = atomic_load(&generation);
        atomic_store(&igate_state, IGATE_WAITING);
        wifi_enable(true);
        while (_igate_on && session == atomic_load(&generation)) {
            if (!wifi_isConnected()) {
                ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1000));
                continue;
            }
            get_str_param("IGATE.HOST", host, sizeof(host), DFL_IGATE_HOST);
            uint16_t port = get_u16_param("IGATE.PORT", DFL_IGATE_PORT);
            atomic_store(&igate_state, IGATE_CONNECTING);
            if (inet_open(host, port) != 0) {
                atomic_store(&igate_state, IGATE_WAITING);
                ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(10000));
                continue;
            }
            if (!_igate_on || session != atomic_load(&generation)) break;
            inet_read(frame, sizeof(frame));
            char uname[CRED_LENGTH];
            char filter[CRED_LENGTH];
            get_str_param("IGATE.USER", uname, CRED_LENGTH, DFL_IGATE_USER);
            uint16_t pass = get_u16_param("IGATE.PASS", 0);
            get_str_param("IGATE.FILTER", filter, CRED_LENGTH, DFL_IGATE_FILTER);
            mutex_lock(activation_lock);
            if (!_igate_on || session != atomic_load(&generation)) {
                mutex_unlock(activation_lock);
                break;
            }
            igate_login(uname, pass, filter);
            if (inet_isConnected())
                atomic_store(&igate_state, IGATE_ONLINE);
            mutex_unlock(activation_lock);
            while (_igate_on && session == atomic_load(&generation)) {
                int len = inet_read(frame, sizeof(frame));
                if (len == INET_READ_IDLE) continue;
                if (len <= 0) break;
                if (frame[0] != '#')
                    inet2rf(frame);
                else
                    ESP_LOGD(TAG, "%s", frame);
            }
            atomic_store(&igate_state, IGATE_WAITING);
            inet_close();
            if (_igate_on && session == atomic_load(&generation))
                ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(120000));
        }
        atomic_store(&igate_state, IGATE_STOPPED);
        inet_close();
        fbq_clear(&rxqueue);
    }
}


/************************
 *  igate init
 ************************/

void igate_init() {
    fbq_init(&rxqueue, HDLC_DECODER_QUEUE_SIZE);
    activation_lock = mutex_create();
    configASSERT(activation_lock);
    uint8_t subscription = APRS_SUBSCRIBE_RX(&rxqueue);
    configASSERT(subscription != UINT8_MAX);
    BaseType_t created = xTaskCreatePinnedToCore(igate_main, "Igate Main", STACK_IGATE,
        NULL, NORMALPRIO, &main_task, CORE_IGATE);
    configASSERT(created == pdPASS);
    created = xTaskCreatePinnedToCore(igate_radio, "Igate Radio", STACK_IGATE_RADIO,
        NULL, NORMALPRIO, NULL, CORE_IGATE_RADIO);
    configASSERT(created == pdPASS);
    created = xTaskCreatePinnedToCore(igate_beacon, "Igate Beacon", STACK_IGATE_BEACON,
        NULL, NORMALPRIO, NULL, CORE_IGATE);
    configASSERT(created == pdPASS);
    if (GET_BOOL_PARAM("IGATE.on", DFL_IGATE_ON))
        igate_activate(true);
}



/***************************************************************
 * Activate the igate if argument is true
 * Deactivate if false
 ***************************************************************/

void igate_activate(bool m) 
{
    mutex_lock(activation_lock);
    bool tstart = m && !_igate_on;
    bool tstop = !m && _igate_on;
  
    _igate_on = m;
    if (tstart || tstop) atomic_fetch_add(&generation, 1);
    FBQ* mq = (_igate_on? &rxqueue : NULL);
   
    if (tstart) {
      /* Subscribe to RX (and tracker) packets and start treads */
        tracker_setGate(mq);
        hlist_start();
    
        /* Turn on radio and decoder */
#if !defined(ARCTIC4_UHF)
        radio_require();
        afsk_rx_enable();
#endif
    } 
    if (tstop) {
        /* Turn off radio and decoder */
#if !defined(ARCTIC4_UHF)       
        afsk_rx_disable();
        radio_release();
#endif
        /* Close internet connection */
        atomic_store(&igate_state, IGATE_STOPPED);
        tracker_setGate(NULL);       
        _icount = _rcvd = _tracker_icount = 0;
    }
    if (tstart || tstop) xTaskNotifyGive(main_task);
    mutex_unlock(activation_lock);
}




/***************************************************************************
 * Gate frame to internet
 ***************************************************************************/

static void rf2inet(FBUF *frame) 
{
    unsigned session = atomic_load(&generation);
    FBUF newHdr;
    char buf[FRAME_LEN+2];
    char mycall_s[10];
    addr_t from, to, mycall; 
    addr_t digis[7];
    uint8_t ctrl, pid;
    get_str_param("MYCALL", mycall_s, 10, DFL_MYCALL);
    str2addr(&mycall, mycall_s, false);
  
    fbuf_reset(frame);
    uint8_t ndigis =  ax25_decode_header(frame, &from, &to, digis, &ctrl, &pid);
    if (ndigis > 7 || ctrl != FTYPE_UI || pid != PID_NO_L3 ||
        fbuf_length(frame) <= AX25_HDR_LEN(ndigis))
        return;
    fbuf_getChar(frame); // type
    bool own = addrCmp(&mycall, &from); 
  
    /* Honor RF privacy markers in every digipeater address, before allocating
     * a header. These are path elements, not the destination callsign. */
    for (uint8_t i = 0; i < ndigis; i++)
        if (!strncmp(digis[i].callsign, "TCP", 3) ||
            !strcmp(digis[i].callsign, "NOGATE") ||
            !strcmp(digis[i].callsign, "RFONLY"))
            return;

    /* Dont igate it if it is igated earlier */
    if (hlist_duplicate(&from, &to, frame, ndigis)) {
        ESP_LOGD(TAG, "Frame duplicate");
        return;
    }
      
    /* Write header in plain text -> newHdr */
    fbuf_new(&newHdr, SRC_IGATE);
    addr2str(buf, &from);
    fbuf_putstr(&newHdr, buf); 
    fbuf_putstr(&newHdr, ">");
    addr2str(buf, &to);
    fbuf_putstr(&newHdr, buf);
    
    if (ndigis > 0) {
        fbuf_putstr(&newHdr, ",");
        fbuf_putstr(&newHdr, digis2str(buf, ndigis, digis, false)); 
    }
    
    fbuf_putstr(&newHdr, ",qAR,");
    addr2str(buf, &mycall); 
    fbuf_putstr(&newHdr, buf);  
    fbuf_putstr(&newHdr, ":");
  
    /* Replace header in original packet with new header. 
     * Do this non-destructively: Just add rest of existing packet to new header 
     */
    if (!fbuf_connect(&newHdr, frame, AX25_HDR_LEN(ndigis))) {
        fbuf_release(&newHdr);
        return;
    }
  
    /* Send to internet server */
    int len = fbuf_read(&newHdr, FRAME_LEN, buf); 
    buf[len] = '\r';
    buf[len+1] = '\n';
    bool sent = write_session(buf, len+2, session);
    buf[len] = '\0';
    if (!own) beeps(". ");
    ESP_LOGI(TAG, "Frame gated to inet.."); 
    ESP_LOGD(TAG, "%s", buf);
    
    fbuf_release(&newHdr);
    if (sent) {
        if (own) _tracker_icount++; else _icount++;
    }
}



/***************************************************************************
 * Gate frame to radio
 ***************************************************************************/

static void inet2rf(char *frame) {
    (void) frame;
    ESP_LOGD(TAG, "Inet: %s", frame);
    /* Consider adding it to heard list */
    /* TBD */
}



/***********************************************
 * Log in to APRS/IS server. 
 * Assume that connection is established. 
 ***********************************************/

void igate_login(char* user, uint16_t pass, char* filter) 
{
    char buf[128];
    /* aprs.fi renders the "vers" token as the station's Device string, so it
     * carries the profile as well: "Kaiku-EE-OH2FXD 4.7-iGate". */
    int n = snprintf(buf, sizeof(buf), "user %s pass %u vers %s %s-iGate%s%s\r\n",
                     user, pass, FW_VERS, VERSION_SSTRING,
                     strlen(filter) > 1 ? " filter " : "",
                     strlen(filter) > 1 ? filter : "");
    if (n > 0 && n < sizeof(buf))
        inet_write(buf, n);
    else
        ESP_LOGE(TAG, "APRS-IS login exceeds buffer");
}
