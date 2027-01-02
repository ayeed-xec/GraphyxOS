// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
#include "boot_args.h"
#include "efi.h"
#include "util.h"
#include <stdint.h>

#define PANIC_MAGIC 0x504e4943u

void *saved_frames[8];
uint32_t frame_count;

static void serial_print(const char *s)
{
    serial_puts(s);
    serial_puts("\n");
}

// The x86_64 boot_args carry the firmware memory map; the arm64 layout does
// not, so these helpers exist only for the x86_64 kernel.
#if !defined(__aarch64__)
static const struct efi_memory_descriptor *memory_descriptor(const struct xnu_boot_args *ba,
                                                             uint32_t i)
{
    const uint8_t *base = (const uint8_t *)(uintptr_t)ba->MemoryMap;
    return (const void *)(base + (uint64_t)i * ba->MemoryMapDescriptorSize);
}

// XNU allocates from kaddr + ksize on and trusts the map for the rest, so the
// map must show every page of [kaddr, kaddr + ksize) as memory the firmware
// gave up at ExitBootServices: the loader's own, or boot-services memory the
// loader's hand-off code overwrote (Boot/loader/placement.h). XNU folds those
// types into usable memory and treats what lies below kaddr + ksize as taken
// (osfmk/i386/i386_vm_init.c). Runtime, ACPI and reserved memory there would
// still be the firmware's.
static int map_covers(const struct xnu_boot_args *ba, uint64_t start, uint64_t end)
{
    uint32_t entries = ba->MemoryMapSize / ba->MemoryMapDescriptorSize;
    while (start < end) {
        uint32_t i = 0;
        for (; i < entries; i++) {
            const struct efi_memory_descriptor *d = memory_descriptor(ba, i);
            uint64_t d_end = d->physical_start + d->number_of_pages * EFI_PAGE_SIZE;
            if ((d->type == EfiLoaderCode || d->type == EfiLoaderData ||
                 d->type == EfiBootServicesCode || d->type == EfiBootServicesData) &&
                d->physical_start <= start && start < d_end) {
                start = d_end;
                break;
            }
        }
        if (i == entries)
            return 0;
    }
    return 1;
}
#endif

static void kernel_panic(const char *reason, struct xnu_boot_args *ba);

