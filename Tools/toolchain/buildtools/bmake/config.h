// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// config.h for the stage-1 bmake, generated for the Linux host by
// Tools/toolchain/buildtools/bmake/build.sh (which copies this file into the
// object directory). Derived once from upstream config.h.in's 74 undefs by
// compiling every translation unit and keeping the set that links; see
// Tools/toolchain/bmake/_PROVENANCE. _PATH_DEFSYSPATH points at the fetched
// tree's mk/ because an empty defsyspath makes bmake fatal with
// "no system rules (sys.mk)" before it reads any Makefile.
#ifndef CONFIG_H
#define CONFIG_H

#define HAVE_ARC4RANDOM 1
#define HAVE_BYTE_STRING_H 1
#define HAVE_DIRENT_H 1
#define HAVE_DEV_STDIN 1
#define HAVE_EMALLOC 1
#define HAVE_ERR 1
#define HAVE_ERRX 1
#define HAVE_ERR_H 1
#define HAVE_FCNTL_H 1
#define HAVE_FORK 1
#define HAVE_GETCWD 1
#define HAVE_GETENV 1
#define HAVE_GETOPT 1
#define HAVE_GETPGID 1
#define HAVE_INTTYPES_H 1
#define HAVE_KILL 1
#define HAVE_LIBGEN_H 1
#define HAVE_LIMITS_H 1
#define HAVE_LSTAT 1
#define HAVE_MEMMOVE 1
#define HAVE_MKSTEMP 1
#define HAVE_MMAP 1
#define HAVE_POLL_H 1
#define HAVE_PWRITE 1
#define HAVE_RAND 1
#define HAVE_REALLOCARR 1
#define HAVE_SETPGID 1
#define HAVE_SETPROGNAME 1
#define HAVE_SETSID 0
#define HAVE_SIGACTION 1
#define HAVE_SIG_ATOMIC_T 1
#define HAVE_SIGBLOCK 0
#define HAVE_SIGVEC 0
#define HAVE_SNPRINTF 1
#define HAVE_SRAND 1
#define HAVE_STDINT_H 1
#define HAVE_STDIO_H 1
#define HAVE_STDLIB_H 1
#define HAVE_STRING_H 1
#define HAVE_STRINGIZE 1
#define HAVE_STRERROR 1
#include <features.h>
#if !defined(__GLIBC__) || __GLIBC_PREREQ(2, 38)
#define HAVE_STRLCPY 1
#endif
#define HAVE_STRSEP 1
#define HAVE_STRTOL 1
#define HAVE_STRTOLL 1
// The host libc has dirname/basename (libgen.h); defining them keeps
// dirname.c's NetBSD fallback — and its namespace.h include, which the
// fetched tree does not carry — out of the build.
#define HAVE_DIRNAME 1
#define HAVE_BASENAME 1
#define HAVE_SYSCTL 1
#define HAVE_SYS_CDEFS_H 1
#define HAVE_SYS_FILE_H 1
#define HAVE_SYS_MMAN_H 1
#define HAVE_SYS_PARAM_H 1
#define HAVE_SYS_RESOURCE_H 1
#define HAVE_SYS_SELECT_H 1
#define HAVE_SYS_SOCKET_H 1
#define HAVE_SYS_STAT_H 1
#define HAVE_SYS_SYSCTL_H 1
#define HAVE_SYS_TIME_H 1
#define HAVE_SYS_UTSNAME_H 1
#define HAVE_SYS_WAIT_H 1
#define HAVE_UNISTD_H 1
#define HAVE_UNSETENV 1
#define HAVE_SETENV 1
#define HAVE_VSNPRINTF 1
#define HAVE_WAIT4 1
#define HAVE_WAITPID 1
#define HAVE_VOID_SIGNAL 1
#define HAVE_DECL_SYS_SIGLIST 1
#define HAVE_UNION_WAIT 0
#define HAVE_SYS_ERRLIST 0
#define TIME_WITH_SYS_TIME 1
#define MACHINE "x86_64"
#define MACHINE_ARCH "amd64"
#define NOSTDINC ""
#define PREFIX "/"
#define MAKELEVEL 0
#define MAXPATHLEN 4096
#define PATH_MAX 4096
#define DEFSHELLNAME "/bin/sh"

#endif /* CONFIG_H */
