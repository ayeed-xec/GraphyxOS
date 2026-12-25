/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <libkern/c++/OSData.h>

#include "../include/cmos_time.h"
#include "ACPIRTC.h"
#include "x86_io.h"

#define CMOS_INDEX 0x70
#define CMOS_DATA 0x71

#define CMOS_RTC_SECONDS 0x00
#define CMOS_RTC_MINUTES 0x02
#define CMOS_RTC_HOURS 0x04
#define CMOS_RTC_DAY 0x07
#define CMOS_RTC_MONTH 0x08
#define CMOS_RTC_YEAR 0x09
#define CMOS_RTC_STATUS_A 0x0A
#define CMOS_RTC_STATUS_B 0x0B
#define CMOS_RTC_UIP 0x80
#define CMOS_RTC_SET 0x80
#define CMOS_RTC_AIE 0x20

#define super IORTC
OSDefineMetaClassAndStructors(ACPIRTC, IORTC);

static uint8_t cmos_read(uint8_t reg)
{
    port_write8(CMOS_INDEX, (uint8_t)(0x80 | reg));
    return port_read8(CMOS_DATA);
}

static void cmos_write(uint8_t reg, uint8_t value)
{
    port_write8(CMOS_INDEX, (uint8_t)(0x80 | reg));
    port_write8(CMOS_DATA, value);
}

int ACPIRTC::waitReady(void)
{
    for (int i = 0; i < 100000; i++) {
        if ((cmos_read(CMOS_RTC_STATUS_A) & CMOS_RTC_UIP) == 0)
            return 0;
    }
    return -1;
}

static void readSnapshot(uint8_t regs[14], uint8_t century_idx, uint8_t *century_raw)
{
    for (int i = 0; i < 14; i++)
        regs[i] = 0;
    regs[CMOS_RTC_SECONDS] = cmos_read(CMOS_RTC_SECONDS);
    regs[CMOS_RTC_MINUTES] = cmos_read(CMOS_RTC_MINUTES);
    regs[CMOS_RTC_HOURS] = cmos_read(CMOS_RTC_HOURS);
    regs[0x06] = cmos_read(0x06);
    regs[CMOS_RTC_DAY] = cmos_read(CMOS_RTC_DAY);
    regs[CMOS_RTC_MONTH] = cmos_read(CMOS_RTC_MONTH);
    regs[CMOS_RTC_YEAR] = cmos_read(CMOS_RTC_YEAR);
    regs[CMOS_RTC_STATUS_B] = cmos_read(CMOS_RTC_STATUS_B);
    *century_raw = century_idx != 0 ? cmos_read(century_idx) : 0;
}

int ACPIRTC::readRegisters(uint8_t regs[14], uint8_t century_idx, uint8_t *century_raw)
{
    uint8_t a[14], b[14], ca = 0, cb = 0;
    int same;

    for (int attempt = 0; attempt < 4; attempt++) {
        if (waitReady() != 0)
            return -1;
        readSnapshot(a, century_idx, &ca);
        if (waitReady() != 0)
            return -1;
        readSnapshot(b, century_idx, &cb);
        same = (ca == cb);
        for (int i = 0; i < 14 && same; i++) {
            if (a[i] != b[i])
                same = 0;
        }
        if (same) {
            for (int i = 0; i < 14; i++)
                regs[i] = b[i];
            *century_raw = cb;
            return 0;
        }
    }
    return -1;
}