// XNU's own walker: a node is {nProperties, nChildren}, each property is a
// 32-byte name, a 32-bit length and a value padded to a longword
// (Kernel/xnu/pexpert/pexpert/device_tree.h:78-93).
static uint32_t dt_word(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int strings_equal(const char *a, const char *b)
{
    while (*a != '\0' && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}

static const uint8_t *dt_prop(const uint8_t *node, const char *name, uint32_t *length)
{
    uint32_t count = dt_word(node);
    const uint8_t *p = node + 8;
    for (uint32_t i = 0; i < count; i++) {
        uint32_t len = dt_word(p + 32);
        if (strings_equal((const char *)p, name)) {
            if (length != 0)
                *length = len;
            return p + 36;
        }
        p += 36u + ((len + 3u) & ~3u);
    }
    return 0;
}

static const uint8_t *dt_skip(const uint8_t *node)
{
    uint32_t props = dt_word(node);
    uint32_t children = dt_word(node + 4);
    const uint8_t *p = node + 8;
    for (uint32_t i = 0; i < props; i++) {
        uint32_t len = dt_word(p + 32);
        p += 36u + ((len + 3u) & ~3u);
    }
    for (uint32_t i = 0; i < children; i++)
        p = dt_skip(p);
    return p;
}

static const uint8_t *dt_children(const uint8_t *node)
{
    uint32_t props = dt_word(node);
    const uint8_t *p = node + 8;
    for (uint32_t i = 0; i < props; i++) {
        uint32_t len = dt_word(p + 32);
        p += 36u + ((len + 3u) & ~3u);
    }
    return p;
}

static const uint8_t *dt_child(const uint8_t *node, const char *name)
{
    uint32_t children = dt_word(node + 4);
    const uint8_t *p = dt_children(node);
    for (uint32_t i = 0; i < children; i++) {
        uint32_t len = 0;
        const uint8_t *child = dt_prop(p, "name", &len);
        if (child != 0 && len != 0 && strings_equal((const char *)child, name))
            return p;
        p = dt_skip(p);
    }
    return 0;
}

static void dt_count(const uint8_t *node, uint32_t *nodes, uint32_t *props)
{
    uint32_t children = dt_word(node + 4);
    const uint8_t *first_child = dt_children(node);
    *nodes += 1;
    for (const uint8_t *p = node + 8; p < first_child; (*props)++)
        p += 36u + ((dt_word(p + 32) + 3u) & ~3u);
    for (uint32_t i = 0; i < children; i++) {
        dt_count(first_child, nodes, props);
        first_child = dt_skip(first_child);
    }
}

#if defined(__x86_64__)
/*
 * What x86_64 XNU needs from the loader beyond the fields above
 * (Docs/BootArgs.md): the rest of the device tree, two frequencies it trusts
 * without measuring, and the firmware's runtime services at addresses its own
 * page tables can reach. Lines that start DTREE or CHECK carry the values for
 * the smokes and for people; TESTKERNEL lines are the verdicts.
 */
static uint64_t dt_quad(const uint8_t *p)
{
    return (uint64_t)dt_word(p) | ((uint64_t)dt_word(p + 4) << 32);
}

static int dt_u64_prop(const uint8_t *node, const char *name, uint64_t *value)
{
    uint32_t len = 0;
    const uint8_t *p = dt_prop(node, name, &len);
    if (p == 0 || len != 8)
        return 0;
    *value = dt_quad(p);
    return 1;
}

static void serial_field(const char *key, uint64_t value)
{
    serial_puts(key);
    serial_hex64(value);
}

static inline void port_write8(uint16_t port, uint8_t value)
{
    __asm__ volatile("outb %0, %1" : : "a"(value), "Nd"(port));
}

static inline uint8_t port_read8(uint16_t port)
{
    uint8_t value;
    __asm__ volatile("inb %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

static inline uint64_t read_tsc(void)
{
    uint32_t lo, hi;
    __asm__ volatile("lfence; rdtsc" : "=a"(lo), "=d"(hi));
    return ((uint64_t)hi << 32) | lo;
}

static int cmdline_has(const char *line, const char *word)
{
    for (const char *p = line; *p != 0; p++) {
        const char *a = p;
        const char *b = word;
        while (*a != 0 && *b != 0 && *a == *b) {
            a++;
            b++;
        }
        if (*b == 0)
            return 1;
    }
    return 0;
}

// The tree as x86_64 XNU and IOKit read it. Returns /efi/platform.
static const uint8_t *x86_64_tree(struct xnu_boot_args *ba, const uint8_t *tree)
{
    uint32_t len = 0;
    const uint8_t *chosen = dt_child(tree, "chosen");

    // pexpert/gen/pe_gen.c: 64 bytes, and a seed of one repeated byte is no
    // seed. The fold lets a smoke see that two boots got different seeds.
    const uint8_t *seed = dt_prop(chosen, "random-seed", &len);
    if (seed == 0 || len != 64)
        kernel_panic("dt-random-seed-missing", ba);
    uint32_t fold = 0;
    int varies = 0;
    for (uint32_t i = 0; i < 64; i++) {
        fold = ((fold << 5) | (fold >> 27)) ^ seed[i];
        varies |= seed[i] != seed[0];
    }
    if (!varies)
        kernel_panic("dt-random-seed-constant", ba);
    serial_puts("DTREE random-seed fold=");
    serial_hex16(fold);
    serial_puts("\n");

    // No DeviceTree range on x86_64 (ADR-165): xnu reads it as two vm_offset_t
    // but accepts only 8 bytes (iokit/Kernel/IODeviceTreeSupport.cpp:124,189-192),
    // so a published {u32, u32} made it free live kernel memory.
    const uint8_t *map = dt_child(chosen, "memory-map");
    if (map != 0 && dt_prop(map, "DeviceTree", &len) != 0)
        kernel_panic("dt-memory-map-devicetree-present", ba);
    if ((ba->deviceTreeP & 0xfff) != 0)
        kernel_panic("dt-not-page-aligned", ba);

    // mockfs mounts the RAMDisk entry as root; with rd=md0 on the line the
    // loader must have placed it inside [kaddr, kaddr + ksize).
    const uint8_t *ramdisk = map != 0 ? dt_prop(map, "RAMDisk", &len) : 0;
    if (ramdisk != 0) {
        // Two 64-bit words, base and size, as xnu reads them
        // (iokit/bsddev/IOKitBSDInit.cpp).
        uint64_t rd_addr = len == 16 ? dt_word(ramdisk) | (uint64_t)dt_word(ramdisk + 4) << 32 : 0;
        uint64_t rd_len =
            len == 16 ? dt_word(ramdisk + 8) | (uint64_t)dt_word(ramdisk + 12) << 32 : 0;
        if (len != 16 || rd_len == 0 || (rd_addr & 0xfff) != 0 || rd_addr < ba->kaddr ||
            rd_addr + rd_len > (uint64_t)ba->kaddr + ba->ksize)
            kernel_panic("dt-memory-map-ramdisk-bad", ba);
        serial_puts("TESTKERNEL ramdisk-ok addr=");
        serial_hex64(rd_addr);
        serial_puts(" len=");
        serial_hex64(rd_len);
        serial_puts("\n");
    }
    else if (cmdline_has(ba->CommandLine, "rd=md0")) {
        kernel_panic("dt-memory-map-ramdisk-missing", ba);
    }

    const uint8_t *efi = dt_child(tree, "efi");
    if (efi == 0)
        kernel_panic("dt-efi-missing", ba);
    const uint8_t *vendor = dt_prop(efi, "firmware-vendor", &len);
    if (vendor == 0 || len < 4 || (len & 1) != 0 || vendor[len - 1] != 0 || vendor[len - 2] != 0)
        kernel_panic("dt-efi-firmware-vendor-bad", ba);
    if (dt_prop(efi, "firmware-revision", &len) == 0 || len != 4)
        kernel_panic("dt-efi-firmware-revision-bad", ba);
    const uint8_t *abi = dt_prop(efi, "firmware-abi", &len);
    if (abi == 0 || !strings_equal((const char *)abi, "EFI64"))
        kernel_panic("dt-efi-firmware-abi-bad", ba);

    // Every configuration table is a node with its GUID and address; the
    // ACPI one must lead to a root pointer the kernel can read.
    const uint8_t *tables = dt_child(efi, "configuration-table");
    if (tables == 0 || dt_word(tables + 4) == 0)
        kernel_panic("dt-efi-configuration-table-missing", ba);
    uint32_t table_count = dt_word(tables + 4);
    const uint8_t *table = dt_children(tables);
    int acpi = 0;
    for (uint32_t i = 0; i < table_count; i++) {
        uint64_t address = 0;
        if (dt_prop(table, "guid", &len) == 0 || len != 16 ||
            !dt_u64_prop(table, "table", &address) || address == 0)
            kernel_panic("dt-efi-configuration-table-entry-bad", ba);
        const uint8_t *alias = dt_prop(table, "alias", &len);
        if (alias != 0 && (strings_equal((const char *)alias, "ACPI_20") ||
                           strings_equal((const char *)alias, "ACPI"))) {
            if (address >= 0x100000000ull ||
                *(const volatile uint64_t *)(uintptr_t)address != 0x2052545020445352ull)
                kernel_panic("dt-efi-acpi-table-bad", ba);
            acpi = 1;
        }
        table = dt_skip(table);
    }
    if (!acpi)
        kernel_panic("dt-efi-acpi-table-missing", ba);
    if (dt_child(efi, "runtime-services") == 0)
        kernel_panic("dt-efi-runtime-services-missing", ba);
    const uint8_t *platform = dt_child(efi, "platform");
    if (platform == 0)
        kernel_panic("dt-efi-platform-missing", ba);

    uint32_t nodes = 0;
    uint32_t props = 0;
    dt_count(tree, &nodes, &props);
    serial_puts("DTREE nodes=");
    serial_hex16(nodes);
    serial_puts(" props=");
    serial_hex16(props);
    serial_puts(" tables=");
    serial_hex16(table_count);
    serial_puts(" length=");
    serial_hex16(ba->deviceTreeLength);
    serial_puts("\n");
    return platform;
}

/*
 * /efi/platform: XNU takes TSCFrequency's and FSBFrequency's word for the
 * speed of the time-stamp counter and of the local APIC timer
 * (osfmk/i386/tsc.c). The kernel measures both again, against a clock the
 * loader did not use: channel 2 of the 8254 timer, 1193182 Hz. Each reading
 * of the 8254 sits between two reads of the TSC, and the tightest of a few
 * tries is kept, so a host that stops the virtual CPU for a moment costs a
 * retry, not a wrong answer.
 */
#define PIT_HZ 1193182ull
#define CHECK_PPM 5000ull
#define LAPIC_LVT_TIMER 0x320u
#define LAPIC_INITIAL_COUNT 0x380u
#define LAPIC_CURRENT_COUNT 0x390u
#define LAPIC_DIVIDE 0x3e0u

struct tick {
    uint64_t tsc;
    uint32_t pit;
    uint32_t lapic;
};

static void tick_read(struct tick *out, const volatile uint32_t *lapic)
{
    uint64_t best = UINT64_MAX;
    for (uint32_t i = 0; i < 16; i++) {
        uint64_t a = read_tsc();
        port_write8(0x43, 0x80); // latch channel 2
        uint32_t lo = port_read8(0x42);
        uint32_t hi = port_read8(0x42);
        uint32_t count = lapic[LAPIC_CURRENT_COUNT / 4];
        uint64_t b = read_tsc();
        if (b - a < best) {
            best = b - a;
            out->tsc = a + (b - a) / 2;
            out->pit = lo | (hi << 8);
            out->lapic = count;
        }
    }
}

static uint64_t ppm_apart(uint64_t a, uint64_t b)
{
    uint64_t d = a > b ? a - b : b - a;
    return b == 0 ? UINT64_MAX : d * 1000000ull / b;
}

static void x86_64_platform(struct xnu_boot_args *ba, const uint8_t *platform)
{
    uint64_t tsc_hz = 0, bus_hz = 0, initial = 0;
    if (!dt_u64_prop(platform, "TSCFrequency", &tsc_hz) || tsc_hz == 0)
        kernel_panic("platform-tsc-frequency-missing", ba);
    if (!dt_u64_prop(platform, "FSBFrequency", &bus_hz) || bus_hz == 0)
        kernel_panic("platform-fsb-frequency-missing", ba);
    if (ba->FSBFrequency != bus_hz)
        kernel_panic("platform-fsb-frequency-differs-from-bootargs", ba);
    // The counter's value when the loader started: before now, and not zero.
    if (!dt_u64_prop(platform, "InitialTSC", &initial) || initial == 0 || initial >= read_tsc())
        kernel_panic("platform-initial-tsc-bad", ba);

    uint32_t lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(0x1b));
    // Enabled and in xAPIC mode, which is how the firmware leaves the boot
    // processor on the platform this kernel is a test for.
    if ((lo & 0xc00) != 0x800)
        kernel_panic("platform-lapic-not-xapic", ba);
    volatile uint32_t *lapic = (volatile uint32_t *)(uintptr_t)(lo & 0xfffff000u);

    uint64_t tsc_seen = 0, bus_seen = 0;
    int agreed = 0;
    for (uint32_t attempt = 0; attempt < 8 && !agreed; attempt++) {
        lapic[LAPIC_LVT_TIMER / 4] = 0x00010000u; // masked, one-shot
        lapic[LAPIC_DIVIDE / 4] = 0xb;            // divide by 1
        lapic[LAPIC_INITIAL_COUNT / 4] = 0xffffffffu;
        // Channel 2, gate up, speaker off, mode 0 from 0xffff: 54.9 ms.
        port_write8(0x61, (uint8_t)((port_read8(0x61) & ~0x02u) | 0x01u));
        port_write8(0x43, 0xb0);
        port_write8(0x42, 0xff);
        port_write8(0x42, 0xff);
        struct tick start, end;
        tick_read(&start, lapic);
        do {
            tick_read(&end, lapic);
        } while (end.pit > 0x4000 && end.pit <= start.pit);
        lapic[LAPIC_INITIAL_COUNT / 4] = 0;
        // The counter wrapped, or the window is too short to measure with.
        if (end.pit >= start.pit || start.pit - end.pit < 0x8000 || end.tsc <= start.tsc ||
            end.lapic >= start.lapic)
            continue;
        uint64_t ticks = start.pit - end.pit;
        tsc_seen = (end.tsc - start.tsc) * PIT_HZ / ticks;
        bus_seen = (uint64_t)(start.lapic - end.lapic) * PIT_HZ / ticks;
        agreed =
            ppm_apart(tsc_seen, tsc_hz) <= CHECK_PPM && ppm_apart(bus_seen, bus_hz) <= CHECK_PPM;
    }
    serial_field("CHECK tsc-hz loader=", tsc_hz);
    serial_field(" kernel=", tsc_seen);
    serial_field(" ppm=", ppm_apart(tsc_seen, tsc_hz));
    serial_puts("\n");
    serial_field("CHECK bus-hz loader=", bus_hz);
    serial_field(" kernel=", bus_seen);
    serial_field(" ppm=", ppm_apart(bus_seen, bus_hz));
    serial_puts("\n");
    if (!agreed)
        kernel_panic("platform-frequency-disagrees-with-8254", ba);
}

// boot_args fields whose value the loader must justify (Docs/BootArgs.md).
#if defined(KERNEL_VBASE) && defined(__x86_64__)
static uint32_t kc_le32(const uint8_t *p, uint64_t off)
{
    return (uint32_t)p[off] | ((uint32_t)p[off + 1] << 8) | ((uint32_t)p[off + 2] << 16) |
           ((uint32_t)p[off + 3] << 24);
}

static uint64_t kc_le64(const uint8_t *p, uint64_t off)
{
    uint64_t value = 0;
    for (int i = 7; i >= 0; i--)
        value = (value << 8) | p[off + (uint64_t)i];
    return value;
}

static int kc_starts(const uint8_t *p, uint64_t len, uint64_t at, const char *text)
{
    uint64_t i = 0;
    while (text[i] != 0) {
        if (at + i >= len || p[at + i] != (uint8_t)text[i])
            return 0;
        i++;
    }
    return 1;
}

static uint64_t kc_find(const uint8_t *p, uint64_t len, uint64_t from, const char *text)
{
    uint64_t n = 0;
    while (text[n] != 0)
        n++;
    for (uint64_t i = from; i + n <= len; i++) {
        if (kc_starts(p, len, i, text))
            return i;
    }
    return ~(uint64_t)0;
}

// The collection's chained fixups, walked as xnu walks them
// (osfmk/mach/dyld_kernel_fixups.h, kernel_collection_slide): a place that
// holds an address of the collection holds, in the file, an offset of 30 bits
// from the collection's lowest top-level segment and the distance to the next
// place on its page. A kext's pointers are no addresses before this walk.
// Returns the number of places, or -1 for chains xnu would not walk.
static int64_t kc_walk_chains(uint64_t hdr)
{
    const uint8_t *h = (const uint8_t *)(uintptr_t)hdr;
    uint32_t ncmds = kc_le32(h, 16);
    uint32_t sizeofcmds = kc_le32(h, 20);
    uint64_t text = 0, linkedit = 0, linkedit_off = 0, lowest = ~(uint64_t)0;
    uint64_t data_off = 0, data_size = 0;
    uint64_t cmd = hdr + 32;
    uint64_t end = cmd + sizeofcmds;
    for (uint32_t i = 0; i < ncmds && cmd + 8 <= end; i++) {
        const uint8_t *c = (const uint8_t *)(uintptr_t)cmd;
        uint32_t type = kc_le32(c, 0);
        uint32_t size = kc_le32(c, 4);
        if (size < 8 || cmd + size > end)
            return -1;
        if (type == 0x19u && size >= 72) {
            uint64_t vmaddr = kc_le64(c, 24);
            if (vmaddr < lowest)
                lowest = vmaddr;
            if (kc_starts(c, size, 8, "__TEXT") && c[8 + 6] == 0)
                text = vmaddr;
            if (kc_starts(c, size, 8, "__LINKEDIT")) {
                linkedit = vmaddr;
                linkedit_off = kc_le64(c, 40);
            }
        }
        if (type == 0x80000034u && size >= 16) {
            data_off = kc_le32(c, 8);
            data_size = kc_le32(c, 12);
        }
        cmd += size;
    }
    if (data_size == 0)
        return 0;
    if (text == 0 || linkedit == 0 || data_off < linkedit_off || data_size < 36)
        return -1;
    // The header is read at its physical address; the addresses in it are
    // high-half ones, which start-macho.S maps as well.
    uint64_t slide = KERNEL_VBASE + hdr - text;
    const uint8_t *fixups =
        (const uint8_t *)(uintptr_t)(linkedit + slide + (data_off - linkedit_off));
    uint32_t starts_offset = kc_le32(fixups, 4);
    if (starts_offset + 4 > data_size)
        return -1;
    const uint8_t *starts = fixups + starts_offset;
    uint32_t seg_count = kc_le32(starts, 0);
    if (seg_count > 64 || starts_offset + 4 + 4 * (uint64_t)seg_count > data_size)
        return -1;
    int64_t places = 0;
    for (uint32_t seg = 0; seg < seg_count; seg++) {
        uint32_t info_offset = kc_le32(starts, 4 + 4 * (uint64_t)seg);
        if (info_offset == 0)
            continue;
        if (starts_offset + (uint64_t)info_offset + 22 > data_size)
            return -1;
        const uint8_t *info = starts + info_offset;
        uint32_t page_size = (uint32_t)info[4] | ((uint32_t)info[5] << 8);
        uint32_t format = (uint32_t)info[6] | ((uint32_t)info[7] << 8);
        uint64_t segment_offset = kc_le64(info, 8);
        uint32_t page_count = (uint32_t)info[20] | ((uint32_t)info[21] << 8);
        // DYLD_CHAINED_PTR_X86_64_KERNEL_CACHE
        if (format != 11 || page_size == 0)
            return -1;
        if (starts_offset + (uint64_t)info_offset + 22 + 2 * (uint64_t)page_count > data_size)
            return -1;
        for (uint32_t page = 0; page < page_count; page++) {
            uint32_t start = (uint32_t)info[22 + 2 * page] | ((uint32_t)info[23 + 2 * page] << 8);
            if (start == 0xffffu)
                continue;
            if (start >= page_size)
                return -1;
            uint8_t *place = (uint8_t *)(uintptr_t)(KERNEL_VBASE + hdr + segment_offset +
                                                    (uint64_t)page * page_size + start);
            for (;;) {
                uint64_t raw = kc_le64(place, 0);
                // cacheLevel 0, no authentication.
                if ((raw >> 63) != 0 || ((raw >> 30) & 0x3) != 0)
                    return -1;
                uint64_t value = lowest + slide + (raw & 0x3fffffffu);
                for (int b = 0; b < 8; b++)
                    place[b] = (uint8_t)(value >> (8 * b));
                places++;
                uint64_t next = (raw >> 51) & 0xfffu;
                if (next == 0)
                    break;
                place += next;
            }
        }
    }
    return places;
}

// L1 (design-kernel-collection.md 10.1): follow the collection header, read
// _PrelinkKmodInfo for org.graphyx.testkext from __PRELINK_INFO,__info, and
// call its kmod_info.start from the kext's mapped code. The section, the
// kmod_info and start are high-half addresses; start-macho.S maps the low
// 4 GiB at KERNEL_VBASE as well as at 0, so they are readable in place.
static int kc_start_testkext(struct xnu_boot_args *ba, uint64_t hdr)
{
    const uint8_t *h = (const uint8_t *)(uintptr_t)hdr;
    if (kc_le32(h, 0) != 0xfeedfacfu)
        return -1;
    uint32_t ncmds = kc_le32(h, 16);
    uint32_t sizeofcmds = kc_le32(h, 20);
    const uint8_t *xml = 0;
    uint64_t xml_len = 0;
    uint64_t cmd = hdr + 32;
    uint64_t end = cmd + sizeofcmds;
    for (uint32_t i = 0; i < ncmds && cmd + 8 <= end; i++) {
        const uint8_t *c = (const uint8_t *)(uintptr_t)cmd;
        uint32_t type = kc_le32(c, 0);
        uint32_t size = kc_le32(c, 4);
        if (size < 8 || cmd + size > end)
            return -1;
        if (type == 0x19u && size >= 72 && kc_starts(c, size, 8, "__PRELINK_INFO")) {
            uint32_t nsects = kc_le32(c, 64);
            for (uint32_t s = 0; s < nsects && 72u + (s + 1) * 80u <= size; s++) {
                const uint8_t *sec = c + 72 + s * 80u;
                if (kc_starts(sec, 80, 0, "__info")) {
                    xml = (const uint8_t *)(uintptr_t)kc_le64(sec, 32);
                    xml_len = kc_le64(sec, 40);
                }
            }
        }
        cmd += size;
    }
    if (xml == 0 || xml_len == 0)
        return -1;
    uint64_t arena = KERNEL_VBASE + (uint64_t)ba->kaddr;
    if ((uintptr_t)xml < arena || (uintptr_t)xml + xml_len > arena + ba->ksize)
        return -1;
    uint64_t id = kc_find(xml, xml_len, 0, "<string>org.graphyx.testkext</string>");
    if (id == ~(uint64_t)0)
        return -1;
    uint64_t key = kc_find(xml, xml_len, id, "<key>_PrelinkKmodInfo</key>");
    uint64_t next = kc_find(xml, xml_len, id, "<key>CFBundleIdentifier</key>");
    if (key == ~(uint64_t)0 || (next != ~(uint64_t)0 && next < key))
        return -1;
    uint64_t num = kc_find(xml, xml_len, key, ">0x");
    if (num == ~(uint64_t)0 || num + 19 > xml_len)
        return -1;
    uint64_t kmod = 0;
    for (int k = 0; k < 16; k++) {
        uint8_t ch = xml[num + 3 + (uint64_t)k];
        uint64_t digit;
        if (ch >= '0' && ch <= '9')
            digit = ch - '0';
        else if (ch >= 'a' && ch <= 'f')
            digit = 10u + (ch - 'a');
        else
            return -1;
        kmod = (kmod << 4) | digit;
    }
    if (kmod < arena || kmod + 196 > arena + ba->ksize)
        return -1;
    const uint8_t *km = (const uint8_t *)(uintptr_t)kmod;
    if (!kc_starts(km, 196, 16, "org.graphyx.testkext"))
        return -1;
    uint64_t start = kc_le64(km, 180);
    if (start < arena || start + 16 > arena + ba->ksize)
        return -1;
    int (*fn)(const void *, void *) = (int (*)(const void *, void *))(uintptr_t)start;
    if (fn(km, 0) != 0x544b4f4b)
        return -1;
    serial_print("TESTKERNEL kc kext-start-ok");
    return 0;
}
#endif

static void x86_64_fields(struct xnu_boot_args *ba)
{
    if (ba->debugMode != 0 || ba->flags != 0)
        kernel_panic("bootargs-debugmode-or-flags-set", ba);
    // The image is where it was linked, the loader maps no collection header,
    // and SIP stays fully on: bsd/kern/kern_csr.c reads csrActiveConfig only
    // when flags has kBootArgsFlagCSRActiveConfig, which the loader never sets.
    if (ba->kslide != 0)
        kernel_panic("bootargs-kslide-set", ba);
    // A kernel collection maps its header at K_end and names it here
    // (design-kernel-collection.md 8); a bare kernel has none.
    if (ba->KC_hdrs_vaddr != 0) {
#if defined(KERNEL_VBASE) && defined(__x86_64__)
        uint64_t hdr = ba->KC_hdrs_vaddr;
        uint64_t kend = (uint64_t)ba->kaddr + ba->ksize;
        if ((hdr & 0xfff) != 0 || hdr < (uint64_t)ba->kaddr || hdr + 0x1000 > kend)
            kernel_panic("bootargs-kc-hdrs-set", ba);
        if (kc_le32((const uint8_t *)(uintptr_t)hdr, 0) != 0xfeedfacfu)
            kernel_panic("bootargs-kc-hdrs-set", ba);
        int64_t places = kc_walk_chains(hdr);
        if (places < 0)
            kernel_panic("kc-chains-not-walked", ba);
        serial_puts("KCHAIN places=");
        serial_hex64((uint64_t)places);
        serial_puts("\n");
        if (kc_start_testkext(ba, hdr) != 0)
            kernel_panic("kc-testkext-start-failed", ba);
#else
        kernel_panic("bootargs-kc-hdrs-set", ba);
#endif
    }
    if (ba->csrActiveConfig != 0 || ba->csrCapabilities != 0)
        kernel_panic("bootargs-csr-set", ba);
    if ((ba->kaddr & 0xfff) != 0 || ((ba->kaddr + ba->ksize) & 0xfff) != 0)
        kernel_panic("bootargs-kernel-range-not-page-aligned", ba);
    if (ba->MemoryMapDescriptorVersion != EFI_MEMORY_DESCRIPTOR_VERSION ||
        ba->MemoryMapDescriptorSize < sizeof(struct efi_memory_descriptor) ||
        ba->MemoryMapSize % ba->MemoryMapDescriptorSize != 0)
        kernel_panic("bootargs-mmap-shape-bad", ba);
    // PhysicalMemorySize is the RAM the map describes, summed again here by
    // the rule XNU uses for sane_size (osfmk/i386/i386_vm_init.c).
    uint64_t pages = 0;
    uint32_t entries = ba->MemoryMapSize / ba->MemoryMapDescriptorSize;
    for (uint32_t i = 0; i < entries; i++) {
        const struct efi_memory_descriptor *d = memory_descriptor(ba, i);
        switch (d->type) {
        case EfiLoaderCode:
        case EfiLoaderData:
        case EfiBootServicesCode:
        case EfiBootServicesData:
        case EfiRuntimeServicesCode:
        case EfiRuntimeServicesData:
        case EfiConventionalMemory:
        case EfiACPIReclaimMemory:
        case EfiACPIMemoryNVS:
        case EfiPalCode:
            pages += d->number_of_pages;
            break;
        default:
            break;
        }
    }
    if (ba->PhysicalMemorySize != pages * EFI_PAGE_SIZE)
        kernel_panic("bootargs-physmem-differs-from-map", ba);
}

#if defined(KERNEL_VBASE)
// Table headers carry a CRC-32 of the header computed with the field itself
// zero (UEFI 2.10, 4.2); XNU checks it before it trusts a table
// (osfmk/i386/AT386/model_dep.c, efi_init).
static int table_crc_ok(const struct efi_table_header *hdr)
{
    if (hdr->header_size < sizeof(*hdr) || hdr->header_size > 4096)
        return 0;
    const uint8_t *bytes = (const uint8_t *)hdr;
    uint32_t crc = 0xffffffffu;
    for (uint32_t i = 0; i < hdr->header_size; i++) {
        uint8_t byte = (i >= 16 && i < 20) ? 0 : bytes[i];
        crc ^= byte;
        for (uint32_t bit = 0; bit < 8; bit++)
            crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1)));
    }
    return (crc ^ 0xffffffffu) == hdr->crc32;
}

