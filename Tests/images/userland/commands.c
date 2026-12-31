/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * ls -le with a named ACL entry, dd's human-readable summary, grep on gzip,
 * bzip2 and xz files, which processes sh leaves out or keeps (ADR-194), and newfs_apfs
 * and fsck_apfs on a file.
 */

#include "check.h"

#include <bzlib.h>
#include <errno.h>
#include <fcntl.h>
#include <lzma.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/acl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <zlib.h>

struct result {
    int status;
    char out[4096];
    size_t len;
};

static void run(char *const argv[], struct result *r)
{
    int fds[2];
    pid_t child;

    r->status = -1;
    r->len = 0;
    r->out[0] = '\0';
    if (pipe(fds) != 0)
        return;
    fflush(stdout);
    child = fork();
    if (child == 0) {
        close(fds[0]);
        dup2(fds[1], 1);
        dup2(fds[1], 2);
        close(fds[1]);
        execv(argv[0], argv);
        _exit(127);
    }
    close(fds[1]);
    if (child < 0) {
        close(fds[0]);
        return;
    }
    for (;;) {
        ssize_t n = read(fds[0], r->out + r->len, sizeof(r->out) - 1 - r->len);
        if (n <= 0)
            break;
        r->len += (size_t)n;
        if (r->len == sizeof(r->out) - 1)
            break;
    }
    r->out[r->len] = '\0';
    close(fds[0]);
    if (waitpid(child, &r->status, 0) != child)
        r->status = -1;
    else if (WIFEXITED(r->status))
        r->status = WEXITSTATUS(r->status);
}

static int write_file(const char *path, const void *data, size_t len)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0)
        return -1;
    size_t done = 0;
    while (done < len) {
        ssize_t n = write(fd, (const char *)data + done, len - done);
        if (n <= 0) {
            close(fd);
            return -1;
        }
        done += (size_t)n;
    }
    return close(fd);
}

static void check_acl(void)
{
    const char *path = "/private/tmp/commands-acl";
    acl_t acl;
    struct result r;
    char *ls_argv[] = {"/bin/ls", "-le", (char *)path, NULL};

    CHECK(write_file(path, "acl\n", 4) == 0);
    acl = acl_from_text("!#acl 1\n"
                        "user::root::allow:read\n"
                        "group::wheel::deny:write\n");
    CHECK(acl != NULL);
    if (acl != NULL) {
        CHECK(acl_set_file(path, ACL_TYPE_EXTENDED, acl) == 0);
        acl_free(acl);
    }
    run(ls_argv, &r);
    CHECK(r.status == 0);
    CHECK(strstr(r.out, " 0: user:root allow read\n") != NULL);
    CHECK(strstr(r.out, " 1: group:wheel deny write\n") != NULL);
    unlink(path);
}

static void check_dd(void)
{
    char data[4096];
    const char *in = "/private/tmp/commands-dd-in";
    const char *out = "/private/tmp/commands-dd-out";
    struct result r;
    char *dd_argv[] = {"/bin/dd",
                       "if=/private/tmp/commands-dd-in",
                       "of=/private/tmp/commands-dd-out",
                       "bs=4k",
                       "count=1",
                       NULL};
    char *ls_argv[] = {"/bin/ls", "-lh", (char *)out, NULL};

    memset(data, 'd', sizeof(data));
    CHECK(write_file(in, data, sizeof(data)) == 0);
    run(dd_argv, &r);
    CHECK(r.status == 0);
    CHECK(strstr(r.out, "4096 bytes transferred in ") != NULL);
    run(ls_argv, &r);
    CHECK(r.status == 0);
    CHECK(strstr(r.out, " 4.0K ") != NULL);
    unlink(in);
    unlink(out);
}

/* grep reads a compressed file with the option for its format, as macOS's
 * zgrep, bzgrep and xzgrep do by their names. */
