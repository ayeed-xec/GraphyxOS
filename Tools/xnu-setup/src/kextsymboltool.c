// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

/*
 * kextsymboltool: write a symbol-set file, the Mach-O "kext" that holds no
 * code and only a symbol table. xnu's build makes one per KPI (BSDKernel,
 * IOKit, Libkern, Mach, ...) for System.kext: each lists, as undefined or
 * indirect symbols, the kernel symbols that kexts linking against that KPI
 * may use (config/Makefile, makedefs/MakeInc.san: KEXT_CREATE_SYMBOL_SET).
 *
 * usage: kextsymboltool [-arch <name>] [-sect] [-diff]
 *                       -import <list>... -export <list>... -output <file>
 *
 *   -import <list>  symbols the kernel defines ("nm -gj kernel | sort -u")
 *   -export <list>  symbols the set exports, in the *.exports syntax below
 *   -output <file>  the symbol set; /dev/null to only check the lists
 *   -arch <name>    x86_64, x86_64h, arm64, arm64e, armv7, armv7s, armv7k
 *                   (default: the build host's architecture)
 *   -sect           do not fail when an export is not among the imports
 *   -diff           export what is NOT among the imports; implies -sect
 *
 * A list holds one symbol per line. Empty lines, lines starting with '#' and
 * symbols starting with '.' are skipped. After the symbol may come
 * ":<symbol>", which makes the entry an indirect symbol (an alias of the
 * second name), and "-obsolete", which marks it N_DESC_DISCARDED. An export
 * ending in '*' stands for every import with that prefix.
 *
 * The output is a 3-command Mach-O of type MH_KEXT_BUNDLE: one __LINKEDIT
 * segment, LC_SYMTAB and LC_UUID; the symbols are sorted by name.
 *
 * This is our own implementation of the tool Apple ships in xnu's SETUP
 * directory: same options, same list syntax, same file layout. Differences,
 * all deliberate:
 *   - LC_UUID is derived from the content (SHA-256 of the file, as an RFC
 *     9562 version-8 UUID) instead of being random, so the same lists give
 *     the same bytes.
 *   - The symbol table starts one page into the file, and the page is the
 *     target's (16 KiB for arm64, 4 KiB otherwise), not the build host's.
 *   - The last line of a list counts even without a newline at its end.
 *   - A missing export is reported by its symbol name, not demangled.
 *   - Nothing is limited to 64 input files, and the header's reserved field
 *     is zero instead of whatever the stack held.
 */

#include "macho.h"
#include "output.h"
#include "sha256.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

enum { EXPORTED = 1, OBSOLETE = 2 };

struct symbol {
    const char *name;
    uint32_t name_len; /* with the terminating NUL, as it is stored */
    const char *indirect;
    uint32_t indirect_len; /* with the terminating NUL; 0 without an indirect */
    unsigned flags;
    const struct symbol *list; /* what this export writes: itself, or its wildcard matches */
    uint32_t list_count;
    size_t order; /* position in the input, to keep the sort total */
};

struct table {
    struct symbol *syms;
    size_t count, room;
};

struct arch {
    const char *name;
    uint32_t cputype, cpusubtype;
};

static const struct arch archs[] = {
    {"x86_64", CPU_TYPE_X86_64, 3}, {"x86_64h", CPU_TYPE_X86_64, 8}, {"armv7", CPU_TYPE_ARM, 9},
    {"armv7s", CPU_TYPE_ARM, 11},   {"armv7k", CPU_TYPE_ARM, 12},    {"arm64", CPU_TYPE_ARM64, 0},
    {"arm64e", CPU_TYPE_ARM64, 2},
};

#if defined(__x86_64__)
#define HOST_ARCH "x86_64"
#elif defined(__aarch64__)
#define HOST_ARCH "arm64"
#else
#define HOST_ARCH NULL
#endif

static const char *output_name;

