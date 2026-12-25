// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// open and close: descriptor numbering, creation mode, and the errno for each
// refusal the T0 and T1 programs can meet. Spec: Docs/spec/syscall/open-close.md.

#include <fcntl.h>
#include <sys/stat.h>

#include "../../probe.h"

int main(int argc, char **argv)
{
    probe_enter(argc, argv);

    umask(022);
    int fd = open("file", O_CREAT | O_WRONLY, 0666);
    must(fd >= 0, "create file");
    must(write(fd, "hello", 5) == 5, "write file");
    must(close(fd) == 0, "close file");
    must(mkdir("dir", 0755) == 0, "mkdir dir");

    struct stat st;
    must(stat("file", &st) == 0, "stat file");
    probe_note("create-mode", "mode=0%o", (unsigned)(st.st_mode & 07777));

    // The lowest free descriptor is reused.
    int a = open("file", O_RDONLY);
    int b = open("file", O_RDONLY);
    must(a >= 0 && b >= 0, "open twice");
    must(close(a) == 0, "close first");
    int c = open("file", O_RDONLY);
    probe_note("lowest-free", "first=%d second=%d reopened=%d", a, b, c);
    close(b);
    close(c);

    CHECK("missing", open("absent", O_RDONLY));
    CHECK("empty-path", open("", O_RDONLY));
    CHECK("excl-exists", open("file", O_CREAT | O_EXCL | O_WRONLY, 0666));
    CHECK("file-as-dir-component", open("file/x", O_RDONLY));
    CHECK("o-directory-on-file", open("file", O_RDONLY | O_DIRECTORY));
    CHECK("dir-wronly", open("dir", O_WRONLY));
    CHECK("dir-rdwr", open("dir", O_RDWR));

    fd = open("dir", O_RDONLY);
    probe_note("dir-rdonly", "ok=%d", fd >= 0);
    if (fd >= 0)
        close(fd);

    char longname[257];
    memset(longname, 'n', 256);
    longname[256] = '\0';
    CHECK("name-256", open(longname, O_RDONLY));

    fd = open("file", O_WRONLY | O_TRUNC);
    must(fd >= 0, "open O_TRUNC");
    must(fstat(fd, &st) == 0, "fstat after O_TRUNC");
    probe_note("trunc", "size=%lld", (long long)st.st_size);
    close(fd);

    fd = open("file", O_RDONLY | O_CLOEXEC);
    must(fd >= 0, "open O_CLOEXEC");
    probe_note("cloexec", "fd_flags=%d", fcntl(fd, F_GETFD));
    close(fd);

    fd = open("file", O_RDONLY);
    must(fd >= 0, "open for double close");
    CHECK("close-once", close(fd));
    CHECK("close-again", close(fd));
    CHECK("close-minus-1", close(-1));

    // T0 writes to /dev/console as root; record the node the kernel provides and
    // what an ordinary user gets when opening it.
    if (stat("/dev/console", &st) == 0)
        probe_note("console-node", "type=%s mode=0%o uid=%u gid=%u",
                   S_ISCHR(st.st_mode) ? "chr" : "other", (unsigned)(st.st_mode & 07777),
                   (unsigned)st.st_uid, (unsigned)st.st_gid);
    else
        probe_note("console-node", "stat-errno=%s(%d)", probe_errno_name(errno), errno);
    errno = 0;
    fd = open("/dev/console", O_WRONLY | O_NOCTTY);
    probe_ret("console-open-user", fd >= 0 ? 0 : -1, errno);
    if (fd >= 0)
        close(fd);
    return 0;
}
