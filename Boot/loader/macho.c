// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
#include "kernelimg.h"

#define MACHO_MAGIC64 0xfeedfacf
#define LC_SEGMENT64 0x19
#define MACHO_LC_UNIXTHREAD 0x5
#define MACHO_LC_MAIN 0x80000028
// mtw 0x35 | LC_REQ_DYLD: a member of a kernel collection (S04, WP1.10).
#define MACHO_LC_FILESET_ENTRY 0x80000035
#define MACHO_LC_DYSYMTAB 0xb
#define MACHO_LC_DYLD_CHAINED_FIXUPS 0x80000034
#define MACHO_FLAG_PIE 0x200000u
#define MACHO_PROT_WRITE 0x2u
#define MACHO_FILETYPE_BUNDLE 0x8u
#define MACHO_FILETYPE_KEXT_BUNDLE 0xbu
#define MACHO_FILETYPE_FILESET 0xcu
// mach-o/loader.h MH_DYLIB_IN_CACHE: every member of a collection is prelinked.
#define MACHO_FLAG_DYLIB_IN_CACHE 0x80000000u
#define LOADER_PAGE_SIZE 0x1000ull

#define SEGNAME_TEXT "__TEXT"

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t rd64(const uint8_t *p)
{
    return (uint64_t)rd32(p) | ((uint64_t)rd32(p + 4) << 32);
}

#define X86_THREAD_STATE64_FLAVOR 4u
#define X86_THREAD_STATE64_WORDS 42u
#define X86_THREAD_STATE64_RIP_WORD 16
// mach/arm/thread_status.h: ARM_THREAD_STATE64, 68 words; pc is word 32.
#define ARM_THREAD_STATE64_FLAVOR 6u
#define ARM_THREAD_STATE64_WORDS 68u
#define ARM_THREAD_STATE64_PC_WORD 32

// macho_phys() applies S04's VA-to-PA rule to [vaddr, vaddr + size): 0 on
// success, -1 when the range breaks the rule, -2 when this architecture has no
// rule yet.
static int macho_phys(uint64_t vaddr, uint64_t size, uint64_t *paddr)
{
#if defined(__x86_64__)
    // PA = VA - 0xffffff8000000000 (MakeInc.def). The kernel is entered in
    // 32-bit mode and boot_args carries kaddr and ksize as 32-bit fields, so
    // the whole image must also lie below 4 GB.
    return kernel_slide(vaddr, size, KERNEL_BASE_X86_64, paddr);
#elif defined(__aarch64__)
    // PA = VA - 0xfffffe0000000000 + 0x60000000 (kernelimg.h): MakeInc.def's
    // ARM64_LINK_ADDR 0xfffffe0007004000 lands at 0x67004000, in QEMU virt's
    // RAM and congruent with the VA modulo 32 MiB. The image stays below 4 GB.
    return arm64_phys(vaddr, size, paddr);
#else
    // riscv64 has no rule yet (WP1.2): the other arches' bases would load the
    // kernel at the wrong physical address.
    (void)vaddr;
    (void)size;
    (void)paddr;
    return -2;
#endif
}

static int segname_is_text(const uint8_t *seg)
{
    const uint8_t *name = seg + 8;
    for (int i = 0; i < 7; i++) {
        if (name[i] != (uint8_t)SEGNAME_TEXT[i])
            return 0;
    }
    return name[7] == 0;
}

static int segname_is_pagezero(const uint8_t *seg)
{
    static const char pagezero[] = "__PAGEZERO";
    const uint8_t *name = seg + 8;
    for (int i = 0; i < 10; i++) {
        if (name[i] != (uint8_t)pagezero[i])
            return 0;
    }
    return name[10] == 0;
}

