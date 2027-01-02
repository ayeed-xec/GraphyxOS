/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "jobwire.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define JOBWIRE_MAGIC0 'J'
#define JOBWIRE_MAGIC1 'O'
#define JOBWIRE_MAGIC2 'B'
#define JOBWIRE_MAGIC3 '1'

enum jobwire_tag {
    TAG_END = 0,
    TAG_PROGRAM = 1,
    TAG_ARG = 2,
    TAG_ENV = 3,
    TAG_ROOT = 4,
    TAG_WORKING = 5,
    TAG_UMASK = 6,
    TAG_UID = 7,
    TAG_GID = 8,
    TAG_INIT_GROUPS = 9,
    TAG_USER_NAME = 10,
    TAG_STDIN = 11,
    TAG_STDOUT = 12,
    TAG_STDERR = 13,
    TAG_LIMIT = 14,
    TAG_NICE = 15,
    TAG_GROUPS = 16,
    TAG_BUNDLE = 17,
    TAG_SERVICE = 18,
    TAG_CLIENT = 19,
    TAG_FOR_USER = 20,
    TAG_LOW_IO = 21,
    TAG_LOW_BACKGROUND_IO = 22,
    TAG_TRANSACTIONS = 23,
};

#define CLIENT_TOKEN_WORDS (sizeof(((struct jobwire_spec *)0)->client_token) / sizeof(uint32_t))

struct buffer {
    const struct jobwire_alloc *mem;
    unsigned char *data;
    size_t length;
    size_t capacity;
};

static void put_u32(unsigned char *p, uint32_t v)
{
    p[0] = (unsigned char)(v & 0xffu);
    p[1] = (unsigned char)((v >> 8) & 0xffu);
    p[2] = (unsigned char)((v >> 16) & 0xffu);
    p[3] = (unsigned char)((v >> 24) & 0xffu);
}

static void put_u64(unsigned char *p, uint64_t v)
{
    unsigned i;

    for (i = 0; i < 8; i++) {
        p[i] = (unsigned char)((v >> (8u * i)) & 0xffu);
    }
}

