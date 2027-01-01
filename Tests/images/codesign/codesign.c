/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * /sbin/launchd of the root of Tests/boot/smoke-codesign.sh: what the kernel
 * holds a signed program to while it runs (Docs/design/CODESIGN-ENFORCEMENT.md).
 * helper.c is in the image under several names, each with a signature of its
 * own (image.toml); this program starts them, changes copies of them in a
 * tmpfs, and checks how each run ends.
 */

#include <errno.h>
#include <fcntl.h>
#include <mach-o/loader.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "../userland/check.h"
#include "cs.h"

/* How a run ended: the exit status, or one of these. */
#define KILLED (-SIGKILL)
#define NOT_STARTED (-1000)

#define PLATFORM "/bin/cs-platform"
#define ENTITLED "/bin/cs-entitled"
#define DEBUGGABLE "/bin/cs-debuggable"
#define ENVIRONMENT "/bin/cs-environment"
#define UNVALIDATED "/bin/cs-unvalidated"
#define JIT "/bin/cs-jit"
#define DEBUGGER "/bin/cs-debugger"
#define RUNTIME "/bin/cs-runtime"
#define PLAIN "/bin/cs-plain"
#define OTHER "/bin/cs-other"

/* Not signed by forge: put in the image with the bytes they came with. */
#define KEPT "/opt/kept/signed"
#define KEPT_UNSIGNED "/opt/kept/unsigned"

#define LIBRARY_PLATFORM "/usr/lib/cs/platform.dylib"
#define LIBRARY_USER "/usr/lib/cs/user.dylib"
#define LIBRARY_UNTRUSTED "/usr/lib/cs/untrusted.dylib"
#define LIBRARY_UNSIGNED "/usr/lib/cs/unsigned.dylib"

/* The page of the Mach-O header and the load commands, on either architecture. */
#define HEADER_PAGE 0x1000

#define ACCEPTED_FLAGS (CS_VALID | CS_SIGNED | CS_ENFORCEMENT | CS_KILL | CS_HARD)

static int open_console(void)
{
    for (int fd = 0; fd <= 2; fd++) {
        close(fd);
    }
    return open("/dev/console", O_RDWR | O_NOCTTY) == 0 && dup(0) == 1 && dup(0) == 2;
}

/* A child that talks to this program: its standard input and output. */
struct child {
    pid_t pid;
    int to;
    int from;
};

/*
 * Starts PATH with the arguments and, when INSERT is not NULL, with that
 * library in DYLD_INSERT_LIBRARIES. With CHILD the program's input and output
 * are pipes to here.
 */
static pid_t start(const char *path, const char *insert, struct child *child, char *const argv[])
{
    char variable[128];
    char *environment[] = {"PATH=/usr/bin:/bin", "HOME=/", NULL, NULL};
    int in[2] = {-1, -1};
    int out[2] = {-1, -1};
    pid_t pid;

    if (insert != NULL) {
        snprintf(variable, sizeof(variable), "DYLD_INSERT_LIBRARIES=%s", insert);
        environment[2] = variable;
    }
    if (child != NULL && (pipe(in) != 0 || pipe(out) != 0)) {
        return -1;
    }
    fflush(stdout);
    pid = fork();
    if (pid == 0) {
        if (child != NULL) {
            dup2(in[0], STDIN_FILENO);
            dup2(out[1], STDOUT_FILENO);
            close(in[0]);
            close(in[1]);
            close(out[0]);
            close(out[1]);
        }
        execve(path, argv, environment);
        _exit(errno == EPERM || errno == EACCES || errno == EBADEXEC ? 126 : 127);
    }
    if (child != NULL) {
        close(in[0]);
        close(out[1]);
        child->pid = pid;
        child->to = in[1];
        child->from = out[0];
    }
    return pid;
}

static int ended(pid_t pid)
{
    int status = 0;

    if (pid < 0 || waitpid(pid, &status, 0) != pid) {
        return NOT_STARTED;
    }
    return WIFSIGNALED(status) ? -WTERMSIG(status) : WEXITSTATUS(status);
}

/* measure() runs one program many times and does not list each run. */
static int quiet;

