/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* Replies as text. Nothing in a reply is taken for granted, neither its keys nor its types. */

#include "launchctl.h"
#include "parse.h"
#include "texts.h"

#include <signal.h>
#include <string.h>

static void indent(FILE *file, unsigned depth)
{
    while (depth-- > 0) {
        fputc('\t', file);
    }
}

static const char *print_name(const char *key, const char **unit)
{
    static const struct {
        const char *key;
        const char *name;
        const char *unit;
    } names[] = {
#define NAME(key, name, unit) {key, name, unit},
        TEXT_PRINT_NAMES(NAME)
#undef NAME
    };

    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        if (strcmp(key, names[i].key) == 0) {
            *unit = names[i].unit;
            return names[i].name;
        }
    }
    *unit = "";
    return key;
}

static void print_scalar(FILE *file, const struct value *value)
{
    switch (value->type) {
    case VALUE_BOOL:
        output(file, "%s", value->u.boolean ? "true" : "false");
        break;
    case VALUE_INT64:
        output(file, "%lld", (long long)value->u.int64);
        break;
    case VALUE_UINT64:
        output(file, "%llu", (unsigned long long)value->u.uint64);
        break;
    case VALUE_STRING:
        output_untrusted(file, value->u.data.bytes, value->u.data.length, false);
        break;
    case VALUE_DATA:
        output(file, TEXT_DATA, (unsigned long long)value->u.data.length);
        break;
    default:
        output(file, "%s", TEXT_OTHER_TYPE);
    }
}

/*
 * One line of "launchctl list": pid, status, label. The status is that of the last exit,
 * or the signal that ended it as a negative number.
 */
static bool print_service_line(FILE *file, const struct value *service)
{
    const char *label = value_get_string(service, "label");
    int64_t pid = 0;
    int64_t status = 0;
    int64_t signal = 0;

    if (label == NULL) {
        return false;
    }
    if (value_get_int64(service, "pid", &pid) && pid > 0) {
        output(file, "%lld\t", (long long)pid);
    }
    else {
        output(file, "%s\t", TEXT_LIST_NO_PID);
    }
    (void)value_get_int64(service, "last_exit_status", &status);
    if (value_get_int64(service, "last_exit_signal", &signal) && signal > 0) {
        status = -signal;
    }
    output(file, "%lld\t%s\n", (long long)status, label);
    return true;
}

/* The depth is limited, so a reply cannot use up the stack. */
static void print_value(FILE *file, const struct value *value, unsigned depth)
{
    bool services =
        value->type == VALUE_ARRAY && value->key != NULL && strcmp(value->key, "services") == 0;
    const char *unit = "";

    indent(file, depth);
    if (value->key != NULL) {
        output(file, "%s = ", print_name(value->key, &unit));
    }
    if (value->type != VALUE_ARRAY && value->type != VALUE_DICTIONARY) {
        print_scalar(file, value);
        output(file, "%s\n", unit);
        return;
    }
    if (depth >= VALUE_DEPTH_MAX) {
        output(file, "%s\n", TEXT_TOO_DEEP);
        return;
    }
    output(file, "{\n");
    for (const struct value *v = value->u.list.first; v != NULL; v = v->next) {
        if (services && value_get_string(v, "label") != NULL) {
            indent(file, depth + 1);
            (void)print_service_line(file, v);
        }
        else {
            print_value(file, v, depth + 1);
        }
    }
    indent(file, depth);
    output(file, "}\n");
}

int print_description(struct context *c, const char *title, const struct value *dictionary)
{
    output(c->out, "%s = {\n", title);
    for (const struct value *v = dictionary->u.list.first; v != NULL; v = v->next) {
        print_value(c->out, v, 1);
    }
    output(c->out, "}\n");
    return 0;
}

int print_disabled_services(struct context *c, const struct value *services)
{
    int status = 0;

    output(c->out, TEXT_DISABLED_OPEN);
    for (const struct value *v = services->u.list.first; v != NULL; v = v->next) {
        if (v->type != VALUE_BOOL || v->key == NULL) {
            output(c->err, TEXT_BAD_ENTRY, c->command);
            status = STATUS_FAILED;
            continue;
        }
        output(c->out, "\t\"");
        output_untrusted(c->out, v->key, strlen(v->key), true);
        output(c->out, "\" => %s\n", v->u.boolean ? TEXT_DISABLED : TEXT_ENABLED);
    }
    output(c->out, "}\n");
    return status;
}

