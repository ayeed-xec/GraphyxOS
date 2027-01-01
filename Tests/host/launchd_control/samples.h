/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* A world with some services in it, and requests that succeed there. */

#ifndef SAMPLES_H
#define SAMPLES_H

#include "fakes.h"
#include "message.h"

/* How many requests there are. */
#define SAMPLES 24

/*
 * system: "a", which runs and has everything, and "b"; user/501: "u"; gui/501: "g";
 * user/502: "o"; pid/77: "x". SECRET is in each environment and in the arguments.
 */
void sample_world(struct world *w);
/* The nth request that root may make there, or false after the last one. */
bool sample_request(size_t n, struct message *m, uint64_t id);

#endif
