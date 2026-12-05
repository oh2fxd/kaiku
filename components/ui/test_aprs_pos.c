/*
 * Host test for the APRS position decoder (aprs_pos.c).
 *
 * Not built by idf.py. Run on a workstation:
 *
 *   cc -I components/ui components/ui/aprs_pos.c \
 *      components/ui/test_aprs_pos.c -lm -o /tmp/test_aprs_pos
 *   /tmp/test_aprs_pos
 *
 * The compressed frame is synthetic (60.1700 N, 25.0000 E) so the test does
 * not carry any real station or location.
 */

#include <math.h>
#include <stdio.h>
#include "aprs_pos.h"

static int failures = 0;

static void check(const char* what, const char* info, bool valid,
                  double lat, double lon, char table, char symbol,
                  int course, int speed)
{
    aprs_pos_t p;
    aprs_pos_decode(info, &p);

    int bad = 0;
    if (p.valid != valid) bad = 1;
    if (valid && (fabs(p.lat - lat) > 0.002 || fabs(p.lon - lon) > 0.002)) bad = 1;
    if (valid && (p.table != table || p.symbol != symbol)) bad = 1;
    if (course >= 0 && p.course != course) bad = 1;
    if (speed >= 0 && p.speed != speed) bad = 1;

    printf("%-22s %s  lat=%.4f lon=%.4f sym=%c%c hdg=%d spd=%d\n",
           what, bad ? "FAIL" : "ok  ", p.lat, p.lon, p.table, p.symbol,
           p.course, p.speed);
    if (bad) {
        printf("   expected: valid=%d lat=%.4f lon=%.4f sym=%c%c hdg=%d spd=%d\n",
               valid, lat, lon, table, symbol, course, speed);
        failures++;
    }
}

int main(void)
{
    /* Compressed, with course and speed, neutral test location. */
    check("compressed",
          "!/0(1CTk!!>7B ",
          true, 60.1700, 25.0000, '/', '>', 88, 12);

    /* Uncompressed with course and speed */
    check("uncompressed ddd/sss",
          "!6513.50N/02701.44E>088/012 comment",
          true, 65.2250, 27.0240, '/', '>', 88, 12);

    /* Uncompressed, southern/western hemisphere */
    check("uncompressed SW",
          "=3345.00S/15112.00W-",
          true, -33.7500, -151.2000, '/', '-', -1, -1);

    check("out of range", "!9961.00N/18161.00E>",
          false, 0, 0, 0, 0, -1, -1);
    check("invalid separators", "!6513x50N/02701x44E>",
          false, 0, 0, 0, 0, -1, -1);
    check("coordinate boundary", "!9000.00N/18000.00E>",
          true, 90, 180, '/', '>', -1, -1);
    check("beyond the pole", "!9000.01N/18000.00E>",
          false, 0, 0, 0, 0, -1, -1);
    check("invalid base-91", "!/~(1CTk!!>7B ",
          false, 0, 0, 0, 0, -1, -1);

    /* Status packet: no position */
    check("status text",
          ">010000zFW=AT v4.2 / VBATT=4.2 (99%)",
          false, 0, 0, 0, 0, -1, -1);

    /* Telemetry: no position */
    check("telemetry",
          "T#005,199,000,255,073,123,01101001",
          false, 0, 0, 0, 0, -1, -1);

    printf("%s\n", failures ? "FAILED" : "all ok");
    return failures ? 1 : 0;
}
