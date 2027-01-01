// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// What an FSRef follows, and the errors of the four File Manager calls that programs bind. It
// writes only in the folder of this run.

#include "../coreservices.h"

#include <fcntl.h>
#include <limits.h>
#include <sys/stat.h>

static char work[PATH_MAX];

static void touch(const char *name)
{
    const int fd = open(name, O_CREAT | O_TRUNC | O_WRONLY, 0644);
    must(fd >= 0, name);
    close(fd);
}

// The path below the folder of the run; other paths as they are, but without the names that
// macOS gives the temporary folders of one user.
static const char *shown(const char *path)
{
    if (strncmp(path, work, strlen(work)) == 0)
        return path[strlen(work)] == '\0' ? "<work>" : path + strlen(work) + 1;
    if (strstr(path, "/var/folders/") != NULL)
        return "<per-user temporary folder>";
    return path;
}

static OSStatus make(const char *check, const char *path, FSRef *ref)
{
    Boolean directory = 9;
    const OSStatus status = FSPathMakeRef((const UInt8 *)path, ref, &directory);
    probe_note("make", "case=%s status=%d directory=%d", check, (int)status, directory);
    return status;
}

static void path_of(const char *check, const FSRef *ref)
{
    UInt8 path[PATH_MAX] = "";
    const OSStatus status = FSRefMakePath(ref, path, sizeof(path));
    probe_note("path", "case=%s status=%d path=%s", check, (int)status,
               status == noErr ? shown((const char *)path) : "-");
}

static void references(void)
{
    FSRef file;
    FSRef other;
    FSRef folder;
    char name[PATH_MAX + 16];

    must(mkdir("one", 0755) == 0 && mkdir("two", 0755) == 0, "mkdir");
    touch("one/file");
    probe_note("size", "bytes=%zu", sizeof(FSRef));

    make("absolute-missing", "/nonexistent-folder/file", &other);
    make("relative", "one/file", &other);
    make("empty", "", &other);
    snprintf(name, sizeof(name), "%s/one/file/below", work);
    make("below-a-file", name, &other);
    snprintf(name, sizeof(name), "%s/one/", work);
    make("folder-with-slash", name, &folder);
    path_of("folder-with-slash", &folder);
    make("root", "/", &other);
    path_of("root", &other);

    snprintf(name, sizeof(name), "%s/one/file", work);
    must(make("file", name, &file) == noErr, "FSPathMakeRef");
    path_of("file", &file);
    must(make("file-again", name, &other) == noErr, "FSPathMakeRef");
    probe_note("bytes", "case=same-file equal=%d", memcmp(&file, &other, sizeof(file)) == 0);
    probe_note("compare", "case=same-file status=%d", FSCompareFSRefs(&file, &other));
    probe_note("compare", "case=file-and-folder status=%d", FSCompareFSRefs(&file, &folder));

    must(symlink("file", "one/symbolic") == 0, "symlink");
    must(link("one/file", "one/hard") == 0, "link");
    snprintf(name, sizeof(name), "%s/one/symbolic", work);
    make("symbolic-link", name, &other);
    path_of("symbolic-link", &other);
    probe_note("compare", "case=symbolic-link status=%d", FSCompareFSRefs(&file, &other));
    snprintf(name, sizeof(name), "%s/one/hard", work);
    make("hard-link", name, &other);
    path_of("hard-link", &other);
    probe_note("compare", "case=hard-link status=%d", FSCompareFSRefs(&file, &other));
    must(unlink("one/hard") == 0, "unlink");

    for (UInt32 size = 0; size <= 8; size += 4) {
        UInt8 small[16] = "unchanged";
        probe_note("small-buffer", "size=%u status=%d", (unsigned)size,
                   (int)FSRefMakePath(&file, small, size));
    }

    must(rename("one/file", "one/renamed") == 0, "rename");
    path_of("renamed", &file);
    must(rename("one/renamed", "two/moved") == 0, "rename");
    path_of("moved", &file);
    touch("one/file");
    path_of("moved-and-old-name-taken", &file);
    must(rename("two", "three") == 0, "rename");
    path_of("parent-renamed", &file);
    must(unlink("three/moved") == 0, "unlink");
    path_of("deleted", &file);
    probe_note("compare", "case=deleted-with-itself status=%d", FSCompareFSRefs(&file, &file));
    touch("three/moved");
    path_of("deleted-and-made-again", &file);

    memset(&other, 0, sizeof(other));
    path_of("zeros", &other);
    probe_note("compare", "case=zeros-with-file status=%d", FSCompareFSRefs(&other, &file));
    memset(&other, 0xa5, sizeof(other));
    path_of("pattern", &other);
}

