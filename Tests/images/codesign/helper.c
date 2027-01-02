/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * One program for every role of Tests/boot/smoke-codesign.sh. The image
 * installs it several times, each with a signature of its own
 * (Tests/images/codesign/image.toml); codesign.c runs it with the name of
 * what to try and reads the answer from the exit status:
 *
 *   0  it was allowed and worked
 *   3  it was refused
 *   2  something else went wrong (the message says what)
 *
 * A process that the kernel ends is seen by its signal.
 */

#include <device/device_types.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <mach/mach.h>
#include <mach/mach_host.h>
#include <mach/ndr.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/ptrace.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include "cs.h"
#include "device.h"

#define ALLOWED CS_ALLOWED
#define BROKEN CS_BROKEN
#define REFUSED CS_REFUSED

/*
 * Pages of the signed file that nothing reads before main asks: a table in a
 * section of its own, which codesign.c finds by name. Each page starts with
 * its number in the low four bits; the high four are TABLE_MARK, the only
 * difference between this program and the one built as test-cs-other.
 */
#ifndef TABLE_MARK
#define TABLE_MARK 0x10
#endif
#define P(n) [(n) * CS_TABLE_PAGE] = TABLE_MARK + (n)
__attribute__((used, section(CS_TABLE_SEGMENT "," CS_TABLE_SECTION), aligned(CS_TABLE_PAGE)))
const volatile unsigned char table[CS_TABLE_PAGES * CS_TABLE_PAGE] = {
    P(0), P(1), P(2), P(3), P(4), P(5), P(6), P(7),
};
#undef P

static char kMatching[] = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                          "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" "
                          "\"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
                          "<plist version=\"1.0\">\n"
                          "<dict><key>IOProviderClass</key><string>IONetworkStack</string></dict>\n"
                          "</plist>\n";

/*
 * Whether the kernel answers this process's entitlement: IONetworkStack
 * opens only for com.apple.networking.ionetworkstack.user-client (ADR-381).
 */
#define kIOReturnBadArgument ((kern_return_t)0xe00002c2)

static int entitled(void)
{
    mach_port_t io_main = MACH_PORT_NULL;
    mach_port_t service = MACH_PORT_NULL;
    mach_port_t connection = MACH_PORT_NULL;
    kern_return_t result = KERN_FAILURE;
    kern_return_t kr;

    kr = host_get_io_main(mach_host_self(), &io_main);
    if (kr != KERN_SUCCESS) {
        printf("helper: host_get_io_main: %d\n", kr);
        return BROKEN;
    }
    kr = io_service_get_matching_service_ool(
        io_main, kMatching, (mach_msg_type_number_t)sizeof(kMatching), &result, &service);
    if (kr != KERN_SUCCESS || result != KERN_SUCCESS || service == MACH_PORT_NULL) {
        printf("helper: no IONetworkStack: %d %d\n", kr, result);
        return BROKEN;
    }
    kr = io_service_open_extended(service, mach_task_self(), 0, NDR_record, NULL, 0, &result,
                                  &connection);
    if (kr != KERN_SUCCESS) {
        printf("helper: io_service_open_extended: %d\n", kr);
        return BROKEN;
    }
    if (result == KERN_SUCCESS && connection != MACH_PORT_NULL) {
        /* Closed here, so the next question does not meet this client. */
        (void)io_service_close(connection);
        (void)mach_port_deallocate(mach_task_self(), connection);
        return ALLOWED;
    }
    /* All IOService tells about a client that did not initialise. */
    if (result == kIOReturnBadArgument) {
        return REFUSED;
    }
    printf("helper: IONetworkStack did not open: %#x\n", result);
    return BROKEN;
}

static int status_flags(uint32_t *flags)
{
    return csops(getpid(), CS_OPS_STATUS, flags, sizeof(*flags));
}

/* Reads the first byte of a page of the table; the value says which page. */
static int touch(const char *page)
{
    long index = strtol(page, NULL, 10);

    if (index < 0 || index >= CS_TABLE_PAGES) {
        return BROKEN;
    }
    return (table[index * CS_TABLE_PAGE] & 0x0f) == index ? ALLOWED : BROKEN;
}

/* Reads every 4 KiB of the table once: what codesign.c measures. */
static int touch_all(void)
{
    unsigned sum = 0;

    for (size_t at = 0; at < sizeof(table); at += 0x1000) {
        sum += table[at];
    }
    return sum != 0 ? ALLOWED : BROKEN;
}

/* Tells the parent it runs, waits for its word, then reads the page. */
static int wait_touch(const char *page)
{
    char byte = 'r';

    if (write(STDOUT_FILENO, &byte, 1) != 1 || read(STDIN_FILENO, &byte, 1) != 1) {
        return BROKEN;
    }
    return touch(page);
}

