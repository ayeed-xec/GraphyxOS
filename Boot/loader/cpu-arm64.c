// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
#include "cpu-arm64.h"

#include "util.h"

// Arm DEN 0022, Power State Coordination Interface.
#define PSCI_CPU_ON 0xc4000003u
#define PSCI_AFFINITY_INFO 0xc4000004u
#define PSCI_AFFINITY_OFF 1

// The largest line a cache may write back (CTR_EL0.CWG): two processors that
// share one, one of them with its caches off, would overwrite each other.
#define MAILBOX_STRIDE 2048u
#define PROBE_SECONDS 2u

// cpu-stub-arm64.S reads and writes this by offset.
struct mailbox {
    uint64_t level;   // CurrentEL, once the processor runs; it is never 0
    uint64_t use_smc; // how the stub calls PSCI
};
_Static_assert(__builtin_offsetof(struct mailbox, use_smc) == 8, "cpu-stub-arm64.S");

extern const uint8_t cpu_stub[], cpu_stub_end[];

static int32_t psci(int use_smc, uint32_t function, uint64_t a1, uint64_t a2, uint64_t a3)
{
    register uint64_t x0 __asm__("x0") = function;
    register uint64_t x1 __asm__("x1") = a1;
    register uint64_t x2 __asm__("x2") = a2;
    register uint64_t x3 __asm__("x3") = a3;

    // The SMC Calling Convention lets the callee change x4 to x17.
    if (use_smc)
        __asm__ volatile("smc #0"
                         : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3)
                         :
                         : "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11", "x12", "x13", "x14",
                           "x15", "x16", "x17", "memory");
    else
        __asm__ volatile("hvc #0"
                         : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3)
                         :
                         : "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11", "x12", "x13", "x14",
                           "x15", "x16", "x17", "memory");
    return (int32_t)x0;
}

static uint64_t ticks(void)
{
    uint64_t now;
    __asm__ volatile("isb\n\tmrs %0, cntvct_el0" : "=r"(now)::"memory");
    return now;
}

// The stub writes with its caches off, so what a cache here holds is old.
static uint64_t mailbox_level(const struct mailbox *box)
{
    __asm__ volatile("dc ivac, %0\n\tdsb sy" ::"r"(box) : "memory");
    return *(const volatile uint64_t *)&box->level;
}

void arm64_flush(uint64_t start, uint64_t end)
{
    uint64_t ctr;
    __asm__ volatile("mrs %0, ctr_el0" : "=r"(ctr));
    uint64_t line = 4ull << ((ctr >> 16) & 0xf);
    for (uint64_t addr = start & ~(line - 1); addr < end; addr += line)
        __asm__ volatile("dc civac, %0" ::"r"(addr) : "memory");
    __asm__ volatile("dsb sy" ::: "memory");
    __asm__ volatile("ic iallu" ::: "memory");
    __asm__ volatile("dsb sy" ::: "memory");
    __asm__ volatile("isb" ::: "memory");
}

static void probe(struct arm64_platform *p, uint64_t stub, struct mailbox *const *boxes)
{
    int use_smc = streq(p->psci_method, "smc");
    uint64_t hz, deadline;
    uint32_t left = 0;
    uint8_t waiting[ARM64_CPU_NODES];

    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(hz));
    deadline = ticks() + PROBE_SECONDS * hz;
    for (uint32_t i = 0; i < p->cpu_count; i++) {
        struct arm64_cpu *cpu = &p->cpus[i];
        waiting[i] = 0;
        if (boxes[i] == 0)
            continue;
        cpu->psci_error =
            psci(use_smc, PSCI_CPU_ON, cpu->mpidr, stub, (uint64_t)(uintptr_t)boxes[i]);
        if (cpu->psci_error != 0) {
            cpu->fault = ARM64_CPU_REFUSED;
            continue;
        }
        cpu->fault = ARM64_CPU_SILENT; // until it has reported
        waiting[i] = 1;
        left++;
    }
    while (left != 0 && ticks() < deadline)
        for (uint32_t i = 0; i < p->cpu_count; i++) {
            struct arm64_cpu *cpu = &p->cpus[i];
            uint64_t level = waiting[i] ? mailbox_level(boxes[i]) : 0;
            // The kernel's CPU_ON needs it off, not on its way there.
            if (level == 0 ||
                psci(use_smc, PSCI_AFFINITY_INFO, cpu->mpidr, 0, 0) != PSCI_AFFINITY_OFF)
                continue;
            cpu->fault = level == 1u << 2 ? ARM64_CPU_OK : ARM64_CPU_LEVEL;
            waiting[i] = 0;
            left--;
        }
}

