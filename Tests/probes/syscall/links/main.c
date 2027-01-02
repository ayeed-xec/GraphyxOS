// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The names of a file that has several: the id that each has, the path and the parent that an id
// gives, and the order in which the file system goes from one to the next (the call that
// bsd/vfs/vfs_fsevents.c makes for its events).
// Design: Docs/design/apfs/xnu-integration.md.

#include <fcntl.h>
#include <sys/attr.h>
#include <sys/fsgetpath.h>
#include <sys/ioccom.h>
#include <sys/mount.h>
#include <sys/stat.h>

#include "../../probe.h"

#define NEXT_LINK _IOWR('J', 10, uint64_t) // as vfs_fsevents.c has it

struct __attribute__((packed)) answer {
    uint32_t length;
    attribute_set_t returned;
    attrreference_t name;
    fsobj_id_t object;
    uint64_t file;
    uint64_t parent;
    uint64_t link;
    char text[1024];
};

static struct statfs volume;

static struct attrlist wanted(void)
{
    struct attrlist list = {.bitmapcount = ATTR_BIT_MAP_COUNT};

    list.commonattr = ATTR_CMN_RETURNED_ATTRS | ATTR_CMN_NAME | ATTR_CMN_OBJID | ATTR_CMN_FILEID |
                      ATTR_CMN_PARENTID;
    list.forkattr = ATTR_CMNEXT_LINKID;
    return list;
}

static uint64_t show(const char *check, int result, const struct answer *a)
{
    if (result != 0) {
        probe_ret(check, result, errno);
        return 0;
    }
    probe_note(check, "name=%s object=%u file=%llu parent=%llu link=%llu",
               (const char *)&a->name + a->name.attr_dataoffset, a->object.fid_objno,
               (unsigned long long)a->file, (unsigned long long)a->parent,
               (unsigned long long)a->link);
    return a->link;
}

static uint64_t by_path(const char *check, const char *path)
{
    struct attrlist list = wanted();
    struct answer a;

    memset(&a, 0, sizeof(a));
    return show(check,
                getattrlist(path, &list, &a, sizeof(a),
                            FSOPT_ATTR_CMN_EXTENDED | FSOPT_PACK_INVAL_ATTRS | FSOPT_NOFOLLOW),
                &a);
}

static void path_of(const char *check, uint64_t id)
{
    char path[MAXPATHLEN] = "";
    const ssize_t n = fsgetpath(path, sizeof(path), &volume.f_fsid, id);
    const int error = errno;
    const char *last = strrchr(path, '/');

    if (n < 0)
        probe_ret(check, -1, error);
    else
        probe_note(check, "id=%llu last=%s", (unsigned long long)id,
                   last != NULL ? last + 1 : path);
}

// From one id to the next, and once more after the end.
static void walk(const char *check, uint64_t from)
{
    uint64_t id = from;

    for (int step = 0; step < 6; step++) {
        const uint64_t before = id;
        const int result = fsctl(volume.f_mntonname, NEXT_LINK, &id, 0);

        if (result != 0) {
            probe_ret(check, result, errno);
            return;
        }
        probe_note(check, "from=%llu to=%llu", (unsigned long long)before, (unsigned long long)id);
        if (id == 0)
            return;
    }
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);
    must(statfs(".", &volume) == 0, "statfs");
    probe_note("filesystem", "type=%s", volume.f_fstypename);
    must(mkdir("one", 0755) == 0 && mkdir("two", 0755) == 0, "mkdir");

    int fd = open("one/first", O_CREAT | O_EXCL | O_RDWR, 0644);
    must(fd >= 0, "open");
    const uint64_t alone = by_path("single", "one/first");
    walk("single-next", alone);

    must(link("one/first", "two/second") == 0 && link("one/first", "one/third") == 0, "link");
    const uint64_t first = by_path("first", "one/first");
    const uint64_t second = by_path("second", "two/second");
    const uint64_t third = by_path("third", "one/third");
    by_path("first-again", "one/first");
    struct stat st;
    must(fstat(fd, &st) == 0, "fstat");

    path_of("path-first", first);
    path_of("path-second", second);
    path_of("path-third", third);
    path_of("path-file", st.st_ino);
    walk("next-from-first", first);
    walk("next-from-second", second);
    walk("next-from-third", third);
    walk("next-from-file", st.st_ino);
    struct stat directory;
    must(stat("one", &directory) == 0, "stat");
    walk("next-from-directory", directory.st_ino);
    walk("next-from-nothing", 0);

    must(unlink("one/first") == 0, "unlink");
    path_of("path-removed", first);
    walk("next-from-removed", first);
    path_of("path-file-after", st.st_ino);
    by_path("second-after", "two/second");
    must(unlink("two/second") == 0, "unlink");
    walk("next-from-last", by_path("last", "one/third"));
    close(fd);
    return 0;
}
