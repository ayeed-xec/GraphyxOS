/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * launchd_state as a process with pipes, on real files in a directory of its own. The
 * umask, links, FIFOs, cut input, SIGKILL at any time and two writers at once.
 */

#include "check.h"
#include "state_file.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define FILE_MAX (1024u * 1024u)
#define NAME "disabled.plist"

static const char *program;
static char directory[1024];

static char *path_of(const char *name)
{
    static char paths[4][1200];
    static unsigned next;
    char *path = paths[next++ % 4];

    snprintf(path, sizeof(paths[0]), "%s/%s", directory, name);
    return path;
}

struct process {
    pid_t pid;
    int in, out;
};

static struct process start(const char *const *arguments)
{
    struct process process;
    int in[2], out[2];
    char *argv[8] = {(char *)(uintptr_t)program};

    for (int i = 0; arguments[i] != NULL; i++) {
        argv[i + 1] = (char *)(uintptr_t)arguments[i];
    }
    if (pipe2(in, O_CLOEXEC) != 0 || pipe2(out, O_CLOEXEC) != 0) {
        abort();
    }
    process.pid = fork();
    if (process.pid < 0) {
        abort();
    }
    if (process.pid == 0) {
        alarm(60); /* one that hangs is a failure and does not hold up the suite */
        dup2(in[0], 0);
        dup2(out[1], 1);
        execv(program, argv);
        _exit(127);
    }
    close(in[0]);
    close(out[1]);
    process.in = in[1];
    process.out = out[0];
    return process;
}

/* The error that the exit status stands for, or 1000 and the signal. */
static int finish(struct process process)
{
    int status = 0;

    while (waitpid(process.pid, &status, 0) < 0) {
        if (errno != EINTR) {
            abort();
        }
    }
    return WIFEXITED(status) ? state_error_of_exit(WEXITSTATUS(status)) : 1000 + WTERMSIG(status);
}

/* Every error comes back as itself, and what no error says is one about the disk. */
static void test_exit_status(void)
{
    static const int whole[] = {0, ENOENT, EPERM, EFBIG, EIO, EROFS, ENOSPC, EAGAIN, ETIMEDOUT};

    for (size_t i = 0; i < sizeof(whole) / sizeof(whole[0]); i++) {
        CHECK_INT(state_error_of_exit(state_exit_of_error(whole[i])), whole[i]);
        CHECK(state_exit_of_error(whole[i]) != 1);
    }
    CHECK_INT(state_error_of_exit(1), EIO);
    CHECK_INT(state_error_of_exit(ENOENT), EIO);
    CHECK_INT(state_error_of_exit(EFBIG), EIO);
    CHECK_INT(state_error_of_exit(127), EIO);
    CHECK_INT(state_error_of_exit(255), EIO);
    CHECK_INT(state_exit_of_error(-1), EIO);
    CHECK_INT(state_exit_of_error(4000), EIO);
}

static void send_bytes(int fd, const void *bytes, size_t length)
{
    const char *at = bytes;

    while (length != 0) {
        ssize_t n = write(fd, at, length);

        if (n < 0) {
            return; /* it went away; its status says why */
        }
        at += n;
        length -= (size_t)n;
    }
}

static void send_length(int fd, uint64_t length)
{
    unsigned char header[8];

    for (int i = 0; i < 8; i++) {
        header[i] = (unsigned char)(length >> (56 - 8 * i));
    }
    send_bytes(fd, header, sizeof(header));
}

/* says is the length in front of the bytes. */
static int run_write(const char *name, const void *bytes, size_t length, uint64_t says, bool aside)
{
    struct process process = start((const char *[]){"write", name, aside ? "aside" : NULL, NULL});
    char byte;

    send_length(process.in, says);
    send_bytes(process.in, bytes, length);
    close(process.in);
    CHECK_INT(read(process.out, &byte, 1), 0);
    close(process.out);
    return finish(process);
}

static int put(const char *name, const char *text)
{
    return run_write(name, text, strlen(text), strlen(text), false);
}

static int run_read(const char *name, char *bytes, size_t *length)
{
    struct process process = start((const char *[]){"read", name, NULL});
    ssize_t n;

    close(process.in);
    *length = 0;
    while (*length < FILE_MAX + 1 &&
           (n = read(process.out, bytes + *length, FILE_MAX + 1 - *length)) > 0) {
        *length += (size_t)n;
    }
    close(process.out);
    return finish(process);
}

