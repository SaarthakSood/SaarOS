#include "kernel.h"
#include "port.h"

static uint8_t cmos(uint8_t reg) { outb(0x70, reg); return inb(0x71); }

/* wall-clock time from the CMOS real-time clock (QEMU reports UTC, most PCs local time) */
bool rtc_time(int *h, int *m, int *s) {
    for (int i = 0; i < 10000 && (cmos(0x0A) & 0x80); i++) ;      /* wait until no update is in progress */
    uint8_t sec = cmos(0x00), min = cmos(0x02), hr = cmos(0x04), b = cmos(0x0B);
    if (!(b & 4)) {                                                /* BCD -> binary */
        sec = (uint8_t)((sec & 15) + (sec >> 4) * 10);
        min = (uint8_t)((min & 15) + (min >> 4) * 10);
        hr  = (uint8_t)(((hr & 0x0F) + ((hr & 0x70) >> 4) * 10) | (hr & 0x80));
    }
    if (!(b & 2) && (hr & 0x80)) hr = (uint8_t)(((hr & 0x7F) + 12) % 24);   /* 12-hour mode, PM */
    if (hr > 23 || min > 59 || sec > 59) return false;
    *h = hr; *m = min; *s = sec;
    return true;
}

/* calendar date from the CMOS RTC (century register is not trusted: years are 2000 + yy) */
bool rtc_date(int *year, int *month, int *day) {
    for (int i = 0; i < 10000 && (cmos(0x0A) & 0x80); i++) ;
    uint8_t d = cmos(0x07), m = cmos(0x08), y = cmos(0x09), b = cmos(0x0B);
    if (!(b & 4)) {
        d = (uint8_t)((d & 15) + (d >> 4) * 10);
        m = (uint8_t)((m & 15) + (m >> 4) * 10);
        y = (uint8_t)((y & 15) + (y >> 4) * 10);
    }
    if (d < 1 || d > 31 || m < 1 || m > 12 || y > 99) return false;
    *year = 2000 + y; *month = m; *day = d;
    return true;
}