// Page tables for the runtime window. start-macho.S maps the low 4 GB with
// 2 MB pages; the regions of that map the window lies in are split here so
// each page of the window can point at the firmware's memory, the way XNU's
// efi_init does it with pmap_map_bd.
#define RT_TABLES 24u
static uint64_t rt_tables[RT_TABLES][512] __attribute__((aligned(4096)));
static uint32_t rt_tables_used;
#define PTE_ADDRESS 0x000ffffffffff000ull

// pa | 3 maps the page for reading and writing; 0 takes the mapping away.
static int map_page(uint64_t va, uint64_t entry)
{
    uint64_t cr3;
    __asm__ volatile("mov %%cr3, %0" : "=r"(cr3));
    // The tables are below 4 GB and start-macho.S keeps that mapped at 0.
    uint64_t *pml4 = (uint64_t *)(uintptr_t)(cr3 & PTE_ADDRESS);
    uint64_t *pdpt = (uint64_t *)(uintptr_t)(pml4[(va >> 39) & 511] & PTE_ADDRESS);
    uint64_t *pd = (uint64_t *)(uintptr_t)(pdpt[(va >> 30) & 511] & PTE_ADDRESS);
    uint64_t *pde = &pd[(va >> 21) & 511];
    uint64_t *pt;
    if ((*pde & 0x80) != 0) {
        if (rt_tables_used == RT_TABLES)
            return -1;
        pt = rt_tables[rt_tables_used++];
        uint64_t base = *pde & 0x000fffffffe00000ull;
        for (uint32_t i = 0; i < 512; i++)
            pt[i] = (base + (uint64_t)i * 4096) | 3;
        *pde = ((uint64_t)(uintptr_t)pt - KERNEL_VBASE) | 3;
    }
    else {
        pt = (uint64_t *)(uintptr_t)(*pde & PTE_ADDRESS);
    }
    pt[(va >> 12) & 511] = entry;
    return 0;
}

