<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libcache: in-memory cache with retained values

`libcache.dylib` is the in-memory key/value cache of libSystem. Apple does
not publish its source; the API is defined by Apple's public manual pages,
and our copy is clean-room BSD-2-Clause code in `Libraries/libcache`
(ADR-151).

## Sources

| Id | Source |
|---|---|
| M1 | `libcache(3)`: https://keith.github.io/xcode-man-pages/libcache.3.html |
| M2 | `cache_create(3)`: https://keith.github.io/xcode-man-pages/cache_create.3.html |
| M3 | `cache_set_and_retain(3)`: https://keith.github.io/xcode-man-pages/cache_set_and_retain.3.html |
| M4 | `cache_callbacks(3)`: https://keith.github.io/xcode-man-pages/cache_callbacks.3.html |
| L1 | `Libraries/libmalloc/include/malloc/malloc.h:486-505` (`malloc_make_purgeable`, `malloc_make_nonpurgeable`) |

## Behavior

1. `cache_create(name, attrs, cache_out)` validates that `version` is
   `CACHE_ATTRIBUTES_VERSION_2` and that `key_hash_cb` and
   `key_is_equal_cb` are set, copies `attrs`, and returns 0 or `EINVAL` /
   `ENOMEM` (M2).
2. `cache_set_and_retain(cache, key, value, cost)` adds `value` under `key`
   with one client reference; a live entry with an equal key is removed
   first. `key_retain_cb` and `value_retain_cb` are called when the entry is
   added (M3).
3. `cache_get_and_retain(cache, key, value_out)` returns `ENOENT` when the
   key is absent; otherwise it calls `value_make_nonpurgeable_cb` (failing
   with `EAGAIN` if that returns false), adds a reference and stores the
   value (M3).
4. `cache_release_value(cache, value)` drops one reference, calls
   `value_make_purgeable_cb` when the count reaches zero, and finalizes an
   entry that was removed while referenced. It returns `ENOENT` for a value
   the cache does not hold (M3).
5. `cache_remove(cache, key)` unlinks the entry; an entry with references
   is finalized by the last `cache_release_value`. It returns `ENOENT` when
   the key is absent.
6. `cache_destroy(cache)` removes all entries and frees the cache once no
   client reference remains (M2).
7. The cache is protected by a pthread mutex. It does not evict entries: no
   memory-pressure source exists yet, so the system-memory limit of M1 is
   not enforced (ADR-151).
8. Callbacks of M4 are implemented: FNV-1a hashing
   (`cache_hash_byte_string`, cstring and integer keys), cstring and integer
   equality, `free` release, and the purgeable calls of L1.

## Exports

14 names on both targets: see `Docs/spec/libcache-exports.md`.

## Tests

`Tests/userland/libcache/` builds the dylib for both targets and checks
identity, the Libc link, `forge check-links`, the export list, and a host
compile checking Behavior 1-8 (set/get/retain/release/remove/destroy,
missing keys, callbacks, thread-safe lock is exercised by a two-thread
probe). Not verified: running the dylib on target.

## Gaps

The other 20 names of the 34-name SDK comparison are not defined in M1-M4
and are not recorded (count: 20, to be rerun under ADR-13).