__attribute__((format(printf, 1, 2), noreturn)) static void fail(const char *format, ...)
{
    va_list args;
    fprintf(stderr, "kextsymboltool: error: ");
    va_start(args, format);
    vfprintf(stderr, format, args);
    va_end(args);
    fputc('\n', stderr);
    /* An output left from an earlier run would pass for this one's. */
    if (output_name != NULL && strncmp(output_name, "/dev/", 5) != 0) {
        unlink(output_name);
    }
    exit(1);
}

static const struct arch *lookup_arch(const char *name)
{
    for (size_t i = 0; i < sizeof(archs) / sizeof(archs[0]); i++) {
        if (strcmp(name, archs[i].name) == 0) {
            return &archs[i];
        }
    }
    return NULL;
}

static void *xrealloc(void *p, size_t size)
{
    p = realloc(p, size);
    if (p == NULL) {
        fail("out of memory");
    }
    return p;
}

/* The whole file with a NUL after it; NULL for an empty file. */
static char *read_list(const char *path, size_t *size)
{
    struct stat st;
    int fd = open(path, O_RDONLY);
    if (fd < 0 || fstat(fd, &st) < 0) {
        fail("couldn't read %s: %s", path, strerror(errno));
    }
    if (!S_ISREG(st.st_mode)) {
        fail("couldn't read %s: not a regular file", path);
    }
    size_t want = (size_t)st.st_size;
    char *text = xrealloc(NULL, want + 1);
    size_t have = 0;
    while (have < want) {
        ssize_t n = read(fd, text + have, want - have);
        if (n < 0) {
            fail("couldn't read %s: %s", path, strerror(errno));
        }
        if (n == 0) {
            break;
        }
        have += (size_t)n;
    }
    close(fd);
    text[have] = '\0';
    *size = have;
    if (have == 0) {
        free(text);
        return NULL;
    }
    return text;
}

static bool issymchar(char c)
{
    return c > ' ' && c <= '~' && c != ':' && c != '#';
}

static bool isblankchar(char c)
{
    return c == ' ' || c == '\t';
}

static uint32_t stored_length(const char *from, const char *to, const char *line)
{
    size_t len = (size_t)(to - from) + 1;
    if (len > UINT32_MAX / 4) {
        fail("symbol too long in symbol line: %s", line);
    }
    return (uint32_t)len;
}

/*
 * One line of a list, NUL-terminated in place. Returns false when the line
 * holds no symbol. The grammar is "name [: indirect] [-option]"; the only
 * option with a meaning is a prefix of "obsolete".
 */
static bool parse_line(char *line, struct symbol *sym)
{
    char *scan = line;
    char *name, *name_end, *indirect = NULL, *indirect_end = NULL;
    bool obsolete = false;

    if (*scan == '\0' || *scan == '#') {
        return false;
    }
    while (*scan != '\0' && !issymchar(*scan)) {
        scan++;
    }
    if (*scan == '\0' || *scan == '.') {
        return false;
    }
    name = scan;
    while (issymchar(*scan)) {
        scan++;
    }
    name_end = scan;

    if (*scan != '\0') {
        while (isblankchar(*scan)) {
            scan++;
        }
        if (*scan == ':') {
            scan++;
            while (isblankchar(*scan)) {
                scan++;
            }
            if (issymchar(*scan)) {
                indirect = scan;
                while (issymchar(*scan)) {
                    scan++;
                }
                indirect_end = scan;
            }
            else if (*scan == '\0') {
                fail("bad format in symbol line: %s", line);
            }
        }
        else if (*scan != '\0' && *scan != '-') {
            fail("bad format in symbol line: %s", line);
        }
    }

    if (*scan != '\0') {
        while (isblankchar(*scan)) {
            scan++;
        }
        if (*scan == '-') {
            scan++;
            if (isalpha((unsigned char)*scan)) {
                const char *option = scan;
                while (isalpha((unsigned char)*scan)) {
                    scan++;
                }
                size_t option_len = (size_t)(scan - option);
                if (option_len >= 256) {
                    fail("option too long in symbol line: %s", line);
                }
                if (strncmp(option, "obsolete", option_len) == 0) {
                    obsolete = true;
                }
            }
            else if (*scan == '\0') {
                fail("bad format in symbol line: %s", line);
            }
        }
    }

    memset(sym, 0, sizeof(*sym));
    sym->name = name;
    sym->name_len = stored_length(name, name_end, line);
    if (indirect != NULL) {
        sym->indirect = indirect;
        sym->indirect_len = stored_length(indirect, indirect_end, line);
        *indirect_end = '\0';
    }
    *name_end = '\0';
    sym->flags = obsolete ? OBSOLETE : 0;
    return true;
}

