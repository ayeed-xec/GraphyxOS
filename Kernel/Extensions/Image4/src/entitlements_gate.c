/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
//
// The gate of entitlements_gate.h. It decides on the bytes the kernel's own
// queries and csops hand out later, with the same XML reader. The DER form is
// read beside it: every XML key is looked up there and its value compared,
// and both must have the same number of keys, so a reader of either form
// learns the same.
//
// DER, as CoreEntitlements writes it: [APPLICATION 16] { INTEGER 1,
// [CONTEXT 16] { SEQUENCE { UTF8String key, value } ... } }, with arrays as
// SEQUENCE. No kernel header is used here: the host suite compiles this file.

#include <stdint.h>

#include "../include/entitlements_gate.h"
#include "../include/entitlements_xml.h"

#if defined(KERNEL)
#include <libkern/libkern.h>
#else
#include <string.h>
#endif

#define DER_BLOB_MAGIC 0xfade7172u
#define DER_BLOB_HEADER 8u

#define DER_BOOLEAN 0x01u
#define DER_INTEGER 0x02u
#define DER_STRING 0x0cu
#define DER_SEQUENCE 0x30u
#define DER_ENTITLEMENTS 0x70u
#define DER_DICTIONARY 0xb0u

/*
 * The keys anyone may sign with. Apple's documentation names them (Hardened
 * Runtime, App Sandbox, Hypervisor, Virtualization, and get-task-allow for
 * development); R264 measured three. R266 settles the rest: until it is
 * answered this table is a proposal, and it is the only place to change.
 */
static const char *const free_keys[] = {
    "com.apple.security.app-sandbox",
    "com.apple.security.application-groups",
    "com.apple.security.assets.movies.read-only",
    "com.apple.security.assets.movies.read-write",
    "com.apple.security.assets.music.read-only",
    "com.apple.security.assets.music.read-write",
    "com.apple.security.assets.pictures.read-only",
    "com.apple.security.assets.pictures.read-write",
    "com.apple.security.automation.apple-events",
    "com.apple.security.cs.allow-dyld-environment-variables",
    "com.apple.security.cs.allow-jit",
    "com.apple.security.cs.allow-unsigned-executable-memory",
    "com.apple.security.cs.debugger",
    "com.apple.security.cs.disable-executable-page-protection",
    "com.apple.security.cs.disable-library-validation",
    "com.apple.security.device.audio-input",
    "com.apple.security.device.bluetooth",
    "com.apple.security.device.camera",
    "com.apple.security.device.usb",
    "com.apple.security.files.bookmarks.app-scope",
    "com.apple.security.files.bookmarks.document-scope",
    "com.apple.security.files.downloads.read-only",
    "com.apple.security.files.downloads.read-write",
    "com.apple.security.files.user-selected.executable",
    "com.apple.security.files.user-selected.read-only",
    "com.apple.security.files.user-selected.read-write",
    "com.apple.security.get-task-allow",
    "com.apple.security.hypervisor",
    "com.apple.security.inherit",
    "com.apple.security.network.client",
    "com.apple.security.network.server",
    "com.apple.security.personal-information.addressbook",
    "com.apple.security.personal-information.calendars",
    "com.apple.security.personal-information.location",
    "com.apple.security.personal-information.photos-library",
    "com.apple.security.print",
    "com.apple.security.scripting-targets",
    "com.apple.security.temporary-exception.apple-events",
    "com.apple.security.temporary-exception.files.absolute-path.read-only",
    "com.apple.security.temporary-exception.files.absolute-path.read-write",
    "com.apple.security.temporary-exception.files.home-relative-path.read-only",
    "com.apple.security.temporary-exception.files.home-relative-path.read-write",
    "com.apple.security.temporary-exception.iokit-user-client-class",
    "com.apple.security.temporary-exception.mach-lookup.global-name",
    "com.apple.security.temporary-exception.mach-register.global-name",
    "com.apple.security.temporary-exception.shared-preference.read-only",
    "com.apple.security.temporary-exception.shared-preference.read-write",
    "com.apple.security.virtualization",
};

bool entitlements_key_free(const char *name, size_t length)
{
    for (size_t i = 0; name != NULL && i < sizeof(free_keys) / sizeof(free_keys[0]); i++) {
        if (strlen(free_keys[i]) == length && memcmp(free_keys[i], name, length) == 0) {
            return true;
        }
    }
    return false;
}

/* Bytes of DER not read yet. */
struct der {
    const uint8_t *at;
    size_t left;
};

