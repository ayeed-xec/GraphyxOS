/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The NVRAM access rules of ACPIPlatform (nvram_rules.c).
 *
 * First against xnu: the tables are read out of iokit/Kernel/IONVRAM.cpp and
 * its headers as an x86_64 build sees them, and every entry has to be in ours
 * and the other way round. Then the decision itself, for the callers there
 * are: the kernel, an administrator, any other program, and each entitlement.
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "efi_variables.h"
#include "nvram_rules.h"

static int passed, failed;

#define CHECK(condition, what)                                                                     \
    do {                                                                                           \
        if (condition) {                                                                           \
            passed++;                                                                              \
        }                                                                                          \
        else {                                                                                     \
            failed++;                                                                              \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, what);                                  \
        }                                                                                          \
    } while (0)

/* A source file without its comments and without what x86_64 does not build. */
static char *source(const char *directory, const char *file)
{
    char path[1024];
    FILE *f;
    long size;
    char *text, *out;
    size_t n = 0;
    int skipping = 0;

    snprintf(path, sizeof(path), "%s/%s", directory, file);
    f = fopen(path, "rb");
    if (!f || fseek(f, 0, SEEK_END) != 0 || (size = ftell(f)) < 0 || fseek(f, 0, SEEK_SET) != 0) {
        printf("nvram-rules: cannot read %s\n", path);
        exit(1);
    }
    text = malloc((size_t)size + 1);
    out = malloc((size_t)size + 1);
    if (!text || !out || fread(text, 1, (size_t)size, f) != (size_t)size)
        exit(1);
    text[size] = 0;
    fclose(f);

    for (char *line = text; *line != 0;) {
        char *end = strchr(line, '\n');
        size_t length = end ? (size_t)(end - line) + 1 : strlen(line);
        char *comment;

        if (strncmp(line, "#if !defined(__x86_64__)", 24) == 0) {
            skipping = 1;
        }
        else if (skipping && strncmp(line, "#endif", 6) == 0) {
            skipping = 0;
        }
        else if (!skipping) {
            memcpy(out + n, line, length);
            out[n + length] = 0;
            /* No string in these tables holds two slashes. */
            comment = strstr(out + n, "//");
            if (comment && comment < out + n + length) {
                *comment++ = '\n';
                length = (size_t)(comment - (out + n));
            }
            n += length;
        }
        line += length;
    }
    out[n] = 0;
    free(text);
    return out;
}

/* The text between the braces of `name[] = { ... };`. */
static char *table(const char *text, const char *name)
{
    const char *at = strstr(text, name);
    const char *open, *close;
    char *copy;

    if (!at || !(open = strchr(at, '{')) || !(close = strstr(open, "\n};"))) {
        printf("nvram-rules: xnu has no table %s\n", name);
        exit(1);
    }
    copy = calloc(1, (size_t)(close - open) + 1);
    memcpy(copy, open + 1, (size_t)(close - open) - 1);
    return copy;
}

/* The next entry of a table, its outer braces taken off; NULL at the end. */
static char *entry(char **cursor)
{
    char *open = strchr(*cursor, '{');
    int depth = 0;

    if (!open)
        return NULL;
    for (char *p = open; *p != 0; p++) {
        if (*p == '{')
            depth++;
        if (*p == '}' && --depth == 0) {
            *p = 0;
            *cursor = p + 1;
            return open + 1;
        }
    }
    return NULL;
}

/* The n-th string in quotes, copied; NULL when there are fewer. */
static char *quoted(const char *text, int n)
{
    for (;;) {
        const char *open = strchr(text, '"');
        const char *close = open ? strchr(open + 1, '"') : NULL;

        if (!close)
            return NULL;
        if (n-- == 0) {
            char *copy = calloc(1, (size_t)(close - open));
            memcpy(copy, open + 1, (size_t)(close - open) - 1);
            return copy;
        }
        text = close + 1;
    }
}

