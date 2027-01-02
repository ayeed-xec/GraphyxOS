/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * state_file.c on the disk of disk.h. A write is stopped after every call, the disk
 * loses any part of what was not synced, and then the file is read: it has to be the
 * old or the new one. The same with every call failing in every way. The copy that a
 * write keeps as "<name>.previous" is a file that was good at every one of these points.
 */

#include "check.h"
#include "disk.h"

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>

#define NAME "disabled.plist"
#define DAMAGED NAME ".damaged"
#define PREVIOUS NAME ".previous"
#define NEW_PART ".new-"
#define CAP 48

static const char old_text[] = "the old content";
static const char new_text[] = "NEW CONTENT, longer.";
static const char third_text[] = "third";
static const char older_text[] = "damaged long ago";
static const char before_text[] = "one write before";

enum start {
    START_NOTHING,
    START_OLD,
    START_LEFTOVERS,
    START_PREVIOUS,          /* the old file and the copy of the one before it */
    START_ONLY_PREVIOUS,     /* no file, and the copy that a crash left */
    START_DAMAGED,           /* the old file is to be set aside */
    START_DAMAGED_TWICE,     /* and there is one from another time */
    START_DAMAGED_LINKED,    /* and an earlier try has linked it already */
    START_DAMAGED_DIRECTORY, /* and its second name is that of a directory */
    START_NO_LINKS,          /* and the file system has no links */
    START_DAMAGED_PREVIOUS,  /* and there is a good copy of the one before it */
    STARTS,
};

enum content { MISSING, REFUSED, OLD, NEW, THIRD, OLDER, BEFORE, WRONG };

/* The steps of a write that keeps a copy, in their order. */
enum step {
    STEP_NONE,
    STEP_LINKED,          /* the old file has a second name */
    STEP_PREVIOUS,        /* which is that of the previous copy */
    STEP_PREVIOUS_SYNCED, /* and on the disk */
    STEP_NAMED,           /* the new file has the name */
    STEP_NAMED_SYNCED,
    STEPS,
};

static struct disk_record *record;
static unsigned long cuts;
static unsigned long stops[STEPS]; /* writes that were stopped at each step */
static int previous_node;          /* of the copy that start_disk made */

static bool aside(enum start start)
{
    return start >= START_DAMAGED;
}

static bool has_previous(enum start start)
{
    return start == START_PREVIOUS || start == START_ONLY_PREVIOUS ||
           start == START_DAMAGED_PREVIOUS;
}

static void start_disk(struct disk *disk, enum start start, bool no_medium)
{
    int node;

    disk_init(disk);
    disk->no_medium = no_medium;
    previous_node = NO_NODE;
    if (has_previous(start)) {
        previous_node = disk_put(disk, PREVIOUS, S_IFREG | 0644, before_text);
    }
    if (start == START_NOTHING || start == START_ONLY_PREVIOUS) {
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
    } known[] = {{old_text, OLD},
                 {new_text, NEW},
                 {third_text, THIRD},
                 {older_text, OLDER},
                 {before_text, BEFORE}};

    for (size_t i = 0; i < sizeof(known) / sizeof(known[0]); i++) {
        if (length == strlen(known[i].text) && memcmp(bytes, known[i].text, length) == 0) {
            return known[i].content;
        }
    }
    return WRONG;
}

static enum content content_read(int error, unsigned char *bytes, size_t length)
{
    enum content content;

    CHECK((error == 0) == (bytes != NULL));
    if (error != 0) {
        return error == ENOENT ? MISSING : error == EPERM ? REFUSED : WRONG;
    }
    content = content_of(bytes, length);
    free(bytes);
    return content;
}

static enum content read_name(struct disk *disk, const char *name)
{
    struct state_files files = disk_files(disk);
    unsigned char *bytes = NULL;
    size_t length = 0;
    int error = state_file_read(&files, DISK_DIRECTORY, name, CAP, &bytes, &length);

    return content_read(error, bytes, length);
}

static enum content read_previous(struct disk *disk)
{
    struct state_files files = disk_files(disk);
    unsigned char *bytes = NULL;
    size_t length = 0;
    int error = state_file_read_previous(&files, DISK_DIRECTORY, NAME, CAP, &bytes, &length);