static uint32_t get_u32(const unsigned char *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t get_u64(const unsigned char *p)
{
    uint64_t v = 0;
    unsigned i;

    for (i = 0; i < 8; i++) {
        v |= (uint64_t)p[i] << (8u * i);
    }
    return v;
}

static int reserve(struct buffer *b, size_t extra)
{
    size_t need;
    size_t cap;
    unsigned char *grown;

    if (extra > JOBWIRE_MAX_BYTES || b->length > JOBWIRE_MAX_BYTES - extra) {
        return E2BIG;
    }
    need = b->length + extra;
    if (need <= b->capacity) {
        return 0;
    }
    cap = b->capacity == 0 ? 256 : b->capacity;
    while (cap < need) {
        if (cap > JOBWIRE_MAX_BYTES / 2) {
            cap = JOBWIRE_MAX_BYTES;
            break;
        }
        cap *= 2;
    }
    grown = b->mem->realloc(b->mem->ctx, b->data, cap);
    if (grown == NULL) {
        return ENOMEM;
    }
    b->data = grown;
    b->capacity = cap;
    return 0;
}

static int put_frame(struct buffer *b, unsigned char tag, const unsigned char *payload,
                     size_t length)
{
    int error = reserve(b, 5 + length);

    if (error != 0) {
        return error;
    }
    b->data[b->length++] = tag;
    put_u32(b->data + b->length, (uint32_t)length);
    b->length += 4;
    if (length > 0) {
        memcpy(b->data + b->length, payload, length);
        b->length += length;
    }
    return 0;
}

static int put_string(struct buffer *b, unsigned char tag, const char *s)
{
    size_t length;

    if (s == NULL) {
        return 0;
    }
    length = strlen(s);
    if (length > JOBWIRE_MAX_STRING) {
        return E2BIG;
    }
    return put_frame(b, tag, (const unsigned char *)s, length);
}

static int put_u32_frame(struct buffer *b, unsigned char tag, uint32_t v)
{
    unsigned char p[4];

    put_u32(p, v);
    return put_frame(b, tag, p, sizeof(p));
}

/* Only a flag that is set has a frame. */
static int put_flag(struct buffer *b, unsigned char tag, bool set)
{
    static const unsigned char one = 1;

    return set ? put_frame(b, tag, &one, 1) : 0;
}

static int put_i32_frame(struct buffer *b, unsigned char tag, int32_t v)
{
    unsigned char p[4];

    put_u32(p, (uint32_t)v);
    return put_frame(b, tag, p, sizeof(p));
}

static int put_limit(struct buffer *b, int key, const struct jobwire_limit *limit)
{
    unsigned char p[19];

    memset(p, 0, sizeof(p));
    p[0] = (unsigned char)key;
    p[1] = (unsigned char)((limit->have_soft ? 1u : 0u) | (limit->have_hard ? 2u : 0u) |
                           (limit->have_hard && limit->hard_lowers ? 4u : 0u));
    put_u64(p + 2, (uint64_t)limit->soft);
    put_u64(p + 11, (uint64_t)limit->hard);
    return put_frame(b, TAG_LIMIT, p, sizeof(p));
}

static int put_u32_array(struct buffer *b, unsigned char tag, const uint32_t *values, size_t count)
{
    unsigned char p[4 * JOBWIRE_MAX_GROUPS];
    size_t i;

    if (count > JOBWIRE_MAX_GROUPS) {
        return E2BIG;
    }
    for (i = 0; i < count; i++) {
        put_u32(p + 4 * i, values[i]);
    }
    return put_frame(b, tag, p, 4 * count);
}

/* What only root may have, a job of a user's domain has not. */
static bool fits_user(const struct jobwire_spec *spec)
{
    return spec->user_set && !spec->group_set && !spec->groups_set && !spec->init_groups &&
           spec->user_name == NULL && spec->root_directory == NULL && spec->bundle_path == NULL &&
           (!spec->nice_set || spec->nice_value >= 0);
}

/*
 * A request names a program with its arguments, or a bundle with all that
 * xpcproxy needs to act for the client; never both and never half of one.
 */
static bool request_is_whole(const struct jobwire_spec *spec)
{
    bool has_argv = spec->argv != NULL && spec->argv[0] != NULL;

    if (spec->ngroups > JOBWIRE_MAX_GROUPS || (spec->ngroups > 0 && spec->groups == NULL) ||
        (spec->for_user && !fits_user(spec))) {
        return false;
    }
    if (spec->bundle_path == NULL) {
        return spec->service_name == NULL && spec->program != NULL && spec->program[0] == '/' &&
               has_argv;
    }
    return spec->bundle_path[0] == '/' && spec->service_name != NULL &&
           spec->service_name[0] != '\0' && spec->program == NULL && !has_argv &&
           spec->root_directory == NULL && spec->user_set && spec->group_set && spec->groups_set;
}

int jobwire_encode(const struct jobwire_alloc *mem, const struct jobwire_spec *spec,
                   unsigned char **bytes, size_t *length)
{
    struct buffer b;
    size_t i;
    int error;

    if (mem == NULL || spec == NULL || bytes == NULL || length == NULL || !request_is_whole(spec) ||
        (spec->umask_set && spec->umask_value > 0777)) {
        return EINVAL;
    }
    memset(&b, 0, sizeof(b));
    b.mem = mem;
    error = reserve(&b, 4);
    if (error == 0) {
        b.data[b.length++] = JOBWIRE_MAGIC0;
        b.data[b.length++] = JOBWIRE_MAGIC1;
        b.data[b.length++] = JOBWIRE_MAGIC2;
        b.data[b.length++] = JOBWIRE_MAGIC3;
    }
    if (error == 0) {
        error = put_string(&b, TAG_PROGRAM, spec->program);
    }
    for (i = 0; error == 0 && spec->argv != NULL && spec->argv[i] != NULL; i++) {
        if (i >= JOBWIRE_MAX_ARGS) {
            error = E2BIG;
            break;
        }
        error = put_string(&b, TAG_ARG, spec->argv[i]);
    }
    if (error == 0 && spec->envp != NULL) {
        for (i = 0; spec->envp[i] != NULL; i++) {
            if (i >= JOBWIRE_MAX_ENV) {
                error = E2BIG;
                break;
            }
            error = put_string(&b, TAG_ENV, spec->envp[i]);
        }
    }
    if (error == 0) {
        error = put_string(&b, TAG_ROOT, spec->root_directory);
    }
    if (error == 0) {
        error = put_string(&b, TAG_WORKING, spec->working_directory);
    }
    if (error == 0 && spec->umask_set) {
        error = put_u32_frame(&b, TAG_UMASK, spec->umask_value);
    }
    if (error == 0 && spec->user_set) {
        error = put_u32_frame(&b, TAG_UID, spec->uid);
    }
    if (error == 0 && spec->group_set) {
        error = put_u32_frame(&b, TAG_GID, spec->gid);
    }
    if (error == 0) {
        error = put_flag(&b, TAG_INIT_GROUPS, spec->init_groups);
    }
    if (error == 0) {
        error = put_flag(&b, TAG_FOR_USER, spec->for_user);
    }
    if (error == 0) {
        error = put_string(&b, TAG_USER_NAME, spec->user_name);
    }
    if (error == 0) {
        error = put_string(&b, TAG_STDIN, spec->stdin_path);
    }
    if (error == 0) {
        error = put_string(&b, TAG_STDOUT, spec->stdout_path);
    }
    if (error == 0) {
        error = put_string(&b, TAG_STDERR, spec->stderr_path);
    }
    for (i = 0; error == 0 && i < JOBWIRE_LIMIT_COUNT; i++) {
        if (spec->limits[i].have_soft || spec->limits[i].have_hard) {
            error = put_limit(&b, (int)i, &spec->limits[i]);
        }
    }
    if (error == 0 && spec->nice_set) {
        error = put_i32_frame(&b, TAG_NICE, spec->nice_value);
    }
    if (error == 0) {
        error = put_flag(&b, TAG_LOW_IO, spec->low_priority_io);
    }
    if (error == 0) {
        error = put_flag(&b, TAG_LOW_BACKGROUND_IO, spec->low_priority_background_io);
    }
    if (error == 0 && spec->track_flags != 0) {
        const uint32_t values[] = {spec->track_flags, spec->idle_s};

        error = put_u32_array(&b, TAG_TRANSACTIONS, values, 2);
    }
    if (error == 0 && spec->groups_set) {
        error = put_u32_array(&b, TAG_GROUPS, spec->groups, spec->ngroups);
    }
    if (error == 0) {
        error = put_string(&b, TAG_BUNDLE, spec->bundle_path);
    }
    if (error == 0) {
        error = put_string(&b, TAG_SERVICE, spec->service_name);
    }
    if (error == 0 && spec->bundle_path != NULL) {
        uint32_t client[CLIENT_TOKEN_WORDS + 1];

        memcpy(client, spec->client_token, sizeof(spec->client_token));
        client[CLIENT_TOKEN_WORDS] = spec->client_changed_ids ? 1 : 0;
        error = put_u32_array(&b, TAG_CLIENT, client, CLIENT_TOKEN_WORDS + 1);
    }
    if (error == 0) {
        error = put_frame(&b, TAG_END, NULL, 0);
    }
    if (error != 0) {
        mem->free(mem->ctx, b.data);
        return error;
    }
    *bytes = b.data;
    *length = b.length;
    return 0;
}

static int dup_bytes(const struct jobwire_alloc *mem, const unsigned char *p, size_t length,
                     char **out)
{
    char *s;

    if (length > JOBWIRE_MAX_STRING || memchr(p, '\0', length) != NULL) {
        return EPROTO;
    }
    s = mem->alloc(mem->ctx, length + 1);
    if (s == NULL) {
        return ENOMEM;
    }
    if (length > 0) {
        memcpy(s, p, length);
    }
    s[length] = '\0';
    *out = s;
    return 0;
}

static int set_text(const struct jobwire_alloc *mem, const unsigned char *p, size_t length,
                    const char **field)
{
    char *s = NULL;
    int error;

    if (*field != NULL) {
        return EPROTO;
    }
    error = dup_bytes(mem, p, length, &s);
    if (error != 0) {
        return error;
    }
    *field = s;
    return 0;
}

static int add_string(const struct jobwire_alloc *mem, const unsigned char *p, size_t length,
                      char **array, size_t max, size_t *n)
{
    char *s = NULL;
    int error;

    if (*n >= max) {
        return E2BIG;
    }
    error = dup_bytes(mem, p, length, &s);
    if (error != 0) {
        return error;
    }
    array[*n] = s;
    *n += 1;
    return 0;
}

static int set_flag(const unsigned char *p, size_t length, bool *flag)
{
    if (length != 1 || p[0] != 1 || *flag) {
        return EPROTO;
    }
    *flag = true;
    return 0;
}

static int set_groups(const struct jobwire_alloc *mem, const unsigned char *p, size_t length,
                      struct jobwire_spec *spec)
{
    size_t count = length / 4;
    uint32_t *groups;
    size_t i;

    if (length % 4 != 0 || count > JOBWIRE_MAX_GROUPS || spec->groups_set) {
        return EPROTO;
    }
    if (count > 0) {
        groups = mem->alloc(mem->ctx, count * sizeof(*groups));
        if (groups == NULL) {
            return ENOMEM;
        }
        for (i = 0; i < count; i++) {
            groups[i] = get_u32(p + 4 * i);
        }
        spec->groups = groups;
    }
    spec->ngroups = count;
    spec->groups_set = true;
    return 0;
}

static int decode_frame(const struct jobwire_alloc *mem, const unsigned char *payload,
                        size_t length, unsigned char tag, struct jobwire_spec *spec, char **argv,
                        size_t *nargv, char **envp, size_t *nenvp, bool *client_set)
{
    switch (tag) {
    case TAG_PROGRAM:
        return set_text(mem, payload, length, &spec->program);
    case TAG_ARG:
        return add_string(mem, payload, length, argv, JOBWIRE_MAX_ARGS, nargv);
    case TAG_ENV:
        return add_string(mem, payload, length, envp, JOBWIRE_MAX_ENV, nenvp);
    case TAG_ROOT:
        return set_text(mem, payload, length, &spec->root_directory);
    case TAG_WORKING:
        return set_text(mem, payload, length, &spec->working_directory);
    case TAG_USER_NAME:
        return set_text(mem, payload, length, &spec->user_name);
    case TAG_STDIN:
        return set_text(mem, payload, length, &spec->stdin_path);
    case TAG_STDOUT:
        return set_text(mem, payload, length, &spec->stdout_path);
    case TAG_STDERR:
        return set_text(mem, payload, length, &spec->stderr_path);
    case TAG_UMASK:
        if (length != 4 || spec->umask_set) {
            return EPROTO;
        }
        spec->umask_set = true;
        spec->umask_value = get_u32(payload);
        return 0;
    case TAG_UID:
        if (length != 4 || spec->user_set) {
            return EPROTO;
        }
        spec->user_set = true;
        spec->uid = get_u32(payload);
        return 0;
    case TAG_GID:
        if (length != 4 || spec->group_set) {
            return EPROTO;
        }
        spec->group_set = true;
        spec->gid = get_u32(payload);
        return 0;
    case TAG_INIT_GROUPS:
        if (length != 1 || payload[0] > 1 || spec->init_groups) {
            return EPROTO;
        }
        spec->init_groups = payload[0] != 0;
        return 0;
    case TAG_FOR_USER:
        return set_flag(payload, length, &spec->for_user);
    case TAG_LOW_IO:
        return set_flag(payload, length, &spec->low_priority_io);
    case TAG_LOW_BACKGROUND_IO:
        return set_flag(payload, length, &spec->low_priority_background_io);
    case TAG_TRANSACTIONS:
        if (length != 8 || spec->track_flags != 0 || get_u32(payload) == 0) {
            return EPROTO;
        }
        spec->track_flags = get_u32(payload);
        spec->idle_s = get_u32(payload + 4);
        return 0;
    case TAG_NICE:
        if (length != 4 || spec->nice_set) {
            return EPROTO;
        }
        spec->nice_set = true;
        spec->nice_value = (int32_t)get_u32(payload);
        return 0;
    case TAG_GROUPS:
        return set_groups(mem, payload, length, spec);
    case TAG_BUNDLE:
        return set_text(mem, payload, length, &spec->bundle_path);
    case TAG_SERVICE:
        return set_text(mem, payload, length, &spec->service_name);
    case TAG_CLIENT: {
        uint32_t changed_ids;
        size_t i;

        if (length != 4 * (CLIENT_TOKEN_WORDS + 1) || *client_set) {
            return EPROTO;
        }
        changed_ids = get_u32(payload + 4 * CLIENT_TOKEN_WORDS);
        if (changed_ids > 1) {
            return EPROTO;
        }
        spec->client_changed_ids = changed_ids != 0;
        for (i = 0; i < CLIENT_TOKEN_WORDS; i++) {
            spec->client_token[i] = get_u32(payload + 4 * i);
        }
        *client_set = true;
        return 0;
    }
    case TAG_LIMIT: {
        int key;
        struct jobwire_limit *limit;

        if (length != 19) {
            return EPROTO;
        }
        key = payload[0];
        if (key < 0 || key >= JOBWIRE_LIMIT_COUNT || (payload[1] & ~7u) != 0 ||
            (payload[1] & 6u) == 4u) {
            return EPROTO;
        }
        limit = &spec->limits[key];
        if (limit->have_soft || limit->have_hard) {
            return EPROTO;
        }
        limit->have_soft = (payload[1] & 1u) != 0;
        limit->have_hard = (payload[1] & 2u) != 0;
        limit->hard_lowers = (payload[1] & 4u) != 0;
        limit->soft = (int64_t)get_u64(payload + 2);
        limit->hard = (int64_t)get_u64(payload + 11);
        return 0;
    }
    default:
        return EPROTO;
    }
}

int jobwire_decode(const struct jobwire_alloc *mem, const unsigned char *bytes, size_t length,
                   struct jobwire_spec *spec)
{
    char **argv = NULL;
    char **envp = NULL;
    size_t nargv = 0;
    size_t nenvp = 0;
    size_t off;
    size_t i;
    bool client_set = false;
    int error = 0;

    if (mem == NULL || spec == NULL || bytes == NULL) {
        return EINVAL;
    }
    memset(spec, 0, sizeof(*spec));
    if (length < 4 || length > JOBWIRE_MAX_BYTES) {
        return EPROTO;
    }
    if (bytes[0] != JOBWIRE_MAGIC0 || bytes[1] != JOBWIRE_MAGIC1 || bytes[2] != JOBWIRE_MAGIC2 ||
        bytes[3] != JOBWIRE_MAGIC3) {
        return EPROTO;
    }
    argv = mem->alloc(mem->ctx, (JOBWIRE_MAX_ARGS + 1) * sizeof(*argv));
    envp = mem->alloc(mem->ctx, (JOBWIRE_MAX_ENV + 1) * sizeof(*envp));
    if (argv == NULL || envp == NULL) {
        mem->free(mem->ctx, argv);
        mem->free(mem->ctx, envp);
        return ENOMEM;
    }
    memset(argv, 0, (JOBWIRE_MAX_ARGS + 1) * sizeof(*argv));
    memset(envp, 0, (JOBWIRE_MAX_ENV + 1) * sizeof(*envp));
    off = 4;
    for (;;) {
        unsigned char tag;
        size_t frame;

        if (off + 5 > length) {
            error = EPROTO;
            break;
        }
        tag = bytes[off];
        frame = get_u32(bytes + off + 1);
        off += 5;
        if (frame > length - off) {
            error = EPROTO;
            break;
        }
        if (tag == TAG_END) {
            if (frame != 0 || off != length) {
                error = EPROTO;
            }
            break;
        }
        error = decode_frame(mem, bytes + off, frame, tag, spec, argv, &nargv, envp, &nenvp,
                             &client_set);
        off += frame;
        if (error != 0) {
            break;
        }
    }
    if (error == 0) {
        spec->argv = (const char *const *)argv;
        if (!request_is_whole(spec) || client_set != (spec->bundle_path != NULL)) {
            error = EPROTO;
        }
        spec->argv = NULL;
    }
    if (error != 0) {
        for (i = 0; i < nargv; i++) {
            mem->free(mem->ctx, argv[i]);
        }
        for (i = 0; i < nenvp; i++) {
            mem->free(mem->ctx, envp[i]);
        }
        mem->free(mem->ctx, argv);
        mem->free(mem->ctx, envp);
        jobwire_spec_free(mem, spec);
        return error;
    }
    spec->argv = (const char *const *)argv;
    spec->envp = (const char *const *)envp;
    return 0;
}

void jobwire_spec_free(const struct jobwire_alloc *mem, struct jobwire_spec *spec)
{
    size_t i;

    if (mem == NULL || spec == NULL) {
        return;
    }
    if (spec->argv != NULL) {
        for (i = 0; spec->argv[i] != NULL; i++) {
            mem->free(mem->ctx, (void *)spec->argv[i]);
        }
        mem->free(mem->ctx, (void *)spec->argv);
    }
    if (spec->envp != NULL) {
        for (i = 0; spec->envp[i] != NULL; i++) {
            mem->free(mem->ctx, (void *)spec->envp[i]);
        }
        mem->free(mem->ctx, (void *)spec->envp);
    }
    mem->free(mem->ctx, (void *)spec->program);
    mem->free(mem->ctx, (void *)spec->root_directory);
    mem->free(mem->ctx, (void *)spec->working_directory);
    mem->free(mem->ctx, (void *)spec->user_name);
    mem->free(mem->ctx, (void *)spec->stdin_path);
    mem->free(mem->ctx, (void *)spec->stdout_path);
    mem->free(mem->ctx, (void *)spec->stderr_path);
    mem->free(mem->ctx, (void *)spec->groups);
    mem->free(mem->ctx, (void *)spec->bundle_path);
    mem->free(mem->ctx, (void *)spec->service_name);
    memset(spec, 0, sizeof(*spec));
}

int jobwire_read_fd(int fd, const struct jobwire_alloc *mem, unsigned char **bytes, size_t *length)
{
    unsigned char *buf = NULL;
    size_t cap = 0;
    size_t len = 0;

    for (;;) {
        ssize_t n;

        if (len == cap) {
            unsigned char *grown;
            size_t next = cap == 0 ? 1024 : cap * 2;

            if (next > JOBWIRE_MAX_BYTES + 1u) {
                next = JOBWIRE_MAX_BYTES + 1u;
            }
            if (next <= cap) {
                mem->free(mem->ctx, buf);
                return E2BIG;
            }
            grown = mem->realloc(mem->ctx, buf, next);
            if (grown == NULL) {
                mem->free(mem->ctx, buf);
                return ENOMEM;
            }
            buf = grown;
            cap = next;
        }
        n = read(fd, buf + len, cap - len);
        if (n < 0) {
            int error;

            if (errno == EINTR) {
                continue;
            }
            error = errno;
            mem->free(mem->ctx, buf);
            return error;
        }
        if (n == 0) {
            break;
        }
        len += (size_t)n;
        if (len > JOBWIRE_MAX_BYTES) {
            mem->free(mem->ctx, buf);
            return E2BIG;
        }
    }
    *bytes = buf;
    *length = len;
    return 0;
}

int jobwire_write_all(int fd, const unsigned char *bytes, size_t length)
{
    size_t off = 0;

    while (off < length) {
        ssize_t n = write(fd, bytes + off, length - off);

        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return errno;
        }
        if (n == 0) {
            return EIO;
        }
        off += (size_t)n;
    }
    return 0;
}