/* Reads one element: its tag and its contents. False on anything but the
 * shortest definite form that fits. */
static bool der_next(struct der *in, uint8_t *tag, struct der *contents)
{
    size_t length;
    size_t header = 2;

    if (in->left < 2) {
        return false;
    }
    *tag = in->at[0];
    length = in->at[1];
    if (length >= 0x80) {
        size_t count = length & 0x7f;

        /* A blob is at most ENTITLEMENTS_MAX_BLOB long: two bytes say any length. */
        if (count == 0 || count > 2 || in->left < 2 + count) {
            return false;
        }
        length = 0;
        for (size_t i = 0; i < count; i++) {
            length = (length << 8) | in->at[2 + i];
        }
        if (length < 0x80 || (count == 2 && length < 0x100)) {
            return false;
        }
        header += count;
    }
    if (length > in->left - header) {
        return false;
    }
    contents->at = in->at + header;
    contents->left = length;
    in->at += header + length;
    in->left -= header + length;
    return true;
}

static bool der_expect(struct der *in, uint8_t want, struct der *contents)
{
    uint8_t tag = 0;

    return der_next(in, &tag, contents) && tag == want;
}

/* One { key, value }: value is the element with its tag. */
static bool der_pair(struct der *in, struct der *key, struct der *value)
{
    struct der pair, contents;
    uint8_t tag = 0;

    if (!der_expect(in, DER_SEQUENCE, &pair) || !der_expect(&pair, DER_STRING, key)) {
        return false;
    }
    *value = pair;
    return der_next(&pair, &tag, &contents) && pair.left == 0;
}

/* The pairs of the blob, and how many; false when it is not well formed. */
static bool der_open(const uint8_t *blob, size_t length, struct der *pairs, size_t *count)
{
    struct der in, outer, version, all;
    size_t total;

    if (length < DER_BLOB_HEADER || length > ENTITLEMENTS_MAX_BLOB ||
        (((uint32_t)blob[0] << 24) | ((uint32_t)blob[1] << 16) | ((uint32_t)blob[2] << 8) |
         blob[3]) != DER_BLOB_MAGIC) {
        return false;
    }
    total = ((size_t)blob[4] << 24) | ((size_t)blob[5] << 16) | ((size_t)blob[6] << 8) | blob[7];
    if (total != length) {
        return false;
    }
    in.at = blob + DER_BLOB_HEADER;
    in.left = length - DER_BLOB_HEADER;
    if (!der_expect(&in, DER_ENTITLEMENTS, &outer) || in.left != 0 ||
        !der_expect(&outer, DER_INTEGER, &version) || version.left != 1 || version.at[0] != 1 ||
        !der_expect(&outer, DER_DICTIONARY, pairs) || outer.left != 0) {
        return false;
    }
    *count = 0;
    all = *pairs;
    while (all.left != 0) {
        struct der key, value;

        if (!der_pair(&all, &key, &value) || ++*count > ENTITLEMENTS_MAX_KEYS) {
            return false;
        }
    }
    return true;
}

struct gate {
    entitlements_gate_t answer;
    bool has_der;
    struct der pairs;
    size_t keys;
    /* What is left of the DER value of the key in hand, outside in: an array
     * puts its contents on top. */
    struct der open[ENTITLEMENTS_MAX_DEPTH + 1];
    size_t depth;
};

static int stop(struct gate *gate, entitlements_gate_t answer)
{
    gate->answer = answer;
    return ENTITLEMENTS_INVALID;
}

static bool same_integer(const struct der *contents, const char *text, size_t length)
{
    uint64_t magnitude = 0;
    uint64_t value;
    bool negative = length != 0 && text[0] == '-';

    /* The shortest form of a number of 64 bits. */
    if (contents->left == 0 || contents->left > 8 ||
        (contents->left > 1 && ((contents->at[0] == 0 && (contents->at[1] & 0x80) == 0) ||
                                (contents->at[0] == 0xff && (contents->at[1] & 0x80) != 0)))) {
        return false;
    }
    value = (contents->at[0] & 0x80) != 0 ? ~(uint64_t)0 : 0;
    for (size_t i = 0; i < contents->left; i++) {
        value = (value << 8) | contents->at[i];
    }
    for (size_t i = negative ? 1 : 0; i < length; i++) {
        uint64_t digit = (uint64_t)(text[i] - '0');

        if (magnitude > (((uint64_t)1 << 63) - digit) / 10) {
            return false;
        }
        magnitude = magnitude * 10 + digit;
    }
    if (!negative && magnitude == (uint64_t)1 << 63) {
        return false;
    }
    return value == (negative ? ~magnitude + 1 : magnitude);
}