static const struct {
    const char *name;
    uint32_t bit;
} bit_names[] = {
    {"UserWrite", NVRAM_USER_WRITE},
    {"RootRequired", NVRAM_ROOT_REQUIRED},
    {"KernelOnly", NVRAM_KERNEL_ONLY},
    {"ResetNVRAMOnlyDelete", NVRAM_RESET_ONLY_DELETE},
    {"NeverAllowedToDelete", NVRAM_NEVER_DELETE},
    {"SystemReadHidden", NVRAM_SYSTEM_READ_HIDDEN},
    {"FullAccess", NVRAM_FULL_ACCESS},
    {"InternalOnly", NVRAM_INTERNAL_ONLY},
    {"TestingOnly", NVRAM_TESTING_ONLY},
    {"RestoreModifyOnly", NVRAM_RESTORE_MODIFY_ONLY},
};
#define BIT_NAMES (sizeof(bit_names) / sizeof(bit_names[0]))

static int word_at(const char *at, const char *word)
{
    size_t n = strlen(word);
    char after = at[n];

    return strncmp(at, word, n) == 0 &&
           !(after == '_' || (after >= 'a' && after <= 'z') || (after >= 'A' && after <= 'Z') ||
             (after >= '0' && after <= '9'));
}

static void permissions(const char *cpp)
{
    char *text = table(cpp, "gVariablePermissions[]");
    char *cursor = text, *one;
    unsigned index = 0;
    int same = 1, ended = 0;

    /* The bits stand in xnu's order: the union's field list names them. */
    const char *fields = strstr(cpp, "union VariablePermission {");
    for (unsigned i = 0; fields && i < BIT_NAMES; i++) {
        char want[64];

        snprintf(want, sizeof(want), "uint64_t %s", bit_names[i].name);
        fields = strstr(fields, want);
        if (fields && bit_names[i].bit != 1u << i)
            fields = NULL;
    }
    CHECK(fields != NULL, "the permission bits are xnu's, in its order");

    while ((one = entry(&cursor)) != NULL && !ended) {
        const struct nvram_permission *ours = &nvram_permissions[index];
        char *name = quoted(one, 0);
        uint32_t bits = 0;

        for (const char *at = strstr(one, "Bits."); at; at = strstr(at + 5, "Bits.")) {
            unsigned known = 0;

            for (unsigned i = 0; i < BIT_NAMES; i++) {
                if (word_at(at + 5, bit_names[i].name)) {
                    bits |= bit_names[i].bit;
                    known = 1;
                }
            }
            if (!known) {
                printf("FAIL a permission bit this test does not know: %.40s\n", at);
                same = 0;
            }
        }
        if (name == NULL) {
            ended = 1;
            if (ours->name != NULL || ours->bits != bits) {
                printf("FAIL entry %u: xnu's table ends with bits 0x%x\n", index, bits);
                same = 0;
            }
        }
        else if (ours->name == NULL || strcmp(ours->name, name) != 0 || ours->bits != bits) {
            printf("FAIL entry %u: xnu has %s with bits 0x%x\n", index, name, bits);
            same = 0;
            if (ours->name == NULL)
                ended = 1;
        }
        else {
            CHECK(nvram_permission_bits(name) == bits, "a listed name has its bits");
        }
        free(name);
        index++;
    }
    CHECK(same && ended && index > 10, "gVariablePermissions, entry for entry");
    CHECK(nvram_permission_bits("no-such-name") == NVRAM_FULL_ACCESS &&
              nvram_permission_bits("") == NVRAM_FULL_ACCESS,
          "a name that is not listed has full access");
    free(text);
}

static uint8_t operations_named(const char *text)
{
    static const struct {
        const char *name;
        uint32_t operations;
    } names[] = {
        {"OP_MOD_RST", NVRAM_OP_MOD | NVRAM_OP_RST},
        {"OP_MOD_RD", NVRAM_OP_MOD | NVRAM_OP_RD},
        {"OP_MOD", NVRAM_OP_MOD},
        {"OP_RST", NVRAM_OP_RST},
        {"OP_DEL", NVRAM_OP_DEL},
        {"OP_RD", NVRAM_OP_RD},
    };

    while (*text == ' ' || *text == '\t' || *text == '\n')
        text++;
    for (unsigned i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        if (word_at(text, names[i].name))
            return (uint8_t)names[i].operations;
    }
    return 0xff;
}

