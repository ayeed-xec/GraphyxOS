/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Process 1 of the volume of Tests/boot/bench-collections.sh: the CF functions of arrays,
 * dictionaries, sets and data. It then runs /bin/objects, if the volume has it, for the same with
 * the methods. This one needs no class of a collection, so it also measures a CoreFoundation that
 * has none.
 */

#include "speed.h"

#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

static void nothing(const void *value, void *context)
{
    *(uintptr_t *)context ^= (uintptr_t)value;
}

static void nothing_two(const void *key, const void *value, void *context)
{
    *(uintptr_t *)context ^= (uintptr_t)key ^ (uintptr_t)value;
}

static CFComparisonResult compare(const void *one, const void *two, void *context)
{
    (void)context;
    return CFStringCompare(one, two, 0);
}

static volatile uintptr_t sink;

static void arrays(CFIndex n)
{
    CFArrayRef const array = CFArrayCreate(NULL, keys, n, &kCFTypeArrayCallBacks);
    CFTypeRef (^const grow)(void) = ^CFTypeRef {
      CFMutableArrayRef const made = CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks);

      for (CFIndex i = 0; i < n; i++)
          CFArrayAppendValue(made, keys[i]);
      return made;
    };

    speed("cf", "array create", n, n, ^{
      CFRelease(CFArrayCreate(NULL, keys, n, &kCFTypeArrayCallBacks));
    });
    speed("cf", "array add", n, n, ^{
      CFRelease(grow());
    });
    speed("cf", "array insert first", n, n, ^{
      CFMutableArrayRef const made = CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks);

      for (CFIndex i = 0; i < n; i++)
          CFArrayInsertValueAtIndex(made, 0, keys[i]);
      CFRelease(made);
    });
    speed("cf", "array read", n, n, ^{
      for (CFIndex i = 0; i < n; i++)
          sink = (uintptr_t)CFArrayGetValueAtIndex(array, i);
    });
    speed("cf", "array find missing", n, n, ^{
      sink = (uintptr_t)CFArrayGetFirstIndexOfValue(array, CFRangeMake(0, n), CFSTR("no"));
    });
    speed("cf", "array enumerate", n, n, ^{
      uintptr_t all = 0;

      CFArrayApplyFunction(array, CFRangeMake(0, n), nothing, &all);
      sink = all;
    });
    speed("cf", "array copy", n, n, ^{
      CFRelease(CFArrayCreateMutableCopy(NULL, 0, array));
    });
    if (n <= 1000)
        speed("cf", "array sort", n, n, ^{
          CFMutableArrayRef const made = CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks);

          for (CFIndex i = 0; i < n; i++)
              CFArrayAppendValue(made, keys[i * 389 % n]);
          CFArraySortValues(made, CFRangeMake(0, n), compare, NULL);
          CFRelease(made);
        });
    memory("cf", "array", n, ^CFTypeRef {
      return CFArrayCreate(NULL, keys, n, &kCFTypeArrayCallBacks);
    });
    memory("cf", "mutable array", n, grow);
    CFRelease(array);
}

static void dictionaries(CFIndex n)
{
    CFTypeRef (^const make)(void) = ^CFTypeRef {
      return CFDictionaryCreate(NULL, keys, keys, n, &kCFTypeDictionaryKeyCallBacks,
                                &kCFTypeDictionaryValueCallBacks);
    };
    CFTypeRef (^const grow)(void) = ^CFTypeRef {
      CFMutableDictionaryRef const made = CFDictionaryCreateMutable(
          NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);

      for (CFIndex i = 0; i < n; i++)
          CFDictionarySetValue(made, keys[i], keys[i]);
      return made;
    };
    CFDictionaryRef const dictionary = make();

    speed("cf", "dictionary create", n, n, ^{
      CFRelease(make());
    });
    speed("cf", "dictionary set", n, n, ^{
      CFRelease(grow());
    });
    speed("cf", "dictionary look up", n, n, ^{
      for (CFIndex i = 0; i < n; i++)
          sink = (uintptr_t)CFDictionaryGetValue(dictionary, equal_keys[i]);
    });
    speed("cf", "dictionary look up missing", n, 1, ^{
      sink = (uintptr_t)CFDictionaryGetValue(dictionary, CFSTR("no"));
    });
    speed("cf", "dictionary enumerate", n, n, ^{
      uintptr_t all = 0;

      CFDictionaryApplyFunction(dictionary, nothing_two, &all);
      sink = all;
    });
    speed("cf", "dictionary copy", n, n, ^{
      CFRelease(CFDictionaryCreateMutableCopy(NULL, 0, dictionary));
    });
    speed("cf", "dictionary set and remove", n, n, ^{
      CFMutableDictionaryRef const made = (CFMutableDictionaryRef)grow();

      for (CFIndex i = 0; i < n; i++)
          CFDictionaryRemoveValue(made, keys[i]);
      CFRelease(made);
    });
    memory("cf", "dictionary", n, make);
    memory("cf", "mutable dictionary", n, grow);
    CFRelease(dictionary);
}

