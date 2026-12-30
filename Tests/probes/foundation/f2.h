// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#ifndef F2_H
#define F2_H

#import <Foundation/Foundation.h>
#import <objc/runtime.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>

#include "../probe.h"

#define UNUSED __attribute__((unused))

extern char **environ;

static int fork_ok __attribute__((used, section("__DATA,__objc_fork_ok")));

static id nothing UNUSED;

static const char *text_of(NSString *string)
{
    const char *const text = [string UTF8String];

    return text != NULL ? text : "(null)";
}

static NSString *without_addresses(NSString *text)
{
    if (text == nil)
        return nil;
    return [text stringByReplacingOccurrencesOfString:@"0x[0-9a-f]+"
                                           withString:@"<address>"
                                              options:NSRegularExpressionSearch
                                                range:NSMakeRange(0, [text length])];
}

static UNUSED const char *kind(id object)
{
    return object != nil ? object_getClassName(object) : "nil";
}

static UNUSED NSString *shown(id object)
{
    return
        [NSString stringWithFormat:@"%s:%@", kind(object), without_addresses([object description])];
}

static void attempt(const char *check, const char *name, NSString * (^body)(void))
{
    @autoreleasepool {
        @try {
            probe_note(check, "case=%s value=%s", name, text_of(without_addresses(body())));
        }
        @catch (NSException *exception) {
            probe_note(
                check, "case=%s raised=%s reason=%s userinfo=%s", name, text_of([exception name]),
                text_of(without_addresses([exception reason])),
                text_of(without_addresses([[[[exception userInfo] allKeys]
                    sortedArrayUsingSelector:@selector(compare:)] componentsJoinedByString:@","])));
        }
    }
}

static void leave_on_signal(int number)
{
    _exit(100 + number);
}

static void quiet_signals(void)
{
    static int const signals[] = {SIGSEGV, SIGBUS, SIGABRT, SIGILL, SIGTRAP, SIGFPE, SIGSYS};

    for (size_t i = 0; i < sizeof(signals) / sizeof(signals[0]); i++)
        signal(signals[i], leave_on_signal);
    alarm(10);
}

static NSString *logged_text(int descriptor)
{
    NSMutableData *const data = [NSMutableData data];
    char bytes[4096];
    ssize_t count;

    while ((count = read(descriptor, bytes, sizeof(bytes))) > 0)
        [data appendBytes:bytes length:(NSUInteger)count];
    NSString *const text = [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding];
    NSMutableArray *const lines = [NSMutableArray array];
    for (NSString *line in [text componentsSeparatedByString:@"\n"]) {
        NSRange const prefix = [line rangeOfString:@"^[0-9-]+ [0-9:.]+ [^\\]]*\\] "
                                           options:NSRegularExpressionSearch];
        NSString *const rest =
            prefix.location == 0 ? [line substringFromIndex:prefix.length] : line;
        if ([rest length] != 0)
            [lines addObject:without_addresses(rest)];
    }
    return [lines componentsJoinedByString:@"\n"];
}

static void report_end(const char *check, const char *name, pid_t process, int descriptor)
{
    int status = 0;

    @autoreleasepool {
        NSString *const logged = logged_text(descriptor);
        close(descriptor);
        must(waitpid(process, &status, 0) == process, "waitpid");
        if ([logged length] != 0)
            probe_note(check, "case=%s logged=%s", name, text_of(logged));
        if (WIFSIGNALED(status))
            probe_note(check, "case=%s signal=%d", name, WTERMSIG(status));
        else if (WEXITSTATUS(status) > 100)
            probe_note(check, "case=%s signal=%d", name, WEXITSTATUS(status) - 100);
        else if (WEXITSTATUS(status) != 0)
            probe_note(check, "case=%s exit=%d", name, WEXITSTATUS(status));
    }
}

static UNUSED void child(const char *check, const char *name, NSString * (^body)(void))
{
    int ends[2];
    pid_t process;

    must(pipe(ends) == 0, "pipe");
    fflush(stdout);
    process = fork();
    must(process >= 0, "fork");
    if (process == 0) {
        quiet_signals();
        dup2(ends[1], STDERR_FILENO);
        close(ends[0]);
        close(ends[1]);
        attempt(check, name, body);
        _exit(0);
    }
    close(ends[1]);
    report_end(check, name, process, ends[0]);
}

static pid_t started(const char *program, const char *name, const int ends[2])
{
    char *const arguments[] = {(char *)program, (char *)".", (char *)name, NULL};
    posix_spawn_file_actions_t actions;
    pid_t process;

    fflush(stdout);
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, ends[1], STDERR_FILENO);
    posix_spawn_file_actions_addclose(&actions, ends[0]);
    posix_spawn_file_actions_addclose(&actions, ends[1]);
    errno = posix_spawn(&process, program, &actions, NULL, arguments, environ);
    must(errno == 0, "posix_spawn");
    posix_spawn_file_actions_destroy(&actions);
    close(ends[1]);
    return process;
}

static const char *program_path;
static const char *chosen_case;

static UNUSED void isolated(const char *check, const char *name, NSString * (^body)(void))
{
    char both[200];
    int ends[2];
    pid_t process;

    snprintf(both, sizeof(both), "%s/%s", check, name);
    if (chosen_case != NULL) {
        if (strcmp(both, chosen_case) == 0)
            attempt(check, name, body);
        return;
    }
    must(pipe(ends) == 0, "pipe");
    process = started(program_path, both, ends);
    report_end(check, name, process, ends[0]);
}

static UNUSED int enter_isolated(int argc, char **argv)
{
    program_path = argv[0];
    if (argc == 3) {
        chosen_case = argv[2];
        quiet_signals();
        return 1;
    }
    probe_enter(argc, argv);
    return 0;
}

static NSString *method_names(Class class)
{
    NSMutableArray *const names = [NSMutableArray array];
    unsigned int count = 0;
    Method *const methods = class_copyMethodList(class, &count);

    for (unsigned int i = 0; i < count; i++) {
        const char *const name = sel_getName(method_getName(methods[i]));
        if (name[0] != '_' && name[0] != '.')
            [names addObject:@(name)];
    }
    free(methods);
    [names sortUsingSelector:@selector(compare:)];
    return [names componentsJoinedByString:@","];
}

static UNUSED void describe_class(const char *name)
{
    Class const class = objc_getClass(name);
    const char *image;
    const char *slash;

    if (class == Nil) {
        probe_note("class", "name=%s absent", name);
        return;
    }
    image = class_getImageName(class);
    slash = image != NULL ? strrchr(image, '/') : NULL;
    probe_note("class", "name=%s superclass=%s image=%s", name,
               class_getSuperclass(class) != Nil ? class_getName(class_getSuperclass(class))
                                                 : "none",
               slash != NULL ? slash + 1 : "none");
    probe_note("instance-methods", "name=%s list=%s", name, text_of(method_names(class)));
    probe_note("class-methods", "name=%s list=%s", name,
               text_of(method_names(object_getClass(class))));
}

#endif
