// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
//
// Host test of the loader's FDT reader and VIRTBOARD Apple device tree builder
// (Boot/loader/fdt.c, adt-arm64.c; design-arm64-board.md S3). The input is
// the DTB QEMU's virt machine dumps for the VIRTBOARD machine options (argv[1]).
// The test reads the platform facts out of it, builds the Apple tree, decodes
// the flattened result the way xnu's pexpert/gen/device_tree.c walks it and
// checks every property the boot path and the VirtBoard kexts depend on; then it
// damages copies of the DTB and checks each is refused with its own error.

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "adt-arm64.h"
#include "dtree.h"
#include "fdt.h"
#include "util.h"

void fill_bytes(void *dst, uint8_t value, uint64_t size)
{
    memset(dst, value, (size_t)size);
}

void copy_bytes(void *dst, const void *src, uint64_t size)
{
    memcpy(dst, src, (size_t)size);
}

int streq(const char *a, const char *b)
{
    return strcmp(a, b) == 0;
}

static int passed, failed;

static void check(int ok, const char *what)
{
    if (ok) {
        passed++;
        printf("ok: %s\n", what);
    }
    else {
        failed++;
        printf("FAIL: %s\n", what);
    }
}

// --- a reader of the flattened Apple tree (pexpert/gen/device_tree.c) ---

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

struct adt_node {
    const uint8_t *at; // node header
    uint32_t nprops, nchildren;
};

// The size of the subtree at `at`, or 0 when it runs past `end`.
static uint32_t subtree(const uint8_t *at, const uint8_t *end)
{
    const uint8_t *p = at;
    if (end - p < 8)
        return 0;
    uint32_t nprops = le32(p), nchildren = le32(p + 4);
    p += 8;
    for (uint32_t i = 0; i < nprops; i++) {
        if (end - p < 36)
            return 0;
        uint32_t len = le32(p + 32) & 0x7fffffffu;
        p += 36 + ((len + 3u) & ~3u);
    }
    for (uint32_t i = 0; i < nchildren; i++) {
        uint32_t n = subtree(p, end);
        if (n == 0)
            return 0;
        p += n;
    }
    return p > end ? 0 : (uint32_t)(p - at);
}

static const uint8_t *adt_prop(const uint8_t *node, const char *name, uint32_t *len)
{
    uint32_t nprops = le32(node);
    const uint8_t *p = node + 8;
    for (uint32_t i = 0; i < nprops; i++) {
        uint32_t l = le32(p + 32) & 0x7fffffffu;
        if (strncmp((const char *)p, name, 32) == 0) {
            *len = l;
            return p + 36;
        }
        p += 36 + ((l + 3u) & ~3u);
    }
    return NULL;
}

static const uint8_t *adt_child(const uint8_t *node, const uint8_t *end, const char *name)
{
    uint32_t nprops = le32(node), nchildren = le32(node + 4);
    const uint8_t *p = node + 8;
    for (uint32_t i = 0; i < nprops; i++)
        p += 36 + (((le32(p + 32) & 0x7fffffffu) + 3u) & ~3u);
    for (uint32_t i = 0; i < nchildren; i++) {
        uint32_t len = 0;
        const uint8_t *n = adt_prop(p, "name", &len);
        if (n != NULL && strcmp((const char *)n, name) == 0)
            return p;
        p += subtree(p, end);
    }
    return NULL;
}

static const uint8_t *adt_path(const uint8_t *root, const uint8_t *end, const char *path)
{
    char buf[128];
    snprintf(buf, sizeof(buf), "%s", path);
    const uint8_t *node = root;
    for (char *part = strtok(buf, "/"); part != NULL && node != NULL; part = strtok(NULL, "/"))
        node = adt_child(node, end, part);
    return node;
}

static int prop_is_string(const uint8_t *node, const char *name, const char *want)
{
    uint32_t len = 0;
    const uint8_t *v = adt_prop(node, name, &len);
    return v != NULL && len == strlen(want) + 1 && memcmp(v, want, len) == 0;
}

static int prop_is_u32(const uint8_t *node, const char *name, uint32_t want)
{
    uint32_t len = 0;
    const uint8_t *v = adt_prop(node, name, &len);
    return v != NULL && len == 4 && le32(v) == want;
}

static int prop_is_u64s(const uint8_t *node, const char *name, const uint64_t *want, uint32_t n)
{
    uint32_t len = 0;
    const uint8_t *v = adt_prop(node, name, &len);
    return v != NULL && len == 8 * n && memcmp(v, want, 8 * n) == 0;
}