static bool same_value(struct gate *gate, enum entitlement_event event, const char *text,
                       size_t length)
{
    struct der *in = &gate->open[gate->depth];
    struct der contents;

    switch (event) {
    case ENTITLEMENT_EVENT_TRUE:
        return der_expect(in, DER_BOOLEAN, &contents) && contents.left == 1 &&
               contents.at[0] == 0xff;
    case ENTITLEMENT_EVENT_FALSE:
        return der_expect(in, DER_BOOLEAN, &contents) && contents.left == 1 && contents.at[0] == 0;
    case ENTITLEMENT_EVENT_STRING:
        return der_expect(in, DER_STRING, &contents) && contents.left == length &&
               (length == 0 || memcmp(contents.at, text, length) == 0);
    case ENTITLEMENT_EVENT_INTEGER:
        return der_expect(in, DER_INTEGER, &contents) && same_integer(&contents, text, length);
    case ENTITLEMENT_EVENT_ARRAY_BEGIN:
        if (gate->depth >= ENTITLEMENTS_MAX_DEPTH || !der_expect(in, DER_SEQUENCE, &contents)) {
            return false;
        }
        gate->open[++gate->depth] = contents;
        return true;
    case ENTITLEMENT_EVENT_ARRAY_END:
        if (gate->depth == 0 || in->left != 0) {
            return false;
        }
        gate->depth--;
        return true;
    default:
        return false;
    }
}

static int visit(void *context, enum entitlement_event event, const char *text, size_t length)
{
    struct gate *gate = context;
    struct der pairs;

    if (event == ENTITLEMENT_EVENT_OTHER) {
        /* No free key has such a value. */
        return stop(gate, ENTITLEMENTS_GATE_MALFORMED);
    }
    if (event != ENTITLEMENT_EVENT_KEY) {
        return !gate->has_der || same_value(gate, event, text, length)
                   ? ENTITLEMENTS_OK
                   : stop(gate, ENTITLEMENTS_GATE_DISAGREE);
    }
    gate->keys++;
    if (!entitlements_key_free(text, length)) {
        return stop(gate, ENTITLEMENTS_GATE_KEY);
    }
    if (!gate->has_der) {
        return ENTITLEMENTS_OK;
    }
    pairs = gate->pairs;
    while (pairs.left != 0) {
        struct der key, value;

        if (!der_pair(&pairs, &key, &value)) {
            break;
        }
        if (key.left == length && memcmp(key.at, text, length) == 0) {
            gate->open[0] = value;
            gate->depth = 0;
            return ENTITLEMENTS_OK;
        }
    }
    return stop(gate, ENTITLEMENTS_GATE_DISAGREE);
}

entitlements_gate_t entitlements_gate(const void *xml, size_t xml_length, const void *der,
                                      size_t der_length)
{
    struct gate gate;
    size_t der_keys = 0;

    if (xml == NULL) {
        /* The kernel answers from the XML: DER alone would be read by others only. */
        return der == NULL ? ENTITLEMENTS_GATE_PASSED : ENTITLEMENTS_GATE_DISAGREE;
    }
    memset(&gate, 0, sizeof(gate));
    gate.has_der = der != NULL;
    if (gate.has_der && !der_open(der, der_length, &gate.pairs, &der_keys)) {
        return ENTITLEMENTS_GATE_MALFORMED;
    }
    if (entitlements_walk(xml, xml_length, visit, &gate) != ENTITLEMENTS_OK) {
        return gate.answer != ENTITLEMENTS_GATE_PASSED ? gate.answer : ENTITLEMENTS_GATE_MALFORMED;
    }
    /* XML keys are distinct and each was found, so equal counts leave no
     * DER key unseen and none twice. */
    if (gate.has_der && der_keys != gate.keys) {
        return ENTITLEMENTS_GATE_DISAGREE;
    }
    return ENTITLEMENTS_GATE_PASSED;
}

const char *entitlements_gate_message(entitlements_gate_t answer)
{
    switch (answer) {
    case ENTITLEMENTS_GATE_PASSED:
        return "allowed";
    case ENTITLEMENTS_GATE_KEY:
        return "an entitlement that not everyone may sign with";
    case ENTITLEMENTS_GATE_DISAGREE:
        return "the two forms of its entitlements differ";
    case ENTITLEMENTS_GATE_MALFORMED:
    default:
        return "its entitlements are not well formed";
    }
}