static void path_options(void)
{
    static const char *const names[] = {"list/link", "list/dangling", "list/missing"};
    char name[PATH_MAX + 32];

    must(mkdir("list", 0755) == 0, "mkdir");
    touch("list/file");
    must(mkdir("list/folder", 0755) == 0, "mkdir");
    must(symlink("file", "list/link") == 0, "symlink");
    must(symlink("nowhere", "list/dangling") == 0, "symlink");
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        snprintf(name, sizeof(name), "%s/%s", work, names[i]);
        for (OptionBits options = 0; options <= 1; options++) {
            FSRef ref;
            Boolean directory = 9;
            const OSStatus status =
                FSPathMakeRefWithOptions((const UInt8 *)name, options, &ref, &directory);
            probe_note("make-options", "path=%s options=%u status=%d directory=%d", names[i],
                       (unsigned)options, (int)status, directory);
            if (status == noErr)
                path_of(names[i], &ref);
        }
    }
}

// The four entries of the folder that path_options made, two at a time.
static void iterate(void)
{
    char name[PATH_MAX + 16];
    FSRef folder;
    FSRef refs[2];
    FSIterator iterator = NULL;

    snprintf(name, sizeof(name), "%s/list", work);
    must(make("list", name, &folder) == noErr, "FSPathMakeRef");
    OSErr status = FSOpenIterator(&folder, kFSIterateFlat, &iterator);
    probe_note("iterator-open", "status=%d", status);
    if (status != noErr)
        return;
    for (int round = 0; round < 4; round++) {
        ItemCount got = 99;
        Boolean changed = 9;
        status = FSGetCatalogInfoBulk(iterator, 2, &got, &changed, kFSCatInfoNone, NULL, refs, NULL,
                                      NULL);
        probe_note("iterator-bulk", "round=%d status=%d count=%lu changed=%d", round, status,
                   (unsigned long)got, changed);
        for (ItemCount i = 0; i < got && i < 2; i++)
            path_of("iterator", &refs[i]);
    }
    probe_note("iterator-close", "status=%d", FSCloseIterator(iterator));
}

static void comments(void)
{
    static const OSStatus codes[] = {0,    -35,   -36,   -43,   -50,    -120,   -128,
                                     -600, -1701, -1712, -1728, -10810, -10814, 123456};
    for (size_t i = 0; i < sizeof(codes) / sizeof(codes[0]); i++) {
        const char *const comment = GetMacOSStatusCommentString(codes[i]);
        probe_note("status-comment", "status=%d text=%s", (int)codes[i],
                   comment != NULL ? comment : "null");
    }
}

static void folders(void)
{
    static const struct {
        const char *name;
        FSVolumeRefNum volume;
    } domains[] = {{"user", kUserDomain},
                   {"local", kLocalDomain},
                   {"network", kNetworkDomain},
                   {"system", kSystemDomain},
                   {"disk", kOnAppropriateDisk}};
    static const OSType types[] = {'docs', 'desk', 'pref', 'asup', 'cach', 'temp', 'trsh', 'apps',
                                   'dlib', 'flnt', 'down', 'cusr', 'usrs', 'macs', 'zzzz'};

    // createFolder is always false: nothing is made.
    for (size_t i = 0; i < sizeof(types) / sizeof(types[0]); i++) {
        for (size_t j = 0; j < sizeof(domains) / sizeof(domains[0]); j++) {
            FSRef ref;
            UInt8 path[PATH_MAX] = "";
            const OSErr status = FSFindFolder(domains[j].volume, types[i], false, &ref);
            if (status == noErr && FSRefMakePath(&ref, path, sizeof(path)) != noErr)
                path[0] = '\0';
            probe_note("folder", "type=%c%c%c%c domain=%s status=%d path=%s",
                       (int)(types[i] >> 24) & 0xff, (int)(types[i] >> 16) & 0xff,
                       (int)(types[i] >> 8) & 0xff, (int)types[i] & 0xff, domains[j].name, status,
                       status == noErr ? shown((const char *)path) : "-");
        }
    }
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);
    must(getcwd(work, sizeof(work)) != NULL, "getcwd");
    references();
    path_options();
    iterate();
    comments();
    folders();
    return 0;
}