bool ACPIRTC::start(IOService *provider)
{
    OSData *idx;
    uint8_t regs[14];
    uint8_t century_idx;
    uint8_t century_raw = 0;
    int64_t secs = 0;

    if (!super::start(provider))
        return false;
    idx = OSDynamicCast(OSData, provider->getProperty("century-index"));
    century_idx = (idx && idx->getLength() == 1) ? *(const uint8_t *)idx->getBytesNoCopy() : 0;
    if (century_idx != 0 && (century_idx < 0x0E || century_idx > 0x7F)) {
        IOLog("ACPIRTC: FADT century index 0x%x is out of range\n", century_idx);
        return false;
    }
    _century = century_idx;
    _lock = IOSimpleLockAlloc();
    if (!_lock) {
        IOLog("ACPIRTC: cannot allocate the lock\n");
        return false;
    }
    if (readRegisters(regs, _century, &century_raw) != 0) {
        IOLog("ACPIRTC: cannot read a stable RTC snapshot\n");
        return false;
    }
    if (cmos_decode(regs, _century != 0 ? century_raw : 0, &secs) != 0) {
        IOLog("ACPIRTC: RTC registers do not decode\n");
        return false;
    }
    {
        const int64_t days = secs / 86400;
        const int sod = (int)(secs % 86400);
        const int64_t d = days + 719468;
        const int64_t era = (d >= 0 ? d : d - 146096) / 146097;
        const unsigned doe = (unsigned)(d - era * 146097);
        const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
        const int64_t y = (int64_t)yoe + era * 400;
        const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
        const unsigned mp = (5 * doy + 2) / 153;
        const unsigned day = doy - (153 * mp + 2) / 5 + 1;
        const unsigned month = mp < 10 ? mp + 3 : mp - 9;
        const int year = (int)(y + (month <= 2));

        IOLog("ACPIRTC: %04d-%02u-%02uT%02d:%02d:%02dZ\n", year, month, day, sod / 3600,
              (sod % 3600) / 60, sod % 60);
    }
    IOService::publishResource("IORTC", this);
    return true;
}

void ACPIRTC::free(void)
{
    if (_lock) {
        IOSimpleLockFree(_lock);
        _lock = NULL;
    }
    super::free();
}

long ACPIRTC::getGMTTimeOfDay(void)
{
    uint8_t regs[14];
    uint8_t century_raw = 0;
    int64_t secs = 0;
    IOInterruptState state;
    int ok;

    if (!_lock)
        return 0;
    state = IOSimpleLockLockDisableInterrupt(_lock);
    ok = readRegisters(regs, _century, &century_raw);
    IOSimpleLockUnlockEnableInterrupt(_lock, state);
    if (ok != 0) {
        IOLog("ACPIRTC: clock read failed\n");
        return 0;
    }
    if (cmos_decode(regs, _century != 0 ? century_raw : 0, &secs) != 0) {
        IOLog("ACPIRTC: clock decode failed\n");
        return 0;
    }
    return (long)secs;
}

void ACPIRTC::setGMTTimeOfDay(long secs)
{
    uint8_t regs[14];
    uint8_t century_out = 0;
    uint8_t status_b;
    IOInterruptState state;

    if (!_lock)
        return;
    state = IOSimpleLockLockDisableInterrupt(_lock);
    status_b = cmos_read(CMOS_RTC_STATUS_B);
    if (cmos_encode((int64_t)secs, status_b, regs, &century_out) != 0) {
        IOSimpleLockUnlockEnableInterrupt(_lock, state);
        IOLog("ACPIRTC: time %ld out of range\n", secs);
        return;
    }
    cmos_write(CMOS_RTC_STATUS_B, (uint8_t)(status_b | CMOS_RTC_SET));
    cmos_write(CMOS_RTC_SECONDS, regs[CMOS_RTC_SECONDS]);
    cmos_write(CMOS_RTC_MINUTES, regs[CMOS_RTC_MINUTES]);
    cmos_write(CMOS_RTC_HOURS, regs[CMOS_RTC_HOURS]);
    cmos_write(0x06, regs[0x06]);
    cmos_write(CMOS_RTC_DAY, regs[CMOS_RTC_DAY]);
    cmos_write(CMOS_RTC_MONTH, regs[CMOS_RTC_MONTH]);
    cmos_write(CMOS_RTC_YEAR, regs[CMOS_RTC_YEAR]);
    if (_century != 0)
        cmos_write(_century, century_out);
    cmos_write(CMOS_RTC_STATUS_B, (uint8_t)(status_b & ~CMOS_RTC_SET));
    IOSimpleLockUnlockEnableInterrupt(_lock, state);
}

void ACPIRTC::setAlarmEnable(IOOptionBits message)
{
    uint8_t status_b;

    if (!_lock)
        return;
    status_b = cmos_read(CMOS_RTC_STATUS_B);
    if (status_b & CMOS_RTC_AIE)
        cmos_write(CMOS_RTC_STATUS_B, (uint8_t)(status_b & ~CMOS_RTC_AIE));
    if (message && !_alarmLogged) {
        _alarmLogged = true;
        IOLog("ACPIRTC: alarm interrupts need the I/O APIC\n");
    }
}
