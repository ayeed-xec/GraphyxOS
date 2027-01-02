// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
#include "adt-arm64.h"

#include <stddef.h>

uint32_t arm64_intid(uint32_t type, uint32_t number)
{
    // Devicetree binding arm,gic-v3: type 0 is an SPI (INTID 32 + n), 1 a PPI
    // (INTID 16 + n).
    return type == 1 ? 16u + number : 32u + number;
}

static void copy_string(char *dst, uint32_t cap, const uint8_t *src, uint32_t len)
{
    uint32_t n = 0;
    while (src != NULL && n + 1 < cap && n < len && src[n] != '\0') {
        dst[n] = (char)src[n];
        n++;
    }
    dst[n] = '\0';
}

// The first interrupt of `node` as a GIC INTID in *intid; -1 when it has
// none (0 would read as SGI 0, the IPI).
static int first_intid(const struct fdt *fdt, int node, uint32_t *intid)
{
    uint32_t len = 0;
    const uint8_t *p = fdt_prop(fdt, node, "interrupts", &len);
    if (p == NULL || len < 8)
        return -1;
    *intid = arm64_intid(fdt_be32(p), fdt_be32(p + 4));
    return 0;
}

static int device(const struct fdt *fdt, const char *compatible, uint64_t *base, uint64_t *size)
{
    int node = fdt_compatible(fdt, -1, compatible);
    if (node < 0 || fdt_reg(fdt, node, 0, base, size) != 0)
        return FDT_ERR;
    return node;
}

static uint64_t cells(const uint8_t *p, uint32_t count)
{
    uint64_t value = 0;
    for (uint32_t i = 0; i < count; i++)
        value = value << 32 | fdt_be32(p + i * 4);
    return value;
}

static int prop_is(const struct fdt *fdt, int node, const char *name, const char *want)
{
    uint32_t len = 0, n = 0;
    const uint8_t *p = fdt_prop(fdt, node, name, &len);
    if (p == NULL)
        return 0;
    while (want[n] != '\0')
        n++;
    if (len != n + 1)
        return 0;
    for (uint32_t i = 0; i <= n; i++)
        if (p[i] != (uint8_t)want[i])
            return 0;
    return 1;
}

static enum arm64_cpu_fault cpu_fault(const struct fdt *fdt, int node, uint64_t mpidr,
                                      const struct arm64_platform *p)
{
    uint32_t len = 0;
    if (fdt_prop(fdt, node, "status", &len) != NULL && !prop_is(fdt, node, "status", "okay") &&
        !prop_is(fdt, node, "status", "ok"))
        return ARM64_CPU_STATUS;
    if ((mpidr & ~ARM64_CPU_AFFINITY) != 0)
        return ARM64_CPU_RANGE;
    for (uint32_t i = 0; i < p->cpu_count; i++)
        if (p->cpus[i].fault == ARM64_CPU_OK && p->cpus[i].mpidr == mpidr)
            return ARM64_CPU_DUPLICATE;
    return ARM64_CPU_OK;
}

// The processors, by the Devicetree binding arm,cpus: reg is the affinity
// fields of MPIDR_EL1, and enable-method how one that is off starts.
static int cpus_from_fdt(const struct fdt *fdt, uint64_t boot_mpidr, struct arm64_platform *out)
{
    int cpus = fdt_path(fdt, "/cpus");
    int boot_found = 0;

    if (cpus < 0)
        return ARM64_FDT_NO_CPU;
    boot_mpidr &= ARM64_MPIDR_AFFINITY;
    for (int node = fdt_child(fdt, cpus, "cpu@"); node >= 0;
         node = fdt_next_child(fdt, cpus, node, "cpu@")) {
        uint64_t mpidr = 0, unused = 0;
        if (fdt_reg(fdt, node, 0, &mpidr, &unused) != 0)
            return ARM64_FDT_NO_CPU;
        out->cpu_nodes++;
        int boot = mpidr == boot_mpidr && !boot_found;
        if (out->cpu_count == ARM64_CPU_NODES) {
            if (boot)
                return ARM64_FDT_BOOT_CPU;
            continue;
        }
        struct arm64_cpu *cpu = &out->cpus[out->cpu_count];
        cpu->mpidr = mpidr;
        cpu->fault = cpu_fault(fdt, node, mpidr, out);
        if (boot) {
            // It runs, so how it would start does not matter.
            if (cpu->fault != ARM64_CPU_OK)
                return ARM64_FDT_BOOT_CPU;
            out->boot_cpu = out->cpu_count;
            boot_found = 1;
        }
        else if (cpu->fault == ARM64_CPU_OK && !prop_is(fdt, node, "enable-method", "psci"))
            cpu->fault = ARM64_CPU_METHOD;
        out->cpu_count++;
    }
    if (out->cpu_nodes == 0)
        return ARM64_FDT_NO_CPU;
    return boot_found ? ARM64_FDT_OK : ARM64_FDT_BOOT_CPU;
}