// Parse a Mach-O image whose mach header sits at hdr inside base. A member's
// segments carry file offsets that are absolute in the collection file, not in
// the member (kt-dump.cpp reads a member's section offsets that way), so the
// offsets stay absolute here and only the header and its commands move.
static int parse_image(const uint8_t *base, uint64_t size, uint64_t hdr, struct kernel_image *image,
                       int same_slide)
{
    if (hdr > size || size - hdr < 32)
        return -1;
    const uint8_t *data = base + hdr;
    if (rd32(data) != MACHO_MAGIC64)
        return -1;
    if (rd32(data + 4) != MACHO_CPU_HOST)
        return -1;
    if (rd32(data + 12) != MACHO_FILETYPE_EXEC)
        return -1;

    uint32_t ncmds = rd32(data + 16);
    uint32_t sizeofcmds = rd32(data + 20);
    if (ncmds == 0 || sizeofcmds == 0)
        return -1;
    // Load commands live in [32, 32 + sizeofcmds) after the header; the bytes
    // after them are segment contents, so the walk must not run into them.
    uint64_t cmds_end = 32ull + sizeofcmds;
    if (hdr + cmds_end > size)
        return -1;

    uint64_t min_addr = UINT64_MAX;
    uint64_t min_vaddr = UINT64_MAX;
    uint64_t max_addr = 0;
    uint64_t entry_vaddr = 0;
    uint64_t text_vaddr = 0;
    int have_entry = 0;
    int have_text = 0;
    // What a slide needs (slide.h): a position-independent image, the place
    // its relocation records count from, which is the first writable segment
    // in command order (mach-o/reloc.h for x86_64), and the local records.
    int pie = (rd32(data + 24) & MACHO_FLAG_PIE) != 0;
    int have_writable = 0;
    uint64_t writable_vaddr = 0;
    uint64_t records_offset = 0;
    uint32_t records_count = 0;
    int have_records = 0;
    uint64_t offset = 32;

    for (uint32_t i = 0; i < ncmds; i++) {
        if (cmds_end - offset < 8)
            return -1;
        uint32_t cmd = rd32(data + offset);
        uint32_t cmdsize = rd32(data + offset + 4);
        if (cmdsize < 8 || cmdsize > cmds_end - offset)
            return -1;

        if (cmd == LC_SEGMENT64) {
            // A segment_command_64 is 72 bytes; a shorter one cannot be
            // read, and skipping it would drop a segment from the image.
            if (cmdsize < 72)
                return -1;
            if (segname_is_pagezero(data + offset)) {
                offset += cmdsize;
                continue;
            }
            uint64_t vmaddr = rd64(data + offset + 24);
            uint64_t memsize = rd64(data + offset + 32);
            uint64_t fileoff = rd64(data + offset + 40);
            uint64_t filesize = rd64(data + offset + 48);
            if (memsize == 0) {
                offset += cmdsize;
                continue;
            }
            if (filesize > memsize)
                return -1;
            // A skipped segment would leave a hole in the image and the entry
            // point could land in it; refuse instead (macho.c, BUG-02).
            if (image->segment_count >= MAX_SEGMENTS)
                return -1;
            if (fileoff > size || filesize > size - fileoff)
                return -1;
            uint64_t paddr = 0;
            int rule = macho_phys(vmaddr, memsize, &paddr);
            if (rule != 0)
                return rule;
            // Two segments copied to the same pages would overwrite each other,
            // unless they carry the same slide (vmaddr - fileoff): a
            // collection's top-level __PRELINK_TEXT and the kext segments
            // inside it then describe the same file bytes at the same addresses.
            for (uint32_t j = 0; j < image->segment_count; j++) {
                const struct image_segment *other = &image->segments[j];
                if (paddr < other->paddr + other->mem_size && other->paddr < paddr + memsize &&
                    (!same_slide || paddr + other->file_offset != other->paddr + fileoff))
                    return -1;
            }
            if (!have_text && segname_is_text(data + offset)) {
                text_vaddr = vmaddr;
                have_text = 1;
            }
            if (!have_writable && (rd32(data + offset + 60) & MACHO_PROT_WRITE) != 0) {
                writable_vaddr = vmaddr;
                have_writable = 1;
            }
            if (paddr < min_addr)
                min_addr = paddr;
            if (vmaddr < min_vaddr)
                min_vaddr = vmaddr;
            if (paddr + memsize > max_addr)
                max_addr = paddr + memsize;
            struct image_segment *seg = &image->segments[image->segment_count++];
            seg->paddr = paddr;
            seg->file_offset = fileoff;
            seg->file_size = filesize;
            seg->mem_size = memsize;
        }
        else if (cmd == MACHO_LC_DYSYMTAB) {
            // dysymtab_command: nextrel at 68, locreloff at 72, nlocrel at 76.
            // A record that names a symbol is one this loader cannot apply.
            if (cmdsize < 80 || have_records)
                return -1;
            have_records = 1;
            records_offset = rd32(data + offset + 72);
            records_count = rd32(data + offset + 76);
            if (rd32(data + offset + 68) != 0)
                pie = 0;
            if (records_offset > size || (uint64_t)records_count * 8 > size - records_offset)
                return -1;
        }
        else if (cmd == MACHO_LC_UNIXTHREAD) {
            // S04: the kernel's entry is LC_UNIXTHREAD's pc. A thread state of
            // another flavor or size is refused, not skipped, so that a later
            // entry command cannot stand in for it.
            if (have_entry)
                return -1;
#if defined(__x86_64__)
            if (cmdsize < 16 + X86_THREAD_STATE64_WORDS * 4 ||
                rd32(data + offset + 8) != X86_THREAD_STATE64_FLAVOR ||
                rd32(data + offset + 12) != X86_THREAD_STATE64_WORDS)
                return -1;
            entry_vaddr = rd64(data + offset + 16 + X86_THREAD_STATE64_RIP_WORD * 8);
#elif !defined(__riscv)
            if (cmdsize < 16 + ARM_THREAD_STATE64_WORDS * 4 ||
                rd32(data + offset + 8) != ARM_THREAD_STATE64_FLAVOR ||
                rd32(data + offset + 12) != ARM_THREAD_STATE64_WORDS)
                return -1;
            entry_vaddr = rd64(data + offset + 16 + ARM_THREAD_STATE64_PC_WORD * 8);
#else
            return -1;
#endif
            have_entry = 1;
        }
        else if (cmd == MACHO_LC_MAIN) {
            // S04 allows LC_MAIN only for the arm64 test kernel; the x86_64
            // kernel and test kernel enter through LC_UNIXTHREAD.
#if defined(__x86_64__)
            (void)text_vaddr;
            return -1;
#else
            if (have_entry || cmdsize < 24 || !have_text)
                return -1;
            entry_vaddr = text_vaddr + rd64(data + offset + 8);
            have_entry = 1;
#endif
        }
        offset += cmdsize;
    }

    if (image->segment_count == 0 || !have_entry)
        return -1;

    uint64_t entry_paddr = 0;
    int rule = macho_phys(entry_vaddr, 1, &entry_paddr);
    if (rule != 0)
        return rule;
    // The entry must be in bytes the file provides, not in a gap between
    // segments or a segment's zero-filled tail, which the loader only zeroes.
    int entry_loaded = 0;
    for (uint32_t i = 0; i < image->segment_count; i++) {
        const struct image_segment *seg = &image->segments[i];
        if (entry_paddr >= seg->paddr && entry_paddr - seg->paddr < seg->file_size)
            entry_loaded = 1;
    }
    if (!entry_loaded)
        return -1;

    image->kind = KERNEL_MACHO;
    image->entry_paddr = entry_paddr;
    image->base_paddr = min_addr;
    image->base_vaddr = min_vaddr;
    image->end_paddr = max_addr;
#if defined(__x86_64__)
    if (pie && have_writable && records_count != 0) {
        image->records_offset = records_offset;
        image->records_count = records_count;
        image->records_base = writable_vaddr;
        image->can_slide = 1;
    }
#else
    (void)pie;
    (void)have_writable;
    (void)writable_vaddr;
    (void)records_offset;
    (void)records_count;
#endif
    return 0;
}

