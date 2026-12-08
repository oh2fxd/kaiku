/*
 * Copyright (C) 2026 Øyvind Hanssen, LA7ECA
 *
 * Arctic Tracker - TX/RX splash screens and received-packet history.
 *
 * A frame that goes out or comes in briefly takes over the display as a
 * framed panel with a tag, a rule and one or two lines of detail:
 *   TX  - the TX tag with waves leaving it, the destination and the start of
 *         the payload going out.
 *   RX  - the RX tag, the station's callsign, how far away and in which
 *         direction (16-point compass name) it is, and the signal level.
 *
 * The same RX subscriber keeps a small ring buffer of the most recent
 * frames, which the web UI shows as "RX history" (/api/rx).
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

#include "defines.h"

#include <stdio.h>
#include <string.h>
#include <ctype.h>
#include <math.h>
#include <esp_timer.h>
#include "system.h"
#include "config.h"
#include "hdlc.h"
#include "ax25.h"
#include "fbuf.h"
#include "fifo.h"
#include "ui.h"
#include "gui.h"
#include "radio.h"
#include "aprs.h"
#include "gps.h"
#include "aprs_pos.h"
#include "stations.h"

#define TAG "splash"

#define SPLASH_TX_MS    1800    /* a frame takes about this long on air */
#define SPLASH_RX_MS    5000    /* twice the TX window */

/* Stack for the RX subscriber: string formatting, APRS position parsing
 * and one I2C frame. */
#define STACK_SPLASH    4096

#define DEG2RAD(x)      ((x) * 3.14159265 / 180.0)
#define RAD2DEG         (180.0 / 3.14159265)

/* ------------------------------------------------------------------ */
/* Received-packet history                                            */
/* ------------------------------------------------------------------ */

static rx_rec_t hist[RX_HIST_MAX];
static int hist_next = 0;       /* where the next record goes */
static int hist_count = 0;
static mutex_t hist_mutex;

static void hist_add(const char* frame, int rssi)
{
    mutex_lock(hist_mutex);
    rx_rec_t* r = &hist[hist_next];
    r->t = getTime();
    r->rssi = rssi;
    strncpy(r->frame, frame, sizeof(r->frame) - 1);
    r->frame[sizeof(r->frame) - 1] = '\0';
    hist_next = (hist_next + 1) % RX_HIST_MAX;
    if (hist_count < RX_HIST_MAX)
        hist_count++;
    mutex_unlock(hist_mutex);
}


/*
 * Copy stored frames, newest first. Returns how many records were
 * written (0..max). Used by the REST API.
 */
int rxhist_get(rx_rec_t* out, int max)
{
    if (!hist_mutex)
        return 0;
    int n = 0;
    mutex_lock(hist_mutex);
    for (int i = 1; i <= hist_count && n < max; i++)
        out[n++] = hist[(hist_next - i + RX_HIST_MAX) % RX_HIST_MAX];
    mutex_unlock(hist_mutex);
    return n;
}


/* Great-circle distance in metres between two points. */
static uint32_t distance_m(double lat1, double lon1, double lat2, double lon2)
{
    double dlat = DEG2RAD(lat2 - lat1);
    double dlon = DEG2RAD(lon2 - lon1);
    double a = sin(dlat / 2) * sin(dlat / 2) +
               cos(DEG2RAD(lat1)) * cos(DEG2RAD(lat2)) *
               sin(dlon / 2) * sin(dlon / 2);
    return (uint32_t)(6371000.0 * 2 * atan2(sqrt(a), sqrt(1 - a)));
}


/* Initial bearing from point 1 to point 2, degrees true. */
static int bearing_deg(double lat1, double lon1, double lat2, double lon2)
{
    double dlon = DEG2RAD(lon2 - lon1);
    double y = sin(dlon) * cos(DEG2RAD(lat2));
    double x = cos(DEG2RAD(lat1)) * sin(DEG2RAD(lat2)) -
               sin(DEG2RAD(lat1)) * cos(DEG2RAD(lat2)) * cos(dlon);
    int b = (int)lround(atan2(y, x) * RAD2DEG);
    return (b + 360) % 360;
}


/* ------------------------------------------------------------------ */
/* Splash screen                                                      */
/* ------------------------------------------------------------------ */

static volatile int64_t splash_until = 0;
static mutex_t draw_mutex;
static volatile bool was_asleep = false;


/*
 * True while a splash is on the screen. The GUI thread checks this
 * before painting the rotating status screens, so the splash is not
 * overwritten before anyone has seen it. Clears itself on expiry.
 */
bool splash_active(void)
{
    if (splash_until == 0)
        return false;
    if (esp_timer_get_time() < splash_until)
        return true;
    splash_until = 0;
    if (was_asleep) {
        /* The panel was off before the packet came in - do not leave it lit. */
        was_asleep = false;
        disp_sleepmode(true);
    }
    return false;
}