/* Runs PATH with up to three arguments, says how it ended and returns that. */
static int run_with(const char *insert, const char *path, const char *what, const char *first,
                    const char *second)
{
    char *argv[] = {(char *)path, (char *)what, (char *)first, (char *)second, NULL};
    int result;

    /* The arguments end at the first empty one. */
    for (int i = 1; i < 4; i++) {
        if (argv[i][0] == '\0') {
            argv[i] = NULL;
            break;
        }
    }
    result = ended(start(path, insert, NULL, argv));

    /* A program that had the console takes it along when it is ended. */
    (void)open_console();
    if (!quiet) {
        printf("codesign: %s %s %s %s%s%s: %d\n", path, what, first, second,
               insert != NULL ? " with " : "", insert != NULL ? insert : "", result);
    }
    return result;
}

static int run(const char *path, const char *what, const char *first, const char *second)
{
    return run_with(NULL, path, what, first, second);
}

/* Starts PATH and waits for the byte that says it runs. */
static int start_waiting(const char *path, const char *what, const char *first, struct child *child)
{
    char *argv[] = {(char *)path, (char *)what, first[0] != '\0' ? (char *)first : NULL, NULL};
    char byte = 0;

    if (start(path, NULL, child, argv) < 0) {
        return 0;
    }
    return read(child->from, &byte, 1) == 1 && byte == 'r';
}

static int stop(struct child *child, int with)
{
    int result;

    if (with != 0) {
        kill(child->pid, with);
    }
    result = ended(child->pid);
    close(child->to);
    close(child->from);
    return result;
}

/* A file in memory. */
struct file {
    unsigned char *bytes;
    size_t size;
};

static int read_file(const char *path, struct file *file)
{
    struct stat st;
    int fd = open(path, O_RDONLY);
    int ok;

    if (fd < 0 || fstat(fd, &st) != 0 || (file->bytes = malloc((size_t)st.st_size)) == NULL) {
        printf("codesign: %s: %s\n", path, strerror(errno));
        return 0;
    }
    file->size = (size_t)st.st_size;
    ok = read(fd, file->bytes, file->size) == (ssize_t)file->size;
    close(fd);
    return ok;
}

static int write_file(const char *path, const struct file *file)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0755);
    int ok;

    if (fd < 0) {
        printf("codesign: %s: %s\n", path, strerror(errno));
        return 0;
    }
    ok = write(fd, file->bytes, file->size) == (ssize_t)file->size;
    return close(fd) == 0 && ok;
}

/*
 * Where the table of helper.c and the signature are in the file of a thin
 * 64-bit program.
 */
static int layout(const struct file *file, size_t *table, size_t *signature)
{
    const struct mach_header_64 *header = (const void *)file->bytes;
    const unsigned char *at = file->bytes + sizeof(*header);
    const unsigned char *end;

    *table = *signature = 0;
    if (file->size < sizeof(*header) || header->magic != MH_MAGIC_64 ||
        header->sizeofcmds > file->size - sizeof(*header)) {
        return 0;
    }
    end = at + header->sizeofcmds;
    for (uint32_t i = 0; i < header->ncmds && at + sizeof(struct load_command) <= end; i++) {
        const struct load_command *command = (const void *)at;

        if (command->cmdsize < sizeof(*command) || command->cmdsize > (size_t)(end - at)) {
            return 0;
        }
        if (command->cmd == LC_CODE_SIGNATURE) {
            *signature = ((const struct linkedit_data_command *)(const void *)at)->dataoff;
        }
        else if (command->cmd == LC_SEGMENT_64) {
            const struct segment_command_64 *segment = (const void *)at;
            const struct section_64 *section = (const void *)(segment + 1);

            for (uint32_t j = 0; j < segment->nsects; j++) {
                if (strncmp(section[j].segname, CS_TABLE_SEGMENT, 16) == 0 &&
                    strncmp(section[j].sectname, CS_TABLE_SECTION, 16) == 0) {
                    *table = section[j].offset;
                }
            }
        }
        at += command->cmdsize;
    }
    return *table != 0 && *signature > *table + CS_TABLE_PAGES * CS_TABLE_PAGE &&
           *signature < file->size;
}

static void number(char *text, size_t size, unsigned long long value)
{
    snprintf(text, size, "%llu", value);
}

