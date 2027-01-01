/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The wire format of libxpc for control messages (control_wire.h). The reader
 * is stricter than libxpc's where two readings are possible: no key twice in the
 * top dictionary, no NUL in a string, no bool but 0 and 1, and no ports.
 */

#include "control_wire.h"

#include <errno.h>
#include <string.h>

#define WIRE_MAGIC 0x57435058u
#define WIRE_VERSION 2u
#define WIRE_FLAG_REQUEST 0x1u
#define WIRE_FLAG_REPLY 0x2u
#define WIRE_HEADER 24u

enum wire_tag {
    TAG_NULL = 0,
    TAG_BOOL = 1,
    TAG_INT64 = 2,
    TAG_UINT64 = 3,
    TAG_DOUBLE = 4,
    TAG_DATE = 5,
    TAG_STRING = 6,
    TAG_DATA = 7,
    TAG_UUID = 8,
    TAG_ARRAY = 9,
    TAG_DICTIONARY = 10,
    TAG_ENDPOINT = 11,
    TAG_ERROR = 12,
};

/* Tag, count and length fields that come before what they describe. */
#define COUNT_SIZE 4u
#define CONTAINER_SIZE (1u + COUNT_SIZE)

static uint32_t load_u32(const unsigned char *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t load_u64(const unsigned char *p)
{
    return (uint64_t)load_u32(p) | ((uint64_t)load_u32(p + 4) << 32);
}

static void store_u32(unsigned char *p, uint32_t value)
{
    for (size_t i = 0; i < 4; i++) {
        p[i] = (unsigned char)(value >> (8 * i));
    }
}

static void store_u64(unsigned char *p, uint64_t value)
{
    store_u32(p, (uint32_t)value);
    store_u32(p + 4, (uint32_t)(value >> 32));
}

/* ---- reading ---- */

struct reader {
    const unsigned char *bytes;
    size_t length;
    size_t offset;
    size_t values; /* those in the containers met so far */
};

struct field {
    uint8_t tag;
    const unsigned char *bytes; /* what follows the tag, or the length */
    size_t length;
};

static const unsigned char *take(struct reader *r, size_t length)
{
    const unsigned char *bytes = r->bytes + r->offset;

    if (length > r->length - r->offset) {
        return NULL;
    }
    r->offset += length;
    return bytes;
}

/* A length and that many bytes. */
static const unsigned char *take_counted(struct reader *r, size_t *length)
{
    const unsigned char *count = take(r, COUNT_SIZE);

    if (count == NULL) {
        return NULL;
    }
    *length = load_u32(count);
    return take(r, *length);
}

static bool take_text(struct reader *r, struct field *text)
{
    text->bytes = take_counted(r, &text->length);
    return text->bytes != NULL && memchr(text->bytes, '\0', text->length) == NULL;
}

/*
 * One value but for the insides of a container, whose count is set. A count that
 * the bytes left cannot hold is refused here, before anybody loops over it.
 */
static int take_value(struct reader *r, struct field *value, uint32_t *count)
{
    const unsigned char *tag = take(r, 1);
    size_t smallest;

    *count = 0;
    if (tag == NULL) {
        return EPROTO;
    }
    value->tag = *tag;
    value->length = 0;
    switch (value->tag) {
    case TAG_NULL:
        value->bytes = tag;
        return 0;
    case TAG_BOOL:
        value->length = 1;
        value->bytes = take(r, 1);
        return value->bytes != NULL && *value->bytes <= 1 ? 0 : EPROTO;
    case TAG_INT64:
    case TAG_UINT64:
    case TAG_DOUBLE:
    case TAG_DATE:
        value->length = 8;
        value->bytes = take(r, 8);
        return value->bytes != NULL ? 0 : EPROTO;
    case TAG_UUID:
        value->length = 16;
        value->bytes = take(r, 16);
        return value->bytes != NULL ? 0 : EPROTO;
    case TAG_DATA:
        value->bytes = take_counted(r, &value->length);
        return value->bytes != NULL ? 0 : EPROTO;
    case TAG_STRING:
    case TAG_ERROR:
        return take_text(r, value) ? 0 : EPROTO;
    case TAG_ARRAY:
    case TAG_DICTIONARY:
        value->bytes = take(r, COUNT_SIZE);
        if (value->bytes == NULL) {
            return EPROTO;
        }
        *count = load_u32(value->bytes);
        /* An array's null is a tag; a dictionary's has an empty key as well. */
        smallest = value->tag == TAG_ARRAY ? 1 : COUNT_SIZE + 1;
        if (*count > (r->length - r->offset) / smallest) {
            return EPROTO;
        }
        if (*count > CONTROL_VALUES_MAX - r->values) {
            return EMSGSIZE;
        }
        r->values += *count;
        return 0;
    default:
        /* An endpoint is a port, and a control message has none. */
        return EPROTO;
    }
}

/* A value with all that is in it. depth is the number of containers around it. */
static int walk_value(struct reader *r, struct field *value, unsigned depth)
{
    struct {
        uint32_t left;
        bool dictionary;
    } open[CONTROL_DEPTH_MAX];
    unsigned nopen = 0;
    struct field current;

    for (bool first = true;; first = false) {
        uint32_t count;
        int error;

        while (nopen > 0 && open[nopen - 1].left == 0) {
            nopen--;
        }
        if (!first) {
            struct field key;

            if (nopen == 0) {
                return 0;
            }
            open[nopen - 1].left--;
            if (open[nopen - 1].dictionary && !take_text(r, &key)) {
                return EPROTO;
            }
        }
        error = take_value(r, first ? value : &current, &count);
        if (error != 0) {
            return error;
        }
        if (first) {
            current = *value;
        }
        if (current.tag == TAG_ARRAY || current.tag == TAG_DICTIONARY) {
            if (depth + nopen >= CONTROL_DEPTH_MAX) {
                return EMSGSIZE;
            }
            open[nopen].left = count;
            open[nopen].dictionary = current.tag == TAG_DICTIONARY;
            nopen++;
        }
    }
}

/* By length first, so that only keys of one length are ever compared byte by byte. */
static int compare_keys(const unsigned char *body, uint32_t a, uint32_t b)
{
    uint32_t la = load_u32(body + a);
    uint32_t lb = load_u32(body + b);

    if (la != lb) {
        return la < lb ? -1 : 1;
    }
    return memcmp(body + a + COUNT_SIZE, body + b + COUNT_SIZE, la);
}

static void sift_down(const unsigned char *body, uint32_t *keys, size_t root, size_t count)
{
    for (;;) {
        size_t child = 2 * root + 1;
        uint32_t swap;

        if (child >= count) {
            return;
        }
        if (child + 1 < count && compare_keys(body, keys[child], keys[child + 1]) < 0) {
            child++;
        }
        if (compare_keys(body, keys[root], keys[child]) >= 0) {
            return;
        }
        swap = keys[root];
        keys[root] = keys[child];
        keys[child] = swap;
        root = child;
    }
}

/*
 * Heap sort, then neighbours: n log n whatever the keys are. A hash table would
 * leave it to the sender how many keys fall together, and needs memory as well.
 */
static bool has_equal_keys(const unsigned char *body, uint32_t *keys, size_t count)
{
    for (size_t i = count / 2; i > 0; i--) {
        sift_down(body, keys, i - 1, count);
    }
    for (size_t end = count; end > 1; end--) {
        uint32_t largest = keys[0];

        keys[0] = keys[end - 1];
        keys[end - 1] = largest;
        sift_down(body, keys, 0, end - 1);
        if (end < count && compare_keys(body, keys[end - 1], keys[end]) == 0) {
            return true;
        }
    }
    return count > 1 && compare_keys(body, keys[0], keys[1]) == 0;
}

/*
 * Once the header is that of a request, view->body and message_id are set even
 * if the rest is refused, so that the caller can say why.
 */
int control_view_init(struct control_view *view, const unsigned char *bytes, size_t length)
{
    uint32_t keys[CONTROL_VALUES_MAX]; /* 32 KB: launchd has one thread and its full stack */
    struct reader r = {0};
    struct field top;
    uint32_t count;
    int error;

    memset(view, 0, sizeof(*view));
    if (bytes == NULL || length < WIRE_HEADER || load_u32(bytes) != WIRE_MAGIC ||
        load_u32(bytes + 4) != (WIRE_VERSION | WIRE_FLAG_REQUEST << 16)) {
        return EPROTO;
    }
    view->body = bytes + WIRE_HEADER;
    view->message_id = load_u64(bytes + 16);
    if (length > CONTROL_REQUEST_MAX) {
        return EMSGSIZE;
    }
    if (load_u32(bytes + 8) != length - WIRE_HEADER || load_u32(bytes + 12) != 0) {
        return EPROTO;
    }
    r.bytes = view->body;
    r.length = length - WIRE_HEADER;
    error = take_value(&r, &top, &count);
    if (error != 0) {
        return error;
    }
    if (top.tag != TAG_DICTIONARY) {
        return EPROTO;
    }
    for (uint32_t i = 0; i < count; i++) {
        struct field key;
        struct field value;

        keys[i] = (uint32_t)r.offset;
        if (!take_text(&r, &key)) {
            return EPROTO;
        }
        error = walk_value(&r, &value, 1);
        if (error != 0) {
            return error;
        }
    }
    if (r.offset != r.length || has_equal_keys(r.bytes, keys, count)) {
        return EPROTO;
    }
    view->length = r.length;
    return 0;
}

/* 0 when the key has a value of this type. */
static int find(const struct control_view *view, const char *key, enum wire_tag tag,
                struct field *value)
{
    struct reader r = {.bytes = view->body, .length = view->length};
    size_t key_length = strlen(key);
    struct field name;
    uint32_t count;

    if (view->length == 0 || take_value(&r, &name, &count) != 0) {
        return ENOENT;
    }
    for (uint32_t i = 0; i < count; i++) {
        if (!take_text(&r, &name) || walk_value(&r, value, 1) != 0) {
            return ENOENT;
        }
        if (name.length == key_length && memcmp(name.bytes, key, key_length) == 0) {
            return value->tag == tag ? 0 : EINVAL;
        }
    }
    return ENOENT;
}

int control_get_string(const struct control_view *view, const char *key, char *out, size_t size)
{
    struct field value;
    int error = find(view, key, TAG_STRING, &value);

    if (error != 0) {
        return error;
    }
    if (value.length >= size) {
        return E2BIG;
    }
    memcpy(out, value.bytes, value.length);
    out[value.length] = '\0';
    return 0;
}

int control_get_int64(const struct control_view *view, const char *key, int64_t *out)
{
    struct field value;
    int error = find(view, key, TAG_INT64, &value);

    if (error == 0) {
        *out = (int64_t)load_u64(value.bytes);
    }
    return error;
}

int control_get_uint64(const struct control_view *view, const char *key, uint64_t *out)
{
    struct field value;
    int error = find(view, key, TAG_UINT64, &value);

    if (error == 0) {
        *out = load_u64(value.bytes);
    }
    return error;
}

int control_get_bool(const struct control_view *view, const char *key, bool *out)
{
    struct field value;
    int error = find(view, key, TAG_BOOL, &value);

    if (error == 0) {
        *out = *value.bytes != 0;
    }
    return error;
}

int control_get_data(const struct control_view *view, const char *key, const unsigned char **bytes,
                     size_t *length)
{
    struct field value;
    int error = find(view, key, TAG_DATA, &value);

    if (error == 0) {
        *bytes = value.bytes;
        *length = value.length;
    }
    return error;
}

/* ---- writing ---- */

/* Makes room for extra bytes, or sets the error and leaves all as it was. */
static bool reserve(struct control_writer *w, size_t extra)
{
    size_t capacity = w->capacity != 0 ? w->capacity : 256;
    unsigned char *bytes;

    if (w->error != 0) {
        return false;
    }
    if (extra > CONTROL_REPLY_MAX - w->length) {
        w->error = E2BIG;
        return false;
    }
    if (w->length + extra <= w->capacity) {
        return true;
    }
    while (capacity < w->length + extra) {
        capacity *= 2;
    }
    bytes = w->mem.realloc(w->mem.ctx, w->bytes, capacity);
    if (bytes == NULL) {
        w->error = ENOMEM;
        return false;
    }
    w->bytes = bytes;
    w->capacity = capacity;
    return true;
}

/*
 * The key and tag of a value with size bytes, which the caller fills in, or NULL.
 * The count of the open container goes up at once, so the bytes are whole after
 * every call.
 */
static unsigned char *put_value(struct control_writer *w, const char *key, enum wire_tag tag,
                                size_t size)
{
    size_t key_size = 0;
    size_t open;
    unsigned char *p;

    if (w->error != 0) {
        return NULL;
    }
    open = w->counts[w->depth - 1];
    if ((w->bytes[open - 1] == TAG_DICTIONARY) != (key != NULL)) {
        w->error = EINVAL;
        return NULL;
    }
    if (key != NULL) {
        key_size = strlen(key);
        if (key_size > CONTROL_REPLY_MAX) {
            w->error = E2BIG;
            return NULL;
        }
        key_size += COUNT_SIZE;
    }
    if (size > CONTROL_REPLY_MAX || !reserve(w, key_size + 1 + size)) {
        w->error = w->error != 0 ? w->error : E2BIG;
        return NULL;
    }
    p = w->bytes + w->length;
    if (key != NULL) {
        store_u32(p, (uint32_t)(key_size - COUNT_SIZE));
        memcpy(p + COUNT_SIZE, key, key_size - COUNT_SIZE);
        p += key_size;
    }
    *p++ = (unsigned char)tag;
    w->length += key_size + 1 + size;
    store_u32(w->bytes + open, load_u32(w->bytes + open) + 1);
    return p;
}

void control_writer_init(struct control_writer *w, const struct alloc *mem)
{
    memset(w, 0, sizeof(*w));
    w->mem = *mem;
    if (!reserve(w, WIRE_HEADER + CONTAINER_SIZE)) {
        return;
    }
    memset(w->bytes, 0, WIRE_HEADER + CONTAINER_SIZE);
    w->bytes[WIRE_HEADER] = TAG_DICTIONARY;
    w->length = WIRE_HEADER + CONTAINER_SIZE;
    w->counts[0] = WIRE_HEADER + 1;
    w->depth = 1;
}

void control_put_string(struct control_writer *w, const char *key, const char *value)
{
    size_t length = strlen(value);
    unsigned char *p = put_value(w, key, TAG_STRING, COUNT_SIZE + length);

    if (p != NULL) {
        store_u32(p, (uint32_t)length);
        memcpy(p + COUNT_SIZE, value, length);
    }
}

void control_put_int64(struct control_writer *w, const char *key, int64_t value)
{
    unsigned char *p = put_value(w, key, TAG_INT64, 8);

    if (p != NULL) {
        store_u64(p, (uint64_t)value);
    }
}

void control_put_uint64(struct control_writer *w, const char *key, uint64_t value)
{
    unsigned char *p = put_value(w, key, TAG_UINT64, 8);

    if (p != NULL) {
        store_u64(p, value);
    }
}

void control_put_bool(struct control_writer *w, const char *key, bool value)
{
    unsigned char *p = put_value(w, key, TAG_BOOL, 1);

    if (p != NULL) {
        *p = value ? 1 : 0;
    }
}

static void open_container(struct control_writer *w, const char *key, enum wire_tag tag)
{
    unsigned char *p;

    if (w->error == 0 && w->depth == CONTROL_DEPTH_MAX) {
        w->error = E2BIG;
    }
    p = put_value(w, key, tag, COUNT_SIZE);
    if (p != NULL) {
        store_u32(p, 0);
        w->counts[w->depth++] = (size_t)(p - w->bytes);
    }
}

void control_open_dictionary(struct control_writer *w, const char *key)
{
    open_container(w, key, TAG_DICTIONARY);
}

void control_open_array(struct control_writer *w, const char *key)
{
    open_container(w, key, TAG_ARRAY);
}

void control_close(struct control_writer *w)
{
    if (w->error == 0 && w->depth > 1) {
        w->depth--;
    }
}

/* A mark is good while the container that was open then has not been closed. */
struct control_mark control_mark(const struct control_writer *w)
{
    struct control_mark mark = {.length = w->length, .depth = w->depth};

    if (w->depth > 0) {
        mark.count = load_u32(w->bytes + w->counts[w->depth - 1]);
    }
    return mark;
}

void control_rewind(struct control_writer *w, struct control_mark mark)
{
    if ((w->error != 0 && w->error != E2BIG) || mark.depth == 0) {
        return;
    }
    w->error = 0;
    w->length = mark.length;
    w->depth = mark.depth;
    store_u32(w->bytes + w->counts[w->depth - 1], mark.count);
}

int control_writer_finish(struct control_writer *w, uint64_t message_id, unsigned char **bytes,
                          size_t *length)
{
    *bytes = NULL;
    *length = 0;
    if (w->error != 0) {
        int error = w->error;

        control_writer_dispose(w);
        return error;
    }
    store_u32(w->bytes, WIRE_MAGIC);
    store_u32(w->bytes + 4, WIRE_VERSION | WIRE_FLAG_REPLY << 16);
    store_u32(w->bytes + 8, (uint32_t)(w->length - WIRE_HEADER));
    store_u32(w->bytes + 12, 0);
    store_u64(w->bytes + 16, message_id);
    *bytes = w->bytes;
    *length = w->length;
    w->bytes = NULL;
    control_writer_dispose(w);
    return 0;
}

void control_writer_dispose(struct control_writer *w)
{
    if (w->bytes != NULL) {
        w->mem.free(w->mem.ctx, w->bytes);
    }
    memset(w, 0, sizeof(*w));
    w->error = EINVAL; /* nothing can be written to it any more */
}
