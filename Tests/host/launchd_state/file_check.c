/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * state_file.c on the disk of disk.h. A write is stopped after every call, the disk
 * loses any part of what was not synced, and then the file is read: it has to be the
 * old or the new one. The same with every call failing in every way.
 */

#include "check.h"
#include "disk.h"

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>

#define NAME "disabled.plist"
#define DAMAGED NAME ".damaged"
#define NEW_PART ".new-"
#define CAP 48

static const char old_text[] = "the old content";
static const char new_text[] = "NEW CONTENT, longer.";
static const char third_text[] = "third";
static const char older_text[] = "damaged long ago";

enum start {
    START_NOTHING,
    START_OLD,
    START_LEFTOVERS,
    START_DAMAGED,           /* the old file is to be set aside */
    START_DAMAGED_TWICE,     /* and there is one from another time */
    START_DAMAGED_LINKED,    /* and an earlier try has linked it already */
    START_DAMAGED_DIRECTORY, /* and its second name is that of a directory */
    START_NO_LINKS,          /* and the file system has no links */
    STARTS,
};

enum content { MISSING, REFUSED, OLD, NEW, THIRD, OLDER, WRONG };

static struct disk_record *record;
static unsigned long cuts;

static bool aside(enum start start)
{
    return start >= START_DAMAGED;
}

static void start_disk(struct disk *disk, enum start start, bool no_medium)
{
    int node;

    disk_init(disk);
    disk->no_medium = no_medium;
    if (start == START_NOTHING) {
        return;
    }
    node = disk_put(disk, NAME, S_IFREG | 0644, old_text);
    if (start == START_LEFTOVERS) {
        disk_put(disk, NAME ".new-00000000000000aa", S_IFREG | 0600, "half");
        disk_put(disk, NAME ".new-00000000000000bb", S_IFREG | 0600, "");
        disk_put(disk, "disabled.501.plist.new-00000000000000cc", S_IFREG | 0600, "not mine");
        disk_put(disk, NAME ".new-00000000000000XY", S_IFREG | 0600, "nor this");
    }
    if (start == START_DAMAGED_TWICE) {
        disk_put(disk, DAMAGED, S_IFREG | 0644, older_text);
    }
    if (start == START_DAMAGED_DIRECTORY) {
        disk_put(disk, DAMAGED, S_IFDIR | 0755, "with something in it");
    }
    if (start == START_DAMAGED_LINKED) {
        for (size_t i = 0; i < DISK_NAMES; i++) {
            if (disk->names[i].n == 0) {
                strcpy(disk->names[i].text, DAMAGED);
                disk->names[i].n = 1;
                disk->names[i].node[0] = node;
                break;
            }
        }
    }
    if (start == START_NO_LINKS) {
        disk->no_links = true;
        disk->ordered = true;
    }
}

static enum content content_of(const void *bytes, size_t length)
{
    static const struct {
        const char *text;
        enum content content;
    } known[] = {{old_text, OLD}, {new_text, NEW}, {third_text, THIRD}, {older_text, OLDER}};

    for (size_t i = 0; i < sizeof(known) / sizeof(known[0]); i++) {
        if (length == strlen(known[i].text) && memcmp(bytes, known[i].text, length) == 0) {
            return known[i].content;
        }
    }
    return WRONG;
}

static enum content read_name(struct disk *disk, const char *name)
{
    struct state_files files = disk_files(disk);
    unsigned char *bytes = NULL;
    size_t length = 0;
    int error = state_file_read(&files, DISK_DIRECTORY, name, CAP, &bytes, &length);
    enum content content;

    CHECK((error == 0) == (bytes != NULL));
    if (error != 0) {
        return error == ENOENT ? MISSING : error == EPERM ? REFUSED : WRONG;
    }
    content = content_of(bytes, length);
    free(bytes);
    return content;
}

/* What is under the name, whoever may read it. */
static enum content peek(const struct disk *disk, const char *name)
{
    int node = disk_find(disk, name);

    return node == NO_NODE ? MISSING : content_of(disk->nodes[node].bytes, disk->nodes[node].size);
}

static int write_text(struct disk *disk, const char *text, bool set_aside)
{
    struct state_files files = disk_files(disk);

    return state_file_write(&files, DISK_DIRECTORY, NAME, (const unsigned char *)text, strlen(text),
                            set_aside);
}