static int segname_is(const uint8_t *seg, const char *name)
{
    const uint8_t *s = seg + 8;
    for (int i = 0; i < 16; i++) {
        if (s[i] != (uint8_t)name[i])
            return 0;
        if (name[i] == 0)
            return 1;
    }
    return 0;
}

// A collection header sits at K_end, after the kernel's segments, at a page
// boundary (design-kernel-collection.md 5.3, 8), not at file offset 0.
static int fileset_header_at(const uint8_t *data, uint64_t size, uint64_t hdr)
{
    if (hdr > size || size - hdr < 32)
        return 0;
    const uint8_t *h = data + hdr;
    if (rd32(h) != MACHO_MAGIC64 || rd32(h + 4) != MACHO_CPU_HOST ||
        rd32(h + 12) != MACHO_FILETYPE_FILESET)
        return 0;
    uint32_t ncmds = rd32(h + 16);
    uint32_t sizeofcmds = rd32(h + 20);
    if (ncmds == 0 || sizeofcmds == 0 || 32ull + sizeofcmds > size - hdr)
        return 0;
    // A candidate must carry at least one member entry: a page of kernel data
    // that happens to spell the header fields is not a collection header.
    uint64_t off = hdr + 32, end = hdr + 32ull + sizeofcmds;
    int entries = 0;
    for (uint32_t i = 0; i < ncmds; i++) {
        if (end - off < 8)
            return 0;
        uint32_t cmd = rd32(data + off);
        uint32_t cmdsize = rd32(data + off + 4);
        if (cmdsize < 8 || cmdsize > end - off)
            return 0;
        if (cmd == MACHO_LC_FILESET_ENTRY)
            entries++;
        off += cmdsize;
    }
    return entries != 0;
}

