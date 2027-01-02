/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "../include/nvram_rules.h"

#include <stddef.h>

/* gVariablePermissions, as built for x86_64. */
const struct nvram_permission nvram_permissions[] = {
    {"aapl,pci", NVRAM_ROOT_REQUIRED},
    {"battery-health", NVRAM_ROOT_REQUIRED | NVRAM_NEVER_DELETE},
    {"boot-image", NVRAM_USER_WRITE},
    {"com.apple.System.fp-state", NVRAM_KERNEL_ONLY},
    {"enable-ephdm", NVRAM_RESTORE_MODIFY_ONLY},
    {"fm-account-masked", NVRAM_ROOT_REQUIRED | NVRAM_NEVER_DELETE},
    {"fm-activation-locked", NVRAM_ROOT_REQUIRED | NVRAM_NEVER_DELETE},
    {"fm-spkeys", NVRAM_ROOT_REQUIRED | NVRAM_NEVER_DELETE},
    {"fm-spstatus", NVRAM_ROOT_REQUIRED | NVRAM_NEVER_DELETE},
    {"policy-nonce-digests", NVRAM_RESET_ONLY_DELETE},
    {"recoveryos-passcode-blob", NVRAM_SYSTEM_READ_HIDDEN},
    {"security-password", NVRAM_ROOT_REQUIRED},
    {"system-passcode-lock-blob", NVRAM_SYSTEM_READ_HIDDEN},
    {"testSysReadHidden", NVRAM_SYSTEM_READ_HIDDEN | NVRAM_TESTING_ONLY},
    {"testKernelOnly", NVRAM_KERNEL_ONLY | NVRAM_TESTING_ONLY},
    {"testResetOnlyDel", NVRAM_RESET_ONLY_DELETE | NVRAM_TESTING_ONLY},
    {"testNeverDel", NVRAM_NEVER_DELETE | NVRAM_TESTING_ONLY},
    {"testUserWrite", NVRAM_USER_WRITE | NVRAM_TESTING_ONLY},
    {"testRootReq", NVRAM_ROOT_REQUIRED | NVRAM_TESTING_ONLY},
    {"reclaim-int", NVRAM_INTERNAL_ONLY},
    {NULL, NVRAM_FULL_ACCESS},
};

#define MOD (uint8_t) NVRAM_OP_MOD
#define RD (uint8_t) NVRAM_OP_RD
#define RST (uint8_t) NVRAM_OP_RST
#define DEL (uint8_t) NVRAM_OP_DEL