static void check_state(struct disk *disk, enum start start, bool saved)
{
    enum content content = read_name(disk, NAME);
    bool renamed =
        (disk->failed_kinds & (1u << CALL_LINK | 1u << CALL_RENAME | 1u << CALL_RANDOM)) != 0;

    if (saved) {
        CHECK_INT(content, NEW);
    }
    if (start == START_NOTHING) {
        CHECK(content == MISSING || content == NEW);
    }
    else if (!aside(start)) {
        CHECK(content == OLD || content == NEW);
    }
    else if (content != NEW) {
        /* The damaged one is there, or it was renamed when a link was not to be had. */
        CHECK(content == OLD || (content == MISSING && (start == START_NO_LINKS || renamed)));
    }
    if (start == START_NO_LINKS && (disk->failed_kinds & 1u << CALL_RENAME) != 0) {
        return; /* the only way to keep it did not work */
    }
    /* A rename loses the file only on this disk, which keeps one name and not the other. */
    if (aside(start) && peek(disk, NAME) != OLD &&
        !(renamed && !disk->ordered && content == MISSING)) {
        CHECK_INT(peek(disk, DAMAGED), OLD);
    }
}

/* Every disk that a power cut can leave, and that the next write works on it. */
static void check_cuts(const struct disk *disk, enum start start, bool saved)
{
    static struct disk after;

    for (unsigned long i = 0; disk_cut(disk, i, &after); i++) {
        cuts++;
        check_state(&after, start, saved);
        if (i % 7 == 0) {
            CHECK_INT(write_text(&after, third_text, false), 0);
            CHECK_INT(read_name(&after, NAME), THIRD);
            CHECK_INT(disk_count(&after, NEW_PART), start == START_LEFTOVERS ? 2 : 0);
            CHECK_INT(after.bad_calls, 0);
        }
    }
}

static int write_and_cut(struct disk *disk, enum start start)
{
    int error;

    record->n = 0;
    disk->record = record;
    check_cuts(disk, start, false);
    error = write_text(disk, new_text, aside(start));
    disk->record = NULL;
    CHECK(!disk_open_files(disk));
    CHECK_INT(disk->bad_calls, 0);
    for (size_t i = 0; i < record->n; i++) {
        check_cuts(&record->at[i], start, false);
    }
    disk->kinds = 0;
    check_cuts(disk, start, error == 0);
    check_state(disk, start, error == 0);
    return error;
}

static void test_cuts(void)
{
    static struct disk disk;

    for (enum start start = 0; start < STARTS; start++) {
        for (int no_medium = 0; no_medium < 2; no_medium++) {
            start_disk(&disk, start, no_medium != 0);
            CHECK_INT(write_and_cut(&disk, start), 0);
            CHECK(record->n > 6);
            CHECK_INT(disk.nodes[disk_find(&disk, NAME)].mode, S_IFREG | 0644);
            CHECK_INT(disk_count(&disk, NEW_PART), start == START_LEFTOVERS ? 2 : 0);
        }
    }
}

static void test_write_faults(void)
{
    static const int errors[] = {EIO, ENOSPC, EROFS, EINTR};
    static struct disk disk;
    static struct disk after;

    for (enum start start = 0; start < STARTS; start++) {
        for (unsigned way = 0; way < 4u * 4u; way++) {
            int calls;

            for (int at = 1;; at++) {
                int error;

                start_disk(&disk, start, at % 2 != 0);
                disk.kinds = (1u << CALL_KINDS) - 1;
                disk.fail_at = at;
                disk.error = errors[way % 4];
                disk.sticky = (way & 4u) != 0;
                disk.done_also = (way & 8u) != 0;
                error = write_and_cut(&disk, start);
                calls = disk.calls;
                if (calls < at) {
                    CHECK_INT(error, 0);
                    break;
                }
                if (error != 0 && !disk.done_also) {
                    CHECK_INT(error, disk.error);
                }
                if (disk.error == EINTR && !disk.sticky && !disk.done_also) {
                    CHECK_INT(error, 0);
                }
                if (!disk.sticky && !disk.done_also && disk.failed != CALL_UNLINK &&
                    start != START_LEFTOVERS) {
                    /* Only a removal that failed itself leaves something. */
                    CHECK_INT(disk_count(&disk, NEW_PART), 0);
                }
                /* Whatever it was, the next one works when the disk does. */
                disk.fail_at = 0;
                CHECK_INT(write_text(&disk, third_text, false), 0);
                for (unsigned long i = 0; disk_cut(&disk, i, &after); i++) {
                    CHECK_INT(read_name(&after, NAME), THIRD);
                }
                CHECK_INT(disk_count(&disk, NEW_PART), start == START_LEFTOVERS ? 2 : 0);
            }
            CHECK(calls > 10);
        }
    }
}

