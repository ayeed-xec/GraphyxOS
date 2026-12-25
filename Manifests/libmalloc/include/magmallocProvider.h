/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * Stand-in for the header `dtrace -h -s magmallocProvider.d` generates. The
 * GRAPHYX toolchain has no DTrace, so every probe expands to nothing and every
 * `_ENABLED()` is 0; the names and arities follow src/magmallocProvider.d.
 */
#ifndef MAGMALLOC_PROVIDER_H
#define MAGMALLOC_PROVIDER_H
#define MAGMALLOC_REFRESHINDEX(arg0, arg1, arg2)
#define MAGMALLOC_REFRESHINDEX_ENABLED() (0)
#define MAGMALLOC_DEPOTREGION(arg0, arg1, arg2, arg3, arg4)
#define MAGMALLOC_DEPOTREGION_ENABLED() (0)
#define MAGMALLOC_RECIRCREGION(arg0, arg1, arg2, arg3, arg4)
#define MAGMALLOC_RECIRCREGION_ENABLED() (0)
#define MAGMALLOC_ALLOCREGION(arg0, arg1, arg2, arg3)
#define MAGMALLOC_ALLOCREGION_ENABLED() (0)
#define MAGMALLOC_DEALLOCREGION(arg0, arg1, arg2)
#define MAGMALLOC_DEALLOCREGION_ENABLED() (0)
#define MAGMALLOC_MADVFREEREGION(arg0, arg1, arg2, arg3)
#define MAGMALLOC_MADVFREEREGION_ENABLED() (0)
#define MAGMALLOC_PRESSURERELIEFBEGIN(arg0, arg1, arg2)
#define MAGMALLOC_PRESSURERELIEFBEGIN_ENABLED() (0)
#define MAGMALLOC_PRESSURERELIEFEND(arg0, arg1, arg2, arg3)
#define MAGMALLOC_PRESSURERELIEFEND_ENABLED() (0)
#define MAGMALLOC_MALLOCERRORBREAK()
#define MAGMALLOC_MALLOCERRORBREAK_ENABLED() (0)
#endif
