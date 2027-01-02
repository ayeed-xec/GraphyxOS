/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The wire format of libxpc for control messages (control_wire.h). The reader
 * is stricter than libxpc's where two readings are possible: no key twice in the
 * top dictionary, no NUL in a string, no bool but 0 and 1, and no ports.
 */

#include "control_wire.h"

#include "launchd.h"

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

/* What a plain value may be long, so that a place in it and a dictionary of it fit 16 bits. */
#define PLAIN_BYTES_MAX 65535u

/*
 * The keys of a plain value, for plain_keys_twice: each as the number of its dictionary in
 * the upper half and the place of its length in the lower one. There are no more than
 * CONTROL_VALUES_MAX, which take_value sees to.
 */
struct plain_keys {
    uint32_t *keys;
    size_t count;
    uint32_t dictionaries;
};

/*
 * A value with all that is in it. depth is the number of containers around it, limit how
 * many there may be with its own. plain: nothing in it but what launchd may keep, and its
 * keys are written down.
 */
static int walk(struct reader *r, struct field *value, unsigned depth, unsigned limit,
                struct plain_keys *plain)
{
    struct {
        uint32_t left;
        uint32_t id;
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
            if (open[nopen - 1].dictionary) {
                size_t at = r->offset;

                if (!take_text(r, &key)) {
                    return EPROTO;
                }
                if (plain != NULL) {
                    plain->keys[plain->count++] = open[nopen - 1].id << 16 | (uint32_t)at;
                }
            }
        }
        error = take_value(r, first ? value : &current, &count);
        if (error != 0) {
            return error;
        }
        if (first) {
            current = *value;
        }
        if (plain != NULL && current.tag == TAG_ERROR) {
            return EINVAL;
        }
        if (current.tag == TAG_ARRAY || current.tag == TAG_DICTIONARY) {
            if (depth + nopen >= limit) {
                return EMSGSIZE;
            }
            open[nopen].left = count;
            open[nopen].id = plain != NULL ? plain->dictionaries++ : 0;
            open[nopen].dictionary = current.tag == TAG_DICTIONARY;
            nopen++;
        }
    }
}

static int walk_value(struct reader *r, struct field *value, unsigned depth)
{
    return walk(r, value, depth, CONTROL_DEPTH_MAX, NULL);
}

typedef int compare_keys_t(const unsigned char *body, uint32_t a, uint32_t b);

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

/* The keys of struct plain_keys: by dictionary first, so that only its own keys meet. */
static int compare_plain_keys(const unsigned char *body, uint32_t a, uint32_t b)
{
    if (a >> 16 != b >> 16) {
        return a >> 16 < b >> 16 ? -1 : 1;
    }
    return compare_keys(body, a & 0xffffu, b & 0xffffu);
}