/* Copy up to n characters, stopping at NUL or at any character in stops. */
static const char* copy_to(char* dst, const char* src, int n, const char* stops)
{
    int i = 0;
    while (*src && i < n && strchr(stops, *src) == NULL)
        dst[i++] = *src++;
    dst[i] = '\0';
    return src;
}




/* 16-point compass name for a bearing in degrees true. */
static const char* bearing_name(int brg)
{
    static const char* name[16] = {
        "N", "NNE", "NE", "ENE", "E", "ESE", "SE", "SSE",
        "S", "SSW", "SW", "WSW", "W", "WNW", "NW", "NNW"
    };
    if (brg < 0)
        brg += 360;
    return name[((int)((brg + 11.25) / 22.5)) & 15];
}


/* Text centred on the display, in the font selected by the flags. */
static void draw_centered(int y, const char* s, bool high, bool bold)
{
    disp_setBoldFont(bold);
    disp_setHighFont(high, false);
    disp_writeText((DISPLAY_WIDTH - disp_textWidth(s)) / 2, y, s);
    disp_setHighFont(false, false);
    disp_setBoldFont(false);
}


/* Text right-aligned to x_edge, in the font selected by the flags. */
static void draw_right(int x_edge, int y, const char* s, bool high, bool bold)
{
    disp_setBoldFont(bold);
    disp_setHighFont(high, false);
    disp_writeText(x_edge - disp_textWidth(s), y, s);
    disp_setHighFont(false, false);
    disp_setBoldFont(false);
}


/* Centred text, clipped to maxw pixels so a long payload cannot run off. */
static void draw_centered_fit(int y, const char* s, bool high, bool bold, int maxw)
{
    char buf[40];
    size_t n = strnlen(s, sizeof(buf) - 1);
    memcpy(buf, s, n);
    buf[n] = '\0';
    disp_setBoldFont(bold);
    disp_setHighFont(high, false);
    while (n > 0 && disp_textWidth(buf) > maxw)
        buf[--n] = '\0';
    disp_writeText((DISPLAY_WIDTH - disp_textWidth(buf)) / 2, y, buf);
    disp_setHighFont(false, false);
    disp_setBoldFont(false);
}


static void split_tnc2(const char* tnc2, char* src, int srcsz,
                       char* info, int infosz);


/* Take the display over for one of the two splash windows. */
static void splash_begin(bool rx)
{
    if (!splash_active()) {
        was_asleep = disp_isAsleep();
        disp_backlight();
    }
    splash_until = esp_timer_get_time() +
        (int64_t)(rx ? SPLASH_RX_MS : SPLASH_TX_MS) * 1000;
    mutex_lock(draw_mutex);
    disp_clear();
}


static void splash_end(void)
{
    disp_flush();
    mutex_unlock(draw_mutex);
}


/* One radiating arc, dir = -1 opens to the left, +1 to the right. */
static void draw_wave(int cx, int cy, int r, int dir, int span)
{
    for (int deg = -span; deg <= span; deg++) {
        double a = DEG2RAD(deg);
        disp_setPixel(cx + dir * (int)lround(r * cos(a)),
                      cy + (int)lround(r * sin(a)), true);
    }
}


/*
 * TX splash: a framed panel - the TX tag with three waves leaving it, a rule,
 * the destination and the beginning of what is going out.
 */
static void splash_draw_tx(const char* tnc2)
{
    char dest[12] = "", info[64] = "", source[12];
    if (tnc2 == NULL)
        tnc2 = "";
    split_tnc2(tnc2, source, sizeof(source), info, sizeof(info));
    const char* d = strchr(tnc2, '>');
    if (d != NULL)
        copy_to(dest, d + 1, sizeof(dest) - 1, ",:");

    const int half = 8;                 /* "TX" in the bold high font is 16 px */
    const int cy = 13;

    splash_begin(false);
    if (DISPLAY_HEIGHT >= 60) {
        disp_box(0, 0, DISPLAY_WIDTH, DISPLAY_HEIGHT, false);
        draw_centered(6, "TX", true, true);
        for (int i = 0; i < 3; i++) {
            int r = 4 + 4 * i;
            draw_wave(DISPLAY_WIDTH / 2 - half - 5, cy, r, -1, 35);
            draw_wave(DISPLAY_WIDTH / 2 + half + 5, cy, r, 1, 35);
        }
        disp_hLine(6, 24, DISPLAY_WIDTH - 12);
        draw_centered_fit(27, dest[0] ? dest : "ON AIR", true, true,
                          DISPLAY_WIDTH - 12);
        if (info[0])
            draw_centered_fit(45, info, false, false, DISPLAY_WIDTH - 12);
    }
    else {
        draw_centered(cy - 8, "TX", true, true);
        for (int i = 0; i < 3; i++) {
            int r = 6 + 4 * i;
            draw_wave(DISPLAY_WIDTH / 2 - half - 4, cy, r, -1, 40);
            draw_wave(DISPLAY_WIDTH / 2 + half + 4, cy, r, 1, 40);
        }
    }
    splash_end();
}


