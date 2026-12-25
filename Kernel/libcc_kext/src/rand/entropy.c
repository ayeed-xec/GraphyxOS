/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Entropy for the DRBGs, from getrandom(2) where the platform has it and
 * from /dev/urandom otherwise. Every draw is checked to fill the whole
 * buffer; a short read is a failure, not a reason to return less entropy.
 */

#if defined(KERNEL) || defined(__KERNEL__) || defined(CCGLUE_FREESTANDING)

/*
 * Neither the kernel nor the freestanding corecrypto dylib has getrandom(2) or
 * /dev/urandom: XNU supplies entropy to the DRBG through its own callback, and
 * the dylib has no libSystem behind it. The translation unit compiles to a
 * declaration only, which lets both freestanding link gates compile and link
 * every unit without a POSIX header (Tools/ci/check-freestanding-link.sh,
 * Tools/ci/check-libcorecrypto-link.sh).
 */
typedef int ccentropy_userspace_only;

#else

#include <corecrypto/ccentropy.h>

#include <corecrypto/cc.h>

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>

#if defined(__linux__) || defined(__FreeBSD__) || defined(__DragonFly__)
#include <sys/random.h>
#define CCENTROPY_HAVE_GETRANDOM 1
#endif

#ifndef O_CLOEXEC
#define O_CLOEXEC 0
#endif

static int read_full(int fd, unsigned char *buf, size_t len)
{
    size_t done = 0;

    while (done < len) {
        ssize_t n = read(fd, buf + done, len - done);

        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }
        if (n == 0) {
            return -1;
        }
        done += (size_t)n;
    }
    return 0;
}

static int urandom_get(unsigned char *buf, size_t len)
{
    int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    int ret;

    if (fd < 0) {
        return -1;
    }
    ret = read_full(fd, buf, len);
    (void)close(fd);
    return ret;
}

#ifdef CCENTROPY_HAVE_GETRANDOM
static int getrandom_get(unsigned char *buf, size_t len)
{
    size_t done = 0;

    while (done < len) {
        ssize_t n = getrandom(buf + done, len - done, 0);

        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }
        if (n == 0) {
            return -1;
        }
        done += (size_t)n;
    }
    return 0;
}
#endif

int ccentropy_init(void)
{
    unsigned char probe = 0;

#ifdef CCENTROPY_HAVE_GETRANDOM
    if (getrandom_get(&probe, sizeof(probe)) == 0) {
        return 0;
    }
#endif
    if (urandom_get(&probe, sizeof(probe)) == 0) {
        return 0;
    }
    return -1;
}

int ccentropy_get(void *buf, size_t len)
{
    if (len == 0) {
        return 0;
    }
    if (buf == NULL) {
        return -1;
    }

#ifdef CCENTROPY_HAVE_GETRANDOM
    if (getrandom_get(buf, len) == 0) {
        return 0;
    }
#endif
    return urandom_get(buf, len);
}

int ccentropy_selftest(void)
{
    unsigned char first[32];
    unsigned char second[32];
    int ret = -1;

    if (ccentropy_init() != 0) {
        return -1;
    }
    if (ccentropy_get(first, sizeof(first)) != 0) {
        goto out;
    }
    if (ccentropy_get(second, sizeof(second)) != 0) {
        goto out;
    }
    if (memcmp(first, second, sizeof(first)) != 0) {
        ret = 0;
    }

out:
    cc_clear(sizeof(first), first);
    cc_clear(sizeof(second), second);
    return ret;
}

#endif /* KERNEL || __KERNEL__ */
