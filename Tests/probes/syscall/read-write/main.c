// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// read and write: counts at end of file, zero-length transfers, append mode and
// the errno for each refusal. Spec: Docs/spec/syscall/read-write.md.

#include <fcntl.h>
#include <sys/stat.h>

#include "../../probe.h"

int main(int argc, char **argv)
{
    probe_enter(argc, argv);

    int fd = open("file", O_CREAT | O_RDWR | O_TRUNC, 0644);
    must(fd >= 0, "create file");
    CHECK("write-5", write(fd, "hello", 5));
    CHECK("write-0", write(fd, "x", 0));
    must(lseek(fd, 0, SEEK_SET) == 0, "rewind");

    char buf[100];
    CHECK("read-short", read(fd, buf, sizeof buf));
    CHECK("read-at-eof", read(fd, buf, sizeof buf));
    CHECK("read-0", read(fd, buf, 0));
    CHECK("write-efault", write(fd, (const void *)8, 4));
    CHECK("read-efault", pread(fd, (void *)8, 4, 0));
    close(fd);

    fd = open("file", O_RDONLY);
    must(fd >= 0, "open read-only");
    CHECK("write-on-rdonly", write(fd, "x", 1));
    close(fd);

    fd = open("file", O_WRONLY);
    must(fd >= 0, "open write-only");
    CHECK("read-on-wronly", read(fd, buf, 1));
    close(fd);

    // O_APPEND writes at the end even after a seek to the start.
    fd = open("file", O_WRONLY | O_APPEND);
    must(fd >= 0, "open append");
    must(lseek(fd, 0, SEEK_SET) == 0, "seek append");
    must(write(fd, "!", 1) == 1, "append write");
    struct stat st;
    must(fstat(fd, &st) == 0, "fstat append");
    probe_note("append", "size=%lld offset=%lld", (long long)st.st_size,
               (long long)lseek(fd, 0, SEEK_CUR));
    close(fd);

    must(mkdir("dir", 0755) == 0, "mkdir dir");
    fd = open("dir", O_RDONLY);
    must(fd >= 0, "open dir");
    CHECK("read-on-dir", read(fd, buf, sizeof buf));
    close(fd);

    CHECK("read-minus-1", read(-1, buf, 1));
    CHECK("write-closed", write(fd, "x", 1));
    return 0;
}