// The PCI host bridge, by the Devicetree bindings pci-host-ecam-generic and
// pci-msi. A machine without one is no error.
static int pci_from_fdt(const struct fdt *fdt, struct arm64_platform *out)
{
    struct pci_host *host = &out->pci;
    int node = fdt_compatible(fdt, -1, "pci-host-ecam-generic");
    uint32_t len = 0, parent_cells = 0, unused = 0;

    if (node < 0)
        return 0;
    if (fdt_reg(fdt, node, 0, &host->ecam, &host->ecam_size) != 0)
        return -1;
    const uint8_t *p = fdt_prop(fdt, node, "linux,pci-domain", &len);
    host->segment = p != NULL && len == 4 ? fdt_be32(p) : 0;
    p = fdt_prop(fdt, node, "bus-range", &len);
    host->bus_end = 255;
    if (p != NULL) {
        if (len != 8)
            return -1;
        host->bus_start = fdt_be32(p);
        host->bus_end = fdt_be32(p + 4);
    }
    if (host->bus_end > 255 || host->bus_start > host->bus_end ||
        host->ecam_size < (uint64_t)(host->bus_end - host->bus_start + 1) << 20)
        return -1;

    // {space, PCI address (2)} {CPU address (the parent's cells)} {size (2)}
    fdt_cells(fdt, node, &parent_cells, &unused);
    p = fdt_prop(fdt, node, "ranges", &len);
    uint32_t stride = (5 + parent_cells) * 4;
    if (p == NULL || parent_cells < 1 || parent_cells > 2 || len == 0 || len % stride != 0)
        return -1;
    for (; len != 0; p += stride, len -= stride)
        if (pci_add_window(host, fdt_be32(p) & (PCI_SPACE_MASK | PCI_SPACE_PREFETCH),
                           cells(p + 4, 2), cells(p + 12, parent_cells),
                           cells(p + 12 + parent_cells * 4, 2)) != 0)
            return -1;

    p = fdt_prop(fdt, node, "msi-map", &len);
    if (p != NULL && len == 16) {
        host->msi_map[0] = fdt_be32(p);
        host->msi_map[1] = ADT_PHANDLE_GIC; // its ITS is a range of the GIC's node
        host->msi_map[2] = fdt_be32(p + 8);
        host->msi_map[3] = fdt_be32(p + 12);
    }
    return 0;
}

