// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
//
// mkkernel: give an x86_64 or arm64 test kernel linked by ld64.lld the shape
// of an XNU kernel link (S04, ADR-34): every segment moved to a fixed image
// base in the high half, an LC_UNIXTHREAD entry in place of LC_MAIN, and none of the
// dynamic-linker commands ld64.lld adds to every executable. ld64.lld accepts
// -image_base and -static but implements neither, and Apple ld64 only arrives
// with WP1.4a.
//
// Moving segments is sound only for code that holds no absolute address of
// its own. A non-PIE link records no relocations, so mkkernel cannot see such
// an address in code: Boot/build.sh refuses C objects with an absolute or GOT
// relocation, and the 32-bit entry code uses its absolute references as
// physical addresses, which do not move. What a linked image does show is
// refused here: a PIE, dyld fixups, sections of pointers the linker filled in
// (__got and the like), __PAGEZERO and debug stabs.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MH_MAGIC_64 0xfeedfacfu
#define CPU_TYPE_X86_64 0x01000007u
#define MH_EXECUTE 2u
#define MH_BUNDLE 8u
#define MH_KEXT_BUNDLE 0xbu
#define MH_DYLDLINK 0x4u
#define MH_PIE 0x200000u
#define MACH_HEADER_SIZE 32u

#define LC_SEGMENT_64 0x19u
#define LC_SYMTAB 0x2u
#define LC_DYSYMTAB 0xbu
#define LC_UNIXTHREAD 0x5u
#define LC_LOAD_DYLINKER 0xeu
#define LC_DYLD_INFO 0x22u
#define LC_DYLD_INFO_ONLY 0x80000022u
#define LC_DYLD_CHAINED_FIXUPS 0x80000034u
#define LC_DYLD_EXPORTS_TRIE 0x80000033u
#define LC_MAIN 0x80000028u

#define SEGMENT_CMD_SIZE 72u
#define SECTION_SIZE 80u
#define SYMTAB_CMD_SIZE 24u
#define DYSYMTAB_CMD_SIZE 80u
#define DYLD_INFO_CMD_SIZE 48u
#define MAIN_CMD_SIZE 24u
#define NLIST_SIZE 16u
#define N_STAB 0xe0u
#define N_TYPE 0x0eu
#define N_ABS 0x02u
#define N_SECT 0x0eu

// Section types whose contents are addresses the linker or dyld fills in.
#define SECTION_TYPE 0xffu
#define S_NON_LAZY_SYMBOL_POINTERS 0x6u
#define S_LAZY_SYMBOL_POINTERS 0x7u
#define S_SYMBOL_STUBS 0x8u
#define S_MOD_INIT_FUNC_POINTERS 0x9u
#define S_MOD_TERM_FUNC_POINTERS 0xau
#define S_INTERPOSING 0xdu
#define S_THREAD_LOCAL_VARIABLE_POINTERS 0x14u
#define S_THREAD_LOCAL_INIT_FUNCTION_POINTERS 0x15u

#define CPU_TYPE_ARM64 0x0100000cu

#define X86_THREAD_STATE64 4u
#define X86_THREAD_STATE64_COUNT 42u
#define X86_THREAD_STATE64_RIP 16u

// ARM_THREAD_STATE64 is flavor 6, 68 32-bit words (272 bytes), with pc at word
// 32 (byte 256). Followed from Apple's <mach/arm/thread_status.h>, and the
// loader reads the same shape (ARM_THREAD_STATE64_FLAVOR in Boot/loader/macho.c).
#define ARM_THREAD_STATE64 6u
#define ARM_THREAD_STATE64_COUNT 68u
#define ARM_THREAD_STATE64_PC 32u

#define UNIXTHREAD_CMD_SIZE (16u + ARM_THREAD_STATE64_COUNT * 4u)

static const char *in_path;
static uint8_t *img;
static size_t img_len;

static void die(const char *msg)
{
    fprintf(stderr, "mkkernel: %s: %s\n", in_path, msg);
    exit(1);
}

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t rd64(const uint8_t *p)
{
    return (uint64_t)rd32(p) | ((uint64_t)rd32(p + 4) << 32);
}

static void wr32(uint8_t *p, uint32_t v)
{
    for (int i = 0; i < 4; i++)
        p[i] = (uint8_t)(v >> (8 * i));
}

static void wr64(uint8_t *p, uint64_t v)
{
    wr32(p, (uint32_t)v);
    wr32(p + 4, (uint32_t)(v >> 32));
}

