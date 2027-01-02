#pragma once

/* "2027-01-02T02:06:56.716+03:00" -> ms since 1970 (UTC); 0 = not a date. Used for the HLS
 * playlist (#EXT-X-PROGRAM-DATE-TIME) and for the song times of the station's server. */

#include <stdint.h>
#include <stdio.h>

static inline int64_t air_time_ms(const char *s)
{
    int y, mo, d, h, mi, se;
    int used = 0;
    if (!s || sscanf(s, "%4d-%2d-%2dT%2d:%2d:%2d%n", &y, &mo, &d, &h, &mi, &se, &used) != 6 || !used ||
        y < 2000 || y > 2100 || mo < 1 || mo > 12 || d < 1 || d > 31) {
        return 0;
    }
    s += used;
    int ms = 0;
    if (*s == '.') {
        int k = 100;
        for (s++; *s >= '0' && *s <= '9'; s++) {
            ms += (*s - '0') * k;
            k /= 10;
        }
    }
    int off = 0; /* minutes east of UTC */
    if (*s == '+' || *s == '-') {
        int oh = 0;
        int om = 0;
        if (sscanf(s + 1, "%2d:%2d", &oh, &om) == 2 || sscanf(s + 1, "%2d%2d", &oh, &om) >= 1) {
            off = (oh * 60 + om) * (*s == '-' ? -1 : 1);
        }
    }
    /* days since 1970-01-01: the year starts in March, so the leap day is the last one */
    int yy = y - (mo <= 2);
    int era = yy / 400;
    int yoe = yy - era * 400;
    int doy = (153 * (mo + (mo > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    int64_t days = (int64_t)era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
    return (((days * 24 + h) * 60 + mi - off) * 60 + se) * 1000 + ms;
}
