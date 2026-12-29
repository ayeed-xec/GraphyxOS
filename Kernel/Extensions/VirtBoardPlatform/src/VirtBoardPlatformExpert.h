/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef VIRTBOARD_PLATFORM_EXPERT_H
#define VIRTBOARD_PLATFORM_EXPERT_H

#include <IOKit/IOPlatformExpert.h>
#include <kern/clock.h>

#include "virtboard.h"

/*
 * The platform expert of the VIRTBOARD board (QEMU virt, design-arm64-board.md
 * 4.6): matches the device tree root "graphyx,virtboard", publishes the CPU nubs
 * and the /arm-io devices, forwards the time of day to the IORTC and halts or
 * restarts through PSCI.
 */
class VirtBoardPlatformExpert : public IODTPlatformExpert {
    OSDeclareDefaultStructors(VirtBoardPlatformExpert);

    enum virtboard_conduit _psci;

    class GICv3ITS *copyMessagedController(void);

  public:
    virtual bool start(IOService *provider) override;
    virtual bool configure(IOService *provider) override;
    virtual const char *deleteList(void) override;
    virtual const char *excludeList(void) override;
    virtual void getUTCTimeOfDay(clock_sec_t *secs, clock_nsec_t *nsecs) override;
    virtual void setUTCTimeOfDay(clock_sec_t secs, clock_nsec_t nsecs) override;
    virtual int haltRestart(unsigned int type) override;
    virtual IOReturn callPlatformFunction(const OSSymbol *functionName, bool waitForFunction,
                                          void *param1, void *param2, void *param3,
                                          void *param4) override;
    using IODTPlatformExpert::callPlatformFunction;
};

#endif /* VIRTBOARD_PLATFORM_EXPERT_H */
