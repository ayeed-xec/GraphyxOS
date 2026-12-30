/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include <IOKit/IOLib.h>
#include <kern/debug.h>
#include <libkern/c++/OSData.h>
#include <libkern/c++/OSSymbol.h>

#include "ACPICPU.h"
#include "ACPICPUInterruptController.h"
#include "ACPIPlatformExpert.h"

extern "C" kern_return_t ml_processor_register(cpu_id_t cpu_id, uint32_t lapic_id,
                                               processor_t *processor_out, boolean_t boot_cpu,
                                               boolean_t start);
extern "C" boolean_t ml_set_interrupts_enabled(boolean_t enable);

#define super IOCPU
OSDefineMetaClassAndStructors(ACPICPU, IOCPU);

bool ACPICPU::start(IOService *provider)
{
    OSData *reg;
    const uint8_t *b;
    kern_return_t kr;

    if (!super::start(provider))
        return false;
    _pe = OSDynamicCast(ACPIPlatformExpert, getPlatform());
    if (!_pe) {
        IOLog("ACPICPU: platform is not ACPIPlatformExpert\n");
        return false;
    }
    reg = OSDynamicCast(OSData, provider->getProperty("reg"));
    if (!reg || reg->getLength() != 4) {
        IOLog("ACPICPU: CPU nub has no 4-byte reg property\n");
        return false;
    }
    b = (const uint8_t *)reg->getBytesNoCopy();
    _apicID =
        ((uint32_t)b[0] << 24) | ((uint32_t)b[1] << 16) | ((uint32_t)b[2] << 8) | (uint32_t)b[3];
    _bootCPU = provider->getProperty("boot-cpu") != NULL;

    kr = ml_processor_register((cpu_id_t)this, _apicID, &machProcessor, _bootCPU, FALSE);
    if (kr != KERN_SUCCESS) {
        IOLog("ACPICPU: CPU apic %u register failed (%d)\n", _apicID, kr);
        return false;
    }
    setCPUState(kIOCPUStateUninitalized);
    _pe->cpuRegistered(this);
    return true;
}

kern_return_t ACPICPU::startPhase2(void)
{
    processor_t proc = NULL;
    kern_return_t kr;

    kr = ml_processor_register((cpu_id_t)this, _apicID, &proc, _bootCPU, TRUE);
    if (kr == KERN_SUCCESS && proc)
        machProcessor = proc;
    return kr;
}

void ACPICPU::initCPU(bool boot)
{
    (void)boot;
    if (_pe && _pe->interruptController())
        _pe->interruptController()->enableCPUInterrupt(this);
    setCPUState(kIOCPUStateRunning);
    IOLog("ACPICPU: cpu %u apic %u up\n", (unsigned)getCPUNumber(), _apicID);
}

/*
 * xnu calls these on every processor it has started (kdp parking during a
 * panic, and cpu_halt on shutdown). A started processor is already running
 * xnu, so stopping it in place with interrupts off is all the platform has
 * to do; there is no firmware call to unplug a CPU on x86.
 */
void ACPICPU::quiesceCPU(void)
{
    ml_set_interrupts_enabled(FALSE);
    for (;;)
        __asm__ volatile("cli; hlt" ::: "memory");
}

void ACPICPU::haltCPU(void)
{
    ml_set_interrupts_enabled(FALSE);
    for (;;)
        __asm__ volatile("cli; hlt" ::: "memory");
}

kern_return_t ACPICPU::startCPU(vm_offset_t start_paddr, vm_offset_t arg_paddr)
{
    (void)start_paddr;
    (void)arg_paddr;
    return KERN_NOT_SUPPORTED;
}

const OSSymbol *ACPICPU::getCPUName(void)
{
    UInt32 n = getCPUNumber();
    char buf[16];
    static const char prefix[] = "Primary";
    char digits[10];
    int len = 0, d = 0;

    for (unsigned i = 0; i + 1 < sizeof(prefix); i++)
        buf[len++] = prefix[i];
    do {
        digits[d++] = (char)('0' + (n % 10));
        n /= 10;
    } while (n != 0);
    while (d > 0)
        buf[len++] = digits[--d];
    buf[len] = '\0';
    return OSSymbol::withCString(buf);
}
