/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Host checks for the firmware variable code of EFINVRAM. The firmware here
 * is a small store that follows UEFI 2.10 section 8.2, with switches that make
 * it break the specification one way at a time. Expected values come from the
 * specification (status codes, attribute rules, the byte order of a GUID) and
 * from the text forms the I/O Kit documents for NVRAM values.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "efi_variables.h"

static int checks;
static int failures;

static void check(int ok, const char *name)
{
    checks++;
    if (!ok) {
        failures++;
        printf("FAIL %s\n", name);
    }
}

/* ---- a firmware ---- */

struct variable {
    uint16_t name[600];
    struct efi_guid guid;
    uint32_t attributes;
    uint8_t data[256];
    uint64_t size;
    int used;
};

enum lie {
    HONEST = 0,
    NEXT_NO_TERMINATOR, /* fills the whole name buffer and never ends it */
    NEXT_REPEATS,       /* returns the first name again and again */
    NEXT_EMPTY_NAME,    /* success with an empty name */
    NEXT_ENDLESS,       /* a new name every time, for ever */
    NEXT_DEVICE_ERROR,  /* fails on the third call */
    GET_SIZE_ABOVE_BUFFER /* success, with a size larger than the buffer */,
    GET_SMALL_BUT_FITS, /* "buffer too small" with a size that fits */
    GET_HUGE_SIZE,      /* "buffer too small" asking for 2^64 - 1 */
};

struct firmware {
    struct variable vars[8];
    enum lie lie;
    unsigned next_calls;
    unsigned set_calls;
    uint32_t last_set_attributes;
    uint64_t last_set_size;
};

static size_t units_of(const uint16_t *name)
{
    size_t n = 0;
    while (name[n] != 0)
        n++;
    return n;
}

static int same_name(const uint16_t *a, const uint16_t *b)
{
    size_t n = units_of(a);
    return n == units_of(b) && memcmp(a, b, n * 2) == 0;
}

static struct variable *find(struct firmware *fw, const uint16_t *name, const struct efi_guid *guid)
{
    for (int i = 0; i < 8; i++)
        if (fw->vars[i].used && same_name(fw->vars[i].name, name) &&
            memcmp(&fw->vars[i].guid, guid, 16) == 0)
            return &fw->vars[i];
    return NULL;
}

static uint64_t fw_get(void *context, const uint16_t *name, const struct efi_guid *guid,
                       uint32_t *attributes, uint64_t *size, void *data)
{
    struct firmware *fw = context;
    struct variable *v = find(fw, name, guid);

    if (!v)
        return EFI_VAR_NOT_FOUND;
    if (attributes)
        *attributes = v->attributes;
    if (fw->lie == GET_HUGE_SIZE) {
        *size = ~0ull;
        return EFI_VAR_BUFFER_TOO_SMALL;
    }
    if (fw->lie == GET_SMALL_BUT_FITS && *size != 0) {
        *size = 1;
        return EFI_VAR_BUFFER_TOO_SMALL;
    }
    if (*size < v->size) {
        *size = v->size;
        return EFI_VAR_BUFFER_TOO_SMALL;
    }
    memcpy(data, v->data, v->size);
    *size = fw->lie == GET_SIZE_ABOVE_BUFFER ? *size + 100 : v->size;
    return EFI_VAR_SUCCESS;
}

