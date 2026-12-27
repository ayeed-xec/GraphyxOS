/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* What libxo's configure finds on macOS. */
#ifndef XO_CONFIG_H
#define XO_CONFIG_H

#define HAVE_DLFCN_H 1
#define HAVE_GETPROGNAME 1
#define HAVE_HUMANIZE_NUMBER 1
#define HAVE_PRINTFLIKE 1
#define HAVE_SUN_LEN 1
#define HAVE_SYSCTLBYNAME 1

/* The keyword goes before the declaration; libxo.c gives the value. */
#define HAVE_THREAD_LOCAL THREAD_LOCAL_before

#define LIBXO_VERSION "1.6.0"
#define LIBXO_VERSION_EXTRA ""

#endif /* XO_CONFIG_H */
