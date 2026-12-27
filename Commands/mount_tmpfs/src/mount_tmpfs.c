/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * mount_tmpfs(8): mounts a file system that is kept in memory.
 *
 *   mount_tmpfs [-o options] [-i | -e] [-n max_nodes] [-s max_mem_size] directory
 */

#include <ctype.h>
#include <err.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/param.h>
#include <sysexits.h>
#include <unistd.h>

#include <tmpfs/tmpfs_mount.h>

/* The options of mount(8) that the kernel looks after itself. */
static const struct option {
    const char *name;
    int flag;
    int inverse; /* "no" before the name, or the name without its "no", clears the flag */
} options[] = {
    {"async", MNT_ASYNC, 1},
    {"noatime", MNT_NOATIME, 1},
    {"nobrowse", MNT_DONTBROWSE, 1},
    {"nodev", MNT_NODEV, 1},
    {"noexec", MNT_NOEXEC, 1},
    {"nofollow", MNT_NOFOLLOW, 0},
    {"noowners", MNT_IGNORE_OWNERSHIP, 1},
    {"nosuid", MNT_NOSUID, 1},
    {"rdonly", MNT_RDONLY, 1},
    {"ro", MNT_RDONLY, 0},
    {"strictatime", (int)MNT_STRICTATIME, 1},
    {"sync", MNT_SYNCHRONOUS, 1},
    {"union", MNT_UNION, 1},
    {"update", MNT_UPDATE, 0},
};

static void usage(void) __dead2;

static void usage(void)
{
    fprintf(stderr, "usage: mount_tmpfs [-o options] [-i | -e] [-n max_nodes] [-s max_mem_size] "
                    "directory\n");
    exit(EX_USAGE);
}

static int option_apply(const char *name, int flags)
{
    if (strcmp(name, "rw") == 0)
        return flags & ~MNT_RDONLY;
    for (size_t i = 0; i < sizeof(options) / sizeof(options[0]); i++) {
        const struct option *o = &options[i];

        if (strcmp(name, o->name) == 0)
            return flags | o->flag;
        if (o->inverse && ((strncmp(name, "no", 2) == 0 && strcmp(name + 2, o->name) == 0) ||
                           (strncmp(o->name, "no", 2) == 0 && strcmp(name, o->name + 2) == 0)))
            return flags & ~o->flag;
    }
    errx(EX_USAGE, "-o %s: option not supported", name);
}

static int options_read(char *list, int flags)
{
    char *name;

    while ((name = strsep(&list, ",")) != NULL) {
        if (*name != 0)
            flags = option_apply(name, flags);
    }
    return flags;
}

/* A number that is not 0, with k, m, g or t after it if it is a size. */
static uint64_t number_read(const char *text, int is_size)
{
    static const char units[] = "kmgt";
    unsigned long long value;
    const char *unit;
    char *end;

    errno = 0;
    value = strtoull(text, &end, 0);
    if (!isdigit((unsigned char)text[0]) || errno != 0 || value == 0)
        errx(EX_USAGE, "%s: not a valid number", text);
    if (is_size && *end != 0 && (unit = strchr(units, tolower((unsigned char)*end))) != NULL) {
        const int shift = 10 * (int)(unit - units + 1);

        if (value > ULLONG_MAX >> shift)
            errx(EX_USAGE, "%s: too large", text);
        value <<= shift;
        end++;
    }
    if (*end != 0)
        errx(EX_USAGE, "%s: not a valid number", text);
    return value;
}

int main(int argc, char **argv)
{
    struct tmpfs_mount_args args = {.version = TMPFS_MOUNT_VERSION};
    char directory[PATH_MAX];
    int flags = 0;
    int option;

    while ((option = getopt(argc, argv, "ein:o:s:")) != -1) {
        switch (option) {
        case 'e':
            args.flags |= TMPFS_MOUNT_CASE_SENSITIVE;
            break;
        case 'i':
            args.flags &= ~TMPFS_MOUNT_CASE_SENSITIVE;
            break;
        case 'n':
            args.max_nodes = number_read(optarg, 0);
            break;
        case 'o':
            flags = options_read(optarg, flags);
            break;
        case 's':
            args.max_bytes = number_read(optarg, 1);
            break;
        default:
            usage();
        }
    }
    argc -= optind;
    argv += optind;
    if (argc != 1)
        usage();
    if (realpath(argv[0], directory) == NULL)
        err(EX_NOINPUT, "%s", argv[0]);
    if (mount("tmpfs", directory, flags, &args) != 0)
        err(EX_OSERR, "%s", directory);
    return EX_OK;
}