static uint64_t fw_next(void *context, uint64_t *name_size, uint16_t *name, struct efi_guid *guid)
{
    struct firmware *fw = context;
    int at = -1;

    fw->next_calls++;
    if (fw->lie == NEXT_DEVICE_ERROR && fw->next_calls == 3)
        return EFI_VAR_DEVICE_ERROR;
    if (fw->lie == NEXT_NO_TERMINATOR) {
        for (uint64_t i = 0; i < *name_size / 2; i++)
            name[i] = 'A';
        return EFI_VAR_SUCCESS;
    }
    if (fw->lie == NEXT_EMPTY_NAME) {
        name[0] = 0;
        return EFI_VAR_SUCCESS;
    }
    if (fw->lie == NEXT_ENDLESS) {
        unsigned n = fw->next_calls;
        int i = 0;
        do {
            name[i++] = (uint16_t)('a' + n % 26);
            n /= 26;
        } while (n != 0);
        name[i] = 0;
        return EFI_VAR_SUCCESS;
    }
    if (name[0] != 0 && fw->lie != NEXT_REPEATS) {
        for (int i = 0; i < 8; i++)
            if (fw->vars[i].used && same_name(fw->vars[i].name, name) &&
                memcmp(&fw->vars[i].guid, guid, 16) == 0)
                at = i;
        if (at < 0)
            return EFI_VAR_INVALID_PARAMETER;
    }
    for (int i = at + 1; i < 8; i++) {
        if (!fw->vars[i].used)
            continue;
        uint64_t need = (units_of(fw->vars[i].name) + 1) * 2;
        if (*name_size < need) {
            *name_size = need;
            return EFI_VAR_BUFFER_TOO_SMALL;
        }
        memcpy(name, fw->vars[i].name, need);
        *guid = fw->vars[i].guid;
        return EFI_VAR_SUCCESS;
    }
    return EFI_VAR_NOT_FOUND;
}

static uint64_t fw_set(void *context, const uint16_t *name, const struct efi_guid *guid,
                       uint32_t attributes, uint64_t size, const void *data)
{
    struct firmware *fw = context;
    struct variable *v = find(fw, name, guid);

    fw->set_calls++;
    fw->last_set_attributes = attributes;
    fw->last_set_size = size;
    if (size == 0) {
        if (!v)
            return EFI_VAR_NOT_FOUND;
        v->used = 0;
        return EFI_VAR_SUCCESS;
    }
    /* UEFI 2.10, 8.2.3: a write with other attributes than the variable has. */
    if (v && v->attributes != attributes)
        return EFI_VAR_INVALID_PARAMETER;
    if (size > sizeof(v->data))
        return EFI_VAR_OUT_OF_RESOURCES;
    if (!v) {
        for (int i = 0; i < 8 && !v; i++)
            if (!fw->vars[i].used)
                v = &fw->vars[i];
        if (!v)
            return EFI_VAR_OUT_OF_RESOURCES;
        memset(v, 0, sizeof(*v));
        memcpy(v->name, name, (units_of(name) + 1) * 2);
        v->guid = *guid;
        v->attributes = attributes;
        v->used = 1;
    }
    memcpy(v->data, data, size);
    v->size = size;
    return EFI_VAR_SUCCESS;
}

static void ascii_name(uint16_t *out, const char *text)
{
    size_t i = 0;
    for (; text[i] != 0; i++)
        out[i] = (uint16_t)text[i];
    out[i] = 0;
}

static void add(struct firmware *fw, int slot, const char *name, const struct efi_guid *guid,
                uint32_t attributes, const char *value)
{
    struct variable *v = &fw->vars[slot];
    memset(v, 0, sizeof(*v));
    ascii_name(v->name, name);
    v->guid = *guid;
    v->attributes = attributes;
    v->size = strlen(value);
    memcpy(v->data, value, v->size);
    v->used = 1;
}

static struct efi_variable_services services(struct firmware *fw)
{
    struct efi_variable_services s = {fw, fw_get, fw_next, fw_set};
    return s;
}

/* ---- the checks ---- */

/* EFI_GLOBAL_VARIABLE, 8BE4DF61-93CA-11D2-AA0D-00E098032B8C, as UEFI 2.10
 * section 3.3 writes its initializer. */
static const struct efi_guid global_guid = {
    {0x61, 0xDF, 0xE4, 0x8B, 0xCA, 0x93, 0xD2, 0x11, 0xAA, 0x0D, 0x00, 0xE0, 0x98, 0x03, 0x2B,
     0x8C},
};

