/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef ACPIRTC_H
#define ACPIRTC_H

#include <IOKit/IOLocks.h>
#include <IOKit/rtc/IORTCController.h>

class ACPIRTC : public IORTC {
    OSDeclareDefaultStructors(ACPIRTC);

    IOSimpleLock *_lock;
    uint8_t _century;
    bool _alarmLogged;

    static int readRegisters(uint8_t regs[14], uint8_t century_idx, uint8_t *century_raw);
    static int waitReady(void);

  public:
    virtual bool start(IOService *provider) override;
    virtual void free(void) override;
    virtual long getGMTTimeOfDay(void) override;
    virtual void setGMTTimeOfDay(long secs) override;
    virtual void setAlarmEnable(IOOptionBits message) override;
};

#endif /* ACPIRTC_H */