void print_state_problem(struct context *c, const char *domain, const struct value *reply)
{
    const struct value *problem = value_get_typed(reply, "problem", VALUE_STRING);
    const struct value *error = value_get_typed(reply, "problem_error", VALUE_INT64);

    if (problem != NULL && error != NULL) {
        output(c->err, TEXT_STATE_PROBLEM_ERROR, domain, problem->u.data.bytes,
               strerror((int)error->u.int64));
    }
    else if (problem != NULL) {
        output(c->err, TEXT_STATE_PROBLEM, domain, problem->u.data.bytes);
    }
}

int print_service_list(struct context *c, const struct value *services)
{
    int status = 0;

    output(c->out, TEXT_LIST_HEAD);
    for (const struct value *v = services->u.list.first; v != NULL; v = v->next) {
        if (!print_service_line(c->out, v)) {
            output(c->err, TEXT_BAD_ENTRY, c->command);
            status = STATUS_FAILED;
        }
    }
    return status;
}

static void legacy_string(FILE *file, const char *string)
{
    output(file, "\"");
    output_untrusted(file, string, strlen(string), true);
    output(file, "\"");
}

/* "launchctl list label" has names and a form of its own, which scripts read. */
int print_service_legacy(struct context *c, const struct value *service)
{
    const char *label = value_get_string(service, "label");
    const char *program = value_get_string(service, "program");
    const struct value *arguments = value_get_typed(service, "arguments", VALUE_ARRAY);
    int64_t pid = 0;
    int64_t status = 0;
    int64_t signal = 0;

    if (label == NULL) {
        return bad_reply(c);
    }
    (void)value_get_int64(service, "last_exit_status", &status);
    (void)value_get_int64(service, "last_exit_signal", &signal);
    /* As wait(2) gives it. */
    status = signal > 0 && signal < NSIG ? signal : (status & 0xff) << 8;
    output(c->out, "{\n\t\"Label\" = ");
    legacy_string(c->out, label);
    output(c->out, ";\n\t\"LastExitStatus\" = %lld;\n", (long long)status);
    if (value_get_int64(service, "pid", &pid) && pid > 0) {
        output(c->out, "\t\"PID\" = %lld;\n", (long long)pid);
    }
    if (program != NULL) {
        output(c->out, "\t\"Program\" = ");
        legacy_string(c->out, program);
        output(c->out, ";\n");
    }
    if (arguments != NULL) {
        output(c->out, "\t\"ProgramArguments\" = (\n");
        for (const struct value *v = arguments->u.list.first; v != NULL; v = v->next) {
            output(c->out, "\t\t");
            legacy_string(c->out, v->type == VALUE_STRING ? v->u.data.bytes : TEXT_OTHER_TYPE);
            output(c->out, ";\n");
        }
        output(c->out, "\t);\n");
    }
    output(c->out, "};\n");
    return 0;
}

static const char *limit_text(uint64_t limit, char text[32])
{
    if (limit >= LIMIT_UNLIMITED) {
        return TEXT_UNLIMITED;
    }
    snprintf(text, 32, "%llu", (unsigned long long)limit);
    return text;
}

int print_limits(struct context *c, const struct value *limits, const char *name)
{
    bool found = false;
    int status = 0;

    for (const struct value *v = limits->u.list.first; v != NULL; v = v->next) {
        const char *limit = value_get_string(v, "name");
        char texts[2][32];
        uint64_t soft;
        uint64_t hard;

        if (limit == NULL || !value_get_uint64(v, "soft", &soft) ||
            !value_get_uint64(v, "hard", &hard)) {
            output(c->err, TEXT_BAD_ENTRY, c->command);
            status = STATUS_FAILED;
        }
        else if (name == NULL || strcmp(name, limit) == 0) {
            output(c->out, TEXT_LIMIT_LINE, limit, limit_text(soft, texts[0]),
                   limit_text(hard, texts[1]));
            found = true;
        }
    }
    if (name != NULL && !found) {
        output(c->err, TEXT_NO_SUCH_LIMIT, name);
        status = STATUS_FAILED;
    }
    return status;
}
