// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The headers of ten of the components in one translation unit: each of these
// reaches into at least two of them (stdio.h is Libc's, its types are the
// kernel's and libpthread's, its availability marks AvailabilityVersions').
// mach.c has the ones that reach libsyscall's; run.sh names the headers that
// are in neither and what each waits for.

#include <Block.h>
#include <assert.h>
#include <ctype.h>
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <libkern/OSAtomic.h>
#include <limits.h>
#include <locale.h>
#include <objc/message.h>
#include <objc/objc.h>
#include <objc/runtime.h>
#include <os/lock.h>
#include <pthread.h>
#include <regex.h>
#include <sched.h>
#include <setjmp.h>
#include <signal.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/cdefs.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <wchar.h>
#include <wctype.h>
#include <xlocale.h>

_Static_assert(sizeof(pthread_t) == 8 && sizeof(pthread_mutex_t) == 64, "libpthread's types");
_Static_assert(sizeof(off_t) == 8 && sizeof(pid_t) == 4 && sizeof(size_t) == 8,
               "the kernel's types");
_Static_assert(sizeof(struct stat) == 144, "stat is the 64-bit inode one");
_Static_assert(sizeof(os_unfair_lock) == 4, "libplatform's lock");
_Static_assert(sizeof(fpos_t) == 8 && EOF == -1 && BUFSIZ == 1024, "Libc's stdio");
// _regex.h defines REG_USEBYTES for a deployment target of macOS 26.4 or later.
_Static_assert(REG_USEBYTES == REG_DUMP, "Libc's regex.h with the 26.4 release");
_Static_assert(RTLD_LAZY == 1 && RTLD_DEFAULT == (void *)-2, "dyld's dlfcn.h");
_Static_assert(sizeof(id) == 8 && sizeof(SEL) == 8 && sizeof(BOOL) == 1, "objc4's types");

int main(void)
{
    int (^twice)(int) = ^(int x) {
      return 2 * x;
    };
    FILE *out = stdout;
    return isdigit('7') && out != NULL && strlen("ab") == 2 ? twice(0) : 1;
}