static void sift_down(const unsigned char *body, compare_keys_t *compare, uint32_t *keys,
                      size_t root, size_t count)
{
    for (;;) {
        size_t child = 2 * root + 1;
        uint32_t swap;

        if (child >= count) {
            return;
        }
        if (child + 1 < count && compare(body, keys[child], keys[child + 1]) < 0) {
            child++;
        }
        if (compare(body, keys[root], keys[child]) >= 0) {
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
static bool has_equal_keys(const unsigned char *body, compare_keys_t *compare, uint32_t *keys,
                           size_t count)
{
    for (size_t i = count / 2; i > 0; i--) {
        sift_down(body, compare, keys, i - 1, count);
    }
    for (size_t end = count; end > 1; end--) {
        uint32_t largest = keys[0];

        keys[0] = keys[end - 1];
        keys[end - 1] = largest;
        sift_down(body, compare, keys, 0, end - 1);
        if (end < count && compare(body, keys[end - 1], keys[end]) == 0) {
            return true;
        }
    }
    return count > 1 && compare(body, keys[0], keys[1]) == 0;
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
    if (r.offset != r.length || has_equal_keys(r.bytes, compare_keys, keys, count)) {
        return EPROTO;
    }
    view->length = r.length;
    return 0;
}

/* 0 when the key has a value of this type. whole: the value from its tag to its end. */
static int find_whole(const struct control_view *view, const char *key, enum wire_tag tag,
                      struct field *value, struct field *whole)
{
    struct reader r = {.bytes = view->body, .length = view->length};
    size_t key_length = strlen(key);
    struct field name;
    uint32_t count;

    if (view->length == 0 || take_value(&r, &name, &count) != 0) {
        return ENOENT;
    }
    for (uint32_t i = 0; i < count; i++) {
        size_t start;

        if (!take_text(&r, &name)) {
            return ENOENT;
        }
        start = r.offset;
        if (walk_value(&r, value, 1) != 0) {
            return ENOENT;
        }
        if (name.length == key_length && memcmp(name.bytes, key, key_length) == 0) {
            if (whole != NULL) {
                whole->tag = value->tag;
                whole->bytes = r.bytes + start;
                whole->length = r.offset - start;
            }
            return value->tag == tag ? 0 : EINVAL;
        }
    }
    return ENOENT;
}

static int find(const struct control_view *view, const char *key, enum wire_tag tag,
                struct field *value)
{
    return find_whole(view, key, tag, value, NULL);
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

/* ---- plain values ---- */

/* A plain value is put into a dictionary of a reply, so it has one level less. */
static unsigned plain_limit(unsigned depth)
{
    return depth < CONTROL_DEPTH_MAX - 1 ? depth : CONTROL_DEPTH_MAX - 1;
}

/*
 * One walk over the bytes writes down every key with the number of its dictionary, and one
 * heap sort brings the keys of each dictionary together: n log n for n keys, whatever they
 * are and however deep, and no memory but the stack. A key takes five bytes at least, so
 * the 4096 bytes of a descriptor hold 819 of them; the bounded decoder allows no more than
 * CONTROL_VALUES_MAX in any value, which is what the 32 KB here are for, as in
 * control_view_init.
 */
int control_check_plain(const unsigned char *bytes, size_t length, unsigned depth, size_t cap)
{
    uint32_t keys[CONTROL_VALUES_MAX];
    struct plain_keys plain = {.keys = keys};
    struct reader r = {.bytes = bytes, .length = length};
    struct field value;

    if (bytes == NULL || length == 0) {
        return EINVAL;
    }
    if (length > cap || length > PLAIN_BYTES_MAX) {
        return E2BIG;
    }
    if (walk(&r, &value, 0, plain_limit(depth), &plain) != 0 || value.tag != TAG_DICTIONARY ||
        r.offset != r.length || has_equal_keys(bytes, compare_plain_keys, keys, plain.count)) {
        return EINVAL;
    }
    return 0;
}

int control_get_plain(const struct control_view *view, const char *key, unsigned depth, size_t cap,
                      const unsigned char **bytes, size_t *length)
{
    struct field value;
    struct field whole;
    int error = find_whole(view, key, TAG_DICTIONARY, &value, &whole);

    if (error == 0) {
        error = control_check_plain(whole.bytes, whole.length, depth, cap);
    }
    if (error == 0) {
        *bytes = whole.bytes;
        *length = whole.length;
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

void control_put_plain(struct control_writer *w, const char *key, const unsigned char *bytes,
                       size_t length)
{
    unsigned char *p;

    if (w->error == 0 && (bytes == NULL || length < CONTAINER_SIZE || bytes[0] != TAG_DICTIONARY)) {
        w->error = EINVAL;
    }
    p = put_value(w, key, TAG_DICTIONARY, w->error == 0 ? length - 1 : 0);
    if (p != NULL) {
        memcpy(p, bytes + 1, length - 1);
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

/* ---- property lists ---- */

/* Counts what a value takes, and writes it when there is a place. */
struct plain_writer {
    unsigned char *out; /* NULL: only the length is wanted */
    size_t length;
    size_t cap;
    size_t values;
};

static bool plain_room(struct plain_writer *w, size_t size)
{
    return size <= w->cap - w->length;
}

static bool plain_bytes(struct plain_writer *w, const void *bytes, size_t size)
{
    if (!plain_room(w, size)) {
        return false;
    }
    if (w->out != NULL && size != 0) {
        memcpy(w->out + w->length, bytes, size);
    }
    w->length += size;
    return true;
}

static bool plain_u32(struct plain_writer *w, uint32_t value)
{
    unsigned char bytes[4];

    store_u32(bytes, value);
    return plain_bytes(w, bytes, sizeof(bytes));
}

static bool plain_u64(struct plain_writer *w, uint64_t value)
{
    unsigned char bytes[8];

    store_u64(bytes, value);
    return plain_bytes(w, bytes, sizeof(bytes));
}

static bool plain_tag(struct plain_writer *w, enum wire_tag tag)
{
    unsigned char byte = (unsigned char)tag;

    return plain_bytes(w, &byte, 1);
}

/* A length and that many bytes. The length fits, because cap does. */
static bool plain_counted(struct plain_writer *w, const void *bytes, size_t size)
{
    return plain_room(w, size) && plain_u32(w, (uint32_t)size) && plain_bytes(w, bytes, size);
}

/* Nanoseconds since 1970 from seconds since 2001, as libxpc has a date. */
static bool date_of(double seconds, int64_t *out)
{
    static const double limit = 9.2e18;
    double ns;

    if (seconds != seconds) {
        return false;
    }
    ns = (seconds + 978307200.0) * 1e9;
    *out = ns >= limit ? INT64_MAX : ns <= -limit ? INT64_MIN : (int64_t)ns;
    return true;
}

/* 0, EINVAL, or E2BIG when it does not fit w->cap. No recursion: the depth is the list's. */
static int plain_of_plist(struct plain_writer *w, const struct plist *dict, unsigned limit)
{
    struct {
        const struct plist *node;
        size_t next;
    } open[CONTROL_DEPTH_MAX];
    unsigned nopen = 0;

    if (dict == NULL || dict->type != PLIST_DICT || limit == 0) {
        return EINVAL;
    }
    if (!plain_tag(w, TAG_DICTIONARY) || !plain_room(w, dict->u.dict.count) ||
        !plain_u32(w, (uint32_t)dict->u.dict.count)) {
        return E2BIG;
    }
    open[nopen].node = dict;
    open[nopen].next = 0;
    nopen++;
    while (nopen > 0) {
        const struct plist *node = open[nopen - 1].node;
        bool dictionary = node->type == PLIST_DICT;
        size_t count = dictionary ? node->u.dict.count : node->u.array.count;
        size_t i = open[nopen - 1].next;
        const struct plist *value;
        int64_t date;
        uint64_t bits;
        bool fits;

        if (i == count) {
            nopen--;
            continue;
        }
        open[nopen - 1].next++;
        if (w->values == CONTROL_VALUES_MAX) {
            return E2BIG;
        }
        w->values++;
        value = dictionary ? node->u.dict.values[i] : node->u.array.items[i];
        if (value == NULL || (dictionary && node->u.dict.keys[i] == NULL)) {
            return EINVAL;
        }
        if (dictionary && !plain_counted(w, node->u.dict.keys[i], strlen(node->u.dict.keys[i]))) {
            return E2BIG;
        }
        switch (value->type) {
        case PLIST_DICT:
        case PLIST_ARRAY:
            if (nopen == limit) {
                return EINVAL;
            }
            count = value->type == PLIST_DICT ? value->u.dict.count : value->u.array.count;
            /* Each of them takes a byte at least. */
            fits = plain_tag(w, value->type == PLIST_DICT ? TAG_DICTIONARY : TAG_ARRAY) &&
                   plain_room(w, count) && plain_u32(w, (uint32_t)count);
            open[nopen].node = value;
            open[nopen].next = 0;
            nopen++;
            break;
        case PLIST_STRING:
            if (value->u.string.len != 0 &&
                memchr(value->u.string.bytes, '\0', value->u.string.len) != NULL) {
                return EINVAL;
            }
            fits = plain_tag(w, TAG_STRING) &&
                   plain_counted(w, value->u.string.bytes, value->u.string.len);
            break;
        case PLIST_INTEGER:
            fits = plain_tag(w, TAG_INT64) && plain_u64(w, (uint64_t)value->u.integer);
            break;
        case PLIST_REAL:
            memcpy(&bits, &value->u.real, sizeof(bits));
            fits = plain_tag(w, TAG_DOUBLE) && plain_u64(w, bits);
            break;
        case PLIST_BOOL:
            fits = plain_tag(w, TAG_BOOL) && plain_bytes(w, value->u.boolean ? "\1" : "\0", 1);
            break;
        case PLIST_DATA:
            fits =
                plain_tag(w, TAG_DATA) && plain_counted(w, value->u.data.bytes, value->u.data.len);
            break;
        case PLIST_DATE:
            if (!date_of(value->u.date, &date)) {
                return EINVAL;
            }
            fits = plain_tag(w, TAG_DATE) && plain_u64(w, (uint64_t)date);
            break;
        default:
            return EINVAL;
        }
        if (!fits) {
            return E2BIG;
        }
    }
    return 0;
}

int control_encode_plist(const struct alloc *mem, const struct plist *dict, unsigned depth,
                         size_t cap, unsigned char **bytes, size_t *length)
{
    struct plain_writer w = {.cap = cap};
    int error = plain_of_plist(&w, dict, plain_limit(depth));
    unsigned char *out;

    *bytes = NULL;
    *length = 0;
    if (error != 0) {
        return error;
    }
    out = mem->alloc(mem->ctx, w.length);
    if (out == NULL) {
        return ENOMEM;
    }
    w.out = out;
    w.length = 0;
    w.values = 0;
    (void)plain_of_plist(&w, dict, plain_limit(depth));
    *bytes = out;
    *length = w.length;
    return 0;
}
