/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* The end of the last reserved block of event numbers, on the disk. */

#ifndef FSEVENTSD_SAVED_H
#define FSEVENTSD_SAVED_H

#include <stddef.h>
#include <stdint.h>

#define SAVED_BYTES 24

/* The file's form: a mark, the number, and its complement. */
void saved_make(unsigned char bytes[SAVED_BYTES], uint64_t end);
/* 0 for bytes that saved_make did not make. */
uint64_t saved_parse(const unsigned char *bytes, size_t length);

/* 0 when there is no good file. */
uint64_t saved_read(void);
/* Returns 0 when the number will survive a power cut, or an errno value. */
int saved_write(uint64_t end);

#endif