static void test_read_faults(void)
{
    static const int errors[] = {EIO, ENOSPC, EROFS, EINTR};
    static struct disk disk;
    struct state_files files = disk_files(&disk);

    for (unsigned way = 0; way < 8; way++) {
        for (int at = 1;; at++) {
            unsigned char *bytes = NULL;
            size_t length = 0;
            int error;

            start_disk(&disk, START_OLD, false);
            disk.kinds = (1u << CALL_KINDS) - 1;
            disk.fail_at = at;
            disk.error = errors[way % 4];
            disk.sticky = way >= 4;
            error = state_file_read(&files, DISK_DIRECTORY, NAME, CAP, &bytes, &length);
            CHECK(!disk_open_files(&disk));
            if (disk.calls < at || (disk.error == EINTR && !disk.sticky)) {
                CHECK_INT(error, 0);
                CHECK_INT(content_of(bytes, length), OLD);
            }
            else {
                CHECK_INT(error, disk.error);
                CHECK(bytes == NULL && length == 0);
            }
            free(bytes);
            if (disk.calls < at) {
                CHECK(at > 5);
                break;
            }
        }
    }
    start_disk(&disk, START_OLD, false);
    disk.no_memory = true;
    {
        unsigned char *bytes = NULL;
        size_t length = 0;

        CHECK_INT(state_file_read(&files, DISK_DIRECTORY, NAME, CAP, &bytes, &length), ENOMEM);
        CHECK(!disk_open_files(&disk));
    }
}

static int read_error(struct disk *disk, const char *name, size_t cap)
{
    struct state_files files = disk_files(disk);
    unsigned char *bytes = NULL;
    size_t length = 0;
    int error = state_file_read(&files, DISK_DIRECTORY, name, cap, &bytes, &length);

    free(bytes);
    CHECK(!disk_open_files(disk));
    return error;
}

static void test_refusals(void)
{
    static const char *const bad_names[] = {"", ".", "..", "a/b", "/a", ".hidden"};
    static struct disk disk;
    struct state_files files = disk_files(&disk);
    const size_t length = strlen(old_text);
    struct disk_node *node;
    char name[300];

    start_disk(&disk, START_OLD, false);
    node = &disk.nodes[disk_find(&disk, NAME)];
    CHECK_INT(read_error(&disk, NAME, length), 0);
    CHECK_INT(read_error(&disk, NAME, length - 1), EFBIG);
    CHECK_INT(read_error(&disk, NAME, SIZE_MAX), EINVAL);
    CHECK_INT(read_error(&disk, "other", CAP), ENOENT);

    /* A file that is not as long as it said is not given as a whole one. */
    disk.more = 1;
    CHECK_INT(read_error(&disk, NAME, CAP), EIO);
    disk.more = -1;
    CHECK_INT(read_error(&disk, NAME, CAP), EIO);
    disk.more = 0;

    node->uid = 501;
    CHECK_INT(read_error(&disk, NAME, CAP), EPERM);
    node->uid = DISK_OWNER;
    for (mode_t bit = 1; bit < 01000; bit <<= 1) {
        node->mode = S_IFREG | 0400 | bit;
        CHECK_INT(read_error(&disk, NAME, CAP), bit == 020 || bit == 02 ? EPERM : 0);
    }
    node->mode = S_IFIFO | 0644;
    CHECK_INT(read_error(&disk, NAME, CAP), EPERM);
    node->mode = S_IFLNK | 0755;
    CHECK_INT(read_error(&disk, NAME, CAP), EPERM);
    node->mode = S_IFREG | 0644;
    /* Anybody can make a link. */
    node->counted = 2;
    CHECK_INT(read_name(&disk, NAME), OLD);
    node->counted = 0;

    /* A directory that others can write in, or of somebody else. */
    for (mode_t bit = 1; bit < 01000; bit <<= 1) {
        int want = bit == 020 || bit == 02 ? EPERM : 0;

        disk.mode = S_IFDIR | 0500 | bit;
        CHECK_INT(read_error(&disk, NAME, CAP), want);
        CHECK_INT(write_text(&disk, old_text, false), want);
    }
    disk.mode = S_IFDIR | 0755;
    disk.uid = 501;
    CHECK_INT(read_error(&disk, NAME, CAP), EPERM);
    CHECK_INT(write_text(&disk, new_text, true), EPERM);
    disk.uid = DISK_OWNER;
    disk.mode = S_IFREG | 0644;
    CHECK_INT(read_error(&disk, NAME, CAP), EPERM);
    disk.mode = S_IFDIR | 0755;
    CHECK_INT(read_name(&disk, NAME), OLD);

    for (size_t i = 0; i < sizeof(bad_names) / sizeof(bad_names[0]); i++) {
        CHECK_INT(read_error(&disk, bad_names[i], CAP), EINVAL);
        CHECK_INT(state_file_write(&files, DISK_DIRECTORY, bad_names[i], (const unsigned char *)"x",
                                   1, false),
                  EINVAL);
    }
    memset(name, 'n', sizeof(name));
    name[256 - 21] = '\0';
    CHECK_INT(read_error(&disk, name, CAP), EINVAL);
    CHECK_INT(disk.bad_calls, 0);
}