static int find_fileset_header(const uint8_t *data, uint64_t size, uint64_t *hdr_out)
{
    for (uint64_t hdr = 0; hdr <= size && size - hdr >= 32; hdr += LOADER_PAGE_SIZE) {
        if (fileset_header_at(data, size, hdr)) {
            *hdr_out = hdr;
            return 0;
        }
    }
    return -1;
}

// Adds a segment_command_64 at absolute file offset cmd to the collection
// image and widens the image span. Overlaps are allowed only between segments
// carrying the same slide, like parse_image with same_slide.
static int collection_add_segment(const uint8_t *data, uint64_t size, uint64_t cmd,
                                  struct kernel_image *image, uint64_t *paddr_out)
{
    uint64_t vmaddr = rd64(data + cmd + 24);
    uint64_t memsize = rd64(data + cmd + 32);
    uint64_t fileoff = rd64(data + cmd + 40);
    uint64_t filesize = rd64(data + cmd + 48);
    if (paddr_out != 0)
        *paddr_out = 0;
    if (memsize == 0)
        return 0;
    if (filesize > memsize)
        return -1;
    if (image->segment_count >= MAX_SEGMENTS)
        return -1;
    if (fileoff > size || filesize > size - fileoff)
        return -1;
    uint64_t paddr = 0;
    int rule = macho_phys(vmaddr, memsize, &paddr);
    if (rule != 0)
        return rule;
    for (uint32_t j = 0; j < image->segment_count; j++) {
        const struct image_segment *other = &image->segments[j];
        if (paddr < other->paddr + other->mem_size && other->paddr < paddr + memsize &&
            paddr + other->file_offset != other->paddr + fileoff)
            return -1;
    }
    struct image_segment *seg = &image->segments[image->segment_count++];
    seg->paddr = paddr;
    seg->file_offset = fileoff;
    seg->file_size = filesize;
    seg->mem_size = memsize;
    if (paddr < image->base_paddr)
        image->base_paddr = paddr;
    if (vmaddr < image->base_vaddr)
        image->base_vaddr = vmaddr;
    if (paddr + memsize > image->end_paddr)
        image->end_paddr = paddr + memsize;
    if (paddr_out != 0)
        *paddr_out = paddr;
    return 0;
}

