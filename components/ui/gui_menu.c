/* 
 * Copyright (C) 2026 Øyvind Hanssen, LA7ECA
 *
 * Arctic Tracker - Menu on the display.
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
#include <stdlib.h>
#include <stdbool.h>
#include <string.h>
#include "system.h"
#include "defines.h"
#include "config.h"
#include "igate.h"
#include "ui.h"
#include "gui.h"
#include "ui_event_logic.h"
#include "fbuf.h"
#include "tracker.h"
#include "networking.h"
#include "tracklogger.h"


typedef void (*menucmd_t)(void*);

typedef struct {
  const char     *mc_name;  
  menucmd_t       mc_func;
  void           *mc_arg;
  char           *mc_param;
  bool            mc_dfl;
} MenuCommand;


/* Handler functions (defined below) */
static void mhandle_profile(void*);
static void mhandle_send(void*);
static void mhandle_squelch(void*);
static void mhandle_wifi(void*); 
static void mhandle_fwupgrade(void*); 
static void mhandle_shutdown(void*);
static void mhandle_restart(void*);
static void mhandle_tracklog(void* x);



static const MenuCommand items[] = 
{
    { "Role",         mhandle_profile,   NULL, NULL,             false },
    { "SQ",           mhandle_squelch,   NULL, NULL,             false },
    { "Send pos",     mhandle_send,      NULL, NULL,             false },
    { "Track log",    mhandle_tracklog,  NULL, "TRKLOG.on",      DFL_TRKLOG_ON },
    { "WiFi",         mhandle_wifi,      NULL, "WIFI.on",        DFL_WIFI_ON },
    { "Restart",      mhandle_restart,   NULL, NULL,             false },
    { "FW upgrade",   mhandle_fwupgrade, NULL, NULL,             false },
    { "Shut down",    mhandle_shutdown,  NULL, NULL,             false }
};
static int nitems = 8;
static bool squelch_edit;
static uint8_t squelch_edit_value;

extern void hdl_squelch(uint8_t sq);



/*********************************************************
 * Show a menu with one item highlighted.
 * Each row shows its current state on the right: the active
 * role for the profile item, on/off for the switches.
 *********************************************************/

#define MIN(x,y) (x<y ? x : y)

#if DISPLAY_HEIGHT >= 128
#define MAX_VISIBLE 9
#else
#define MAX_VISIBLE 5
#endif


static uint8_t offset = 0;
static uint8_t selection = 0;
static bool menu_active;

 


static void menu_show(int st, int sel) 
{     
    gui_display_lock();
    disp_clear();
    disp_frame(MAX_VISIBLE*12); 
    disp_box(4, sel*11+4, 97+14, 12, true);
    
    int i;
    const bool igate = (bool) GET_BOOL_PARAM("IGATE.on", DFL_IGATE_ON);
    
    for (i=0; i < MIN(nitems-st, MAX_VISIBLE); i++) {
        const MenuCommand* it = &items[st+i];
        const char* state = "";
        bool on = false;
        
        if (it->mc_func == mhandle_profile)
            state = igate ? "iGate" : "Tracker";
        else if (it->mc_func == mhandle_squelch) {
            static char squelch_state[8];
            uint8_t value = squelch_edit && st+i == offset+sel
                ? squelch_edit_value
                : get_byte_param("TRX_SQUELCH", DFL_TRX_SQUELCH);
            snprintf(squelch_state, sizeof(squelch_state), "%u%s", value,
                     squelch_edit && st+i == offset+sel ? "*" : "");
            state = squelch_state;
        }
        else if (it->mc_param != NULL) {
            on = (bool) GET_BOOL_PARAM(it->mc_param, it->mc_dfl);
            state = on ? "on" : "off";
        }
        
        int ypos = 6+i*11;
        disp_writeText(7, ypos, it->mc_name); 
        if (state[0] != '\0')
            disp_writeText(113 - disp_textWidth(state), ypos, state);
    }
    disp_flush();
    gui_display_unlock();
}



bool menu_is_active()
   { return menu_active; }


   
void menu_activate()
{
    selection = 0;
    offset = 0;
    squelch_edit = false;
    menu_active = true;
    menu_show(offset, selection); 
}


void menu_increment()
{
    if (squelch_edit) {
        squelch_edit_value = ui_squelch_adjust(squelch_edit_value, 1);
        menu_show(offset, selection);
        return;
    }
    if (offset+selection >= nitems-1) {
        menu_end();
        return; 
    }
    if (selection >= MAX_VISIBLE-1)
       offset++;
    else
       selection++;
    menu_show(offset, selection);
}



void menu_decrement()
{
    if (squelch_edit) {
        squelch_edit_value = ui_squelch_adjust(squelch_edit_value, -1);
        menu_show(offset, selection);
        return;
    }
    if (offset+selection == 0) {
        return; 
    }
    if (selection <= 0)
       offset--;
    else
       selection--;
    menu_show(offset, selection);
}



void menu_select()
{
    if (squelch_edit) {
        set_byte_param("TRX_SQUELCH", squelch_edit_value);
        hdl_squelch(squelch_edit_value);
        squelch_edit = false;
        menu_end();
        return;
    }
    if (items[offset+selection].mc_func == mhandle_squelch) {
        mhandle_squelch(NULL);
        return;
    }
    menu_end();
    if (items[offset+selection].mc_func != NULL)
        items[offset+selection].mc_func(items[offset+selection].mc_arg);
}


void menu_end()
{
    squelch_edit = false;
    menu_active = false; 
    status_show();
}



/****************************************************
 * Thread that keeps the status screen current.
 ****************************************************/
 // FIXME Move to ui.c and rename to service Thread
 
