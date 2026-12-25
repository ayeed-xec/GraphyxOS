// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
#ifndef LOADER_TSC_H
#define LOADER_TSC_H

#include <stdint.h>

#include "acpi.h"

/*
 * The two frequencies x86_64 XNU's time base rests on (osfmk/i386/tsc.c):
 * the TSC's, and the "bus" frequency, which is the clock the local APIC timer
 * counts (rtc_lapic_set_timer converts deadlines with it). The loader
 * measures both and publishes them in /efi/platform as TSCFrequency and
 * FSBFrequency (Docs/BootArgs.md).
 *
 * The TSC is measured against a counter of known frequency that the firmware
 * describes in ACPI: the PM timer, else the HPET. Each reading of the
 * reference is bracketed by two TSC reads, so the time of the reading is
 * known to within half the bracket, and the reference itself is known to
 * within one count; the result carries the bound those two give. It does not
 * include the reference oscillator's own tolerance, which no measurement on
 * the machine can see. Where no reference exists, CPUID leaf 15H (crystal
 * frequency and TSC ratio) or, failing that, leaf 16H (base frequency in MHz)
 * supplies the figure the processor states for itself.
 */
enum tsc_source {
    TSC_SOURCE_NONE = 0,
    TSC_SOURCE_PM_TIMER = 1,
    TSC_SOURCE_HPET = 2,
    TSC_SOURCE_CPUID_15 = 3,
    TSC_SOURCE_CPUID_16 = 4
};

struct tsc_plan {
    enum tsc_source source;
    struct acpi_timer timer; // for the two measured sources
    uint64_t reference_hz;   // HPET: derived from its period register
    uint64_t cpuid_hz;       // for the two CPUID sources
    uint64_t art_hz;         // CPUID.15H:ECX when the leaf is complete, else 0
    int has_lapic;           // a local APIC that is enabled
};

struct tsc_result {
    enum tsc_source source;
    uint64_t tsc_hz;
    uint32_t tsc_error_ppm; // bound on the measurement; 0 for a CPUID figure
    uint64_t bus_hz;        // 0 when there is no local APIC to measure
    uint32_t bus_error_ppm;
    uint64_t reference_ticks;
};

// One bracketed observation: TSC, reference, TSC, local APIC count, TSC.
struct tsc_sample {
    uint64_t tsc_a;
    uint64_t reference;
    uint64_t tsc_b;
    uint32_t lapic; // current-count register: counts down
    uint64_t tsc_c;
};

/*
 * The arithmetic, apart from the hardware so the host test can drive it:
 * frequencies and error bounds from the observations at the two ends of the
 * window. reference_hz is 0 when the window was timed by a TSC of known
 * frequency (tsc_hz_known); has_lapic 0 leaves the bus fields zero. Returns
 * 0, or -1 when the observations cannot give a frequency (a counter that did
 * not advance, or a product that does not fit 64 bits).
 */
int tsc_compute(const struct tsc_sample *start, const struct tsc_sample *end, uint64_t reference_hz,
                uint64_t reference_mask, uint64_t tsc_hz_known, int has_lapic,
                struct tsc_result *out);

#if defined(__x86_64__)
// Decides, while the firmware's tables can still be read, how the TSC will be
// calibrated. Touches no hardware besides CPUID and the APIC base MSR.
void tsc_plan(const struct efi_system_table *st, struct tsc_plan *plan);

// Runs the plan. Call after ExitBootServices with interrupts off: it programs
// the local APIC timer and may start the HPET, both of which the firmware owns
// until then. Returns 0, or -1 when the plan has no source or a counter stood
// still.
int tsc_calibrate(const struct tsc_plan *plan, struct tsc_result *out);

static inline uint64_t read_tsc(void)
{
    uint32_t lo, hi;
    __asm__ volatile("lfence; rdtsc" : "=a"(lo), "=d"(hi));
    return ((uint64_t)hi << 32) | lo;
}
#endif

#endif
