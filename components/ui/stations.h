/*
 * Copyright (C) 2026 Øyvind Hanssen, LA7ECA
 *
 * Arctic Tracker - Heard-station list.
 *
 * Keeps one row per callsign (heard stations), newest first, and persists
 * it on the storage partition so it survives reboot, OTA and webapp flashes.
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

#if !defined __STATIONS_H__
#define __STATIONS_H__

#include <stdint.h>
#include <stdbool.h>

#define STATIONS_MAX        50
#define STATION_CALL_LEN    12

typedef struct {
    char     call[STATION_CALL_LEN];  /* source callsign incl. SSID */
    int64_t  t;                       /* last heard (unix time) */
    int      rssi;                    /* RSSI of last packet */
    uint16_t count;                   /* number of packets heard */
    bool     has_pos;                 /* a position was decoded */
    double   lat, lon;                /* last known position */
} station_rec_t;

/* Load the persisted list and start the periodic flush task.
 * Must be called after the storage filesystem is mounted. */
void stations_init(void);

/* Copy up to max records, newest first. Returns the number copied. */
int  stations_get(station_rec_t* out, int max);

/* Update the list from a TNC2 frame. Existing callsigns are updated in
 * place; a new callsign is added, and the oldest row is dropped when full. */
void stations_heard(const char* tnc2, int rssi);

#endif
