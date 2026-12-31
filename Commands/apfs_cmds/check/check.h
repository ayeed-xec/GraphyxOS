/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef APFS_CHECK_H
#define APFS_CHECK_H

#include <apfs/host.h>

/*
 * The checker of APFS containers, for fsck_apfs(8) and the tests. It only reads.
 *
 * It takes the newest checkpoint whose own objects are good, as Apple's tool does, and checks all
 * that hangs below it: every object by itself, then what they say of each other, and in the end
 * that the space manager calls just those blocks allocated that something refers to.
 */

/* How the check ends: the exit codes of Apple's fsck_apfs, where one was seen. */
#define APFS_CHECK_CLEAN 0
#define APFS_CHECK_DIRTY 3 /* of a quick check */
#define APFS_CHECK_DAMAGED 8
#define APFS_CHECK_LOCKED 66      /* an encrypted volume, whose keys we do not have */
#define APFS_CHECK_UNAVAILABLE 69 /* ours: a feature that the checker does not know */
#define APFS_CHECK_NO_MEMORY 71   /* ours */

enum apfs_check_line {
    APFS_CHECK_PHASE,   /* "** ...": what comes next, Apple's type VERIFY */
    APFS_CHECK_NOTE,    /* "   ...": INFORMATION */
    APFS_CHECK_SUCCESS, /* "** ...": what was found good */
    APFS_CHECK_FAILURE, /* "** ...": what was not */
    APFS_CHECK_WARNING, /* "warning: ..." */
    APFS_CHECK_ERROR,   /* "error: ..." */
    APFS_CHECK_REPAIR,  /* "** ...": what comes next, for damage that Apple's tool can repair */
    APFS_CHECK_INVALID, /* "   ...": the part that was found bad, ERROR */
    APFS_CHECK_SUMMARY, /* a line of the space summary, as it is */
};

#define APFS_CHECK_ARGS 3

/*
 * One message. Those of Apple's tool have its number, and a format with the places %1$@, %2$@ and
 * %3$@ for the arguments, which its output for programs needs. text is the whole line.
 */
struct apfs_check_message {
    enum apfs_check_line line;
    uint32_t number; /* 0 when Apple's is not known, or there is none */
    const char *format;
    const char *arg[APFS_CHECK_ARGS];
    const char *kinds; /* of each argument: 'i' a number, 'v' the name of a volume, 's' text */
    uint32_t args;
    const char *text;
};

struct apfs_check_options {
    const char *device;   /* the container's name in the messages */
    const char *volumes;  /* what a volume's name begins with; its number follows */
    uint64_t bytes;       /* the size of the device */
    uint32_t only_volume; /* the number of the one volume to check, or 0 for all */
    int quick;            /* only the superblocks and the checkpoint */
    int metadata_only;    /* leave out what needs the keys of an encrypted volume */
    int summary;          /* print how the space is used */
    int warnings_fatal;
    void (*print)(void *arg, const struct apfs_check_message *message);
    void *arg;
};

struct apfs_check_result {
    uint64_t xid;      /* the checkpoint that was checked, 0 for none */
    uint64_t lost_xid; /* the newest checkpoint, when that is another one, else 0 */
    uint32_t errors;
    uint32_t warnings;
    uint32_t repairs; /* damage that Apple's tool offers to repair, and exits 0 for (probes Q.3) */
    uint32_t volumes;
    uint64_t files;
    char problem[200]; /* the first error */
};

/* Returns one of the codes above. */
int apfs_check(struct apfs_host *host, const struct apfs_check_options *options,
               struct apfs_check_result *result);

#endif
