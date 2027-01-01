// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// One function for each library the program loads besides the umbrella:
// /usr/lib/libz.1.dylib and /usr/lib/libweak.dylib, which the compared root
// does not have, and @rpath/libpeer.dylib, which sits beside the program.

#ifdef LIBZ
int zfn(void)
{
    return 5;
}
#endif

#ifdef LIBWEAK
int weakfn(void)
{
    return 6;
}
#endif

#ifdef LIBPEER
int peerfn(void)
{
    return 7;
}
#endif
