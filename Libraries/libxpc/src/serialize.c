// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "internal.h"
#include "message.h"

#include <unistd.h>

#define XPC_SERIALIZE_MAX_DEPTH 64

enum xpc_tag {
    XPC_TAG_NULL = 0,
    XPC_TAG_BOOL = 1,
    XPC_TAG_INT64 = 2,
    XPC_TAG_UINT64 = 3,
    XPC_TAG_DOUBLE = 4,
    XPC_TAG_DATE = 5,
    XPC_TAG_STRING = 6,
    XPC_TAG_DATA = 7,
    XPC_TAG_UUID = 8,
    XPC_TAG_ARRAY = 9,
    XPC_TAG_DICTIONARY = 10,
    XPC_TAG_ENDPOINT = 11,
    XPC_TAG_ERROR = 12,
};

struct xpc_writer {
    unsigned char *data;
    size_t length;
    size_t capacity;
    bool failed;
    mach_port_t *ports;
    size_t port_count;
    size_t port_capacity;
};

static void writer_reserve(struct xpc_writer *writer, size_t extra)
{
    size_t capacity;
    unsigned char *data;

    if (writer->failed || writer->length + extra <= writer->capacity) {
        return;
    }
    capacity = writer->capacity ? writer->capacity : 64;
    while (capacity < writer->length + extra) {
        capacity *= 2;
    }
    data = realloc(writer->data, capacity);
    if (data == NULL) {
        writer->failed = true;
        return;
    }
    writer->data = data;
    writer->capacity = capacity;
}

static void writer_bytes(struct xpc_writer *writer, const void *bytes, size_t length)
{
    writer_reserve(writer, length);
    if (writer->failed || length == 0) {
        return;
    }
    memcpy(writer->data + writer->length, bytes, length);
    writer->length += length;
}

static void writer_u8(struct xpc_writer *writer, uint8_t value)
{
    writer_bytes(writer, &value, sizeof(value));
}

static void writer_u32(struct xpc_writer *writer, uint32_t value)
{
    unsigned char bytes[4] = {
        (unsigned char)(value & 0xff),
        (unsigned char)((value >> 8) & 0xff),
        (unsigned char)((value >> 16) & 0xff),
        (unsigned char)((value >> 24) & 0xff),
    };

    writer_bytes(writer, bytes, sizeof(bytes));
}

static void writer_u64(struct xpc_writer *writer, uint64_t value)
{
    unsigned char bytes[8];

    for (size_t i = 0; i < 8; i++) {
        bytes[i] = (unsigned char)((value >> (8 * i)) & 0xff);
    }
    writer_bytes(writer, bytes, sizeof(bytes));
}

static uint32_t writer_port(struct xpc_writer *writer, mach_port_t port)
{
    for (size_t i = 0; i < writer->port_count; i++) {
        if (writer->ports[i] == port) {
            return (uint32_t)i;
        }
    }
    if (writer->port_count == writer->port_capacity) {
        size_t capacity = writer->port_capacity ? writer->port_capacity * 2 : 4;
        mach_port_t *ports = realloc(writer->ports, capacity * sizeof(*ports));
        if (ports == NULL) {
            writer->failed = true;
            return 0;
        }
        writer->ports = ports;
        writer->port_capacity = capacity;
    }
    writer->ports[writer->port_count] = port;
    return (uint32_t)writer->port_count++;
}

static void writer_string(struct xpc_writer *writer, const char *string, size_t length)
{
    writer_u32(writer, (uint32_t)length);
    writer_bytes(writer, string, length);
}