static void wr64(uint8_t *p, uint64_t v)
{
    for (int i = 0; i < 8; i++)
        p[i] = (uint8_t)(v >> (8 * i));
}

static void tables(void)
{
    /* UEFI 2.10, 4.5: EFI_RUNTIME_SERVICES for revision 2.10 is 136 bytes. */
    uint8_t table[136];
    uint64_t get = 0, next = 0, set = 0;

    memset(table, 0, sizeof(table));
    memcpy(table, "RUNTSERV", 8);
    table[12] = 136;
    for (int i = 0; i < 14; i++)
        wr64(table + 24 + 8 * i, 0xffffff8000100000ull + (uint64_t)i * 0x100);
    check(efi_runtime_variable_entries(table, &get, &next, &set) == 0 &&
              get == 0xffffff8000100600ull && next == 0xffffff8000100700ull &&
              set == 0xffffff8000100800ull,
          "table: GetVariable, GetNextVariableName and SetVariable are entries 6, 7 and 8");
    table[12] = 96;
    check(efi_runtime_variable_entries(table, &get, &next, &set) == 0,
          "table: a header that ends right after SetVariable");
    table[12] = 95;
    check(efi_runtime_variable_entries(table, &get, &next, &set) == -1,
          "table: a header that ends inside SetVariable");
    table[12] = 136;
    table[0] = 'B';
    check(efi_runtime_variable_entries(table, &get, &next, &set) == -1,
          "table: the boot services signature");
    table[0] = 'R';
    wr64(table + 80, 0);
    get = 1;
    check(efi_runtime_variable_entries(table, &get, &next, &set) == -1 && get == 1,
          "table: a null entry, and nothing written");
}

static void guids(void)
{
    struct efi_guid g;
    char text[37];

    check(efi_guid_parse("8BE4DF61-93CA-11D2-AA0D-00E098032B8C", 36, &g) == 0 &&
              memcmp(&g, &global_guid, 16) == 0,
          "guid: the global GUID parses to the bytes of its initializer");
    check(efi_guid_parse("8be4df61-93ca-11d2-aa0d-00e098032b8c", 36, &g) == 0 &&
              memcmp(&g, &global_guid, 16) == 0,
          "guid: lower case");
    efi_guid_format(&global_guid, text);
    check(strcmp(text, "8BE4DF61-93CA-11D2-AA0D-00E098032B8C") == 0, "guid: format, upper case");
    efi_guid_format(&efi_guid_apple_nvram, text);
    check(strcmp(text, "7C436110-AB2A-4BBB-A880-FE41995C9F82") == 0, "guid: Apple's NVRAM GUID");
    check(efi_guid_parse("8BE4DF61-93CA-11D2-AA0D-00E098032B8", 35, &g) != 0, "guid: too short");
    check(efi_guid_parse("8BE4DF61-93CA-11D2-AA0D-00E098032B8C0", 37, &g) != 0, "guid: too long");
    check(efi_guid_parse("8BE4DF61093CA-11D2-AA0D-00E098032B8C", 36, &g) != 0,
          "guid: a digit where a dash belongs");
    check(efi_guid_parse("8BE4DF61-93CA-11D2-AA0D-00E098032BXC", 36, &g) != 0,
          "guid: a letter that is not hexadecimal");
    check(efi_guid_parse("8BE4DF6--93CA-11D2-AA0D-00E098032B8C", 36, &g) != 0,
          "guid: a dash inside a field");
    check(efi_guid_equal(&global_guid, &global_guid) &&
              !efi_guid_equal(&global_guid, &efi_guid_apple_nvram),
          "guid: equal");
}

