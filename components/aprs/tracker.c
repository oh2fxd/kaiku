/* 
 * Copyright (C) 2026 Øyvind Hanssen, LA7ECA
 *
 * Arctic Tracker - APRS tracking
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
 */


#include <string.h>
#include <stdio.h>
#include <stdatomic.h>
#include "defines.h"
#include "config.h"
#include "ax25.h"
#include "hdlc.h"
#include "afsk.h"
#include "system.h"
#include "ui.h"
#include "radio.h"
#include "tracker.h"
#include "math.h"
#include "encryption.h"



#define TAG "tracker"

posdata_t prev_pos; 
posdata_t prev_pos_gps;
int16_t course=-1, prev_course=-1, prev_gps_course=-1;

static fbq_t* outframes = NULL;   
static fbq_t* gate = NULL;
static SemaphoreHandle_t tracker_lock;
static bool tracker_enabled;
static _Atomic uint32_t tracker_generation;

static bool maxpause_reached = false;
static uint8_t pause_count = 0;
static bool waited = false;
static uint32_t posreports = 0;

static void activate_tx(void);
static bool should_update(posdata_t*, posdata_t*, posdata_t*);
static uint8_t smartbeacon(uint8_t mindist, float speed, uint8_t minpause);
static bool course_change(uint16_t, uint16_t, uint16_t);

static void report_status(posdata_t*);
static void report_station_position(posdata_t*, bool);
static void report_object_position(posdata_t*, char*, bool);
static void report_objects(bool);

static void send_pos_report(FBUF*, posdata_t*, char, char, bool, bool);
static void send_header(FBUF*, bool);
static void send_timestamp(FBUF* packet, posdata_t* pos);
static void send_timestamp_z(FBUF* packet, posdata_t* pos);
static void send_timestamp_compressed(FBUF* packet, posdata_t* pos);
static void send_latlong_compressed(FBUF*, double, bool);
static void send_csT_compressed(FBUF*, posdata_t*);

void encrypt_packet(FBUF *f);



double fabs(double); 
int abs(int);  
double round(double);
double log(double);
long lround(double);


uint32_t tracker_posReports() 
    { return posreports; }


/***********************************************************
 * Set packet queue to igate
 ***********************************************************/

void tracker_setGate(FBQ* gt)
{
    if (!tracker_lock)
        return;
    xSemaphoreTake(tracker_lock, portMAX_DELAY);
    gate = gt;
    xSemaphoreGive(tracker_lock);
}

/* Avoid blocking a profile change behind a full transmit or iGate queue. */
static void queue_report(FBQ *queue, FBUF packet)
{
    packet.tracker_generation = atomic_load(&tracker_generation);
    if (!fbq_try_put(queue, packet))
        fbuf_release(&packet);
}


  
/***********************************************************
 * Force position report
 ***********************************************************/

/* Hold the lock through packet creation so a profile change can stop
 * new tracker frames before it changes the station identity or position. */
static bool tracker_begin_report(void)
{
    if (!tracker_lock)
        return false;
    xSemaphoreTake(tracker_lock, portMAX_DELAY);
    if (tracker_enabled)
        return true;
    xSemaphoreGive(tracker_lock);
    return false;
}

void tracker_posReport()
{
    if (!tracker_begin_report())
        return;
    if (gps_is_fixed()) {
        report_station_position(&gps_current_pos, false);
        activate_tx();
    }
    xSemaphoreGive(tracker_lock);
}



/***********************************************************************
 * Object buffer - store up to 4 object reports
 * 
 *  - tracker_addObject      - Create a new object on current position
 *  - tracker_clearObjects   - Empty object buffer
 *  - tracker_report_object  - Send object report for given object
 ***********************************************************************/

#define MAX_OBJECTS 4

static posdata_t object_pos[MAX_OBJECTS];
static int8_t nObjects = 0, nextObj = 0;
static void report_object(int8_t, bool);

void tracker_addObject()
{  
    if (!tracker_begin_report())
        return;
    if (!gps_is_fixed()) {
        xSemaphoreGive(tracker_lock);
        return;
    }

    if (nObjects >= MAX_OBJECTS)  
         report_object(nextObj, false); /* Delete existing object */
    else
       nObjects++;
    
    object_pos[nextObj] = gps_current_pos;
    report_object(nextObj, true);
    nextObj = (nextObj + 1) % MAX_OBJECTS;
    activate_tx();
    xSemaphoreGive(tracker_lock);
}