static void encode_object(struct xpc_writer *writer, xpc_object_t object, int depth)
{
    struct _xpc_object_s *o = object;

    if (depth > XPC_SERIALIZE_MAX_DEPTH) {
        writer->failed = true;
        return;
    }
    if (o == NULL || o->type == &_xpc_type_null) {
        writer_u8(writer, XPC_TAG_NULL);
    }
    else if (o->type == &_xpc_type_bool) {
        writer_u8(writer, XPC_TAG_BOOL);
        writer_u8(writer, o->u.boolean ? 1 : 0);
    }
    else if (o->type == &_xpc_type_int64) {
        writer_u8(writer, XPC_TAG_INT64);
        writer_u64(writer, (uint64_t)o->u.i64);
    }
    else if (o->type == &_xpc_type_uint64) {
        writer_u8(writer, XPC_TAG_UINT64);
        writer_u64(writer, o->u.u64);
    }
    else if (o->type == &_xpc_type_double) {
        uint64_t bits;
        memcpy(&bits, &o->u.dbl, sizeof(bits));
        writer_u8(writer, XPC_TAG_DOUBLE);
        writer_u64(writer, bits);
    }
    else if (o->type == &_xpc_type_date) {
        writer_u8(writer, XPC_TAG_DATE);
        writer_u64(writer, (uint64_t)o->u.date);
    }
    else if (o->type == &_xpc_type_string) {
        writer_u8(writer, XPC_TAG_STRING);
        writer_string(writer, o->u.string.ptr, o->u.string.len);
    }
    else if (o->type == &_xpc_type_data) {
        writer_u8(writer, XPC_TAG_DATA);
        writer_u32(writer, (uint32_t)o->u.data.len);
        writer_bytes(writer, o->u.data.bytes, o->u.data.len);
    }
    else if (o->type == &_xpc_type_uuid) {
        writer_u8(writer, XPC_TAG_UUID);
        writer_bytes(writer, o->u.uuid, sizeof(o->u.uuid));
    }
    else if (o->type == &_xpc_type_array) {
        writer_u8(writer, XPC_TAG_ARRAY);
        writer_u32(writer, (uint32_t)o->u.array.count);
        for (size_t i = 0; i < o->u.array.count; i++) {
            encode_object(writer, o->u.array.items[i], depth + 1);
        }
    }
    else if (o->type == &_xpc_type_dictionary) {
        writer_u8(writer, XPC_TAG_DICTIONARY);
        writer_u32(writer, (uint32_t)o->u.dict.count);
        for (size_t i = 0; i < o->u.dict.count; i++) {
            const char *key = o->u.dict.entries[i].key;
            writer_string(writer, key, strlen(key));
            encode_object(writer, o->u.dict.entries[i].value, depth + 1);
        }
    }
    else if (o->type == &_xpc_type_endpoint && !xpc_object_is_foreign(o)) {
        writer_u8(writer, XPC_TAG_ENDPOINT);
        writer_u32(writer, writer_port(writer, o->u.endpoint.port));
    }
    else if (o->type == &_xpc_type_error) {
        const char *description = o->u.error_desc ? o->u.error_desc : "";
        writer_u8(writer, XPC_TAG_ERROR);
        writer_string(writer, description, strlen(description));
    }
    else {
        writer->failed = true;
    }
}

/*
 * A receiver gets the whole pages that out-of-line data lies in, so nothing else of the
 * sender may be in them. (MACH_MSG_PHYSICAL_COPY clears the rest too, but waits for room
 * in a map that all processes share.)
 */
static unsigned char *whole_pages(const unsigned char *bytes, size_t length)
{
    size_t page = (size_t)getpagesize();
    size_t size = (length + page - 1) / page * page;
    void *pages = NULL;

    if (size < length || posix_memalign(&pages, page, size) != 0) {
        return NULL;
    }
    memcpy(pages, bytes, length);
    memset((unsigned char *)pages + length, 0, size - length);
    return pages;
}

bool xpc_serialize(xpc_object_t object, uint64_t message_id, uint16_t flags,
                   struct xpc_serialized *out)
{
    struct xpc_writer writer = {0};
    struct xpc_wire_header header;

    memset(out, 0, sizeof(*out));
    writer.length = sizeof(header);
    writer_reserve(&writer, writer.length);
    encode_object(&writer, object, 0);
    if (writer.failed || writer.length - sizeof(header) > UINT32_MAX) {
        free(writer.data);
        free(writer.ports);
        return false;
    }
    memset(&header, 0, sizeof(header));
    header.magic = XPC_WIRE_MAGIC;
    header.version = XPC_WIRE_VERSION;
    header.flags = flags;
    header.body_length = (uint32_t)(writer.length - sizeof(header));
    header.port_count = (uint32_t)writer.port_count;
    header.message_id = message_id;
    memcpy(writer.data, &header, sizeof(header));
    out->data = writer.data;
    if (writer.length > XPC_INLINE_MAX || writer.port_count != 0) {
        out->data = whole_pages(writer.data, writer.length);
        free(writer.data);
        if (out->data == NULL) {
            free(writer.ports);
            return false;
        }
    }
    out->length = writer.length;
    out->ports = writer.ports;
    out->port_count = writer.port_count;
    out->port_capacity = writer.port_capacity;
    return true;
}