static char *big; /* FILE_MAX + 1 bytes */

static bool has(const char *name, const char *text)
{
    size_t length = 0;

    return run_read(name, big, &length) == 0 && length == strlen(text) &&
           memcmp(big, text, length) == 0;
}

static int read_status(const char *name)
{
    size_t length = 0;
    int status = run_read(name, big, &length);

    CHECK(status == 0 || length == 0);
    return status;
}

static mode_t mode_of(const char *path)
{
    struct stat st;

    return lstat(path, &st) == 0 ? st.st_mode : 0;
}

static bool exists(const char *name)
{
    struct stat st;

    return lstat(path_of(name), &st) == 0;
}

static void test_first(void)
{
    mode_t mask;

    CHECK_INT(read_status(NAME), ENOENT);
    CHECK_INT(mode_of(directory), 0); /* a read makes nothing */
    mask = umask(077);
    CHECK_INT(put(NAME, "one"), 0);
    umask(0);
    CHECK_INT(put("disabled.501.plist", "user"), 0);
    umask(mask);
    CHECK_INT(mode_of(directory), S_IFDIR | 0755);
    CHECK_INT(mode_of(path_of(NAME)), S_IFREG | 0644);
    CHECK_INT(mode_of(path_of("disabled.501.plist")), S_IFREG | 0644);
    CHECK(has(NAME, "one"));
    CHECK(has("disabled.501.plist", "user"));
    CHECK_INT(read_status("disabled.502.plist"), ENOENT);
    CHECK_INT(put(NAME, "two"), 0);
    CHECK(has(NAME, "two"));
    CHECK_INT(run_write(NAME, "three", 5, 5, true), 0);
    CHECK(has(NAME, "three"));
    CHECK(exists(NAME ".damaged"));
}

static void test_arguments(void)
{
    static const char *const names[] = {
        "",
        "plist",
        "disabled",
        "disabled.",
        "disabled..plist",
        "disabled.plist.",
        "disabled.plist/",
        "disabled.plist.damaged",
        "disabled.x.plist",
        "disabled.-1.plist",
        "disabled.+1.plist",
        "disabled.01.plist",
        "disabled.00.plist",
        "disabled. 1.plist",
        "disabled.1.2.plist",
        "disabled.1plist",
        "disabled.4294967295.plist",
        "disabled.18446744073709551617.plist",
        "disabled.1/../../x.plist",
        "../disabled.plist",
        "/etc/passwd",
        "disabled.1.plistx",
    };
    static const char *const lines[][5] = {
        {NULL},
        {"read", NULL},
        {"read", NAME, "aside", NULL},
        {"remove", NAME, NULL},
        {"", NAME, NULL},
        {"write", NAME, "", NULL},
        {"write", NAME, "besides", NULL},
        {"write", NAME, "aside", "aside", NULL},
    };

    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        CHECK_INT(read_status(names[i]), EINVAL);
        CHECK_INT(put(names[i], "x"), EINVAL);
    }
    for (size_t i = 0; i < sizeof(lines) / sizeof(lines[0]); i++) {
        struct process process = start(lines[i]);

        close(process.in);
        close(process.out);
        CHECK_INT(finish(process), EINVAL);
    }
    CHECK_INT(put("disabled.0.plist", "x"), 0);
    CHECK_INT(put("disabled.4294967294.plist", "x"), 0);
}

static void test_input(void)
{
    static const char text[] = "a content of some length";
    const size_t length = sizeof(text) - 1;

    CHECK_INT(put(NAME, "before"), 0);
    for (size_t cut = 0; cut < length; cut++) {
        CHECK_INT(run_write(NAME, text, cut, length, false), EPIPE);
    }
    for (size_t cut = 0; cut < 8; cut++) {
        struct process process = start((const char *[]){"write", NAME, NULL});

        send_bytes(process.in, "\0\0\0\0\0\0\0", cut);
        close(process.in);
        close(process.out);
        CHECK_INT(finish(process), EPIPE);
    }
    CHECK_INT(run_write(NAME, text, length, length - 1, false), EINVAL);
    CHECK_INT(run_write(NAME, "", 0, 0, false), EINVAL);
    CHECK_INT(run_write(NAME, text, length, FILE_MAX + 1, false), EFBIG);
    CHECK_INT(run_write(NAME, text, length, UINT64_MAX, false), EFBIG);
    CHECK(has(NAME, "before"));

    /* Bytes that come one by one are the same file. */
    {
        struct process process = start((const char *[]){"write", NAME, NULL});

        send_length(process.in, length);
        for (size_t i = 0; i < length; i++) {
            send_bytes(process.in, text + i, 1);
            usleep(200);
        }
        close(process.in);
        close(process.out);
        CHECK_INT(finish(process), 0);
    }
    CHECK(has(NAME, text));
}