static int monotonic_ms(int64_t *out)
{
    struct timespec ts;

    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        return errno != 0 ? errno : EIO;
    }
    *out = (int64_t)ts.tv_sec * 1000 + (int64_t)(ts.tv_nsec / 1000000);
    return 0;
}

int jobwire_write_deadline(int fd, const unsigned char *bytes, size_t length, int timeout_ms)
{
    struct pollfd pfd;
    size_t off = 0;
    int64_t deadline = 0;
    int saved;
    int error;

    if (length == 0) {
        return 0;
    }
    saved = fcntl(fd, F_GETFL, 0);
    if (saved < 0) {
        return errno;
    }
    if (fcntl(fd, F_SETFL, saved | O_NONBLOCK) < 0) {
        return errno;
    }
    if (timeout_ms >= 0) {
        error = monotonic_ms(&deadline);
        if (error != 0) {
            (void)fcntl(fd, F_SETFL, saved);
            return error;
        }
        deadline += timeout_ms;
    }
    error = 0;
    pfd.fd = fd;
    pfd.events = POLLOUT;
    pfd.revents = 0;
    while (off < length) {
        ssize_t n = write(fd, bytes + off, length - off);

        if (n > 0) {
            off += (size_t)n;
            continue;
        }
        if (n == 0) {
            error = EIO;
            break;
        }
        if (errno == EINTR) {
            continue;
        }
        if (errno != EAGAIN && errno != EWOULDBLOCK) {
            error = errno;
            break;
        }
        {
            int64_t now;
            int wait_ms = -1;
            int pr;
            int pe;

            if (timeout_ms >= 0) {
                error = monotonic_ms(&now);
                if (error != 0) {
                    break;
                }
                if (now >= deadline) {
                    error = ETIMEDOUT;
                    break;
                }
                wait_ms = deadline - now > 1000 ? 1000 : (int)(deadline - now);
            }
            pfd.revents = 0;
            pr = poll(&pfd, 1, wait_ms);
            pe = errno;
            if (pr == 0) {
                if (timeout_ms < 0) {
                    continue;
                }
                error = monotonic_ms(&now);
                if (error != 0) {
                    break;
                }
                if (now >= deadline) {
                    error = ETIMEDOUT;
                    break;
                }
                error = 0;
                continue;
            }
            if (pr < 0) {
                if (pe == EINTR) {
                    continue;
                }
                error = pe;
                break;
            }
            if ((pfd.revents & POLLOUT) == 0) {
                error = EPIPE;
                break;
            }
        }
    }
    {
        int restore = fcntl(fd, F_SETFL, saved);

        if (error == 0 && restore < 0) {
            error = errno;
        }
    }
    return error;
}

