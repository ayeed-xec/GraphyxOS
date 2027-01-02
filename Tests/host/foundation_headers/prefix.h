/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* What a build of Libc generates from its list of platforms, which these two macros of its
   headers need. Nothing of Foundation, CoreFoundation or the runtime is included here, so a
   header still has to bring all of that itself. */
#pragma once

#include <Availability.h>
#include <sys/cdefs.h>
#undef __DARWIN_ALIAS_STARTING
#define __DARWIN_ALIAS_STARTING(...)
#undef __POSIX_C_DEPRECATED
#define __POSIX_C_DEPRECATED(...)