/* Every accepted signature runs under enforcement, whoever signed it. */
static void flags(void)
{
    char mask[16];

    snprintf(mask, sizeof(mask), "%x", ACCEPTED_FLAGS | CS_PLATFORM_BINARY | CS_REQUIRE_LV);
    CHECK(run(PLATFORM, "flags", mask, "") == CS_ALLOWED);
    snprintf(mask, sizeof(mask), "%x", ACCEPTED_FLAGS | CS_REQUIRE_LV);
    CHECK(run(ENTITLED, "flags", mask, "") == CS_ALLOWED);
    snprintf(mask, sizeof(mask), "%x", ACCEPTED_FLAGS | CS_REQUIRE_LV | CS_RUNTIME);
    CHECK(run(RUNTIME, "flags", mask, "") == CS_ALLOWED);
    snprintf(mask, sizeof(mask), "%x", ACCEPTED_FLAGS | CS_GET_TASK_ALLOW);
    CHECK(run(DEBUGGABLE, "flags", mask, "") == CS_ALLOWED);
    snprintf(mask, sizeof(mask), "%x", ACCEPTED_FLAGS);
    CHECK(run(PLAIN, "flags", mask, "") == CS_ALLOWED);
    /* Trusted without being part of the system, and not held to its libraries. */
    snprintf(mask, sizeof(mask), "%x", CS_PLATFORM_BINARY);
    CHECK(run(PLAIN, "flags", mask, "") == CS_REFUSED);
    CHECK(run(ENTITLED, "flags", mask, "") == CS_REFUSED);
    snprintf(mask, sizeof(mask), "%x", CS_REQUIRE_LV);
    CHECK(run(PLAIN, "flags", mask, "") == CS_REFUSED);
    CHECK(run(UNVALIDATED, "flags", mask, "") == CS_REFUSED);
}

/* A program has the entitlements of its signature, and no others. */
static void entitlements(void)
{
    CHECK(run(PLATFORM, "entitled", "", "") == CS_ALLOWED);
    CHECK(run(ENTITLED, "entitled", "", "") == CS_ALLOWED);
    CHECK(run(DEBUGGABLE, "entitled", "", "") == CS_ALLOWED);
    CHECK(run(PLAIN, "entitled", "", "") == CS_REFUSED);
    CHECK(run(JIT, "entitled", "", "") == CS_REFUSED);
}

/*
 * A page that is not the one the signature has a hash of ends the process
 * that reads it, and no page before it does: the signature on another
 * program, a changed page, a page behind the signed ones.
 */
static void pages(void)
{
    struct file signed_file, other, made;
    size_t table, signature, other_table, other_signature;
    char page[24];
    int usable = read_file(PLATFORM, &signed_file) && read_file(OTHER, &other) &&
                 layout(&signed_file, &table, &signature) &&
                 layout(&other, &other_table, &other_signature);

    /* The two differ in the table alone, so one signature fits both files. */
    usable = usable && table == other_table && signature == other_signature &&
             signed_file.size >= other_signature;
    CHECK(usable);
    if (!usable) {
        return;
    }

    /* The unchanged copy runs as the original does. */
    CHECK(write_file("/tmp/copy", &signed_file));
    CHECK(run("/tmp/copy", "touch", "3", "") == CS_ALLOWED);
    CHECK(run("/tmp/copy", "entitled", "", "") == CS_ALLOWED);

    /* Another program's pages under this signature. */
    made.size = signed_file.size;
    made.bytes = malloc(made.size);
    CHECK(made.bytes != NULL);
    memcpy(made.bytes, signed_file.bytes, made.size);
    /* The load commands name the signature, so the first page stays. */
    memcpy(made.bytes + HEADER_PAGE, other.bytes + HEADER_PAGE, signature - HEADER_PAGE);
    CHECK(write_file("/tmp/other-signed", &made));
    CHECK(run("/tmp/other-signed", "flags", "0", "") == CS_ALLOWED);
    for (int i = 0; i < CS_TABLE_PAGES; i++) {
        number(page, sizeof(page), (unsigned long long)i);
        CHECK(run("/tmp/other-signed", "touch", page, "") == KILLED);
    }

    /* One byte of one page: that page ends the process, its neighbours do not. */
    memcpy(made.bytes, signed_file.bytes, made.size);
    made.bytes[table + 5 * CS_TABLE_PAGE + 1] ^= 0x01;
    CHECK(write_file("/tmp/changed", &made));
    CHECK(run("/tmp/changed", "touch", "4", "") == CS_ALLOWED);
    CHECK(run("/tmp/changed", "touch", "6", "") == CS_ALLOWED);
    CHECK(run("/tmp/changed", "touch", "5", "") == KILLED);

    /* A page behind the signature has no hash: it is data, and never code. */
    made.size = (signed_file.size + CS_TABLE_PAGE - 1) / CS_TABLE_PAGE * CS_TABLE_PAGE;
    made.bytes = realloc(made.bytes, made.size + CS_TABLE_PAGE);
    CHECK(made.bytes != NULL);
    memcpy(made.bytes, signed_file.bytes, signed_file.size);
    memset(made.bytes + signed_file.size, 0, made.size - signed_file.size);
    memset(made.bytes + made.size, 0xc3, CS_TABLE_PAGE);
    number(page, sizeof(page), made.size);
    made.size += CS_TABLE_PAGE;
    CHECK(write_file("/tmp/longer", &made));
    CHECK(run("/tmp/longer", "touch", "3", "") == CS_ALLOWED);
    CHECK(run("/tmp/longer", "map-code", "/tmp/longer", page) == CS_REFUSED);
    CHECK(run("/tmp/longer", "make-code", "/tmp/longer", page) == CS_REFUSED);
    free(made.bytes);
    free(other.bytes);
    free(signed_file.bytes);
}