const char *jobwire_step_name(enum jobwire_step step)
{
    switch (step) {
    case JOBWIRE_STEP_REQUEST:
        return "request";
    case JOBWIRE_STEP_ROOT:
        return "root";
    case JOBWIRE_STEP_WORKING:
        return "working";
    case JOBWIRE_STEP_LIMITS:
        return "limits";
    case JOBWIRE_STEP_NICE:
        return "nice";
    case JOBWIRE_STEP_UMASK:
        return "umask";
    case JOBWIRE_STEP_GROUPS:
        return "groups";
    case JOBWIRE_STEP_USER:
        return "user";
    case JOBWIRE_STEP_STDIN:
        return "stdin";
    case JOBWIRE_STEP_STDOUT:
        return "stdout";
    case JOBWIRE_STEP_STDERR:
        return "stderr";
    case JOBWIRE_STEP_BUNDLE:
        return "bundle";
    case JOBWIRE_STEP_SESSION:
        return "session";
    case JOBWIRE_STEP_IO:
        return "io";
    case JOBWIRE_STEP_EXEC:
        return "exec";
    default:
        return "unknown";
    }
}

int jobwire_format_failure(enum jobwire_step step, int error, const char *reason, char *buffer,
                           size_t capacity)
{
    int n;

    if (buffer == NULL || capacity == 0) {
        return -1;
    }
    if (reason == NULL) {
        reason = "";
    }
    n = snprintf(buffer, capacity, JOBWIRE_FAIL_PREFIX "%d %d%s%.*s\n", (int)step, error,
                 reason[0] != '\0' ? " " : "", JOBWIRE_REASON_MAX - 1, reason);
    if (n < 0 || (size_t)n >= capacity) {
        return -1;
    }
    return n;
}

