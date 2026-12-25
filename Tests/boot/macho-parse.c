// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
//
// Host-side tests for parse_macho(): the loader must refuse a Mach-O image
// whose header or segments it cannot load correctly (BUG-02, BUG-24), not
// accept it and hand the kernel a bad address. Each malformed image below is
// well-formed enough to pass every check the old parser had.
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "kernelimg.h"

#define BUF_SIZE 32768

static uint8_t buf[BUF_SIZE];

static void put32(size_t off, uint32_t v)
{
    buf[off + 0] = (uint8_t)(v & 0xff);
    buf[off + 1] = (uint8_t)((v >> 8) & 0xff);
    buf[off + 2] = (uint8_t)((v >> 16) & 0xff);
    buf[off + 3] = (uint8_t)((v >> 24) & 0xff);
}

static void put64(size_t off, uint64_t v)
{
    put32(off, (uint32_t)(v & 0xffffffffu));
    put32(off + 4, (uint32_t)(v >> 32));
}

static void put_name(size_t off, const char *name)
{
    memset(buf + off, 0, 16);
    memcpy(buf + off, name, strlen(name));
}

#define KERNEL_BASE 0xffffff8000000000ull
#define LC_MAIN_SIZE 24u
#define LC_UNIXTHREAD_SIZE 184u

// build() lays out a 64-bit little-endian Mach-O executable: seg_count
// __TEXT-shaped segments from vmaddr on, then LC_UNIXTHREAD entering at rip,
// or at vmaddr when rip is 0 (S04: the x86_64 kernel's entry command).
// Every segment carries the same vmsize and filesize so a case can bend one
// field and leave the rest valid. to_lc_main() swaps the entry command for
// LC_MAIN.
static void put_thread(size_t off, uint64_t rip, uint64_t gs);

static void build(uint32_t filetype, uint32_t seg_count, uint64_t vmaddr, uint64_t vmsize,
                  uint64_t filesize, uint64_t rip)
{
    const size_t hdr = 32;
    const size_t seg_cmd = 72;
    const size_t entry_cmd = LC_UNIXTHREAD_SIZE;
    size_t off;

    if (rip == 0)
        rip = vmaddr;

    memset(buf, 0, sizeof(buf));
    put32(0, 0xfeedfacfu);
    put32(4, MACHO_CPU_HOST);
    put32(8, 3);
    put32(12, filetype);
    put32(16, seg_count + 1);
    put32(20, (uint32_t)(seg_count * seg_cmd + entry_cmd));
    put32(24, 0);
    put32(28, 0);

    off = hdr;
    for (uint32_t i = 0; i < seg_count; i++) {
        put32(off + 0, 0x19);
        put32(off + 4, (uint32_t)seg_cmd);
        put_name(off + 8, "__TEXT");
        put64(off + 24, vmaddr + (uint64_t)i * 0x1000ull);
        put64(off + 32, vmsize);
        put64(off + 40, 0);
        put64(off + 48, filesize);
        put32(off + 56, 7);
        put32(off + 60, 5);
        put32(off + 64, 0);
        put32(off + 68, 0);
        off += seg_cmd;
    }

    // x86_THREAD_STATE64: flavor 4, 42 words; rip is register 16, and gs
    // (register 20, where the parser read the entry until BUG-02 was fixed)
    // holds another in-image address, so a wrong index shows.
    put_thread(off, rip, vmaddr);
}

static void put_thread(size_t off, uint64_t rip, uint64_t gs)
{
    put32(off + 0, 0x5);
    put32(off + 4, LC_UNIXTHREAD_SIZE);
    put32(off + 8, 4);
    put32(off + 12, 42);
    put64(off + 16 + 16 * 8, rip);
    put64(off + 16 + 20 * 8, gs);
}