/* A file that changes while its program runs: the changed page ends it. */
static void written_while_running(void)
{
    struct file signed_file;
    struct child child;
    size_t table, signature;
    unsigned char byte = 0xff;
    int fd;

    int usable = read_file(PLATFORM, &signed_file) && layout(&signed_file, &table, &signature);

    CHECK(usable);
    if (!usable) {
        return;
    }
    CHECK(write_file("/tmp/running", &signed_file));
    free(signed_file.bytes);
    CHECK(start_waiting("/tmp/running", "wait-touch", "6", &child));
    fd = open("/tmp/running", O_WRONLY);
    CHECK(fd >= 0 && pwrite(fd, &byte, 1, (off_t)(table + 6 * CS_TABLE_PAGE + 2)) == 1);
    CHECK(fd >= 0 && fsync(fd) == 0 && close(fd) == 0);
    CHECK(write(child.to, "g", 1) == 1);
    CHECK(stop(&child, 0) == KILLED);
    /* And the next program from that file, at the same page. */
    CHECK(run("/tmp/running", "touch", "2", "") == CS_ALLOWED);
    CHECK(run("/tmp/running", "touch", "6", "") == KILLED);
}

/*
 * DYLD_INSERT_LIBRARIES reaches a program that is neither part of the system
 * nor validates its libraries, and no other.
 */
static void inserted(void)
{
    CHECK(run_with(LIBRARY_USER, PLATFORM, "environment", "", "") == CS_REFUSED);
    CHECK(run_with(LIBRARY_PLATFORM, PLATFORM, "environment", "", "") == CS_REFUSED);
    CHECK(run_with(LIBRARY_UNTRUSTED, ENTITLED, "environment", "", "") == CS_REFUSED);
    CHECK(run_with(LIBRARY_USER, ENTITLED, "environment", "", "") == CS_REFUSED);
    CHECK(run_with(LIBRARY_USER, RUNTIME, "environment", "", "") == CS_REFUSED);
    /* The entitlement for the variables allows them; the library is still validated. */
    CHECK(run_with(LIBRARY_USER, ENVIRONMENT, "environment", "", "") == CS_ALLOWED);
    CHECK(run_with(LIBRARY_UNTRUSTED, ENVIRONMENT, "environment", "", "") != CS_ALLOWED);
    CHECK(run_with(LIBRARY_USER, PLAIN, "environment", "", "") == CS_ALLOWED);
    CHECK(run_with(LIBRARY_UNTRUSTED, PLAIN, "environment", "", "") == CS_ALLOWED);
    CHECK(run_with(LIBRARY_UNTRUSTED, UNVALIDATED, "environment", "", "") == CS_ALLOWED);
    /* Without a signature its pages have no hashes: dyld stops the program. */
    CHECK(run_with(LIBRARY_UNSIGNED, PLAIN, "environment", "", "") != CS_ALLOWED);
    /* The program itself is unharmed by a refused variable. */
    CHECK(run_with(LIBRARY_UNTRUSTED, ENTITLED, "entitled", "", "") == CS_ALLOWED);
}

