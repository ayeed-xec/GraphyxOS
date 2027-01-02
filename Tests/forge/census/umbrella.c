// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The fixture's /usr/lib/libSystem.B.dylib: one function of its own; the rest
// comes from the library it re-exports.

int only_umbrella(void)
{
    return 4;
}
