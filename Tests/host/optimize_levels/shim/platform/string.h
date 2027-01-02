// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
//
// What libplatform's generic string sources need from <platform/string.h>, for a
// build on a host that is not Darwin: the names they define, and the word that no
// processor-specific routine takes their place, which is how the system has them.
#ifndef OPTIMIZE_LEVELS_PLATFORM_STRING_H
#define OPTIMIZE_LEVELS_PLATFORM_STRING_H

#include <stddef.h>

#define _PLATFORM_OPTIMIZED_MEMCCPY 0
#define _PLATFORM_OPTIMIZED_MEMCHR 0
#define _PLATFORM_OPTIMIZED_MEMCMP 0
#define _PLATFORM_OPTIMIZED_STRCHR 0
#define _PLATFORM_OPTIMIZED_STRCMP 0
#define _PLATFORM_OPTIMIZED_STRCPY 0
#define _PLATFORM_OPTIMIZED_STRLCAT 0
#define _PLATFORM_OPTIMIZED_STRLCPY 0
#define _PLATFORM_OPTIMIZED_STRLEN 0
#define _PLATFORM_OPTIMIZED_STRNCMP 0
#define _PLATFORM_OPTIMIZED_STRNCPY 0
#define _PLATFORM_OPTIMIZED_STRNLEN 0
#define _PLATFORM_OPTIMIZED_STRSTR 0

void *_platform_memchr(const void *s, int c, size_t n);
int _platform_memcmp(const void *s1, const void *s2, size_t n);
void *_platform_memmove(void *dst, const void *src, size_t n);
void *_platform_memset(void *b, int c, size_t len);
void *_platform_memccpy(void *restrict dst, const void *restrict src, int c, size_t n);
char *_platform_strchr(const char *s, int c);
int _platform_strcmp(const char *s1, const char *s2);
char *_platform_strcpy(char *restrict dst, const char *restrict src);
size_t _platform_strlcat(char *restrict dst, const char *restrict src, size_t maxlen);
size_t _platform_strlcpy(char *restrict dst, const char *restrict src, size_t maxlen);
size_t _platform_strlen(const char *str);
int _platform_strncmp(const char *s1, const char *s2, size_t n);
char *_platform_strncpy(char *restrict dst, const char *restrict src, size_t maxlen);
size_t _platform_strnlen(const char *s, size_t maxlen);
char *_platform_strstr(const char *s, const char *find);

#endif