static uint8_t *read_file(const char *path, long *size)
{
    FILE *f = fopen(path, "rb");
    if (f == NULL)
        return NULL;
    fseek(f, 0, SEEK_END);
    *size = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *buf = malloc((size_t)*size);
    if (buf == NULL || fread(buf, 1, (size_t)*size, f) != (size_t)*size) {
        fclose(f);
        free(buf);
        return NULL;
    }
    fclose(f);
    return buf;
}

// Replaces the first `from` in [blob, blob + size) by `to` (same length).
static int patch(uint8_t *blob, long size, const char *from, const char *to)
{
    size_t n = strlen(from);
    for (long i = 0; i + (long)n <= size; i++)
        if (memcmp(blob + i, from, n) == 0) {
            memcpy(blob + i, to, n);
            return 0;
        }
    return -1;
}

static int refused_with(const uint8_t *dtb, long size, const char *from, const char *to, int want)
{
    uint8_t *copy = malloc((size_t)size);
    memcpy(copy, dtb, (size_t)size);
    struct fdt fdt;
    struct arm64_platform p;
    int got = -100;
    if (patch(copy, size, from, to) == 0 && fdt_open(&fdt, copy, (uint64_t)size) == 0)
        got = arm64_platform_from_fdt(&fdt, 0, &p);
    free(copy);
    return got == want;
}

// The pl031 node's "interrupts" renamed to its "clock-names" (a duplicate
// the reader never looks up): the RTC then has no interrupt.
static int rtc_without_interrupt_refused(const uint8_t *dtb, long size)
{
    uint8_t *copy = malloc((size_t)size);
    memcpy(copy, dtb, (size_t)size);
    struct fdt fdt;
    struct arm64_platform p;
    int got = -100;
    uint32_t len = 0;
    if (fdt_open(&fdt, copy, (uint64_t)size) == 0) {
        int rtc = fdt_compatible(&fdt, -1, "arm,pl031");
        const uint8_t *irq = rtc < 0 ? NULL : fdt_prop(&fdt, rtc, "interrupts", &len);
        const uint8_t *names = rtc < 0 ? NULL : fdt_prop(&fdt, rtc, "clock-names", &len);
        if (irq != NULL && names != NULL) {
            // A property is {FDT_PROP, len, nameoff} then its value.
            memcpy((uint8_t *)irq - 4, names - 4, 4);
            got = arm64_platform_from_fdt(&fdt, 0, &p);
        }
    }
    free(copy);
    return got == ARM64_FDT_NO_INTERRUPT;
}

// Whether the platform has no NVRAM, and the /arm-io window it had before there
// was any, once the 32-bit cell at `at` in the flash node's `name` is `value`.
static int flash_refused(const uint8_t *dtb, long size, const char *name, uint32_t at,
                         uint32_t value)
{
    uint8_t *copy = malloc((size_t)size);
    struct fdt fdt;
    static struct arm64_platform p;
    int got = -1;
    uint32_t len = 0;

    memcpy(copy, dtb, (size_t)size);
    if (fdt_open(&fdt, copy, (uint64_t)size) == 0) {
        int node = fdt_compatible(&fdt, -1, "cfi-flash");
        uint8_t *cell = node < 0 ? NULL : (uint8_t *)(uintptr_t)fdt_prop(&fdt, node, name, &len);
        if (cell != NULL && at + 4 <= len) {
            cell[at] = (uint8_t)(value >> 24);
            cell[at + 1] = (uint8_t)(value >> 16);
            cell[at + 2] = (uint8_t)(value >> 8);
            cell[at + 3] = (uint8_t)value;
            got = arm64_platform_from_fdt(&fdt, 0, &p);
        }
    }
    free(copy);
    return got == ARM64_FDT_OK && p.nvram_size == 0 && p.nvram == 0 && p.flash_size == 0 &&
           p.soc_base == 0x08000000ull && p.soc_size == 0x38000000ull;
}

static uint64_t storage[8192 + NVRAM_BANK_SIZE / 8];

