// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "../../probe.h"

#import <Foundation/Foundation.h>
#import <OSLog/OSLog.h>

#include <dlfcn.h>
#include <os/log.h>
#include <os/signpost.h>
#include <sys/sysctl.h>

// Declared as the Swift runtime declares it (stdlib/public/stubs/Availability.mm).
struct version {
    unsigned int major, minor, patch;
};

static void owner(const char *name)
{
    void *address = dlsym(RTLD_DEFAULT, name);
    Dl_info info;

    if (address == NULL || dladdr(address, &info) == 0)
        probe_note("owner", "name=%s found=0", name);
    else
        probe_note("owner", "name=%s found=1 library=%s", name, info.dli_fname);
}

static void system_version(void)
{
    int (*get)(struct version *) =
        (int (*)(struct version *))dlsym(RTLD_DEFAULT, "os_system_version_get_current_version");
    struct version version = {7, 7, 7};
    char text[64] = "";
    size_t size = sizeof(text);

    sysctlbyname("kern.osproductversion", text, &size, NULL, 0);
    if (get == NULL) {
        probe_note("version", "found=0 sysctl=%s", text);
        return;
    }
    int result = get(&version);
    probe_note("version", "found=1 ret=%d numbers=%u.%u.%u sysctl=%s", result, version.major,
               version.minor, version.patch, text);
}

static void identifiers(const char *name, os_log_t log)
{
    int object = 0;
    os_signpost_id_t first = os_signpost_id_generate(log);
    os_signpost_id_t second = os_signpost_id_generate(log);
    os_signpost_id_t pointer = os_signpost_id_make_with_pointer(log, &object);

    probe_note("identifiers", "log=%s enabled=%d null=%d second-minus-first=%lld pointer-is=%s",
               name, os_signpost_enabled(log), first == OS_SIGNPOST_ID_NULL,
               (long long)(second - first),
               pointer == OS_SIGNPOST_ID_NULL                    ? "null"
               : pointer == (os_signpost_id_t)(uintptr_t)&object ? "address"
                                                                 : "other");
}

// One signpost and one message for each way to mark an argument, then the text that the log
// gives back to this process. OSLog is loaded here, because run.sh links Foundation alone.
static void privacy(void)
{
    static const char subsystem[] = "org.graphyx.probe.privacy";
    os_log_t log = os_log_create(subsystem, "signposts");
    os_signpost_id_t spid = os_signpost_id_generate(log);
    // Not a constant, so the log cannot take it from the program's file.
    NSString *made = [NSString stringWithFormat:@"text-%d", getpid()];
    const char *text = made.UTF8String;
    NSError *error = nil;
    Class store_class;
    OSLogStore *store;
    NSPredicate *predicate;
    size_t count = 0;

    os_signpost_event_emit(log, spid, "unmarked", "%s %d", text, 41);
    os_signpost_event_emit(log, spid, "public", "%{public}s %{public}d", text, 42);
    os_signpost_event_emit(log, spid, "private", "%{private}s %{private}d", text, 43);
    os_log(log, "unmarked %s %d", text, 41);
    os_log(log, "public %{public}s %{public}d", text, 42);
    os_log(log, "private %{private}s %{private}d", text, 43);

    if (dlopen("/System/Library/Frameworks/OSLog.framework/OSLog", RTLD_NOW) == NULL ||
        (store_class = NSClassFromString(@"OSLogStore")) == nil) {
        probe_note("privacy", "store=absent");
        return;
    }
    store = [store_class storeWithScope:OSLogStoreCurrentProcessIdentifier error:&error];
    if (store == nil) {
        probe_note("privacy", "store=refused code=%ld", (long)error.code);
        return;
    }
    predicate = [NSPredicate predicateWithFormat:@"subsystem == %@", @(subsystem)];
    for (OSLogEntry *entry in [store entriesEnumeratorWithOptions:0
                                                         position:nil
                                                        predicate:predicate
                                                            error:&error]) {
        NSString *shown = [entry.composedMessage stringByReplacingOccurrencesOfString:made
                                                                           withString:@"TEXT"];
        bool signpost = [entry isKindOfClass:NSClassFromString(@"OSLogEntrySignpost")];
        NSString *name = signpost ? ((OSLogEntrySignpost *)entry).signpostName : @"-";

        probe_note("privacy", "kind=%s name=%s shown=\"%s\"", signpost ? "signpost" : "message",
                   name.UTF8String, shown.UTF8String);
        count++;
    }
    probe_note("privacy-count", "entries=%zu", count);
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);
    owner("os_system_version_get_current_version");
    owner("os_signpost_enabled");
    owner("os_signpost_id_generate");
    owner("os_signpost_id_make_with_pointer");
    owner("_os_signpost_emit_with_name_impl");
    system_version();
    identifiers("created", os_log_create("org.graphyx.probe", "signposts"));
    identifiers("default", OS_LOG_DEFAULT);
    identifiers("disabled", OS_LOG_DISABLED);
    @autoreleasepool {
        privacy();
    }
    return 0;
}