static void check_grep_format(const char *path, int format)
{
    static char *const options[] = {"-Z", "-J", "-X"};
    static const char text[] = "alpha\nneedle-line\nomega\n";
    struct result r;
    int err;
    char *grep_argv[] = {"/usr/bin/grep", options[format], "needle", (char *)path, NULL};
    char *miss_argv[] = {"/usr/bin/grep", options[format], "absent", (char *)path, NULL};

    if (format == 0) {
        gzFile gz = gzopen(path, "wb");
        CHECK(gz != NULL);
        if (gz != NULL) {
            CHECK(gzwrite(gz, text, (unsigned)(sizeof(text) - 1)) == (int)(sizeof(text) - 1));
            CHECK(gzclose(gz) == Z_OK);
        }
    }
    else if (format == 1) {
        FILE *fp = fopen(path, "wb");
        BZFILE *bz;
        CHECK(fp != NULL);
        if (fp != NULL) {
            bz = BZ2_bzWriteOpen(&err, fp, 9, 0, 0);
            CHECK(err == BZ_OK && bz != NULL);
            if (bz != NULL) {
                BZ2_bzWrite(&err, bz, (void *)text, (int)(sizeof(text) - 1));
                CHECK(err == BZ_OK);
                BZ2_bzWriteClose(&err, bz, 0, NULL, NULL);
                CHECK(err == BZ_OK);
            }
            fclose(fp);
        }
    }
    else {
        uint8_t out[256];
        size_t out_pos = 0;
        lzma_ret ret = lzma_easy_buffer_encode(6, LZMA_CHECK_CRC64, NULL, (const uint8_t *)text,
                                               sizeof(text) - 1, out, &out_pos, sizeof(out));
        CHECK(ret == LZMA_OK);
        CHECK(write_file(path, out, out_pos) == 0);
    }

    run(grep_argv, &r);
    CHECK(r.status == 0);
    CHECK(strcmp(r.out, "needle-line\n") == 0);
    run(miss_argv, &r);
    CHECK(r.status == 1);
    unlink(path);
}

/* execution/fork1.0 and fork2.0 of the sh suite, with the names macOS's ps
 * prints for comm: argv[0], where FreeBSD's prints the name of the file. */
static void check_forks(void)
{
    static const struct {
        const char *script, *want;
    } cases[] = {
        {"ps -p $$ -o comm=", "ps"},
        {"ps -p $$ -o comm=; :", "/bin/sh"},
        {"(/bin/sleep 5)& sleep 0.5; ps -p $! -o comm=; kill $!", "/bin/sleep"},
        {"{ trap 'echo trapped' EXIT; (/usr/bin/true); } & wait", "trapped"},
    };

    setenv("PATH", "/usr/bin:/bin", 1);
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        struct result r;
        char *argv[] = {"/bin/sh", "-c", (char *)cases[i].script, NULL};

        run(argv, &r);
        r.out[strcspn(r.out, " \n")] = '\0';
        CHECK(r.status == 0);
        CHECK(strcmp(r.out, cases[i].want) == 0);
        if (strcmp(r.out, cases[i].want) != 0)
            printf("commands: %s: %s\n", cases[i].script, r.out);
    }
}

/* newfs_apfs on a file, and what fsck_apfs says of it before and after damage. */
static void check_apfs(void)
{
    static const char junk[16] = "not a superblock";
    char image[] = "/private/tmp/commands-apfs";
    char *newfs[] = {"/sbin/newfs_apfs", "-v", "Guest", image, NULL};
    char *fsck[] = {"/sbin/fsck_apfs", "-n", image, NULL};
    struct result r;
    int fd = open(image, O_RDWR | O_CREAT | O_TRUNC, 0644);

    CHECK(fd >= 0 && ftruncate(fd, 8 << 20) == 0);
    run(fsck, &r);
    CHECK(r.status == 8);
    run(newfs, &r);
    CHECK(r.status == 0 && r.len == 0);
    run(fsck, &r);
    CHECK(r.status == 0);
    CHECK(strstr(r.out, "The volume Guest was formatted by newfs_apfs (GRAPHYX)") != NULL);
    CHECK(strstr(r.out, "** The container /private/tmp/commands-apfs appears to be OK.") != NULL);
    CHECK(fd >= 0 && pwrite(fd, junk, sizeof(junk), 0) == (ssize_t)sizeof(junk));
    run(fsck, &r);
    CHECK(r.status == 8);
    CHECK(strstr(r.out, "Container superblock is invalid.") != NULL);
    close(fd);
    unlink(image);
}

int main(void)
{
    check_forks();
    check_apfs();
    check_acl();
    check_dd();
    check_grep_format("/private/tmp/commands-grep.gz", 0);
    check_grep_format("/private/tmp/commands-grep.bz2", 1);
    check_grep_format("/private/tmp/commands-grep.xz", 2);
    return finish("commands");
}
