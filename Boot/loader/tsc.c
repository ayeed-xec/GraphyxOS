// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
#include "tsc.h"

#define PPM 1000000ull

static uint64_t div_up(uint64_t numerator, uint64_t denominator)
{
    return numerator / denominator + (numerator % denominator != 0);
}

static uint32_t clamp_ppm(uint64_t ppm)
{
    return ppm > UINT32_MAX ? UINT32_MAX : (uint32_t)ppm;
}

// a * b / c without a 128-bit divide the freestanding loader cannot link:
// fails instead when the product leaves 64 bits.
static int mul_div(uint64_t a, uint64_t b, uint64_t c, uint64_t *out)
{
    if (c == 0 || (b != 0 && a > UINT64_MAX / b))
        return -1;
    *out = a * b / c;
    return 0;
}

int tsc_compute(const struct tsc_sample *start, const struct tsc_sample *end, uint64_t reference_hz,
                uint64_t reference_mask, uint64_t tsc_hz_known, int has_lapic,
                struct tsc_result *out)
{
    if (start->tsc_b < start->tsc_a || start->tsc_c < start->tsc_b || end->tsc_b < end->tsc_a ||
        end->tsc_c < end->tsc_b)
        return -1;

    out->tsc_error_ppm = 0;
    out->reference_ticks = 0;
    out->bus_hz = 0;
    out->bus_error_ppm = 0;
    if (reference_hz != 0) {
        // The reference was read somewhere inside [tsc_a, tsc_b]; the middle
        // is off by at most half the bracket, at each end of the window.
        uint64_t start_mid = start->tsc_a + (start->tsc_b - start->tsc_a) / 2;
        uint64_t end_mid = end->tsc_a + (end->tsc_b - end->tsc_a) / 2;
        uint64_t ticks = (end->reference - start->reference) & reference_mask;
        if (end_mid <= start_mid || ticks == 0)
            return -1;
        uint64_t tsc_delta = end_mid - start_mid;
        if (mul_div(tsc_delta, reference_hz, ticks, &out->tsc_hz) != 0 || out->tsc_hz == 0)
            return -1;
        uint64_t slack =
            div_up(start->tsc_b - start->tsc_a, 2) + div_up(end->tsc_b - end->tsc_a, 2);
        if (slack > UINT64_MAX / PPM)
            return -1;
        // One reference count of quantisation at each end.
        out->tsc_error_ppm = clamp_ppm(div_up(slack * PPM, tsc_delta) + div_up(2 * PPM, ticks));
        out->reference_ticks = ticks;
    }
    else {
        if (tsc_hz_known == 0)
            return -1;
        out->tsc_hz = tsc_hz_known;
    }

    if (has_lapic) {
        // The APIC count was read inside [tsc_b, tsc_c], and it counts down.
        uint64_t start_mid = start->tsc_b + (start->tsc_c - start->tsc_b) / 2;
        uint64_t end_mid = end->tsc_b + (end->tsc_c - end->tsc_b) / 2;
        if (end_mid <= start_mid || start->lapic <= end->lapic)
            return -1;
        uint64_t tsc_delta = end_mid - start_mid;
        uint64_t counts = (uint64_t)start->lapic - end->lapic;
        if (mul_div(counts, out->tsc_hz, tsc_delta, &out->bus_hz) != 0 || out->bus_hz == 0)
            return -1;
        uint64_t slack =
            div_up(start->tsc_c - start->tsc_b, 2) + div_up(end->tsc_c - end->tsc_b, 2);
        if (slack > UINT64_MAX / PPM)
            return -1;
        out->bus_error_ppm = clamp_ppm((uint64_t)out->tsc_error_ppm +
                                       div_up(slack * PPM, tsc_delta) + div_up(2 * PPM, counts));
    }
    return 0;
}

#if defined(__x86_64__)
// ACPI 6.5, 4.8.3.3: the PM timer runs at 3.579545 MHz.
#define PM_TIMER_HZ 3579545ull
// IA-PC HPET 1.0a, 2.3.4 to 2.3.9: registers and the longest period allowed.
#define HPET_CAPABILITIES 0x000u
#define HPET_CONFIGURATION 0x010u
#define HPET_MAIN_COUNTER 0x0f0u
#define HPET_ENABLE_CNF 1u
#define HPET_MAX_PERIOD_FS 0x05f5e100u
#define FEMTOSECONDS_PER_SECOND 1000000000000000ull
// Intel SDM vol. 3, 11.4 and 11.12: the APIC base MSR, the xAPIC register
// page, and the same registers as MSRs in x2APIC mode.
#define MSR_APIC_BASE 0x1bu
#define APIC_BASE_X2APIC (1u << 10)
#define APIC_BASE_ENABLE (1u << 11)
#define MSR_X2APIC 0x800u
#define LAPIC_LVT_TIMER 0x320u
#define LAPIC_INITIAL_COUNT 0x380u
#define LAPIC_CURRENT_COUNT 0x390u
#define LAPIC_DIVIDE 0x3e0u
#define LAPIC_LVT_MASKED 0x00010000u
#define LAPIC_DIVIDE_BY_1 0xbu
// The window: a twentieth of a second, the best of a few brackets at each end.
#define WINDOW_DIVISOR 20u
#define BRACKET_TRIES 8
#define POLL_LIMIT (1u << 28)

