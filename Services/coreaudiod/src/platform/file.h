// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The file of the settings. It is written by a thread of its own, so that nobody waits for the
// disk.

#ifndef FILE_H
#define FILE_H

#include <stddef.h>

// Reads at most `most` bytes. Gives the size, 0 when there is no file.
size_t file_read(const char *path, char *text, size_t most);
// Keeps the newest text and returns at once. When several come quickly, only the last is written.
// The file is replaced whole: after a crash it is the old one or the new one.
void file_save(const char *path, const char *text, size_t size);

#endif