static void parse_list(struct table *table, char *text, size_t size)
{
    char *line = text;
    char *end = text + size;
    while (line < end) {
        char *eol = memchr(line, '\n', (size_t)(end - line));
        char *next = eol != NULL ? eol + 1 : end;
        if (eol != NULL) {
            *eol = '\0';
        }
        struct symbol sym;
        if (parse_line(line, &sym)) {
            if (table->count == table->room) {
                table->room = table->room ? 2 * table->room : 1024;
                table->syms = xrealloc(table->syms, table->room * sizeof(table->syms[0]));
            }
            sym.order = table->count;
            table->syms[table->count++] = sym;
        }
        line = next;
    }
}

static int by_name(const void *a, const void *b)
{
    const struct symbol *left = a, *right = b;
    int order = strcmp(left->name, right->name);
    if (order != 0) {
        return order;
    }
    return (left->order > right->order) - (left->order < right->order);
}

struct prefix {
    const char *name;
    size_t len;
};

static int key_by_name(const void *key, const void *element)
{
    return strcmp(key, ((const struct symbol *)element)->name);
}

static int key_by_prefix(const void *key, const void *element)
{
    const struct prefix *prefix = key;
    return strncmp(prefix->name, ((const struct symbol *)element)->name, prefix->len);
}

static uint32_t add32(uint32_t a, uint32_t b)
{
    if (a > UINT32_MAX - 3 || b > UINT32_MAX - 3 - a) {
        fail("the symbol set does not fit a 32-bit Mach-O");
    }
    return a + b;
}