static void sets(CFIndex n)
{
    CFTypeRef (^const make)(void) = ^CFTypeRef {
      return CFSetCreate(NULL, keys, n, &kCFTypeSetCallBacks);
    };
    CFTypeRef (^const grow)(void) = ^CFTypeRef {
      CFMutableSetRef const made = CFSetCreateMutable(NULL, 0, &kCFTypeSetCallBacks);

      for (CFIndex i = 0; i < n; i++)
          CFSetAddValue(made, keys[i]);
      return made;
    };
    CFSetRef const set = make();

    speed("cf", "set create", n, n, ^{
      CFRelease(make());
    });
    speed("cf", "set add", n, n, ^{
      CFRelease(grow());
    });
    speed("cf", "set look up", n, n, ^{
      for (CFIndex i = 0; i < n; i++)
          sink = CFSetContainsValue(set, equal_keys[i]);
    });
    speed("cf", "set enumerate", n, n, ^{
      uintptr_t all = 0;

      CFSetApplyFunction(set, nothing, &all);
      sink = all;
    });
    speed("cf", "set copy", n, n, ^{
      CFRelease(CFSetCreateMutableCopy(NULL, 0, set));
    });
    memory("cf", "set", n, make);
    memory("cf", "mutable set", n, grow);
    CFRelease(set);
}

static void data(CFIndex n)
{
    UInt8 *const bytes = calloc(1, (size_t)n + 1);
    CFTypeRef (^const make)(void) = ^CFTypeRef {
      return CFDataCreate(NULL, bytes, n);
    };
    CFTypeRef (^const grow)(void) = ^CFTypeRef {
      CFMutableDataRef const made = CFDataCreateMutable(NULL, 0);

      for (CFIndex i = 0; i < n; i++)
          CFDataAppendBytes(made, bytes, 1);
      return made;
    };

    speed("cf", "data create", n, 1, ^{
      CFRelease(make());
    });
    speed("cf", "data append", n, n, ^{
      CFRelease(grow());
    });
    memory("cf", "data", n, make);
    memory("cf", "mutable data", n, grow);
    free(bytes);
}

static int run(const char *path, char *const arguments[], char *const environment[])
{
    pid_t child;
    int status = 0;

    return posix_spawn(&child, path, NULL, NULL, arguments, environment) == 0 &&
           waitpid(child, &status, 0) == child && status == 0;
}

/* A program that uses CoreFoundation alone, from posix_spawn() until it has ended. */
static void launch(void)
{
    /* Static, because a block cannot take an array with it. */
    static char path[] = "/bin/start", tell[] = "tell";
    static char *const arguments[] = {path, NULL}, *const telling[] = {path, tell, NULL};
    static char *const environment[] = {NULL};

    /* The first one also reads the files. */
    if (!run(path, telling, environment)) {
        printf("speed: failed: %s\n", path);
        return;
    }
    speed("cf", "launch", 1000, 1, ^{
      run(path, arguments, environment);
    });
}

int main(void)
{
    char path[] = "/bin/objects";
    char *const arguments[] = {path, NULL}, *const environment[] = {NULL};

    for (int fd = 0; fd <= 2; fd++)
        close(fd);
    open("/dev/console", O_RDWR), dup(0), dup(0);
    printf("speed: begin\n");
    launch();
    make_keys();
    for (int i = 0; i < SIZES; i++) {
        arrays(sizes[i]);
        dictionaries(sizes[i]);
        sets(sizes[i]);
        data(sizes[i]);
    }
    if (access(path, X_OK) == 0 && !run(path, arguments, environment))
        printf("speed: failed: %s\n", path);
    printf("speed: end\n");
    return 42;
}
