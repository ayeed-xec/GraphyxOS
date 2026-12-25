<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libcache sources

Clean-room BSD-2-Clause code in `Libraries/libcache` (ADR-151). No Apple
source, `.tbd` file or SDK copy is used. Names and prototypes come from
Apple's public manual pages `libcache(3)`, `cache_create(3)`,
`cache_set_and_retain(3)` and `cache_callbacks(3)` at
https://keith.github.io/xcode-man-pages/ ; the purgeable callbacks use
`malloc_make_purgeable` and `malloc_make_nonpurgeable` from
`Libraries/libmalloc/include/malloc/malloc.h:486-505`.

Translation units:

- `src/cache.c` — `cache_create`, `cache_set_and_retain`,
  `cache_get_and_retain`, `cache_release_value`, `cache_remove`,
  `cache_destroy`: a mutex-protected hash table with client reference
  counts and no eviction.
- `src/cache_callbacks.c` — FNV-1a hashing, cstring/integer equality, free
  release and the purgeable callbacks.

Headers: `include/cache.h` and `include/cache_callbacks.h` (ours). Links
Libc, libsyscall, libpthread, libmalloc and libplatform (`strlen`/`strcmp`);
`forge check-links` reports no gaps. Expected exports are in
`Docs/spec/libcache-exports.md` (14 names, both targets); the component
test is `Tests/userland/libcache/`.