static int range_ok(uint64_t off, uint64_t len)
{
    return off <= img_len && len <= img_len - off;
}

static void read_input(void)
{
    FILE *f = fopen(in_path, "rb");
    if (!f)
        die("cannot open");
    if (fseek(f, 0, SEEK_END) != 0)
        die("cannot seek");
    long n = ftell(f);
    if (n <= 0 || fseek(f, 0, SEEK_SET) != 0)
        die("cannot size");
    img_len = (size_t)n;
    img = malloc(img_len);
    if (!img || fread(img, 1, img_len, f) != img_len)
        die("cannot read");
    fclose(f);
}

static void check_sections(const uint8_t *seg, uint32_t nsects)
{
    for (uint32_t s = 0; s < nsects; s++) {
        uint32_t type = rd32(seg + SEGMENT_CMD_SIZE + s * SECTION_SIZE + 64) & SECTION_TYPE;
        switch (type) {
        case S_NON_LAZY_SYMBOL_POINTERS:
        case S_LAZY_SYMBOL_POINTERS:
        case S_SYMBOL_STUBS:
        case S_MOD_INIT_FUNC_POINTERS:
        case S_MOD_TERM_FUNC_POINTERS:
        case S_INTERPOSING:
        case S_THREAD_LOCAL_VARIABLE_POINTERS:
        case S_THREAD_LOCAL_INIT_FUNCTION_POINTERS:
            die("a section holds linker-filled pointers (__got or the like) that would keep "
                "the link address");
        default:
            break;
        }
    }
}

static int names_header(const uint8_t *strtab, uint32_t strsize, uint32_t strx)
{
    static const char header[] = "__mh_execute_header";
    return strsize - strx >= sizeof(header) && memcmp(strtab + strx, header, sizeof(header)) == 0;
}

// The commands a static kernel has no use for: the entry is replaced, and
// nothing loads the image through dyld.
static int dropped(uint32_t cmd)
{
    return cmd == LC_MAIN || cmd == LC_LOAD_DYLINKER || cmd == LC_DYLD_INFO ||
           cmd == LC_DYLD_INFO_ONLY || cmd == LC_DYLD_EXPORTS_TRIE;
}

static uint32_t kext_seg_count;
static uint64_t kext_seg_vmaddr[16];
static uint32_t kext_rebases[256];
static uint32_t kext_nrebases;

static int read_uleb(const uint8_t **pp, const uint8_t *end, uint64_t *out)
{
    uint64_t v = 0;
    unsigned shift = 0;
    while (*pp < end) {
        uint8_t b = *(*pp)++;
        if (shift >= 64 || (shift == 63 && (b & 0x7e)))
            return -1;
        v |= (uint64_t)(b & 0x7f) << shift;
        if (!(b & 0x80)) {
            *out = v;
            return 0;
        }
        shift += 7;
    }
    return -1;
}

static void add_kext_rebase(uint64_t addr)
{
    if (kext_nrebases == sizeof(kext_rebases) / sizeof(kext_rebases[0]))
        die("too many rebases for a kext member");
    if (addr > UINT32_MAX)
        die("rebase address outside the kext's 32-bit range");
    kext_rebases[kext_nrebases++] = (uint32_t)addr;
}

// ld64.lld writes a pointer to a function inside the bundle as a dyld rebase
// (the kernel adds the kext's slide to it). A kext member in a boot collection
// carries the same fixups as local relocation entries instead, so the stream
// of rebase addresses becomes an LC_DYSYMTAB local relocation table.
static void read_kext_rebases(uint32_t off, uint32_t size)
{
    if (!range_ok(off, size))
        die("dyld rebase info outside the file");
    const uint8_t *p = img + off;
    const uint8_t *end = p + size;
    unsigned type = 0;
    uint64_t addr = 0;
    while (p < end) {
        uint8_t op = *p++;
        unsigned imm = op & 0xfu;
        uint64_t v = 0, skip = 0;
        switch (op & 0xf0u) {
        case 0x00:
            if (imm)
                die("bad rebase opcode");
            return;
        case 0x10:
            type = imm;
            break;
        case 0x20:
            if (imm >= kext_seg_count)
                die("rebase names a segment that is not there");
            if (read_uleb(&p, end, &v) != 0)
                die("truncated rebase opcode");
            addr = kext_seg_vmaddr[imm] + v;
            break;
        case 0x30:
            if (read_uleb(&p, end, &v) != 0)
                die("truncated rebase opcode");
            addr += v;
            break;
        case 0x40:
            addr += (uint64_t)imm * 8;
            break;
        case 0x50:
        case 0x60:
        case 0x70:
        case 0x80:
            if (type != 1)
                die("a kext member rebases only pointers");
            if ((op & 0xf0u) == 0x70) {
                if (read_uleb(&p, end, &v) != 0)
                    die("truncated rebase opcode");
                add_kext_rebase(addr);
                addr += 8 + v;
                break;
            }
            if ((op & 0xf0u) == 0x50) {
                v = imm;
            }
            else if (read_uleb(&p, end, &v) != 0)
                die("truncated rebase opcode");
            if ((op & 0xf0u) == 0x80 && read_uleb(&p, end, &skip) != 0)
                die("truncated rebase opcode");
            for (uint64_t n = 0; n < v; n++) {
                add_kext_rebase(addr);
                addr += 8;
                if ((op & 0xf0u) == 0x80)
                    addr += skip;
            }
            break;
        default:
            die("unsupported rebase opcode");
        }
    }
}