int arm64_platform_from_fdt(const struct fdt *fdt, uint64_t boot_mpidr, struct arm64_platform *out)
{
    uint32_t len = 0;
    for (uint32_t i = 0; i < sizeof(*out); i++)
        ((uint8_t *)out)[i] = 0;

    int memory = fdt_path(fdt, "/memory");
    if (memory < 0 || fdt_reg(fdt, memory, 0, &out->ram_base, &out->ram_size) != 0 ||
        out->ram_size == 0)
        return ARM64_FDT_NO_MEMORY;

    int gic = fdt_compatible(fdt, -1, "arm,gic-v3");
    if (gic < 0 || fdt_reg(fdt, gic, 0, &out->gicd, &out->gicd_size) != 0 ||
        fdt_reg(fdt, gic, 1, &out->gicr, &out->gicr_size) != 0)
        return ARM64_FDT_NO_GIC;
    if (device(fdt, "arm,gic-v3-its", &out->its, &out->its_size) < 0)
        out->its = out->its_size = 0;

    int uart = device(fdt, "arm,pl011", &out->uart, &out->uart_size);
    if (uart < 0)
        return ARM64_FDT_NO_UART;
    if (first_intid(fdt, uart, &out->uart_intid) != 0)
        return ARM64_FDT_NO_INTERRUPT;

    int rtc = device(fdt, "arm,pl031", &out->rtc, &out->rtc_size);
    if (rtc < 0)
        return ARM64_FDT_NO_RTC;
    if (first_intid(fdt, rtc, &out->rtc_intid) != 0)
        return ARM64_FDT_NO_INTERRUPT;

    // The NVRAM banks, when the flash is the one nvram.h describes.

    int nor = fdt_compatible(fdt, -1, "cfi-flash");
    const uint8_t *width = nor < 0 ? NULL : fdt_prop(fdt, nor, "bank-width", &len);
    if (width != NULL && len == 4 && fdt_be32(width) == ARM64_FLASH_WIDTH &&
        fdt_reg(fdt, nor, ARM64_FLASH_UNIT, &out->flash, &out->flash_size) == 0 &&
        nvram_region(out->flash, out->flash_size, out->ram_base, &out->nvram) == 0)
        out->nvram_size = (uint64_t)NVRAM_BANK_SIZE * NVRAM_BANK_COUNT;
    else
        out->flash = out->flash_size = out->nvram = 0;

    int err = cpus_from_fdt(fdt, boot_mpidr, out);
    if (err != ARM64_FDT_OK)
        return err;

    int pmu = fdt_compatible(fdt, -1, "arm,armv8-pmuv3");
    if (pmu < 0 || first_intid(fdt, pmu, &out->pmu_intid) != 0 || out->pmu_intid < 16 ||
        out->pmu_intid >= 32)
        return ARM64_FDT_NO_PMU;

    // The function numbers are fixed since PSCI 0.2; before it the tree has them.
    int psci = fdt_compatible(fdt, -1, "arm,psci-0.2");
    if (psci < 0)
        psci = fdt_compatible(fdt, -1, "arm,psci-1.0");
    const uint8_t *method = psci < 0 ? NULL : fdt_prop(fdt, psci, "method", &len);
    if (method == NULL)
        return ARM64_FDT_NO_PSCI;
    copy_string(out->psci_method, sizeof(out->psci_method), method, len);

    int root = fdt_path(fdt, "/");
    copy_string(out->model, sizeof(out->model), fdt_prop(fdt, root, "model", &len), len);
    int chosen = fdt_path(fdt, "/chosen");
    const uint8_t *seed = chosen < 0 ? NULL : fdt_prop(fdt, chosen, "rng-seed", &len);
    if (seed != NULL) {
        out->fdt_seed_len = len < ARM64_SEED_MAX ? len : ARM64_SEED_MAX;
        for (uint32_t i = 0; i < out->fdt_seed_len; i++)
            out->fdt_seed[i] = seed[i];
    }

    // /arm-io: one window from the lowest device, on 16 MiB, up to RAM, which
    // every device has to lie in (pexpert adds its base to every reg).
    uint64_t low = out->gicd;
    if (out->gicr < low)
        low = out->gicr;
    if (out->uart < low)
        low = out->uart;
    if (out->rtc < low)
        low = out->rtc;
    if (out->its_size != 0 && out->its < low)
        low = out->its;
    if (out->flash_size != 0 && out->flash < low)
        low = out->flash;
    out->soc_base = low & ~(ARM64_SOC_ALIGN - 1);
    if (out->soc_base == 0 || out->ram_base <= out->soc_base)
        return ARM64_FDT_SOC_RANGE;
    out->soc_size = out->ram_base - out->soc_base;
    const uint64_t ends[5] = {out->gicd + out->gicd_size, out->gicr + out->gicr_size,
                              out->uart + out->uart_size, out->rtc + out->rtc_size,
                              out->its + out->its_size};
    for (uint32_t i = 0; i < 5; i++)
        if (ends[i] > out->ram_base)
            return ARM64_FDT_SOC_RANGE;
    // The PCI windows are not under /arm-io: they lie on both sides of RAM.
    if (pci_from_fdt(fdt, out) != 0)
        return ARM64_FDT_PCI;
    return ARM64_FDT_OK;
}