/*
 * The runtime services, as XNU will find them: every runtime region has an
 * address in the window boot_args names, inside the range the kernel's static
 * map covers; the system table is reached through efiSystemTable; and the
 * services run when called through those addresses, which is only true if
 * the loader told the firmware about them with SetVirtualAddressMap.
 */
static void x86_64_runtime(struct xnu_boot_args *ba, const uint8_t *tree)
{
    uint64_t kernel_end = (uint64_t)ba->kaddr + ba->ksize;
    uint64_t window = (uint64_t)ba->efiRuntimeServicesPageStart * EFI_PAGE_SIZE;
    uint64_t window_bytes = (uint64_t)ba->efiRuntimeServicesPageCount * EFI_PAGE_SIZE;
    if (window_bytes == 0)
        kernel_panic("runtime-window-empty", ba);
    if (window < ba->kaddr || window + window_bytes > kernel_end)
        kernel_panic("runtime-window-outside-ksize", ba);
    if (ba->efiRuntimeServicesVirtualPageStart != (KERNEL_VBASE + window) / EFI_PAGE_SIZE)
        kernel_panic("runtime-window-virtual-start-bad", ba);
    // The window's own pages are given up: nothing the kernel reads is there
    // (boot_args arrives as a physical address, which start-macho.S maps).
    if (window < (uint64_t)ba->MemoryMap + ba->MemoryMapSize ||
        window < (uint64_t)ba->deviceTreeP + ba->deviceTreeLength ||
        window < (uint64_t)(uintptr_t)ba + sizeof(*ba))
        kernel_panic("runtime-window-overlaps-loader-data", ba);

    uint64_t low = KERNEL_VBASE + window;
    uint64_t high = low + window_bytes;
    uint32_t entries = ba->MemoryMapSize / ba->MemoryMapDescriptorSize;
    uint32_t regions = 0;
    uint64_t pages = 0;
    for (uint32_t i = 0; i < entries; i++) {
        const struct efi_memory_descriptor *d = memory_descriptor(ba, i);
        if ((d->attribute & EFI_MEMORY_RUNTIME) == 0) {
            if (d->virtual_start != 0)
                kernel_panic("runtime-virtual-address-on-boot-memory", ba);
            continue;
        }
        uint64_t bytes = d->number_of_pages * EFI_PAGE_SIZE;
        if ((d->virtual_start & 0xfff) != 0 || d->virtual_start < low ||
            d->virtual_start + bytes > high)
            kernel_panic("runtime-virtual-address-outside-window", ba);
        // The firmware's memory stays where it is, outside the kernel's range.
        if (d->physical_start < kernel_end && d->physical_start + bytes > ba->kaddr)
            kernel_panic("runtime-region-inside-kernel-range", ba);
        for (uint32_t j = 0; j < i; j++) {
            const struct efi_memory_descriptor *o = memory_descriptor(ba, j);
            if ((o->attribute & EFI_MEMORY_RUNTIME) != 0 &&
                d->virtual_start < o->virtual_start + o->number_of_pages * EFI_PAGE_SIZE &&
                o->virtual_start < d->virtual_start + bytes)
                kernel_panic("runtime-virtual-addresses-overlap", ba);
        }
        for (uint64_t page = 0; page < d->number_of_pages; page++)
            if (map_page(d->virtual_start + page * EFI_PAGE_SIZE,
                         (d->physical_start + page * EFI_PAGE_SIZE) | 3) != 0)
                kernel_panic("runtime-window-larger-than-test-tables", ba);
        regions++;
        pages += d->number_of_pages;
    }
    if (regions == 0)
        kernel_panic("runtime-no-regions", ba);
    // XNU has no mapping of the firmware's memory at its physical address,
    // so this kernel takes its own away before it calls anything: firmware
    // code that still used an address from before SetVirtualAddressMap would
    // fault here instead of passing by accident. (The map of the low 4 GB at 0
    // and the one at KERNEL_VBASE share their tables, so the window is
    // filled first and stays.)
    for (uint32_t i = 0; i < entries; i++) {
        const struct efi_memory_descriptor *d = memory_descriptor(ba, i);
        if ((d->attribute & EFI_MEMORY_RUNTIME) == 0)
            continue;
        for (uint64_t page = 0; page < d->number_of_pages; page++) {
            uint64_t pa = d->physical_start + page * EFI_PAGE_SIZE;
            if (pa < 0x100000000ull && map_page(pa, 0) != 0)
                kernel_panic("runtime-regions-larger-than-test-tables", ba);
        }
    }
    uint64_t cr;
    __asm__ volatile("mov %%cr3, %0\n\tmov %0, %%cr3" : "=&r"(cr));
    serial_puts("CHECK runtime regions=");
    serial_hex16(regions);
    serial_field(" pages=", pages);
    serial_field(" window=", low);
    serial_field(" window-pages=", ba->efiRuntimeServicesPageCount);
    serial_puts("\n");

    // XNU: ml_static_ptovirt(efiSystemTable), signature, CRC, then the same
    // for the runtime services table (efi_init).
    const struct efi_system_table *st =
        (const struct efi_system_table *)(KERNEL_VBASE | (uint64_t)ba->efiSystemTable);
    if ((uint64_t)(uintptr_t)st < low || (uint64_t)(uintptr_t)st + sizeof(*st) > high)
        kernel_panic("runtime-system-table-outside-window", ba);
    if (st->hdr.signature != EFI_SYSTEM_TABLE_SIGNATURE)
        kernel_panic("runtime-system-table-signature-bad", ba);
    if (!table_crc_ok(&st->hdr))
        kernel_panic("runtime-system-table-crc-bad", ba);
    const struct efi_runtime_services *rt = st->runtime_services;
    if ((uint64_t)(uintptr_t)rt < low || (uint64_t)(uintptr_t)rt + sizeof(*rt) > high)
        kernel_panic("runtime-services-table-outside-window", ba);
    if (rt->hdr.signature != EFI_RUNTIME_SERVICES_SIGNATURE)
        kernel_panic("runtime-services-signature-bad", ba);
    if (!table_crc_ok(&rt->hdr))
        kernel_panic("runtime-services-crc-bad", ba);
    // The firmware rewrote the table's entries too, or it was never told.
    if ((uint64_t)(uintptr_t)rt->get_time < low || (uint64_t)(uintptr_t)rt->get_time >= high ||
        (uint64_t)(uintptr_t)rt->get_variable < low ||
        (uint64_t)(uintptr_t)rt->get_variable >= high)
        kernel_panic("runtime-services-not-converted", ba);
    uint64_t dt_table = 0;
    const uint8_t *node = dt_child(dt_child(tree, "efi"), "runtime-services");
    if (!dt_u64_prop(node, "table", &dt_table) || dt_table != (uint64_t)(uintptr_t)rt)
        kernel_panic("runtime-services-differs-from-device-tree", ba);

    // The firmware's code may use SSE: no emulation, FXSAVE and SIMD
    // exceptions enabled, as an operating system has it by this point.
    __asm__ volatile("mov %%cr0, %0" : "=r"(cr));
    cr = (cr & ~0xcull) | 0x22;
    __asm__ volatile("mov %0, %%cr0" : : "r"(cr));
    __asm__ volatile("mov %%cr4, %0" : "=r"(cr));
    cr |= 0x600;
    __asm__ volatile("mov %0, %%cr4" : : "r"(cr));

    struct efi_time now;
    efi_status status = rt->get_time(&now, 0);
    serial_field("CHECK get-time status=", (uint64_t)status);
    serial_puts(" year=");
    serial_hex16(now.year);
    serial_puts(" month=");
    serial_hex16(now.month);
    serial_puts(" day=");
    serial_hex16(now.day);
    serial_puts("\n");
    if (status != EFI_SUCCESS || now.year < 2020 || now.year > 2200 || now.month < 1 ||
        now.month > 12 || now.day < 1 || now.day > 31 || now.hour > 23 || now.minute > 59)
        kernel_panic("runtime-get-time-failed", ba);

    // The variable store: the first variable the firmware lists must read
    // back, and a name nobody set must be reported as not found.
    static efi_char16 name[256];
    static uint8_t value[2048];
    uint8_t guid[16];
    efi_uintn size = sizeof(name);
    name[0] = 0;
    status = rt->get_next_variable_name(&size, name, guid);
    serial_field("CHECK get-next-variable-name status=", (uint64_t)status);
    serial_puts("\n");
    if (status != EFI_SUCCESS || name[0] == 0)
        kernel_panic("runtime-get-next-variable-name-failed", ba);
    size = sizeof(value);
    uint32_t attributes = 0;
    status = rt->get_variable(name, guid, &attributes, &size, value);
    serial_field("CHECK get-variable status=", (uint64_t)status);
    serial_field(" size=", size);
    serial_puts(" attributes=");
    serial_hex16(attributes);
    serial_puts("\n");
    if ((status != EFI_SUCCESS && status != EFI_BUFFER_TOO_SMALL) || size == 0)
        kernel_panic("runtime-get-variable-failed", ba);
    static const efi_char16 absent[] = {'N', 'o', 'S', 'u', 'c', 'h', 'V', 'a', 'r', 0};
    static const uint8_t absent_guid[16] = {0x42, 0x54, 0x4e, 0x4f, 0x53, 0x54, 0x45, 0x53,
                                            0x54, 0x2d, 0x57, 0x32, 0x44, 0x2d, 0x58, 0x33};
    size = sizeof(value);
    status = rt->get_variable(absent, absent_guid, 0, &size, value);
    serial_field("CHECK get-variable-absent status=", (uint64_t)status);
    serial_puts("\n");
    if (status != EFI_NOT_FOUND)
        kernel_panic("runtime-get-variable-absent-not-reported", ba);
}

