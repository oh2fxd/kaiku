/* 
 * Copyright (C) 2026 Øyvind Hanssen, LA7ECA
 *
 * Arctic Tracker - Status screens on the display.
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


#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <stdbool.h>
#include "config.h"
#include "defines.h"
#include "pmu.h"
#include "ax25.h"
#include "gps.h"
#include "ui.h"
#include "gui.h"
#include "networking.h"
#include "system.h"
#include "pmu.h"
#include "tracker.h"
#include "trackstore.h"
#include "tracklogger.h"
#include "radio.h"
#include "aprs.h"
#include "encryption.c"


#define NSCREENS 9

#if DISPLAY_HEIGHT >= 64

#define LINE1  14
#define LINE2  24
#define LINE3  34
#define LINE4  44
#define LINE5  54

/* These are for 128x128 display */
#define LINE6  64
#define LINE7  74
#define LINE8  84
#define LINE9  94
#define LINE10 104
#define LINE11 114

#else
#define LINE1  3
#define LINE2 13
#define LINE3 23
#define LINE4 33
#define LINE5 43

#endif

/* Status screen 1 layout: info above, callsign centred below */
#if DISPLAY_HEIGHT >= 64
#define S1_FREQ  13
#define S1_CALL  24
#define S1_BOT   52
#else
#define S1_FREQ  LINE1
#define S1_CALL  LINE2
#define S1_BOT   LINE5
#endif

static mutex_t display_mutex;

void gui_display_lock_init(void) { display_mutex = mutex_create(); }
void gui_display_lock(void) { if (display_mutex) mutex_lock(display_mutex); }
void gui_display_unlock(void) { if (display_mutex) mutex_unlock(display_mutex); }

static int current = 0;
static char buf[30];

static void status_heading(char* label);
static void status_screen1(void);
static void status_screen2(void);
static void status_screen3(void);
static void status_screen4(void);
static void status_screen5(void);
static void status_screen6(void);
static void status_screen7(void);
static void status_screen8(void);
static void status_screen9(void);


static void showLevel(int line, int level);

/****************************************************************
 * Show current status screen 
 ****************************************************************/

void status_show() {
    gui_display_lock();
    gui_setPause(1000); 
    switch (current) {
        case 0:  status_screen1(); 
                 break;
        case 1:  status_screen2(); 
                 break;       
        case 2:  status_screen3(); 
                 break;        
        case 3:  status_screen4(); 
                 break;    	
        case 4:  status_screen5(); 
                 break;  
        case 5:  status_screen6(); 
                 break;  
        case 6:  status_screen7(); 
                 break;       
        case 7:  status_screen8(); 
                 break;  
        case 8:  status_screen9(); 
                 break;  
    }
    gui_display_unlock();
}


/****************************************************************
 * Cycle to next or previous status screen 
 ****************************************************************/

void status_next() { 
    current = (current + 1) % NSCREENS; 
    status_show();
}

void status_prev() { 
    current = (current - 1); 
    if (current < 0) 
        current = NSCREENS-1;
    status_show();
}


/****************************************************************
 * Display heading. 
 ****************************************************************/

static void status_heading(char* label) {
#if DISPLAY_HEIGHT >= 64
    disp_label(0,0, label);
    disp_flag(28,0, "g", wifi_isConnected() && GET_BOOL_PARAM("IGATE.on", DFL_IGATE_ON)); 
    disp_flag(40,0, "d", GET_BOOL_PARAM("DIGIPEATER.on", DFL_DIGIPEATER_ON));
    disp_flag(52,0, "F", gps_is_fixed());
    disp_flag(64,0, "c", sec_isEncrypted());

    /* Battery state on the right hand side of the heading:
       voltage as text, then the icon. While charging the icon
       shows a bolt instead of the positive terminal, so the
       charge level stays visible. */
    bool charging = batt_charge() || batt_chgComplete() || pmu_isVbusIn();
    int16_t mv = batt_voltage();
    char vb[12];
    if (mv > 0) {
        sprintf(vb, "%1.2fV", (double) mv / 1000.0);
        disp_writeText(104 - disp_textWidth(vb), 1, vb);
    }
    uint16_t batt = batt_percent();
    int lvl;
    if (batt > 100)      lvl = 0;   /* unknown */
    else if (batt > 80)  lvl = 3;
    else if (batt > 55)  lvl = 2;
    else if (batt > 30)  lvl = 1;
    else                 lvl = 0;
    disp_batt(107, 1, lvl, charging);

    disp_hLine(0,10,106);
#else
    disp_label(0,0, label);
    if (batt_charge() || batt_chgComplete() || pmu_isVbusIn()) {
        disp_charge(DISPLAY_WIDTH - 18, 1);
    }
    else {
        uint16_t batt = batt_percent();
        uint8_t bi; 
        if (batt > 80 -5)      bi = 4;
        else if (batt > 60 -5) bi = 3; 
        else if (batt > 40 -5) bi = 2;  
        else if (batt > 20 -5) bi = 1;  // Low
        else bi = 0;
        disp_battery(DISPLAY_WIDTH - 18, 2, bi);
    }
#endif
}