static void keys(void)
{
    struct efi_guid g;
    const char *name = NULL;
    char longest[EFI_VAR_NAME_UTF8 + 8];

    check(efi_nvram_key("boot-args", &g, &name) == 0 && strcmp(name, "boot-args") == 0 &&
              efi_guid_equal(&g, &efi_guid_apple_nvram),
          "key: a plain name is Apple's GUID");
    check(efi_nvram_key("8BE4DF61-93CA-11D2-AA0D-00E098032B8C:BootOrder", &g, &name) == 1 &&
              strcmp(name, "BootOrder") == 0 && efi_guid_equal(&g, &global_guid),
          "key: GUID:name");
    check(efi_nvram_key("8BE4DF61-93CA-11D2-AA0D-00E098032B8C:", &g, &name) == -1,
          "key: a GUID and no name");
    check(efi_nvram_key("", &g, &name) == -1, "key: empty");
    check(efi_nvram_key("8BE4DF61-93CA-11D2-AA0D-00E098032B8C", &g, &name) == 0 &&
              efi_guid_equal(&g, &efi_guid_apple_nvram),
          "key: a GUID alone is a name");
    check(efi_nvram_key("ZZE4DF61-93CA-11D2-AA0D-00E098032B8C:x", &g, &name) == 0 &&
              strcmp(name, "ZZE4DF61-93CA-11D2-AA0D-00E098032B8C:x") == 0,
          "key: what is not a GUID before the colon is part of the name");
    check(efi_nvram_key("a:b", &g, &name) == 0 && strcmp(name, "a:b") == 0,
          "key: a colon in a plain name");
    memset(longest, 'n', sizeof(longest) - 1);
    longest[sizeof(longest) - 1] = 0;
    check(efi_nvram_key(longest, &g, &name) == -1, "key: a name longer than the limit");
    longest[EFI_VAR_NAME_UTF8 - 1] = 0;
    check(efi_nvram_key(longest, &g, &name) == 0, "key: a name of exactly the limit");
}

static void names(void)
{
    uint16_t units[EFI_VAR_NAME_UNITS + 4];
    char text[EFI_VAR_NAME_UTF8 + 4];
    char big[400];
    const uint16_t boot[] = {'B', 'o', 'o', 't', 0};
    const uint16_t open[] = {'a', 'b', 'c', 'd'};
    const uint16_t empty[] = {0};
    const uint16_t pair[] = {0xD83D, 0xDE00, 0};
    const uint16_t wide[] = {0x00E9, 0x20AC, 'x', 0};

    check(efi_name_from_utf8("Boot", units, EFI_VAR_NAME_UNITS) == 5 &&
              memcmp(units, boot, sizeof(boot)) == 0,
          "name: ASCII to UCS-2");
    check(efi_name_from_utf8("\xC3\xA9\xE2\x82\xACx", units, EFI_VAR_NAME_UNITS) == 4 &&
              memcmp(units, wide, sizeof(wide)) == 0,
          "name: two- and three-byte characters");
    check(efi_name_from_utf8("", units, EFI_VAR_NAME_UNITS) == -1, "name: empty");
    check(efi_name_from_utf8("\xF0\x9F\x98\x80", units, EFI_VAR_NAME_UNITS) == -1,
          "name: a character outside the basic plane");
    check(efi_name_from_utf8("\xC0\xAF", units, EFI_VAR_NAME_UNITS) == -1,
          "name: an overlong two-byte form");
    check(efi_name_from_utf8("\xE0\x80\xAF", units, EFI_VAR_NAME_UNITS) == -1,
          "name: an overlong three-byte form");
    check(efi_name_from_utf8("\xED\xA0\x80", units, EFI_VAR_NAME_UNITS) == -1,
          "name: a surrogate in UTF-8");
    check(efi_name_from_utf8("a\x80", units, EFI_VAR_NAME_UNITS) == -1,
          "name: a continuation byte alone");
    check(efi_name_from_utf8("a\xC3", units, EFI_VAR_NAME_UNITS) == -1,
          "name: a sequence cut by the end");
    check(efi_name_from_utf8("a\xE2\x82", units, EFI_VAR_NAME_UNITS) == -1,
          "name: a three-byte sequence cut by the end");
    check(efi_name_from_utf8("abcd", units, 4) == -1, "name: no room for the terminator");
    check(efi_name_from_utf8("abcd", units, 5) == 5, "name: exactly fits");
    memset(big, 'k', sizeof(big) - 1);
    big[sizeof(big) - 1] = 0;
    check(efi_name_from_utf8(big, units, EFI_VAR_NAME_UNITS) == -1, "name: longer than the buffer");

    check(efi_name_to_utf8(boot, 5, text, sizeof(text)) == 4 && strcmp(text, "Boot") == 0,
          "name: UCS-2 to UTF-8");
    check(efi_name_to_utf8(wide, 4, text, sizeof(text)) == 6 &&
              strcmp(text, "\xC3\xA9\xE2\x82\xACx") == 0,
          "name: wide characters back");
    check(efi_name_to_utf8(open, 4, text, sizeof(text)) == -1, "name: no terminator in the units");
    check(efi_name_to_utf8(empty, 1, text, sizeof(text)) == -1, "name: empty from the firmware");
    check(efi_name_to_utf8(pair, 3, text, sizeof(text)) == -1, "name: a surrogate pair");
    check(efi_name_to_utf8(boot, 5, text, 4) == -1, "name: the text does not fit");
    check(efi_name_to_utf8(boot, 5, text, 5) == 4, "name: the text exactly fits");
    check(efi_name_to_utf8(wide, 4, text, 6) == -1, "name: wide text does not fit");
}