void tracker_clearObjects()
{
    if (!tracker_begin_report())
        return;
    report_objects(false);
    nObjects = 0;
    nextObj = 0;
    activate_tx();
    xSemaphoreGive(tracker_lock);
}



static void report_object(int8_t pos, bool add)
{
    uint8_t i = 0;
    char id[11];
    get_str_param("OBJ.ID", id, 10, DFL_OBJ_ID);
    uint8_t len = strlen( id );
    if (len>=8) 
       len=8; 
    else for (i=len; i<9; i++)
       id[i] = ' ';
    id[len] = 48+pos;   
    id[9] = '\0';  
    report_object_position(&(object_pos[pos]), id, add); 
}



static void report_objects(bool keep)
{
    for (int8_t i=0; i<nObjects; i++) { 
       int8_t pos = nextObj-i-1; 
       if (pos<0) 
          pos = MAX_OBJECTS + pos;
       report_object(pos, keep);
    }
}




static TaskHandle_t trackert = NULL; 

/***************************************************************
 * main thread for tracking
 ***************************************************************/

static void tracker(void* arg)
{
    (void)arg;
    sleepMs(2000);
    uint16_t st_count = get_u16_param("STATUSTIME", DFL_STATUSTIME);
    bool started = false;

    xSemaphoreTake(tracker_lock, portMAX_DELAY);
    if (tracker_enabled) {
        ESP_LOGI(TAG, "Starting tracker task");
#if !defined(ARCTIC4_UHF)
        afsk_rx_enable();
#endif
        gps_on();
        if (!TRACKER_TRX_ONDEMAND)
            radio_require();
        started = true;
    }
    while (tracker_enabled) {
        uint32_t generation = atomic_load(&tracker_generation);
        gps_getstored();
        uint16_t statustime = get_u16_param("STATUSTIME", DFL_STATUSTIME);
        xSemaphoreGive(tracker_lock);

        /* The profile can change while waiting for the GNSS fix. */
        bool waited_for_fix = gps_wait_fix(GPS_TIMEOUT * TRACKER_SLEEP_TIME * TIMER_RESOLUTION);
        xSemaphoreTake(tracker_lock, portMAX_DELAY);
        if (!tracker_enabled || generation != atomic_load(&tracker_generation))
            continue;
        waited = waited_for_fix;

        if (!gps_is_fixed())
            st_count += GPS_TIMEOUT - 1;

        if (++st_count >= statustime) {
            report_status(&gps_current_pos);
            st_count = 0;
            report_objects(true);
            activate_tx();
        }

        if (gps_is_fixed()) {
            if (should_update(&prev_pos_gps, &prev_pos, &gps_current_pos)) {
                if (GET_BOOL_PARAM("REPORT.BEEP.on", DFL_REPORT_BEEP_ON))
                    beep(10);
                report_station_position(&gps_current_pos, false);
                prev_pos = gps_current_pos;
            } else {
                report_station_position(&gps_current_pos, true);
            }

            prev_pos_gps = gps_current_pos;
            activate_tx();
            unsigned sleep_ticks = TRACKER_SLEEP_TIME > GPS_FIX_TIME
                                   ? TRACKER_SLEEP_TIME : GPS_FIX_TIME + 1;
            xSemaphoreGive(tracker_lock);
            /* tracker_off() wakes this delay. */
            ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(sleep_ticks * TIMER_RESOLUTION));
            xSemaphoreTake(tracker_lock, portMAX_DELAY);
        }
    }
    if (started) {
        gps_off();
#if !defined(ARCTIC4_UHF)
        afsk_rx_disable();
#endif
        if (!TRACKER_TRX_ONDEMAND)
            radio_release();
    }
    trackert = NULL;
    xSemaphoreGive(tracker_lock);
    vTaskDelete(NULL);
}


/***************************************************************
 * Init tracker. gps_init should be called first.
 ***************************************************************/
 
void tracker_init(FBQ *q)
{
    xreport_init();
    outframes = q; 
    prev_pos.timestamp=0;
    prev_pos_gps.timestamp=0;
    static StaticSemaphore_t lock_storage;
    tracker_lock = xSemaphoreCreateMutexStatic(&lock_storage);
    if (GET_BOOL_PARAM("TRACKER.on", DFL_TRACKER_ON))
        tracker_on();
}



