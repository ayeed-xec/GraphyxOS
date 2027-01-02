/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The entitlement readers on any input: the XML reader, the walk over it and the gate that reads
 * the DER form beside it. The input is one byte of choices, the length of the XML in two bytes,
 * the XML and the DER. The blobs get their headers here, unless the first byte asks for the bytes
 * as they are, so that most inputs reach the readers behind the header check.
 *
 * Besides what the sanitizers see, a blob that the gate passes is held to what the gate promises:
 * the reader takes it, each of its keys is one that anyone may sign with, and no key that is not
 * can be found in it.
 */

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "entitlements_gate.h"
#include "entitlements_xml.h"

enum { RAW = 1, NO_DER = 2, HEADER = 8 };

static const char *const withheld[] = {
    "com.apple.private.cs.debugger",
    "task_for_pid-allow",
    "com.apple.rootless.install",
    "get-task-allow-not",
};

/* A copy of its own size, so that one byte too far is seen. */
static uint8_t *blob(const uint8_t *data, size_t length, uint32_t magic, int raw, size_t *size)
{
    size_t header = raw ? 0 : HEADER;
    uint8_t *copy = malloc(header + length + (header + length == 0));

    if (copy == NULL) {
        abort();
    }
    *size = header + length;
    if (!raw) {
        for (int i = 0; i < 4; i++) {
            copy[i] = (uint8_t)(magic >> (24 - 8 * i));
            copy[4 + i] = (uint8_t)((uint32_t)*size >> (24 - 8 * i));
        }
    }
    if (length != 0) {
        memcpy(copy + header, data, length);
    }
    return copy;
}

static int keys_are_free(void *context, enum entitlement_event event, const char *text,
                         size_t length)
{
    (void)context;
    if (event == ENTITLEMENT_EVENT_KEY && !entitlements_key_free(text, length)) {
        abort();
    }
    return ENTITLEMENTS_OK;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    struct entitlement_value value;
    size_t xml_length, xml_size, der_size = 0;
    uint8_t *xml, *der = NULL;
    int choices, parsed;

    if (size < 3) {
        return 0;
    }
    choices = data[0];
    xml_length = ((size_t)data[1] << 8) | data[2];
    data += 3;
    size -= 3;
    if (xml_length > size) {
        xml_length = size;
    }
    xml = blob(data, xml_length, 0xfade7171, choices & RAW, &xml_size);
    if (!(choices & NO_DER)) {
        der = blob(data + xml_length, size - xml_length, 0xfade7172, choices & RAW, &der_size);
    }

    parsed = entitlements_blob_parse(xml, xml_size);
    if (entitlements_gate(xml, xml_size, der, der_size) == ENTITLEMENTS_GATE_PASSED) {
        if (parsed != ENTITLEMENTS_OK ||
            entitlements_walk(xml, xml_size, keys_are_free, NULL) != ENTITLEMENTS_OK) {
            abort();
        }
        for (size_t i = 0; i < sizeof(withheld) / sizeof(withheld[0]); i++) {
            if (entitlements_lookup(xml, xml_size, withheld[i], &value) != ENTITLEMENTS_ABSENT) {
                abort();
            }
        }
    }
    (void)entitlements_lookup(xml, xml_size, "com.apple.security.cs.allow-jit", &value);
    (void)entitlements_string_equals(xml, xml_size, "com.apple.security.inherit", "value");
    free(xml);
    free(der);
    return 0;
}
