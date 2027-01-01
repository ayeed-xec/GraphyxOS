// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The path operations under the T1 program's NSFileManager and NSData checks:
// stat, mkdir, rmdir, unlink, rename and directory listing.
// Spec: Docs/spec/syscall/files.md.

#include <dirent.h>
#include <fcntl.h>
#include <sys/mount.h>
#include <sys/stat.h>

#include "../../probe.h"

static void touch(const char *path, const char *text)
{
    int fd = open(path, O_CREAT | O_WRONLY | O_TRUNC, 0644);
    must(fd >= 0, path);
    must(write(fd, text, strlen(text)) == (ssize_t)strlen(text), path);
    must(close(fd) == 0, path);
}

static void list_dir(const char *check, const char *path)
{
    DIR *d = opendir(path);
    must(d != NULL, "opendir");
    int entries = 0, dot = 0, dotdot = 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        entries++;
        dot += strcmp(e->d_name, ".") == 0;
        dotdot += strcmp(e->d_name, "..") == 0;
    }
    closedir(d);
    probe_note(check, "entries=%d dot=%d dotdot=%d", entries, dot, dotdot);
}

// A name of 255 units that begins with a letter and its accent in one (U+00E9), and the same name
// with the two apart, which has 256 units: too long for a new file, but this one is there.
static void long_spellings(void)
{
    struct stat st;
    char composed[257] = "\xc3\xa9";
    char apart[258] = "e\xcc\x81";

    memset(composed + 2, 'x', 254);
    memset(apart + 3, 'x', 254);
    errno = 0;
    probe_ret("long-apart-absent", open(apart, O_CREAT | O_EXCL | O_WRONLY, 0644), errno);
    touch(composed, "one");
    CHECK("long-apart-stat", stat(apart, &st));
    errno = 0;
    probe_ret("long-apart-create", open(apart, O_CREAT | O_EXCL | O_WRONLY, 0644), errno);
    CHECK("long-apart-mkdir", mkdir(apart, 0755));
    CHECK("long-apart-unlink", unlink(apart));
    (void)unlink(composed);
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);

    // Answers below depend on the file system; record which one this run used.
    struct statfs fs;
    must(statfs(".", &fs) == 0, "statfs");
    probe_note("filesystem", "type=%s", fs.f_fstypename);

    umask(022);
    struct stat st;

    CHECK("mkdir", mkdir("d", 0777));
    must(stat("d", &st) == 0, "stat d");
    probe_note("mkdir-mode", "mode=0%o", (unsigned)(st.st_mode & 07777));
    probe_note("empty-dir-nlink", "nlink=%u", (unsigned)st.st_nlink);
    list_dir("empty-dir-listing", "d");
    CHECK("mkdir-exists", mkdir("d", 0777));
    CHECK("mkdir-missing-parent", mkdir("absent/child", 0777));

    touch("d/f", "one");
    must(stat("d/f", &st) == 0, "stat d/f");
    probe_note("stat-file", "regular=%d size=%lld nlink=%u", S_ISREG(st.st_mode),
               (long long)st.st_size, (unsigned)st.st_nlink);
    CHECK("stat-missing", stat("d/absent", &st));
    CHECK("stat-through-file", stat("d/f/x", &st));
    CHECK("mkdir-over-file", mkdir("d/f", 0777));
    list_dir("one-file-listing", "d");

    // The volume's case rule decides whether fileExistsAtPath: matches another case.
    errno = 0;
    probe_ret("stat-other-case", stat("D/F", &st), errno);

    CHECK("rmdir-not-empty", rmdir("d"));
    CHECK("rmdir-on-file", rmdir("d/f"));
    CHECK("unlink-on-dir", unlink("d"));
    CHECK("unlink-missing", unlink("d/absent"));

    // writeToFile:atomically: writes a temporary file and renames it over the target.
    touch("d/tmp", "two");
    CHECK("rename-over-file", rename("d/tmp", "d/f"));
    char buf[8] = {0};
    int fd = open("d/f", O_RDONLY);
    must(fd >= 0, "open renamed");
    must(read(fd, buf, sizeof buf - 1) >= 0, "read renamed");
    close(fd);
    probe_note("rename-over-file-content", "new=%d", strcmp(buf, "two") == 0);
    CHECK("rename-missing", rename("d/absent", "d/other"));
    must(mkdir("e", 0755) == 0, "mkdir e");
    CHECK("rename-file-over-dir", rename("d/f", "e"));
    CHECK("rename-dir-over-file", rename("e", "d/f"));
    CHECK("rename-dir-over-non-empty-dir", rename("e", "d"));

    CHECK("unlink", unlink("d/f"));
    CHECK("rmdir", rmdir("d"));
    CHECK("rmdir-dot", rmdir("e/."));
    long_spellings();
    return 0;
}
