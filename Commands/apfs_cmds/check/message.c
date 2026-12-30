/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* What the checker says. The texts and numbers are those of fsck_apfs (Docs/design/apfs/probes.md),
   so that whoever reads the output of Apple's tool can read ours. */

#include "internal.h"

#include <stdio.h>
#include <string.h>

static const struct {
    enum apfs_check_line line;
    uint32_t number;
    const char *format;
    const char *kinds;
} messages[] = {
    [SAY_CONTAINER_SUPERBLOCK] = {APFS_CHECK_PHASE, 201, "Checking the container superblock.",
                                  NULL},
    [SAY_CHECKPOINT] = {APFS_CHECK_NOTE, 222, "Checking the checkpoint with transaction ID %1$@.",
                        "i"},
    [SAY_SPACEMAN] = {APFS_CHECK_PHASE, 203, "Checking the space manager.", NULL},
    [SAY_QUEUES] = {APFS_CHECK_PHASE, 217, "Checking the space manager free queue trees.", NULL},
    [SAY_OMAP] = {APFS_CHECK_PHASE, 204, "Checking the object map.", NULL},
    [SAY_KEYS] = {APFS_CHECK_PHASE, 0, "Checking the encryption key structures.", NULL},
    [SAY_VOLUME] = {APFS_CHECK_PHASE, 101, "Checking volume %1$@.", "v"},
    [SAY_VOLUME_SUPERBLOCK] = {APFS_CHECK_PHASE, 206, "Checking the APFS volume superblock.", NULL},
    [SAY_VOLUME_MADE_BY] = {APFS_CHECK_NOTE, 124,
                            "The volume %1$@ was formatted by %2$@ and last modified by %3$@.",
                            "sss"},
    [SAY_SNAPSHOT_TREE] = {APFS_CHECK_PHASE, 209, "Checking the snapshot metadata tree.", NULL},
    [SAY_SNAPSHOTS] = {APFS_CHECK_PHASE, 205, "Checking the snapshot metadata.", NULL},
    [SAY_FILES] = {APFS_CHECK_PHASE, 207, "Checking the fsroot tree.", NULL},
    [SAY_EXTENTS] = {APFS_CHECK_PHASE, 208, "Checking the extent ref tree.", NULL},
    [SAY_VOLUME_SPACE] = {APFS_CHECK_PHASE, 224, "Verifying volume object map space.", NULL},
    [SAY_VOLUME_OK] = {APFS_CHECK_SUCCESS, 104, "The volume %1$@ with UUID %2$@ appears to be OK.",
                       "vs"},
    [SAY_SPACE] = {APFS_CHECK_PHASE, 210, "Verifying allocated space.", NULL},
    [SAY_CONTAINER_OK] = {APFS_CHECK_SUCCESS, 128, "The container %1$@ appears to be OK.", "s"},
    [SAY_BAD_CONTAINER_SUPERBLOCK] = {APFS_CHECK_INVALID, 0, "Container superblock is invalid.",
                                      NULL},
    [SAY_BAD_CHECKPOINT] = {APFS_CHECK_INVALID, 0, "Most recent checkpoint is invalid.", NULL},
    [SAY_BAD_SPACEMAN] = {APFS_CHECK_INVALID, 0, "Space manager is invalid.", NULL},
    [SAY_BAD_OMAP] = {APFS_CHECK_INVALID, 0, "Object map is invalid.", NULL},
    [SAY_BAD_SNAPSHOT_TREE] = {APFS_CHECK_INVALID, 0, "Snapshot metadata tree is invalid.", NULL},
    [SAY_BAD_FILES] = {APFS_CHECK_INVALID, 308, "fsroot tree is invalid.", NULL},
    [SAY_BAD_EXTENTS] = {APFS_CHECK_INVALID, 309, "Extent ref tree is invalid.", NULL},
    [SAY_BAD_SPACE] = {APFS_CHECK_INVALID, 311, "Space Verification failed.", NULL},
    [SAY_VOLUME_CORRUPT] = {APFS_CHECK_FAILURE, 108,
                            "The volume %1$@ with UUID %2$@ was found to be corrupt and cannot be "
                            "repaired.",
                            "vs"},
    [SAY_VOLUME_REPAIR] = {APFS_CHECK_FAILURE, 109,
                           "The volume %1$@ with UUID %2$@ was found to be corrupt and needs to be "
                           "repaired.",
                           "vs"},
    [SAY_REPAIRS] = {APFS_CHECK_REPAIR, 216, "Performing deferred repairs.", NULL},
    [SAY_VOLUME_INCOMPLETE] = {APFS_CHECK_FAILURE, 0,
                               "The volume %1$@ with UUID %2$@ could not be verified completely.",
                               "vs"},
    [SAY_CONTAINER_INCOMPLETE] = {APFS_CHECK_FAILURE, 127,
                                  "The container %1$@ could not be verified completely.", "s"},
    [SAY_QUICK_CLEAN] = {APFS_CHECK_SUCCESS, 0, "QUICKCHECK ONLY; FILESYSTEM CLEAN", NULL},
    [SAY_QUICK_DIRTY] = {APFS_CHECK_FAILURE, 0, "QUICKCHECK ONLY; FILESYSTEM DIRTY", NULL},
    [SAY_LOST] = {APFS_CHECK_NOTE, 0,
                  "The checkpoint with transaction ID %1$@ is damaged or was not finished. What it "
                  "added to transaction ID %2$@ is lost.",
                  "ii"},
};

