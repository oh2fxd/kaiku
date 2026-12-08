/*
 * Copyright (C) 2026 Øyvind Hanssen, LA7ECA
 *
 * Arctic Tracker - Heard-station list.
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

#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <stdlib.h>
#include <math.h>
#include <unistd.h>
#include <errno.h>
#include "system.h"
#include "defines.h"
#include "gui.h"
#include "stations.h"
#include "aprs_pos.h"
#include "esp_log.h"

#define TAG "stations"

#define STATIONS_FILE   FATFS_PATH "/stations.csv"
#define STATIONS_TMP    FATFS_PATH "/stations.tmp"
#define STATIONS_BAK    FATFS_PATH "/stations.bak"
#define FLUSH_MS        30000       /* persist at most this often */

static station_rec_t list[STATIONS_MAX];
static int  count = 0;
static bool dirty = false;
static mutex_t lock = NULL;

/* ------------------------------------------------------------------ */
/* Persistence                                                         */
/* ------------------------------------------------------------------ */

static void load(void)
{
    FILE* f = fopen(STATIONS_FILE, "r");
    /* A reset between the two FAT renames leaves the previous generation
     * in .bak. A .tmp file is never authoritative. */
    if (!f && errno == ENOENT) {
        if (rename(STATIONS_BAK, STATIONS_FILE) == 0)
            f = fopen(STATIONS_FILE, "r");
        else
            f = fopen(STATIONS_BAK, "r");
    }
    if (!f) {
        ESP_LOGI(TAG, "No station list yet");
        return;
    }

    char line[160];
    count = 0;
    while (count < STATIONS_MAX && fgets(line, sizeof(line), f)) {
        station_rec_t* r = &list[count];
        char call[STATION_CALL_LEN] = "";
        long long t = 0;
        int rssi = 0;
        unsigned cnt = 0, haspos = 0;
        double lat = 0, lon = 0;

        if (sscanf(line, "%11[^;];%lld;%d;%u;%u;%lf;%lf",
                   call, &t, &rssi, &cnt, &haspos, &lat, &lon) != 7)
            continue;
        if (call[0] == '\0')
            continue;

        strncpy(r->call, call, sizeof(r->call) - 1);
        r->call[sizeof(r->call) - 1] = '\0';
        r->t = (int64_t) t;
        r->rssi = rssi;
        r->count = (uint16_t) cnt;
        r->has_pos = haspos != 0;
        r->lat = lat;
        r->lon = lon;
        count++;
    }
    fclose(f);
    ESP_LOGI(TAG, "Loaded %d stations", count);
}


/* Write the list to a temporary file and swap it in, so a power loss
 * cannot leave a half-written list behind. */
static bool save(void)
{
    /* Finish recovery before touching either generation. */
    if (access(STATIONS_FILE, F_OK) != 0 && access(STATIONS_BAK, F_OK) == 0 &&
        rename(STATIONS_BAK, STATIONS_FILE) != 0) {
        ESP_LOGW(TAG, "Cannot recover %s", STATIONS_BAK);
        return false;
    }
    FILE* f = fopen(STATIONS_TMP, "w");
    if (!f) {
        ESP_LOGW(TAG, "Cannot open %s for writing", STATIONS_TMP);
        return false;
    }

    bool ok = true;
    for (int i = 0; i < count && ok; i++) {
        station_rec_t* r = &list[i];
        ok = fprintf(f, "%s;%lld;%d;%u;%d;%.6f;%.6f\n",
                r->call, (long long) r->t, r->rssi, (unsigned) r->count,
                r->has_pos ? 1 : 0, r->lat, r->lon) > 0;
    }
    if (fflush(f) != 0 || fsync(fileno(f)) != 0) ok = false;
    if (fclose(f) != 0) ok = false;
    if (!ok) {
        ESP_LOGW(TAG, "Cannot persist %s; retaining previous generation", STATIONS_TMP);
        return false;
    }
    if (access(STATIONS_FILE, F_OK) == 0) {
        if (remove(STATIONS_BAK) != 0 && errno != ENOENT) return false;
        if (rename(STATIONS_FILE, STATIONS_BAK) != 0) return false;
    }
    if (rename(STATIONS_TMP, STATIONS_FILE) != 0) {
        ESP_LOGW(TAG, "Cannot replace %s", STATIONS_FILE);
        if (rename(STATIONS_BAK, STATIONS_FILE) != 0)
            ESP_LOGW(TAG, "Previous station list remains in %s", STATIONS_BAK);
        return false;
    }
    ESP_LOGD(TAG, "Saved %d stations", count);
    return true;
}