// The kext member of a boot collection (design-kernel-collection.md 8): a
// kext bundle, MH_KEXT_BUNDLE, with the static bundle's relocation tables
// rebuilt. ld64.lld links a bundle as MH_BUNDLE with an LC_DYLD_INFO_ONLY that
// the collection writer cannot read; a rebase in it (a pointer to code in the
// kext itself) becomes a local relocation entry appended to the file, and the
// load commands are rewritten in place.
static void make_kext(const char *out_path)
{
    if (img_len < MACH_HEADER_SIZE || rd32(img) != MH_MAGIC_64)
        die("not a 64-bit Mach-O file");
    uint32_t cputype = rd32(img + 4);
    if ((cputype != CPU_TYPE_X86_64 && cputype != CPU_TYPE_ARM64) || rd32(img + 12) != MH_BUNDLE)
        die("not an x86_64 or arm64 MH_BUNDLE image");
    uint32_t ncmds = rd32(img + 16);
    uint32_t sizeofcmds = rd32(img + 20);
    if (!range_ok(MACH_HEADER_SIZE, sizeofcmds))
        die("load commands run past the end");
    const uint64_t cmds_end = MACH_HEADER_SIZE + (uint64_t)sizeofcmds;

    int have_text = 0;
    uint32_t kept = 0;
    uint32_t kept_size = 0;
    uint64_t off = MACH_HEADER_SIZE;
    for (uint32_t i = 0; i < ncmds; i++) {
        if (off + 8 > cmds_end)
            die("load command past sizeofcmds");
        const uint8_t *lc = img + off;
        uint32_t cmd = rd32(lc);
        uint32_t cmdsize = rd32(lc + 4);
        if (cmdsize < 8 || off + cmdsize > cmds_end)
            die("bad load command size");
        if (cmd == LC_SEGMENT_64) {
            if (cmdsize < SEGMENT_CMD_SIZE)
                die("short LC_SEGMENT_64");
            uint32_t nsects = rd32(lc + 64);
            if ((uint64_t)nsects * SECTION_SIZE > cmdsize - SEGMENT_CMD_SIZE)
                die("LC_SEGMENT_64 sections past the command");
            if (memcmp(lc + 8, "__PAGEZERO\0", 11) == 0)
                die("a kext bundle has no __PAGEZERO");
            if (kext_seg_count == sizeof(kext_seg_vmaddr) / sizeof(kext_seg_vmaddr[0]))
                die("too many segments for a kext member");
            kext_seg_vmaddr[kext_seg_count++] = rd64(lc + 24);
            check_sections(lc, nsects);
            if (memcmp(lc + 8, "__TEXT\0", 7) == 0) {
                if (rd64(lc + 40) != 0)
                    die("__TEXT does not start at the header");
                have_text = 1;
            }
        }
        else if (cmd == LC_SYMTAB) {
            if (cmdsize < SYMTAB_CMD_SIZE)
                die("short LC_SYMTAB");
            if (!range_ok(rd32(lc + 8), (uint64_t)rd32(lc + 12) * NLIST_SIZE) ||
                !range_ok(rd32(lc + 16), rd32(lc + 20)))
                die("symbol table outside the file");
            const uint8_t *symbols = img + rd32(lc + 8);
            uint32_t nsyms = rd32(lc + 12);
            uint32_t strsize = rd32(lc + 20);
            for (uint32_t s = 0; s < nsyms; s++) {
                const uint8_t *sym = symbols + (uint64_t)s * NLIST_SIZE;
                if (sym[4] & N_STAB)
                    die("debug stabs belong in no kext member");
                if (rd32(sym) >= strsize)
                    die("symbol name outside the string table");
            }
        }
        else if (cmd == LC_DYSYMTAB) {
            if (cmdsize < DYSYMTAB_CMD_SIZE)
                die("short LC_DYSYMTAB");
            if (rd32(lc + 68) || rd32(lc + 76))
                die("the image carries external or local relocation entries; nothing applies them");
        }
        else if (cmd == LC_DYLD_CHAINED_FIXUPS) {
            die("chained fixups cannot be in a static kext; link with -no_fixup_chains");
        }
        else if (cmd == LC_DYLD_INFO || cmd == LC_DYLD_INFO_ONLY) {
            if (cmdsize < DYLD_INFO_CMD_SIZE)
                die("short LC_DYLD_INFO");
            if (rd32(lc + 20) || rd32(lc + 28) || rd32(lc + 36))
                die("the image needs dyld binds; a kext member is static");
            read_kext_rebases(rd32(lc + 8), rd32(lc + 12));
        }
        if (!dropped(cmd)) {
            kept++;
            kept_size += cmdsize;
        }
        off += cmdsize;
    }
    if (!have_text || kept_size == 0)
        die("needs __TEXT");

    uint8_t *cmds = malloc(sizeofcmds);
    if (!cmds)
        die("out of memory");
    uint32_t new_size = 0;
    uint32_t dysym_off = 0;
    int have_dysym = 0;
    off = MACH_HEADER_SIZE;
    for (uint32_t i = 0; i < ncmds; i++) {
        const uint8_t *lc = img + off;
        uint32_t cmdsize = rd32(lc + 4);
        off += cmdsize;
        if (dropped(rd32(lc)))
            continue;
        if (rd32(lc) == LC_DYSYMTAB) {
            dysym_off = new_size;
            have_dysym = 1;
        }
        memcpy(cmds + new_size, lc, cmdsize);
        new_size += cmdsize;
    }
    memset(img + MACH_HEADER_SIZE, 0, sizeofcmds);
    memcpy(img + MACH_HEADER_SIZE, cmds, new_size);
    free(cmds);
    wr32(img + 12, MH_KEXT_BUNDLE);
    wr32(img + 16, kept);
    wr32(img + 20, new_size);
    wr32(img + 24, rd32(img + 24) & ~(MH_DYLDLINK | MH_PIE));

    if (kext_nrebases > 0) {
        if (!have_dysym)
            die("a kext bundle with rebases has no LC_DYSYMTAB");
        uint32_t table_off = (uint32_t)img_len;
        img = realloc(img, img_len + (size_t)kext_nrebases * 8);
        if (!img)
            die("out of memory");
        for (uint32_t r = 0; r < kext_nrebases; r++) {
            uint8_t *rel = img + table_off + (size_t)r * 8;
            wr32(rel, kext_rebases[r]);
            wr32(rel + 4, 3u << 25);
        }
        wr32(img + MACH_HEADER_SIZE + dysym_off + 72, table_off);
        wr32(img + MACH_HEADER_SIZE + dysym_off + 76, kext_nrebases);
        img_len += (size_t)kext_nrebases * 8;
    }

    FILE *out = fopen(out_path, "wb");
    if (!out || fwrite(img, 1, img_len, out) != img_len || fclose(out) != 0) {
        fprintf(stderr, "mkkernel: %s: cannot write\n", out_path);
        exit(1);
    }
    printf("mkkext=%s filetype=MH_KEXT_BUNDLE cmds=%u size=%u\n", out_path, kept, new_size);
}

