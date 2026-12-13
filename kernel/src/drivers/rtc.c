#include <prizma/drivers.h>
#include <prizma/abi.h>
#include <prizma/cpu.h>
#include <prizma/io.h>

static uint8_t cmos(uint8_t reg) {
    outb(0x70, reg);
    return inb(0x71);
}

static uint8_t from_bcd(uint8_t v, bool bcd) { return bcd ? (v & 0x0F) + (v >> 4) * 10 : v; }

void rtc_read(struct prizma_time *out) {
    uint8_t r[7], again[7];
    uint64_t f = irq_save();
    /* Read twice until two reads agree, so an update in the middle cannot give a torn time. */
    do {
        while (cmos(0x0A) & 0x80) {}
        for (int i = 0; i < 7; i++) r[i] = cmos((uint8_t[]){ 0x00, 0x02, 0x04, 0x06, 0x07, 0x08, 0x09 }[i]);
        while (cmos(0x0A) & 0x80) {}
        for (int i = 0; i < 7; i++) again[i] = cmos((uint8_t[]){ 0x00, 0x02, 0x04, 0x06, 0x07, 0x08, 0x09 }[i]);
    } while (r[0] != again[0] || r[1] != again[1] || r[2] != again[2] || r[4] != again[4]);
    uint8_t status_b = cmos(0x0B);
    irq_restore(f);

    bool bcd = !(status_b & 0x04), h24 = status_b & 0x02;
    uint8_t hour = r[2];
    bool pm = hour & 0x80;
    hour = from_bcd(hour & 0x7F, bcd);
    if (!h24) hour = (hour % 12) + (pm ? 12 : 0);
    out->second = from_bcd(r[0], bcd);
    out->minute = from_bcd(r[1], bcd);
    out->hour = hour;
    out->weekday = (uint8_t)(from_bcd(r[3], bcd) - 1) % 7;
    out->day = from_bcd(r[4], bcd);
    out->month = from_bcd(r[5], bcd);
    out->year = 2000 + from_bcd(r[6], bcd);
}
