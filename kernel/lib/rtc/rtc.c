#include "rtc.h"
#include "../../kernel.h"

 
static int weekday_of(int y, int m, int d) {
    if (m < 3) { m += 12; y -= 1; }
    int k = y % 100;
    int j = y / 100;
    int h = (d + (13 * (m + 1)) / 5 + k + k / 4 + j / 4 + 5 * j) % 7;
     
    return (h + 6) % 7;
}

void rtc_read(RtcTime *out) {
    out->valid = 0;
    if (!gST || !gST->RuntimeServices) return;

    EFI_TIME t;
    EFI_STATUS s = gST->RuntimeServices->GetTime(&t, 0);
    if (s != EFI_SUCCESS) return;

    out->year    = t.Year;
    out->month   = t.Month;
    out->day     = t.Day;
    out->hour    = t.Hour;
    out->minute  = t.Minute;
    out->second  = t.Second;
    out->weekday = weekday_of(t.Year, t.Month, t.Day);
    out->valid   = 1;
}

static void put2(int v, char *p) { p[0] = (char)('0' + v / 10); p[1] = (char)('0' + v % 10); }

void rtc_format_time(const RtcTime *t, char *buf) {
    if (!t->valid) { buf[0]='-'; buf[1]='-'; buf[2]=':'; buf[3]='-'; buf[4]='-'; buf[5]=0; return; }

    int h = t->hour;
    const char *ap = "AM";
    if (h >= 12) { ap = "PM"; if (h > 12) h -= 12; }
    if (h == 0) h = 12;

    int i = 0;
    if (h >= 10) buf[i++] = (char)('0' + h / 10);
    buf[i++] = (char)('0' + h % 10);
    buf[i++] = ':';
    put2(t->minute, buf + i); i += 2;
    buf[i++] = ' ';
    buf[i++] = ap[0];
    buf[i++] = ap[1];
    buf[i]   = 0;
}

void rtc_format_date(const RtcTime *t, char *buf) {
    if (!t->valid) { buf[0]='-'; buf[1]=0; return; }
    int i = 0;
    if (t->month >= 10) buf[i++] = (char)('0' + t->month / 10);
    buf[i++] = (char)('0' + t->month % 10);
    buf[i++] = '/';
    if (t->day >= 10) buf[i++] = (char)('0' + t->day / 10);
    buf[i++] = (char)('0' + t->day % 10);
    buf[i++] = '/';
    buf[i++] = (char)('0' + (t->year / 1000) % 10);
    buf[i++] = (char)('0' + (t->year /  100) % 10);
    buf[i++] = (char)('0' + (t->year /   10) % 10);
    buf[i++] = (char)('0' +  t->year         % 10);
    buf[i]   = 0;
}

void rtc_format_day(const RtcTime *t, char *buf) {
    static const char *names[7] = { "Sun","Mon","Tue","Wed","Thu","Fri","Sat" };
    if (!t->valid) { buf[0]='-'; buf[1]=0; return; }
    const char *n = names[t->weekday];
    buf[0] = n[0]; buf[1] = n[1]; buf[2] = n[2]; buf[3] = 0;
}
UINT64 rtc_to_unix(const RtcTime *t) {
    if (!t->valid) return 0;
    UINT32 y = (UINT32)t->year;
    UINT64 days = 0;
    for (UINT32 yr = 1970; yr < y; yr++) {
        int leap = ((yr % 4 == 0) && (yr % 100 != 0)) || (yr % 400 == 0);
        days += leap ? 366 : 365;
    }
    static const UINT8 mdays[12] = { 31,28,31,30,31,30,31,31,30,31,30,31 };
    int leap = ((y % 4 == 0) && (y % 100 != 0)) || (y % 400 == 0);
    for (int m = 0; m < (int)t->month - 1; m++) {
        days += mdays[m];
        if (m == 1 && leap) days++;
    }
    days += (UINT32)t->day - 1;
    UINT64 secs = days * 86400ULL;
    secs += (UINT64)t->hour   * 3600ULL;
    secs += (UINT64)t->minute * 60ULL;
    secs += (UINT64)t->second;
    return secs;
}

 
void rtc_epoch(UINT32 *out) {
    RtcTime t;
    rtc_read(&t);

     
    UINT32 y = (UINT32)t.year + 1900;
    UINT32 m = (UINT32)t.month, d = (UINT32)t.day;

    UINT32 yy = y;
    UINT32 days = 0;
    for (UINT32 i = 1970; i < yy; i++)
        days += ((i % 4 == 0 && i % 100 != 0) || i % 400 == 0) ? 366 : 365;
    static const UINT32 mdays[12] = {31,28,31,30,31,30,31,31,30,31,30,31};
    for (UINT32 i = 1; i < m && i <= 12; i++) {
        days += mdays[i - 1];
        if (i == 2 && ((yy % 4 == 0 && yy % 100 != 0) || yy % 400 == 0)) days++;
    }
    days += (d > 0 ? d - 1 : 0);

    *out = days * 86400u + (UINT32)t.hour * 3600u + (UINT32)t.minute * 60u +
           (UINT32)t.second;
}