// Replaces the LC_UNIXTHREAD after seg_count segments with LC_MAIN.
static void to_lc_main(uint32_t seg_count, uint64_t entryoff)
{
    size_t off = 32 + (size_t)seg_count * 72;
    memset(buf + off, 0, LC_UNIXTHREAD_SIZE);
    put32(off + 0, 0x80000028u);
    put32(off + 4, LC_MAIN_SIZE);
    put64(off + 8, entryoff);
    put32(20, (uint32_t)(seg_count * 72 + LC_MAIN_SIZE));
}

// A kernel collection (S04, WP1.10; design-kernel-collection.md 5.3, 8) places
// everything at file offset = VA - KERNEL_BASE, puts its header at K_end after
// the kernel's segments at a page boundary, and maps its top-level segments and
// every member's segments. FILESET_KEXT_OFF is the kext member (inside the
// top-level __PRELINK_TEXT, which carries the same bytes at the same slide),
// FILESET_KERNEL_OFF the kernel member, FILESET_HDR the header (top-level
// __TEXT), and the prelink plist and linkedit sit after it.
#define FILESET_KEXT_OFF 0x3000u
#define FILESET_KERNEL_OFF 0x4000u
#define FILESET_HDR 0x5000u
#define FILESET_PRELINK_OFF 0x6000u
#define FILESET_LINKEDIT_OFF 0x7000u
#define MH_DYLIB_IN_CACHE 0x80000000u
#define MH_KEXT_BUNDLE 0xbu

static void build_member(size_t off, uint32_t filetype, uint32_t flags, uint64_t vmaddr,
                         uint64_t fileoff)
{
    const size_t seg_cmd = 72;

    memset(buf + off, 0, 32 + seg_cmd + LC_UNIXTHREAD_SIZE);
    put32(off + 0, 0xfeedfacfu);
    put32(off + 4, MACHO_CPU_HOST);
    put32(off + 8, 3);
    put32(off + 12, filetype);
    put32(off + 16, 2);
    put32(off + 20, (uint32_t)(seg_cmd + LC_UNIXTHREAD_SIZE));
    put32(off + 24, flags);
    put32(off + 32 + 0, 0x19);
    put32(off + 32 + 4, (uint32_t)seg_cmd);
    put_name(off + 32 + 8, "__TEXT");
    put64(off + 32 + 24, vmaddr);
    put64(off + 32 + 32, 0x1000);
    put64(off + 32 + 40, fileoff);
    put64(off + 32 + 48, 0x1000);
    put32(off + 32 + 56, 7);
    put32(off + 32 + 60, 5);
    put_thread(off + 32 + seg_cmd, vmaddr, vmaddr);
}

// put_segment writes one top-level segment_command_64 covering one page.
static size_t put_segment(size_t off, const char *name, uint64_t vmaddr, uint64_t fileoff)
{
    memset(buf + off, 0, 72);
    put32(off + 0, 0x19);
    put32(off + 4, 72);
    put_name(off + 8, name);
    put64(off + 24, vmaddr);
    put64(off + 32, 0x1000);
    put64(off + 40, fileoff);
    put64(off + 48, 0x1000);
    put32(off + 56, 7);
    put32(off + 60, 5);
    return 72;
}

// put_fileset_entry writes one LC_FILESET_ENTRY naming id at fileoff, and
// returns its cmdsize (the id padded to 8 bytes).
static size_t put_fileset_entry(size_t off, const char *id, uint64_t fileoff)
{
    const size_t idlen = strlen(id) + 1;
    const size_t cmdsize = 32 + ((idlen + 7) & ~(size_t)7);

    put32(off + 0, 0x80000035u);
    put32(off + 4, (uint32_t)cmdsize);
    put64(off + 8, 0);
    put64(off + 16, fileoff);
    put32(off + 24, 32);
    put32(off + 28, (uint32_t)(cmdsize - 32));
    memcpy(buf + off + 32, id, idlen);
    return cmdsize;
}