static void reads(void)
{
    struct firmware *fw = calloc(1, sizeof(*fw));
    struct efi_variable_services s = services(fw);
    uint16_t name[32];
    uint8_t data[64];
    uint64_t size = 0;
    uint32_t attributes = 0;

    add(fw, 0, "boot-args", &efi_guid_apple_nvram, EFI_VAR_NVRAM_ATTRIBUTES, "-v debug=0x14e");
    ascii_name(name, "boot-args");
    check(efi_variable_read(&s, name, &efi_guid_apple_nvram, data, sizeof(data), &size,
                            &attributes) == EFI_VAR_SUCCESS &&
              size == 14 && memcmp(data, "-v debug=0x14e", 14) == 0 &&
              attributes == EFI_VAR_NVRAM_ATTRIBUTES,
          "read: a variable");
    check(efi_variable_read(&s, name, &efi_guid_apple_nvram, data, 4, &size, NULL) ==
                  EFI_VAR_BUFFER_TOO_SMALL &&
              size == 14,
          "read: too small says how much");
    check(efi_variable_read(&s, name, &global_guid, data, sizeof(data), &size, NULL) ==
              EFI_VAR_NOT_FOUND,
          "read: the same name under another GUID");
    fw->lie = GET_SIZE_ABOVE_BUFFER;
    size = 7;
    check(efi_variable_read(&s, name, &efi_guid_apple_nvram, data, sizeof(data), &size, NULL) ==
                  EFI_VAR_DEVICE_ERROR &&
              size == 7,
          "read: a size above the buffer is refused");
    fw->lie = GET_SMALL_BUT_FITS;
    check(efi_variable_read(&s, name, &efi_guid_apple_nvram, data, sizeof(data), &size, NULL) ==
              EFI_VAR_DEVICE_ERROR,
          "read: too small with a size that fits is refused");
    fw->lie = GET_HUGE_SIZE;
    check(efi_variable_read(&s, name, &efi_guid_apple_nvram, data, sizeof(data), &size, NULL) ==
                  EFI_VAR_BUFFER_TOO_SMALL &&
              size == ~0ull,
          "read: a size of 2^64 - 1 is reported, not used");
    free(fw);
}

