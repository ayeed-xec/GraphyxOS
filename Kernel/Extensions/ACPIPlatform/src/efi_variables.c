/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "../include/efi_variables.h"

const struct efi_guid efi_guid_apple_nvram = {
    {0x10, 0x61, 0x43, 0x7C, 0x2A, 0xAB, 0xBB, 0x4B, 0xA8, 0x80, 0xFE, 0x41, 0x99, 0x5C, 0x9F,
     0x82},
};

/* 40A0DDD2-77F8-4392-B4A3-1E7304206516 */
const struct efi_guid efi_guid_apple_system = {
    {0xD2, 0xDD, 0xA0, 0x40, 0xF8, 0x77, 0x92, 0x43, 0xB4, 0xA3, 0x1E, 0x73, 0x04, 0x20, 0x65,
     0x16},
};

/* 36C28AB5-6566-4C50-9EBD-CBB920F83843 */
const struct efi_guid efi_guid_apple_wifi = {
    {0xB5, 0x8A, 0xC2, 0x36, 0x66, 0x65, 0x50, 0x4C, 0x9E, 0xBD, 0xCB, 0xB9, 0x20, 0xF8, 0x38,
     0x43},
};

/* Where each byte of an EFI_GUID stands in its text: the first three fields
 * are stored little-endian and written big-endian. */
static const uint8_t guid_text_order[16] = {3, 2, 1, 0, 5, 4, 7, 6, 8, 9, 10, 11, 12, 13, 14, 15};

static uint64_t read_le(const uint8_t *p, unsigned bytes)
{
    uint64_t value = 0;

    for (unsigned i = 0; i < bytes; i++)
        value |= (uint64_t)p[i] << (8 * i);
    return value;
}

int efi_runtime_variable_entries(const void *table, uint64_t *get, uint64_t *next, uint64_t *set,
                                 uint64_t *query)
{
    const uint8_t *p = (const uint8_t *)table;
    const uint64_t size = read_le(p + 12, 4);
    uint64_t entries[3];

    /* "RUNTSERV", and a header that reaches past the SetVariable entry. */
    if (read_le(p, 8) != 0x56524553544e5552ull || size < 96)
        return -1;
    for (unsigned i = 0; i < 3; i++) {
        entries[i] = read_le(p + 72 + 8 * i, 8);
        if (entries[i] == 0)
            return -1;
    }
    *get = entries[0];
    *next = entries[1];
    *set = entries[2];
    /* The last entry of the table since UEFI 2.0, at 128. */
    *query = size >= 136 ? read_le(p + 128, 8) : 0;
    return 0;
}

