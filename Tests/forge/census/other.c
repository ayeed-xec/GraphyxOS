// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// One function for each library the program loads besides the umbrella:
// /usr/lib/libz.1.dylib and /usr/lib/libweak.dylib, which the compared root
// does not have, and @rpath/libpeer.dylib, which sits beside the program.
//
// And the package with a loader chain: @rpath/libouter.dylib calls libinner,
// which only the program's rpath finds, and libside, named from
// @executable_path; libinner calls libown, which only libouter's rpath finds.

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

#ifdef LIBOWN
int ownfn(void)
{
    return 8;
}
#endif

#ifdef LIBSIDE
int sidefn(void)
{
    return 9;
}
#endif

#ifdef LIBINNER
extern int ownfn(void);
int innerfn(void)
{
    return ownfn();
}
#endif

#ifdef LIBOUTER
extern int innerfn(void);
extern int sidefn(void);
int outerfn(void)
{
    return innerfn() + sidefn();
}
#endif

#ifdef CHAINED
extern int outerfn(void);
int main(void)
{
    return outerfn();
}
#endif
