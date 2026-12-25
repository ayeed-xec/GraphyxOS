/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "../include/cmos_time.h"

#define CMOS_STATUS_B 0x0Bu
#define CMOS_STATUS_B_BINARY 0x04u
#define CMOS_STATUS_B_24H 0x02u
#define CMOS_HOUR_PM 0x80u

#define CMOS_MIN_YEAR 1970
#define CMOS_MAX_YEAR 2099

static int cmos_is_leap(int year)
{
    return (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
}

static unsigned cmos_days_in_month(int year, unsigned month)
{
    static const unsigned days[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (month == 2 && cmos_is_leap(year))
        return 29;
    return days[month - 1];
}

/* BCD in the register unless status B bit 2 says binary. */
static int cmos_decode_field(uint8_t raw, int binary, unsigned *out)
{
    if (binary) {
        *out = raw;
        return 0;
    }
    unsigned hi = raw >> 4;
    unsigned lo = raw & 0x0Fu;
    if (hi > 9 || lo > 9)
        return -1;
    *out = hi * 10 + lo;
    return 0;
}

static uint8_t cmos_encode_field(unsigned value, int binary)
{
    if (binary)
        return (uint8_t)value;
    return (uint8_t)(((value / 10) << 4) | (value % 10));
}

/* Days since 1970-01-01 for a proleptic Gregorian date (1 March is day zero
 * of the shifted year so leap days fall at the end). */
static int64_t cmos_days_from_civil(int year, unsigned month, unsigned day)
{
    year -= month <= 2;
    const int64_t era = (year >= 0 ? year : year - 399) / 400;
    const unsigned yoe = (unsigned)(year - era * 400);
    const unsigned shifted = month > 2 ? month - 3 : month + 9;
    const unsigned doy = (153 * shifted + 2) / 5 + day - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (int64_t)doe - 719468;
}

static void cmos_civil_from_days(int64_t days, int *year, unsigned *month, unsigned *day)
{
    days += 719468;
    const int64_t era = (days >= 0 ? days : days - 146096) / 146097;
    const unsigned doe = (unsigned)(days - era * 146097);
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const int64_t y = (int64_t)yoe + era * 400;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned mp = (5 * doy + 2) / 153;
    *day = doy - (153 * mp + 2) / 5 + 1;
    *month = mp < 10 ? mp + 3 : mp - 9;
    *year = (int)(y + (*month <= 2));
}

int cmos_decode(const uint8_t regs[14], uint8_t century, int64_t *secs)
{
    const uint8_t status_b = regs[CMOS_STATUS_B];
    const int binary = (status_b & CMOS_STATUS_B_BINARY) != 0;
    const int hour24 = (status_b & CMOS_STATUS_B_24H) != 0;

    unsigned second, minute, hour, day, month, year2, cent;
    if (cmos_decode_field(regs[0], binary, &second) != 0 || second > 59)
        return -1;
    if (cmos_decode_field(regs[2], binary, &minute) != 0 || minute > 59)
        return -1;
    if (hour24) {
        if (regs[4] & CMOS_HOUR_PM)
            return -1;
        if (cmos_decode_field(regs[4], binary, &hour) != 0 || hour > 23)
            return -1;
    }
    else {
        const int pm = (regs[4] & CMOS_HOUR_PM) != 0;
        if (cmos_decode_field(regs[4] & 0x7Fu, binary, &hour) != 0 || hour < 1 || hour > 12)
            return -1;
        if (pm && hour < 12)
            hour += 12;
        else if (!pm && hour == 12)
            hour = 0;
    }
    if (cmos_decode_field(regs[7], binary, &day) != 0 || day < 1)
        return -1;
    if (cmos_decode_field(regs[8], binary, &month) != 0 || month < 1 || month > 12)
        return -1;
    if (cmos_decode_field(regs[9], binary, &year2) != 0 || year2 > 99)
        return -1;
    if (century == 0) {
        cent = 20;
    }
    else if (cmos_decode_field(century, binary, &cent) != 0 || cent > 99) {
        return -1;
    }
    const int year = (int)(cent * 100 + year2);
    if (year < CMOS_MIN_YEAR || year > CMOS_MAX_YEAR)
        return -1;
    if (day > cmos_days_in_month(year, month))
        return -1;

    const int64_t days = cmos_days_from_civil(year, month, day);
    *secs = days * 86400 + (int64_t)hour * 3600 + (int64_t)minute * 60 + (int64_t)second;
    return 0;
}

int cmos_encode(int64_t secs, uint8_t status_b, uint8_t regs[14], uint8_t *century)
{
    if (secs < 0)
        return -1;
    const int64_t days = secs / 86400;
    const unsigned sod = (unsigned)(secs % 86400);
    int year;
    unsigned month, day;
    cmos_civil_from_days(days, &year, &month, &day);
    if (year < CMOS_MIN_YEAR || year > CMOS_MAX_YEAR)
        return -1;

    const unsigned hour = sod / 3600;
    const unsigned minute = (sod % 3600) / 60;
    const unsigned second = sod % 60;
    const int binary = (status_b & CMOS_STATUS_B_BINARY) != 0;
    const int hour24 = (status_b & CMOS_STATUS_B_24H) != 0;

    unsigned hour_field;
    if (hour24) {
        hour_field = hour;
    }
    else {
        hour_field = hour % 12;
        if (hour_field == 0)
            hour_field = 12;
    }
    uint8_t hour_raw = cmos_encode_field(hour_field, binary);
    if (!hour24 && hour >= 12)
        hour_raw |= CMOS_HOUR_PM;

    /* CMOS day of week is 1 (Sunday) through 7 (Saturday); 1970-01-01 was a
     * Thursday, day 4. */
    const unsigned dow = (unsigned)((days + 4) % 7) + 1;

    regs[0] = cmos_encode_field(second, binary);
    regs[2] = cmos_encode_field(minute, binary);
    regs[4] = hour_raw;
    regs[6] = cmos_encode_field(dow, binary);
    regs[7] = cmos_encode_field(day, binary);
    regs[8] = cmos_encode_field(month, binary);
    regs[9] = cmos_encode_field((unsigned)(year % 100), binary);
    regs[CMOS_STATUS_B] = status_b;
    if (century != 0)
        *century = cmos_encode_field((unsigned)(year / 100), binary);
    return 0;
}