static int bytes_equal(const uint8_t *a, const uint8_t *b, uint32_t len)
{
    for (uint32_t i = 0; i < len; i++)
        if (a[i] != b[i])
            return 0;
    return 1;
}

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t le64(const uint8_t *p)
{
    return (uint64_t)le32(p) | ((uint64_t)le32(p + 4) << 32);
}

static int sum_zero(const uint8_t *p, uint32_t len)
{
    uint8_t sum = 0;
    for (uint32_t i = 0; i < len; i++)
        sum = (uint8_t)(sum + p[i]);
    return sum == 0;
}

// XNU translates efiboot's virtual addresses by clearing the high bits
// (osfmk/i386/AT386/model_dep.c, efi_efiboot_virtual_to_physical).
static uint64_t efi_phys(uint64_t addr)
{
    if (addr >= KERNEL_VBASE)
        return addr & (0x40000000ull - 1);
    return addr;
}

static const uint8_t *acpi_table(uint64_t root_pa, const uint8_t *sig, int wide)
{
    const uint8_t *root = (const uint8_t *)(uintptr_t)root_pa;
    if (root_pa == 0 || !bytes_equal(root, sig, 4))
        return 0;
    uint32_t len = le32(root + 4);
    if (len < 36 || !sum_zero(root, len))
        return 0;
    uint32_t step = wide ? 8 : 4;
    for (uint32_t off = 36; off + step <= len; off += step) {
        uint64_t pa = wide ? le64(root + off) : le32(root + off);
        const uint8_t *table = (const uint8_t *)(uintptr_t)pa;
        if (pa == 0 || !bytes_equal(table, (const uint8_t *)"APIC", 4))
            continue;
        uint32_t tlen = le32(table + 4);
        if (tlen >= 44 && sum_zero(table, tlen))
            return table;
    }
    return 0;
}

