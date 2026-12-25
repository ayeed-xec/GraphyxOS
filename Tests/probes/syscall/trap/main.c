// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// How a BSD system call made by a raw trap reports success and failure, as the
// freestanding T0 program sees it. Spec: Docs/spec/syscall/trap.md.

#include <fcntl.h>
#include <signal.h>

#include "../../probe.h"

enum { SYS_write_ = 4, SYS_pipe_ = 42, SYS_pread_ = 153, SYS_absent = 4000 };

static volatile sig_atomic_t sigsys_seen;

static void on_sigsys(int sig)
{
    (void)sig;
    sigsys_seen++;
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);

    int p[2];
    must(pipe(p) == 0, "pipe");

    // Success: the return register holds the result and the carry flag is clear.
    struct trap_result ok = unix_trap(SYS_write_, p[1], (long)"rv", 2, 0);
    probe_trap("write-ok", ok);
    if (!ok.carry && ok.value == 2) {
        char got[2] = {0, 0};
        must(read(p[0], got, 2) == 2, "read back");
        probe_note("write-ok-bytes", "match=%d", got[0] == 'r' && got[1] == 'v');
    }

    // A call with two results: pipe returns the read end first and the write end
    // in the second result register.
    struct trap_result pp = unix_trap(SYS_pipe_, 0, 0, 0, 0);
    probe_trap("pipe-two-results", pp);
    if (!pp.carry) {
        // A wrong second result is itself an answer, so each step is reported
        // rather than treated as a set-up failure. The read end is non-blocking so
        // a write that went to another descriptor cannot stall the probe.
        char got = 0;
        int nonblock = fcntl((int)pp.value, F_SETFL, O_NONBLOCK) == 0;
        long wrote = write((int)pp.second, "x", 1);
        long readn = nonblock ? read((int)pp.value, &got, 1) : -1;
        probe_note("pipe-two-results-connected", "wrote=%ld read=%ld match=%d", wrote, readn,
                   wrote == 1 && readn == 1 && got == 'x');
    }

    // Failure: the carry flag is set and the return register holds errno, positive.
    // The second register is printed too: on arm64 it was the buffer before the call.
    probe_trap("write-ebadf", unix_trap(SYS_write_, -1, (long)"rv", 2, 0));
    probe_trap("write-efault", unix_trap(SYS_write_, p[1], 8, 2, 0));

    // A fourth argument: pread's offset. Reading 2 bytes at offset 3 of "abcdef"
    // gives "de" only if the offset arrived.
    int fd = open("file", O_CREAT | O_RDWR | O_TRUNC, 0644);
    must(fd >= 0, "create file");
    must(write(fd, "abcdef", 6) == 6, "write file");
    char two[2] = {0, 0};
    struct trap_result pr = unix_trap(SYS_pread_, fd, (long)two, 2, 3);
    probe_trap("pread-4-args", pr);
    probe_note("pread-4-args-bytes", "match=%d", two[0] == 'd' && two[1] == 'e');
    close(fd);

    // A number past the end of the table: XNU's nosys posts SIGSYS, then fails.
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_sigsys;
    must(sigaction(SIGSYS, &sa, NULL) == 0, "sigaction SIGSYS");
    probe_trap("absent", unix_trap(SYS_absent, 0, 0, 0, 0));
    probe_note("absent-sigsys", "count=%d", (int)sigsys_seen);
    return 0;
}
