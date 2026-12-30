/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef SYSTEM_SURFACE_H
#define SYSTEM_SURFACE_H

#include <stddef.h>

/*
 * The libSystem surface a framework in this tree is allowed to use (S13).
 *
 * Framework sources compile with -nostdinc and see only this header plus the
 * compiler's freestanding set (stddef, stdint, stdbool, stdarg). On the host the
 * symbols come from the host libSystem, which is what makes the seam testable
 * before a sysroot exists; on GRAPHYX they come from S13 itself. A framework
 * that needs another symbol adds it here in the same change, so the ABI demand
 * of Frameworks/ stays a written contract rather than an accident of whichever
 * headers the build host happens to expose.
 *
 * Deliberately absent: stdio, printf-family, file I/O, locale, threads and
 * anything that reaches the window server. Those arrive with the subsystem that
 * owns them, and a framework that wants one has to say so here first.
 */

/* Memory (S13 heap, backed by the kernel's VM once S05 lands). */
void *malloc(size_t size);
void *calloc(size_t count, size_t size);
void *realloc(void *ptr, size_t size);
void free(void *ptr);

/* Strings and memory movement. */
void *memcpy(void *dst, const void *src, size_t n);
void *memmove(void *dst, const void *src, size_t n);
void *memset(void *dst, int value, size_t n);
size_t strlen(const char *s);
char *strcpy(char *dst, const char *src);
char *strncpy(char *dst, const char *src, size_t n);

/* libm subset: geometry and rasteriser work only. */
double fabs(double x);
double floor(double x);
double ceil(double x);
double sqrt(double x);
double cos(double x);
double sin(double x);

/*
 * The compiler, not a source, asks for one more. clang fuses sin(x) and cos(x)
 * over one argument into __sincos_stret on every Darwin target -- the ellipse
 * rasteriser in CGContext.c does exactly that -- so S13's libm has to export it
 * beside the two calls it replaces. It is recorded here because it is a demand
 * of the ABI the frameworks are compiled for, not a call a framework chooses
 * to make, and Tools/ci/check-arch.sh accounts for it in its link stage.
 */

#endif /* SYSTEM_SURFACE_H */