// A kernel collection (S04, WP1.10; design-kernel-collection.md section 8) is a
// container whose members are whole Mach-O images and whose top-level segments
// place their bytes in the file. The kernel is the member whose entry id is
// com.apple.kernel; its segments, every kext's segments and the top-level
// segments are all mapped.
static int parse_collection(const uint8_t *data, uint64_t size, uint64_t hdr,
                            struct kernel_image *image)
{
    uint32_t ncmds = rd32(data + hdr + 16);
    uint32_t sizeofcmds = rd32(data + hdr + 20);
    uint64_t cmds_end = hdr + 32ull + sizeofcmds;
    uint32_t kexts = 0;
    uint32_t members = 0;
    uint64_t kernel_off = 0;
    int have_kernel = 0;
    int have_text = 0, have_prelink = 0, have_linkedit = 0;
    int have_chains = 0;
    uint64_t text_memsize = 0;
    int strict_members = 1;

    uint64_t offset = hdr + 32;
    for (uint32_t i = 0; i < ncmds; i++) {
        if (cmds_end - offset < 8)
            return -1;
        uint32_t cmd = rd32(data + offset);
        uint32_t cmdsize = rd32(data + offset + 4);
        if (cmdsize < 8 || cmdsize > cmds_end - offset)
            return -1;
        if (cmd == LC_SEGMENT64) {
            if (cmdsize < 72)
                return -1;
            const uint8_t *seg = data + offset;
            if (segname_is(seg, "__TEXT")) {
                have_text = 1;
                text_memsize = rd64(seg + 32);
            }
            else if (segname_is(seg, "__PRELINK_INFO")) {
                have_prelink = rd64(seg + 32) != 0;
            }
            else if (segname_is(seg, "__LINKEDIT")) {
                have_linkedit = rd64(seg + 32) != 0;
            }
        }
        else if (cmd == MACHO_LC_DYLD_CHAINED_FIXUPS) {
            have_chains = 1;
        }
        else if (cmd == MACHO_LC_FILESET_ENTRY) {
            // fileset_entry_command: fileoff at 16, entry_id.offset at 24.
            if (cmdsize < 32)
                return -1;
            uint64_t fileoff = rd64(data + offset + 16);
            uint32_t id_off = rd32(data + offset + 24);
            if (id_off < 32 || id_off >= cmdsize)
                return -1;
            const uint8_t *id = data + offset + id_off;
            uint64_t id_len = cmdsize - id_off;
            static const char kernel_id[] = "com.apple.kernel";
            uint64_t want = sizeof(kernel_id);
            uint64_t k = 0;
            while (id_len >= want && k < want && id[k] == (uint8_t)kernel_id[k])
                k++;
            if (fileoff >= size || size - fileoff < 32)
                return -1;
            uint32_t type = rd32(data + fileoff + 12);
            uint32_t flags = rd32(data + fileoff + 24);
            if (k == want) {
                // A collection inside a collection is refused, not walked twice,
                // and the kernel is named once.
                if (type != MACHO_FILETYPE_EXEC || have_kernel)
                    return -1;
                have_kernel = 1;
                kernel_off = fileoff;
                if ((flags & MACHO_FLAG_DYLIB_IN_CACHE) == 0)
                    strict_members = 0;
            }
            else {
                // Kexts are whole kext bundles; anything else is not what
                // `kernelcache` wrote.
                if (type != MACHO_FILETYPE_KEXT_BUNDLE && type != MACHO_FILETYPE_BUNDLE)
                    return -1;
                if (type != MACHO_FILETYPE_KEXT_BUNDLE || (flags & MACHO_FLAG_DYLIB_IN_CACHE) == 0)
                    strict_members = 0;
                kexts++;
            }
            members++;
        }
        offset += cmdsize;
    }
    if (!have_kernel)
        return -1;
    // The x86_64 collection layout (design-kernel-collection.md 8) has
    // top-level segments and every member marked as prelinked. A fileset
    // without them is the linear layout `kernelcache -o out kernel kext`
    // writes: the arm64 loader maps its members from the kernel's header
    // until the arm64 collection layout is built (E5, design 3).
    int linear = !have_text && text_memsize == 0 && !have_prelink && !have_linkedit;
    if (linear) {
#if defined(__aarch64__)
        int lret = parse_image(data, size, kernel_off, image, 1);
        if (lret != 0)
            return lret;
        image->from_fileset = 1;
        image->fileset_kexts = kexts;
        image->fileset_members = members;
        return 0;
#else
        return -1;
#endif
    }
    if (!have_text || text_memsize == 0 || !have_prelink || !have_linkedit || !strict_members)
        return -1;