static void report(const struct arm64_platform *p)
{
    static const char *const why[] = {
        [ARM64_CPU_OK] = " ok\n",
        [ARM64_CPU_STATUS] = " left out: its node is not okay\n",
        [ARM64_CPU_METHOD] = " left out: it does not start through PSCI\n",
        [ARM64_CPU_RANGE] = " left out: the board has no place for its affinity\n",
        [ARM64_CPU_DUPLICATE] = " left out: its affinity is there already\n",
        [ARM64_CPU_REFUSED] = " left out: refused, PSCI ",
        [ARM64_CPU_SILENT] = " left out: silent\n",
        [ARM64_CPU_LEVEL] = " left out: it does not start at EL1\n",
        [ARM64_CPU_NO_PROBE] = " left out: no memory to test it\n",
    };
    for (uint32_t i = 0; i < p->cpu_count; i++) {
        const struct arm64_cpu *cpu = &p->cpus[i];
        serial_puts("LOADER cpu ");
        serial_hex64(cpu->mpidr);
        serial_puts(i == p->boot_cpu ? " boot\n" : why[cpu->fault]);
        if (cpu->fault == ARM64_CPU_REFUSED) {
            serial_hex16((uint32_t)cpu->psci_error);
            serial_puts("\n");
        }
    }
    if (p->cpu_nodes != p->cpu_count) {
        serial_puts("LOADER cpu nodes not looked at: ");
        serial_hex16(p->cpu_nodes - p->cpu_count);
        serial_puts("\n");
    }
}

void cpu_arm64_probe(struct efi_boot_services *bs, uint64_t below, struct arm64_platform *platform)
{
    struct mailbox *boxes[ARM64_CPU_NODES];
    uint32_t count = 0;

    for (uint32_t i = 0; i < platform->cpu_count; i++) {
        boxes[i] = 0;
        if (i != platform->boot_cpu && platform->cpus[i].fault == ARM64_CPU_OK)
            count++;
    }
    if (count != 0) {
        // The stub in the first page, the mailboxes in the ones after it.
        uint64_t bytes = EFI_PAGE_SIZE + (uint64_t)count * MAILBOX_STRIDE;
        uint64_t stub = below - 1;
        int have = below != 0 && bs->allocate_pages(EFI_ALLOCATE_MAX_ADDRESS, EfiReservedMemoryType,
                                                    EFI_SIZE_TO_PAGES(bytes), &stub) == EFI_SUCCESS;
        uint64_t box = stub + EFI_PAGE_SIZE;
        if (have) {
            fill_bytes((void *)(uintptr_t)stub, 0, bytes);
            copy_bytes((void *)(uintptr_t)stub, cpu_stub, (uint64_t)(cpu_stub_end - cpu_stub));
        }
        for (uint32_t i = 0; i < platform->cpu_count; i++) {
            if (i == platform->boot_cpu || platform->cpus[i].fault != ARM64_CPU_OK)
                continue;
            if (!have) {
                platform->cpus[i].fault = ARM64_CPU_NO_PROBE;
                continue;
            }
            boxes[i] = (struct mailbox *)(uintptr_t)box;
            boxes[i]->use_smc = (uint64_t)streq(platform->psci_method, "smc");
            box += MAILBOX_STRIDE;
        }
        if (have) {
            // From here on only the stub writes to a mailbox.
            arm64_flush(stub, stub + bytes);
            probe(platform, stub, boxes);
        }
    }
    report(platform);
}