static int phandle(struct device_tree *dt, int node, uint32_t value)
{
    return dt_u32(dt, node, "AAPL,phandle", value);
}

static int reg2(struct device_tree *dt, int node, uint64_t base, uint64_t size)
{
    const uint64_t reg[2] = {base, size};
    return dt_prop(dt, node, "reg", reg, sizeof(reg));
}

static int interrupts(struct device_tree *dt, int node, const uint32_t *cells, uint32_t count)
{
    if (dt_u32(dt, node, "interrupt-parent", ADT_PHANDLE_GIC) != 0)
        return -1;
    return dt_prop(dt, node, "interrupts", cells, count * 4u);
}

// /cpus/cpu<id> (machine_routines.c ml_parse_cpu_topology, pe_identify_machine.c).
static int cpu_node(struct device_tree *dt, int cpus, const struct arm64_platform *p,
                    const struct arm64_cpu *cpu, uint32_t id, uint32_t cntfrq)
{
    char name[] = "cpu\0\0";
    int bad = 0;

    name[3] = (char)('0' + (id < 10 ? id : id / 10));
    if (id >= 10)
        name[4] = (char)('0' + id % 10);
    int node = dt_node(dt, cpus, name);
    if (node < 0)
        return -1;
    bad |= dt_string(dt, node, "device_type", "cpu");
    bad |= dt_string(dt, node, "compatible", "arm,armv8");
    bad |= dt_string(dt, node, "state", cpu == &p->cpus[p->boot_cpu] ? "running" : "waiting");
    bad |= dt_u32(dt, node, "reg", (uint32_t)cpu->mpidr);
    bad |= dt_u32(dt, node, "cpu-id", id);
    bad |= dt_u32(dt, node, "timebase-frequency", cntfrq);
    bad |= phandle(dt, node, ADT_PHANDLE_CPU(id));
    const uint32_t irqs[3] = {ADT_PRIVATE_INTERRUPT(id, ADT_SGI_IPI),
                              ADT_PRIVATE_INTERRUPT(id, p->pmu_intid),
                              ADT_PRIVATE_INTERRUPT(id, ADT_SGI_DEFERRED)};
    bad |= interrupts(dt, node, irqs, 3);
    return bad;
}

// xnu's own limits for a lock, a masked interrupt and a debugger's answer are counts of
// timer ticks at the 24 MHz of Apple's machines. This board has another clock, at
// which the same count is another time, so the tree gives the times (ADR-580). They
// are in picoseconds, and xnu turns them into its ticks.
static int machine_timeouts(struct device_tree *dt, int root)
{
    static const struct {
        const char *name;
        uint64_t ticks; // xnu's default, at 24 MHz
    } limits[] = {
        {"lock", 6000000},                   // osfmk/arm64/machine_routines.c
        {"ticket-lock", 3000000},            //
        {"lock-panic", 0xc00000},            // osfmk/arm/locks_arm.c
        {"debug-ack", 240000},               // osfmk/arm/model_dep.c
        {"interrupt-masked", 0xd0000},       // osfmk/arm/arm_init.c
        {"interrupt-masked-b", 0xd0000},     // the same, read again after bsd_init
        {"sshot-interrupt-masked", 0xf9999}, //
        {"dtrace-spin-threshold", 12},       // osfmk/kern/locks.c
    };
    int node = dt_node(dt, root, "machine-timeouts");
    int bad = 0;

    if (node < 0)
        return -1;
    for (uint32_t i = 0; i < sizeof(limits) / sizeof(limits[0]); i++)
        bad |= dt_u64(dt, node, limits[i].name, limits[i].ticks * 1000000 / 24);
    return bad;
}