static uint32_t madt_cpus(const uint8_t *madt)
{
    uint32_t len = le32(madt + 4);
    uint32_t count = 0;
    for (uint32_t off = 44; off + 2 <= len;) {
        uint8_t type = madt[off];
        uint8_t elen = madt[off + 1];
        if (elen < 2 || off + elen > len)
            return 0;
        if (type == 0 && elen >= 8 && (le32(madt + off + 4) & 1u) != 0)
            count++;
        off += elen;
    }
    return count;
}

// R1 (Docs/design/w2d/design-platform-kexts.md 9): the count
// acpi_count_enabled_logical_processors reads the way XNU does, through
// PHYSMAP_PTOV of the low 32 bits of efiSystemTable. The identity map here
// stands in for the physmap of the low 4 GB.
static void x86_64_madt(struct xnu_boot_args *ba)
{
    static const uint8_t rsdp_v2[16] = {0x71, 0xe8, 0x68, 0x88, 0xf1, 0xe4, 0xd3, 0x11,
                                        0xbc, 0x22, 0x00, 0x80, 0xc7, 0x3c, 0x88, 0x81};
    static const uint8_t rsdp_v1[16] = {0x30, 0x2d, 0x9d, 0xeb, 0x88, 0x2d, 0xd3, 0x11,
                                        0x9a, 0x16, 0x00, 0x90, 0x27, 0x3f, 0xc1, 0x4d};
    uint32_t count = 0;
    uint64_t est_pa = efi_phys((uint64_t)ba->efiSystemTable);
    const struct efi_system_table *est = (const void *)(uintptr_t)est_pa;
    if (est_pa != 0 && est->hdr.signature == EFI_SYSTEM_TABLE_SIGNATURE &&
        table_crc_ok(&est->hdr)) {
        uint64_t cfg_pa = efi_phys((uint64_t)(uintptr_t)est->configuration_table);
        const struct efi_configuration_table *cfg = (const void *)(uintptr_t)cfg_pa;
        uint64_t rsdp_pa = 0;
        uint64_t rsdp_v1_pa = 0;
        if (cfg_pa != 0) {
            for (uint64_t i = 0; i < est->number_of_table_entries; i++) {
                uint64_t table = (uint64_t)(uintptr_t)cfg[i].table;
                if (bytes_equal(cfg[i].guid, rsdp_v2, 16) && table != 0) {
                    rsdp_pa = efi_phys(table);
                    break;
                }
                if (bytes_equal(cfg[i].guid, rsdp_v1, 16) && rsdp_v1_pa == 0 && table != 0)
                    rsdp_v1_pa = efi_phys(table);
            }
        }
        if (rsdp_pa == 0)
            rsdp_pa = rsdp_v1_pa;
        const uint8_t *rsdp = (const uint8_t *)(uintptr_t)rsdp_pa;
        if (rsdp_pa != 0 && bytes_equal(rsdp, (const uint8_t *)"RSD PTR ", 8) &&
            sum_zero(rsdp, 20)) {
            uint8_t revision = rsdp[15];
            uint64_t root_pa = 0;
            int wide = 0;
            if (revision >= 2) {
                uint32_t rlen = le32(rsdp + 20);
                if (rlen >= 36 && sum_zero(rsdp, rlen)) {
                    root_pa = le64(rsdp + 24);
                    wide = 1;
                }
            }
            if (root_pa == 0 && revision < 2)
                root_pa = le32(rsdp + 16);
            if (root_pa != 0) {
                const uint8_t *madt = acpi_table(
                    root_pa, wide ? (const uint8_t *)"XSDT" : (const uint8_t *)"RSDT", wide);
                if (madt != 0)
                    count = madt_cpus(madt);
            }
        }
    }
    serial_field("CHECK madt-cpus=", count);
    serial_puts("\n");
}
#else
// The ELF kernel is not entered the way XNU is and runs on the firmware's own
// page tables, so the loader leaves the firmware's addresses alone: no window,
// no virtual addresses, and the system table where the firmware built it.
static void x86_64_runtime(struct xnu_boot_args *ba, const uint8_t *tree)
{
    (void)tree;
    if (ba->efiRuntimeServicesPageStart != 0 || ba->efiRuntimeServicesPageCount != 0 ||
        ba->efiRuntimeServicesVirtualPageStart != 0)
        kernel_panic("runtime-window-without-xnu-entry", ba);
    uint32_t entries = ba->MemoryMapSize / ba->MemoryMapDescriptorSize;
    for (uint32_t i = 0; i < entries; i++)
        if (memory_descriptor(ba, i)->virtual_start != 0)
            kernel_panic("runtime-virtual-address-without-xnu-entry", ba);
    const struct efi_system_table *st =
        (const struct efi_system_table *)(uintptr_t)ba->efiSystemTable;
    if (st == 0 || st->hdr.signature != EFI_SYSTEM_TABLE_SIGNATURE)
        kernel_panic("runtime-system-table-signature-bad", ba);
}
#endif
#endif

static int dt_span_equal(const uint8_t *a, const uint8_t *b, uint32_t len)
{
    for (uint32_t i = 0; i < len; i++)
        if (a[i] != b[i])
            return 0;
    return 1;
}

static void dt_check(struct xnu_boot_args *ba)
{
    if (ba->deviceTreeP == 0 || ba->deviceTreeLength < 12)
        kernel_panic("dt-missing", ba);
    // The tree is loader memory below 4 GB. The x86_64 Mach-O kernel reads it
    // through the high-half offset it was linked at; the ELF kernels run
    // identity. The arm64 loader already hands over a virtual address
    // (virtBase + offset, Boot/loader/main.c), so the Mach-O kernel runs with
    // the MMU off at its physical address and removes that slide.
    uint64_t tree_pa = ba->deviceTreeP;
#if defined(KERNEL_VBASE) && defined(__aarch64__)
    tree_pa -= KERNEL_VBASE;
#elif defined(KERNEL_VBASE)
    tree_pa += KERNEL_VBASE;
#endif
    const uint8_t *tree = (const uint8_t *)(uintptr_t)tree_pa;
    uint32_t len = 0;
    const uint8_t *name = dt_prop(tree, "name", &len);
    if (name == 0 || len < 2 || ((const char *)name)[0] != '/')
        kernel_panic("dt-root-name-bad", ba);
    const uint8_t *compat = dt_prop(tree, "compatible", &len);
#if defined(__x86_64__)
    static const char want_compat[] = "ACPI\0graphyx,vm";
    if (compat == 0 || len != sizeof(want_compat) ||
        !dt_span_equal(compat, (const uint8_t *)want_compat, len))
        kernel_panic("dt-compatible-bad", ba);
#else
    static const char want_compat[] = "graphyx,vm";
    if (compat == 0 || len != sizeof(want_compat) ||
        !dt_span_equal(compat, (const uint8_t *)want_compat, len))
        kernel_panic("dt-compatible-bad", ba);
#endif
    if (dt_child(tree, "options") == 0)
        kernel_panic("dt-options-missing", ba);
#if defined(__x86_64__)
    serial_puts("DTREE compatible=ACPI,graphyx,vm options=1\n");
#else
    serial_puts("DTREE compatible=graphyx,vm options=1\n");
#endif
    const uint8_t *chosen = dt_child(tree, "chosen");
    const uint8_t *args = chosen != 0 ? dt_prop(chosen, "boot-args", &len) : 0;
    if (args == 0 || !strings_equal((const char *)args, ba->CommandLine))
        kernel_panic("dt-chosen-boot-args-bad", ba);
    // What the loader says about the chain it proved (BOOT-TRUST.md section
    // 8): names and sizes are checked here, and the values are printed for the
    // boot tests to compare with the manifest they signed.
    const uint8_t *hash = dt_prop(chosen, "boot-manifest-hash", &len);
    if (hash == 0 || len != 48)
        kernel_panic("dt-boot-manifest-hash-bad", ba);
    const uint8_t *trust = dt_child(chosen, "boot-policy");
    if (trust == 0)
        kernel_panic("dt-boot-policy-missing", ba);
    static const struct {
        char name[12]; // in place: this kernel may hold no absolute address
        uint32_t length;
    } trust_fields[] = {{"epoch", 8},     {"policy", 8},    {"key-id", 4},     {"build-id", 16},
                        {"developer", 4}, {"test-keys", 4}, {"secure-boot", 4}};
    serial_puts("DTREE boot-policy");
    for (uint32_t i = 0; i < sizeof(trust_fields) / sizeof(trust_fields[0]); i++) {
        const uint8_t *value = dt_prop(trust, trust_fields[i].name, &len);
        if (value == 0 || len != trust_fields[i].length)
            kernel_panic("dt-boot-policy-field-bad", ba);
        if (len == 16)
            continue;
        uint64_t number = 0;
        for (uint32_t b = 0; b < len; b++)
            number |= (uint64_t)value[b] << (8 * b);
        serial_puts(" ");
        serial_puts(trust_fields[i].name);
        serial_puts("=");
        serial_hex64(number);
    }
    serial_puts("\n");
#if defined(__x86_64__)
    if (dt_child(tree, "cpus") != 0)
        kernel_panic("dt-cpus-unexpected", ba);
    const uint8_t *platform = x86_64_tree(ba, tree);
    serial_print("TESTKERNEL dt-ok x86_64");
    x86_64_fields(ba);
    x86_64_platform(ba, platform);
#if defined(KERNEL_VBASE)
    x86_64_madt(ba);
#endif
    serial_print("TESTKERNEL platform-ok");
    x86_64_runtime(ba, tree);
#if defined(KERNEL_VBASE)
    serial_print("TESTKERNEL runtime-ok");
#endif
#else
    const uint8_t *cpus = dt_child(tree, "cpus");
    const uint8_t *cpu = cpus != 0 ? dt_child(cpus, "cpu@0") : 0;
    const uint8_t *reg = cpu != 0 ? dt_prop(cpu, "reg", &len) : 0;
    if (reg == 0 || len != 4 || dt_word(reg) != 0)
        kernel_panic("dt-cpu-reg-bad", ba);
    const uint8_t *type = dt_prop(cpu, "device_type", &len);
    if (type == 0 || !strings_equal((const char *)type, "cpu"))
        kernel_panic("dt-cpu-device-type-bad", ba);
    uint32_t nodes = 0;
    uint32_t props = 0;
    dt_count(tree, &nodes, &props);
    serial_puts("TESTKERNEL dt-ok nodes=");
    serial_hex16(nodes);
    serial_puts(" props=");
    serial_hex16(props);
    serial_puts("\n");
#endif
}