/*********************************************************
 *  Turn tracking on
 *********************************************************/

void tracker_on()
{
    if (!tracker_lock)
        return;
    xSemaphoreTake(tracker_lock, portMAX_DELAY);
    if (!tracker_enabled) {
        tracker_enabled = true;
        if (trackert == NULL &&
            xTaskCreatePinnedToCore(tracker, "APRS Tracker", STACK_TRACKER, NULL,
                                    NORMALPRIO, &trackert, CORE_TRACKER) != pdPASS) {
            tracker_enabled = false;
            ESP_LOGE(TAG, "Could not start tracker task");
        }
    }
    xSemaphoreGive(tracker_lock);
}

void tracker_off()
{
    if (!tracker_lock)
        return;
    xSemaphoreTake(tracker_lock, portMAX_DELAY);
    tracker_enabled = false;
    atomic_fetch_add(&tracker_generation, 1);
    if (trackert)
        xTaskNotifyGive(trackert);
    xSemaphoreGive(tracker_lock);
}



/* Discard a tracker report queued before the most recent profile change. */
bool tracker_discard_stale_frame(FBUF *frame)
{
    uint8_t tag = fbuf_getTag(frame);
    if (tag != SRC_TRACKER && tag != SRC_TRACKER_ALT)
        return false;
    if (GET_BOOL_PARAM("TRACKER.on", DFL_TRACKER_ON) &&
        frame->tracker_generation == atomic_load(&tracker_generation))
        return false;
    fbuf_release(frame);
    return true;
}

/*********************************************************************
 * Activate transmitter - 
 *  If outgoing packets waiting, turn on transmitter, send packets 
 *  and turn off
 *********************************************************************/

static void activate_tx()
{
#if !defined(ARCTIC4_UHF)
      if (hdlc_enc_packets_waiting()) {
         radio_require(); 
         sleepMs(100);
         radio_release();
      }
#endif
}



/*********************************************************************
 * SMART BEACONING: 
 * This function should return true if we have moved longer
 * than a certain threshold, changed direction more than a 
 * certain amount or at least a certain time has elapsed since
 * the previous update. 
 *********************************************************************/

static bool should_update(posdata_t* prev_gps, posdata_t* prev, posdata_t* current)
{
    uint16_t turn_limit = get_u16_param ("TURNLIMIT", DFL_TURNLIMIT);
    uint8_t  minpause   = get_byte_param("MINPAUSE",  DFL_MINPAUSE);
    uint16_t maxpause   = get_u16_param("MAXPAUSE",  DFL_MAXPAUSE);
    uint8_t  mindist    = get_byte_param("MINDIST",   DFL_MINDIST);
    
    uint32_t dist       = (prev->timestamp==0) ? 0 : gps_distance(prev, current);
    uint16_t tdist      = (current->timestamp < prev->timestamp)
                             ? current->timestamp
                             : (current->timestamp - prev->timestamp);
       
    float est_speed  = (tdist==0) ? 0 : ((float) dist / (float) tdist);
     /* Note that est_speed is in m/s while
      * the speed field in  posdata_t is in knots
      */
        
    maxpause_reached = ( ++pause_count * TRACKER_SLEEP_TIME >= maxpause);
    
    /* Send report if bearing has changed more than a certain threshold. 
     *
     * Check for both slow changes and quick changes. In the case of quick
     * changes we may add the previous gps position to the transmission. 
     * We may need to calculate the bearing if speed is too low.
     */
    prev_gps_course = course;
    course = (current->speed > 1 ? current->course 
                                 : gps_bearing(prev_gps, current));

    if ( est_speed > 0.8 && course >= 0 && prev_course >= 0 && 
          course_change(course, prev_course, turn_limit))
    {
        /* 
         * If previous gps-pos hasn't been reported already and most of the course change
         * has happened the last period, we may add it to the transmission 
	     */
        if ( GET_BOOL_PARAM("EXTRATURN.on", DFL_EXTRATURN_ON) &&
                prev_gps->timestamp != prev->timestamp && course >= 0 && 
                prev_gps_course >= 0 &&
                course_change(course, prev_gps_course, turn_limit*0.5)
            )
            xreport_queue(*prev_gps, 1);
	 
        prev_course = course;
        pause_count = 0;
        return true;
    }
    if ( maxpause_reached || waited
                
        /* Send report when starting or stopping */             
         || ( pause_count * TRACKER_SLEEP_TIME >= minpause &&
             (( current->speed < 3/KNOTS2KMH && prev->speed > 15/KNOTS2KMH ) ||
              ( prev->speed < 3/KNOTS2KMH && current->speed > 15/KNOTS2KMH )))

        /* Distance threshold on low speeds */
         || ( pause_count * TRACKER_SLEEP_TIME >= minpause && est_speed <= 1 && dist >= mindist )
         
        /* Time period based on average speed */
         || ( est_speed>0 && pause_count >= smartbeacon(mindist, est_speed, minpause ))
        )
       
    {
       pause_count = 0;
       prev_course = course;
       return true;
    }
    return false;
}