/* What a process may load: dlopen, and a mapping made by hand. */
static void libraries(void)
{
    CHECK(run(PLATFORM, "load", LIBRARY_PLATFORM, "") == CS_ALLOWED);
    CHECK(run(PLATFORM, "load", LIBRARY_USER, "") == CS_REFUSED);
    CHECK(run(PLATFORM, "load", LIBRARY_UNTRUSTED, "") == CS_REFUSED);
    CHECK(run(PLATFORM, "load", LIBRARY_UNSIGNED, "") == CS_REFUSED);

    CHECK(run(ENTITLED, "load", LIBRARY_PLATFORM, "") == CS_ALLOWED);
    CHECK(run(ENTITLED, "load", LIBRARY_USER, "") == CS_ALLOWED);
    CHECK(run(ENTITLED, "load", LIBRARY_UNTRUSTED, "") == CS_REFUSED);
    CHECK(run(ENTITLED, "load", LIBRARY_UNSIGNED, "") == CS_REFUSED);
    CHECK(run(RUNTIME, "load", LIBRARY_UNTRUSTED, "") == CS_REFUSED);

    CHECK(run(UNVALIDATED, "load", LIBRARY_UNTRUSTED, "") == CS_ALLOWED);
    CHECK(run(PLAIN, "load", LIBRARY_USER, "") == CS_ALLOWED);
    CHECK(run(PLAIN, "load", LIBRARY_UNTRUSTED, "") == CS_ALLOWED);
    CHECK(run(PLAIN, "load", LIBRARY_UNSIGNED, "") == CS_REFUSED);

    /* The same answers without dyld: as code at once, and made code later. */
    CHECK(run(ENTITLED, "map-code", LIBRARY_USER, "0") == CS_ALLOWED);
    CHECK(run(ENTITLED, "map-code", LIBRARY_UNTRUSTED, "0") == CS_REFUSED);
    CHECK(run(ENTITLED, "map-code", LIBRARY_UNSIGNED, "0") == CS_REFUSED);
    CHECK(run(ENTITLED, "make-code", LIBRARY_UNSIGNED, "0") == CS_REFUSED);
    CHECK(run(PLATFORM, "map-code", LIBRARY_USER, "0") == CS_REFUSED);
    CHECK(run(PLATFORM, "make-code", LIBRARY_USER, "0") == CS_REFUSED);
    CHECK(run(PLAIN, "map-code", LIBRARY_UNSIGNED, "0") == CS_REFUSED);
    CHECK(run(PLAIN, "make-code", LIBRARY_UNSIGNED, "0") == CS_REFUSED);

    /* Memory that is written and run needs the entitlement for it. */
    CHECK(run(JIT, "jit", "", "") == CS_ALLOWED);
    CHECK(run(PLAIN, "jit", "", "") == CS_REFUSED);
    CHECK(run(PLATFORM, "jit", "", "") == CS_REFUSED);
}

/*
 * A process gives up its validity only where it may be debugged, and with
 * its validity go its entitlements.
 */
static void validity(void)
{
    CHECK(run(ENTITLED, "invalidate", "", "") == KILLED);
    /* Asking to be traced does not take the enforcement away. */
    CHECK(run(ENTITLED, "invalidate-traced", "", "") == CS_ENFORCED);
    CHECK(run(PLATFORM, "invalidate-traced", "", "") == CS_ENFORCED);
    CHECK(run(DEBUGGABLE, "invalidate", "", "") == KILLED);
    CHECK(run(DEBUGGABLE, "invalidate-traced", "", "") == CS_REFUSED);
}

/* Who gets the task port of whom, and who may attach. */
static void debugging(void)
{
    struct child target;
    char pid[24];

    CHECK(start_waiting(ENTITLED, "idle", "", &target));
    number(pid, sizeof(pid), (unsigned long long)target.pid);
    CHECK(run(PLAIN, "task-port", pid, "") == CS_REFUSED);
    CHECK(run(PLAIN, "attach", pid, "") == CS_REFUSED);
    CHECK(run(PLATFORM, "task-port", pid, "") == CS_REFUSED);
    CHECK(run(DEBUGGER, "task-port", pid, "") == CS_ALLOWED);
    CHECK(kill(target.pid, 0) == 0);
    CHECK(stop(&target, SIGKILL) == KILLED);

    CHECK(start_waiting(PLATFORM, "idle", "", &target));
    number(pid, sizeof(pid), (unsigned long long)target.pid);
    CHECK(run(PLAIN, "task-port", pid, "") == CS_REFUSED);
    CHECK(run(DEBUGGABLE, "attach", pid, "") == CS_REFUSED);
    CHECK(stop(&target, SIGKILL) == KILLED);

    CHECK(start_waiting(DEBUGGABLE, "idle", "", &target));
    number(pid, sizeof(pid), (unsigned long long)target.pid);
    CHECK(run(PLAIN, "task-port", pid, "") == CS_ALLOWED);
    CHECK(run(PLAIN, "attach", pid, "") == CS_ALLOWED);
    CHECK(stop(&target, SIGKILL) == KILLED);
}