// clang's arm64 Apple __builtin_return_address emits xpaci, which a QEMU CPU
// model without pointer authentication takes as UNDEFINED. The test kernel
// signs no return address, so on the Mach-O arm64 build the value is x30 at
// the point of the read (each use is the first statement of its function).
#if defined(__aarch64__) && defined(__APPLE__)
#define RETURN_ADDRESS() return_address_x30()
static __attribute__((always_inline)) inline void *return_address_x30(void)
{
    void *lr;
    __asm__ volatile("mov %0, x30" : "=r"(lr));
    return lr;
}
#else
#define RETURN_ADDRESS() __builtin_return_address(0)
#endif

#if defined(KERNEL_VBASE) && !defined(__aarch64__)
#define CR0_PG 0x80000000u
#define CR4_PAE 0x00000020u
#define CR4_PCIDE 0x00020000u
#define EFER_LME 0x00000100u

// Control registers as the loader left them, saved by start-macho.S.
extern __attribute__((visibility("hidden"))) uint32_t entry_cr0;
extern __attribute__((visibility("hidden"))) uint32_t entry_cr4;
extern __attribute__((visibility("hidden"))) uint32_t entry_efer;

// Segment selectors and GDTR as the loader left them, saved by start-macho.S
// before it loads its own.
extern __attribute__((visibility("hidden"))) uint16_t entry_ds;
extern __attribute__((visibility("hidden"))) uint16_t entry_es;
extern __attribute__((visibility("hidden"))) uint16_t entry_fs;
extern __attribute__((visibility("hidden"))) uint16_t entry_gs;
extern __attribute__((visibility("hidden"))) uint16_t entry_ss;
struct __attribute__((packed)) gdtr32 {
    uint16_t limit;
    uint32_t base;
};
extern __attribute__((visibility("hidden"))) struct gdtr32 entry_gdtr;

// S04 step 5: each data selector names a flat descriptor in the loader's GDT,
// base 0, 4 GB limit (0xfffff pages), present, writable data, 32-bit. The GDT
// lies below 4 GB, which start-macho.S keeps mapped at 0.
static int entry_flat_data(uint16_t sel)
{
    uint32_t index = sel & ~7u;
    if ((sel & 4) != 0 || index == 0 || index + 7 > entry_gdtr.limit)
        return 0;
    uint64_t d = *(const volatile uint64_t *)((uintptr_t)entry_gdtr.base + index);
    uint64_t base = ((d >> 16) & 0xffffff) | ((d >> 56) << 24);
    uint64_t limit = (d & 0xffff) | ((d >> 32) & 0xf0000);
    uint32_t access = (uint32_t)(d >> 40) & 0xff;
    uint32_t flags = (uint32_t)(d >> 52) & 0xf;
    // 0x92: present, ring 0, writable data, either value of the accessed bit;
    // 0xc: 4 KB granularity and 32-bit.
    return base == 0 && limit == 0xfffff && (access & 0xfe) == 0x92 && (flags & 0xc) == 0xc;
}
#endif

__attribute__((noinline)) static void kernel_panic(const char *reason, struct xnu_boot_args *ba)
{
    saved_frames[frame_count++] = RETURN_ADDRESS();

    serial_puts("PANIC BEGIN magic=");
    serial_hex16(PANIC_MAGIC);
    serial_puts(" rev=1\n");
    serial_puts("PSTR ");
    serial_print(reason);
    serial_puts("BOOTARGS ptr=");
    serial_hex64((uint64_t)ba);
    serial_puts(" version=");
    serial_hex16(ba->Version);
#if defined(__aarch64__)
    serial_puts(" physBase=");
    serial_hex16((uint32_t)ba->physBase);
    serial_puts(" memSize=");
    serial_hex16((uint32_t)ba->memSize);
    serial_puts(" dt=");
    serial_hex16((uint32_t)ba->deviceTreeP);
    serial_puts(" dtlen=");
    serial_hex16(ba->deviceTreeLength);
    serial_puts("\n");
#else
    serial_puts(" efiMode=");
    serial_hex16(ba->efiMode);
    serial_puts(" mmap_size=");
    serial_hex16(ba->MemoryMapSize);
    serial_puts(" mmap_dsize=");
    serial_hex16(ba->MemoryMapDescriptorSize);
    serial_puts(" kaddr=");
    serial_hex16(ba->kaddr);
    serial_puts(" ksize=");
    serial_hex16(ba->ksize);
    serial_puts("\n");

    uint32_t entries = 0;
    uint64_t conventional_pages = 0;
    if (ba->MemoryMapDescriptorSize && ba->MemoryMap) {
        entries = ba->MemoryMapSize / ba->MemoryMapDescriptorSize;
        for (uint32_t i = 0; i < entries; i++) {
            const struct efi_memory_descriptor *d = memory_descriptor(ba, i);
            if (d->type == EfiConventionalMemory)
                conventional_pages += d->number_of_pages;
        }
    }
    serial_puts("MEMMAP entries=");
    serial_hex16(entries);
    serial_puts(" conventional_pages=");
    serial_hex16((uint32_t)conventional_pages);
    serial_puts("\n");
#endif

    for (uint32_t i = 0; i < frame_count; i++) {
        serial_puts("FRAME ");
        serial_hex64((uint64_t)saved_frames[i]);
        serial_puts("\n");
    }
    serial_print("PANIC END");

    for (;;)
#if defined(__x86_64__)
        __asm__ volatile("cli; hlt");
#elif defined(__riscv)
        __asm__ volatile("wfi");
#else
        __asm__ volatile("wfe");
#endif
}

__attribute__((noinline)) static void probe_layer3(struct xnu_boot_args *ba)
{
    saved_frames[frame_count++] = RETURN_ADDRESS();
    kernel_panic("probe-reached", ba);
}

__attribute__((noinline)) static void probe_layer2(struct xnu_boot_args *ba)
{
    saved_frames[frame_count++] = RETURN_ADDRESS();
    probe_layer3(ba);
}

__attribute__((noinline)) static void probe_layer1(struct xnu_boot_args *ba)
{
    saved_frames[frame_count++] = RETURN_ADDRESS();
    probe_layer2(ba);
}

