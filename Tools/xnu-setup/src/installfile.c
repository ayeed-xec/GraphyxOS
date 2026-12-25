// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

/*
 * installfile: copy one file into place atomically. xnu's build installs
 * headers and the kernel with it (makedefs/MakeInc.rule and MakeInc.kernel:
 * INSTALL, with INSTALL_FLAGS such as "-c -S -m 0444"): several make jobs may
 * install the same header at once, so the copy is written under a temporary
 * name beside the destination and renamed over it, and a reader sees either
 * the old file or the whole new one.
 *
 * usage: installfile [-c] [-S] [-m <mode>] <src> <dst>
 *
 *   -m <mode>  permission bits of the installed file, in octal
 *   -c, -S     accepted and ignored, as install(1) callers pass them
 *
 * The installed file gets the current time, not the source's, so that make
 * sees it as newer than what it was made from. Without -m it keeps the mode
 * mkstemp gave it (0600).
 *
 * This is our own implementation of the tool Apple ships in xnu's SETUP
 * directory. It takes the same options; the one difference is that <mode> is
 * octal only (Apple's goes through setmode(3) and also takes "u+w" forms,
 * which xnu's makefiles never pass). Exit statuses are those of sysexits.h,
 * as in the original.
 */

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sysexits.h>
#include <unistd.h>

static const char *progname = "installfile";

static void usage(void)
{
    fprintf(stderr, "usage: %s [-c] [-S] [-m <mode>] <src> <dst>\n", progname);
    exit(EX_USAGE);
}

__attribute__((noreturn)) static void die(int status, const char *what, const char *path)
{
    fprintf(stderr, "%s: %s(%s): %s\n", progname, what, path, strerror(errno));
    exit(status);
}

static bool parse_mode(const char *text, mode_t *mode)
{
    unsigned value = 0;
    if (*text == '\0') {
        return false;
    }
    for (const char *c = text; *c != '\0'; c++) {
        if (*c < '0' || *c > '7') {
            return false;
        }
        value = value * 8 + (unsigned)(*c - '0');
        if (value > 07777) {
            return false;
        }
    }
    *mode = (mode_t)value;
    return true;
}

int main(int argc, char *argv[])
{
    mode_t mode = 0;
    bool have_mode = false;
    int ch;

    while ((ch = getopt(argc, argv, "cSm:")) != -1) {
        switch (ch) {
        case 'c':
        case 'S':
            break;
        case 'm':
            if (!parse_mode(optarg, &mode)) {
                fprintf(stderr, "%s: unrecognized mode %s (octal only)\n", progname, optarg);
                exit(EX_USAGE);
            }
            have_mode = true;
            break;
        default:
            usage();
        }
    }
    if (argc - optind != 2) {
        usage();
    }
    const char *src = argv[optind];
    const char *dst = argv[optind + 1];

    int srcfd = open(src, O_RDONLY);
    if (srcfd < 0) {
        die(EX_NOINPUT, "open", src);
    }
    struct stat st;
    if (fstat(srcfd, &st) < 0) {
        die(EX_NOINPUT, "fstat", src);
    }
    if (!S_ISREG(st.st_mode)) {
        fprintf(stderr, "%s: %s is not a regular file\n", progname, src);
        exit(EX_USAGE);
    }

    char tmp[PATH_MAX];
    int n = snprintf(tmp, sizeof(tmp), "%s.XXXXXX", dst);
    if (n < 0 || (size_t)n >= sizeof(tmp)) {
        fprintf(stderr, "%s: %s: path too long\n", progname, dst);
        exit(EX_USAGE);
    }
    int dstfd = mkstemp(tmp);
    if (dstfd < 0) {
        die(EX_UNAVAILABLE, "mkstemp", tmp);
    }

    static char buffer[1 << 16];
    for (;;) {
        ssize_t got = read(srcfd, buffer, sizeof(buffer));
        if (got < 0) {
            int saved = errno;
            unlink(tmp);
            errno = saved;
            die(EX_UNAVAILABLE, "read", src);
        }
        if (got == 0) {
            break;
        }
        ssize_t done = 0;
        while (done < got) {
            ssize_t put = write(dstfd, buffer + done, (size_t)(got - done));
            if (put < 0) {
                int saved = errno;
                unlink(tmp);
                errno = saved;
                die(EX_UNAVAILABLE, "write", tmp);
            }
            done += put;
        }
    }

    /* The current time, explicitly: the data was written a moment ago, but a
     * zero-length file was never written to at all. */
    if (futimens(dstfd, NULL) < 0 || (have_mode && fchmod(dstfd, mode) < 0)) {
        int saved = errno;
        unlink(tmp);
        errno = saved;
        die(EX_UNAVAILABLE, have_mode ? "fchmod" : "futimens", tmp);
    }
    if (close(dstfd) < 0) {
        int saved = errno;
        unlink(tmp);
        errno = saved;
        die(EX_UNAVAILABLE, "close", tmp);
    }
    if (rename(tmp, dst) < 0) {
        int saved = errno;
        unlink(tmp);
        errno = saved;
        die(EX_NOINPUT, "rename", dst);
    }
    close(srcfd);
    return 0;
}
