// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// mmap and munmap as dyld and malloc use them for the T1 program: anonymous and
// file mappings, page size, and the errno for each refusal.
// Spec: Docs/spec/syscall/mmap.md.

#include <fcntl.h>
#include <stdint.h>
#include <sys/mman.h>

#include "../../probe.h"

static void map_ret(const char *check, void *p, int err)
{
    if (p == MAP_FAILED)
        probe_ret(check, -1, err);
    else
        probe_note(check, "mapped=1");
}

#define MAP_CHECK(check, call)                                                                     \
    do {                                                                                           \
        errno = 0;                                                                                 \
        void *p_ = (call);                                                                         \
        map_ret((check), p_, errno);                                                               \
        if (p_ != MAP_FAILED)                                                                      \
            munmap(p_, page);                                                                      \
    } while (0)

int main(int argc, char **argv)
{
    probe_enter(argc, argv);

    size_t page = (size_t)getpagesize();
    probe_note("page-size", "getpagesize=%zu", page);

    char *a = mmap(NULL, page, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
    must(a != MAP_FAILED, "anonymous map");
    int zero = 1;
    for (size_t i = 0; i < page; i++)
        zero &= a[i] == 0;
    probe_note("anon", "aligned=%d zero-filled=%d", ((uintptr_t)a % page) == 0, zero);
    CHECK("munmap-unaligned", munmap(a + 1, page));
    CHECK("munmap", munmap(a, page));
    // The range is free again; MAP_FIXED there must return exactly that address.
    errno = 0;
    char *f = mmap(a, page, PROT_READ, MAP_ANON | MAP_PRIVATE | MAP_FIXED, -1, 0);
    if (f == MAP_FAILED) {
        probe_ret("fixed", -1, errno);
    }
    else {
        probe_note("fixed", "same-address=%d", f == a);
        munmap(f, page);
    }

    MAP_CHECK("len-0", mmap(NULL, 0, PROT_READ, MAP_ANON | MAP_PRIVATE, -1, 0));
    MAP_CHECK("neither-private-nor-shared", mmap(NULL, page, PROT_READ, MAP_ANON, -1, 0));
    MAP_CHECK("file-bad-fd", mmap(NULL, page, PROT_READ, MAP_PRIVATE, -1, 0));

    int fd = open("file", O_CREAT | O_RDWR | O_TRUNC, 0644);
    must(fd >= 0, "create file");
    must(write(fd, "hello", 5) == 5, "write file");
    MAP_CHECK("unaligned-offset", mmap(NULL, page, PROT_READ, MAP_PRIVATE, fd, 1));

    char *p = mmap(NULL, page, PROT_READ | PROT_WRITE, MAP_PRIVATE, fd, 0);
    must(p != MAP_FAILED, "private file map");
    int tail_zero = 1;
    for (size_t i = 5; i < page; i++)
        tail_zero &= p[i] == 0;
    probe_note("file-private", "content=%d tail-zero=%d", memcmp(p, "hello", 5) == 0, tail_zero);
    p[0] = 'J';
    char buf[5];
    must(pread(fd, buf, 5, 0) == 5, "pread after private write");
    probe_note("file-private-write", "file-changed=%d", buf[0] == 'J');
    munmap(p, page);

    p = mmap(NULL, page, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    must(p != MAP_FAILED, "shared file map");
    p[0] = 'J';
    must(munmap(p, page) == 0, "munmap shared");
    must(pread(fd, buf, 5, 0) == 5, "pread after shared write");
    probe_note("file-shared-write", "file-changed=%d", buf[0] == 'J');
    close(fd);

    fd = open("file", O_RDONLY);
    must(fd >= 0, "open read-only");
    MAP_CHECK("shared-write-on-rdonly-fd",
              mmap(NULL, page, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0));
    MAP_CHECK("private-write-on-rdonly-fd",
              mmap(NULL, page, PROT_READ | PROT_WRITE, MAP_PRIVATE, fd, 0));
    close(fd);
    return 0;
}