static void entitlements(const char *cpp)
{
    char *text = table(cpp, "gVariableEntitlements[]");
    char *cursor = text, *one;
    unsigned index = 0;
    int same = 1, ended = 0;

    while ((one = entry(&cursor)) != NULL && !ended) {
        const struct nvram_entitlement *ours = &nvram_entitlements[index];
        char *name = quoted(one, 0);
        char *entitlement = quoted(one, 1);
        int space = strstr(one, "&gAppleSystemVariableGuid") ? NVRAM_SYSTEM
                    : strstr(one, "&gAppleNVRAMGuid")        ? NVRAM_COMMON
                    : strstr(one, "&gAppleWifiGuid")         ? NVRAM_WIFI
                                                             : -1;

        if (name == NULL) {
            ended = 1;
            same &= ours->name == NULL;
        }
        else if (ours->name == NULL || entitlement == NULL || strcmp(ours->name, name) != 0 ||
                 strcmp(ours->entitlement, entitlement) != 0 || ours->space != space ||
                 ours->operations != operations_named(one)) {
            printf("FAIL entry %u: xnu has %s\n", index, one);
            same = 0;
            if (ours->name == NULL)
                ended = 1;
        }
        free(name);
        free(entitlement);
        index++;
    }
    CHECK(same && ended && index > 10, "gVariableEntitlements, entry for entry");
    free(text);
}

/* The strings of a #define that runs over lines ending in a backslash. */
static int define_is(const char *text, const char *define, const char *const *ours, unsigned skip)
{
    char key[128];
    const char *at, *end;
    char *body;
    int same = 1;
    unsigned n = 0;

    snprintf(key, sizeof(key), "#define %s ", define);
    at = strstr(text, key);
    if (!at)
        return 0;
    end = at;
    for (;;) {
        const char *newline = strchr(end, '\n');

        if (!newline) {
            end += strlen(end);
            break;
        }
        end = newline + 1;
        if (newline == at || newline[-1] != '\\')
            break;
    }
    body = calloc(1, (size_t)(end - at) + 1);
    memcpy(body, at, (size_t)(end - at));
    for (;; n++) {
        char *name = quoted(body, (int)n);

        if (!name)
            break;
        if (ours[skip + n] == NULL || strcmp(ours[skip + n], name) != 0) {
            printf("FAIL %s: xnu has %s at %u\n", define, name, n);
            same = 0;
            free(name);
            break;
        }
        free(name);
    }
    free(body);
    return same && n > 0 && ours[skip + n] == NULL;
}

static int define_string_is(const char *text, const char *define, const char *want)
{
    char key[128];
    const char *at;
    char *value;
    int same;

    snprintf(key, sizeof(key), "#define %s ", define);
    at = strstr(text, key);
    if (!at)
        return 0;
    value = quoted(at, 0);
    same = value && strcmp(value, want) == 0;
    free(value);
    return same;
}

static int guid_is(const char *cpp, const char *name, const struct efi_guid *ours)
{
    char key[128], text[37], xnu[37];
    const char *at;
    unsigned bytes[16];

    snprintf(key, sizeof(key), "UUID_DEFINE(%s,", name);
    at = strstr(cpp, key);
    if (!at)
        return 0;
    at += strlen(key);
    for (int i = 0; i < 16; i++) {
        char *end;

        at = strstr(at, "0x");
        if (!at)
            return 0;
        bytes[i] = (unsigned)strtoul(at, &end, 16);
        at = end;
    }
    snprintf(xnu, sizeof(xnu),
             "%02X%02X%02X%02X-%02X%02X-%02X%02X-%02X%02X-%02X%02X%02X%02X%02X%02X", bytes[0],
             bytes[1], bytes[2], bytes[3], bytes[4], bytes[5], bytes[6], bytes[7], bytes[8],
             bytes[9], bytes[10], bytes[11], bytes[12], bytes[13], bytes[14], bytes[15]);
    efi_guid_format(ours, text);
    return strcmp(text, xnu) == 0;
}

