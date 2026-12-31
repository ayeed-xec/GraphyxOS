/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef CHECK_H
#define CHECK_H

#include <stdbool.h>
#include <sys/types.h>

void check(bool ok, const char *what);
/* Runs `part` in a child, which gives up after ten seconds. */
bool well_in_child(void (*part)(void));

/* scan.c. A directory of this process's own. */
const char *tree(void);
/* Makes tree()/directory with the directories above it. */
void make_directory(const char *directory);
/* A service bundle at tree()/path with that identifier, and more of the list. */
void make_bundle(const char *path, const char *identifier, const char *more);
/* The program is the main one of tree()/bundle. */
void set_program(const char *bundle);

void test_scan(void);
void test_scan_order(void);
void test_scan_odd_files(void);
void test_scan_large(void);
void test_scan_frameworks(void);
void test_scan_allocations(void);
void test_scan_images_unnoted(void);
void test_scan_descriptors(void);
void test_scan_threads(void);
void test_scan_initializer(void);
void test_scan_fork(void);
void test_scan_mutated(void);

#endif