void xpc_serialized_dispose(struct xpc_serialized *serialized)
{
    free(serialized->data);
    free(serialized->ports);
    memset(serialized, 0, sizeof(*serialized));
}

struct xpc_reader {
    const unsigned char *data;
    size_t length;
    size_t offset;
    mach_port_t *ports;
    size_t port_count;
    bool failed;
};

static const unsigned char *reader_take(struct xpc_reader *reader, size_t length)
{
    const unsigned char *bytes;

    if (reader->failed || length > reader->length - reader->offset) {
        reader->failed = true;
        return NULL;
    }
    bytes = reader->data + reader->offset;
    reader->offset += length;
    return bytes;
}

static uint8_t reader_u8(struct xpc_reader *reader)
{
    const unsigned char *bytes = reader_take(reader, 1);

    return bytes != NULL ? bytes[0] : 0;
}

static uint32_t reader_u32(struct xpc_reader *reader)
{
    const unsigned char *bytes = reader_take(reader, 4);

    if (bytes == NULL) {
        return 0;
    }
    return (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8) | ((uint32_t)bytes[2] << 16) |
           ((uint32_t)bytes[3] << 24);
}

static uint64_t reader_u64(struct xpc_reader *reader)
{
    const unsigned char *bytes = reader_take(reader, 8);
    uint64_t value = 0;

    if (bytes == NULL) {
        return 0;
    }
    for (size_t i = 0; i < 8; i++) {
        value |= (uint64_t)bytes[i] << (8 * i);
    }
    return value;
}

static xpc_object_t decode_object(struct xpc_reader *reader, int depth);