static void against_xnu(const char *iokit)
{
    char *cpp = source(iokit, "Kernel/IONVRAM.cpp");
    char *private_keys = source(iokit, "IOKit/IOKitKeysPrivate.h");
    char *keys = source(iokit, "IOKit/IOKitKeys.h");
    char *header = source(iokit, "IOKit/IONVRAM.h");
    const char *operations = strstr(header, "enum IONVRAMOperation {");
    static const char *const order[] = {
        "kIONVRAMOperationInit",   "kIONVRAMOperationRead",       "kIONVRAMOperationWrite",
        "kIONVRAMOperationDelete", "kIONVRAMOperationObliterate", "kIONVRAMOperationReset",
    };
    unsigned system_count = 0;

    permissions(cpp);
    entitlements(cpp);
    CHECK(define_is(private_keys, "IONVRAMSystemVariableList", nvram_system_names, 0),
          "the system variable list");
    while (nvram_system_names[system_count] != NULL)
        system_count++;
    CHECK(memcmp(nvram_system_names, nvram_system_names_internal,
                 system_count * sizeof(const char *)) == 0 &&
              define_is(cpp, "IONVRAMSystemVariableListInternal", nvram_system_names_internal,
                        system_count),
          "what an internal build adds to the list");
    CHECK(define_string_is(cpp, "KERNEL_ONLY_VAR_NAME_PREFIX", NVRAM_KERNEL_PREFIX),
          "the kernel's prefix");
    CHECK(define_string_is(keys, "kIONVRAMReadAccessKey", NVRAM_ENTITLEMENT_READ) &&
              define_string_is(keys, "kIONVRAMWriteAccessKey", NVRAM_ENTITLEMENT_WRITE) &&
              define_string_is(keys, "kIONVRAMSystemAllowKey", NVRAM_ENTITLEMENT_SYSTEM) &&
              define_string_is(private_keys, "kIONVRAMSystemInternalAllowKey",
                               NVRAM_ENTITLEMENT_SYSTEM_INTERNAL) &&
              define_string_is(private_keys, "kIONVRAMSystemHiddenAllowKey",
                               NVRAM_ENTITLEMENT_SYSTEM_HIDDEN),
          "the five entitlements for NVRAM as a whole");
    for (unsigned i = 0; operations && i < 6; i++) {
        operations = strstr(operations, order[i]);
        if (operations)
            operations += strlen(order[i]);
    }
    CHECK(operations != NULL && NVRAM_INIT == 0 && NVRAM_READ == 1 && NVRAM_WRITE == 2 &&
              NVRAM_DELETE == 3 && NVRAM_OBLITERATE == 4 && NVRAM_RESET == 5,
          "the operations in xnu's order");
    CHECK(guid_is(cpp, "gAppleNVRAMGuid", &efi_guid_apple_nvram) &&
              guid_is(cpp, "gAppleSystemVariableGuid", &efi_guid_apple_system) &&
              guid_is(cpp, "gAppleWifiGuid", &efi_guid_apple_wifi),
          "the three GUIDs");
    free(cpp);
    free(private_keys);
    free(keys);
    free(header);
}

/* The test's caller holds the entitlements of this list. */
static int holds(void *context, const char *entitlement)
{
    const char *const *list = context;

    for (; list && *list; list++) {
        if (strcmp(*list, entitlement) == 0)
            return 1;
    }
    return 0;
}

static struct nvram_caller caller(int kernel, int administrator, const char *const *entitlements)
{
    struct nvram_caller c;

    memset(&c, 0, sizeof(c));
    c.kernel = kernel;
    c.administrator = administrator;
    c.entitled = holds;
    c.context = (void *)(uintptr_t)entitlements;
    return c;
}

#define MAY(c, op, space, name) nvram_permitted(op, space, name, &(c))

