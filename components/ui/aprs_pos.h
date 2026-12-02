/*
 * APRS position decoding for the Arctic Tracker display.
 * Pure C, no ESP-IDF dependencies, so it can be tested on a workstation
 * (see components/ui/test_aprs_pos.c).
 */

#if !defined __APRS_POS_H__
#define __APRS_POS_H__

#include <stdbool.h>

typedef struct {
    bool   valid;               /* lat/lon decoded */
    double lat, lon;
    char   table, symbol;       /* APRS symbol table and code */
    int    course;              /* degrees, -1 = not reported */
    int    speed;               /* knots,   -1 = not reported */
} aprs_pos_t;

void aprs_pos_decode(const char* info, aprs_pos_t* p);

#endif
