// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// What macOS's own tmpfs does at the limit of a volume: what a hole costs when it is read
// and written through a mapping, what a program is told when there is no room, and what
// statfs says before and after. The work directory has to be on a small tmpfs volume:
// Tests/probes/REQUESTS.md says how to make one.
// Spec: Docs/spec/tmpfs.md.

#include <fcntl.h>
#include <stdint.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/param.h>
#include <sys/stat.h>

#include "../../probe.h"

static size_t page;

// What a child shares with its parent: how far it got before it ended.
static volatile uint64_t *reached;

static void space(const char *check)
{
    struct statfs s;

    if (statfs(".", &s) != 0) {
        probe_ret(check, -1, errno);
        return;
    }
    probe_note(check, "type=%s bsize=%u blocks=%llu bfree=%llu bavail=%llu files=%llu ffree=%llu",
               s.f_fstypename, (unsigned)s.f_bsize, (unsigned long long)s.f_blocks,
               (unsigned long long)s.f_bfree, (unsigned long long)s.f_bavail,
               (unsigned long long)s.f_files, (unsigned long long)s.f_ffree);
}

static void blocks(const char *check, int fd)
{
    struct stat s;

    if (fstat(fd, &s) != 0) {
        probe_ret(check, -1, errno);
        return;
    }
    probe_note(check, "size=%lld blocks=%lld blksize=%d", (long long)s.st_size,
               (long long)s.st_blocks, (int)s.st_blksize);
}

// through_a_map touches every page of a file through a shared mapping in a child, by
// reading it or by writing it, and says how the child ended and how many pages it got to.
// A child that wrote also says what msync answered.
static void through_a_map(const char *check, const char *name, size_t size, int write_it)
{
    int status = 0;
    pid_t child;

    *reached = 0;
    fflush(stdout);
    child = fork();
    must(child >= 0, "fork");
    if (child == 0) {
        const int fd = open(name, write_it ? O_RDWR : O_RDONLY);
        volatile char *map;
        int sum = 0;

        signal(SIGBUS, SIG_DFL);
        signal(SIGSEGV, SIG_DFL);
        if (fd < 0)
            _exit(90);
        map = mmap(NULL, size, write_it ? PROT_READ | PROT_WRITE : PROT_READ, MAP_SHARED, fd, 0);
        if (map == MAP_FAILED)
            _exit(91);
        for (size_t at = 0; at < size; at += page) {
            if (write_it)
                map[at] = 1;
            else
                sum |= map[at];
            *reached = at / page + 1;
        }
        if (!write_it)
            _exit(sum == 0 ? 0 : 92);
        _exit(msync((void *)(uintptr_t)map, size, MS_SYNC) == 0 ? 0 : 80 + (errno == ENOSPC));
    }
    must(waitpid(child, &status, 0) == child, "waitpid");
    probe_note(check, "pages=%zu reached=%llu signal=%d exit=%d", size / page,
               (unsigned long long)*reached, WIFSIGNALED(status) ? WTERMSIG(status) : 0,
               WIFEXITED(status) ? WEXITSTATUS(status) : -1);
}

// How many pages of a file begin with the byte a writer through a map left there.
static void kept(const char *check, const char *name, size_t size)
{
    const int fd = open(name, O_RDONLY);
    uint64_t ones = 0;
    char byte;

    must(fd >= 0, "open to count");
    for (size_t at = 0; at < size; at += page) {
        if (pread(fd, &byte, 1, (off_t)at) == 1 && byte == 1)
            ones++;
    }
    close(fd);
    probe_note(check, "pages=%zu written=%llu", size / page, (unsigned long long)ones);
}

int main(int argc, char **argv)
{
    struct statfs first;
    struct statfs now;
    size_t volume;
    size_t hole;
    char *buffer;
    ssize_t n;
    uint64_t total = 0;
    int fd;

    probe_enter(argc, argv);
    page = (size_t)getpagesize();
    reached = mmap(NULL, page, PROT_READ | PROT_WRITE, MAP_ANON | MAP_SHARED, -1, 0);
    must(reached != MAP_FAILED, "shared page");
    must(statfs(".", &first) == 0, "statfs");
    probe_note("page-size", "getpagesize=%zu", page);
    space("volume");
    volume = (size_t)first.f_blocks * first.f_bsize;
    // The questions fill the volume and make a hole twice its size, so they are asked of
    // the small tmpfs volume that the request has mounted and of nothing else.
    if (strcmp(first.f_fstypename, "tmpfs") != 0 || volume < (1u << 20) || volume > (8u << 20)) {
        probe_note("refused", "reason=not-a-tmpfs-volume-of-1-to-8-MiB type=%s bytes=%zu",
                   first.f_fstypename, volume);
        return 0;
    }
    hole = 2 * volume;

    // A hole twice the size of the volume, before anyone looks at it.
    fd = open("hole", O_CREAT | O_RDWR, 0644);
    must(fd >= 0, "create hole");
    CHECK("hole-make", ftruncate(fd, (off_t)hole));
    blocks("hole-made", fd);
    space("hole-made-space");

    // Read with a call, then through a mapping.
    buffer = malloc(hole);
    must(buffer != NULL, "buffer");
    CHECK("hole-read-call", pread(fd, buffer, hole, 0));
    blocks("hole-read-call-file", fd);
    space("hole-read-call-space");
    through_a_map("hole-read-map", "hole", hole, 0);
    blocks("hole-read-map-file", fd);
    space("hole-read-map-space");

    // Written through a mapping: more pages than the volume has.
    through_a_map("hole-write-map", "hole", hole, 1);
    blocks("hole-write-map-file", fd);
    space("hole-write-map-space");
    kept("hole-write-map-kept", "hole", hole);
    CHECK("hole-close", close(fd));
    CHECK("hole-remove", unlink("hole"));
    for (int i = 0; i < 2000; i++) {
        if (statfs(".", &now) != 0 || now.f_bfree == first.f_bfree)
            break;
        usleep(1000);
    }
    space("hole-removed-space");

    // A volume that write(2) filled, and then a hole in another file of it.
    memset(buffer, 1, hole);
    fd = open("full", O_CREAT | O_RDWR, 0644);
    must(fd >= 0, "create full");
    while ((n = write(fd, buffer, page)) > 0)
        total += (uint64_t)n;
    probe_note("full-write", "written=%llu errno=%s(%d)", (unsigned long long)total,
               probe_errno_name(errno), errno);
    space("full-space");
    close(fd);
    fd = open("late", O_CREAT | O_RDWR, 0644);
    probe_ret("full-create", fd, errno);
    if (fd >= 0) {
        CHECK("full-hole-make", ftruncate(fd, (off_t)(16 * page)));
        through_a_map("full-hole-read-map", "late", 16 * page, 0);
        space("full-hole-read-map-space");
        through_a_map("full-hole-write-map", "late", 16 * page, 1);
        space("full-hole-write-map-space");
        kept("full-hole-write-map-kept", "late", 16 * page);
        close(fd);
        unlink("late");
    }
    CHECK("full-remove", unlink("full"));
    for (int i = 0; i < 2000; i++) {
        if (statfs(".", &now) != 0 || now.f_bfree == first.f_bfree)
            break;
        usleep(1000);
    }
    space("end-space");
    free(buffer);
    return 0;
}
