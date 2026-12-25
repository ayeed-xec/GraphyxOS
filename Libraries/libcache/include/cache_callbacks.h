/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * <cache_callbacks.h> for libcache: the pre-defined callbacks of Apple's
 * cache_callbacks(3) manual page (Docs/spec/libcache.md, ADR-151).
 */

#ifndef _CACHE_CALLBACKS_H_
#define _CACHE_CALLBACKS_H_

#include <cache.h>
#include <sys/cdefs.h>

__BEGIN_DECLS

uintptr_t cache_key_hash_cb_cstring(void *key, void *unused);
uintptr_t cache_key_hash_cb_integer(void *key, void *unused);
bool cache_key_is_equal_cb_cstring(void *key1, void *key2, void *unused);
bool cache_key_is_equal_cb_integer(void *key1, void *key2, void *unused);
void cache_release_cb_free(void *key_or_value, void *unused);
void cache_value_make_purgeable_cb(void *value, void *unused);
bool cache_value_make_nonpurgeable_cb(void *value, void *unused);
uintptr_t cache_hash_byte_string(const char *data, size_t bytes);

__END_DECLS

#endif /* _CACHE_CALLBACKS_H_ */