static void writes(void)
{
    struct firmware *fw = calloc(1, sizeof(*fw));
    struct efi_variable_services s = services(fw);
    uint16_t name[32];
    static uint8_t large[EFI_VAR_DATA_MAX + 1];

    ascii_name(name, "csr-active-config");
    check(efi_variable_write(&s, name, &efi_guid_apple_nvram, "\x77\x00\x00\x00", 4) ==
                  EFI_VAR_SUCCESS &&
              fw->last_set_attributes == 7 && fw->vars[0].used && fw->vars[0].size == 4,
          "write: a new variable is non-volatile with boot and runtime access");
    check(efi_variable_write(&s, name, &efi_guid_apple_nvram, "\x10", 1) == EFI_VAR_SUCCESS &&
              fw->vars[0].size == 1 && fw->vars[0].data[0] == 0x10,
          "write: over an old value");

    /* A variable the firmware made without runtime write access in mind. */
    add(fw, 1, "Lang", &global_guid, EFI_VAR_BOOTSERVICE_ACCESS | EFI_VAR_RUNTIME_ACCESS, "eng");
    ascii_name(name, "Lang");
    check(efi_variable_write(&s, name, &global_guid, "fra", 3) == EFI_VAR_SUCCESS &&
              fw->last_set_attributes == 6,
          "write: an old variable keeps its attributes");

    add(fw, 2, "PK", &global_guid,
        EFI_VAR_NVRAM_ATTRIBUTES | EFI_VAR_TIME_BASED_AUTHENTICATED_WRITE_ACCESS, "key");
    ascii_name(name, "PK");
    fw->set_calls = 0;
    check(efi_variable_write(&s, name, &global_guid, "x", 1) == EFI_VAR_WRITE_PROTECTED &&
              fw->set_calls == 0,
          "write: an authenticated variable is not written");
    check(efi_variable_write(&s, name, &global_guid, NULL, 0) == EFI_VAR_WRITE_PROTECTED &&
              fw->set_calls == 0 && fw->vars[2].used,
          "write: nor deleted");
    add(fw, 3, "HwErrRec0000", &global_guid,
        EFI_VAR_NVRAM_ATTRIBUTES | EFI_VAR_HARDWARE_ERROR_RECORD, "rec");
    ascii_name(name, "HwErrRec0000");
    check(efi_variable_write(&s, name, &global_guid, "x", 1) == EFI_VAR_WRITE_PROTECTED,
          "write: a hardware error record is not written");

    ascii_name(name, "csr-active-config");
    check(efi_variable_write(&s, name, &efi_guid_apple_nvram, NULL, 0) == EFI_VAR_SUCCESS &&
              !fw->vars[0].used && fw->last_set_size == 0,
          "write: size 0 deletes");
    fw->set_calls = 0;
    check(efi_variable_write(&s, name, &efi_guid_apple_nvram, NULL, 0) == EFI_VAR_NOT_FOUND &&
              fw->set_calls == 0,
          "write: deleting what is not there");
    check(efi_variable_write(&s, name, &efi_guid_apple_nvram, large, sizeof(large)) ==
                  EFI_VAR_INVALID_PARAMETER &&
              fw->set_calls == 0,
          "write: a value above the limit");
    check(efi_variable_write(&s, name, &efi_guid_apple_nvram, large, 300) ==
              EFI_VAR_OUT_OF_RESOURCES,
          "write: the firmware's refusal is passed on");
    free(fw);
}

struct seen {
    char names[16][64];
    struct efi_guid guids[16];
    int count;
    int stop_after;
};

static int visit(void *context, const uint16_t *name, const struct efi_guid *guid)
{
    struct seen *s = context;

    if (s->count < 16) {
        if (efi_name_to_utf8(name, EFI_VAR_NAME_UNITS, s->names[s->count], 64) < 0)
            strcpy(s->names[s->count], "?");
        s->guids[s->count] = *guid;
    }
    s->count++;
    return s->stop_after != 0 && s->count == s->stop_after;
}

