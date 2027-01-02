// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "audio_message.h"

#include <string.h>

static size_t filled(uint32_t size)
{
    return ((size_t)size + 7) & ~(size_t)7;
}

size_t audio_message_size(uint32_t qualifier_size, uint32_t value_size)
{
    return sizeof(struct audio_message) + filled(qualifier_size) + filled(value_size);
}

static void put(uint8_t *to, const void *from, uint32_t size)
{
    if (size > 0) {
        memcpy(to, from, size);
        memset(to + size, 0, filled(size) - size);
    }
}

size_t audio_message_write(void *to, const struct audio_message *head, const void *qualifier,
                           const void *value)
{
    struct audio_message whole = *head;
    whole.size = (uint32_t)audio_message_size(head->qualifier_size, head->value_size);
    whole.version = AUDIO_MESSAGE_VERSION;
    whole.reserved = 0;
    uint8_t *bytes = to;
    memcpy(bytes, &whole, sizeof whole);
    put(bytes + sizeof whole, qualifier, head->qualifier_size);
    put(bytes + sizeof whole + filled(head->qualifier_size), value, head->value_size);
    return whole.size;
}

bool audio_message_read(const void *bytes, size_t size, struct audio_message *head,
                        const void **qualifier, const void **value)
{
    if (size < sizeof *head) {
        return false;
    }
    memcpy(head, bytes, sizeof *head);
    if (head->version != AUDIO_MESSAGE_VERSION || head->kind == 0 ||
        head->kind >= AUDIO_MESSAGE_KINDS || head->reserved != 0 ||
        head->qualifier_size > AUDIO_MESSAGE_MOST_QUALIFIER ||
        head->value_size > AUDIO_MESSAGE_MOST_VALUE || head->size != size ||
        size != audio_message_size(head->qualifier_size, head->value_size)) {
        return false;
    }
    *qualifier = (const uint8_t *)bytes + sizeof *head;
    *value = (const uint8_t *)*qualifier + filled(head->qualifier_size);
    return true;
}