int main(int argc, char **argv)
{
    if (argc == 4 && strcmp(argv[1], "--kext") == 0) {
        in_path = argv[2];
        read_input();
        make_kext(argv[3]);
        return 0;
    }
    if (argc != 4) {
        fprintf(stderr, "usage: mkkernel <in-macho> <out-macho> <image-base>\n"
                        "       mkkernel --kext <in-bundle> <out-kext>\n");
        return 2;
    }
    in_path = argv[1];
    char *end = 0;
    uint64_t base = strtoull(argv[3], &end, 16);
    if (*argv[3] == '\0' || *end != '\0' || (base & 0xfff) != 0)
        die("image base must be a page-aligned hex address");
    read_input();

    if (img_len < MACH_HEADER_SIZE || rd32(img) != MH_MAGIC_64)
        die("not a 64-bit Mach-O file");
    // The CPU_SUBTYPE_LIB64 bit ld64.lld sets in cpusubtype is left as it is:
    // the loader checks only cputype.
    uint32_t cputype = rd32(img + 4);
    if ((cputype != CPU_TYPE_X86_64 && cputype != CPU_TYPE_ARM64) || rd32(img + 12) != MH_EXECUTE)
        die("not an x86_64 or arm64 MH_EXECUTE image");
    // ld64.lld always marks arm64 output MH_PIE and ignores -no_pie, but the
    // move below is sound only because no absolute or GOT relocation survives
    // the link (Boot/build.sh checks the objects, and dyld fixups are refused
    // here); the bit is cleared in the output.
    if ((rd32(img + 24) & MH_PIE) && cputype != CPU_TYPE_ARM64)
        die("a position-independent image is rebased by dyld, not moved; link with -no_pie");
    uint32_t ncmds = rd32(img + 16);
    uint32_t sizeofcmds = rd32(img + 20);
    if (!range_ok(MACH_HEADER_SIZE, sizeofcmds))
        die("load commands run past the end");
    const uint64_t cmds_end = MACH_HEADER_SIZE + (uint64_t)sizeofcmds;

    uint64_t text_vmaddr = 0;
    int have_text = 0;
    uint64_t first_section_off = UINT64_MAX;
    uint64_t entryoff = 0;
    int have_main = 0;
    uint64_t symtab_off = 0;
    uint64_t off = MACH_HEADER_SIZE;
    for (uint32_t i = 0; i < ncmds; i++) {
        if (off + 8 > cmds_end)
            die("load command past sizeofcmds");
        const uint8_t *lc = img + off;
        uint32_t cmd = rd32(lc);
        uint32_t cmdsize = rd32(lc + 4);
        if (cmdsize < 8 || off + cmdsize > cmds_end)
            die("bad load command size");
        if (cmd == LC_SEGMENT_64) {
            if (cmdsize < SEGMENT_CMD_SIZE)
                die("short LC_SEGMENT_64");
            uint32_t nsects = rd32(lc + 64);
            if ((uint64_t)nsects * SECTION_SIZE > cmdsize - SEGMENT_CMD_SIZE)
                die("LC_SEGMENT_64 sections past the command");
            if (memcmp(lc + 8, "__PAGEZERO\0", 11) == 0)
                die("__PAGEZERO would move into the kernel's range; link with -pagezero_size 0");
            check_sections(lc, nsects);
            if (memcmp(lc + 8, "__TEXT\0", 7) == 0) {
                if (rd64(lc + 40) != 0)
                    die("__TEXT does not start at the header");
                text_vmaddr = rd64(lc + 24);
                have_text = 1;
                for (uint32_t s = 0; s < nsects; s++) {
                    const uint8_t *sect = lc + SEGMENT_CMD_SIZE + s * SECTION_SIZE;
                    uint32_t sect_off = rd32(sect + 48);
                    if (rd64(sect + 40) != 0 && sect_off != 0 && sect_off < first_section_off)
                        first_section_off = sect_off;
                }
            }
        }
        else if (cmd == LC_MAIN) {
            if (cmdsize < MAIN_CMD_SIZE)
                die("short LC_MAIN");
            entryoff = rd64(lc + 8);
            have_main = 1;
        }
        else if (cmd == LC_SYMTAB) {
            if (cmdsize < SYMTAB_CMD_SIZE)
                die("short LC_SYMTAB");
            if (!range_ok(rd32(lc + 8), (uint64_t)rd32(lc + 12) * NLIST_SIZE) ||
                !range_ok(rd32(lc + 16), rd32(lc + 20)))
                die("symbol table outside the file");
            symtab_off = off;
        }
        else if (cmd == LC_DYSYMTAB) {
            if (cmdsize < DYSYMTAB_CMD_SIZE)
                die("short LC_DYSYMTAB");
            if (rd32(lc + 68) || rd32(lc + 76))
                die("the image carries external or local relocation entries; nothing applies them");
        }
        else if (cmd == LC_DYLD_CHAINED_FIXUPS) {
            die("chained fixups cannot be moved; link with -no_fixup_chains");
        }
        else if (cmd == LC_DYLD_INFO || cmd == LC_DYLD_INFO_ONLY) {
            if (cmdsize < DYLD_INFO_CMD_SIZE)
                die("short LC_DYLD_INFO");
            if (rd32(lc + 12) || rd32(lc + 20) || rd32(lc + 28) || rd32(lc + 36))
                die("the image needs dyld rebases or binds; a kernel has no dyld");
        }
        off += cmdsize;
    }
    if (!have_text || !have_main)
        die("needs __TEXT and LC_MAIN");
    uint64_t delta = base - text_vmaddr;
    uint64_t entry = base + entryoff;

    // Symbols are checked before anything is written. __mh_execute_header is
    // the address of the header, which moves; ld64.lld emits it as N_ABS, like
    // the assembler's .set constants, which do not.
    uint8_t *symbols = 0;
    uint32_t nsyms = 0;
    const uint8_t *strtab = 0;
    uint32_t strsize = 0;
    if (symtab_off) {
        symbols = img + rd32(img + symtab_off + 8);
        nsyms = rd32(img + symtab_off + 12);
        strtab = img + rd32(img + symtab_off + 16);
        strsize = rd32(img + symtab_off + 20);
        for (uint32_t i = 0; i < nsyms; i++) {
            const uint8_t *sym = symbols + (uint64_t)i * NLIST_SIZE;
            if (sym[4] & N_STAB)
                die("debug stabs cannot be moved; link the test kernel without them");
            if (rd32(sym) >= strsize)
                die("symbol name outside the string table");
        }
    }

    uint8_t *cmds = calloc(1, sizeofcmds + UNIXTHREAD_CMD_SIZE);
    if (!cmds)
        die("out of memory");
    uint32_t new_ncmds = 0;
    uint32_t new_size = 0;
    off = MACH_HEADER_SIZE;
    for (uint32_t i = 0; i < ncmds; i++) {
        const uint8_t *lc = img + off;
        uint32_t cmdsize = rd32(lc + 4);
        off += cmdsize;
        if (dropped(rd32(lc)))
            continue;
        uint8_t *copy = cmds + new_size;
        memcpy(copy, lc, cmdsize);
        new_size += cmdsize;
        new_ncmds++;
        if (rd32(copy) != LC_SEGMENT_64)
            continue;
        wr64(copy + 24, rd64(copy + 24) + delta);
        uint32_t nsects = rd32(copy + 64);
        for (uint32_t s = 0; s < nsects; s++) {
            uint8_t *sect = copy + SEGMENT_CMD_SIZE + s * SECTION_SIZE;
            wr64(sect + 32, rd64(sect + 32) + delta);
        }
    }
    uint8_t *thread = cmds + new_size;
    uint32_t flavor = X86_THREAD_STATE64;
    uint32_t count = X86_THREAD_STATE64_COUNT;
    uint32_t pc_word = X86_THREAD_STATE64_RIP;
    if (cputype == CPU_TYPE_ARM64) {
        flavor = ARM_THREAD_STATE64;
        count = ARM_THREAD_STATE64_COUNT;
        pc_word = ARM_THREAD_STATE64_PC;
    }
    uint32_t thread_size = 16u + count * 4u;
    wr32(thread, LC_UNIXTHREAD);
    wr32(thread + 4, thread_size);
    wr32(thread + 8, flavor);
    wr32(thread + 12, count);
    wr64(thread + 16 + (uint64_t)pc_word * 8, entry);
    new_size += thread_size;
    new_ncmds++;

    if (first_section_off == UINT64_MAX ||
        MACH_HEADER_SIZE + (uint64_t)new_size > first_section_off)
        die("no header room for LC_UNIXTHREAD; link with a larger -headerpad");
    memset(img + MACH_HEADER_SIZE, 0, sizeofcmds);
    memcpy(img + MACH_HEADER_SIZE, cmds, new_size);
    free(cmds);
    wr32(img + 16, new_ncmds);
    wr32(img + 20, new_size);
    wr32(img + 24, rd32(img + 24) & ~(MH_DYLDLINK | MH_PIE));

    for (uint32_t i = 0; i < nsyms; i++) {
        uint8_t *sym = symbols + (uint64_t)i * NLIST_SIZE;
        uint32_t type = sym[4] & N_TYPE;
        if (type == N_SECT || (type == N_ABS && names_header(strtab, strsize, rd32(sym))))
            wr64(sym + 8, rd64(sym + 8) + delta);
    }

    FILE *out = fopen(argv[2], "wb");
    if (!out || fwrite(img, 1, img_len, out) != img_len || fclose(out) != 0) {
        fprintf(stderr, "mkkernel: %s: cannot write\n", argv[2]);
        return 1;
    }
    printf("mkkernel=%s base=0x%llx entry=0x%llx\n", argv[2], (unsigned long long)base,
           (unsigned long long)entry);
    return 0;
}