static uint8_t smartbeacon(uint8_t mindist, float speed, uint8_t minpause) {
    float k = 0.5;
    if (minpause > 30)
        k = 0.3;
    
    float x = mindist - log10f(speed*k) * (mindist-32); 
    if (speed < 4)
        x -= (5-speed)*4;
    if (x < minpause)
        x = minpause;
    return (uint8_t) (x / TRACKER_SLEEP_TIME);
}




static bool course_change(uint16_t crs, uint16_t prev, uint16_t limit)
{
     return ( (abs(crs - prev) > limit) &&
         min (abs((crs-360) - prev), abs(crs - (prev-360))) > limit);
}



/**********************************************************************
 * APRS status report. 
 *  What should we put into this report? Currently, I would 
 *  try the battery voltage and a static text. 
 **********************************************************************/

static void report_status(posdata_t* pos)
{
    FBUF packet;   
    fbuf_new(&packet, SRC_TRACKER);
    ESP_LOGI(TAG, "Report status");
    
    /* Create packet header */
    send_header(&packet, false);
    
    /* status report packet type and timestamp.
     *
     * The status goes out even when there is no position fix (that is what
     * keeps the station visible while it searches), but pos->timestamp is
     * only set from a valid RMC fix. Without one it is zero, which formats
     * as 010000z (1970-01-01) even though the system clock may be perfectly
     * good from GNSS time or SNTP. Fall back to the system clock. */
    fbuf_putChar(&packet, '>');
    posdata_t stamped = *pos;
    if (stamped.timestamp == 0)
        stamped.timestamp = getTime();
    send_timestamp_z(&packet, &stamped);

    /* 
     * Get battery voltage - This should perhaps not be here but in status message or
     * telemetry message instead. 
     */
    char vbatt[16];
    sprintf(vbatt, "%.1f (%2d%%)%c", ((double) batt_voltage()/1000 ), batt_percent(), '\0');

    
    /* Send firmware version and battery voltage in status report */
    fbuf_putstr(&packet, "FW=" FW_IDENT " ");
    fbuf_putstr(&packet, VERSION_STRING);
    fbuf_putstr(&packet, " / VBATT="); 
    fbuf_putstr(&packet, vbatt);
   
    if ( GET_BOOL_PARAM("CRYPTO.on", DFL_CRYPTO_ON))
        encrypt_packet(&packet);
   
    /* Send packet */
    queue_report(outframes, packet);
}



/**********************************************************************
 * Report position by sending an APRS packet
 **********************************************************************/

#define ASCII_BASE 33
#define log108(x) (log((x))/0.076961) 
#define log1002(x) (log((x))/0.001998)

extern uint16_t course_count; 
extern fbq_t *mqueue;