// Reads a machine of `count` processors, on the one with affinity `boot`, and
// checks the /cpus of its Apple tree: QEMU numbers 16 processors in a cluster.
static void check_cpus(const uint8_t *dtb, long size, uint32_t count, uint32_t boot)
{
    struct fdt fdt;
    static struct arm64_platform p;
    uint8_t seed[ADT_SEED_LENGTH] = {0};
    char what[128];

    int ok = fdt_open(&fdt, dtb, (uint64_t)size) == 0 &&
             arm64_platform_from_fdt(&fdt, 0x80000000u | boot, &p) == ARM64_FDT_OK &&
             p.cpu_count == count && p.cpu_nodes == count && p.cpus[p.boot_cpu].mpidr == boot;
    snprintf(what, sizeof(what), "%u CPUs: all are read, 0x%x is the running one", count, boot);
    check(ok, what);
    if (!ok)
        return;

    // The board leaves one out: the ones after it move up.
    uint32_t gone = p.boot_cpu == 1 ? 0 : 1;
    for (int pass = 0; pass < 2; pass++) {
        struct device_tree dt;
        dt_init(&dt, storage, sizeof(storage), 96);
        int root = dt_root(&dt, "/");
        int chosen = dt_node(&dt, root, "chosen");
        ok = adt_arm64_build(&dt, root, chosen, &p, 62500000u, seed, 0, 0, 0, 0) == 0;
        uint32_t tree_size = dt_size(&dt), len = 0, id = 0;
        uint8_t *tree = calloc(1, tree_size);
        ok = ok && tree_size != 0 && dt_build(&dt, tree, tree_size) == tree_size;
        for (uint32_t i = 0; ok && i < count; i++) {
            if (pass == 1 && i == gone)
                continue;
            char path[16];
            uint32_t mpidr = (i / 16) << 8 | i % 16;
            snprintf(path, sizeof(path), "cpus/cpu%u", id);
            const uint8_t *n = adt_path(tree, tree + tree_size, path);
            const uint8_t *irqs = n == NULL ? NULL : adt_prop(n, "interrupts", &len);
            ok = irqs != NULL && len == 12 && le32(irqs) == 1024 + 32 * id &&
                 le32(irqs + 4) == 1024 + 32 * id + 23 && le32(irqs + 8) == 1024 + 32 * id + 1 &&
                 prop_is_u32(n, "reg", mpidr) && prop_is_u32(n, "cpu-id", id) &&
                 prop_is_u32(n, "AAPL,phandle", ADT_PHANDLE_CPU(id)) &&
                 prop_is_string(n, "state", mpidr == boot ? "running" : "waiting");
            id++;
        }
        snprintf(what, sizeof(what), "cpus/cpu%u", id);
        ok = ok && adt_path(tree, tree + tree_size, what) == NULL;
        free(tree);
        snprintf(what, sizeof(what), "%u CPUs, 0x%x running%s: reg, cpu-id, state and interrupts",
                 count, boot, pass == 1 ? ", one left out" : "");
        check(ok, what);
        p.cpus[gone].fault = ARM64_CPU_SILENT;
    }
}

// The fault cpu@3 gets, and the machine's error, when `damage` changed its node.
static int cpu3_fault(const uint8_t *dtb, long size,
                      void (*damage)(uint8_t *, long, struct fdt *, int), uint64_t boot,
                      int want_error, enum arm64_cpu_fault want)
{
    uint8_t *copy = malloc((size_t)size);
    memcpy(copy, dtb, (size_t)size);
    struct fdt fdt;
    static struct arm64_platform p;
    int ok = 0;
    if (fdt_open(&fdt, copy, (uint64_t)size) == 0) {
        damage(copy, size, &fdt, fdt_path(&fdt, "/cpus/cpu@3"));
        ok = arm64_platform_from_fdt(&fdt, boot, &p) == want_error;
        if (want_error == ARM64_FDT_OK)
            for (uint32_t i = 0; i < p.cpu_count; i++)
                ok = ok && p.cpus[i].fault == (i == 3 ? want : ARM64_CPU_OK);
    }
    free(copy);
    return ok;
}

static uint8_t *cpu3_prop(struct fdt *fdt, int node, const char *name)
{
    uint32_t len = 0;
    return (uint8_t *)(uintptr_t)fdt_prop(fdt, node, name, &len);
}

static void affinity_of_cpu1(uint8_t *blob, long size, struct fdt *fdt, int node)
{
    (void)blob;
    (void)size;
    cpu3_prop(fdt, node, "reg")[3] = 1;
}

static void affinity_in_cluster2(uint8_t *blob, long size, struct fdt *fdt, int node)
{
    (void)blob;
    (void)size;
    cpu3_prop(fdt, node, "reg")[2] = 2;
}