void kmain(struct xnu_boot_args *ba)
{
    serial_init();
    serial_print("TESTKERNEL boot");
    if (ba == 0)
        kernel_panic("bootargs-null", ba);
    if (ba->Version != BOOT_ARGS_VERSION)
        kernel_panic("bootargs-version-bad", ba);
    if (ba->Revision != BOOT_ARGS_REVISION)
        kernel_panic("bootargs-revision-bad", ba);
    // The line the loader took from the firmware or from \boot.cfg, as the
    // kernel sees it: the smoke sets one and reads this back (S04).
    serial_print("TESTKERNEL cmdline");
    serial_print(ba->CommandLine);
    serial_print("\n");
#if defined(__aarch64__)
    if (ba->physBase == 0 || ba->memSize == 0)
        kernel_panic("bootargs-mem-empty", ba);
    if (ba->topOfKernelData <= ba->physBase || ba->topOfKernelData > ba->physBase + ba->memSize)
        kernel_panic("bootargs-topofkerneldata-bad", ba);
    if (ba->deviceTreeP == 0 || ba->deviceTreeLength == 0)
        kernel_panic("bootargs-dt-missing", ba);
    // memSize is the window xnu may use, which ends below a framebuffer in RAM;
    // memSizeActual is all the memory there is (arm_vm_init.c), so never less.
    if (ba->memSizeActual < ba->memSize)
        kernel_panic("bootargs-memsizeactual-bad", ba);
    if (ba->bootFlags != 0)
        kernel_panic("bootargs-bootflags-set", ba);
    // S04: hand-off enters at EL1 with the MMU and caches off. Read it here,
    // because the loader can only promise it.
    uint64_t el, sctlr;
    __asm__ volatile("mrs %0, CurrentEL" : "=r"(el));
    __asm__ volatile("mrs %0, sctlr_el1" : "=r"(sctlr));
    if ((el & 0xc) != (1u << 2))
        kernel_panic("bootargs-not-el1", ba);
    if ((sctlr & 0x1005) != 0)
        kernel_panic("bootargs-mmu-or-caches-on", ba);
    // WP1.2, the EL2 hand-off: CNTHCTL_EL2.EL1PCTEN (bit 0) gates EL1 reads of
    // CNTPCT_EL0 (Arm ARM D13.2.37), so a trap, not this panic, means the
    // hand-off left it clear. Two reads that move forward prove the counter is
    // live; QEMU TCG may not advance it between adjacent reads.
    uint64_t t0, t1 = 0;
    __asm__ volatile("mrs %0, cntpct_el0" : "=r"(t0));
    for (uint32_t i = 0; i < 1000000; i++) {
        __asm__ volatile("mrs %0, cntpct_el0" : "=r"(t1));
        if (t1 > t0)
            break;
    }
    if (t1 <= t0)
        kernel_panic("bootargs-cntpct-stuck", ba);
    // WP1.2: CPTR_EL2.TFP (bit 10) and CPACR_EL1.FPEN gate FP/SIMD at EL1. A
    // trap would not reach a panic, so run one instruction and read the value.
    // The kernel is built -mgeneral-regs-only, which also tells the assembler
    // there is no FP, so the block names the base architecture it needs.
    uint64_t fp;
    __asm__ volatile(".arch armv8-a+fp\n\tfmov d0, #1.0\n\tfmov %0, d0" : "=r"(fp));
    if (fp != 0x3ff0000000000000ull)
        kernel_panic("bootargs-fp-not-run", ba);
    serial_print(
        "TESTKERNEL fields=revision-version-physbase-memsize-topofkerneldata-dt-el1-mmuoff-cnt-fp");
#else
    if (ba->efiMode != BOOT_ARGS_EFIMODE64)
        kernel_panic("bootargs-efimode-bad", ba);
    if (ba->MemoryMap == 0 || ba->MemoryMapSize == 0 || ba->MemoryMapDescriptorSize == 0)
        kernel_panic("bootargs-mmap-empty", ba);
    if (ba->kaddr == 0 || ba->ksize == 0)
        kernel_panic("bootargs-kaddr-empty", ba);
    if (!map_covers(ba, ba->kaddr, (uint64_t)ba->kaddr + ba->ksize))
        kernel_panic("bootargs-mmap-misses-kernel", ba);
    if (ba->PhysicalMemorySize == 0)
        kernel_panic("bootargs-physmem-zero", ba);
    // BUG-25: the loader's own data (boot_args, device tree, memory map) must
    // sit inside the range ksize describes, or XNU can hand it out again.
    if (ba->bootMemStart < ba->kaddr ||
        ba->bootMemStart + ba->bootMemSize > (uint64_t)ba->kaddr + ba->ksize)
        kernel_panic("bootargs-bootmem-outside-ksize", ba);
    if (ba->bootMemStart > (uintptr_t)ba || (uintptr_t)ba >= ba->bootMemStart + ba->bootMemSize)
        kernel_panic("bootargs-not-in-bootmem", ba);
    if (ba->deviceTreeP < ba->bootMemStart ||
        (uint64_t)ba->deviceTreeP + ba->deviceTreeLength > ba->bootMemStart + ba->bootMemSize)
        kernel_panic("bootargs-dt-outside-bootmem", ba);
    if ((uint64_t)ba->MemoryMap < ba->bootMemStart ||
        (uint64_t)ba->MemoryMap + ba->MemoryMapSize > ba->bootMemStart + ba->bootMemSize)
        kernel_panic("bootargs-mmap-outside-bootmem", ba);
    if (ba->pciConfigSpaceBaseAddress == 0 &&
        (ba->pciConfigSpaceStartBusNumber != 0 || ba->pciConfigSpaceEndBusNumber != 0))
        kernel_panic("bootargs-pci-bus-without-base", ba);
    if (ba->pciConfigSpaceBaseAddress != 0 &&
        ba->pciConfigSpaceStartBusNumber > ba->pciConfigSpaceEndBusNumber)
        kernel_panic("bootargs-pci-bus-order", ba);
#if defined(__x86_64__)
    // S04: the firmware QEMU q35 emulates describes its ECAM window in MCFG, and
    // x86_64 XNU reaches the boot device through config space, so a smoke that
    // finds no window means the loader did not read the table.
    if (ba->pciConfigSpaceBaseAddress == 0)
        kernel_panic("bootargs-pci-window-missing", ba);
#endif
    serial_print("TESTKERNEL fields=revision-version-efimode-mmap-kaddr-ksize-physmem-bootmem-pci");
#endif
    // S04: a Video the loader recorded must describe pixels the kernel can
    // index. A firmware with no graphics output leaves it empty, which is what
    // the headless smoke boots with (-vga none); a real GOP mode must be whole.
    if (ba->Video.v_width != 0 || ba->Video.v_height != 0) {
        if (ba->Video.v_display != VIDEO_GRAPHICS_MODE)
            kernel_panic("bootargs-video-display-bad", ba);
        if (ba->Video.v_baseAddr == 0 || ba->Video.v_depth % 8 != 0)
            kernel_panic("bootargs-video-mode-bad", ba);
        if (ba->Video.v_rowBytes < (uint64_t)ba->Video.v_width * (ba->Video.v_depth / 8))
            kernel_panic("bootargs-video-row-bad", ba);
#if !defined(__aarch64__)
        // x86_64 carries the mode twice, once per layout; they must agree.
        if (ba->VideoV1.v_baseAddr != ba->Video.v_baseAddr ||
            ba->VideoV1.v_display != ba->Video.v_display ||
            ba->VideoV1.v_rowBytes != ba->Video.v_rowBytes ||
            ba->VideoV1.v_width != ba->Video.v_width ||
            ba->VideoV1.v_height != ba->Video.v_height || ba->VideoV1.v_depth != ba->Video.v_depth)
            kernel_panic("bootargs-video-layout-bad", ba);
#endif
    }
#if defined(KERNEL_VBASE)
    // The arm64 Mach-O kernel runs identity with the MMU off, so &kmain there
    // resolves to the physical address; the loader's virtBase is the link
    // base it placed the image at (S04).
#if defined(__aarch64__)
    if (ba->virtBase < KERNEL_VBASE)
#else
    if ((uintptr_t)&kmain < KERNEL_VBASE)
#endif
        kernel_panic("kernel-not-high-half", ba);
#endif
#if defined(KERNEL_VBASE) && !defined(__aarch64__)
    if (entry_cr0 & CR0_PG)
        kernel_panic("entry-paging-on", ba);
    if (entry_efer & EFER_LME)
        kernel_panic("entry-efer-lme-set", ba);
    if (entry_cr4 & (CR4_PAE | CR4_PCIDE))
        kernel_panic("entry-cr4-pae-or-pcide-set", ba);
    if (!entry_flat_data(entry_ds))
        kernel_panic("entry-ds-not-flat-data", ba);
    if (!entry_flat_data(entry_es))
        kernel_panic("entry-es-not-flat-data", ba);
    if (!entry_flat_data(entry_fs))
        kernel_panic("entry-fs-not-flat-data", ba);
    if (!entry_flat_data(entry_gs))
        kernel_panic("entry-gs-not-flat-data", ba);
    if (!entry_flat_data(entry_ss))
        kernel_panic("entry-ss-not-flat-data", ba);
    // kaddr is the physical address of the lowest segment (S04), which for
    // this kernel is where mkkernel placed its image.
    if (ba->kaddr != IMAGE_PA)
        kernel_panic("bootargs-kaddr-not-image-base", ba);
#endif
    dt_check(ba);
    serial_print("TESTKERNEL handoff-ok");
    probe_layer1(ba);
    kernel_panic("fell-off-end", ba);
}
