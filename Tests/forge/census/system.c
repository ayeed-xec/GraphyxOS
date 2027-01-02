// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The fixture's /usr/lib/system/libsystem_c.dylib: what the umbrella re-exports.
// FULL is the library the program is linked against; without it this is the
// library of the root the census compares with, which lacks two functions.

int puts(const char *text)
{
    (void)text;
    return 0;
}

int extra(void)
{
    return 1;
}

// The linker asks for this of whatever defines a thread-local variable.
void _tlv_bootstrap(void) {}

// And this of the library a lazily bound program is linked against.
void stub_binder(void) __asm__("dyld_stub_binder");
void stub_binder(void) {}

#ifdef FULL
int gone(void)
{
    return 2;
}

int optional(void)
{
    return 3;
}
#endif
