/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * newfs_apfs(8): makes an APFS container and a volume in it, or adds a volume to a container.
 *
 *   newfs_apfs [-b block-size] [-s volume-size | -q volume-quota -r volume-reserve]
 *              [-v volume-name] [-i | -e] [-U uid] [-G gid] [-R role] device
 *   newfs_apfs -C [-b block-size] device
 *   newfs_apfs -A [the options of a volume] device
 *
 * What it does not know how to do as macOS does it, it refuses: encryption, Fusion devices, a
 * volume id made from the role, the option "conformance", and formatting one volume again.
 */

#include <apfs/apfs.h>
#include <apfs/format.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sysexits.h>
#include <time.h>
#include <unistd.h>

#include "device.h"

#define FORMATTED_BY "newfs_apfs (GRAPHYX)"
#define ROOT_MODE 0755

/* What each letter gave on a Mac (probes Q.4): the case matters. */
static const struct {
    char letter;
    uint16_t role;
} roles[] = {
    {'s', 0x1},  {'r', 0x4},   {'v', 0x8},   {'b', 0x10},  {'i', 0x20},  {'d', 0x40},
    {'p', 0xc0}, {'h', 0x140}, {'k', 0x180}, {'S', 0x1c0}, {'D', 0x280},
};

__attribute__((format(printf, 2, 3), noreturn)) static void fail(int code, const char *format, ...)
{
    va_list args;

    fputs("newfs_apfs: ", stderr);
    va_start(args, format);
    vfprintf(stderr, format, args);
    va_end(args);
    fputc('\n', stderr);
    if (code == EX_USAGE)
        fputs("newfs_apfs: [-o options] [-b block-size] [[-s volume-size] | [-r volume-reserve] "
              "[-q volume-quota]] [-v volume-name] [-i | -e] [-U uid] [-G gid] "
              "[-E [-S passphrase | -W (empty password) ]] [-A | -C] [-F fusion] [-R role] [-D] "
              "[-w] [-x] [-T] [-c] [-a] device\n",
              stderr);
    exit(code);
}

/* A number of bytes, with k, m, g or t behind it for the powers of 1024. */
static uint64_t read_bytes(const char *s, int option)
{
    static const char units[] = "kmgt";
    char *end;
    unsigned long long n;
    unsigned int shift = 0;

    errno = 0;
    n = strtoull(s, &end, 10);
    if (*s < '0' || *s > '9' || errno != 0)
        fail(EX_USAGE, "invalid value for '-%c'", option);
    if (*end != '\0') {
        const char *unit = strchr(units, *end | 0x20);

        if (unit == NULL || end[1] != '\0')
            fail(EX_USAGE, "invalid value for '-%c'", option);
        shift = 10u * (unsigned int)(unit - units + 1);
    }
    if (n > (unsigned long long)INT64_MAX >> shift)
        fail(EX_USAGE, "invalid value for '-%c'", option);
    return n << shift;
}

static uint32_t read_id(const char *s, int option)
{
    char *end;
    unsigned long long n;

    errno = 0;
    n = strtoull(s, &end, 10);
    if (*s < '0' || *s > '9' || *end != '\0' || errno != 0 || n > UINT32_MAX)
        fail(EX_USAGE, "invalid value for '-%c'", option);
    return (uint32_t)n;
}

static uint16_t read_role(const char *s)
{
    for (size_t i = 0; i < sizeof(roles) / sizeof(roles[0]); i++) {
        if (s[0] == roles[i].letter && s[1] == '\0')
            return roles[i].role;
    }
    /* Apple's tool takes these, but made no volume with them alone. */
    if (s[0] != '\0' && strchr("aenoux", s[0]) != NULL && s[1] == '\0')
        fail(EX_UNAVAILABLE, "the role '%s' is not supported", s);
    fail(EX_USAGE, "invalid value for '-R'");
}

/* A random UUID (RFC 9562, version 4). */
static void make_uuid(uint8_t uuid[16])
{
    const int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);

    if (fd < 0 || read(fd, uuid, 16) != 16)
        fail(EX_OSERR, "/dev/urandom: %s", strerror(errno));
    close(fd);
    uuid[6] = (uint8_t)((uuid[6] & 0x0f) | 0x40);
    uuid[8] = (uint8_t)((uuid[8] & 0x3f) | 0x80);
}

static uint64_t now(void)
{
    struct timespec t;

    if (clock_gettime(CLOCK_REALTIME, &t) != 0 || t.tv_sec < 0)
        return 0;
    return (uint64_t)t.tv_sec * 1000000000u + (uint64_t)t.tv_nsec;
}

/* The errno that says the same as an error of the library. */
static int as_errno(int rc)
{
    switch (rc) {
    case APFS_ERR_NOSPACE:
        return ENOSPC;
    case APFS_ERR_NOMEM:
        return ENOMEM;
    case APFS_ERR_NAMETOOLONG:
        return ENAMETOOLONG;
    case APFS_ERR_OVERFLOW:
        return ENFILE;
    case APFS_ERR_INVAL:
        return EINVAL;
    case APFS_ERR_UNSUPPORTED:
        return ENOTSUP;
    default:
        return EIO;
    }
}

__attribute__((noreturn)) static void fail_volume(const char *device, int rc)
{
    if (rc == APFS_ERR_OVERFLOW)
        fail(EX_CANTCREAT,
             "unable to format volume inside %s: the container has no place for "
             "another volume",
             device);
    fail(EX_CANTCREAT, "unable to format volume inside %s: %s", device, strerror(as_errno(rc)));
}

static struct apfs_writer *make_container(struct device *d, uint32_t block_size)
{
    struct apfs_container_options o = {.block_size = block_size, .blocks = d->bytes / block_size};
    struct apfs_writer *w;
    int rc;