void check_say(struct check *c, enum check_message message, ...)
{
    struct apfs_check_message m = {.line = messages[message].line,
                                   .number = messages[message].number,
                                   .format = messages[message].format,
                                   .kinds = messages[message].kinds};
    char text[1024];
    const char *p = m.format;
    size_t at = 0;
    va_list args;

    va_start(args, message);
    /* A place is "%1$@", and the places come in order. */
    while (*p != '\0' && at + 1 < sizeof(text)) {
        if (p[0] == '%' && p[1] != '\0' && p[2] == '$' && p[3] == '@' && m.args < APFS_CHECK_ARGS) {
            const char *arg = va_arg(args, const char *);
            const int n = snprintf(text + at, sizeof(text) - at, "%s", arg);

            m.arg[m.args++] = arg;
            at += (size_t)n < sizeof(text) - at ? (size_t)n : sizeof(text) - at - 1u;
            p += 4;
        }
        else {
            text[at++] = *p++;
        }
    }
    va_end(args);
    text[at] = '\0';
    m.text = text;
    if (c->options->print != NULL)
        c->options->print(c->options->arg, &m);
}

static void say(struct check *c, enum apfs_check_line line, const char *format, va_list args)
{
    struct apfs_check_message m = {.line = line};
    char text[512];

    vsnprintf(text, sizeof(text), format, args);
    if (line == APFS_CHECK_ERROR && c->result->problem[0] == '\0')
        snprintf(c->result->problem, sizeof(c->result->problem), "%.*s",
                 (int)sizeof(c->result->problem) - 1, text);
    if (line != APFS_CHECK_SUMMARY) {
        if (c->lines == MAX_LINES)
            return;
        if (++c->lines == MAX_LINES)
            snprintf(text, sizeof(text), "too many messages: the rest is counted, not shown");
    }
    m.format = text;
    m.text = text;
    if (c->options->print != NULL)
        c->options->print(c->options->arg, &m);
}

void check_warning(struct check *c, const char *format, ...)
{
    va_list args;

    c->result->warnings++;
    va_start(args, format);
    say(c, APFS_CHECK_WARNING, format, args);
    va_end(args);
}

void check_repairable(struct check *c, const char *format, ...)
{
    va_list args;

    c->result->warnings++;
    c->result->repairs++;
    va_start(args, format);
    say(c, APFS_CHECK_WARNING, format, args);
    va_end(args);
}

/* While a checkpoint is being chosen, damage costs the checkpoint and not the container. */
void check_error(struct check *c, const char *format, ...)
{
    va_list args;

    va_start(args, format);
    if (c->quiet) {
        c->result->warnings++;
        say(c, APFS_CHECK_WARNING, format, args);
    }
    else {
        c->result->errors++;
        say(c, APFS_CHECK_ERROR, format, args);
    }
    va_end(args);
}

void check_spoiled(struct check *c, const char *format, ...)
{
    va_list args;

    c->result->warnings++;
    va_start(args, format);
    say(c, APFS_CHECK_ERROR, format, args);
    va_end(args);
}

void check_line(struct check *c, const char *format, ...)
{
    va_list args;

    va_start(args, format);
    say(c, APFS_CHECK_SUMMARY, format, args);
    va_end(args);
}