/* What dyld did with DYLD_INSERT_LIBRARIES: inject.c sets CS_INJECTED. */
static int environment(void)
{
    if (getenv("CS_INJECTED") != NULL) {
        return ALLOWED;
    }
    /* Not loaded; a restricted process does not even see the variable. */
    return getenv("DYLD_INSERT_LIBRARIES") == NULL ? REFUSED : BROKEN;
}

static int load(const char *path)
{
    void *handle = dlopen(path, RTLD_NOW);

    if (handle == NULL) {
        printf("helper: dlopen: %s\n", dlerror());
        return REFUSED;
    }
    return getenv("CS_INJECTED") != NULL ? ALLOWED : BROKEN;
}

/* Maps a page of a file as code, at once or by mprotect afterwards. */
static int map_code(const char *path, const char *offset, int later)
{
    int fd = open(path, O_RDONLY);
    off_t at = (off_t)strtoll(offset, NULL, 0);
    void *page;

    if (fd < 0) {
        printf("helper: %s: %s\n", path, strerror(errno));
        return BROKEN;
    }
    page =
        mmap(NULL, CS_TABLE_PAGE, later ? PROT_READ : PROT_READ | PROT_EXEC, MAP_PRIVATE, fd, at);
    if (page == MAP_FAILED) {
        return later ? BROKEN : REFUSED;
    }
    if (later && mprotect(page, CS_TABLE_PAGE, PROT_READ | PROT_EXEC) != 0) {
        return REFUSED;
    }
    /* Mapped as code: reading it is what checks the page against its hash. */
    (void)*(volatile unsigned char *)page;
    return ALLOWED;
}

static int jit(void)
{
    void *page = mmap(NULL, CS_TABLE_PAGE, PROT_READ | PROT_WRITE | PROT_EXEC,
                      MAP_PRIVATE | MAP_ANON | MAP_JIT, -1, 0);

    return page == MAP_FAILED ? REFUSED : ALLOWED;
}

/* Memory that is written and run, without MAP_JIT. */
static int write_execute(void)
{
    void *page = mmap(NULL, CS_TABLE_PAGE, PROT_READ | PROT_WRITE | PROT_EXEC,
                      MAP_PRIVATE | MAP_ANON, -1, 0);

    return page == MAP_FAILED ? REFUSED : ALLOWED;
}

/*
 * Clears this process's own validity (CS_OPS_MARKINVALID), after PT_TRACE_ME
 * when asked, and says whether its entitlement is still answered. A process
 * that may not run invalid does not come back from the call; a traced one
 * says so before it makes it.
 */
static int invalidate(int traced)
{
    uint32_t flags = 0;
    int before = entitled();

    if (before != ALLOWED) {
        printf("helper: not entitled before: %d\n", before);
        return BROKEN;
    }
    if (traced) {
        if (ptrace(PT_TRACE_ME, 0, NULL, 0) != 0) {
            printf("helper: PT_TRACE_ME: %s\n", strerror(errno));
            return BROKEN;
        }
        /*
         * Only a program signed to be debugged goes on without CS_KILL. Any
         * other would be ended by the next call, stopped before its tracer.
         */
        if (status_flags(&flags) != 0) {
            return BROKEN;
        }
        if ((flags & (CS_KILL | CS_HARD)) == (CS_KILL | CS_HARD)) {
            return CS_ENFORCED;
        }
    }
    if (csops(getpid(), CS_OPS_MARKINVALID, NULL, 0) != 0) {
        printf("helper: CS_OPS_MARKINVALID: %s\n", strerror(errno));
        return BROKEN;
    }
    if (status_flags(&flags) != 0 || (flags & CS_VALID) != 0) {
        printf("helper: still valid: %#x\n", flags);
        return BROKEN;
    }
    return entitled();
}

/* Whether this process has all of the flags. */
static int has_flags(const char *mask)
{
    uint32_t want = (uint32_t)strtoul(mask, NULL, 16);
    uint32_t flags = 0;

    if (status_flags(&flags) != 0) {
        return BROKEN;
    }
    if ((flags & want) != want) {
        printf("helper: flags %#x lack %#x\n", flags, want & ~flags);
        return REFUSED;
    }
    return ALLOWED;
}

static int task_port(const char *pid)
{
    mach_port_t task = MACH_PORT_NULL;
    kern_return_t kr = task_for_pid(mach_task_self(), (int)strtol(pid, NULL, 10), &task);

    return kr == KERN_SUCCESS && task != MACH_PORT_NULL ? ALLOWED : REFUSED;
}