/* The exception messages of a program reach another only where that one could debug it. */
static void exceptions(void)
{
    CHECK(run(PLAIN, "catch", PLAIN, "") == CS_ALLOWED);
    CHECK(run(PLAIN, "catch", ENTITLED, "") == CS_REFUSED);
    CHECK(run(PLAIN, "catch", PLATFORM, "") == CS_REFUSED);
    CHECK(run(PLATFORM, "catch", ENTITLED, "") == CS_REFUSED);
    CHECK(run(ENTITLED, "catch", PLAIN, "") == CS_REFUSED);
    CHECK(run(PLAIN, "catch", DEBUGGABLE, "") == CS_ALLOWED);
    CHECK(run(DEBUGGER, "catch", ENTITLED, "") == CS_ALLOWED);
    CHECK(run(DEBUGGER, "catch", PLATFORM, "") == CS_ALLOWED);
}

/*
 * A program another signer signed, over 4 KiB pages on either CPU, which the
 * image keeps as it came and the trust cache names as a user's.
 */
static void kept(void)
{
    struct file file;
    size_t table, signature;
    char mask[16];
    int result;
    int usable = read_file(KEPT, &file) && layout(&file, &table, &signature);

    CHECK(usable);
    if (!usable) {
        return;
    }
    CHECK(run(KEPT, "touch", "3", "") == CS_ALLOWED);
    snprintf(mask, sizeof(mask), "%x", ACCEPTED_FLAGS);
    CHECK(run(KEPT, "flags", mask, "") == CS_ALLOWED);
    snprintf(mask, sizeof(mask), "%x", CS_PLATFORM_BINARY);
    CHECK(run(KEPT, "flags", mask, "") == CS_REFUSED);

    /* One byte of one page changed: it starts, and ends at that page. */
    file.bytes[table + 3 * CS_TABLE_PAGE + 0x123] ^= 1;
    CHECK(write_file("/tmp/kept-changed", &file));
    CHECK(run("/tmp/kept-changed", "nothing", "", "") == CS_ALLOWED);
    CHECK(run("/tmp/kept-changed", "touch", "2", "") == CS_ALLOWED);
    CHECK(run("/tmp/kept-changed", "touch", "3", "") == KILLED);
    free(file.bytes);

    /* The same program without a signature is not executed. */
    result = run(KEPT_UNSIGNED, "nothing", "", "");
    CHECK(result == KILLED || result == 126);
}

/*
 * What an exec costs, and what reading the 32 pages of the table adds to it:
 * two lines for whoever compares builds, and no check.
 */
static void measure(void)
{
    enum { RUNS = 100 };
    static const char *const what[] = {"nothing", "touch-all"};

    for (size_t i = 0; i < sizeof(what) / sizeof(what[0]); i++) {
        struct timespec from, to;
        long long spent;
        int failed = 0;

        quiet = 1;
        clock_gettime(CLOCK_MONOTONIC, &from);
        for (int run_number = 0; run_number < RUNS; run_number++) {
            failed += run(PLATFORM, what[i], "", "") != CS_ALLOWED;
        }
        clock_gettime(CLOCK_MONOTONIC, &to);
        quiet = 0;
        spent = (to.tv_sec - from.tv_sec) * 1000000LL + (to.tv_nsec - from.tv_nsec) / 1000;
        printf("codesign: measured: exec and %s: %lld microseconds each (%d runs, %d failed)\n",
               what[i], spent / RUNS, RUNS, failed);
    }
}

int main(void)
{
    if (!open_console()) {
        return 43;
    }
    setvbuf(stdout, NULL, _IOLBF, 0);
    signal(SIGPIPE, SIG_IGN);
    printf("codesign: begin\n");
    CHECK(run("/sbin/mount_tmpfs", "/private/tmp", "", "") == 0);
    flags();
    entitlements();
    pages();
    written_while_running();
    inserted();
    libraries();
    validity();
    debugging();
    exceptions();
    kept();
    measure();
    (void)finish("codesign");
    printf("codesign: done\n");
    fflush(stdout);
    return failures == 0 ? 42 : 44;
}