    make_uuid(o.uuid);
    rc = apfs_container_create(&d->host, &o, &w);
    if (rc != APFS_ERR_OK)
        fail(EX_CANTCREAT, "unable to format %s: %s", d->name,
             rc == APFS_ERR_INVAL ? "the device is too small, or too large"
                                  : strerror(as_errno(rc)));
    return w;
}

static struct apfs_writer *open_container(struct device *d)
{
    struct apfs_writer *w;
    const int rc = apfs_writer_open(&d->host, &w);

    if (rc == APFS_ERR_UNSUPPORTED)
        fail(EX_UNAVAILABLE, "%s has something in it that this version cannot write", d->name);
    if (rc != APFS_ERR_OK)
        fail(EX_NOINPUT, "%s is not an APFS container", d->name);
    return w;
}

int main(int argc, char **argv)
{
    struct apfs_volume_options volume = {
        .name = "untitled",
        .formatted_by = FORMATTED_BY,
        .mode = ROOT_MODE,
        .owner = getuid(),
        .group = getgid(),
    };
    static struct device device;
    char name[PATH_MAX];
    uint64_t block_size = 4096;
    uint64_t size = 0, quota = 0, reserve = 0;
    int add = 0, container_only = 0;
    struct apfs_writer *w;
    struct apfs_txn *t;
    uint32_t index;
    int option, rc;

    opterr = 0;
    while ((option = getopt(argc, argv, ":o:b:s:r:q:v:ieU:G:ES:WACF:R:DwxTca")) != -1) {
        switch (option) {
        case 'b':
            block_size = read_bytes(optarg, option);
            if (block_size < 4096 || block_size > 65536 || (block_size & (block_size - 1)) != 0)
                fail(EX_USAGE, "invalid value for '-b'");
            break;
        case 's':
            size = read_bytes(optarg, option);
            break;
        case 'q':
            quota = read_bytes(optarg, option);
            break;
        case 'r':
            reserve = read_bytes(optarg, option);
            break;
        case 'v':
            volume.name = optarg;
            break;
        case 'i':
            volume.case_sensitive = 0;
            break;
        case 'e':
            volume.case_sensitive = 1;
            break;
        case 'U':
            volume.owner = read_id(optarg, option);
            break;
        case 'G':
            volume.group = read_id(optarg, option);
            break;
        case 'A':
            add = 1;
            break;
        case 'C':
            container_only = 1;
            break;
        case 'R':
            volume.role = read_role(optarg);
            break;
        case 'w': /* a volume needs nothing to be published before it can be mounted */
            break;
        case 'o':
            if (strcmp(optarg, "conformance") != 0)
                fail(EX_USAGE, "unrecognized option '%s'", optarg);
            fail(EX_UNAVAILABLE, "option '-o conformance' is not supported");
        case 'E':
        case 'S':
        case 'W':
            fail(EX_UNAVAILABLE, "encrypted volumes are not supported");
        case 'F':
            fail(EX_UNAVAILABLE, "Fusion devices are not supported");
        case 'D':
        case 'x':
        case 'T':
        case 'c':
        case 'a':
            fail(EX_UNAVAILABLE, "option '-%c' is not supported", option);
        case ':':
            fail(EX_USAGE, "missing value for '-%c'", optopt);
        default:
            fail(EX_USAGE, "unknown option '-%c'", optopt);
        }
    }
    if (optind == argc)
        fail(EX_USAGE, "missing argument");
    if (optind + 1 != argc)
        fail(EX_USAGE, "too many arguments");
    if (add && container_only)
        fail(EX_USAGE, "options '-A' and '-C' cannot be used together");
    if (size != 0 && (quota != 0 || reserve != 0))
        fail(EX_USAGE, "option '-s' cannot be used with '-q' or '-r'");
    if (size != 0)
        quota = reserve = size;
    if (quota != 0 && quota < reserve)
        fail(EX_USAGE, "quota must be larger than reserve");
    if (volume.name[0] == '\0' || strlen(volume.name) >= APFS_VOLUME_NAME_BYTES ||
        apfs_name_hash_utf8((const uint8_t *)volume.name, (uint32_t)strlen(volume.name), 0,
                            &index) != APFS_ERR_OK)
        fail(EX_USAGE, "invalid value for '-v'");

    device_name(name, argv[optind]);
    if (device_mounted(name) != DEVICE_FREE)
        fail(EX_NOINPUT, "%s is mounted", name);
    if (device_open(&device, name, 1) != 0) {
        if (errno == EISDIR)
            fail(EX_NOINPUT, "%s: %s", name, strerror(errno));
        fail(EX_NOINPUT, "unable to open %s: %s", name, strerror(errno));
    }
    w = add ? open_container(&device) : make_container(&device, (uint32_t)block_size);
    if (!container_only) {
        block_size = device.host.block_size;
        volume.quota = (quota + block_size - 1) / block_size;
        volume.reserve = (reserve + block_size - 1) / block_size;
        volume.time = now();
        make_uuid(volume.uuid);
        rc = apfs_txn_begin(w, &t);
        if (rc == APFS_ERR_OK)
            rc = apfs_volume_create(t, &volume, &index);
        if (rc == APFS_ERR_OK)
            rc = apfs_txn_commit(t);
        if (rc != APFS_ERR_OK)
            fail_volume(name, rc);
    }
    /* It makes a container of what is there. One that is there already keeps its own: it says only
       where the checkpoints are, and a write that is cut short would lose all of them. */
    rc = add ? APFS_ERR_OK : apfs_writer_write_block0(w);
    if (rc != APFS_ERR_OK)
        fail(EX_IOERR, "%s: %s", name, strerror(as_errno(rc)));
    apfs_writer_close(w);
    device_close(&device);
    return EX_OK;
}