static void report_station_position(posdata_t* pos, bool no_tx)
{
    ESP_LOGI(TAG, "Report position %s", (no_tx ? ": no_tx" : ""));
    char sym[3];
    get_str_param("SYMBOL", sym, 3, DFL_SYMBOL);

    static uint8_t ccount;
    FBUF packet;    
    char comment[40];
    fbuf_new(&packet, SRC_TRACKER); 
          
    /* Create packet header */
    send_header(&packet, no_tx);    
    
    /* APRS Position report body
     * with Timestamp if the parameter is set 
     */
    uint8_t tstamp = GET_BOOL_PARAM("TIMESTAMP.on", DFL_TIMESTAMP_ON);
    fbuf_putChar(&packet, (tstamp ? '/' : '!')); 
    if (tstamp)
       send_timestamp(&packet, pos);
    send_pos_report(&packet, pos, sym[1], sym[0], 
       (GET_BOOL_PARAM("COMPRESS.on", DFL_COMPRESS_ON)), false ); 
       
    /* 
     * Add extra reports from buffer 
     */
    if (!no_tx) 
        xreport_send(&packet, pos);
       
    /* Re-send report in later transmissions */
    uint8_t repeat = get_byte_param("REPEAT", DFL_REPEAT); 
    if (!no_tx && repeat > 0) {
        xreport_queue(*pos, 1);
        if (repeat>1)
            xreport_queue(*pos, 3);
        if (repeat>2)
            xreport_queue(*pos, 6);
    }

    /* Comment */
    if (ccount-- == 0) 
    {
       get_str_param("REP.COMMENT", comment, 40, DFL_REP_COMMENT);
       if (*comment != '\0') {
          fbuf_putChar (&packet, ' ');     /* Or should it be a slash ??*/
          fbuf_putstr (&packet, comment);
       }
       ccount = COMMENT_PERIOD; 
    }
    
    /* Send packet.
     *   send it on radio if no_tx flag is set
     *   put it on igate-queue (if igate is active)
     */
    uint8_t igtrack = GET_BOOL_PARAM("IGATE.TRACK.on", DFL_IGATE_TRACK_ON); 
   
    /* Encrypt packet */ 
    if ( (igtrack || !no_tx) && GET_BOOL_PARAM("CRYPTO.on", DFL_CRYPTO_ON))
        encrypt_packet(&packet);
    
    
    if (!no_tx) 
       /* Transmit it on radio */
       queue_report(outframes, fbuf_newRef(&packet, SRC_TRACKER));

#if defined(ARCTIC4_UHF)  
    if (!no_tx && GET_BOOL_PARAM("DIGIPEATER.on", DFL_DIGIPEATER_ON) 
               && GET_BOOL_PARAM("LORA_ALT.on", DFL_LORA_ALT_ON))
       /* If digipeating on alternative SF, send it there too */
       queue_report(outframes, fbuf_newRef(&packet, SRC_TRACKER_ALT));
#endif
       
    if (!no_tx && gate != NULL && igtrack) 
       /* Also send it through igate if igtrack is on */
       queue_report(gate, packet);
    
    else {
       fbuf_release(&packet);
    }
    if (!no_tx)
        posreports++;
}


/**********************************************************************
 * Report object position by sending an APRS packet
 **********************************************************************/

static void report_object_position(posdata_t* pos, char* id, bool add)
{
    char osym[3];
    FBUF packet; 
    fbuf_new(&packet, SRC_TRACKER);
    
    /* Create packet header */
    send_header(&packet, false);   
    
    /* And report body */
    fbuf_putChar(&packet, ';');
    fbuf_putstr(&packet, id);     /* NOTE: LENGTH OF ID MUST BE EXCACTLY 9 CHARACTERS */ 
    fbuf_putChar(&packet, (add ? '*' : '_')); 
    send_timestamp(&packet, pos);
    get_str_param("OBJ.SYMBOL", osym, 2, DFL_OBJ_SYMBOL); 
    send_pos_report(&packet, pos, osym[1], osym[0],
        (GET_BOOL_PARAM("COMPRESS.on", DFL_COMPRESS_ON)), true);
    
    /* Comment field may be added later */

    if ( GET_BOOL_PARAM("CRYPTO.on", DFL_CRYPTO_ON))
        encrypt_packet(&packet);
    
    /* Send packet */
    queue_report(outframes, packet);
}



/**********************************************************************
 * Generate an AX.25 header from stored station parameters
 **********************************************************************/

static void send_header(FBUF* packet, bool no_tx)
{
    addr_t from, to; 
    char call[10];
    
    get_str_param("MYCALL", call, 10, DFL_MYCALL); 
    str2addr(&from, call, false); 
    get_str_param("DEST", call, 10, DFL_DEST);
    str2addr(&to, call, false); 

    addr_t digis[7];
    uint8_t ndigis = 0;
    if (no_tx) {
        ndigis = 1;
        str2addr(&digis[0], "TCPIP", false);
    }
    else {
        /* Convert digi path to AX.25 addr list */
        char dpath[50]; 
        get_str_param("DIGIPATH", dpath, 50, DFL_DIGIPATH); 
        ndigis = str2digis(digis, dpath); 
    }
    ax25_encode_header(packet, &from, &to, digis, ndigis, FTYPE_UI, PID_NO_L3);
}