/****************************************************************
 * 1. APRS status
 ****************************************************************/
  
static void status_screen1() {
    char call[10]; 
    char path[70];
    char net[24];
    addr_t digis[7];

    disp_clear();
    status_heading("APRS");

    get_str_param("MYCALL", call, 10, DFL_MYCALL);

    /* 1. Frequency, path right aligned on the same line */
#if defined(ARCTIC4_UHF)
    int32_t f = get_i32_param("FREQ", DFL_FREQ);
    sprintf(buf, "%03ld.%03ld MHz%c", f/1000000, (f/1000)%1000, '\0');
#else
    int32_t f = get_i32_param("TXFREQ", DFL_TXFREQ);
    sprintf(buf, "%03ld.%03ld MHz%c", f/10000, (f/10)%1000, '\0');
#endif
    disp_writeText(0, S1_FREQ, buf);

    get_str_param("DIGIPATH", path, 70, DFL_DIGIPATH);
    uint8_t ndigis = str2digis(digis, path);
    digis2str(path, ndigis, digis, (ndigis>2));
    int px = DISPLAY_WIDTH - disp_textWidth(path);
    int minx = disp_textWidth(buf) + 6;
    disp_writeText(px < minx ? minx : px, S1_FREQ, path);

    /* 2. Callsign, centred, highest font */
    disp_setBoldFont(true);
    disp_setHighFont(true, false);
    int cx = (DISPLAY_WIDTH - disp_textWidth(call)) / 2;
    disp_writeText(cx < 0 ? 0 : cx, S1_CALL, call);
    disp_setHighFont(false, false);
    disp_setBoldFont(false);

    /* 3. Bottom row: network address left, role right */
    if (wifi_isConnected()) {
        wifi_getIpAddr(net);
    }
    else if (wifi_softAp_isEnabled()) {
        char apip[20];
        wifi_getApIp(apip);
        sprintf(net, "AP %s", apip);
    }
    else {
        strcpy(net, "no net");
    }
    disp_writeText(0, S1_BOT, net);

    const char* role = GET_BOOL_PARAM("IGATE.on", DFL_IGATE_ON) ? "iGate" : "Tracker";
    int rx = DISPLAY_WIDTH - disp_textWidth(role);
    int minx2 = disp_textWidth(net) + 6;
    disp_writeText(rx < minx2 ? minx2 : rx, S1_BOT, role);
    
    disp_flush();
}


/****************************************************************
 * 2. Radio monitor
 ****************************************************************/

#if defined(ARCTIC4_UHF)

static void status_screen2() {
    char buf[32];   
    char buf2[10];
    char buf3[16];
    disp_clear();
    status_heading("RXTX");
    
    if (radio_is_on() && loraprs_tx_is_on()) {
        gui_setPause(250); 
        disp_setBoldFont(true);
        disp_setHighFont(true, false);
        sprintf(buf, "Transmitting..");
        disp_writeText(0, LINE2, buf);
        disp_setHighFont(false, false);
        disp_setBoldFont(false);
    }
    else if (radio_is_on()) {
        gui_setPause(500); 
        uint8_t sf = get_byte_param("LORA_SF", DFL_LORA_SF);
        uint8_t cr = get_byte_param("LORA_CR", DFL_LORA_CR);
        uint32_t f = get_i32_param("FREQ", DFL_FREQ);
        
        disp_setBoldFont(true);
        disp_setHighFont(true, false);
        sprintf(buf, "LoRa SF%d/CR%d",sf, cr);
        disp_writeText(0, LINE1, buf);
        disp_setBoldFont(false);
        disp_setHighFont(false, false);
        sprintf(buf, "%03ld.%03ld MHz%c", f/1000000, (f/1000)%1000, '\0');
        disp_writeText(0, LINE3, buf);
        
        loraprs_last_heard(buf2);
        sprintf(buf3, "%s%s", buf2, (loraprs_last_digied() ? " [d]" : ""));
        if (strlen(buf2) > 0) {
            char tbuf[9];
            time2str(tbuf, loraprs_last_time(), true);
            tbuf[5] = '\0';
            sprintf(buf, "%s: %s", tbuf, buf3);
            disp_writeText(0, LINE4, buf);
            sprintf(buf, "  %d dBm, SNR=%d dB", loraprs_last_rssi(), loraprs_last_snr());
            disp_writeText(0, LINE5, buf);
        }
#if DISPLAY_HEIGHT >= 128
        int rs = -(radio_getRssi()>>1) - LORA_LNA_GAIN;
        sprintf(buf, "RSSI: -%3d dBm", rs ); 
        disp_lineDotted(true);
        disp_hLine(0,69,110);
        disp_lineDotted(false);
        disp_writeText(0, LINE7, buf);
        showLevel(LINE8, (256-rssi)/16);
#endif
    }
    else {
        gui_setPause(2000); 
        disp_setBoldFont(true);
        sprintf(buf, "Radio is OFF");
        disp_writeText(0, LINE2, buf);
        disp_setBoldFont(false);
    }
    disp_flush();
}
    
    