// build_fileset lays out a collection: when with_kext, a com.apple.kext member
// at FILESET_KEXT_OFF that the walk must count, then an entry named kernel_id
// pointing at the member at kernel_off, whose filetype is member_type.
static void build_fileset(int with_kext, const char *kernel_id, uint64_t kernel_off,
                          uint32_t member_type)
{
    size_t c = FILESET_HDR + 32;
    uint32_t ncmds = 0;

    memset(buf, 0, sizeof(buf));
    build_member(FILESET_KEXT_OFF, MH_KEXT_BUNDLE, MH_DYLIB_IN_CACHE,
                 KERNEL_BASE + FILESET_KEXT_OFF, FILESET_KEXT_OFF);
    build_member(FILESET_KERNEL_OFF, member_type, MH_DYLIB_IN_CACHE,
                 KERNEL_BASE + FILESET_KERNEL_OFF, FILESET_KERNEL_OFF);
    put32(FILESET_HDR + 0, 0xfeedfacfu);
    put32(FILESET_HDR + 4, MACHO_CPU_HOST);
    put32(FILESET_HDR + 8, 3);
    put32(FILESET_HDR + 12, MACHO_FILETYPE_FILESET);
    c += put_segment(c, "__TEXT", KERNEL_BASE + FILESET_HDR, FILESET_HDR);
    ncmds++;
    c += put_segment(c, "__PRELINK_INFO", KERNEL_BASE + FILESET_PRELINK_OFF, FILESET_PRELINK_OFF);
    ncmds++;
    c += put_segment(c, "__LINKEDIT", KERNEL_BASE + FILESET_LINKEDIT_OFF, FILESET_LINKEDIT_OFF);
    ncmds++;
    if (with_kext) {
        c += put_segment(c, "__PRELINK_TEXT", KERNEL_BASE + FILESET_KEXT_OFF, FILESET_KEXT_OFF);
        ncmds++;
        c += put_fileset_entry(c, "com.apple.kext", FILESET_KEXT_OFF);
        ncmds++;
    }
    c += put_fileset_entry(c, kernel_id, kernel_off);
    ncmds++;
    put32(FILESET_HDR + 16, ncmds);
    put32(FILESET_HDR + 20, (uint32_t)(c - (FILESET_HDR + 32)));
}

// Each case parses into a cleared image, so segments left by an earlier
// case cannot make a later one fail.
static int parse(struct kernel_image *image)
{
    memset(image, 0, sizeof(*image));
    return parse_macho(buf, sizeof(buf), image);
}

static int passed;
static int failed;

static void check(int cond, const char *name)
{
    if (cond) {
        passed++;
        printf("ok: %s\n", name);
    }
    else {
        failed++;
        printf("FAIL: %s\n", name);
    }
}

