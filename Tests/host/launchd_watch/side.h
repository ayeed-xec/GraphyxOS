/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* watch.c on the fake platform, with the part of runtime.c that calls it. */

#ifndef LAUNCHD_WATCH_SIDE_H
#define LAUNCHD_WATCH_SIDE_H

#include "fake_platform.h"
#include "launchd.h"
#include "usage.h"
#include "watch.h"
#include "watch_wire.h"

/* An owner of a watch, and what it was told. */
struct owner {
    struct watch watch;
    char path[32];
    size_t firsts;
    size_t changes;
    size_t fresh;
    bool holds;
    bool has_content;
    size_t length;
    unsigned char fill;
    unsigned char stamp[WATCH_STAMP_BYTES];
    void (*then)(struct owner *owner); /* within the call */
};

extern struct fake_platform side_platform;
extern struct runtime side_runtime;
extern bool side_hung; /* a killed program is not gone yet */

void side_open(void);
/* Everything is given back. */
void side_close(void);
int side_add(struct owner *owner, uid_t uid, enum watch_kind kind, const char *path);
void side_remove(struct owner *owner);
/* Reaps, runs timers and reads channels, until nothing is left to do now. */
void side_turn(void);
void side_pass(uint64_t ms);
struct fake_helper *side_program(void);
/* A usage as usage.c makes one for a user with a service. */
struct usage *side_usage(uid_t uid);

#endif