static void flush_task(void* arg)
{
    (void) arg;
    while (true) {
        sleepMs(FLUSH_MS);
        mutex_lock(lock);
        if (dirty) {
            if (save()) dirty = false;
        }
        mutex_unlock(lock);
    }
}

/* ------------------------------------------------------------------ */
/* Public interface                                                    */
/* ------------------------------------------------------------------ */

void stations_init(void)
{
    if (lock)
        return;
    lock = mutex_create();
    mutex_lock(lock);
    load();
    mutex_unlock(lock);
    xTaskCreate(&flush_task, "Station list", 3072, NULL, NORMALPRIO - 1, NULL);
}


/* Source callsign from a TNC2 header: SRC>DST[,PATH]:payload */
static void frame_source(const char* tnc2, char* out, size_t outlen)
{
    out[0] = '\0';
    if (!tnc2)
        return;

    const char* end = strpbrk(tnc2, ">:");
    size_t n = end ? (size_t)(end - tnc2) : strlen(tnc2);
    if (n == 0 || n >= outlen)
        n = (n >= outlen) ? outlen - 1 : 0;
    if (n == 0)
        return;
    memcpy(out, tnc2, n);
    out[n] = '\0';
}


void stations_heard(const char* tnc2, int rssi)
{
    if (!lock)
        return;

    char call[STATION_CALL_LEN];
    frame_source(tnc2, call, sizeof(call));
    if (call[0] == '\0')
        return;

    /* Decode a position from the payload, if this packet carries one. */
    aprs_pos_t pos;
    const char* info = strchr(tnc2, ':');
    if (info)
        aprs_pos_decode(info + 1, &pos);
    else
        pos.valid = false;

    int64_t now = getTime();

    mutex_lock(lock);

    int idx = -1;
    for (int i = 0; i < count; i++) {
        if (strcasecmp(list[i].call, call) == 0) {
            idx = i;
            break;
        }
    }

    if (idx < 0) {
        if (count < STATIONS_MAX) {
            idx = count++;
        }
        else {
            /* Full: drop the row heard longest ago. */
            idx = 0;
            for (int i = 1; i < count; i++)
                if (list[i].t < list[idx].t)
                    idx = i;
        }
        memset(&list[idx], 0, sizeof(list[idx]));
        strncpy(list[idx].call, call, sizeof(list[idx].call) - 1);
        list[idx].t = 0;
    }

    station_rec_t* r = &list[idx];
    r->t = now;
    r->rssi = rssi;
    if (r->count < UINT16_MAX)
        r->count++;
    if (pos.valid) {
        r->has_pos = true;
        r->lat = pos.lat;
        r->lon = pos.lon;
    }
    dirty = true;

    mutex_unlock(lock);
}


static int by_time_desc(const void* a, const void* b)
{
    const station_rec_t* x = a;
    const station_rec_t* y = b;
    if (x->t == y->t)
        return 0;
    return (x->t < y->t) ? 1 : -1;
}


int stations_get(station_rec_t* out, int max)
{
    if (!lock || max <= 0)
        return 0;

    mutex_lock(lock);
    int n = count < max ? count : max;
    memcpy(out, list, n * sizeof(station_rec_t));
    mutex_unlock(lock);

    qsort(out, n, sizeof(station_rec_t), by_time_desc);
    return n;
}