static bool take_uint(const char **cursor, int *out)
{
    const char *p = *cursor;
    long v = 0;
    unsigned digits = 0;

    while (*p >= '0' && *p <= '9') {
        v = v * 10 + (*p - '0');
        if (v > 1000000) {
            return false;
        }
        p++;
        digits++;
    }
    if (digits == 0) {
        return false;
    }
    *out = (int)v;
    *cursor = p;
    return true;
}

int jobwire_parse_failure(const unsigned char *bytes, size_t length, enum jobwire_step *step,
                          int *error, char reason[JOBWIRE_REASON_MAX])
{
    char text[JOBWIRE_FAILURE_MAX];
    const char *p;
    size_t n = 0;
    int a = 0;
    int b = 0;

    if (length == 0 || length >= sizeof(text)) {
        return -1;
    }
    memcpy(text, bytes, length);
    text[length] = '\0';
    if (strncmp(text, JOBWIRE_FAIL_PREFIX, sizeof(JOBWIRE_FAIL_PREFIX) - 1) != 0) {
        return -1;
    }
    p = text + sizeof(JOBWIRE_FAIL_PREFIX) - 1;
    if (!take_uint(&p, &a) || *p != ' ') {
        return -1;
    }
    p++;
    if (!take_uint(&p, &b) || a < JOBWIRE_STEP_REQUEST || a > JOBWIRE_STEP_EXEC) {
        return -1;
    }
    if (*p == ' ') {
        p++;
        while (p[n] >= ' ' && p[n] <= '~') {
            n++;
        }
        if (n == 0 || n >= JOBWIRE_REASON_MAX) {
            return -1;
        }
    }
    if (p[n] != '\n' || p + n + 1 != text + length) {
        return -1;
    }
    memcpy(reason, p, n);
    reason[n] = '\0';
    *step = (enum jobwire_step)a;
    *error = b;
    return 0;
}