static void test_big(void)
{
    char *content = malloc(FILE_MAX);
    size_t length = 0;
    uint32_t seed = 7;
    struct process process;
    char byte;

    if (content == NULL) {
        abort();
    }
    for (size_t i = 0; i < FILE_MAX; i++) {
        content[i] = (char)next_random(&seed);
    }
    CHECK_INT(run_write(NAME, content, FILE_MAX, FILE_MAX, false), 0);
    CHECK_INT(run_read(NAME, big, &length), 0);
    CHECK_INT(length, FILE_MAX);
    CHECK(memcmp(big, content, FILE_MAX) == 0);
    free(content);

    /* Who reads goes away in the middle: that is no success. */
    process = start((const char *[]){"read", NAME, NULL});
    close(process.in);
    CHECK_INT(read(process.out, &byte, 1), 1);
    close(process.out);
    CHECK_INT(finish(process), EPIPE);

    CHECK_INT(truncate(path_of(NAME), FILE_MAX + 1), 0);
    CHECK_INT(read_status(NAME), EFBIG);
}

/* Each of these is not taken, and set aside with the next write. */
static void test_odd_files(void)
{
    const char *path = path_of(NAME);
    char damaged[1200];

    snprintf(damaged, sizeof(damaged), "%s.damaged", path);
    CHECK_INT(put("disabled.7.plist", "target"), 0);
    for (int kind = 0; kind < 5; kind++) {
        mode_t type = S_IFREG;

        CHECK_INT(unlink(path), 0);
        (void)unlink(damaged);
        switch (kind) {
        case 0:
            type = S_IFLNK;
            CHECK_INT(symlink("disabled.7.plist", path), 0);
            break;
        case 1:
            type = S_IFIFO;
            CHECK_INT(mkfifo(path, 0644), 0);
            break;
        case 2:
            CHECK_INT(put(NAME, "x"), 0);
            CHECK_INT(chmod(path, 0664), 0);
            break;
        case 3:
            type = S_IFDIR;
            CHECK_INT(mkdir(path, 0755), 0);
            break;
        default:
            CHECK_INT(put(NAME, "x"), 0);
            if (geteuid() == 0) {
                CHECK_INT(chown(path, 1, 0), 0);
            }
            else {
                CHECK_INT(chmod(path, 0646), 0);
            }
            break;
        }
        CHECK_INT(read_status(NAME), EPERM);
        CHECK_INT(run_write(NAME, "good", 4, 4, true), 0);
        CHECK(has(NAME, "good"));
        CHECK_INT(mode_of(damaged) & S_IFMT, type);
        if (type == S_IFDIR) {
            CHECK_INT(rmdir(damaged), 0);
        }
    }
    CHECK_INT(unlink(path_of(NAME ".damaged")), 0);
    if (exists("disabled.7.plist")) {
        CHECK(has("disabled.7.plist", "target"));
    }

    CHECK_INT(chmod(directory, 0775), 0);
    CHECK_INT(read_status(NAME), EPERM);
    CHECK_INT(put(NAME, "worse"), EPERM);
    CHECK_INT(chmod(directory, 0755), 0);
    CHECK(has(NAME, "good"));
}

/* A link that somebody made does not take the file away. */
static void test_links(void)
{
    char other[1200];

    snprintf(other, sizeof(other), "%s/../link", directory);
    CHECK_INT(put(NAME, "linked"), 0);
    CHECK_INT(link(path_of(NAME), other), 0);
    CHECK(has(NAME, "linked"));
    CHECK_INT(put(NAME, "next"), 0);
    CHECK(has(NAME, "next"));
    CHECK_INT(unlink(other), 0);
}

static size_t count_names(const char *part)
{
    DIR *entries = opendir(directory);
    const struct dirent *entry;
    size_t count = 0;

    if (entries == NULL) {
        abort();
    }
    while ((entry = readdir(entries)) != NULL) {
        count += strstr(entry->d_name, part) != NULL;
    }
    closedir(entries);
    return count;
}

static size_t leftovers(void)
{
    return count_names(".new-");
}