#else

static void status_screen2() {
    char buf[32];   
    disp_clear();
    status_heading("RXTX");
    
    if (radio_is_on() && radio_tx_is_on()) {
        gui_setPause(250); 
        disp_setBoldFont(true);
        disp_setHighFont(true, false);
        sprintf(buf, "Transmitting..");
        disp_writeText(0, LINE2, buf);
        disp_setHighFont(false, false);
        disp_setBoldFont(false);
    }
    else if (radio_is_on()) {
        gui_setPause(250); 
        
        int rssi=radio_getRssi();
        int nrssi = (rssi-16) / 8;
        showLevel(LINE1, nrssi);
    
        sprintf(buf, "RSSI: %3d  %s", rssi, (radio_getSquelch() ? "[SQ]" : "")); 
        disp_writeText(0, LINE3, buf);
        int32_t f = get_i32_param("RXFREQ", DFL_RXFREQ);
        sprintf(buf, "RX: %03ld.%03ld MHz%c", f/10000, (f/10)%1000, '\0');
        disp_writeText(0, LINE4, buf);
    }
    else {
        gui_setPause(2000); 
        disp_setBoldFont(true);
        sprintf(buf, "Radio is OFF");
        disp_writeText(0, LINE2, buf);
        disp_setBoldFont(false);
    }
    disp_flush();
}
#endif



static void showLevel(int line, int level) {
    disp_setBoldFont(true);
    disp_setHighFont(true, false);

    if (level > 14)
        level = 14;
    disp_setBoldFont(true);
    disp_setHighFont(true, false);
    int i = 0;
    memset(buf, 0, 24);
    for (i=0; i<level; i++)
        buf[i] = '}'+1;
    disp_writeText(0, line, buf);
        
    disp_setBoldFont(false);
    disp_setHighFont(false, false);
}        
    
    
    
        
/****************************************************************
 * 3. Time
 ****************************************************************/

static void status_screen3() {
    disp_clear();
    status_heading("TIME");
    char buf[24];
    disp_setBoldFont(true);
    disp_setHighFont(true, true); 
    sprintf(buf, "%s", time2str(buf, getTime(), true));   
    disp_writeText(10, LINE2, buf); 
    disp_setHighFont(false, false); 
    sprintf(buf, "%s", date2str(buf, getTime(), true));   
    disp_writeText(10, LINE4, buf); 
    disp_setBoldFont(false);
    disp_flush();
}


/****************************************************************
 * 4. GNSS position status
 ****************************************************************/

static void status_screen4() {
    char buf[24];
    disp_clear();
    status_heading("GNSS");
    if (gps_is_present() && gps_is_fixed()) {
        disp_setBoldFont(true);
        disp_writeText(0, LINE1, pos2str_lat(buf, gps_get_pos()));
        disp_writeText(0, LINE2, pos2str_long(buf, gps_get_pos()));
        disp_setBoldFont(false);
        disp_writeText(0, LINE3, datetime2str(buf, gps_get_time(), false));
       
        if (gps_get_pdop() > -1) {
            sprintf(buf, "pdop: %1.02f", (float) gps_get_pdop());
            disp_writeText(0, LINE4, buf);
        }
    }		     
    else if (gps_is_present()) {
       disp_setBoldFont(true);
       disp_setHighFont(true, false);
       disp_writeText(0, LINE1, "Searching...");
       disp_setBoldFont(false);
       disp_setHighFont(false, false);
    }
    else {
       disp_setBoldFont(true);
       disp_setHighFont(true, false);
       disp_writeText(0, LINE1, "No GNSS!");
       disp_setHighFont(false, false);
       if (gps_is_fixed()) {
          disp_writeText(0, LINE3, pos2str_lat(buf, gps_get_pos()));
          disp_writeText(0, LINE4, pos2str_long(buf, gps_get_pos()));
       }
       disp_setBoldFont(false);
    }
    
    disp_flush();
}