int main(void)
{
    struct kernel_image image;

    // The control: one segment and LC_UNIXTHREAD, which the parser must
    // accept and turn into the physical range the loader maps.
    build(MACHO_FILETYPE_EXEC, 1, KERNEL_BASE, 0x1000, 0x1000, 0);
    check(parse(&image) == 0, "a valid Mach-O is accepted");
    check(image.segment_count == 1 && image.entry_paddr == 0 && image.base_paddr == 0 &&
              image.end_paddr == 0x1000,
          "the valid image maps one segment and enters at its base");

    // MH_OBJECT is not something a boot loader can read in place.
    build(1, 1, KERNEL_BASE, 0x1000, 0x1000, 0);
    check(parse(&image) < 0, "a non-executable filetype is refused");

    // filesize > vmsize: the segment would claim bytes outside its mapping.
    build(MACHO_FILETYPE_EXEC, 1, KERNEL_BASE, 0x1000, 0x2000, 0);
    check(parse(&image) < 0, "a segment larger on disk than in memory is refused");

    // A full segment table is accepted; one segment past it must be refused,
    // not written past the table.
    build(MACHO_FILETYPE_EXEC, MAX_SEGMENTS, KERNEL_BASE, 0x1000, 0x1000, 0);
    check(parse(&image) == 0 && image.segment_count == MAX_SEGMENTS, "32 segments are accepted");
    build(MACHO_FILETYPE_EXEC, MAX_SEGMENTS + 1, KERNEL_BASE, 0x1000, 0x1000, 0);
    check(parse(&image) < 0, "a 33rd segment is refused");

    // A truncated command area: sizeofcmds would run past the buffer.
    build(MACHO_FILETYPE_EXEC, 1, KERNEL_BASE, 0x1000, 0x1000, 0);
    put32(20, 0xffffu);
    check(parse(&image) < 0, "a sizeofcmds past the end is refused");

    // sizeofcmds covers only the segment; LC_MAIN after it is segment
    // contents, which the old walk, bounded by the file size, read as a
    // command.
    build(MACHO_FILETYPE_EXEC, 1, KERNEL_BASE, 0x1000, 0x1000, 0);
    put32(20, 72);
    check(parse(&image) < 0, "a load command past sizeofcmds is refused");

    // The second segment command shortened to 64 bytes, the LC_UNIXTHREAD
    // after it moved up: the old parser skipped the short segment and booted
    // an image without it.
    build(MACHO_FILETYPE_EXEC, 2, KERNEL_BASE + 0x200000, 0x1000, 0x1000, KERNEL_BASE + 0x200010);
    memmove(buf + 32 + 72 + 64, buf + 32 + 2 * 72, LC_UNIXTHREAD_SIZE);
    put32(32 + 72 + 4, 64);
    put32(20, 72 + 64 + LC_UNIXTHREAD_SIZE);
    check(parse(&image) < 0, "a segment command shorter than 72 bytes is refused");

    // The kernel's own contract (S04): LC_UNIXTHREAD, linked in the high half
    // at 0xffffff8000200000, loaded at PA = VA - 0xffffff8000000000.
    build(MACHO_FILETYPE_EXEC, 2, KERNEL_BASE + 0x200000, 0x1000, 0x1000, KERNEL_BASE + 0x201010);
    check(parse(&image) == 0 && image.entry_paddr == 0x201010 && image.base_paddr == 0x200000 &&
              image.end_paddr == 0x202000,
          "a high-half LC_UNIXTHREAD kernel enters at rip, at its physical address");

    // Below the kernel base the S04 rule gives no physical address; the old
    // parser loaded such a segment identity-mapped.
    build(MACHO_FILETYPE_EXEC, 1, 0x400000, 0x1000, 0x1000, 0);
    check(parse(&image) < 0, "a segment below the x86_64 kernel base is refused");

    // kaddr, ksize and the 32-bit entry cannot reach past 4 GB.
    build(MACHO_FILETYPE_EXEC, 1, KERNEL_BASE + 0xfffff800ull, 0x1000, 0x1000, 0);
    check(parse(&image) < 0, "a segment that ends above 4 GB physical is refused");

    // Only x86_THREAD_STATE64 carries rip at register 16; any other count
    // means another layout.
    build(MACHO_FILETYPE_EXEC, 1, KERNEL_BASE + 0x200000, 0x1000, 0x1000, KERNEL_BASE + 0x200010);
    put32(32 + 72 + 12, 41);
    check(parse(&image) < 0, "an LC_UNIXTHREAD that is not x86_THREAD_STATE64 is refused");

    // Segments 0x1000 apart but 0x2000 long: the copy of one would land on
    // the other.
    build(MACHO_FILETYPE_EXEC, 2, KERNEL_BASE + 0x200000, 0x2000, 0x1000, KERNEL_BASE + 0x200010);
    check(parse(&image) < 0, "overlapping segments are refused");

    // Segments 0x800 long, 0x1000 apart: rip in the gap between them.
    build(MACHO_FILETYPE_EXEC, 2, KERNEL_BASE + 0x200000, 0x800, 0x800, KERNEL_BASE + 0x200c00);
    check(parse(&image) < 0, "an entry point between segments is refused");

    // rip in the second half of a segment that the file fills only halfway.
    build(MACHO_FILETYPE_EXEC, 1, KERNEL_BASE + 0x200000, 0x2000, 0x1000, KERNEL_BASE + 0x201800);
    check(parse(&image) < 0, "an entry point in a segment's zero-filled tail is refused");

    // fileoff + filesize past the end of the file: the copy would read past
    // the buffer the loader holds the kernel in.
    build(MACHO_FILETYPE_EXEC, 1, KERNEL_BASE, 0x1000, 0x1000, 0);
    put64(32 + 40, BUF_SIZE - 0x800);
    check(parse(&image) < 0, "a segment whose file range ends past the file is refused");
    build(MACHO_FILETYPE_EXEC, 1, KERNEL_BASE, 0x1000, 0x1000, 0);
    put64(32 + 40, 0xffffffffffffff00ull);
    check(parse(&image) < 0, "a segment whose file range wraps is refused");

    // An image for another CPU cannot run here.
    build(MACHO_FILETYPE_EXEC, 1, KERNEL_BASE, 0x1000, 0x1000, 0);
    put32(4, MACHO_CPU_HOST ^ 0x1u);
    check(parse(&image) < 0, "a Mach-O for another cputype is refused");

    // No load commands. The command walk would refuse these too (no segment,
    // or no room for a command), so these cases pin the result, not the line.
    build(MACHO_FILETYPE_EXEC, 1, KERNEL_BASE, 0x1000, 0x1000, 0);
    put32(16, 0);
    check(parse(&image) < 0, "ncmds 0 is refused");
    build(MACHO_FILETYPE_EXEC, 1, KERNEL_BASE, 0x1000, 0x1000, 0);
    put32(20, 0);
    check(parse(&image) < 0, "sizeofcmds 0 is refused");

    // S04 allows LC_MAIN only for the arm64 test kernel: an x86_64 image
    // entering through LC_MAIN is refused, with __TEXT before it or not.
    build(MACHO_FILETYPE_EXEC, 1, KERNEL_BASE, 0x1000, 0x1000, 0);
    to_lc_main(1, 0);
    check(parse(&image) < 0, "x86_64: an LC_MAIN entry is refused");
    build(MACHO_FILETYPE_EXEC, 1, KERNEL_BASE, 0x1000, 0x1000, 0);
    to_lc_main(1, KERNEL_BASE);
    {
        uint8_t seg[72];
        memcpy(seg, buf + 32, 72);
        memmove(buf + 32, buf + 32 + 72, LC_MAIN_SIZE);
        memcpy(buf + 32 + LC_MAIN_SIZE, seg, 72);
    }
    check(parse(&image) < 0, "an LC_MAIN before __TEXT is refused");

    // A thread state the parser cannot read is refused, not skipped: here a
    // valid LC_UNIXTHREAD follows it, which the old parser entered through.
    build(MACHO_FILETYPE_EXEC, 1, KERNEL_BASE + 0x200000, 0x1000, 0x1000, KERNEL_BASE + 0x200010);
    put32(16, 3);
    put32(20, 72 + 2 * LC_UNIXTHREAD_SIZE);
    put32(32 + 72 + 12, 41);
    put_thread(32 + 72 + LC_UNIXTHREAD_SIZE, KERNEL_BASE + 0x200020, KERNEL_BASE + 0x200000);
    check(parse(&image) < 0, "an LC_UNIXTHREAD with the wrong count is refused, not skipped");
    put32(32 + 72 + 12, 42);
    put32(32 + 72 + 8, 1);
    check(parse(&image) < 0, "an LC_UNIXTHREAD with the wrong flavor is refused, not skipped");
    put32(32 + 72 + 8, 4);
    check(parse(&image) < 0, "two LC_UNIXTHREAD commands are refused");

    // __PAGEZERO (VA 0, no file bytes) is skipped, not loaded at PA 0 or
    // refused for lying below the kernel base.
    build(MACHO_FILETYPE_EXEC, 2, KERNEL_BASE, 0x1000, 0x1000, 0);
    put_name(32 + 8, "__PAGEZERO");
    put64(32 + 24, 0);
    put64(32 + 32, 0x100000000ull);
    put64(32 + 48, 0);
    put_name(32 + 72 + 8, "__TEXT");
    put64(32 + 72 + 24, KERNEL_BASE);
    check(parse(&image) == 0 && image.segment_count == 1 && image.base_paddr == 0,
          "__PAGEZERO is skipped");

    // S04's arm64 rule (design-arm64-board.md D-8), checked where the host
    // test can reach it: VM_MIN_KERNEL_ADDRESS maps to 0x60000000 in QEMU
    // virt's RAM, so the kernel's link address (MakeInc.def ARM64_LINK_ADDR
    // 0xfffffe0007004000) lands at PA 0x67004000, congruent modulo 32 MiB.
    uint64_t pa = 0;
    check(arm64_phys(0xfffffe0007004000ull, 0x1000, &pa) == 0 && pa == 0x67004000ull,
          "arm64: the kernel link address lands at PA 0x67004000");
    check(((0xfffffe0007004000ull - pa) & 0x1ffffffull) == 0,
          "arm64: VA and PA are congruent modulo the 32 MiB L2 block");
    check(arm64_phys(0xfffffdfffffff000ull, 0x1000, &pa) == -1,
          "arm64: an address below VM_MIN_KERNEL_ADDRESS is refused");
    check(arm64_phys(0xfffffe00c0000000ull, 0x1000, &pa) == -1,
          "arm64: an image at or above 4 GB is refused");

    // WP1.10: a kernel collection whose header sits at K_end (FILESET_HDR), not
    // at file offset 0. The walk finds it page-aligned, parses the kernel
    // member, and maps the kernel's segments, the top-level segments and the
    // kext's segments.
    build_fileset(1, "com.apple.kernel", FILESET_KERNEL_OFF, MACHO_FILETYPE_EXEC);
    check(parse(&image) == 0 && image.segment_count == 6 && image.base_paddr == 0x3000 &&
              image.entry_paddr == 0x4000 && image.end_paddr == 0x8000 && image.from_fileset == 1 &&
              image.kc_hdrs_paddr == FILESET_HDR && image.fileset_members == 2 &&
              image.fileset_kexts == 1 && image.prelink_paddr == 0x6000 &&
              image.prelink_size == 0x1000 && image.linkedit_paddr == 0x7000 &&
              image.linkedit_size == 0x1000,
          "a kernel collection is parsed through the header at K_end and its com.apple.kernel "
          "member");

    // Equal-slide overlap is the one overlap allowed: top-level __PRELINK_TEXT
    // and the kext's own segment describe the same bytes. A different slide is
    // refused.
    build_fileset(1, "com.apple.kernel", FILESET_KERNEL_OFF, MACHO_FILETYPE_EXEC);
    put64(FILESET_KEXT_OFF + 32 + 40, 0x2000);
    check(parse(&image) < 0, "an overlapping segment with a different slide is refused");

    // The header is looked for at page-aligned offsets only.
    build_fileset(1, "com.apple.kernel", FILESET_KERNEL_OFF, MACHO_FILETYPE_EXEC);
    memmove(buf + 0x5400, buf + FILESET_HDR, 0x400);
    memset(buf + FILESET_HDR, 0, 0x400);
    check(parse(&image) < 0, "a collection header off the page grid is refused");

    // Top-level __TEXT, __PRELINK_INFO and __LINKEDIT are each required, and
    // top-level __TEXT must map the header's own bytes.
    build_fileset(1, "com.apple.kernel", FILESET_KERNEL_OFF, MACHO_FILETYPE_EXEC);
    put_name(FILESET_HDR + 32 + 8, "__NOTTEXT");
    check(parse(&image) < 0, "a collection without top-level __TEXT is refused");
    build_fileset(1, "com.apple.kernel", FILESET_KERNEL_OFF, MACHO_FILETYPE_EXEC);
    put_name(FILESET_HDR + 32 + 72 + 8, "__PRELINK_NONE");
    check(parse(&image) < 0, "a collection without top-level __PRELINK_INFO is refused");
    build_fileset(1, "com.apple.kernel", FILESET_KERNEL_OFF, MACHO_FILETYPE_EXEC);
    put_name(FILESET_HDR + 32 + 144 + 8, "__LINKEDIX");
    check(parse(&image) < 0, "a collection without top-level __LINKEDIT is refused");
    build_fileset(1, "com.apple.kernel", FILESET_KERNEL_OFF, MACHO_FILETYPE_EXEC);
    put64(FILESET_HDR + 32 + 24, KERNEL_BASE + 0x1000);
    check(parse(&image) < 0, "a top-level __TEXT that does not map the header is refused");

    // Every member is prelinked and typed: MH_DYLIB_IN_CACHE on both, and a
    // kext is MH_KEXT_BUNDLE.
    build_fileset(1, "com.apple.kernel", FILESET_KERNEL_OFF, MACHO_FILETYPE_EXEC);
    put32(FILESET_KEXT_OFF + 24, 0);
    check(parse(&image) < 0, "a kext member without MH_DYLIB_IN_CACHE is refused");
    build_fileset(1, "com.apple.kernel", FILESET_KERNEL_OFF, MACHO_FILETYPE_EXEC);
    put32(FILESET_KEXT_OFF + 12, MACHO_FILETYPE_EXEC);
    check(parse(&image) < 0, "a kext member that is not MH_KEXT_BUNDLE is refused");
    build_fileset(1, "com.apple.kernel", FILESET_KERNEL_OFF, MACHO_FILETYPE_EXEC);
    put32(FILESET_KERNEL_OFF + 24, 0);
    check(parse(&image) < 0, "a kernel member without MH_DYLIB_IN_CACHE is refused");

    // A member that is not a filetype a collection holds (6 is MH_DYLIB) means
    // the file is not what the writer produced.
    build_fileset(1, "com.apple.kernel", FILESET_KERNEL_OFF, MACHO_FILETYPE_EXEC);
    put32(FILESET_KEXT_OFF + 12, 6);
    check(parse(&image) < 0, "a collection member that is an MH_DYLIB is refused");

    // The entry id is compared whole: com.apple.kernel.dfu is another member.
    build_fileset(0, "com.apple.kernel.dfu", FILESET_KERNEL_OFF, MACHO_FILETYPE_EXEC);
    check(parse(&image) < 0,
          "an entry id that only starts with com.apple.kernel is not the kernel");

    // No kernel member at all, a collection inside a collection, and an entry
    // pointing past the file are each refused rather than guessed at.
    build_fileset(0, "com.apple.kext", 0x1400, MACHO_FILETYPE_EXEC);
    check(parse(&image) < 0, "a collection with no kernel member is refused");
    build_fileset(0, "com.apple.kernel", FILESET_KERNEL_OFF, MACHO_FILETYPE_FILESET);
    check(parse(&image) < 0, "a collection nested in a collection is refused");
    build_fileset(0, "com.apple.kernel", BUF_SIZE + 0x1000, MACHO_FILETYPE_EXEC);
    check(parse(&image) < 0, "a kernel entry pointing past the file is refused");

    // A member's segment offsets are absolute in the collection, so a member
    // whose segment runs past the file is refused on the collection's size.
    build_fileset(0, "com.apple.kernel", FILESET_KERNEL_OFF, MACHO_FILETYPE_EXEC);
    put64(FILESET_KERNEL_OFF + 32 + 40, BUF_SIZE - 0x10);
    put64(FILESET_KERNEL_OFF + 32 + 48, 0x1000);
    check(parse(&image) < 0, "a member segment that runs past the file is refused");

    printf("macho parse tests: %d passed, %d failed\n", passed, failed);
    return failed == 0 ? 0 : 1;
}