static void walks(void)
{
    struct firmware *fw = calloc(1, sizeof(*fw));
    struct efi_variable_services s = services(fw);
    static uint16_t work[2 * EFI_VAR_NAME_UNITS];
    struct seen seen;
    uint32_t count = 99;

    memset(&seen, 0, sizeof(seen));
    check(efi_variables_walk(&s, work, visit, &seen, &count) == EFI_VAR_SUCCESS && count == 0 &&
              seen.count == 0,
          "walk: an empty store");

    add(fw, 0, "boot-args", &efi_guid_apple_nvram, 7, "-v");
    add(fw, 1, "BootOrder", &global_guid, 7, "12");
    /* The same name under two GUIDs is two variables, not a repeat. */
    add(fw, 3, "BootOrder", &efi_guid_apple_nvram, 7, "34");
    add(fw, 5, "prev-lang:kbd", &efi_guid_apple_nvram, 7, "en:0");
    memset(&seen, 0, sizeof(seen));
    check(efi_variables_walk(&s, work, visit, &seen, &count) == EFI_VAR_SUCCESS && count == 4 &&
              seen.count == 4 && strcmp(seen.names[0], "boot-args") == 0 &&
              strcmp(seen.names[1], "BootOrder") == 0 &&
              efi_guid_equal(&seen.guids[1], &global_guid) &&
              strcmp(seen.names[2], "BootOrder") == 0 &&
              efi_guid_equal(&seen.guids[2], &efi_guid_apple_nvram) &&
              strcmp(seen.names[3], "prev-lang:kbd") == 0,
          "walk: every variable once, in the firmware's order");

    memset(&seen, 0, sizeof(seen));
    seen.stop_after = 2;
    check(efi_variables_walk(&s, work, visit, &seen, &count) == EFI_VAR_SUCCESS && count == 2,
          "walk: the visitor can stop it");

    /* A name of EFI_VAR_NAME_UNITS - 1 characters is the longest taken. */
    for (unsigned i = 0; i < EFI_VAR_NAME_UNITS - 1; i++)
        fw->vars[6].name[i] = 'L';
    fw->vars[6].name[EFI_VAR_NAME_UNITS - 1] = 0;
    fw->vars[6].guid = global_guid;
    fw->vars[6].used = 1;
    memset(&seen, 0, sizeof(seen));
    check(efi_variables_walk(&s, work, visit, &seen, &count) == EFI_VAR_SUCCESS && count == 5,
          "walk: a name that exactly fills the buffer");
    fw->vars[6].name[EFI_VAR_NAME_UNITS - 1] = 'L';
    fw->vars[6].name[EFI_VAR_NAME_UNITS] = 0;
    memset(&seen, 0, sizeof(seen));
    check(efi_variables_walk(&s, work, visit, &seen, &count) == EFI_VAR_BUFFER_TOO_SMALL &&
              count == 4,
          "walk: a longer name ends the walk and keeps what came before");
    fw->vars[6].used = 0;

    fw->lie = NEXT_NO_TERMINATOR;
    memset(&seen, 0, sizeof(seen));
    check(efi_variables_walk(&s, work, visit, &seen, &count) == EFI_VAR_DEVICE_ERROR &&
              count == 0 && seen.count == 0,
          "walk: a name without an end is not visited");
    fw->lie = NEXT_EMPTY_NAME;
    check(efi_variables_walk(&s, work, visit, &seen, &count) == EFI_VAR_DEVICE_ERROR && count == 0,
          "walk: an empty name");
    fw->lie = NEXT_REPEATS;
    memset(&seen, 0, sizeof(seen));
    check(efi_variables_walk(&s, work, visit, &seen, &count) == EFI_VAR_DEVICE_ERROR &&
              count == 1 && seen.count == 1,
          "walk: the same variable twice ends the walk");
    fw->lie = NEXT_ENDLESS;
    fw->next_calls = 0;
    memset(&seen, 0, sizeof(seen));
    check(efi_variables_walk(&s, work, visit, &seen, &count) == EFI_VAR_DEVICE_ERROR &&
              count == EFI_VAR_WALK_MAX && fw->next_calls == EFI_VAR_WALK_MAX + 1,
          "walk: a list without an end stops at the limit");
    fw->lie = NEXT_DEVICE_ERROR;
    fw->next_calls = 0;
    memset(&seen, 0, sizeof(seen));
    check(efi_variables_walk(&s, work, visit, &seen, &count) == EFI_VAR_DEVICE_ERROR && count == 2,
          "walk: the firmware's error ends the walk");
    free(fw);
}