/* Whatever has the second name, and whatever the damaged file is, the write is made. */
static void test_second_name(void)
{
    static const mode_t types[] = {S_IFREG, S_IFLNK, S_IFIFO, S_IFDIR};
    static struct disk disk;
    const size_t ntypes = sizeof(types) / sizeof(types[0]);

    for (size_t i = 0; i < ntypes * ntypes * 3; i++) {
        mode_t old = types[i % ntypes];
        mode_t second = types[i / ntypes % ntypes];
        const char *held = i / (ntypes * ntypes) == 0 ? "" : "kept";
        bool moves = second == S_IFDIR ? old != S_IFDIR || held[0] != '\0' : old == S_IFDIR;
        int before;
        int node;

        disk_init(&disk);
        disk.no_links = i / (ntypes * ntypes) == 2;
        node = disk_put(&disk, NAME, old | 0644, old_text);
        before = disk_put(&disk, DAMAGED, second | 0755, held);
        CHECK_INT(write_text(&disk, new_text, true), 0);
        CHECK_INT(read_name(&disk, NAME), NEW);
        CHECK_INT(disk_find(&disk, DAMAGED), node);
        /* No directory is lost. */
        CHECK_INT(disk_count(&disk, DAMAGED "-"), moves);
        CHECK(!moves || disk.nodes[before].size == strlen(held));
        CHECK_INT(disk_count(&disk, NEW_PART), 0);
        CHECK_INT(disk.bad_calls, 0);
    }

    /* Nothing can have the second name: the write counts more. */
    start_disk(&disk, START_DAMAGED_DIRECTORY, false);
    disk.busy = DAMAGED;
    CHECK_INT(write_text(&disk, new_text, true), 0);
    CHECK_INT(read_name(&disk, NAME), NEW);
    CHECK_INT(disk_count(&disk, NEW_PART), 0);

    /* No room for one more name in the directory. */
    start_disk(&disk, START_DAMAGED_TWICE, false);
    disk.kinds = 1u << CALL_LINK;
    disk.fail_at = 1;
    disk.sticky = true;
    disk.error = ENOSPC;
    CHECK_INT(write_text(&disk, new_text, true), 0);
    CHECK_INT(read_name(&disk, NAME), NEW);
    CHECK_INT(peek(&disk, DAMAGED), OLD);
}

/* Writes that never get to clean up must not fill the directory. */
static void test_leftovers(void)
{
    static struct disk disk;
    char name[64];

    start_disk(&disk, START_OLD, false);
    for (int i = 0; i < 20; i++) {
        snprintf(name, sizeof(name), "%s.new-%016x", NAME, 0xabc000u + (unsigned)i);
        disk_put(&disk, name, S_IFREG | 0600, "");
    }
    for (int i = 0; i < 3; i++) {
        CHECK_INT(write_text(&disk, new_text, false), 0);
    }
    CHECK_INT(disk_count(&disk, NEW_PART), 0);

    start_disk(&disk, START_OLD, false);
    disk.error = EIO;
    disk.fail_at = 1;
    disk.sticky = true;
    disk.kinds = 1u << CALL_WRITE | 1u << CALL_UNLINK;
    for (int i = 0; i < 20; i++) {
        CHECK_INT(write_text(&disk, new_text, false), EIO);
    }
    CHECK_INT(disk_count(&disk, NEW_PART), 8);
    CHECK_INT(read_name(&disk, NAME), OLD);
    disk.fail_at = 0;
    CHECK_INT(write_text(&disk, new_text, false), 0);
    CHECK_INT(disk_count(&disk, NEW_PART), 0);
}

void run_file_tests(void)
{
    record = malloc(sizeof(*record));
    if (record == NULL) {
        abort();
    }
    test_cuts();
    test_write_faults();
    test_read_faults();
    test_refusals();
    test_second_name();
    test_leftovers();
    printf("state_file: %lu disks after a power cut\n", cuts);
    free(record);
}