    return content_read(error, bytes, length);
}

/*
 * The set that launchd has after a start. Where the old file is to be set aside it is
 * the one that is not good, and launchd asks for the previous copy.
 */
static enum content read_set(struct disk *disk, enum start start)
{
    enum content content = read_name(disk, NAME);

    return aside(start) && content == OLD ? read_previous(disk) : content;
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

/*
 * What holds at every power cut. The set is the old or the new one, and never empty when
 * there was a good one. The previous copy is a file that was good: the one from before,
 * or the old file where that was good, and never the new one or one that is set aside.
 */
static void check_copies(struct disk *disk, enum start start)
{
    enum content set = read_set(disk, start);
    enum content previous = peek(disk, PREVIOUS);

    CHECK_INT(read_previous(disk), previous);
    switch (start) {
    case START_NOTHING:
        CHECK(set == MISSING || set == NEW);
        CHECK_INT(previous, MISSING);
        break;
    case START_OLD:
    case START_LEFTOVERS:
        CHECK(set == OLD || set == NEW);
        CHECK(previous == MISSING || previous == OLD);
        break;
    case START_PREVIOUS:
        CHECK(set == OLD || set == NEW);
        CHECK(previous == BEFORE || previous == OLD);
        break;
    case START_ONLY_PREVIOUS:
    case START_DAMAGED_PREVIOUS:
        CHECK(set == BEFORE || set == NEW);
        CHECK_INT(previous, BEFORE);
        CHECK_INT(disk_find(disk, PREVIOUS), previous_node);
        break;
    default:
        /* Nothing was good, and nothing is kept as if it had been. */
        CHECK(set == MISSING || set == NEW);
        CHECK_INT(previous, MISSING);
        break;
    }
}

static void check_state(struct disk *disk, enum start start, bool saved)
{
    enum content content = read_name(disk, NAME);
    bool renamed =
        (disk->failed_kinds & (1u << CALL_LINK | 1u << CALL_RENAME | 1u << CALL_RANDOM)) != 0;
    /* Without a file under the name the previous copy is read. */
    bool gone = content == (has_previous(start) ? BEFORE : MISSING);

    check_copies(disk, start);
    if (saved) {
        CHECK_INT(content, NEW);
    }
    if (start == START_NOTHING || start == START_ONLY_PREVIOUS) {
        CHECK(gone || content == NEW);
    }
    else if (!aside(start)) {
        CHECK(content == OLD || content == NEW);
    }
    else if (content != NEW) {
        /* The damaged one is there, or it was renamed when a link was not to be had. */
        CHECK(content == OLD || (gone && (start == START_NO_LINKS || renamed)));
    }
    if (start == START_NO_LINKS && (disk->failed_kinds & 1u << CALL_RENAME) != 0) {
        return; /* the only way to keep it did not work */
    }
    /* A rename loses the file only on this disk, which keeps one name and not the other. */
    if (aside(start) && peek(disk, NAME) != OLD && !(renamed && !disk->ordered && gone)) {
        CHECK_INT(peek(disk, DAMAGED), OLD);
    }
}

/* As launchd writes: a file that is not good is set aside. */
static int write_third(struct disk *disk, enum start start)
{
    int error = write_text(disk, third_text, aside(start) && peek(disk, NAME) == OLD);
    enum content previous = peek(disk, PREVIOUS);

    CHECK(previous != WRONG && previous != OLDER && previous != REFUSED);
    CHECK(previous != OLD || !aside(start));
    CHECK(previous != MISSING || !has_previous(start));
    return error;
}

/* Every disk that a power cut can leave, and that the next write works on it. */
static void check_cuts(const struct disk *disk, enum start start, bool saved)
{
    static struct disk after;

    for (unsigned long i = 0; disk_cut(disk, i, &after); i++) {
        cuts++;
        check_state(&after, start, saved);
        if (i % 7 == 0) {
            CHECK_INT(write_third(&after, start), 0);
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

static enum step step_of(const struct disk *disk, int old)
{
    if (disk_synced(disk, NAME) != old) {
        return STEP_NAMED_SYNCED;
    }
    if (disk_find(disk, NAME) != old) {
        return STEP_NAMED;
    }
    if (disk_synced(disk, PREVIOUS) == old) {
        return STEP_PREVIOUS_SYNCED;
    }
    if (disk_find(disk, PREVIOUS) == old) {
        return STEP_PREVIOUS;
    }
    for (size_t i = 0; i < DISK_NAMES; i++) {
        if (strstr(disk->names[i].text, NEW_PART) != NULL &&
            disk_find(disk, disk->names[i].text) == old) {
            return STEP_LINKED;
        }
    }
    return STEP_NONE;
}

/* The write that was recorded was stopped at every step, and they came in this order. */
static void check_steps(int old)
{
    unsigned long seen[STEPS] = {0};
    enum step last = STEP_NONE;

    for (size_t i = 0; i < record->n; i++) {
        enum step step = step_of(&record->at[i], old);

        CHECK(step >= last);
        last = step;
        seen[step]++;
    }
    for (enum step step = 0; step < STEPS; step++) {
        CHECK(seen[step] != 0);
        stops[step] += seen[step];
    }
    CHECK_INT(last, STEP_NAMED_SYNCED);
}

static void test_cuts(void)
{
    static struct disk disk;

    for (enum start start = 0; start < STARTS; start++) {
        for (int no_medium = 0; no_medium < 2; no_medium++) {
            int old;

            start_disk(&disk, start, no_medium != 0);
            old = disk_find(&disk, NAME);
            CHECK_INT(write_and_cut(&disk, start), 0);
            if (start == START_OLD || start == START_PREVIOUS) {
                check_steps(old);
            }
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
                CHECK_INT(write_third(&disk, start), 0);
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

static bool same_file(const struct disk *disk, int node, const struct disk_node *was)
{
    const struct disk_node *now = &disk->nodes[node];

    return now->used && now->mode == was->mode && now->uid == was->uid && now->size == was->size &&
           memcmp(now->bytes, was->bytes, sizeof(now->bytes)) == 0 &&
           now->kept_size == was->kept_size && memcmp(now->kept, was->kept, sizeof(now->kept)) == 0;
}

/* A write that sets the old file aside leaves the previous copy as it is. */
static void test_aside_keeps_previous(void)
{
    static struct disk disk;
    static struct disk_node was;

    for (int way = 0; way < 6; way++) {
        start_disk(&disk, START_DAMAGED_PREVIOUS, way % 2 != 0);
        disk.no_links = way / 2 == 1;
        if (way / 2 == 2) {
            disk_put(&disk, DAMAGED, S_IFDIR | 0755, "with something in it");
        }
        was = disk.nodes[previous_node];
        CHECK_INT(write_text(&disk, new_text, true), 0);
        CHECK_INT(read_name(&disk, NAME), NEW);
        CHECK_INT(disk_find(&disk, PREVIOUS), previous_node);
        CHECK(same_file(&disk, previous_node, &was));
        CHECK_INT(disk_synced(&disk, PREVIOUS), previous_node);
        CHECK_INT(read_previous(&disk), BEFORE);
        CHECK_INT(disk.bad_calls, 0);
    }
}

/* The set came from the previous copy. The write after it has all three files. */
static void test_after_previous(void)
{
    static struct disk disk;
    int bad;

    start_disk(&disk, START_DAMAGED_PREVIOUS, false);
    bad = disk_find(&disk, NAME);
    CHECK_INT(read_set(&disk, START_DAMAGED_PREVIOUS), BEFORE);
    CHECK_INT(write_text(&disk, new_text, true), 0);
    CHECK_INT(read_name(&disk, NAME), NEW);
    CHECK_INT(read_previous(&disk), BEFORE);
    CHECK_INT(disk_find(&disk, PREVIOUS), previous_node);
    CHECK_INT(disk_find(&disk, DAMAGED), bad);
    CHECK_INT(peek(&disk, DAMAGED), OLD);
    CHECK_INT(disk_count(&disk, NEW_PART), 0);
}

/* Each write without set_aside moves the file that had the name to the previous copy. */
static void test_generations(void)
{
    static struct disk disk;
    int bad;
    int made;

    start_disk(&disk, START_DAMAGED_PREVIOUS, false);
    bad = disk_find(&disk, NAME);
    CHECK_INT(write_text(&disk, new_text, true), 0);
    made = disk_find(&disk, NAME);
    CHECK_INT(write_text(&disk, third_text, false), 0);
    CHECK_INT(read_name(&disk, NAME), THIRD);
    CHECK_INT(read_previous(&disk), NEW);
    CHECK_INT(disk_find(&disk, PREVIOUS), made);
    CHECK_INT(disk_synced(&disk, PREVIOUS), made);
    CHECK_INT(disk_find(&disk, DAMAGED), bad);
    made = disk_find(&disk, NAME);
    CHECK_INT(write_text(&disk, old_text, false), 0);
    CHECK_INT(read_name(&disk, NAME), OLD);
    CHECK_INT(read_previous(&disk), THIRD);
    CHECK_INT(disk_find(&disk, PREVIOUS), made);
    CHECK_INT(disk_find(&disk, DAMAGED), bad);
    CHECK_INT(disk_count(&disk, NEW_PART), 0);

    /* The first write of all keeps nothing, the second one the first. */
    start_disk(&disk, START_NOTHING, false);
    CHECK_INT(write_text(&disk, old_text, false), 0);
    CHECK_INT(read_previous(&disk), MISSING);
    CHECK_INT(write_text(&disk, new_text, false), 0);
    CHECK_INT(read_previous(&disk), OLD);
    CHECK_INT(read_name(&disk, NAME), NEW);

    /* A write that stopped after the copy was made: both names are one file. */
    start_disk(&disk, START_OLD, false);
    made = disk_find(&disk, NAME);
    for (size_t i = 0; i < DISK_NAMES; i++) {
        if (disk.names[i].n == 0) {
            strcpy(disk.names[i].text, PREVIOUS);
            disk.names[i].n = 1;
            disk.names[i].node[0] = made;
            break;
        }
    }
    CHECK_INT(write_text(&disk, new_text, false), 0);
    CHECK_INT(disk_find(&disk, PREVIOUS), made);
    CHECK_INT(read_name(&disk, NAME), NEW);
    CHECK_INT(disk_count(&disk, NEW_PART), 0);
}

/* No copy can be kept: the write is made, and the older copy stays. */
static void test_no_copy(void)
{
    static const int errors[] = {0, EPERM, EMLINK, ENOSPC, ENOTSUP, EISDIR, EBUSY, EIO};
    static struct disk disk;
    static struct disk_node was;

    for (size_t i = 0; i < 2 * sizeof(errors) / sizeof(errors[0]); i++) {
        int error = errors[i / 2];
        int kept;

        start_disk(&disk, i % 2 == 0 ? START_PREVIOUS : START_OLD, false);
        if (error == EISDIR) {
            /* A directory has the name of the copy. */
            previous_node = disk_put(&disk, PREVIOUS, S_IFDIR | 0755, "with something in it");
        }
        else if (error == EBUSY) {
            disk.busy = PREVIOUS;
        }
        else if (error == ENOTSUP) {
            disk.no_links = true;
        }
        else if (error != 0) {
            disk.kinds = error == EIO ? 1u << CALL_RENAME : 1u << CALL_LINK;
            disk.fail_at = 1;
            disk.error = error;
        }
        kept = error == 0 ? disk_find(&disk, NAME) : previous_node;
        if (kept != NO_NODE) {
            was = disk.nodes[kept];
        }
        CHECK_INT(write_text(&disk, new_text, false), 0);
        CHECK_INT(read_name(&disk, NAME), NEW);
        CHECK_INT(disk_synced(&disk, NAME), disk_find(&disk, NAME));
        CHECK_INT(disk_find(&disk, PREVIOUS), kept);
        CHECK(kept == NO_NODE || same_file(&disk, kept, &was));
        CHECK_INT(disk_count(&disk, NEW_PART), 0);
        CHECK_INT(disk.bad_calls, 0);
        CHECK(!disk_open_files(&disk));
    }

    /* Only a sync that fails says that the write cannot be trusted. */
    start_disk(&disk, START_PREVIOUS, false);
    disk.kinds = 1u << CALL_SYNC;
    disk.fail_at = 2; /* the first one is that of the new file */
    disk.error = EIO;
    CHECK_INT(write_text(&disk, new_text, false), EIO);
    CHECK_INT(read_name(&disk, NAME), OLD);
    CHECK_INT(disk_count(&disk, NEW_PART), 0);
}

static int previous_error(struct disk *disk, size_t cap)
{
    struct state_files files = disk_files(disk);
    unsigned char *bytes = NULL;
    size_t length = 0;
    int error = state_file_read_previous(&files, DISK_DIRECTORY, NAME, cap, &bytes, &length);

    CHECK((error == 0) == (bytes != NULL));
    free(bytes);
    CHECK(!disk_open_files(disk));
    return error;
}

/* asked: with state_file_read_previous; else because the name has no file. */
static int copy_error(struct disk *disk, bool asked, size_t cap)
{
    return asked ? previous_error(disk, cap) : read_error(disk, NAME, cap);
}

/* The previous copy is believed when the file itself would be, and read when there is no file. */
static void test_previous_refusals(void)
{
    static const char *const bad_names[] = {"", ".", "..", "a/b", "/a", ".hidden"};
    static struct disk disk;
    struct state_files files = disk_files(&disk);
    const size_t length = strlen(before_text);
    struct disk_node *node;
    unsigned char *bytes = NULL;
    size_t got = 0;
    char name[300];

    for (int way = 0; way < 2; way++) {
        start_disk(&disk, way == 0 ? START_PREVIOUS : START_ONLY_PREVIOUS, false);
        node = &disk.nodes[previous_node];
        CHECK_INT(copy_error(&disk, way == 0, length), 0);
        CHECK_INT(way == 0 ? read_previous(&disk) : read_name(&disk, NAME), BEFORE);
        CHECK_INT(copy_error(&disk, way == 0, length - 1), EFBIG);
        CHECK_INT(copy_error(&disk, way == 0, SIZE_MAX), EINVAL);
        disk.more = 1;
        CHECK_INT(copy_error(&disk, way == 0, CAP), EIO);
        disk.more = 0;
        node->uid = 501;
        CHECK_INT(copy_error(&disk, way == 0, CAP), EPERM);
        node->uid = DISK_OWNER;
        for (mode_t bit = 1; bit < 01000; bit <<= 1) {
            node->mode = S_IFREG | 0400 | bit;
            CHECK_INT(copy_error(&disk, way == 0, CAP), bit == 020 || bit == 02 ? EPERM : 0);
        }
        node->mode = S_IFIFO | 0644;
        CHECK_INT(copy_error(&disk, way == 0, CAP), EPERM);
        node->mode = S_IFLNK | 0755;
        CHECK_INT(copy_error(&disk, way == 0, CAP), EPERM);
        node->mode = S_IFDIR | 0755;
        CHECK_INT(copy_error(&disk, way == 0, CAP), EPERM);
        node->mode = S_IFREG | 0644;
        disk.mode = S_IFDIR | 0777;
        CHECK_INT(copy_error(&disk, way == 0, CAP), EPERM);
        disk.mode = S_IFDIR | 0755;
        disk.no_memory = true;
        CHECK_INT(copy_error(&disk, way == 0, CAP), ENOMEM);
        disk.no_memory = false;
        CHECK_INT(copy_error(&disk, way == 0, CAP), 0);
        CHECK_INT(disk.bad_calls, 0);
    }

    /* Neither is there. */
    start_disk(&disk, START_OLD, false);
    CHECK_INT(previous_error(&disk, CAP), ENOENT);
    start_disk(&disk, START_NOTHING, false);
    CHECK_INT(previous_error(&disk, CAP), ENOENT);
    CHECK_INT(read_error(&disk, NAME, CAP), ENOENT);

    /* A file that is there and not to be believed is not passed over for the copy. */
    start_disk(&disk, START_PREVIOUS, false);
    node = &disk.nodes[disk_find(&disk, NAME)];
    node->uid = 501;
    CHECK_INT(read_error(&disk, NAME, CAP), EPERM);
    node->uid = DISK_OWNER;
    node->mode = S_IFLNK | 0755;
    CHECK_INT(read_error(&disk, NAME, CAP), EPERM);
    node->mode = S_IFREG | 0644;
    CHECK_INT(read_error(&disk, NAME, strlen(old_text) - 1), EFBIG);
    disk.more = 1;
    CHECK_INT(read_error(&disk, NAME, CAP), EIO);
    disk.more = 0;
    disk.kinds = 1u << CALL_OPEN;
    disk.fail_at = 1;
    disk.error = EIO;
    CHECK_INT(read_error(&disk, NAME, CAP), EIO);
    disk.fail_at = 0;
    disk.no_memory = true;
    CHECK_INT(read_error(&disk, NAME, CAP), ENOMEM);
    disk.no_memory = false;
    CHECK_INT(read_name(&disk, NAME), OLD);

    for (size_t i = 0; i < sizeof(bad_names) / sizeof(bad_names[0]); i++) {
        CHECK_INT(state_file_read_previous(&files, DISK_DIRECTORY, bad_names[i], CAP, &bytes, &got),
                  EINVAL);
        CHECK(bytes == NULL && got == 0);
    }
    /* The longest name has room for every name that is made of it. */
    memset(name, 'n', sizeof(name));
    name[256 - 26] = '\0';
    CHECK_INT(state_file_read_previous(&files, DISK_DIRECTORY, name, CAP, &bytes, &got), ENOENT);
    name[256 - 26] = 'n';
    name[256 - 25] = '\0';
    CHECK_INT(state_file_read_previous(&files, DISK_DIRECTORY, name, CAP, &bytes, &got), EINVAL);
    CHECK_INT(disk.bad_calls, 0);
}

/* The copy is no leftover, and a second name that a crash left is one. */
static void test_previous_leftovers(void)
{
    static struct disk disk;
    int old;

    start_disk(&disk, START_PREVIOUS, false);
    old = disk_find(&disk, NAME);
    for (size_t i = 0; i < DISK_NAMES; i++) {
        if (disk.names[i].n == 0) {
            strcpy(disk.names[i].text, NAME ".new-00000000000000ee");
            disk.names[i].n = 1;
            disk.names[i].node[0] = old;
            break;
        }
    }
    disk_put(&disk, NAME ".new-00000000000000ff", S_IFREG | 0600, "half");
    CHECK_INT(disk_count(&disk, NEW_PART), 2);
    /* Also a write that keeps no copy removes nothing but these. */
    disk.no_links = true;
    CHECK_INT(write_text(&disk, new_text, false), 0);
    CHECK_INT(disk_count(&disk, NEW_PART), 0);
    CHECK_INT(disk_find(&disk, PREVIOUS), previous_node);
    CHECK_INT(read_previous(&disk), BEFORE);
    disk.no_links = false;
    CHECK_INT(write_text(&disk, third_text, true), 0);
    CHECK_INT(disk_find(&disk, PREVIOUS), previous_node);
    CHECK_INT(write_text(&disk, old_text, false), 0);
    CHECK_INT(read_previous(&disk), THIRD);
    CHECK_INT(disk_count(&disk, PREVIOUS), 1);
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
    test_aside_keeps_previous();
    test_after_previous();
    test_generations();
    test_no_copy();
    test_previous_refusals();
    test_previous_leftovers();
    printf("state_file: %lu disks after a power cut\n", cuts);
    printf("state_file: a write that keeps a copy was stopped %lu times before its link, %lu "
           "after it, %lu after the rename to the copy, %lu after its sync, %lu after the "
           "rename to the name, %lu after its sync\n",
           stops[STEP_NONE], stops[STEP_LINKED], stops[STEP_PREVIOUS], stops[STEP_PREVIOUS_SYNCED],
           stops[STEP_NAMED], stops[STEP_NAMED_SYNCED]);
    free(record);
}