/**********************************************************************
 * Generate a position report packet (into a fbuf)
 **********************************************************************/

static void send_pos_report(FBUF* packet, posdata_t* pos, 
                            char sym, char symtab, bool compress, bool simple)
{   
    char pbuf[18];
    if (compress)
    {  
       fbuf_putChar(packet, symtab);
       send_latlong_compressed(packet, pos->latitude, false);
       send_latlong_compressed(packet, pos->longitude, true);
       fbuf_putChar(packet, sym);
       send_csT_compressed(packet, pos);
    }
    else
    {
       /* Format latitude and longitude values, etc. */
       char lat_sn = (pos->latitude < 0 ? 'S' : 'N');
       char long_we = (pos->longitude < 0 ? 'W' : 'E');
       float latf = fabs(pos->latitude);
       float longf = fabs(pos->longitude);
      
       sprintf(pbuf, "%02d%05.2f%c%c", (int)latf, (latf - (int)latf) * 60, lat_sn, '\0');
       fbuf_putstr (packet, pbuf);

       fbuf_putChar(packet, symtab);
       
       sprintf(pbuf, "%03d%05.2f%c%c", (int)longf, (longf - (int)longf) * 60, long_we, '\0');
       fbuf_putstr (packet, pbuf);
       fbuf_putChar(packet, sym); 
       
       if (simple)
          return;
          
       sprintf(pbuf, "%03u/%03.0f%c", pos->course, pos->speed, '\0');
       fbuf_putstr (packet, pbuf); 

       /* Altitude */
       if (pos->altitude >= 0 && GET_BOOL_PARAM("ALTITUDE.on", DFL_ALTITUDE_ON)) {
           uint16_t altd = (uint16_t) round(pos->altitude * FEET2M);
           sprintf(pbuf,"/A=%06u%c", altd, '\0');
           fbuf_putstr(packet, pbuf);
       }
    }  
}



/**********************************************************************
 * Build the iGate's own position report for APRS-IS.
 *
 * Unlike report_station_position() this never goes to the radio: the
 * header is built with the TCPIP* path (send_header(packet, true)) and the
 * caller writes the line straight to the APRS-IS connection. Used by the
 * iGate when IGATE.BEACON minutes have passed, so the station has a
 * location on the map without transmitting anything on RF.
 **********************************************************************/

int igate_beacon_frame(char* buf, size_t bufsize)
{
    posdata_t* pos = gps_get_pos();
    if (pos == NULL || (pos->latitude == 0 && pos->longitude == 0))
        return 0;

    char sym[3];
    get_str_param("SYMBOL", sym, 3, DFL_SYMBOL);

    FBUF packet;
    fbuf_new(&packet, SRC_TRACKER);
    send_header(&packet, true);              /* path: TCPIP* */
    fbuf_putChar(&packet, '!');
    send_pos_report(&packet, pos, sym[1], sym[0],
                    GET_BOOL_PARAM("COMPRESS.on", DFL_COMPRESS_ON), false);

    char comment[40];
    get_str_param("REP.COMMENT", comment, 40, DFL_REP_COMMENT);
    if (*comment != '\0') {
        fbuf_putChar(&packet, ' ');
        fbuf_putstr(&packet, comment);
    }

    int n = ax25_frame2str(buf, bufsize, &packet);
    fbuf_release(&packet);
    return (n > 0 && (size_t)n < bufsize) ? n : 0;
}



/**********************************************************************
 * Add an EXTRA position report to a packet
 **********************************************************************/

void send_extra_report(FBUF* packet, posdata_t* pos, char sym, char symtab)
{
   send_timestamp_compressed(packet, pos);
   send_pos_report(packet, pos, sym, symtab, true, true);
}


 
/**********************************************************************
 * Compress a latlong position and put it into a fbuf
 **********************************************************************/

