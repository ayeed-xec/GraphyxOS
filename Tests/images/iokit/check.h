// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#ifndef CHECK_H
#define CHECK_H

#include <stdbool.h>
#include <stdint.h>

extern int checks, failures;
void check(bool good, const char *file, int line, const char *text);
void check_is(uint64_t is, uint64_t wanted, const char *file, int line, const char *text);
#define CHECK(...) check((__VA_ARGS__), __FILE_NAME__, __LINE__, #__VA_ARGS__)
#define CHECK_IS(is, wanted)                                                                       \
    check_is((uint64_t)(is), (uint64_t)(wanted), __FILE_NAME__, __LINE__, #is " == " #wanted)

bool eventually(bool (^happened)(void)); // within ten seconds, with the run loop running

#endif