static void read_cpuid(uint32_t leaf, uint32_t subleaf, uint32_t regs[4])
{
    __asm__ volatile("cpuid"
                     : "=a"(regs[0]), "=b"(regs[1]), "=c"(regs[2]), "=d"(regs[3])
                     : "a"(leaf), "c"(subleaf));
}

static uint64_t read_msr(uint32_t msr)
{
    uint32_t lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
    return ((uint64_t)hi << 32) | lo;
}

static void write_msr(uint32_t msr, uint64_t value)
{
    __asm__ volatile("wrmsr" : : "c"(msr), "a"((uint32_t)value), "d"((uint32_t)(value >> 32)));
}

static uint32_t port_read32(uint16_t port)
{
    uint32_t value;
    __asm__ volatile("inl %1, %0" : "=a"(value) : "Nd"(port) : "memory");
    return value;
}

static uint32_t mmio_load32(uint64_t address)
{
    return *(volatile uint32_t *)(uintptr_t)address;
}

static void mmio_store32(uint64_t address, uint32_t value)
{
    *(volatile uint32_t *)(uintptr_t)address = value;
}

struct local_apic {
    int x2apic;
    uint64_t base;
};

static uint32_t lapic_read(const struct local_apic *lapic, uint32_t reg)
{
    if (lapic->x2apic)
        return (uint32_t)read_msr(MSR_X2APIC + (reg >> 4));
    return mmio_load32(lapic->base + reg);
}

static void lapic_write(const struct local_apic *lapic, uint32_t reg, uint32_t value)
{
    if (lapic->x2apic)
        write_msr(MSR_X2APIC + (reg >> 4), value);
    else
        mmio_store32(lapic->base + reg, value);
}

static int lapic_find(struct local_apic *lapic)
{
    uint32_t regs[4];
    read_cpuid(1, 0, regs);
    if (((regs[3] >> 9) & 1) == 0)
        return 0;
    uint64_t base = read_msr(MSR_APIC_BASE);
    if ((base & APIC_BASE_ENABLE) == 0)
        return 0;
    lapic->x2apic = (base & APIC_BASE_X2APIC) != 0;
    lapic->base = base & 0x000ffffffffff000ull;
    return 1;
}

void tsc_plan(const struct efi_system_table *st, struct tsc_plan *plan)
{
    uint32_t regs[4];
    struct local_apic lapic;

    plan->source = TSC_SOURCE_NONE;
    plan->timer.kind = ACPI_TIMER_NONE;
    plan->reference_hz = 0;
    plan->cpuid_hz = 0;
    plan->art_hz = 0;
    plan->has_lapic = lapic_find(&lapic);

    read_cpuid(0, 0, regs);
    uint32_t max_leaf = regs[0];
    uint64_t cpuid15_hz = 0;
    uint64_t cpuid16_hz = 0;
    if (max_leaf >= 0x15) {
        // Intel SDM vol. 2, CPUID leaf 15H: TSC = ECX * EBX / EAX when all
        // three are enumerated.
        read_cpuid(0x15, 0, regs);
        if (regs[0] != 0 && regs[1] != 0 && regs[2] != 0) {
            plan->art_hz = regs[2];
            cpuid15_hz = (uint64_t)regs[2] * regs[1] / regs[0];
        }
    }
    if (max_leaf >= 0x16) {
        // Leaf 16H: EAX[15:0] is the processor base frequency in MHz.
        read_cpuid(0x16, 0, regs);
        cpuid16_hz = (uint64_t)(regs[0] & 0xffffu) * 1000000ull;
    }

    if (acpi_pm_timer(st, &plan->timer)) {
        plan->source = TSC_SOURCE_PM_TIMER;
        plan->reference_hz = PM_TIMER_HZ;
    }
    else if (acpi_hpet(st, &plan->timer)) {
        uint32_t period = mmio_load32(plan->timer.address + HPET_CAPABILITIES + 4);
        if (period != 0 && period <= HPET_MAX_PERIOD_FS) {
            plan->source = TSC_SOURCE_HPET;
            plan->reference_hz = FEMTOSECONDS_PER_SECOND / period;
        }
    }
    if (plan->source == TSC_SOURCE_NONE && cpuid15_hz != 0) {
        plan->source = TSC_SOURCE_CPUID_15;
        plan->cpuid_hz = cpuid15_hz;
    }
    if (plan->source == TSC_SOURCE_NONE && cpuid16_hz != 0) {
        plan->source = TSC_SOURCE_CPUID_16;
        plan->cpuid_hz = cpuid16_hz;
    }
}