static void send_latlong_compressed(FBUF* packet, double pos, bool is_longitude)
{
    uint32_t v = (is_longitude ? 190463 *(180+pos) : 380926 *(90-pos)); // FIXME
    fbuf_putChar(packet, (char) (lround(v / 753571) + ASCII_BASE));
    v %= 753571;
    fbuf_putChar(packet, (char) (lround(v / 8281) + ASCII_BASE));
    v %= 8281;
    fbuf_putChar(packet, (char) (lround(v / 91) + ASCII_BASE));
    v %= 91;
    fbuf_putChar(packet, (char) (lround(v) + ASCII_BASE));   
}



/**********************************************************************
 * Compress course/speed of altitude and put it into a fbuf
 **********************************************************************/

static void send_csT_compressed(FBUF* packet, posdata_t* pos)
/* FIXME: Special case where there is no course/speed ? */
{
    if (pos->altitude >= 0 && GET_BOOL_PARAM("ALTITUDE.on", DFL_ALTITUDE_ON)) {
       /* Send altitude */
       uint32_t alt =  (uint32_t) log1002((double)pos->altitude * FEET2M);
       fbuf_putChar(packet, (char) (lround(alt / 91) + ASCII_BASE));
       alt %= 91;
       fbuf_putChar(packet, (char) (lround(alt) + ASCII_BASE));
       fbuf_putChar(packet, 0x10 + ASCII_BASE);
    }
    else {
       /* Send course/speed (default) */
       fbuf_putChar(packet, pos->course / 4 + ASCII_BASE);
       fbuf_putChar(packet, (char) log108((double) pos->speed+1) + ASCII_BASE); 
       fbuf_putChar(packet, 0x18 + ASCII_BASE);
    }
}



static void send_timestamp(FBUF* packet, posdata_t* pos)
{
    char ts[12];
    sprintf(ts, "%02u%02u%02u%c%c", 
       (uint8_t) ((pos->timestamp / 3600) % 24), 
       (uint8_t) ((pos->timestamp / 60) % 60), 
       (uint8_t) (pos->timestamp % 60), 'h', '\0' );
    fbuf_putstr(packet, ts);   
}


static void send_timestamp_z(FBUF* packet, posdata_t* pos)
{
    char ts[13];
    struct tm t;
    gmtime_r(&pos->timestamp, &t);
    sprintf(ts, "%02u%02u%02uz%c",
       (uint8_t) t.tm_mday,
       (uint8_t) t.tm_hour,
       (uint8_t) t.tm_min, '\0' );
    fbuf_putstr(packet, ts);   
}


static void send_timestamp_compressed(FBUF* packet, posdata_t* pos)
{
    char  ts[5];
    sprintf(ts, "%c%c%c%c",
       (char) ('0' + ((pos->timestamp / 3600) % 24)), 
       (char) ('0' + ((pos->timestamp / 60) % 60)), 
       (char) ('0' + (pos->timestamp % 60)), '\0' );
    fbuf_putstr(packet, ts);
}


/******************************************************************************
 * Encrypt packet
 * FIXME: Move to another file?
 ******************************************************************************/


void encrypt_packet(FBUF *f) { 
    fbuf_reset(f);
    
    /* Need info from header */
    addr_t from, to; 
    addr_t digis[7];
    uint8_t ctrl, pid;
    uint8_t ndigis = ax25_decode_header(f, &from, &to, digis, &ctrl, &pid);
    if (ndigis > 7) return;
    uint8_t hdrlen = AX25_HDR_LEN(ndigis);
    
    /* Read and encrypt packet content (excluding header) */
    char buf[257];
    char res[257];
    char src[10]; 
    
    addr2str(src, &from);
    fbuf_rseek(f, hdrlen); 
    buf[0]=':';
    int i=1;
    while(!fbuf_eof(f) && i <= 256)
        buf[i++]=fbuf_getChar(f);
    int dlen = i;
    size_t rlen = sec_encryptB91(res, 256, buf, (size_t) dlen, src);
    res[rlen]='\0';
    
    /* Create new version of packet */
    uint8_t tag = fbuf_getTag(f);
    addr_t xdest; 
    
    fbuf_release(f);
    fbuf_new(f, tag);
    str2addr(&xdest, "APPSE1", false);
    ax25_encode_header(f, &from, &xdest, digis, ndigis, ctrl, pid);
    fbuf_write(f, "{{:", 3);
    fbuf_write(f, res, rlen);
}
