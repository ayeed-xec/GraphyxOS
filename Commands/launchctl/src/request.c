/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "control_wire.h"
#include "launchctl.h"
#include "texts.h"

#include <errno.h>
#include <string.h>

#define PROTOCOL_VERSION 1

struct value *request_new(const char *op)
{
    struct value *request = value_new(VALUE_DICTIONARY);

    value_add_uint64(request, "version", PROTOCOL_VERSION);
    value_add_string(request, "op", op);
    return request;
}

void request_target(struct value *request, const struct target *target)
{
    char text[TARGET_MAX];

    target_format(target, text);
    value_add_string(request, "target", text);
}

void request_own_domain(const struct context *c, struct value *request)
{
    if (c->euid == 0) {
        value_add_string(request, "target", "system");
    }
}

int bad_reply(struct context *c)
{
    output(c->err, TEXT_BAD_REPLY, c->command);
    return STATUS_FAILED;
}

/* At least the bytes that libxpc makes of the request, which has one level. */
static size_t wire_size(const struct value *request)
{
    size_t size = 64;

    for (const struct value *v = request->u.list.first; v != NULL; v = v->next) {
        size += 16 + strlen(v->key);
        if (v->type == VALUE_STRING || v->type == VALUE_DATA) {
            size += v->u.data.length;
        }
    }
    return size;
}

int request_send(struct context *c, struct value *request, const char *subject,
                 struct value **reply, int64_t *error)
{
    return request_send_but(c, request, subject, 0, reply, error);
}

int request_send_but(struct context *c, struct value *request, const char *subject,
                     int64_t expected, struct value **reply, int64_t *error)
{
    struct value *answer = NULL;
    const char *reason;
    uint64_t version = 0;
    int64_t code = 0;
    bool known;
    int failure;

    *reply = NULL;
    if (error != NULL) {
        *error = 0;
    }
    if (request == NULL || request->failed) {
        value_free(request);
        output(c->err, TEXT_NO_MEMORY);
        return STATUS_FAILED;
    }
    if (wire_size(request) > CONTROL_REQUEST_MAX) {
        /* The kernel or launchd would drop it, and say nothing. */
        value_free(request);
        output(c->err, TEXT_REQUEST_TOO_LARGE, c->command);
        return STATUS_FAILED;
    }
    failure = c->platform->send(c->platform->ctx, request, &answer);
    value_free(request);
    if (failure != 0) {
        output(c->err, TEXT_NO_LAUNCHD, c->command, strerror(failure));
        return STATUS_FAILED;
    }
    if (!value_get_uint64(answer, "version", &version) || version != PROTOCOL_VERSION ||
        !value_get_int64(answer, "error", &code)) {
        value_free(answer);
        return bad_reply(c);
    }
    if (code == 0) {
        *reply = answer;
        return 0;
    }
    if (error != NULL) {
        *error = code;
    }
    if (code == expected) {
        value_free(answer);
        return STATUS_FAILED;
    }
    if (subject != NULL) {
        output(c->err, TEXT_ERROR_ON, c->command, subject, error_text(c, ERROR_ANY, code, &known),
               (long long)code);
    }
    else {
        output(c->err, TEXT_ERROR, c->command, error_text(c, ERROR_ANY, code, &known),
               (long long)code);
    }
    reason = value_get_string(answer, "reason");
    if (reason != NULL && *reason != '\0') {
        output(c->err, TEXT_REASON, reason);
    }
    value_free(answer);
    return code > 0 && code < 256 ? (int)code : STATUS_FAILED;
}

int request_do(struct context *c, struct value *request, const char *subject)
{
    struct value *reply;
    int status = request_send(c, request, subject, &reply, NULL);

    value_free(reply);
    return status;
}

static bool is_cut(const struct value *dictionary)
{
    const struct value *truncated = value_get(dictionary, "truncated");

    /* One of another type says something is wrong, which is no reason for silence. */
    return truncated != NULL && (truncated->type != VALUE_BOOL || truncated->u.boolean);
}

int request_check_complete(struct context *c, const struct value *reply, const struct value *inner)
{
    if (!is_cut(reply) && !is_cut(inner)) {
        return 0;
    }
    output(c->err, TEXT_TRUNCATED, c->command);
    return STATUS_FAILED;
}