static uint64_t reference_read(const struct tsc_plan *plan)
{
    switch (plan->timer.kind) {
    case ACPI_TIMER_PM_IO:
        return port_read32((uint16_t)plan->timer.address);
    case ACPI_TIMER_PM_MEMORY:
        return mmio_load32(plan->timer.address);
    case ACPI_TIMER_HPET:
        return mmio_load32(plan->timer.address + HPET_MAIN_COUNTER);
    default:
        return 0;
    }
}

// The tightest of a few brackets: a read that an interrupt-like delay (SMM, a
// descheduled virtual CPU) stretched is wider than its neighbours and loses.
static void sample(const struct tsc_plan *plan, const struct local_apic *lapic,
                   struct tsc_sample *best)
{
    uint64_t best_width = UINT64_MAX;
    for (int i = 0; i < BRACKET_TRIES; i++) {
        struct tsc_sample s;
        s.tsc_a = read_tsc();
        s.reference = reference_read(plan);
        s.tsc_b = read_tsc();
        s.lapic = plan->has_lapic ? lapic_read(lapic, LAPIC_CURRENT_COUNT) : 0;
        s.tsc_c = read_tsc();
        uint64_t width = s.tsc_c - s.tsc_a;
        if (width < best_width) {
            best_width = width;
            *best = s;
        }
    }
}

int tsc_calibrate(const struct tsc_plan *plan, struct tsc_result *out)
{
    struct local_apic lapic = {0, 0};
    uint64_t mask = plan->timer.bits == 24 ? 0xffffffull : 0xffffffffull;
    int measured = plan->source == TSC_SOURCE_PM_TIMER || plan->source == TSC_SOURCE_HPET;

    out->source = plan->source;
    out->tsc_hz = 0;
    out->tsc_error_ppm = 0;
    out->bus_hz = 0;
    out->bus_error_ppm = 0;
    out->reference_ticks = 0;
    if (plan->source == TSC_SOURCE_NONE)
        return -1;
    if (plan->has_lapic && !lapic_find(&lapic))
        return -1;

    uint32_t hpet_config = 0;
    if (plan->source == TSC_SOURCE_HPET) {
        hpet_config = mmio_load32(plan->timer.address + HPET_CONFIGURATION);
        if ((hpet_config & HPET_ENABLE_CNF) == 0)
            mmio_store32(plan->timer.address + HPET_CONFIGURATION, hpet_config | HPET_ENABLE_CNF);
    }
    uint32_t lvt = 0, divide = 0;
    if (plan->has_lapic) {
        // A masked one-shot from the top of the counter: at divide-by-1 it
        // counts the bus clock and cannot interrupt.
        lvt = lapic_read(&lapic, LAPIC_LVT_TIMER);
        divide = lapic_read(&lapic, LAPIC_DIVIDE);
        lapic_write(&lapic, LAPIC_LVT_TIMER, LAPIC_LVT_MASKED);
        lapic_write(&lapic, LAPIC_DIVIDE, LAPIC_DIVIDE_BY_1);
        lapic_write(&lapic, LAPIC_INITIAL_COUNT, 0xffffffffu);
    }

    struct tsc_sample start, end;
    int stuck = 0;
    sample(plan, &lapic, &start);
    if (measured) {
        uint64_t target = plan->reference_hz / WINDOW_DIVISOR;
        uint32_t polls = 0;
        while (((reference_read(plan) - start.reference) & mask) < target) {
            if (++polls == POLL_LIMIT) {
                stuck = 1;
                break;
            }
        }
    }
    else {
        uint64_t target = plan->cpuid_hz / WINDOW_DIVISOR;
        while (read_tsc() - start.tsc_c < target)
            ;
    }
    sample(plan, &lapic, &end);

    if (plan->has_lapic) {
        // Leave the timer stopped and masked, with the divider the firmware
        // had: the kernel programs its own.
        lapic_write(&lapic, LAPIC_INITIAL_COUNT, 0);
        lapic_write(&lapic, LAPIC_DIVIDE, divide);
        lapic_write(&lapic, LAPIC_LVT_TIMER, lvt | LAPIC_LVT_MASKED);
    }
    if (plan->source == TSC_SOURCE_HPET && (hpet_config & HPET_ENABLE_CNF) == 0)
        mmio_store32(plan->timer.address + HPET_CONFIGURATION, hpet_config);
    if (stuck)
        return -1;

    if (tsc_compute(&start, &end, measured ? plan->reference_hz : 0, mask, plan->cpuid_hz,
                    plan->has_lapic, out) != 0)
        return -1;
    if (plan->source == TSC_SOURCE_CPUID_16) {
        // The leaf rounds to a megahertz.
        out->tsc_error_ppm = clamp_ppm(div_up(500000ull * PPM, out->tsc_hz));
        out->bus_error_ppm = clamp_ppm((uint64_t)out->bus_error_ppm + out->tsc_error_ppm);
    }
    return 0;
}
#endif