/* What has the second name already does not stop a write. */
static void test_second_name(void)
{
    char damaged[1200];
    char inside[1300];

    snprintf(damaged, sizeof(damaged), "%s", path_of(NAME ".damaged"));
    snprintf(inside, sizeof(inside), "%s/file", damaged);
    for (int kind = 0; kind < 5; kind++) {
        size_t moved = count_names(".damaged-");

        CHECK_INT(put(NAME, "bad"), 0);
        switch (kind) {
        case 0:
            CHECK_INT(mkdir(damaged, 0755), 0);
            break;
        case 1:
            CHECK_INT(mkdir(damaged, 0755), 0);
            CHECK_INT(mkdir(inside, 0755), 0);
            break;
        case 2:
            CHECK_INT(symlink("nowhere", damaged), 0);
            break;
        case 3:
            CHECK_INT(mkfifo(damaged, 0644), 0);
            break;
        default:
            /* The bad one is a directory, and the second name is that of a file. */
            CHECK_INT(rename(path_of(NAME), damaged), 0);
            CHECK_INT(mkdir(path_of(NAME), 0755), 0);
            break;
        }
        CHECK_INT(run_write(NAME, "good", 4, 4, true), 0);
        CHECK(has(NAME, "good"));
        CHECK_INT(mode_of(damaged) & S_IFMT, kind == 4 ? S_IFDIR : S_IFREG);
        CHECK_INT(count_names(".damaged-"), moved + (kind < 2 || kind == 4));
        CHECK_INT(leftovers(), 0);
        CHECK_INT(kind == 4 ? rmdir(damaged) : unlink(damaged), 0);
    }
}

static void test_killed(void)
{
    uint32_t seed = 0x51ed270bu;
    char texts[2][4096];
    int now = 0;
    int killed = 0;

    for (int i = 0; i < 2; i++) {
        memset(texts[i], 'A' + i, sizeof(texts[i]));
        texts[i][sizeof(texts[i]) - 1] = '\0';
    }
    CHECK_INT(put(NAME, texts[0]), 0);
    for (int round = 0; round < 80; round++) {
        struct process process = start((const char *[]){"write", NAME, NULL});
        const size_t length = strlen(texts[0]);
        int status;

        send_length(process.in, length);
        send_bytes(process.in, texts[1 - now], length);
        close(process.in);
        usleep(next_random(&seed) % 6000);
        kill(process.pid, SIGKILL);
        close(process.out);
        status = finish(process);
        CHECK(status == 0 || status == 1000 + SIGKILL);
        killed += status != 0;
        if (has(NAME, texts[1 - now])) {
            now = 1 - now;
        }
        else {
            CHECK(status != 0 && has(NAME, texts[now]));
        }
        CHECK(leftovers() <= 1);
    }
    CHECK(killed > 0);
    CHECK_INT(put(NAME, "end"), 0);
    CHECK_INT(leftovers(), 0);
}

/* launchd never does this, but a writer that it took for dead can still be there. */
static void test_two_writers(void)
{
    static char texts[2][200000];

    for (int i = 0; i < 2; i++) {
        memset(texts[i], 'P' + i, sizeof(texts[i]) - 1);
    }
    for (int round = 0; round < 20; round++) {
        struct process both[2];
        int good = 0;

        for (int i = 0; i < 2; i++) {
            both[i] = start((const char *[]){"write", NAME, NULL});
        }
        for (int i = 0; i < 2; i++) {
            send_length(both[i].in, sizeof(texts[i]) - 1);
            send_bytes(both[i].in, texts[i], sizeof(texts[i]) - 1);
        }
        for (int i = 0; i < 2; i++) {
            close(both[i].in);
            close(both[i].out);
        }
        for (int i = 0; i < 2; i++) {
            int status = finish(both[i]);

            CHECK(status == 0 || status == ENOENT);
            good += status == 0;
        }
        CHECK(good > 0);
        CHECK(has(NAME, texts[0]) || has(NAME, texts[1]));
    }
}

void run_program_tests(const char *program_path, const char *parent)
{
    program = program_path;
    snprintf(directory, sizeof(directory), "%s/com.apple.xpc.launchd", parent);
    big = malloc(FILE_MAX + 1);
    if (big == NULL) {
        abort();
    }
    (void)signal(SIGPIPE, SIG_IGN);
    test_first();
    test_arguments();
    test_input();
    test_big();
    test_odd_files();
    test_links();
    test_second_name();
    test_killed();
    test_exit_status();
    test_two_writers();
    free(big);
}