bool charging = false;
int gui_pause = 1000;
int paused = 0;
int mcount = 0;
static void gui_thread (void* arg) 
{
    while (true) {
        sleepMs(gui_pause);
        paused += gui_pause; 
        if (paused >= 5000) {
            paused = 0;
            if (msg_is_active() && mcount >= 6)
                { beeps(" -- ..."); mcount = 0; }
            if (batt_charge() && !charging && batt_percent() < 90)
                { beeps(" -.-.  "); blipUp(); }
            if (!batt_charge() && charging && batt_percent() < 90)
                { beeps(" -.-.  "); blipDown(); }
            charging = batt_charge();
            mcount++;
        }
    
        if (!menu_is_active() && !msg_is_active() && !disp_popupActive() && !splash_active())
            status_show();
    }
}


void gui_setPause(int n) {
    gui_pause = n;
}


 
void menu_init()
{
    xTaskCreatePinnedToCore(&gui_thread, "GUI/Menu Thd", 
        STACK_GUI, NULL, NORMALPRIO, NULL, CORE_GUI);
}

 
/* FIXME: use a function instead */
extern bool _popup; 
 


/*************************************************
 * Firmware upgrade
 *************************************************/

static void firmware_popup(const char *title, const char *detail)
{
    _popup = true;
    gui_display_lock();
    disp_clear();
    disp_frame(60);
    disp_setBoldFont(true);
    disp_setHighFont(true, false);
    disp_writeText(10, 10, title);
    if (detail)
        disp_writeText(10, 28, detail);
    disp_setHighFont(false, false);
    disp_setBoldFont(false);
    disp_flush();
    gui_display_unlock();
}

void gui_fwupgrade()
{
    firmware_popup("Firmware", "Upgrade...");
}

void gui_fwsuccess()
{
    firmware_popup("Success!", NULL);
}

void gui_fwcheck_result(bool current)
{
    firmware_popup(current ? "Already" : "OTA failed", current ? "current" : NULL);
    sleepMs(2000);
    _popup = false;
}


/*************************************************
 * Welcome message
 *************************************************/

void gui_welcome() 
{
  gui_display_lock();
  disp_clear();
  bool isigate = GET_BOOL_PARAM("IGATE.on", DFL_IGATE_ON);
  const char* role = isigate ? "iGate" : "Tracker";
  
#if DISPLAY_HEIGHT >= 64
  {
    /* Single centred line: bold font is 7 px per character */
    char line[24];
    sprintf(line, "Kaiku %s", role);
    disp_setBoldFont(true);
    disp_writeText((DISPLAY_WIDTH - (int)strlen(line)*7) / 2, 28, line);
    disp_setBoldFont(false);
  }

#else
  disp_circle(60,16,10);
  disp_line(60,0,60,32);
  disp_line(35,16,84,16);
  disp_setBoldFont(true); 
  disp_writeText(3,5, "Kaiku");
  disp_writeText(74,21, role);
  disp_setBoldFont(false);
#endif
  
#if DISPLAY_HEIGHT >= 128
    disp_lineDotted(true);
    disp_hLine(7,85, 110);
    disp_lineDotted(false);
    disp_writeText(10, 90, "(C) 2026 by LA7ECA");
#endif
  disp_flush();
  gui_display_unlock();
}




/**********************************************************
 * Menu command handlers
 **********************************************************/

static void mhandle_send(void* x) {
    /* The iGate's own position belongs on APRS-IS, never on the radio. Keying
     * the transmitter from here left the PA on when no frame followed, so the
     * manual report now takes exactly the path the periodic beacon takes. */
    if (GET_BOOL_PARAM("IGATE.on", DFL_IGATE_ON)) {
        if (igate_send_position())
            blipUp();
        else
            blipDown();
    }
    else
        tracker_posReport();
}

static void mhandle_squelch(void* x) {
    (void)x;
    squelch_edit_value = get_byte_param("TRX_SQUELCH", DFL_TRX_SQUELCH);
    if (squelch_edit_value > 8)
        squelch_edit_value = 8;
    squelch_edit = true;
    menu_show(offset, selection);
}

/* The role is one setting: enabling one profile disables the other, so the
 * box is always exactly one of the two. hdl_* is the same path the shell
 * command and the web API use. */
static void mhandle_profile(void* x) {
    if (GET_BOOL_PARAM("IGATE.on", DFL_IGATE_ON))
        hdl_tracker(true);
    else
        hdl_igate(true);
}

static void mhandle_tracklog(void* x) {
    bool isOn = GET_BOOL_PARAM("TRKLOG.on", DFL_TRKLOG_ON) && GET_BOOL_PARAM("TRKLOG.POST.on", DFL_TRKLOG_POST_ON) ;
    if (isOn) {
        set_byte_param("TRKLOG.on", 0);    
        set_byte_param("TRKLOG.POST.on", 0);
        tracklog_off();
    }
    else {
        set_byte_param("TRKLOG.on", 1);  
        set_byte_param("TRKLOG.POST.on", 1); 
        tracklog_on();
        tracklog_post_start(); 
    }    
}

static void mhandle_wifi(void* x) {
    bool isOn = GET_BOOL_PARAM("WIFI.on", DFL_WIFI_ON);
    set_byte_param("WIFI.on", !isOn);
    wifi_enable( !isOn ); 
}


static void mhandle_fwupgrade(void* x) {
    bool installed;
    if (firmware_upgrade(&installed) == ESP_OK && installed)
        esp_restart();
}

static void mhandle_restart(void* x) {
    esp_restart();
}
    
static void mhandle_shutdown(void* x) {
    gui_display_lock();
    disp_clear(); 
    disp_flush();
    gui_display_unlock();
    systemShutdown(); 
}