static int hex_value(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

int efi_guid_parse(const char *text, size_t length, struct efi_guid *guid)
{
    struct efi_guid out;
    size_t at = 0;

    if (length != 36)
        return -1;
    for (unsigned i = 0; i < 16; i++) {
        int high, low;

        if (i == 4 || i == 6 || i == 8 || i == 10) {
            if (text[at] != '-')
                return -1;
            at++;
        }
        high = hex_value(text[at]);
        low = hex_value(text[at + 1]);
        if (high < 0 || low < 0)
            return -1;
        out.bytes[guid_text_order[i]] = (uint8_t)(high << 4 | low);
        at += 2;
    }
    *guid = out;
    return 0;
}

void efi_guid_format(const struct efi_guid *guid, char text[37])
{
    static const char digits[] = "0123456789ABCDEF";
    size_t at = 0;

    for (unsigned i = 0; i < 16; i++) {
        uint8_t byte = guid->bytes[guid_text_order[i]];

        if (i == 4 || i == 6 || i == 8 || i == 10)
            text[at++] = '-';
        text[at++] = digits[byte >> 4];
        text[at++] = digits[byte & 15];
    }
    text[at] = 0;
}

int efi_guid_equal(const struct efi_guid *a, const struct efi_guid *b)
{
    uint8_t differ = 0;

    for (unsigned i = 0; i < 16; i++)
        differ |= (uint8_t)(a->bytes[i] ^ b->bytes[i]);
    return differ == 0;
}

static size_t bounded_length(const char *text, size_t limit)
{
    size_t n = 0;

    while (n < limit && text[n] != 0)
        n++;
    return n;
}

int efi_nvram_key(const char *key, struct efi_guid *guid, const char **name)
{
    const char *start = key;
    int named = 0;
    size_t n;

    /* A GUID and a colon in front, or the whole key is the name. */
    if (bounded_length(key, 37) == 37 && key[36] == ':' && efi_guid_parse(key, 36, guid) == 0) {
        start = key + 37;
        named = 1;
    }
    else {
        *guid = efi_guid_apple_nvram;
    }
    n = bounded_length(start, EFI_VAR_NAME_UTF8);
    if (n == 0 || n == EFI_VAR_NAME_UTF8)
        return -1;
    *name = start;
    return named;
}

int efi_name_from_utf8(const char *name, uint16_t *out, size_t units)
{
    const uint8_t *p = (const uint8_t *)name;
    size_t used = 0;

    while (*p != 0) {
        uint32_t c;

        if (p[0] < 0x80) {
            c = p[0];
            p += 1;
        }
        else if ((p[0] & 0xE0) == 0xC0) {
            if ((p[1] & 0xC0) != 0x80)
                return -1;
            c = (uint32_t)(p[0] & 0x1F) << 6 | (uint32_t)(p[1] & 0x3F);
            if (c < 0x80)
                return -1;
            p += 2;
        }
        else if ((p[0] & 0xF0) == 0xE0) {
            if ((p[1] & 0xC0) != 0x80 || (p[2] & 0xC0) != 0x80)
                return -1;
            c = (uint32_t)(p[0] & 0x0F) << 12 | (uint32_t)(p[1] & 0x3F) << 6 |
                (uint32_t)(p[2] & 0x3F);
            if (c < 0x800 || (c >= 0xD800 && c <= 0xDFFF))
                return -1;
            p += 3;
        }
        else {
            /* Four bytes are a character outside the basic plane. */
            return -1;
        }
        if (used + 1 >= units)
            return -1;
        out[used++] = (uint16_t)c;
    }
    if (used == 0 || used >= units)
        return -1;
    out[used++] = 0;
    return (int)used;
}

int efi_name_to_utf8(const uint16_t *name, size_t units, char *out, size_t size)
{
    size_t used = 0;
    size_t i;

    for (i = 0; i < units && name[i] != 0; i++) {
        uint16_t c = name[i];

        if (c < 0x80) {
            if (used + 1 >= size)
                return -1;
            out[used++] = (char)c;
        }
        else if (c < 0x800) {
            if (used + 2 >= size)
                return -1;
            out[used++] = (char)(0xC0 | c >> 6);
            out[used++] = (char)(0x80 | (c & 0x3F));
        }
        else {
            if (c >= 0xD800 && c <= 0xDFFF)
                return -1;
            if (used + 3 >= size)
                return -1;
            out[used++] = (char)(0xE0 | c >> 12);
            out[used++] = (char)(0x80 | (c >> 6 & 0x3F));
            out[used++] = (char)(0x80 | (c & 0x3F));
        }
    }
    if (i == units || i == 0 || used >= size)
        return -1;
    out[used] = 0;
    return (int)used;
}

uint64_t efi_variable_read(const struct efi_variable_services *fw, const uint16_t *name,
                           const struct efi_guid *guid, void *data, uint64_t capacity,
                           uint64_t *size, uint32_t *attributes)
{
    uint64_t length = capacity;
    uint32_t found = 0;
    uint64_t status = fw->get(fw->context, name, guid, &found, &length, data);

    if (status == EFI_VAR_SUCCESS) {
        /* A length above what was offered cannot have been written there. */
        if (length > capacity)
            return EFI_VAR_DEVICE_ERROR;
    }
    else if (status == EFI_VAR_BUFFER_TOO_SMALL) {
        if (length <= capacity)
            return EFI_VAR_DEVICE_ERROR;
    }
    else {
        return status;
    }
    *size = length;
    if (attributes)
        *attributes = found;
    return status;
}

uint64_t efi_variable_write(const struct efi_variable_services *fw, const uint16_t *name,
                            const struct efi_guid *guid, const void *data, uint64_t size)
{
    uint32_t attributes = 0;
    uint64_t length = 0;
    uint64_t status;
    int exists;

    if (size > EFI_VAR_DATA_MAX)
        return EFI_VAR_INVALID_PARAMETER;
    /* Ask with no buffer: "too small" means it is there, and gives its attributes. */
    status = fw->get(fw->context, name, guid, &attributes, &length, NULL);
    if (status == EFI_VAR_BUFFER_TOO_SMALL || status == EFI_VAR_SUCCESS)
        exists = 1;
    else if (status == EFI_VAR_NOT_FOUND)
        exists = 0;
    else
        return status;

    if (exists) {
        const uint32_t guarded =
            EFI_VAR_HARDWARE_ERROR_RECORD | EFI_VAR_AUTHENTICATED_WRITE_ACCESS |
            EFI_VAR_TIME_BASED_AUTHENTICATED_WRITE_ACCESS | EFI_VAR_ENHANCED_AUTHENTICATED_ACCESS;

        if (attributes & guarded)
            return EFI_VAR_WRITE_PROTECTED;
        attributes &= EFI_VAR_NVRAM_ATTRIBUTES;
        if (attributes == 0)
            return EFI_VAR_DEVICE_ERROR;
    }
    else {
        if (size == 0)
            return EFI_VAR_NOT_FOUND;
        attributes = EFI_VAR_NVRAM_ATTRIBUTES;
    }
    return fw->set(fw->context, name, guid, attributes, size, size != 0 ? data : NULL);
}

static size_t terminated_units(const uint16_t *name, size_t units)
{
    size_t n = 0;

    while (n < units && name[n] != 0)
        n++;
    return n;
}

uint64_t efi_variables_walk(const struct efi_variable_services *fw, uint16_t *work, size_t units,
                            efi_variable_visit visit, void *context, uint32_t *count,
                            uint32_t *skipped)
{
    uint16_t *const current = work;
    uint16_t *const before = work + units;
    struct efi_guid guid = {{0}};
    struct efi_guid guid_before = {{0}};
    size_t length_before = 0;
    uint32_t visited = 0, steps = 0;

    *count = 0;
    *skipped = 0;
    if (units < EFI_VAR_NAME_UNITS)
        return EFI_VAR_INVALID_PARAMETER;
    current[0] = 0;
    for (;;) {
        uint64_t size = (uint64_t)units * sizeof(uint16_t);
        uint64_t status = fw->next(fw->context, &size, current, &guid);
        size_t length;

        if (status == EFI_VAR_NOT_FOUND)
            break;
        if (status != EFI_VAR_SUCCESS) {
            *count = visited;
            return status;
        }
        length = terminated_units(current, units);
        /* No end inside the buffer, or an empty name, which is how a walk starts. */
        if (length == units || length == 0 || steps == EFI_VAR_WALK_MAX) {
            *count = visited;
            return EFI_VAR_DEVICE_ERROR;
        }
        if (steps != 0 && length == length_before && efi_guid_equal(&guid, &guid_before)) {
            size_t i = 0;

            while (i < length && current[i] == before[i])
                i++;
            if (i == length) {
                *count = visited;
                return EFI_VAR_DEVICE_ERROR;
            }
        }
        steps++;
        /* A name too long for a client is stepped over: the walk needs it
         * only to ask for the one behind it. */
        if (length >= EFI_VAR_NAME_UNITS)
            (*skipped)++;
        else {
            visited++;
            if (visit(context, current, &guid) != 0)
                break;
        }
        for (size_t i = 0; i <= length; i++)
            before[i] = current[i];
        length_before = length;
        guid_before = guid;
    }
    *count = visited;
    return EFI_VAR_SUCCESS;
}

struct type_entry {
    const char *name;
    enum efi_nvram_type type;
};

/* The Open Firmware variables and the test names the I/O Kit gives a type
 * (IODTNVRAM's table for x86_64). Everything else is data. */
static const struct type_entry known_types[] = {
    {"auto-boot?", EFI_NVRAM_BOOLEAN},
    {"boot-args", EFI_NVRAM_STRING},
    {"boot-command", EFI_NVRAM_STRING},
    {"boot-device", EFI_NVRAM_STRING},
    {"boot-file", EFI_NVRAM_STRING},
    {"boot-screen", EFI_NVRAM_STRING},
    {"boot-script", EFI_NVRAM_STRING},
    {"console-screen", EFI_NVRAM_STRING},
    {"default-client-ip", EFI_NVRAM_STRING},
    {"default-gateway-ip", EFI_NVRAM_STRING},
    {"default-mac-address?", EFI_NVRAM_BOOLEAN},
    {"default-router-ip", EFI_NVRAM_STRING},
    {"default-server-ip", EFI_NVRAM_STRING},
    {"default-subnet-mask", EFI_NVRAM_STRING},
    {"diag-device", EFI_NVRAM_STRING},
    {"diag-file", EFI_NVRAM_STRING},
    {"diag-switch?", EFI_NVRAM_BOOLEAN},
    {"fcode-debug?", EFI_NVRAM_BOOLEAN},
    {"input-device", EFI_NVRAM_STRING},
    {"input-device-1", EFI_NVRAM_STRING},
    {"little-endian?", EFI_NVRAM_BOOLEAN},
    {"ldm", EFI_NVRAM_BOOLEAN},
    {"load-base", EFI_NVRAM_NUMBER},
    {"mouse-device", EFI_NVRAM_STRING},
    {"nvramrc", EFI_NVRAM_STRING},
    {"oem-banner", EFI_NVRAM_STRING},
    {"oem-banner?", EFI_NVRAM_BOOLEAN},
    {"oem-logo", EFI_NVRAM_STRING},
    {"oem-logo?", EFI_NVRAM_BOOLEAN},
    {"output-device", EFI_NVRAM_STRING},
    {"output-device-1", EFI_NVRAM_STRING},
    {"pci-probe-list", EFI_NVRAM_NUMBER},
    {"pci-probe-mask", EFI_NVRAM_NUMBER},
    {"real-base", EFI_NVRAM_NUMBER},
    {"real-mode?", EFI_NVRAM_BOOLEAN},
    {"real-size", EFI_NVRAM_NUMBER},
    {"screen-#columns", EFI_NVRAM_NUMBER},
    {"screen-#rows", EFI_NVRAM_NUMBER},
    {"security-mode", EFI_NVRAM_STRING},
    {"selftest-#megs", EFI_NVRAM_NUMBER},
    {"use-generic?", EFI_NVRAM_BOOLEAN},
    {"use-nvramrc?", EFI_NVRAM_BOOLEAN},
    {"virt-base", EFI_NVRAM_NUMBER},
    {"virt-size", EFI_NVRAM_NUMBER},
    {"test-bool", EFI_NVRAM_BOOLEAN},
    {"test-num", EFI_NVRAM_NUMBER},
    {"test-str", EFI_NVRAM_STRING},
    {"test-data", EFI_NVRAM_DATA},
};

static int same_text(const char *a, const char *b)
{
    while (*a != 0 && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}

enum efi_nvram_type efi_nvram_type_of(const char *name)
{
    for (size_t i = 0; i < sizeof(known_types) / sizeof(known_types[0]); i++)
        if (same_text(name, known_types[i].name))
            return known_types[i].type;
    return EFI_NVRAM_DATA;
}

static int bytes_are(const uint8_t *data, size_t length, const char *text)
{
    size_t i = 0;

    while (i < length && text[i] != 0 && data[i] == (uint8_t)text[i])
        i++;
    return i == length && text[i] == 0;
}

int efi_nvram_boolean_parse(const uint8_t *data, size_t length, int *value)
{
    if (bytes_are(data, length, "true"))
        *value = 1;
    else if (bytes_are(data, length, "false"))
        *value = 0;
    else
        return -1;
    return 0;
}

size_t efi_nvram_number_format(uint32_t value, char text[12])
{
    static const char digits[] = "0123456789abcdef";
    char reversed[10];
    size_t n = 0;
    size_t at = 0;
    uint32_t base = value < 1000 ? 10 : 16;

    if (value == 0xffffffffu) {
        text[0] = '-';
        text[1] = '1';
        return 2;
    }
    do {
        reversed[n++] = digits[value % base];
        value /= base;
    } while (value != 0);
    if (base == 16) {
        text[at++] = '0';
        text[at++] = 'x';
    }
    while (n != 0)
        text[at++] = reversed[--n];
    return at;
}

int efi_nvram_number_parse(const uint8_t *data, size_t length, uint32_t *value)
{
    uint64_t total = 0;
    uint32_t base = 10;
    size_t at = 0;
    int negative = 0;

    if (at < length && (data[at] == '-' || data[at] == '+')) {
        negative = data[at] == '-';
        at++;
    }
    if (at + 1 < length && data[at] == '0' && (data[at + 1] == 'x' || data[at + 1] == 'X')) {
        base = 16;
        at += 2;
    }
    else if (at + 1 < length && data[at] == '0') {
        base = 8;
        at++;
    }
    if (at == length)
        return -1;
    for (; at < length; at++) {
        int digit = hex_value((char)data[at]);

        if (digit < 0 || (uint32_t)digit >= base)
            return -1;
        total = total * base + (uint32_t)digit;
        /* The value is 32 bits; stop long before the sum can wrap. */
        if (total > 0xffffffffffffull)
            return -1;
    }
    *value = negative ? (uint32_t)(0u - (uint32_t)total) : (uint32_t)total;
    return 0;
}

uint64_t efi_variable_reserve(uint64_t store)
{
    return store / 8 < EFI_VAR_RESERVE_MAX ? store / 8 : EFI_VAR_RESERVE_MAX;
}

/*
 * A replace is counted at its full size, like a first write, also when the
 * variable has a value of that size already. The firmware writes a new record
 * and only marks the old one dead; the dead record's room comes back when the
 * firmware reclaims, which edk2 does not do after ExitBootServices, and its
 * QueryVariableInfo counts dead records as used from then on. Measured on the
 * edk2 build the boot tests use: each replace of one 3000-byte variable took
 * 3080 bytes off the remaining room, and none came back. Counting only the
 * growth would let a program replace one variable until the reserve is gone.
 * For the same reason a delete before the write does not make room.
 */
uint64_t efi_variable_room(const struct efi_variable_services *fw, size_t name_units, uint64_t size)
{
    uint64_t store = 0, remaining = 0, largest = 0;
    uint64_t need;

    /* A delete takes nothing. */
    if (size == 0)
        return EFI_VAR_SUCCESS;
    if (fw->query == NULL || fw->query(fw->context, EFI_VAR_NVRAM_ATTRIBUTES, &store, &remaining,
                                       &largest) != EFI_VAR_SUCCESS)
        return EFI_VAR_SUCCESS;
    if (size > EFI_VAR_DATA_MAX || name_units > EFI_VAR_WALK_UNITS)
        return EFI_VAR_OUT_OF_RESOURCES;
    need = size + 2 * (uint64_t)name_units + EFI_VAR_RECORD_OVERHEAD + efi_variable_reserve(store);
    return remaining >= need ? EFI_VAR_SUCCESS : EFI_VAR_OUT_OF_RESOURCES;
}
