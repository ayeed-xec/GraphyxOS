// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include <mach/mach.h>
#include <mach/mach_vm.h>

#include "../../probe.h"

#define EXTRA_IMAGE "/usr/lib/libbz2.1.0.dylib"

static void checks_emit(const char *line)
{
    puts(line);
    fflush(stdout);
}

#include "checks.h"

static const char *protection(void *address)
{
    static char text[4];
    mach_vm_address_t at = (mach_vm_address_t)(uintptr_t)address;
    mach_vm_size_t size = 0;
    natural_t depth = 0;
    vm_region_submap_info_data_64_t info;

    for (;;) {
        mach_msg_type_number_t count = VM_REGION_SUBMAP_INFO_COUNT_64;
        if (mach_vm_region_recurse(mach_task_self(), &at, &size, &depth,
                                   (vm_region_recurse_info_t)&info, &count) != KERN_SUCCESS ||
            at > (mach_vm_address_t)(uintptr_t)address)
            return "unknown";
        if (!info.is_submap)
            break;
        depth++;
    }
    text[0] = info.protection & VM_PROT_READ ? 'r' : '-';
    text[1] = info.protection & VM_PROT_WRITE ? 'w' : '-';
    text[2] = info.protection & VM_PROT_EXECUTE ? 'x' : '-';
    return text;
}

static void *lookup(const char *name)
{
    char check[96];
    Dl_info info;
    void *address = dlsym(RTLD_DEFAULT, name);

    snprintf(check, sizeof(check), "dlsym-%s", name);
    if (address == NULL) {
        probe_note(check, "found=0");
        return NULL;
    }
    probe_note(check, "found=1 image=%s prot=%s",
               dladdr(address, &info) && info.dli_fname ? info.dli_fname : "unknown",
               protection(address));
    return address;
}

enum { KEYMGR_SLOT = 9 };

static struct {
    long once;
    void *ptr;
} *slot;

static void say_slot(const char *when)
{
    say("%s-once=%s %s-ptr-null=%d ", when,
        slot->once == 0     ? "0"
        : slot->once == ~0L ? "done"
                            : "other",
        when, slot->ptr == NULL);
}

static void once_slot(int thread_first)
{
    say_slot("start");
    for (int step = 0; step < 2; step++) {
        if (step == thread_first) {
            km_get(FRESH);
            km_unlock(FRESH);
            say_slot("after-pw");
        }
        else if ((have & NEED_TD) == NEED_TD) {
            km_tset(thread_key, mark_a);
            say_slot("after-td");
        }
    }
}

static void library(void)
{
    static const char path[] = "/usr/lib/system/libkeymgr.dylib";
    if (dlopen(path, RTLD_LAZY | RTLD_NOLOAD) != NULL) {
        probe_note("library", "path=%s already-loaded=1", path);
        return;
    }
    probe_note("library", "path=%s already-loaded=0 dlopen=%d", path,
               dlopen(path, RTLD_LAZY) != NULL);
}

int main(int argc, char **argv)
{
    void *found[N_NAMES];

    probe_enter(argc, argv);
    alarm(1200);
    library();
    for (int i = 0; i < N_NAMES; i++)
        found[i] = lookup(names[i]);
    bind_names(found);
    slot = lookup("_os_alloc_once_table");
    run_checks();
    if (slot == NULL) {
        probe_note("once-slot-pw-first", "skipped=missing-symbol");
        probe_note("once-slot-td-first", "skipped=missing-symbol");
        return 0;
    }
    slot += KEYMGR_SLOT;
    run("once-slot-pw-first", once_slot, 0, NEED_PW, 0);
    run("once-slot-td-first", once_slot, 1, NEED_PW, 0);
    return 0;
}