static xpc_object_t decode_tagged(struct xpc_reader *reader, uint8_t tag, int depth)
{
    struct _xpc_object_s *object = NULL;

    if (depth > XPC_SERIALIZE_MAX_DEPTH) {
        reader->failed = true;
        return NULL;
    }
    switch (tag) {
    case XPC_TAG_NULL:
        return xpc_retain(xpc_object_null());
    case XPC_TAG_BOOL:
        return xpc_bool_create(reader_u8(reader) != 0);
    case XPC_TAG_INT64:
        return xpc_int64_create((int64_t)reader_u64(reader));
    case XPC_TAG_UINT64:
        return xpc_uint64_create(reader_u64(reader));
    case XPC_TAG_DOUBLE: {
        uint64_t bits = reader_u64(reader);
        double value;
        memcpy(&value, &bits, sizeof(value));
        return xpc_double_create(value);
    }
    case XPC_TAG_DATE:
        return xpc_date_create((int64_t)reader_u64(reader));
    case XPC_TAG_STRING: {
        uint32_t length = reader_u32(reader);
        const unsigned char *bytes = reader_take(reader, length);
        char *string;
        xpc_object_t made;

        if (bytes == NULL) {
            return NULL;
        }
        string = xpc_strndup((const char *)bytes, length);
        made = xpc_string_create_owned(string);
        if (made == NULL) {
            /* Without the object nobody owns the copy. */
            free(string);
        }
        return made;
    }
    case XPC_TAG_DATA: {
        uint32_t length = reader_u32(reader);
        const unsigned char *bytes = reader_take(reader, length);
        if (bytes == NULL) {
            return NULL;
        }
        return xpc_data_create(bytes, length);
    }
    case XPC_TAG_UUID: {
        const unsigned char *bytes = reader_take(reader, 16);
        if (bytes == NULL) {
            return NULL;
        }
        return xpc_uuid_create(bytes);
    }
    case XPC_TAG_ARRAY: {
        uint32_t count = reader_u32(reader);
        xpc_object_t array = xpc_array_create_empty();
        if (array == NULL) {
            return NULL;
        }
        for (uint32_t i = 0; i < count; i++) {
            uint8_t item_tag = reader_u8(reader);
            xpc_object_t item = reader->failed ? NULL : decode_tagged(reader, item_tag, depth + 1);
            /* Without memory for an item or for its place there is no array: not a shorter one. */
            if (!reader->failed && item != NULL) {
                xpc_array_append_value(array, item);
            }
            xpc_release(item);
            if (reader->failed || item == NULL || xpc_array_get_count(array) != (size_t)i + 1) {
                xpc_release(array);
                return NULL;
            }
        }
        return array;
    }
    case XPC_TAG_DICTIONARY: {
        uint32_t count = reader_u32(reader);
        xpc_object_t dict = xpc_dictionary_create(NULL, NULL, 0);
        if (dict == NULL) {
            return NULL;
        }
        for (uint32_t i = 0; i < count; i++) {
            uint32_t key_length = reader_u32(reader);
            const unsigned char *key_bytes = reader_take(reader, key_length);
            if (reader->failed || key_bytes == NULL) {
                xpc_release(dict);
                return NULL;
            }
            char *key = xpc_strndup((const char *)key_bytes, key_length);
            uint8_t value_tag = reader_u8(reader);
            xpc_object_t value =
                reader->failed ? NULL : decode_tagged(reader, value_tag, depth + 1);
            size_t before = xpc_dictionary_get_count(dict);
            bool kept;

            /* The same for an entry: one that cannot be kept is not left out. */
            if (key == NULL || value == NULL || reader->failed) {
                free(key);
                xpc_release(value);
                xpc_release(dict);
                return NULL;
            }
            xpc_dictionary_set_value(dict, key, value);
            /* One more, or a key that came twice and has the later value. */
            kept = xpc_dictionary_get_count(dict) == before + 1 ||
                   xpc_dictionary_get_value(dict, key) == value;
            free(key);
            xpc_release(value);
            if (!kept) {
                xpc_release(dict);
                return NULL;
            }
        }
        return dict;
    }
    case XPC_TAG_ENDPOINT: {
        uint32_t index = reader_u32(reader);
        if (reader->failed || index >= reader->port_count ||
            reader->ports[index] == MACH_PORT_NULL) {
            reader->failed = true;
            return NULL;
        }
        object = xpc_object_alloc(&_xpc_type_endpoint);
        if (object == NULL) {
            return NULL;
        }
        /* A reference of its own: two endpoints may name one port, and the
         * caller releases the message's. A listener that is gone leaves an
         * endpoint nothing can connect to. */
        object->u.endpoint.port = reader->ports[index];
        if (!MACH_PORT_VALID(object->u.endpoint.port) ||
            mach_port_mod_refs(mach_task_self(), object->u.endpoint.port, MACH_PORT_RIGHT_SEND,
                               1) != KERN_SUCCESS) {
            object->u.endpoint.port = MACH_PORT_DEAD;
        }
        return object;
    }
    case XPC_TAG_ERROR: {
        uint32_t length = reader_u32(reader);
        const unsigned char *bytes = reader_take(reader, length);
        if (bytes == NULL) {
            return NULL;
        }
        object = xpc_object_alloc(&_xpc_type_error);
        if (object != NULL) {
            object->u.error_desc = xpc_strndup((const char *)bytes, length);
            if (object->u.error_desc == NULL) {
                xpc_release(object);
                return NULL;
            }
        }
        return object;
    }
    default:
        reader->failed = true;
        return NULL;
    }
}

static xpc_object_t decode_object(struct xpc_reader *reader, int depth)
{
    uint8_t tag = reader_u8(reader);

    if (reader->failed) {
        return NULL;
    }
    return decode_tagged(reader, tag, depth);
}

xpc_object_t xpc_deserialize(const unsigned char *data, size_t length, mach_port_t *ports,
                             size_t port_count)
{
    struct xpc_reader reader = {
        .data = data,
        .length = length,
        .offset = 0,
        .ports = ports,
        .port_count = port_count,
        .failed = false,
    };
    xpc_object_t object = decode_object(&reader, 0);

    if (reader.failed || reader.offset != reader.length) {
        xpc_release(object);
        return NULL;
    }
    return object;
}
