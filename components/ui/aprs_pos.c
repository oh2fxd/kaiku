/*
 * Copyright (C) 2026 Øyvind Hanssen, LA7ECA
 *
 * Arctic Tracker - APRS position decoding.
 *
 * Pulled out of the UI so it can be compiled and tested on a workstation:
 * no ESP-IDF dependencies, only the C library.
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

#include <ctype.h>
#include <math.h>
#include <string.h>
#include "aprs_pos.h"


/* n decimal digits at s, or -1 if the field is not numeric. */
static int digits(const char* s, int n)
{
    int v = 0;
    for (int i = 0; i < n; i++) {
        if (!isdigit((unsigned char)s[i]))
            return -1;
        v = v * 10 + (s[i] - '0');
    }
    return v;
}


/* Base-91 field of n characters, as used by compressed positions. */
static long base91(const char* s, int n)
{
    long v = 0;
    for (int i = 0; i < n; i++) {
        if (s[i] < '!' || s[i] > '{')
            return -1;
        v = v * 91 + (s[i] - '!');
    }
    return v;
}


/*
 * Decode an APRS position from the information field. Handles the
 * uncompressed forms ("!DDMM.hhN/DDDMM.hhW>ddd/sss") and the compressed
 * form (table char + 4+4 base-91 chars + symbol + course/speed).
 * Mic-E and objects are reported as "no position".
 */
void aprs_pos_decode(const char* info, aprs_pos_t* p)
{
    memset(p, 0, sizeof(*p));
    p->course = p->speed = -1;

    if (info == NULL || *info == '\0')
        return;

    const char* s = info;
    char type = *s++;
    if (type != '!' && type != '=' && type != '/' && type != '@')
        return;
    if (type == '/' || type == '@') {          /* timestamped form */
        if (strlen(s) < 7)
            return;
        s += 7;
    }
    if (*s == '\0')
        return;

    if (isdigit((unsigned char)*s)) {
        /* Uncompressed: DDMM.hhN<symtab>DDDMM.hhW<symbol>ddd/sss */
        if (strlen(s) < 19 || s[4] != '.' || s[14] != '.')
            return;
        int ld = digits(s, 2), lm = digits(s + 2, 2), lh = digits(s + 5, 2);
        int od = digits(s + 9, 3), om = digits(s + 12, 2), oh = digits(s + 15, 2);
        if (ld < 0 || ld > 90 || lm < 0 || lm >= 60 || lh < 0 ||
            od < 0 || od > 180 || om < 0 || om >= 60 || oh < 0 ||
            (ld == 90 && (lm != 0 || lh != 0)) ||
            (od == 180 && (om != 0 || oh != 0)))
            return;
        if (s[7] != 'N' && s[7] != 'S')
            return;
        if (s[17] != 'E' && s[17] != 'W')
            return;

        double lat = ld + (lm + lh / 100.0) / 60.0;
        double lon = od + (om + oh / 100.0) / 60.0;
        if (s[7] == 'S') lat = -lat;
        if (s[17] == 'W') lon = -lon;

        p->lat = lat;
        p->lon = lon;
        p->table = s[8];
        p->symbol = s[18];
        p->valid = true;

        if (strlen(s) >= 26 && s[22] == '/') {
            int course = digits(s + 19, 3);
            int speed = digits(s + 23, 3);
            if (course >= 0 && course <= 360 && speed >= 0) {
                p->course = course;
                p->speed = speed;
            }
        }
    }
    else {
        /* Compressed: <symtab>YYYYXXXX<symbol>cs<T> */
        if (strlen(s) < 13)
            return;
        long latitude = base91(s + 1, 4);
        long longitude = base91(s + 5, 4);
        if (latitude < 0 || longitude < 0)
            return;
        double lat = 90.0 - (double)latitude / 380926.0;
        double lon = -180.0 + (double)longitude / 190463.0;
        if (lat < -90 || lat > 90 || lon < -180 || lon > 180)
            return;
        p->lat = lat;
        p->lon = lon;
        p->table = s[0];
        p->symbol = s[9];
        p->valid = true;

        int c = s[10] - 33;
        int v = s[11] - 33;
        if (c >= 0 && c <= 89)
            p->course = c * 4;
        if (v > 0 && v < 90)
            p->speed = (int)lround(pow(1.08, v) - 1);
    }
}