/* gVariableEntitlements. */
const struct nvram_entitlement nvram_entitlements[] = {
    {MOD | RST, NVRAM_COMMON, "ownership-warning", "com.apple.private.iokit.ddl-write"},
    {MOD, NVRAM_SYSTEM, "BluetoothInfo", "com.apple.private.iokit.nvram-bluetooth"},
    {MOD, NVRAM_SYSTEM, "BluetoothUHEDevices", "com.apple.private.iokit.nvram-bluetooth"},
    {MOD, NVRAM_COMMON, "bluetoothExternalDongleFailed", "com.apple.private.iokit.nvram-bluetooth"},
    {MOD, NVRAM_COMMON, "bluetoothInternalControllerInfo",
     "com.apple.private.iokit.nvram-bluetooth"},
    {RD, NVRAM_SYSTEM, "current-network", "com.apple.private.security.nvram.wifi-psks"},
    {RD, NVRAM_WIFI, "current-network", "com.apple.private.security.nvram.wifi-psks"},
    {RD, NVRAM_SYSTEM, "preferred-networks", "com.apple.private.security.nvram.wifi-psks"},
    {RD, NVRAM_WIFI, "preferred-networks", "com.apple.private.security.nvram.wifi-psks"},
    {RD, NVRAM_SYSTEM, "preferred-count", "com.apple.private.security.nvram.wifi-psks"},
    {RD, NVRAM_WIFI, "preferred-count", "com.apple.private.security.nvram.wifi-psks"},
    {MOD | RD, NVRAM_SYSTEM, "fmm-mobileme-token-FMM", "com.apple.private.security.nvram.fmm"},
    {MOD | RD, NVRAM_COMMON, "fmm-mobileme-token-FMM", "com.apple.private.security.nvram.fmm"},
    {MOD | RD, NVRAM_SYSTEM, "fmm-mobileme-token-FMM-BridgeHasAccount",
     "com.apple.private.security.nvram.fmm"},
    {MOD | RD, NVRAM_COMMON, "fmm-mobileme-token-FMM-BridgeHasAccount",
     "com.apple.private.security.nvram.fmm"},
    {MOD | RD, NVRAM_SYSTEM, "fmm-computer-name", "com.apple.private.security.nvram.fmm"},
    {MOD | RD, NVRAM_COMMON, "fmm-computer-name", "com.apple.private.security.nvram.fmm"},
    {MOD, NVRAM_SYSTEM, "rdma-enable", "com.apple.private.iokit.rdma"},
    {MOD, NVRAM_COMMON, "rdma-enable", "com.apple.private.iokit.rdma"},
    {MOD | RST, NVRAM_COMMON, "testEntModRst", "com.apple.private.iokit.testEntModRst"},
    {MOD | RST, NVRAM_SYSTEM, "testEntModRstSys", "com.apple.private.iokit.testEntModRst"},
    {RST, NVRAM_COMMON, "testEntRst", "com.apple.private.iokit.testEntRst"},
    {RST, NVRAM_SYSTEM, "testEntRstSys", "com.apple.private.iokit.testEntRst"},
    {RD, NVRAM_COMMON, "testEntRd", "com.apple.private.iokit.testEntRd"},
    {RD, NVRAM_SYSTEM, "testEntRdSys", "com.apple.private.iokit.testEntRd"},
    {DEL, NVRAM_COMMON, "testEntDel", "com.apple.private.iokit.testEntDel"},
    {DEL, NVRAM_SYSTEM, "testEntDelSys", "com.apple.private.iokit.testEntDel"},
    {0, NVRAM_COMMON, NULL, NULL},
};

/* IONVRAMSystemVariableList (IOKitKeysPrivate.h). */
#define SYSTEM_NAMES                                                                               \
    "allow-root-hash-mismatch", "auto-boot", "auto-boot-halt-stage", "base-system-path",           \
        "boot-args", "boot-command", "boot-image", "bootdelay", "com.apple.System.boot-nonce",     \
        "darkboot", "emu", "one-time-boot-command", "policy-nonce-digests", "prevent-restores",    \
        "prev-lang:kbd", "root-live-fs", "sep-debug-args", "StartupMute", "SystemAudioVolume",     \
        "SystemAudioVolumeExtension", "SystemAudioVolumeSaved"

const char *const nvram_system_names[] = {SYSTEM_NAMES, NULL};
/* IONVRAMSystemVariableListInternal. */
const char *const nvram_system_names_internal[] = {SYSTEM_NAMES, "force-lock-bits", "stress-rack",
                                                   NULL};

/* Not from xnu: see nvram_rules.h. */
const char *const nvram_protected_names[] = {"boot-args", "csr-active-config", "csr-data", NULL};