static int attach(const char *pid)
{
    pid_t target = (pid_t)strtol(pid, NULL, 10);

    if (ptrace(PT_ATTACHEXC, target, NULL, 0) != 0) {
        return errno == EPERM ? REFUSED : BROKEN;
    }
    (void)ptrace(PT_DETACH, target, NULL, 0);
    return ALLOWED;
}

/* Reads where nothing is mapped: an exception, and the signal after it. */
static int fault(void)
{
    volatile char *nothing = NULL;

    (void)*nothing;
    return BROKEN;
}

/*
 * Sets an exception port on itself and starts `program` below it, which
 * inherits the port and faults: allowed when the message arrives here,
 * refused when the program dies of its signal instead.
 */
static int catch_fault(const char *program)
{
    struct {
        mach_msg_header_t header;
        char rest[1024];
    } message;
    mach_port_t port = MACH_PORT_NULL;
    kern_return_t kr;
    int answer = BROKEN;
    pid_t child;

    kr = mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &port);
    if (kr == KERN_SUCCESS) {
        kr = mach_port_insert_right(mach_task_self(), port, port, MACH_MSG_TYPE_MAKE_SEND);
    }
    if (kr == KERN_SUCCESS) {
        kr = task_set_exception_ports(
            mach_task_self(), EXC_MASK_BAD_ACCESS, port,
            (exception_behavior_t)(EXCEPTION_IDENTITY_PROTECTED | MACH_EXCEPTION_CODES),
            THREAD_STATE_NONE);
    }
    if (kr != KERN_SUCCESS) {
        printf("helper: cannot set an exception port: %#x\n", kr);
        return BROKEN;
    }
    child = fork();
    if (child == 0) {
        execl(program, program, "fault", (char *)NULL);
        _exit(BROKEN);
    }
    if (child < 0) {
        return BROKEN;
    }
    for (int tries = 0; tries < 600 && answer == BROKEN; tries++) {
        int status = 0;

        kr = mach_msg(&message.header, MACH_RCV_MSG | MACH_RCV_TIMEOUT, 0, sizeof(message), port,
                      100, MACH_PORT_NULL);
        if (kr == MACH_MSG_SUCCESS) {
            answer = ALLOWED;
        }
        else if (kr != MACH_RCV_TIMED_OUT) {
            printf("helper: receive: %#x\n", kr);
            break;
        }
        else if (waitpid(child, &status, WNOHANG) == child) {
            if (WIFSIGNALED(status)) {
                return REFUSED;
            }
            printf("helper: %s fault ended with status %#x\n", program, status);
            return BROKEN;
        }
    }
    /* It waits in the kernel for an answer that does not come. */
    (void)kill(child, SIGKILL);
    (void)waitpid(child, NULL, 0);
    return answer;
}

/* Waits to be looked at: tells the parent it runs and sleeps until ended. */
static int idle(void)
{
    char byte = 'r';

    if (write(STDOUT_FILENO, &byte, 1) != 1) {
        return BROKEN;
    }
    for (;;) {
        pause();
    }
}

int main(int argc, char **argv)
{
    const char *what = argc > 1 ? argv[1] : "";
    const char *first = argc > 2 ? argv[2] : "";
    const char *second = argc > 3 ? argv[3] : "";

    setvbuf(stdout, NULL, _IOLBF, 0);
    if (strcmp(what, "entitled") == 0)
        return entitled();
    if (strcmp(what, "nothing") == 0)
        return ALLOWED;
    if (strcmp(what, "touch-all") == 0)
        return touch_all();
    if (strcmp(what, "touch") == 0)
        return touch(first);
    if (strcmp(what, "wait-touch") == 0)
        return wait_touch(first);
    if (strcmp(what, "environment") == 0)
        return environment();
    if (strcmp(what, "load") == 0)
        return load(first);
    if (strcmp(what, "map-code") == 0)
        return map_code(first, second, 0);
    if (strcmp(what, "make-code") == 0)
        return map_code(first, second, 1);
    if (strcmp(what, "jit") == 0)
        return jit();
    if (strcmp(what, "write-execute") == 0)
        return write_execute();
    if (strcmp(what, "invalidate") == 0)
        return invalidate(0);
    if (strcmp(what, "invalidate-traced") == 0)
        return invalidate(1);
    if (strcmp(what, "flags") == 0)
        return has_flags(first);
    if (strcmp(what, "task-port") == 0)
        return task_port(first);
    if (strcmp(what, "attach") == 0)
        return attach(first);
    if (strcmp(what, "fault") == 0)
        return fault();
    if (strcmp(what, "catch") == 0)
        return catch_fault(first);
    if (strcmp(what, "idle") == 0)
        return idle();
    printf("helper: unknown request '%s'\n", what);
    return BROKEN;
}
