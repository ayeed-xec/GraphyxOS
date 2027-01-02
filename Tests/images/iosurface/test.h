// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Process 1 of Tests/boot/smoke-iosurface.sh checks what one process sees (alone.m) and what
// several do (shared.m). "claim N" is of Docs/spec/windowserver.md, measured on a Mac.

#ifndef TEST_H
#define TEST_H

#include <CoreFoundation/CoreFoundation.h>
#include <Foundation/Foundation.h>
#include <IOSurface/IOSurface.h>
#include <stdbool.h>
#include <stdint.h>

extern int checks, failures;
void check(bool good, const char *file, int line, const char *text);
#define CHECK(...) check((__VA_ARGS__), __FILE_NAME__, __LINE__, #__VA_ARGS__)

// Four bytes a pixel, or what `row` says when it is not 0.
IOSurfaceRef surface_make(int width, int height, int row);
uint64_t now_ns(void);

void alone(void);
void shared(void);
int other(const char *part); // another process: how it ends

#endif