static void decisions(void)
{
    static const char *const write_access[] = {NVRAM_ENTITLEMENT_WRITE, NULL};
    static const char *const read_access[] = {NVRAM_ENTITLEMENT_READ, NULL};
    static const char *const system_allow[] = {NVRAM_ENTITLEMENT_SYSTEM, NULL};
    static const char *const system_internal[] = {NVRAM_ENTITLEMENT_SYSTEM_INTERNAL, NULL};
    static const char *const hidden[] = {NVRAM_ENTITLEMENT_SYSTEM_HIDDEN, NULL};
    static const char *const fmm[] = {"com.apple.private.security.nvram.fmm", NULL};
    static const char *const wifi[] = {"com.apple.private.security.nvram.wifi-psks", NULL};
    static const char *const ent_rst[] = {"com.apple.private.iokit.testEntRst", NULL};
    static const char *const ent_del[] = {"com.apple.private.iokit.testEntDel", NULL};
    static const char *const bluetooth[] = {"com.apple.private.iokit.nvram-bluetooth", NULL};
    struct nvram_caller kernel = caller(1, 0, NULL);
    struct nvram_caller root = caller(0, 1, NULL);
    struct nvram_caller user = caller(0, 0, NULL);
    struct nvram_caller c;

    /* A name without an entry. */
    CHECK(MAY(user, NVRAM_READ, NVRAM_COMMON, "some-name"), "anyone reads a plain variable");
    CHECK(!MAY(user, NVRAM_WRITE, NVRAM_COMMON, "some-name") &&
              !MAY(user, NVRAM_DELETE, NVRAM_COMMON, "some-name") &&
              !MAY(user, NVRAM_RESET, NVRAM_COMMON, "some-name") &&
              !MAY(user, NVRAM_OBLITERATE, NVRAM_COMMON, "some-name"),
          "a program that is no administrator changes nothing");
    CHECK(MAY(root, NVRAM_WRITE, NVRAM_COMMON, "some-name") &&
              MAY(root, NVRAM_DELETE, NVRAM_COMMON, "some-name") &&
              MAY(root, NVRAM_RESET, NVRAM_COMMON, "some-name") &&
              MAY(root, NVRAM_OBLITERATE, NVRAM_COMMON, "some-name"),
          "an administrator writes and deletes");
    c = caller(0, 0, write_access);
    CHECK(MAY(c, NVRAM_WRITE, NVRAM_COMMON, "some-name") &&
              MAY(c, NVRAM_DELETE, NVRAM_COMMON, "some-name"),
          "the write entitlement stands for the administrator");
    CHECK(!MAY(kernel, NVRAM_INIT, NVRAM_COMMON, "some-name"), "init is nobody's operation");
    CHECK(MAY(root, NVRAM_WRITE, NVRAM_FOREIGN, "BootOrder") &&
              MAY(user, NVRAM_READ, NVRAM_FOREIGN, "BootOrder") &&
              !MAY(user, NVRAM_WRITE, NVRAM_FOREIGN, "BootOrder"),
          "another vendor's variable goes by the same rules");

    /* Root required: hidden from others. */
    CHECK(!MAY(user, NVRAM_READ, NVRAM_COMMON, "security-password") &&
              !MAY(user, NVRAM_READ, NVRAM_COMMON, "aapl,pci") &&
              MAY(root, NVRAM_READ, NVRAM_COMMON, "security-password") &&
              MAY(kernel, NVRAM_READ, NVRAM_COMMON, "security-password"),
          "a root-required name is read by an administrator only");
    c = caller(0, 0, read_access);
    CHECK(MAY(c, NVRAM_READ, NVRAM_COMMON, "security-password") &&
              !MAY(c, NVRAM_WRITE, NVRAM_COMMON, "security-password"),
          "the read entitlement reads it and writes nothing");

    /* Kernel only. */
    CHECK(!MAY(root, NVRAM_READ, NVRAM_COMMON, "krn.anything") &&
              !MAY(root, NVRAM_WRITE, NVRAM_COMMON, "krn.anything") &&
              !MAY(root, NVRAM_DELETE, NVRAM_COMMON, "krn.") &&
              !MAY(root, NVRAM_RESET, NVRAM_COMMON, "krn.anything") &&
              MAY(kernel, NVRAM_READ, NVRAM_COMMON, "krn.anything") &&
              MAY(kernel, NVRAM_WRITE, NVRAM_COMMON, "krn.anything") &&
              MAY(kernel, NVRAM_DELETE, NVRAM_COMMON, "krn.anything"),
          "the kernel's prefix is the kernel's");
    CHECK(MAY(root, NVRAM_WRITE, NVRAM_COMMON, "krn") &&
              MAY(root, NVRAM_WRITE, NVRAM_COMMON, "Krn.x"),
          "the prefix is four characters, in that case");
    c = caller(0, 1, write_access);
    CHECK(!MAY(c, NVRAM_READ, NVRAM_COMMON, "com.apple.System.fp-state") &&
              !MAY(c, NVRAM_WRITE, NVRAM_COMMON, "testKernelOnly") &&
              MAY(kernel, NVRAM_WRITE, NVRAM_COMMON, "com.apple.System.fp-state"),
          "a kernel-only name is closed to every program");

    /* User write. */
    CHECK(MAY(user, NVRAM_WRITE, NVRAM_COMMON, "boot-image") &&
              MAY(user, NVRAM_DELETE, NVRAM_COMMON, "boot-image") &&
              MAY(user, NVRAM_RESET, NVRAM_COMMON, "testUserWrite"),
          "boot-image is written by any program");
    CHECK(!MAY(user, NVRAM_READ, NVRAM_COMMON, "boot-image") &&
              MAY(root, NVRAM_READ, NVRAM_COMMON, "boot-image"),
          "only a name without an entry is read by everyone");

    /* Deleting. */
    CHECK(!MAY(root, NVRAM_DELETE, NVRAM_COMMON, "fm-activation-locked") &&
              !MAY(root, NVRAM_RESET, NVRAM_COMMON, "fm-activation-locked") &&
              !MAY(root, NVRAM_OBLITERATE, NVRAM_COMMON, "battery-health") &&
              !MAY(kernel, NVRAM_DELETE, NVRAM_COMMON, "testNeverDel") &&
              MAY(root, NVRAM_WRITE, NVRAM_COMMON, "fm-activation-locked"),
          "a never-delete name is written, and deleted by nobody");
    CHECK(!MAY(root, NVRAM_DELETE, NVRAM_COMMON, "policy-nonce-digests") &&
              !MAY(root, NVRAM_OBLITERATE, NVRAM_COMMON, "policy-nonce-digests") &&
              !MAY(kernel, NVRAM_DELETE, NVRAM_COMMON, "testResetOnlyDel") &&
              MAY(root, NVRAM_RESET, NVRAM_COMMON, "policy-nonce-digests") &&
              !MAY(user, NVRAM_RESET, NVRAM_COMMON, "policy-nonce-digests"),
          "a reset-only name goes with a reset and nothing else");

    /* Restore and internal. */
    c = root;
    CHECK(!MAY(c, NVRAM_WRITE, NVRAM_COMMON, "enable-ephdm") &&
              !MAY(kernel, NVRAM_DELETE, NVRAM_COMMON, "enable-ephdm") &&
              MAY(c, NVRAM_READ, NVRAM_COMMON, "enable-ephdm"),
          "enable-ephdm is not changed outside a restore");
    c.restore = 1;
    CHECK(MAY(c, NVRAM_WRITE, NVRAM_COMMON, "enable-ephdm") &&
              MAY(root, NVRAM_READ, NVRAM_COMMON, "enable-ephdm"),
          "and is during one");
    c = root;
    CHECK(!MAY(c, NVRAM_READ, NVRAM_COMMON, "reclaim-int") &&
              !MAY(c, NVRAM_WRITE, NVRAM_COMMON, "reclaim-int"),
          "an internal-only name does not exist on a customer's machine");
    c.internal = 1;
    CHECK(MAY(c, NVRAM_READ, NVRAM_COMMON, "reclaim-int") &&
              MAY(c, NVRAM_WRITE, NVRAM_COMMON, "reclaim-int"),
          "and does on an internal one");

    /* A variable's own entitlement. */
    CHECK(!MAY(root, NVRAM_READ, NVRAM_COMMON, "fmm-computer-name") &&
              !MAY(root, NVRAM_WRITE, NVRAM_COMMON, "fmm-computer-name") &&
              !MAY(root, NVRAM_DELETE, NVRAM_COMMON, "fmm-computer-name") &&
              !MAY(kernel, NVRAM_READ, NVRAM_COMMON, "fmm-computer-name"),
          "an entitled variable is closed without the entitlement, to root and kernel too");
    c = caller(0, 0, fmm);
    CHECK(MAY(c, NVRAM_READ, NVRAM_COMMON, "fmm-computer-name") &&
              MAY(c, NVRAM_WRITE, NVRAM_COMMON, "fmm-computer-name") &&
              MAY(c, NVRAM_DELETE, NVRAM_SYSTEM, "fmm-computer-name") &&
              !MAY(c, NVRAM_WRITE, NVRAM_COMMON, "some-name"),
          "and open with it, for that variable only");
    CHECK(MAY(root, NVRAM_RESET, NVRAM_COMMON, "fmm-computer-name"),
          "an operation the entry does not name goes by the plain rules");
    CHECK(!MAY(root, NVRAM_READ, NVRAM_WIFI, "current-network") &&
              MAY(root, NVRAM_READ, NVRAM_COMMON, "current-network") &&
              MAY(root, NVRAM_READ, NVRAM_FOREIGN, "current-network") &&
              MAY(root, NVRAM_WRITE, NVRAM_WIFI, "current-network"),
          "the entry is for its GUID and its operations");
    /* No system partition: the system GUID is the common one for the lookup. */
    c = caller(0, 1, system_allow);
    CHECK(!MAY(c, NVRAM_RESET, NVRAM_SYSTEM, "testEntRst") &&
              MAY(c, NVRAM_RESET, NVRAM_SYSTEM, "testEntRstSys") &&
              MAY(root, NVRAM_READ, NVRAM_SYSTEM, "current-network"),
          "without a system partition a system variable is looked up as a common one");
    c = caller(0, 0, wifi);
    CHECK(MAY(c, NVRAM_READ, NVRAM_WIFI, "preferred-networks") &&
              !MAY(c, NVRAM_WRITE, NVRAM_WIFI, "preferred-networks"),
          "a read entitlement does not write");
    c = caller(0, 0, ent_rst);
    CHECK(MAY(c, NVRAM_RESET, NVRAM_COMMON, "testEntRst") &&
              MAY(c, NVRAM_OBLITERATE, NVRAM_COMMON, "testEntRst") &&
              !MAY(c, NVRAM_DELETE, NVRAM_COMMON, "testEntRst"),
          "reset and obliterate by entitlement");
    c = caller(0, 0, ent_del);
    CHECK(MAY(c, NVRAM_DELETE, NVRAM_COMMON, "testEntDel") &&
              !MAY(c, NVRAM_WRITE, NVRAM_COMMON, "testEntDel") &&
              !MAY(c, NVRAM_RESET, NVRAM_COMMON, "testEntDel"),
          "delete by entitlement");
    c = caller(0, 1, system_allow);
    c.system_active = 1;
    CHECK(MAY(c, NVRAM_RESET, NVRAM_SYSTEM, "testEntRst") &&
              !MAY(c, NVRAM_RESET, NVRAM_SYSTEM, "testEntRstSys") &&
              !MAY(c, NVRAM_READ, NVRAM_SYSTEM, "current-network"),
          "with a system partition the lookup keeps the system GUID");

    /* System variables. */
    CHECK(MAY(root, NVRAM_WRITE, NVRAM_SYSTEM, "auto-boot") &&
              MAY(root, NVRAM_DELETE, NVRAM_SYSTEM, "StartupMute"),
          "a listed system variable is written by an administrator");
    CHECK(!MAY(root, NVRAM_WRITE, NVRAM_SYSTEM, "some-name") &&
              !MAY(root, NVRAM_DELETE, NVRAM_SYSTEM, "some-name") &&
              !MAY(root, NVRAM_RESET, NVRAM_SYSTEM, "some-name") &&
              MAY(root, NVRAM_READ, NVRAM_SYSTEM, "some-name") &&
              MAY(kernel, NVRAM_WRITE, NVRAM_SYSTEM, "some-name"),
          "any other system variable needs the system entitlement");
    c = caller(0, 1, system_allow);
    CHECK(MAY(c, NVRAM_WRITE, NVRAM_SYSTEM, "some-name"), "which opens it");
    c = caller(0, 0, system_allow);
    CHECK(!MAY(c, NVRAM_WRITE, NVRAM_SYSTEM, "some-name"), "to a caller who may write at all");
    c = caller(0, 1, system_internal);
    CHECK(!MAY(c, NVRAM_WRITE, NVRAM_SYSTEM, "some-name") &&
              !MAY(c, NVRAM_WRITE, NVRAM_SYSTEM, "force-lock-bits"),
          "the internal entitlement counts on an internal build only");
    c.internal = 1;
    CHECK(MAY(c, NVRAM_WRITE, NVRAM_SYSTEM, "some-name"), "where it does");
    c = root;
    c.internal = 1;
    CHECK(MAY(c, NVRAM_WRITE, NVRAM_SYSTEM, "force-lock-bits") &&
              !MAY(c, NVRAM_WRITE, NVRAM_SYSTEM, "some-name"),
          "and where the list is longer");
    c = caller(0, 1, bluetooth);
    CHECK(!MAY(c, NVRAM_WRITE, NVRAM_SYSTEM, "BluetoothInfo") &&
              MAY(c, NVRAM_WRITE, NVRAM_COMMON, "bluetoothExternalDongleFailed") &&
              !MAY(root, NVRAM_WRITE, NVRAM_COMMON, "bluetoothExternalDongleFailed"),
          "an entry for the system GUID is not found without a system partition");
    c.system_active = 1;
    CHECK(MAY(c, NVRAM_WRITE, NVRAM_SYSTEM, "BluetoothInfo") &&
              !MAY(root, NVRAM_WRITE, NVRAM_SYSTEM, "BluetoothInfo"),
          "with one, a system variable's own entitlement writes it");
    CHECK(!MAY(root, NVRAM_READ, NVRAM_SYSTEM, "recoveryos-passcode-blob") &&
              !MAY(kernel, NVRAM_READ, NVRAM_SYSTEM, "system-passcode-lock-blob") &&
              MAY(root, NVRAM_READ, NVRAM_COMMON, "recoveryos-passcode-blob"),
          "a hidden system variable is read by nobody without the entitlement");
    c = caller(0, 0, hidden);
    CHECK(MAY(c, NVRAM_READ, NVRAM_SYSTEM, "recoveryos-passcode-blob"), "and with it by anyone");

    /* The integrity configuration and the kernel's command line. */
    for (const char *const *name = nvram_protected_names; *name != NULL; name++) {
        c = root;
        CHECK(!MAY(c, NVRAM_WRITE, NVRAM_COMMON, *name) &&
                  !MAY(c, NVRAM_DELETE, NVRAM_COMMON, *name) &&
                  !MAY(c, NVRAM_RESET, NVRAM_COMMON, *name) &&
                  !MAY(c, NVRAM_OBLITERATE, NVRAM_SYSTEM, *name) &&
                  MAY(c, NVRAM_READ, NVRAM_COMMON, *name) &&
                  MAY(user, NVRAM_READ, NVRAM_COMMON, *name),
              "a protected name is read, and changed by no program");
        c = caller(0, 1, write_access);
        CHECK(!MAY(c, NVRAM_WRITE, NVRAM_COMMON, *name), "whatever it is entitled to");
        CHECK(MAY(kernel, NVRAM_WRITE, NVRAM_COMMON, *name) &&
                  MAY(kernel, NVRAM_DELETE, NVRAM_COMMON, *name),
              "the kernel changes it");
        c = root;
        c.unrestricted = 1;
        CHECK(MAY(c, NVRAM_WRITE, NVRAM_COMMON, *name) &&
                  MAY(c, NVRAM_DELETE, NVRAM_COMMON, *name) &&
                  MAY(c, NVRAM_RESET, NVRAM_COMMON, *name),
              "and an administrator where the configuration allows it");
        c = user;
        c.unrestricted = 1;
        CHECK(!MAY(c, NVRAM_WRITE, NVRAM_COMMON, *name), "which still takes an administrator");
    }
    CHECK(nvram_is_protected_name("boot-args") && nvram_is_protected_name("csr-active-config") &&
              !nvram_is_protected_name("boot-arg") && !nvram_is_protected_name("boot-args2") &&
              !nvram_is_protected_name(""),
          "protected names are whole names");

    /* A caller about whom nothing can be asked. */
    c = caller(0, 1, NULL);
    c.entitled = NULL;
    CHECK(MAY(c, NVRAM_WRITE, NVRAM_COMMON, "some-name") &&
              !MAY(c, NVRAM_READ, NVRAM_COMMON, "fmm-computer-name"),
          "without a way to ask, no entitlement is held");
}

int main(int argc, char **argv)
{
    if (argc != 2) {
        printf("usage: check <xnu's iokit directory>\n");
        return 2;
    }
    against_xnu(argv[1]);
    decisions();
    printf("nvram-rules: %d passed\n", passed);
    printf("nvram-rules: %d failed\n", failed);
    return failed != 0;
}