static void affinity_of_core19(uint8_t *blob, long size, struct fdt *fdt, int node)
{
    (void)blob;
    (void)size;
    cpu3_prop(fdt, node, "reg")[3] = 19;
}

static void starts_by_spinning(uint8_t *blob, long size, struct fdt *fdt, int node)
{
    (void)blob;
    (void)size;
    memcpy(cpu3_prop(fdt, node, "enable-method"), "spin", 4);
}

// Its device_type, "cpu", becomes its status: the name is that of a property
// of /psci the loader does not read.
static void has_a_status(uint8_t *blob, long size, struct fdt *fdt, int node)
{
    int psci = fdt_path(fdt, "/psci");
    const uint8_t *suspend = cpu3_prop(fdt, psci, "cpu_suspend");
    patch(blob, size, "cpu_suspend", "status\0\0\0\0");
    memcpy(cpu3_prop(fdt, node, "device_type") - 4, suspend - 4, 4);
}

int main(int argc, char **argv)
{
    if (argc != 4) {
        fprintf(stderr, "usage: fdt-adt <virt.dtb> <virt-smp8.dtb> <virt-smp18.dtb>\n");
        return 2;
    }
    long size = 0;
    uint8_t *dtb = read_file(argv[1], &size);
    if (dtb == NULL) {
        fprintf(stderr, "fdt-adt: cannot read %s\n", argv[1]);
        return 2;
    }

    struct fdt fdt;
    check(fdt_open(&fdt, dtb, (uint64_t)size) == 0, "the QEMU virt DTB opens");
    struct arm64_platform p;
    int err = arm64_platform_from_fdt(&fdt, 0, &p);
    check(err == ARM64_FDT_OK, "the VIRTBOARD platform facts are all found");
    printf("platform: ram=0x%llx+0x%llx soc=0x%llx+0x%llx gicd=0x%llx+0x%llx gicr=0x%llx+0x%llx "
           "uart=0x%llx intid=%u rtc=0x%llx intid=%u pmu=%u mpidr=0x%x psci=%s seed=%u\n",
           (unsigned long long)p.ram_base, (unsigned long long)p.ram_size,
           (unsigned long long)p.soc_base, (unsigned long long)p.soc_size,
           (unsigned long long)p.gicd, (unsigned long long)p.gicd_size, (unsigned long long)p.gicr,
           (unsigned long long)p.gicr_size, (unsigned long long)p.uart, p.uart_intid,
           (unsigned long long)p.rtc, p.rtc_intid, p.pmu_intid, (unsigned)p.cpus[0].mpidr,
           p.psci_method, p.fdt_seed_len);
    // QEMU 8.2's virt memory map (design-arm64-board.md 2.8).
    check(p.ram_base == 0x40000000ull && p.ram_size == 0x80000000ull, "RAM at 0x40000000, 2 GiB");
    check(p.gicd == 0x08000000ull && p.gicd_size == 0x10000ull, "GICD at 0x08000000");
    check(p.gicr == 0x080a0000ull && p.gicr_size == 0xf60000ull, "GICR at 0x080a0000");
    check(p.uart == 0x09000000ull && p.uart_intid == 33, "PL011 at 0x09000000, INTID 33");
    check(p.rtc == 0x09010000ull && p.rtc_intid == 34, "PL031 at 0x09010000, INTID 34");
    check(p.pmu_intid == 23, "the PMU is PPI 7, INTID 23");
    check(p.cpu_count == 1 && p.cpus[0].mpidr == 0 && p.cpus[0].fault == ARM64_CPU_OK,
          "cpu@0 has MPIDR affinity 0");
    check(strcmp(p.psci_method, "hvc") == 0, "PSCI goes through hvc without EL2");
    check(p.flash == 0x04000000ull && p.flash_size == 0x04000000ull && p.nvram == 0x07f80000ull &&
              p.nvram_size == 0x80000ull,
          "the NVRAM banks are the last two blocks of the second flash unit");
    check(p.soc_base == 0x04000000ull && p.soc_size == 0x3c000000ull,
          "the /arm-io window is from the flash unit up to RAM");
    check(flash_refused(dtb, size, "bank-width", 0, 2),
          "a flash that is not 32 bits wide gives no NVRAM, and the window starts at the GIC");
    check(flash_refused(dtb, size, "reg", 28, 0x03ffff00u),
          "a flash unit that is not whole blocks gives no NVRAM");
    check(flash_refused(dtb, size, "reg", 28, 0x00100000u),
          "a flash unit with no room behind the firmware gives no NVRAM");
    check(flash_refused(dtb, size, "reg", 20, 0x3e000000u),
          "a flash unit that reaches into RAM gives no NVRAM");
    check(flash_refused(dtb, size, "reg", 16, 0xffffffffu),
          "a flash unit above 4 GiB gives no NVRAM");

    struct device_tree dt;
    dt_init(&dt, storage, sizeof(storage), 64);
    int root = dt_root(&dt, "/");
    int chosen = dt_node(&dt, root, "chosen");
    uint8_t seed[ADT_SEED_LENGTH];
    for (int i = 0; i < (int)ADT_SEED_LENGTH; i++)
        seed[i] = (uint8_t)i;
    check(adt_arm64_build(&dt, root, chosen, &p, 62500000u, seed, 1, 1, 1, 0x877ull) == 0,
          "the Apple tree builds");
    check(adt_panic_region(&dt, root, chosen, 0xbc700000ull) == 0, "the panic region fits in");
    uint8_t *store_image = malloc(NVRAM_BANK_SIZE);
    for (uint32_t i = 0; i < NVRAM_BANK_SIZE; i++)
        store_image[i] = (uint8_t)(i * 7u);
    check(adt_nvram(&dt, chosen, 1, store_image) == 0, "the NVRAM store fits in");
    uint32_t tree_size = dt_size(&dt);
    uint8_t *tree = calloc(1, tree_size);
    check(tree_size != 0 && dt_build(&dt, tree, tree_size) == tree_size, "the Apple tree flattens");
    const uint8_t *end = tree + tree_size;
    check(subtree(tree, end) == tree_size, "the flattened tree walks to its exact end");

    check(prop_is_string(tree, "compatible", "graphyx,virtboard"),
          "/ compatible is graphyx,virtboard (VirtBoardPlatform matches it)");
    const uint8_t *n = adt_path(tree, end, "chosen");
    const uint64_t dram_base = 0x40000000ull, dram_size = 0x80000000ull;
    check(n != NULL && prop_is_u64s(n, "dram-base", &dram_base, 1) &&
              prop_is_u64s(n, "dram-size", &dram_size, 1),
          "/chosen dram-base and dram-size are u64 (arm_init.c)");
    uint32_t len = 0;
    check(n != NULL && adt_prop(n, "random-seed", &len) != NULL && len == 256,
          "/chosen random-seed is the 256 bytes arm64 prng_random.c asks for");
    check(n != NULL && prop_is_u32(n, "debug-enabled", 1), "/chosen debug-enabled is 1");
    const uint8_t *policy = adt_path(tree, end, "chosen/asmb");
    check(policy != NULL && prop_is_u32(policy, "lp-sip1", 1),
          "the boot policy allows a root without a seal");
    const uint64_t mask = 0x877ull;
    check(policy != NULL && prop_is_u64s(policy, "lp-sip0", &mask, 1),
          "and carries the integrity mask as the 64 bits kern_csr.c reads");
    check(n != NULL && prop_is_u32(n, "kernel-ctrr-to-be-enabled", 1),
          "/chosen kernel-ctrr-to-be-enabled is 1 (ml_unsafe_kernel_text)");
    n = adt_path(tree, end, "machine-timeouts");
    const uint64_t lock = 250000000000ull, masked = 35498666666ull; // picoseconds
    check(n != NULL && prop_is_u64s(n, "lock", &lock, 1) &&
              prop_is_u64s(n, "interrupt-masked", &masked, 1) &&
              prop_is_u64s(n, "interrupt-masked-b", &masked, 1),
          "/machine-timeouts has xnu's limits as times, not as ticks of 24 MHz (machine.c)");

    n = adt_path(tree, end, "chosen");
    const uint8_t *proxy = n == NULL ? NULL : adt_prop(n, "nvram-proxy-data", &len);
    check(proxy != NULL && len == NVRAM_BANK_SIZE && memcmp(proxy, store_image, len) == 0,
          "/chosen nvram-proxy-data is the whole bank (IODTNVRAM::initImageFormat)");
    check(n != NULL && prop_is_u32(n, "nvram-bank-size", 0x40000) &&
              prop_is_u32(n, "nvram-bank-count", 2) && prop_is_u32(n, "nvram-current-bank", 1),
          "/chosen has the bank geometry and the current bank (IODTNVRAMFormatHandler)");
    check(n != NULL && prop_is_u32(n, "nvram-raw", 1),
          "/chosen nvram-raw is 1: the driver writes NOR flash (IONVRAMV3Handler)");
    free(store_image);
    n = adt_path(tree, end, "arm-io/nvram");
    const uint64_t nvram_reg[2] = {0, 0x04000000ull};
    const uint64_t nvram_offset = 0x03f80000ull, nvram_size = 0x80000ull;
    check(n != NULL && prop_is_string(n, "compatible", "nvram,cfi-flash") &&
              prop_is_u64s(n, "reg", nvram_reg, 2) &&
              prop_is_u64s(n, "nvram-offset", &nvram_offset, 1) &&
              prop_is_u64s(n, "nvram-size", &nvram_size, 1) && prop_is_u32(n, "bank-size", 0x40000),
          "/arm-io/nvram is the flash unit and the two banks in it (NORNVRAMController)");

    n = adt_path(tree, end, "chosen");
    check(n != NULL && prop_is_u32(n, "embedded-panic-log-size", 0x80000),
          "/chosen embedded-panic-log-size is 512 KiB");
    n = adt_path(tree, end, "pram");
    const uint64_t pram[2] = {0xbc700000ull, 0x80000ull};
    check(n != NULL && prop_is_u64s(n, "reg", pram, 2),
          "/pram reg is the panic region (PE_init_panicheader)");

    n = adt_path(tree, end, "cpus/cpu0");
    check(n != NULL && prop_is_string(n, "device_type", "cpu") &&
              prop_is_string(n, "state", "running") && prop_is_u32(n, "reg", 0) &&
              prop_is_u32(n, "cpu-id", 0) && prop_is_u32(n, "timebase-frequency", 62500000u),
          "/cpus/cpu0 has device_type, state, reg, cpu-id and timebase-frequency");
    const uint8_t *irqs = n == NULL ? NULL : adt_prop(n, "interrupts", &len);
    check(irqs != NULL && len == 12 && le32(irqs) == 1024 && le32(irqs + 4) == 1047 &&
              le32(irqs + 8) == 1025,
          "/cpus/cpu0 has three interrupt specifiers <SGI 0> <PMU 23> <SGI 1> (AppleARMSMP)");
    check(n != NULL && prop_is_u32(n, "interrupt-parent", ADT_PHANDLE_GIC) &&
              prop_is_u32(n, "AAPL,phandle", ADT_PHANDLE_CPU(0)),
          "/cpus/cpu0 names the GIC as its interrupt parent");

    n = adt_path(tree, end, "arm-io");
    const uint64_t ranges[3] = {0, 0x04000000ull, 0x3c000000ull};
    check(n != NULL && prop_is_string(n, "device_type", "virtboard-io") &&
              prop_is_u64s(n, "ranges", ranges, 3),
          "/arm-io ranges' second word is the SoC base (pe_identify_machine.c)");
    n = adt_path(tree, end, "arm-io/gic");
    const uint64_t gic_reg[6] = {0x4000000ull, 0x10000ull,   0x40a0000ull,
                                 0xf60000ull,  0x4080000ull, 0x20000ull};
    check(
        n != NULL && prop_is_u64s(n, "reg", gic_reg, 6) &&
            prop_is_string(n, "compatible", "arm,gic-v3"),
        "/arm-io/gic reg is the distributor, redistributors and ITS from the SoC base (pe_fiq.c)");
    check(n != NULL && adt_prop(n, "interrupt-controller", &len) != NULL &&
              !prop_is_string(n, "interrupt-controller", "master") &&
              prop_is_u32(n, "#interrupt-cells", 1) &&
              prop_is_u32(n, "AAPL,phandle", ADT_PHANDLE_GIC),
          "/arm-io/gic is an IOKit interrupt controller, not the AIC 'master'");
    n = adt_path(tree, end, "arm-io/uart0");
    const uint64_t uart_reg[2] = {0x05000000ull, 0x1000ull};
    check(n != NULL && prop_is_string(n, "compatible", "arm,pl011") &&
              prop_is_u64s(n, "reg", uart_reg, 2) &&
              prop_is_u32(n, "AAPL,phandle", ADT_PHANDLE_UART) && prop_is_u32(n, "interrupts", 33),
          "/arm-io/uart0 is the PL011 (pe_serial.c)");
    n = adt_path(tree, end, "arm-io/rtc");
    const uint64_t rtc_reg[2] = {0x05010000ull, 0x1000ull};
    check(n != NULL && prop_is_string(n, "compatible", "arm,pl031") &&
              prop_is_u64s(n, "reg", rtc_reg, 2) && prop_is_u32(n, "interrupts", 34),
          "/arm-io/rtc is the PL031");
    n = adt_path(tree, end, "arm-io/psci");
    check(n != NULL && prop_is_string(n, "method", "hvc"), "/arm-io/psci method is hvc");
    n = adt_path(tree, end, "pcie@4010000000");
    const uint64_t ecam[2] = {0x4010000000ull, 0x10000000ull};
    /* {space, PCI address, CPU address, size}, low cells first. */
    static const uint32_t windows[21] = {
        PCI_SPACE_IO,    0,          0,    0x3eff0000, 0,    0x10000,    0,
        PCI_SPACE_MEM32, 0x10000000, 0,    0x10000000, 0,    0x2eff0000, 0,
        PCI_SPACE_MEM64, 0,          0x80, 0,          0x80, 0,          0x80};
    const uint8_t *window_cells = n == NULL ? NULL : adt_prop(n, "ranges", &len);
    int same = window_cells != NULL && len == sizeof(windows);
    for (uint32_t i = 0; same && i < 21; i++)
        same = le32(window_cells + 4 * i) == windows[i];
    check(n != NULL && prop_is_string(n, "compatible", "pci-host-ecam-generic") &&
              prop_is_u64s(n, "ecam", ecam, 2) && same && prop_is_u32(n, "#address-cells", 3) &&
              prop_is_u32(n, "#size-cells", 2) && prop_is_u32(n, "domain-id", 0),
          "/pcie@4010000000 has the configuration space and the three windows");
    const uint8_t *cells = n == NULL ? NULL : adt_prop(n, "bus-range", &len);
    check(cells != NULL && len == 8 && le32(cells) == 0 && le32(cells + 4) == 255,
          "/pcie@4010000000 has buses 0 to 255");
    cells = n == NULL ? NULL : adt_prop(n, "msi-map", &len);
    check(cells != NULL && len == 16 && le32(cells) == 0 && le32(cells + 4) == ADT_PHANDLE_GIC &&
              le32(cells + 8) == 0 && le32(cells + 12) == 0x10000,
          "/pcie@4010000000 names the GIC for message interrupts");
    n = adt_path(tree, end, "defaults");
    check(n != NULL && prop_is_u32(n, "serial-device", ADT_PHANDLE_UART),
          "/defaults serial-device names uart0 (pe_serial.c)");
    n = adt_path(tree, end, "product");
    check(n != NULL && prop_is_string(n, "product-name", "VIRTBOARD"), "/product names VIRTBOARD");

    // Without debug=, no debug-enabled.
    dt_init(&dt, storage, sizeof(storage), 64);
    root = dt_root(&dt, "/");
    chosen = dt_node(&dt, root, "chosen");
    adt_arm64_build(&dt, root, chosen, &p, 62500000u, seed, 0, 0, 0, 0);
    tree_size = dt_size(&dt);
    uint8_t *tree2 = calloc(1, tree_size);
    dt_build(&dt, tree2, tree_size);
    n = adt_path(tree2, tree2 + tree_size, "chosen");
    check(n != NULL && adt_prop(n, "debug-enabled", &len) == NULL,
          "without the debug policy /chosen has no debug-enabled");
    n = adt_path(tree2, tree2 + tree_size, "chosen/asmb");
    check(n != NULL && prop_is_u32(n, "lp-sip1", 0),
          "and the boot policy asks for a sealed root unless it is told not to");
    check(n != NULL && adt_prop(n, "lp-sip0", &len) == NULL,
          "with no integrity mask unless the policy holds one");

    // Damaged trees.
    struct fdt bad;
    check(fdt_open(&bad, dtb, 39) != 0, "a truncated header is refused");
    check(fdt_open(&bad, dtb, (uint64_t)size / 2) != 0 || size / 2 >= (long)fdt.size,
          "a blob shorter than its totalsize is refused");
    {
        // A structure block that ends right behind a property's token, at
        // the very end of the blob: nothing of the property may be read.
        static const uint32_t words[14] = {
            0xd00dfeed, 56, 44, 40, 40, 17, 16, 0, 4, 12, // header
            0x78000000,                                   // strings: "x"
            1,          0,  3,                            // BEGIN_NODE "", PROP
        };
        uint8_t *tiny = malloc(56);
        uint32_t length = 7;
        for (int i = 0; i < 14; i++) {
            tiny[4 * i] = (uint8_t)(words[i] >> 24);
            tiny[4 * i + 1] = (uint8_t)(words[i] >> 16);
            tiny[4 * i + 2] = (uint8_t)(words[i] >> 8);
            tiny[4 * i + 3] = (uint8_t)words[i];
        }
        check(fdt_open(&bad, tiny, 56) == 0 && fdt_prop(&bad, 0, "x", &length) == NULL &&
                  length == 7,
              "a property cut off behind its token is not read");
        free(tiny);
    }
    uint8_t *copy = malloc((size_t)size);
    memcpy(copy, dtb, (size_t)size);
    copy[0] ^= 0xff;
    check(fdt_open(&bad, copy, (uint64_t)size) != 0, "a bad magic is refused");
    free(copy);
    check(refused_with(dtb, size, "arm,gic-v3", "arm,gic-v9", ARM64_FDT_NO_GIC),
          "no arm,gic-v3 node: refused as NO_GIC");
    check(refused_with(dtb, size, "arm,pl011", "arm,pl099", ARM64_FDT_NO_UART),
          "no arm,pl011 node: refused as NO_UART");
    check(refused_with(dtb, size, "arm,pl031", "arm,pl099", ARM64_FDT_NO_RTC),
          "no arm,pl031 node: refused as NO_RTC");
    check(refused_with(dtb, size, "arm,armv8-pmuv3", "arm,armv8-pmuv9", ARM64_FDT_NO_PMU),
          "no PMU node: refused as NO_PMU");
    check(refused_with(dtb, size, "memory@", "memorx@", ARM64_FDT_NO_MEMORY),
          "no /memory node: refused as NO_MEMORY");
    check(refused_with(dtb, size, "bus-range", "bus-rangx", ARM64_FDT_OK),
          "a PCI host without bus-range has all 256 buses");
    check(rtc_without_interrupt_refused(dtb, size),
          "a pl031 node without interrupts: refused as NO_INTERRUPT, not read as SGI 0");

    long size8 = 0, size18 = 0;
    uint8_t *smp8 = read_file(argv[2], &size8), *smp18 = read_file(argv[3], &size18);
    if (smp8 == NULL || smp18 == NULL) {
        fprintf(stderr, "fdt-adt: cannot read %s or %s\n", argv[2], argv[3]);
        return 2;
    }
    check_cpus(smp8, size8, 8, 0);
    check_cpus(smp8, size8, 8, 5);
    check_cpus(smp18, size18, 18, 0x101);
    check(cpu3_fault(smp8, size8, affinity_of_cpu1, 0, ARM64_FDT_OK, ARM64_CPU_DUPLICATE),
          "a second CPU with the same affinity is left out");
    check(cpu3_fault(smp8, size8, affinity_in_cluster2, 0, ARM64_FDT_OK, ARM64_CPU_RANGE),
          "a CPU in cluster 2 is left out");
    check(cpu3_fault(smp8, size8, affinity_of_core19, 0, ARM64_FDT_OK, ARM64_CPU_RANGE),
          "a CPU numbered 19 in its cluster is left out");
    check(cpu3_fault(smp8, size8, starts_by_spinning, 0, ARM64_FDT_OK, ARM64_CPU_METHOD),
          "a CPU that does not start through PSCI is left out");
    check(cpu3_fault(smp8, size8, starts_by_spinning, 3, ARM64_FDT_OK, ARM64_CPU_OK),
          "how the running CPU would start does not matter");
    check(cpu3_fault(smp8, size8, has_a_status, 0, ARM64_FDT_OK, ARM64_CPU_STATUS),
          "a CPU whose status is not okay is left out");
    check(cpu3_fault(smp8, size8, affinity_in_cluster2, 3, ARM64_FDT_BOOT_CPU, ARM64_CPU_OK),
          "a tree without the running CPU is refused");
    check(cpu3_fault(smp8, size8, affinity_in_cluster2, 0x203, ARM64_FDT_BOOT_CPU, ARM64_CPU_OK),
          "a running CPU the board has no place for is refused");
    free(smp8);
    free(smp18);

    printf("fdt-adt tests: %d passed, %d failed\n", passed, failed);
    free(dtb);
    free(tree);
    free(tree2);
    return failed == 0 ? 0 : 1;
}
