/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* Exceptions of Objective-C and C++, through frames of each other. */

#include "objc.h"

#include <dispatch/dispatch.h>
#include <objc/NSObject.h>
#include <objc/objc-exception.h>
#include <objc/objc-sync.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

@interface Problem : NSObject
@end
@interface SmallProblem : Problem
@end
@implementation Problem
@end
@implementation SmallProblem
@end

static int cleaned;

struct Cleaner {
    ~Cleaner() { cleaned++; }
};

__attribute__((noinline)) static void throw_object(id object)
{
    Cleaner cleaner;

    @throw object;
}

/* 1 for a SmallProblem, 2 for a Problem, 3 for another object, 4 for what is not one. */
static int kind_of(void (^body)(void))
{
    int kind = 0;

    @try {
        body();
    }
    @catch (SmallProblem *) {
        kind = 1;
    }
    @catch (Problem *) {
        kind = 2;
    }
    @catch (id) {
        kind = 3;
    }
    @catch (...) {
        kind = 4;
    }
    @finally {
        cleaned += 100;
    }
    return kind;
}

static int how_it_ends(void (^body)(void))
{
    int status = 0;
    pid_t child = fork();

    if (child == 0) {
        close(2);
        body();
        _exit(0);
    }
    return waitpid(child, &status, 0) == child && WIFSIGNALED(status) ? WTERMSIG(status) : 0;
}

int exception_checks(void)
{
    SmallProblem *small = [SmallProblem new];
    bool caught = false;

    CHECK(kind_of(^{
            throw_object(small);
          }) == 1);
    CHECK(cleaned == 101);
    CHECK(kind_of(^{
            throw_object([Problem new]);
          }) == 2);
    CHECK(kind_of(^{
            throw_object([NSObject new]);
          }) == 3);
    CHECK(kind_of(^{
            throw 5;
          }) == 4);
    CHECK(kind_of(^{
          }) == 0);
    try {
        throw_object(small);
    }
    catch (Problem *problem) {
        caught = problem == small;
    }
    CHECK(caught);
    CHECK(kind_of(^{
            @try {
                throw_object(small);
            }
            @catch (Problem *) {
                @throw;
            }
          }) == 1);
    CHECK(kind_of(^{
            @synchronized(small) {
                throw_object(small);
            }
          }) == 1 &&
          objc_sync_exit(small) != 0);
    CHECK(how_it_ends(^{
            throw_object(small);
          }) == SIGABRT);
    /* No exception leaves what libdispatch calls. */
    CHECK(how_it_ends(^{
            @try {
                dispatch_sync(dispatch_queue_create("org.graphyx.throw", NULL), ^{
                  throw_object(small);
                });
            }
            @catch (id) {
            }
          }) == SIGABRT);
    return finish("objc-exceptions");
}