int adt_arm64_build(struct device_tree *dt, int root, int chosen, const struct arm64_platform *p,
                    uint32_t cntfrq, const uint8_t seed[ADT_SEED_LENGTH], int debug_enabled,
                    int unsealed_root, int have_integrity_mask, uint64_t integrity_mask)
{
    static const char compatible[] = "graphyx,virtboard";
    int bad = 0;

    // The root: what VirtBoardPlatform matches, and 64-bit cells below it.
    bad |= dt_prop(dt, root, "compatible", compatible, sizeof(compatible));
    bad |= dt_string(dt, root, "model", p->model[0] != '\0' ? p->model : "VIRTBOARD");
    bad |= dt_u32(dt, root, "#address-cells", 2);
    bad |= dt_u32(dt, root, "#size-cells", 2);

    // /chosen: the RAM range arm_init.c reads, the seed pe_gen.c reads, and
    // debug-enabled, without which pe_init.c ignores debug= (2.6 item 2).
    bad |= dt_u64(dt, chosen, "dram-base", p->ram_base);
    bad |= dt_u64(dt, chosen, "dram-size", p->ram_size);
    bad |= dt_prop(dt, chosen, "random-seed", seed, ADT_SEED_LENGTH);
    if (debug_enabled)
        bad |= dt_u32(dt, chosen, "debug-enabled", 1);
    // /chosen/asmb, the boot policy (kern_csr.c csr_bootstrap): lp-sip1 is
    // CSR_ALLOW_UNAUTHENTICATED_ROOT, without which bsd_init.c panics over a
    // root on a disk whose file system cannot vouch for it.
    int policy = dt_node(dt, chosen, "asmb");
    bad |= policy < 0 || dt_u32(dt, policy, "lp-sip1", unsealed_root != 0);
    // lp-sip0 is the whole mask, read as 64 bits; absent, every bit is off.
    if (have_integrity_mask)
        bad |= policy < 0 || dt_u64(dt, policy, "lp-sip0", integrity_mask);
    // DEVELOPMENT kernels assert that iBoot said whether CTRR locks kernel
    // text (machine_routines.c ml_unsafe_kernel_text). VIRTBOARD has no CTRR,
    // but its text is mapped read-only and executable, so it is reported
    // locked: DTrace SDT then stays restricted instead of patching text.
    bad |= dt_u32(dt, chosen, "kernel-ctrr-to-be-enabled", 1);

    int cpus = dt_node(dt, root, "cpus");
    if (cpus < 0)
        return -1;
    bad |= dt_u32(dt, cpus, "#address-cells", 1);
    bad |= dt_u32(dt, cpus, "#size-cells", 0);
    uint32_t id = 0;
    for (uint32_t i = 0; i < p->cpu_count; i++)
        if (p->cpus[i].fault == ARM64_CPU_OK)
            bad |= cpu_node(dt, cpus, p, &p->cpus[i], id++, cntfrq);
    bad |= machine_timeouts(dt, root);

    // /arm-io: ranges is {child base, parent base, size} in 64-bit words, and
    // pexpert takes the second as the SoC base (pe_identify_machine.c).
    int io = dt_node(dt, root, "arm-io");
    if (io < 0)
        return -1;
    const uint64_t ranges[3] = {0, p->soc_base, p->soc_size};
    bad |= dt_string(dt, io, "device_type", "virtboard-io");
    bad |= dt_string(dt, io, "compatible", "graphyx,virtboard-io");
    bad |= dt_prop(dt, io, "ranges", ranges, sizeof(ranges));
    bad |= dt_u32(dt, io, "#address-cells", 2);
    bad |= dt_u32(dt, io, "#size-cells", 2);
    bad |= phandle(dt, io, ADT_PHANDLE_ARM_IO);

    // /arm-io/gic: four u64 relative to the SoC base (pe_fiq.c), two more for
    // the ITS when there is one, and the properties IOKit needs to treat it as
    // an interrupt controller.
    int gic = dt_node(dt, io, "gic");
    if (gic < 0)
        return -1;
    const uint64_t gic_reg[6] = {p->gicd - p->soc_base, p->gicd_size,         p->gicr - p->soc_base,
                                 p->gicr_size,          p->its - p->soc_base, p->its_size};
    bad |= dt_string(dt, gic, "compatible", "arm,gic-v3");
    bad |= dt_string(dt, gic, "device_type", "interrupt-controller");
    bad |= dt_prop(dt, gic, "reg", gic_reg, p->its_size != 0 ? 48 : 32);
    // Not "master": that value sends pe_identify_machine.c down the AIC path.
    bad |= dt_prop(dt, gic, "interrupt-controller", "", 1);
    bad |= dt_u32(dt, gic, "#interrupt-cells", 1);
    bad |= phandle(dt, gic, ADT_PHANDLE_GIC);

    // /arm-io/uart0: pe_serial.c's PL011 (compatible compared with strcmp).
    int uart = dt_node(dt, io, "uart0");
    if (uart < 0)
        return -1;
    bad |= dt_string(dt, uart, "compatible", "arm,pl011");
    bad |= dt_string(dt, uart, "device_type", "serial");
    bad |= reg2(dt, uart, p->uart - p->soc_base, p->uart_size);
    bad |= phandle(dt, uart, ADT_PHANDLE_UART);
    bad |= interrupts(dt, uart, &p->uart_intid, 1);

    // /arm-io/rtc: the PL031 VirtBoardPlatform reads the time of day from.
    int rtc = dt_node(dt, io, "rtc");
    if (rtc < 0)
        return -1;
    bad |= dt_string(dt, rtc, "compatible", "arm,pl031");
    bad |= dt_string(dt, rtc, "device_type", "rtc");
    bad |= reg2(dt, rtc, p->rtc - p->soc_base, p->rtc_size);
    bad |= phandle(dt, rtc, ADT_PHANDLE_RTC);
    bad |= interrupts(dt, rtc, &p->rtc_intid, 1);

    // /arm-io/nvram: the flash unit NORNVRAMController drives, and the banks
    // in it, the only part it reads and writes. It needs the unit from its
    // start, where the flash says what it is.
    if (p->nvram_size != 0) {
        int nvram = dt_node(dt, io, "nvram");
        if (nvram < 0)
            return -1;
        bad |= dt_string(dt, nvram, "compatible", "nvram,cfi-flash");
        bad |= dt_string(dt, nvram, "device_type", "nvram");
        bad |= reg2(dt, nvram, p->flash - p->soc_base, p->flash_size);
        bad |= dt_u64(dt, nvram, "nvram-offset", p->nvram - p->flash);
        bad |= dt_u64(dt, nvram, "nvram-size", p->nvram_size);
        bad |= dt_u32(dt, nvram, "bank-size", NVRAM_BANK_SIZE);
    }

    // /arm-io/psci: how VirtBoardPlatform starts and stops CPUs.
    int psci = dt_node(dt, io, "psci");
    if (psci < 0)
        return -1;
    bad |= dt_string(dt, psci, "compatible", "arm,psci-1.0");
    bad |= dt_string(dt, psci, "method", p->psci_method);
    bad |= phandle(dt, psci, ADT_PHANDLE_PSCI);

    if (p->pci.window_count != 0)
        bad |= pci_host_node(dt, root, &p->pci);

    // /defaults: the serial device (pe_serial.c panics without the node) and
    // the pmap defaults node pmap.c asserts on.
    int defaults = dt_node(dt, root, "defaults");
    if (defaults < 0)
        return -1;
    bad |= dt_u32(dt, defaults, "serial-device", ADT_PHANDLE_UART);

    int product = dt_node(dt, root, "product");
    if (product < 0)
        return -1;
    bad |= dt_string(dt, product, "product-name", "VIRTBOARD");
    return bad ? -1 : 0;
}

int adt_panic_region(struct device_tree *dt, int root, int chosen, uint64_t base)
{
    const uint64_t reg[2] = {base, ADT_PANIC_LOG_SIZE};
    int node = dt_node(dt, root, "pram");

    if (node < 0 || dt_prop(dt, node, "reg", reg, sizeof(reg)) != 0)
        return -1;
    return dt_u32(dt, chosen, "embedded-panic-log-size", ADT_PANIC_LOG_SIZE);
}

int adt_nvram(struct device_tree *dt, int chosen, uint32_t current_bank, const uint8_t *image)
{
    int bad = 0;

    bad |= dt_u32(dt, chosen, "nvram-bank-size", NVRAM_BANK_SIZE);
    bad |= dt_u32(dt, chosen, "nvram-bank-count", NVRAM_BANK_COUNT);
    bad |= dt_u32(dt, chosen, "nvram-current-bank", current_bank);
    bad |= dt_u32(dt, chosen, "nvram-raw", 1);
    bad |= dt_prop(dt, chosen, "nvram-proxy-data", image, NVRAM_BANK_SIZE);
    return bad ? -1 : 0;
}
