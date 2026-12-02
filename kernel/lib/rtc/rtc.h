#ifndef RTC_H
#define RTC_H

#include "../efi.h"

typedef struct {
    int year;      /* 4-digit */
    int month;     /* 1..12 */
    int day;       /* 1..31 */
    int hour;      /* 0..23 */
    int minute;    /* 0..59 */
    int second;    /* 0..59 */
    int weekday;   /* 0 = Sunday .. 6 = Saturday */
    int valid;     /* 0 if GetTime failed */
} RtcTime;

void rtc_read(RtcTime *out);

void rtc_format_time(const RtcTime *t, char *buf12);   /* "4:12 PM" */
void rtc_format_date(const RtcTime *t, char *buf);     /* "9/25/2021" */
void rtc_format_day(const RtcTime *t, char *buf);      /* "Mon" */

 
void rtc_epoch(UINT32 *out);
UINT64 rtc_to_unix(const RtcTime *t);
#endif