/****************************************************************
 * 5. WIFI status
 ****************************************************************/

static void status_screen5() {
    char buf[24]; 
    
    disp_clear();
    status_heading("WIFI");
    disp_setBoldFont(true);
    disp_writeText(0, LINE1, wifi_getStatus());
    disp_setBoldFont(false);
    disp_writeText(0, LINE2, wifi_getConnectedAp(buf));

    if (wifi_isConnected()) {
        disp_setBoldFont(true);
        disp_setHighFont(true, false); 
        disp_writeText(0, LINE4, wifi_getIpAddr(buf)); 
        disp_setHighFont(false, false); 
        disp_setBoldFont(false);
    }
    else
        disp_writeText(0, LINE4, "-");
    disp_flush();
}


/****************************************************************
 * 6. WIFI softap status
 ****************************************************************/

static void status_screen6() {
    char buf[24]; 
    
    disp_clear();
    status_heading("W-AP");
    disp_setBoldFont(true);
    disp_writeText(0, LINE1, (wifi_isEnabled() && wifi_softAp_isEnabled() ? "Enabled" : "Disabled"));
    disp_setBoldFont(false);
    disp_writeText(0, LINE2, wifi_getApSsid(buf));
    disp_writeText(0, LINE3, wifi_getApIp(buf));   
    
    sprintf(buf, "Clients: %d", wifi_softAp_clients());
    disp_writeText(0, LINE4, buf); 
    disp_flush();
}



/****************************************************************
 * 7. Battery status
 ****************************************************************/

int chg_cnt = 0;

static void status_screen7() {
    char b1[16], b2[16];
    b2[0] = '\0';
    disp_clear();
    status_heading("BATT");
 
    uint16_t batt = batt_status(b1, b2);
    uint8_t bp = batt_percent();
    if (bp==255)
        bp = 0;
    
    sprintf(buf, "%1.02f V  %d %c%c", ((float)batt)/1000, bp, '%', '\0');
    disp_setBoldFont(true);
    disp_writeText(0, LINE1, buf);
    disp_setBoldFont(false);
    disp_writeText(0, LINE2, b1);
    int vbus = pmu_getVbusVoltage();
    
    if (pmu_isVbusIn()) {
        sprintf(buf, "Vbus: %1.02f V", ((float)vbus/1000) );
        disp_writeText(0, LINE3, buf);
    }
    
    disp_setBoldFont(true);
    disp_setHighFont(true, false); 
    
    if (batt_voltage() == 0 ) {
        disp_writeText(0, LINE4, "No battery!");
    }
    else if (batt_charge() ) {
        disp_writeText(0, LINE4, "Charging...");
        chg_cnt = 50;
    }
    else if (batt_chgComplete() && chg_cnt > 0) {
        disp_writeText(0, LINE4, "Charge complete!");
        chg_cnt--; 
    }
    else if (strlen(b2) > 1)
        disp_writeText(0, LINE4, b2);
    
    disp_setHighFont(false, false);
    disp_setBoldFont(false);
    disp_flush();
}


/****************************************************************
 * 8. Firmware status
 ****************************************************************/

static void status_screen8() {
    disp_clear();
    status_heading("SYST");
    
    char buf[16];
    char sno[11];
    get_device_serial(sno, 11);
    sprintf(buf, "%s", sno);
    disp_setBoldFont(true);
    disp_setHighFont(true, false); 
    disp_writeText(0, LINE1, buf); 
    disp_setHighFont(false, false);
    disp_setBoldFont(false);
    
    disp_writeText(0, LINE3, DEVICE_STRING);  
    sprintf(buf, "Firmware %s", VERSION_STRING);
    disp_writeText(0, LINE4, buf);
    disp_writeText(0, LINE5, FW_DATE);   
    disp_flush();
}


/****************************************************************
 * 9. Track log upload status
 ****************************************************************/

static void status_screen9() {
    disp_clear();
    status_heading("TRKL");
    char buf[24];
    
    sprintf(buf, "Reports stored: %d", trackstore_nEntries());
    disp_setBoldFont(true);
    disp_writeText(0, LINE1, (GET_BOOL_PARAM("TRKLOG.on", DFL_TRKLOG_ON) ? "Enabled" : "Disabled"));
    disp_setBoldFont(false);
    disp_writeText(0, LINE2, buf); 
    disp_writeText(0, LINE3, tracklog_status());
    disp_flush();
}