int main(int argc, char *argv[])
{
    struct table imports = {0}, exports = {0};
    bool require_imports = true, diff = false;
    const struct arch *target = HOST_ARCH != NULL ? lookup_arch(HOST_ARCH) : NULL;

    for (int i = 1; i < argc; i++) {
        const char *option = argv[i];
        if (strcmp(option, "-sect") == 0) {
            require_imports = false;
            continue;
        }
        if (strcmp(option, "-diff") == 0) {
            require_imports = false;
            diff = true;
            continue;
        }
        if (i == argc - 1) {
            fail("bad arguments: %s", option);
        }
        const char *value = argv[++i];
        if (strcmp(option, "-arch") == 0) {
            target = lookup_arch(value);
            if (target == NULL) {
                fail("unknown architecture name: %s", value);
            }
        }
        else if (strcmp(option, "-output") == 0) {
            output_name = value;
        }
        else if (strcmp(option, "-import") == 0 || strcmp(option, "-export") == 0) {
            size_t size;
            char *text = read_list(value, &size);
            if (text != NULL) {
                parse_list(option[1] == 'i' ? &imports : &exports, text, size);
            }
        }
        else {
            fail("unknown option: %s", option);
        }
    }
    if (output_name == NULL) {
        fail("no output file");
    }
    if (target == NULL) {
        fail("no -arch given, and this host has no default");
    }

    if (imports.count != 0) {
        qsort(imports.syms, imports.count, sizeof(imports.syms[0]), by_name);
    }
    if (exports.count != 0) {
        qsort(exports.syms, exports.count, sizeof(exports.syms[0]), by_name);
    }

    /* Decide what each export writes. With no import list nothing is
     * exported at all. */
    uint32_t nsyms = 0, strtabsize = 4, missing = 0;
    for (size_t e = 0; imports.count != 0 && e < exports.count; e++) {
        struct symbol *export = &exports.syms[e];
        const struct symbol *found;
        const char *name = export->indirect != NULL ? export->indirect : export->name;
        size_t len = strlen(name);
        bool wild = len > 1 && name[len - 1] == '*';

        if (wild) {
            struct prefix key = {name, len - 1};
            found =
                bsearch(&key, imports.syms, imports.count, sizeof(imports.syms[0]), key_by_prefix);
            if (found != NULL) {
                const struct symbol *first = found, *last = found + 1;
                while (first > imports.syms && key_by_prefix(&key, first - 1) == 0) {
                    first--;
                }
                while (last < imports.syms + imports.count && key_by_prefix(&key, last) == 0) {
                    last++;
                }
                for (const struct symbol *s = first; s < last; s++) {
                    strtabsize = add32(strtabsize, add32(s->name_len, s->indirect_len));
                }
                nsyms = add32(nsyms, (uint32_t)(last - first));
                export->list = first;
                export->list_count = (uint32_t)(last - first);
                export->flags |= EXPORTED;
            }
        }
        else {
            found =
                bsearch(name, imports.syms, imports.count, sizeof(imports.syms[0]), key_by_name);
        }

        if (found == NULL && require_imports) {
            fprintf(stderr, "kextsymboltool: error: exported name not in import list: %s\n",
                    export->name);
            missing++;
        }
        if (diff) {
            found = found == NULL ? export : NULL;
        }
        if (found != NULL && !wild) {
            export->flags |= EXPORTED;
            strtabsize = add32(strtabsize, add32(export->name_len, export->indirect_len));
            nsyms = add32(nsyms, 1);
            export->list = export;
            export->list_count = 1;
        }
    }
    if (require_imports && missing != 0) {
        fail("%u exported name%s not in the import list", missing, missing == 1 ? " is" : "s are");
    }
    uint32_t strtabpad = (strtabsize + 3) & ~3u;

    /* The file: header, three load commands, zeros up to the next page, the
     * symbols, the strings. */
    bool is64 = (target->cputype & CPU_ARCH_ABI64) != 0;
    uint32_t header_size = is64 ? MACH_HEADER_64_SIZE : MACH_HEADER_SIZE;
    uint32_t segment_size = is64 ? SEGMENT_COMMAND_64_SIZE : SEGMENT_COMMAND_SIZE;
    uint32_t nlist_size = is64 ? NLIST_64_SIZE : NLIST_SIZE;
    uint32_t sizeofcmds = segment_size + SYMTAB_COMMAND_SIZE + UUID_COMMAND_SIZE;
    uint32_t page = target->cputype == CPU_TYPE_ARM64 ? 0x4000 : 0x1000;
    uint32_t symoff = (sizeofcmds + page - 1) & ~(page - 1);
    if (nsyms > (UINT32_MAX - symoff - strtabpad) / nlist_size) {
        fail("the symbol set does not fit a 32-bit Mach-O");
    }
    uint32_t symbytes = nsyms * nlist_size;
    uint32_t stroff = symoff + symbytes;
    size_t total = (size_t)stroff + strtabpad;
    uint8_t *image = calloc(1, total);
    if (image == NULL) {
        fail("out of memory");
    }

    uint8_t *p = image;
    put32le(p, is64 ? MH_MAGIC_64 : MH_MAGIC);
    put32le(p + 4, target->cputype);
    put32le(p + 8, target->cpusubtype);
    put32le(p + 12, MH_KEXT_BUNDLE);
    put32le(p + 16, 3);
    put32le(p + 20, sizeofcmds);
    put32le(p + 24, MH_INCRLINK);
    p += header_size;

    put32le(p, is64 ? LC_SEGMENT_64 : LC_SEGMENT);
    put32le(p + 4, segment_size);
    memcpy(p + 8, "__LINKEDIT", 10);
    if (is64) {
        put64le(p + 24, 0);                              /* vmaddr */
        put64le(p + 32, (uint64_t)symbytes + strtabpad); /* vmsize */
        put64le(p + 40, symoff);                         /* fileoff */
        put64le(p + 48, (uint64_t)symbytes + strtabpad); /* filesize */
        put32le(p + 56, VM_PROT_READ);                   /* maxprot */
        put32le(p + 60, VM_PROT_READ);                   /* initprot */
        put32le(p + 64, 0);                              /* nsects */
        put32le(p + 68, SG_NORELOC);
    }
    else {
        put32le(p + 24, 0);
        put32le(p + 28, symbytes + strtabpad);
        put32le(p + 32, symoff);
        put32le(p + 36, symbytes + strtabpad);
        put32le(p + 40, VM_PROT_READ);
        put32le(p + 44, VM_PROT_READ);
        put32le(p + 48, 0);
        put32le(p + 52, SG_NORELOC);
    }
    p += segment_size;

    put32le(p, LC_SYMTAB);
    put32le(p + 4, SYMTAB_COMMAND_SIZE);
    put32le(p + 8, symoff);
    put32le(p + 12, nsyms);
    put32le(p + 16, stroff);
    put32le(p + 20, strtabpad);
    p += SYMTAB_COMMAND_SIZE;

    put32le(p, LC_UUID);
    put32le(p + 4, UUID_COMMAND_SIZE);
    uint8_t *uuid = p + UUID_COMMAND_UUID;

    /* String offset 0 is the empty name; the first four bytes stay zero. */
    uint32_t strx = 4;
    uint8_t *nlist = image + symoff;
    uint8_t *strings = image + stroff;
    for (size_t e = 0; e < exports.count; e++) {
        const struct symbol *export = &exports.syms[e];
        if ((export->flags & EXPORTED) == 0) {
            continue;
        }
        /* The lists are sorted, so a name given twice is its own neighbour. */
        if (e != 0 && strcmp(exports.syms[e - 1].name, export->name) == 0) {
            fail("duplicate export: %s", export->name);
        }
        for (uint32_t i = 0; i < export->list_count; i++) {
            const struct symbol *sym = &export->list[i];
            if (export->list != export) {
                printf("wild: %s, %s\n", export->name, sym->name);
            }
            uint32_t name_at = strx;
            memcpy(strings + strx, sym->name, sym->name_len);
            strx += sym->name_len;
            uint64_t value = 0;
            uint8_t type = N_UNDF | N_EXT;
            if (sym->indirect != NULL) {
                type = N_INDR | N_EXT;
                value = strx;
                memcpy(strings + strx, sym->indirect, sym->indirect_len);
                strx += sym->indirect_len;
            }
            put32le(nlist, name_at);
            nlist[4] = type;
            nlist[5] = 0; /* n_sect */
            put16le(nlist + 6, (export->flags & OBSOLETE) != 0 ? N_DESC_DISCARDED : 0);
            if (is64) {
                put64le(nlist + 8, value);
            }
            else {
                put32le(nlist + 8, (uint32_t)value);
            }
            nlist += nlist_size;
        }
    }
    if (strx != strtabsize || nlist != image + stroff) {
        fail("internal error: wrote %u string bytes, counted %u", strx, strtabsize);
    }

    uint8_t digest[SHA256_DIGEST_SIZE];
    sha256(image, total, digest);
    memcpy(uuid, digest, 16);
    uuid[6] = (uint8_t)((uuid[6] & 0x0f) | 0x80); /* version 8: custom */
    uuid[8] = (uint8_t)((uuid[8] & 0x3f) | 0x80); /* RFC 9562 variant */

    int error = write_output(output_name, image, total);
    if (error != 0) {
        fail("couldn't write %s: %s", output_name, strerror(error));
    }
    free(image);
    return 0;
}
