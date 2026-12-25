// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

/*
 * setsegname: move the sections of a Mach-O object file into another segment
 * by rewriting the segment name each section records. xnu's build runs it
 * over the objects that must end up in __HIB, __KLD, __KLDDATA and
 * __LASTDATA_CONST (osfmk, libkern, iokit and libsa conf/Makefile.template,
 * makedefs/MakeInc.kernel), where the makefiles call it SEG_HACK.
 *
 * usage: setsegname [-s OLDSEGNAME] [-i IGNORESEGNAME] -n NEWSEGNAME -o output input
 *
 * Every section of every LC_SEGMENT and LC_SEGMENT_64 command is renamed to
 * NEWSEGNAME, except debug sections (S_ATTR_DEBUG), sections already in
 * IGNORESEGNAME, and, when -s is given, sections not in OLDSEGNAME. The
 * segment commands themselves are left alone: an object file has one unnamed
 * segment, and the linker groups sections by the name each one carries.
 *
 * This is our own implementation of the tool Apple ships in xnu's SETUP
 * directory, with the same options and the same effect on a well-formed file.
 * Unlike that one it checks every offset against the file before using it,
 * and it refuses a segment name that does not fit the 16-byte field instead
 * of cutting it short.
 */

#include "macho.h"
#include "output.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static const char *progname = "setsegname";

static void usage(void)
{
    fprintf(stderr, "usage: %s [-s OLDSEGNAME] [-i IGNORESEGNAME] -n NEWSEGNAME -o output input\n",
            progname);
    exit(1);
}

static void die(const char *path, const char *what)
{
    fprintf(stderr, "%s: %s: %s\n", progname, path, what);
    exit(1);
}

static uint8_t *read_file(const char *path, size_t *size)
{
    struct stat st;
    int fd = open(path, O_RDONLY);
    if (fd < 0 || fstat(fd, &st) < 0) {
        die(path, strerror(errno));
    }
    if (!S_ISREG(st.st_mode)) {
        die(path, "not a regular file");
    }
    size_t want = (size_t)st.st_size;
    uint8_t *data = malloc(want ? want : 1);
    if (data == NULL) {
        die(path, "out of memory");
    }
    size_t have = 0;
    while (have < want) {
        ssize_t n = read(fd, data + have, want - have);
        if (n < 0) {
            die(path, strerror(errno));
        }
        if (n == 0) {
            die(path, "file shrank while it was read");
        }
        have += (size_t)n;
    }
    close(fd);
    *size = want;
    return data;
}

static void write_file(const char *path, const uint8_t *data, size_t size)
{
    int error = write_output(path, data, size);
    if (error != 0) {
        die(path, strerror(error));
    }
}

/* Whether the 16-byte, NUL-padded field holds exactly this name. */
static bool segname_is(const uint8_t *field, const char *name)
{
    return strncmp((const char *)field, name, SEGNAME_SIZE) == 0;
}

static void check_segname(const char *name, const char *option)
{
    if (name != NULL && strlen(name) > SEGNAME_SIZE) {
        fprintf(stderr, "%s: %s %s: a segment name has at most %d characters\n", progname, option,
                name, SEGNAME_SIZE);
        exit(1);
    }
}

int main(int argc, char *argv[])
{
    const char *output = NULL, *oldseg = NULL, *ignoreseg = NULL, *newseg = NULL;
    int ch;

    while ((ch = getopt(argc, argv, "s:i:n:o:")) != -1) {
        switch (ch) {
        case 's':
            oldseg = optarg;
            break;
        case 'i':
            ignoreseg = optarg;
            break;
        case 'n':
            newseg = optarg;
            break;
        case 'o':
            output = optarg;
            break;
        default:
            usage();
        }
    }
    if (argc - optind != 1 || newseg == NULL || output == NULL) {
        usage();
    }
    check_segname(oldseg, "-s");
    check_segname(ignoreseg, "-i");
    check_segname(newseg, "-n");
    const char *input = argv[optind];

    size_t size;
    uint8_t *file = read_file(input, &size);
    if (size < MACH_HEADER_SIZE) {
        die(input, "not a Mach-O file");
    }

    bool swap;
    size_t header;
    switch (get32(file, false)) {
    case MH_MAGIC:
        swap = false;
        header = MACH_HEADER_SIZE;
        break;
    case MH_CIGAM:
        swap = true;
        header = MACH_HEADER_SIZE;
        break;
    case MH_MAGIC_64:
        swap = false;
        header = MACH_HEADER_64_SIZE;
        break;
    case MH_CIGAM_64:
        swap = true;
        header = MACH_HEADER_64_SIZE;
        break;
    default:
        die(input, "not a Mach-O file");
        return 1;
    }
    if (size < header) {
        die(input, "the Mach-O header is cut short");
    }
    uint32_t ncmds = get32(file + MH_NCMDS, swap);
    uint32_t sizeofcmds = get32(file + MH_SIZEOFCMDS, swap);
    if (sizeofcmds > size - header) {
        die(input, "the load commands run past the end of the file");
    }

    size_t at = header;
    const size_t end = header + sizeofcmds;
    for (uint32_t i = 0; i < ncmds; i++) {
        if (end - at < LOAD_COMMAND_SIZE) {
            die(input, "a load command is cut short");
        }
        uint32_t cmd = get32(file + at, swap);
        uint32_t cmdsize = get32(file + at + 4, swap);
        if (cmdsize < LOAD_COMMAND_SIZE || cmdsize > end - at) {
            die(input, "a load command has a bad size");
        }

        size_t fixed = 0, each = 0, nsects_at = 0, flags_at = 0;
        if (cmd == LC_SEGMENT) {
            fixed = SEGMENT_COMMAND_SIZE;
            each = SECTION_SIZE;
            nsects_at = SEG_NSECTS;
            flags_at = SECT_FLAGS;
        }
        else if (cmd == LC_SEGMENT_64) {
            fixed = SEGMENT_COMMAND_64_SIZE;
            each = SECTION_64_SIZE;
            nsects_at = SEG64_NSECTS;
            flags_at = SECT64_FLAGS;
        }
        if (fixed != 0) {
            if (cmdsize < fixed) {
                die(input, "a segment command is cut short");
            }
            uint32_t nsects = get32(file + at + nsects_at, swap);
            if (nsects > (cmdsize - fixed) / each) {
                die(input, "a segment command names more sections than it holds");
            }
            for (uint32_t s = 0; s < nsects; s++) {
                uint8_t *sect = file + at + fixed + (size_t)s * each;
                uint8_t *segname = sect + SECT_SEGNAME;
                uint32_t flags = get32(sect + flags_at, swap);
                if ((flags & S_ATTR_DEBUG) != 0) {
                    continue;
                }
                if (ignoreseg != NULL && segname_is(segname, ignoreseg)) {
                    continue;
                }
                if (oldseg != NULL && !segname_is(segname, oldseg)) {
                    continue;
                }
                memset(segname, 0, SEGNAME_SIZE);
                memcpy(segname, newseg, strlen(newseg));
            }
        }
        at += cmdsize;
    }

    write_file(output, file, size);
    free(file);
    return 0;
}
