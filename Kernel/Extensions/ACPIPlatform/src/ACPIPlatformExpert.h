/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef ACPIPLATFORM_EXPERT_H
#define ACPIPLATFORM_EXPERT_H

#include <IOKit/IOLocks.h>
#include <IOKit/IOPlatformExpert.h>
#include <kern/clock.h>

#include "../include/acpi_tables.h"

class ACPICPU;
class ACPICPUInterruptController;
class EFINVRAM;
class IORTC;
class IOTimerEventSource;
class IOWorkLoop;

class ACPIPlatformExpert : public IODTPlatformExpert {
    OSDeclareDefaultStructors(ACPIPlatformExpert);

    struct acpi_platform _acpi;
    ACPICPUInterruptController *_cpuIC;
    IOLock *_cpuLock;
    OSArray *_cpus;
    uint32_t _registered;
    uint32_t _bootAPICID;
    IOWorkLoop *_workLoop;
    IOTimerEventSource *_timer;
    bool _phase2;
    uint32_t _waited; /* the timer's own: how often it fired */
    IOService *_root;
    EFINVRAM *_nvram;

    static int mapTable(uint64_t phys, uint64_t len, struct acpi_map *out);
    static uint64_t findRSDP(IOService *provider);
    static uint32_t bspAPICID(void);
    static void timerFired(OSObject *owner, IOTimerEventSource *sender);
    void publishCPUNub(const struct acpi_cpu *cpu, bool boot);
    void publishRTCNub(void);
    void publishDevices(void);

  public:
    virtual IOService *probe(IOService *provider, SInt32 *score) override;
    virtual bool start(IOService *provider) override;
    virtual bool configure(IOService *provider) override;
    virtual void free(void) override;
    virtual IOReturn callPlatformFunction(const OSSymbol *functionName, bool waitForFunction,
                                          void *param1, void *param2, void *param3,
                                          void *param4) override;
    using IODTPlatformExpert::callPlatformFunction;
    virtual const char *deleteList(void) override;
    virtual const char *excludeList(void) override;
    virtual void getUTCTimeOfDay(clock_sec_t *secs, clock_nsec_t *nsecs) override;
    virtual void setUTCTimeOfDay(clock_sec_t secs, clock_nsec_t nsecs) override;
    virtual int haltRestart(unsigned int type) override;
    virtual bool getMachineName(char *name, int maxLength) override;

    void cpuRegistered(ACPICPU *cpu);
    void startPhase2(void);
    ACPICPUInterruptController *interruptController(void) const { return _cpuIC; }
    const struct acpi_platform *acpi(void) const { return &_acpi; }
};

#endif /* ACPIPLATFORM_EXPERT_H */
