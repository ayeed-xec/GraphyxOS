/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Who may read, write and delete which NVRAM variable.
 *
 * On the machines whose variables xnu keeps itself these are the rules of
 * IODTNVRAM (iokit/Kernel/IONVRAM.cpp: gVariablePermissions,
 * gVariableEntitlements, the system variable list and verifyPermission). They
 * are private to that file, and a platform whose variables are the firmware's
 * takes IODTNVRAM's place altogether, so the same rules are written out here
 * for it: the tables entry for entry as xnu has them for x86_64, the decision
 * step for step. Tests/host/nvram-rules reads xnu's tables from its source
 * and fails when the two differ.
 *
 * One rule is added. The variables that hold the system's integrity
 * configuration and the kernel's command line (nvram_protected_names) are
 * only changed by the kernel, or by a caller on a machine whose configuration
 * allows it: csr_check(CSR_ALLOW_UNRESTRICTED_NVRAM).
 *
 * Plain C with no kernel dependency: what the decision needs to know about
 * the caller comes in as struct nvram_caller.
 */

#ifndef NVRAM_RULES_H
#define NVRAM_RULES_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* IONVRAMOperation, in its order. */
enum nvram_operation {
    NVRAM_INIT = 0,
    NVRAM_READ = 1,
    NVRAM_WRITE = 2,
    NVRAM_DELETE = 3,
    NVRAM_OBLITERATE = 4,
    NVRAM_RESET = 5,
};

/* Whose variable a GUID makes it. */
enum nvram_space {
    NVRAM_COMMON = 0, /* 7C436110-AB2A-4BBB-A880-FE41995C9F82, and a plain name */
    NVRAM_SYSTEM = 1, /* 40A0DDD2-77F8-4392-B4A3-1E7304206516 */
    NVRAM_WIFI = 2,   /* 36C28AB5-6566-4C50-9EBD-CBB920F83843 */
    NVRAM_FOREIGN = 3 /* any other */,
};

/* VariablePermission's bits. */
#define NVRAM_USER_WRITE 0x001u
#define NVRAM_ROOT_REQUIRED 0x002u
#define NVRAM_KERNEL_ONLY 0x004u
#define NVRAM_RESET_ONLY_DELETE 0x008u
#define NVRAM_NEVER_DELETE 0x010u
#define NVRAM_SYSTEM_READ_HIDDEN 0x020u
#define NVRAM_FULL_ACCESS 0x040u
#define NVRAM_INTERNAL_ONLY 0x080u
#define NVRAM_TESTING_ONLY 0x100u
#define NVRAM_RESTORE_MODIFY_ONLY 0x200u

/* Sets of operations, one bit per enum nvram_operation. */
#define NVRAM_OP_RD (1u << NVRAM_READ)
#define NVRAM_OP_RST ((1u << NVRAM_OBLITERATE) | (1u << NVRAM_RESET))
#define NVRAM_OP_DEL (1u << NVRAM_DELETE)
#define NVRAM_OP_MOD ((1u << NVRAM_WRITE) | NVRAM_OP_DEL)

struct nvram_permission {
    const char *name;
    uint32_t bits;
};

struct nvram_entitlement {
    uint8_t operations;
    uint8_t space;
    const char *name;
    const char *entitlement;
};

/* Ends with a NULL name, whose bits are those of every name not listed. */
extern const struct nvram_permission nvram_permissions[];
/* Ends with a NULL name. */
extern const struct nvram_entitlement nvram_entitlements[];
/* End with NULL. The second is the first and what an internal build adds. */
extern const char *const nvram_system_names[];
extern const char *const nvram_system_names_internal[];
extern const char *const nvram_protected_names[];

/* Names that begin with this are the kernel's alone. */
#define NVRAM_KERNEL_PREFIX "krn."

/* The entitlements that open NVRAM as a whole (IOKitKeys.h, IOKitKeysPrivate.h). */
#define NVRAM_ENTITLEMENT_READ "com.apple.private.iokit.nvram-read-access"
#define NVRAM_ENTITLEMENT_WRITE "com.apple.private.iokit.nvram-write-access"
#define NVRAM_ENTITLEMENT_SYSTEM "com.apple.private.iokit.system-nvram-allow"
#define NVRAM_ENTITLEMENT_SYSTEM_INTERNAL "com.apple.private.iokit.system-nvram-internal-allow"
#define NVRAM_ENTITLEMENT_SYSTEM_HIDDEN "com.apple.private.iokit.system-nvram-hidden-allow"

struct nvram_caller {
    int kernel;        /* the kernel's own task */
    int administrator; /* kIOClientPrivilegeAdministrator */
    int internal;      /* csr_check(CSR_ALLOW_APPLE_INTERNAL) == 0 */
    int restore;       /* the -restore boot argument */
    int unrestricted;  /* csr_check(CSR_ALLOW_UNRESTRICTED_NVRAM) == 0 */
    /* Whether the calling task holds an entitlement. */
    int (*entitled)(void *context, const char *entitlement);
    void *context;
    /* 1 when a partition for system variables exists; 0 on every machine
     * whose variables are the firmware's. */
    int system_active;
};

uint32_t nvram_permission_bits(const char *name);
int nvram_is_system_name(const char *name, int internal);
int nvram_is_protected_name(const char *name);

/* 1 when the caller may do `operation` to the variable. */
int nvram_permitted(enum nvram_operation operation, enum nvram_space space, const char *name,
                    const struct nvram_caller *caller);

#ifdef __cplusplus
}
#endif

#endif /* NVRAM_RULES_H */