static int number(const char *text, uint32_t *value)
{
    return efi_nvram_number_parse((const uint8_t *)text, strlen(text), value);
}

static int formats(uint32_t value, const char *want)
{
    char text[12];
    size_t n = efi_nvram_number_format(value, text);
    uint32_t back = 0;

    return n == strlen(want) && memcmp(text, want, n) == 0 &&
           efi_nvram_number_parse((const uint8_t *)text, n, &back) == 0 && back == value;
}

static void values(void)
{
    int flag = 7;
    uint32_t v = 0;

    check(efi_nvram_type_of("boot-args") == EFI_NVRAM_STRING, "type: boot-args is a string");
    check(efi_nvram_type_of("auto-boot?") == EFI_NVRAM_BOOLEAN, "type: auto-boot? is a boolean");
    check(efi_nvram_type_of("screen-#rows") == EFI_NVRAM_NUMBER, "type: screen-#rows is a number");
    check(efi_nvram_type_of("csr-active-config") == EFI_NVRAM_DATA, "type: the rest is data");
    check(efi_nvram_type_of("boot-arg") == EFI_NVRAM_DATA &&
              efi_nvram_type_of("boot-args2") == EFI_NVRAM_DATA &&
              efi_nvram_type_of("") == EFI_NVRAM_DATA,
          "type: a name that only starts like a known one");

    check(efi_nvram_boolean_parse((const uint8_t *)"true", 4, &flag) == 0 && flag == 1, "true");
    check(efi_nvram_boolean_parse((const uint8_t *)"false", 5, &flag) == 0 && flag == 0, "false");
    flag = 7;
    check(efi_nvram_boolean_parse((const uint8_t *)"tru", 3, &flag) == -1 && flag == 7,
          "boolean: a prefix of true");
    check(efi_nvram_boolean_parse((const uint8_t *)"true\0", 5, &flag) == -1,
          "boolean: true with a terminator");
    check(efi_nvram_boolean_parse((const uint8_t *)"", 0, &flag) == -1, "boolean: empty");
    check(efi_nvram_boolean_parse((const uint8_t *)"TRUE", 4, &flag) == -1, "boolean: upper case");

    check(formats(0, "0"), "number: 0");
    check(formats(7, "7"), "number: 7");
    check(formats(999, "999"), "number: 999 is decimal");
    check(formats(1000, "0x3e8"), "number: 1000 is hexadecimal");
    check(formats(0xfffffffeu, "0xfffffffe"), "number: 0xfffffffe");
    check(formats(0xffffffffu, "-1"), "number: 0xffffffff is -1");
    check(number("010", &v) == 0 && v == 8, "number: a leading 0 is octal");
    check(number("0X1F", &v) == 0 && v == 31, "number: 0X");
    check(number("+5", &v) == 0 && v == 5, "number: a plus sign");
    check(number("-2", &v) == 0 && v == 0xfffffffeu, "number: a minus sign");
    check(number("4294967296", &v) == 0 && v == 0, "number: above 32 bits is truncated");
    check(number("", &v) == -1, "number: empty");
    check(number("-", &v) == -1, "number: a sign alone");
    check(number("0x", &v) == -1, "number: 0x alone");
    check(number("12a", &v) == -1, "number: a letter in a decimal");
    check(number("08", &v) == -1, "number: 8 in an octal");
    check(number(" 1", &v) == -1, "number: a blank");
    check(number("99999999999999999999999999999999", &v) == -1, "number: absurdly long");
}

int main(void)
{
    tables();
    guids();
    keys();
    names();
    reads();
    writes();
    walks();
    values();
    printf("efi-variables: %d passed, %d failed\n", checks - failures, failures);
    return failures != 0;
}
