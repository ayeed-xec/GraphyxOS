/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef PL031RTC_H
#define PL031RTC_H

#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/rtc/IORTCController.h>

/* The PL031 real-time clock (Arm DDI 0224): seconds since the epoch, UTC. */
class PL031RTC : public IORTC {
    OSDeclareDefaultStructors(PL031RTC);

    IOMemoryMap *_map;
    volatile uint8_t *_regs;

  public:
    virtual bool start(IOService *provider) override;
    virtual void free(void) override;
    virtual long getGMTTimeOfDay(void) override;
    virtual void setGMTTimeOfDay(long secs) override;
    virtual void setAlarmEnable(IOOptionBits message) override;
};

#endif /* PL031RTC_H */