    // The kernel member first: parse_image sets the entry, the kind and the
    // span it covers, which the top-level and kext segments then widen.
    int ret = parse_image(data, size, kernel_off, image, 1);
    if (ret != 0)
        return ret;
    image->from_fileset = 1;
    image->fileset_kexts = kexts;
    image->fileset_members = members;
    // The kernel's records move the kernel. A kext's addresses are moved by
    // xnu from the collection's chains, so kexts without chains stay put.
    if (kexts != 0 && !have_chains)
        image->can_slide = 0;
#if defined(__aarch64__)
    // On arm64 xnu moves the whole collection itself, from the chains.
    image->can_slide = have_chains;
#endif

    // Second walk: map the top-level segments and every kext's segments.
    offset = hdr + 32;
    for (uint32_t i = 0; i < ncmds; i++) {
        uint32_t cmd = rd32(data + offset);
        uint32_t cmdsize = rd32(data + offset + 4);
        if (cmd == LC_SEGMENT64) {
            const uint8_t *seg = data + offset;
            uint64_t paddr = 0;
            ret = collection_add_segment(data, size, offset, image, &paddr);
            if (ret != 0)
                return ret;
            if (segname_is(seg, "__TEXT")) {
                // boot_args.KC_hdrs_vaddr names the mapped header: the
                // top-level __TEXT maps the bytes at the header's file offset
                // (x86_64: K_end; arm64: offset 0, at the link address), with
                // the file-to-physical shift the kernel member's __TEXT has
                // (x86_64: PA = file offset; arm64: the header's PA).
                const struct image_segment *ktext = &image->segments[0];
                if (rd64(seg + 40) != hdr || paddr - hdr != ktext->paddr - ktext->file_offset)
                    return -1;
                image->kc_hdrs_paddr = paddr;
            }
            else if (segname_is(seg, "__PRELINK_INFO")) {
                image->prelink_paddr = paddr;
                image->prelink_size = rd64(seg + 32);
            }
            else if (segname_is(seg, "__LINKEDIT")) {
                image->linkedit_paddr = paddr;
                image->linkedit_size = rd64(seg + 32);
            }
        }
        else if (cmd == MACHO_LC_FILESET_ENTRY) {
            uint64_t fileoff = rd64(data + offset + 16);
            if (fileoff != kernel_off) {
                uint32_t mncmds = rd32(data + fileoff + 16);
                uint32_t msizeof = rd32(data + fileoff + 20);
                if (msizeof == 0 || 32ull + msizeof > size - fileoff)
                    return -1;
                uint64_t moff = fileoff + 32;
                uint64_t mend = fileoff + 32ull + msizeof;
                for (uint32_t j = 0; j < mncmds; j++) {
                    if (mend - moff < 8)
                        return -1;
                    uint32_t mcmd = rd32(data + moff);
                    uint32_t mcmdsize = rd32(data + moff + 4);
                    if (mcmdsize < 8 || mcmdsize > mend - moff)
                        return -1;
                    if (mcmd == LC_SEGMENT64) {
                        if (mcmdsize < 72)
                            return -1;
                        if (!segname_is_pagezero(data + moff)) {
                            ret = collection_add_segment(data, size, moff, image, 0);
                            if (ret != 0)
                                return ret;
                        }
                    }
                    moff += mcmdsize;
                }
            }
        }
        offset += cmdsize;
    }
    return 0;
}

int parse_macho(const uint8_t *data, uint64_t size, struct kernel_image *image)
{
    if (size >= 32 && rd32(data) == MACHO_MAGIC64 && rd32(data + 4) == MACHO_CPU_HOST &&
        rd32(data + 12) == MACHO_FILETYPE_EXEC)
        return parse_image(data, size, 0, image, 0);
    // A kernel collection's header is at K_end, not at file offset 0, so look
    // for it at page-aligned offsets.
    uint64_t hdr = 0;
    if (find_fileset_header(data, size, &hdr) != 0)
        return -1;
    return parse_collection(data, size, hdr, image);
}