/*
 * Split a TNC2 frame (SRC>DST[,DIGI[*]]:payload) without assuming it is
 * well formed.
 */
static void split_tnc2(const char* tnc2, char* src, int srcsz, char* info, int infosz)
{
    src[0] = info[0] = '\0';
    const char* p = strchr(tnc2, '>');
    if (p == NULL) {
        copy_to(src, tnc2, srcsz - 1, ":");
        return;
    }
    int n = (int)(p - tnc2);
    if (n > srcsz - 1)
        n = srcsz - 1;
    memcpy(src, tnc2, n);
    src[n] = '\0';

    const char* c = strchr(tnc2, ':');
    if (c != NULL)
        copy_to(info, c + 1, infosz - 1, "");
}


/*
 * RX splash: a framed "heard" panel - the RX tag over a rule, the callsign,
 * then distance/direction and the signal level.
 */
static void splash_draw_rx(const char* tnc2, int rssi)
{
    char src[12], info[64];
    split_tnc2(tnc2, src, sizeof(src), info, sizeof(info));

    aprs_pos_t ap;
    aprs_pos_decode(info, &ap);
    if (ap.valid)
        ESP_LOGD(TAG, "pos %.5f %.5f course %d speed %d sym %c%c rssi %d",
                 ap.lat, ap.lon, ap.course, ap.speed, ap.table, ap.symbol, rssi);

    splash_begin(true);

    /* Where the station is, when we know where we are. */
    char below[24] = "";
    posdata_t* here = gps_get_pos();
    if (ap.valid && here != NULL &&
        (here->latitude != 0 || here->longitude != 0)) {
        uint32_t d = distance_m(here->latitude, here->longitude, ap.lat, ap.lon);
        int brg = bearing_deg(here->latitude, here->longitude, ap.lat, ap.lon);
        char dstr[12];
        if (d < 1000)
            snprintf(dstr, sizeof(dstr), "%lum", (unsigned long)d);
        else if (d < 10000)
            snprintf(dstr, sizeof(dstr), "%.1fkm", d / 1000.0);
        else
            snprintf(dstr, sizeof(dstr), "%lukm", (unsigned long)(d / 1000));
        snprintf(below, sizeof(below), "%s %s", dstr, bearing_name(brg));
    }

    if (DISPLAY_HEIGHT >= 60) {
        /* Framed panel: RX tag over a rule, the station, where it is and how
         * strong it was. */
        disp_box(0, 0, DISPLAY_WIDTH, DISPLAY_HEIGHT, false);
        draw_centered(6, "RX", true, true);
        disp_hLine(6, 24, DISPLAY_WIDTH - 12);
        draw_centered(27, src, true, true);
        if (below[0])
            draw_centered(45, below, false, false);
        if (rssi != 0) {
            char level[12];
            snprintf(level, sizeof(level), "%ddBm", rssi);
            draw_right(DISPLAY_WIDTH - 6, 54, level, false, false);
        }
    }
    else {
        draw_centered(0, "RX", false, true);
        draw_centered(11, src, true, true);
        if (below[0])
            draw_centered(29, below, false, false);
    }

    splash_end();
}


/* Splash for a frame that has just been transmitted. */
void splash_tx(const char* tnc2)
{
    if (!draw_mutex || msg_is_active())
        return;
    splash_draw_tx(tnc2);
}


/* Splash for a frame that has just been received. */
void splash_rx(const char* tnc2, int rssi)
{
    if (msg_is_active())
        return;
    splash_draw_rx(tnc2, rssi);
}


/* ------------------------------------------------------------------ */
/* RX subscriber: history + splash                                     */
/* ------------------------------------------------------------------ */

static FBQ rxq;
static fbuf_t frame;

static void splash_rx_task(void* arg)
{
    (void)arg;
    while (true) {
        /* Blocking: returns a frame reference for this subscriber only. */
        frame = fbq_get(&rxq);
        if (!fbuf_empty(&frame)) {
            char str[120];
            ax25_frame2str(str, sizeof(str), &frame);
#if defined(ARCTIC4_UHF)
            int rssi = frame.meta ? ((const lorameta_t *)frame.meta)->rssi
                                  : loraprs_last_rssi();
#else
            int rssi = radio_getRssi();
#endif
            hist_add(str, rssi);
            stations_heard(str, rssi);
            splash_rx(str, rssi);
        }
        fbuf_release(&frame);
        sleepMs(10);
    }
}


/*
 * Start the RX subscriber after the radio decoder has been initialised.
 */
void splash_init(void)
{
    hist_mutex = mutex_create();
    draw_mutex = mutex_create();
    fbq_init(&rxq, HDLC_DECODER_QUEUE_SIZE);
    APRS_SUBSCRIBE_RX(&rxq);
    xTaskCreate(&splash_rx_task, "RX splash",
        STACK_SPLASH, NULL, NORMALPRIO, NULL);
}