static int same(const char *a, const char *b)
{
    while (*a != 0 && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}

static int listed(const char *const *list, const char *name)
{
    for (; *list != NULL; list++) {
        if (same(*list, name))
            return 1;
    }
    return 0;
}

uint32_t nvram_permission_bits(const char *name)
{
    const struct nvram_permission *entry = nvram_permissions;

    while (entry->name != NULL && !same(entry->name, name))
        entry++;
    return entry->bits;
}

int nvram_is_system_name(const char *name, int internal)
{
    return listed(internal ? nvram_system_names_internal : nvram_system_names, name);
}

int nvram_is_protected_name(const char *name)
{
    return listed(nvram_protected_names, name);
}

static int kernel_name(const char *name)
{
    const char *prefix = NVRAM_KERNEL_PREFIX;

    while (*prefix != 0) {
        if (*name++ != *prefix++)
            return 0;
    }
    return 1;
}

static int entitled(const struct nvram_caller *caller, const char *entitlement)
{
    return caller->entitled != NULL && caller->entitled(caller->context, entitlement) != 0;
}

/* translateGUID: the space an entitlement entry is looked up in. */
static enum nvram_space translated(enum nvram_space space, const char *name,
                                   const struct nvram_caller *caller)
{
    if (caller->system_active) {
        if (nvram_is_system_name(name, caller->internal) || space == NVRAM_SYSTEM)
            return NVRAM_SYSTEM;
        return space;
    }
    return space == NVRAM_SYSTEM ? NVRAM_COMMON : space;
}

/*
 * verifyVarEntitlement. Returns 0 when the variable has an entitlement for
 * this operation and the caller does not hold it; *checked is 1 when it has
 * one and the caller holds it.
 */
static int variable_entitlement(enum nvram_operation operation, enum nvram_space space,
                                const char *name, const struct nvram_caller *caller, int *checked)
{
    const enum nvram_space where = translated(space, name, caller);
    const struct nvram_entitlement *entry;

    *checked = 0;
    for (entry = nvram_entitlements; entry->name != NULL; entry++) {
        if (same(entry->name, name) && entry->space == (uint8_t)where) {
            if (entry->operations & (1u << operation)) {
                *checked = 1;
                return entitled(caller, entry->entitlement);
            }
            break;
        }
    }
    return 1;
}

int nvram_permitted(enum nvram_operation operation, enum nvram_space space, const char *name,
                    const struct nvram_caller *caller)
{
    const int system = space == NVRAM_SYSTEM;
    int variable, listed_system, may_modify, system_allowed;
    uint32_t bits;

    if (!variable_entitlement(operation, space, name, caller, &variable))
        return 0;
    bits = nvram_permission_bits(name);
    if ((bits & NVRAM_KERNEL_ONLY) || kernel_name(name))
        return caller->kernel;
    if ((bits & NVRAM_RESTORE_MODIFY_ONLY) && (NVRAM_OP_MOD & (1u << operation)))
        return caller->restore;
    if ((bits & NVRAM_INTERNAL_ONLY) && !caller->internal)
        return 0;

    /* The added rule; reading stays as xnu has it. */
    if (operation != NVRAM_READ && operation != NVRAM_INIT && nvram_is_protected_name(name) &&
        !caller->kernel && !caller->unrestricted)
        return 0;

    listed_system = nvram_is_system_name(name, caller->internal);
    system_allowed = caller->kernel || entitled(caller, NVRAM_ENTITLEMENT_SYSTEM) ||
                     (caller->internal && entitled(caller, NVRAM_ENTITLEMENT_SYSTEM_INTERNAL));
    may_modify = caller->kernel || (bits & NVRAM_USER_WRITE) || caller->administrator || variable ||
                 entitled(caller, NVRAM_ENTITLEMENT_WRITE);

    switch (operation) {
    case NVRAM_READ:
        if (system && (bits & NVRAM_SYSTEM_READ_HIDDEN))
            return entitled(caller, NVRAM_ENTITLEMENT_SYSTEM_HIDDEN);
        return caller->kernel || caller->administrator || (bits & NVRAM_FULL_ACCESS) || variable ||
               entitled(caller, NVRAM_ENTITLEMENT_READ);

    case NVRAM_DELETE:
    case NVRAM_OBLITERATE:
    case NVRAM_RESET:
        if (bits & NVRAM_NEVER_DELETE)
            return 0;
        if (operation != NVRAM_RESET && (bits & NVRAM_RESET_ONLY_DELETE))
            return 0;
        /* fallthrough */
    case NVRAM_WRITE:
        if (!may_modify)
            return 0;
        /* A system variable outside the list needs the system entitlement,
         * or its own. */
        if (system && !listed_system && !variable && !system_allowed)
            return 0;
        return 1;

    case NVRAM_INIT:
        break;
    }
    return 0;
}
