/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* The table of commands, and the commands that read no property list. */

#include "launchctl.h"
#include "parse.h"
#include "texts.h"

#include <errno.h>
#include <string.h>

int parse_target(struct context *c, const char *text, enum target_kind kind, struct target *target)
{
    int error = target_parse(text, target);

    if (error != 0) {
        output(c->err, error == ENOTSUP ? TEXT_TARGET_NOT_SUPPORTED : TEXT_BAD_TARGET, text);
        return error == ENOTSUP ? STATUS_FAILED : STATUS_USAGE;
    }
    if (kind == TARGET_DOMAIN && target->label[0] != '\0') {
        output(c->err, TEXT_NEEDS_DOMAIN, text);
        return STATUS_USAGE;
    }
    if (kind == TARGET_SERVICE && target->label[0] == '\0') {
        output(c->err, TEXT_NEEDS_SERVICE, text);
        return STATUS_USAGE;
    }
    return 0;
}

static int command_kickstart(struct context *c, int argc, char **argv)
{
    struct options options = {.argc = argc, .argv = argv};
    struct target target;
    struct value *request;
    struct value *reply;
    bool kill_first = false;
    bool print_pid = false;
    int64_t pid = 0;
    int option;
    int status;

    while ((option = option_next(&options, "kp")) != 0) {
        if (option == '?') {
            return usage(c);
        }
        kill_first |= option == 'k';
        print_pid |= option == 'p';
    }
    if (argc - options.index != 1) {
        return usage(c);
    }
    status = parse_target(c, argv[options.index], TARGET_SERVICE, &target);
    if (status != 0) {
        return status;
    }
    request = request_new("kickstart");
    request_target(request, &target);
    value_add_bool(request, "kill", kill_first);
    status = request_send(c, request, argv[options.index], &reply, NULL);
    if (status == 0 && print_pid) {
        if (value_get_int64(reply, "pid", &pid) && pid > 0 && pid <= INT32_MAX) {
            output(c->out, "%lld\n", (long long)pid);
        }
        else {
            output(c->err, TEXT_NO_PID, argv[options.index]);
            status = STATUS_FAILED;
        }
    }
    value_free(reply);
    return status;
}

static int command_kill(struct context *c, int argc, char **argv)
{
    struct target target;
    struct value *request;
    int signal;
    int status;

    if (argc != 2) {
        return usage(c);
    }
    signal = parse_signal(argv[0]);
    if (signal == 0) {
        output(c->err, TEXT_BAD_SIGNAL, argv[0]);
        return STATUS_USAGE;
    }
    status = parse_target(c, argv[1], TARGET_SERVICE, &target);
    if (status != 0) {
        return status;
    }
    request = request_new("kill");
    request_target(request, &target);
    value_add_int64(request, "signal", signal);
    return request_do(c, request, argv[1]);
}

/* A request about a target that has no other keys, and its reply. */
static int ask_about(struct context *c, const char *op, int argc, char **argv,
                     enum target_kind kind, struct target *target, struct value **reply)
{
    struct value *request;
    int status;

    *reply = NULL;
    if (argc != 1) {
        return usage(c);
    }
    status = parse_target(c, argv[0], kind, target);
    if (status != 0) {
        return status;
    }
    request = request_new(op);
    request_target(request, target);
    return request_send(c, request, argv[0], reply, NULL);
}

/* What was printed may be incomplete; the reply is freed. */
static int finish(struct context *c, struct value *reply, const struct value *inner, int status)
{
    int cut = request_check_complete(c, reply, inner);

    value_free(reply);
    return status != 0 ? status : cut;
}

static int command_print(struct context *c, int argc, char **argv)
{
    const struct value *description;
    struct target target;
    struct value *reply;
    int status = ask_about(c, "print", argc, argv, TARGET_ANY, &target, &reply);

    if (status != 0) {
        return status;
    }
    description =
        value_get_typed(reply, target.label[0] != '\0' ? "service" : "domain", VALUE_DICTIONARY);
    status = description != NULL ? print_description(c, argv[0], description) : bad_reply(c);
    return finish(c, reply, description, status);
}

static int command_print_disabled(struct context *c, int argc, char **argv)
{
    const struct value *services;
    struct target target;
    struct value *reply;
    int status = ask_about(c, "print-disabled", argc, argv, TARGET_DOMAIN, &target, &reply);

    if (status != 0) {
        return status;
    }
    services = value_get_typed(reply, "services", VALUE_DICTIONARY);
    status = services != NULL ? print_disabled_services(c, services) : bad_reply(c);
    print_state_problem(c, argv[0], reply);
    return finish(c, reply, NULL, status);
}

static int command_blame(struct context *c, int argc, char **argv)
{
    struct target target;
    struct value *reply;
    const char *because;
    int status = ask_about(c, "blame", argc, argv, TARGET_SERVICE, &target, &reply);

    if (status != 0) {
        return status;
    }
    because = value_get_string(reply, "because");
    if (because != NULL) {
        output(c->out, "%s\n", because);
    }
    else {
        status = bad_reply(c);
    }
    value_free(reply);
    return status;
}

static int check_label(struct context *c, const char *label)
{
    if (target_label_valid(label)) {
        return 0;
    }
    output(c->err, TEXT_BAD_LABEL, label);
    return STATUS_USAGE;
}

static int command_list(struct context *c, int argc, char **argv)
{
    const char *label = argc == 1 ? argv[0] : NULL;
    const struct value *found;
    struct value *request;
    struct value *reply;
    int status;

    if (argc > 0 && strcmp(argv[0], "-x") == 0) {
        output(c->err, TEXT_OPTION_NOT_SUPPORTED, c->command, argv[0]);
        return STATUS_FAILED;
    }
    if (argc > 1) {
        return usage(c);
    }
    status = label != NULL ? check_label(c, label) : 0;
    if (status != 0) {
        return status;
    }
    request = request_new("list");
    request_own_domain(c, request);
    if (label != NULL) {
        value_add_string(request, "label", label);
    }
    status = request_send(c, request, label, &reply, NULL);
    if (status != 0) {
        return status;
    }
    if (label != NULL) {
        found = value_get_typed(reply, "service", VALUE_DICTIONARY);
        status = found != NULL ? print_service_legacy(c, found) : bad_reply(c);
        return finish(c, reply, found, status);
    }
    found = value_get_typed(reply, "services", VALUE_ARRAY);
    status = found != NULL ? print_service_list(c, found) : bad_reply(c);
    return finish(c, reply, NULL, status);
}

static int on_label(struct context *c, int argc, char **argv)
{
    struct value *request;
    int status;

    if (argc != 1) {
        return usage(c);
    }
    status = check_label(c, argv[0]);
    if (status != 0) {
        return status;
    }
    /* The command's name is the operation's. */
    request = request_new(c->command);
    request_own_domain(c, request);
    value_add_string(request, "label", argv[0]);
    return request_do(c, request, argv[0]);
}

static int command_start(struct context *c, int argc, char **argv)
{
    return on_label(c, argc, argv);
}

static int command_stop(struct context *c, int argc, char **argv)
{
    return on_label(c, argc, argv);
}

static int command_remove(struct context *c, int argc, char **argv)
{
    return on_label(c, argc, argv);
}

/* setenv, getenv and unsetenv; count is that of the arguments. */
static int on_variable(struct context *c, int argc, char **argv, int count, struct value **reply)
{
    struct value *request;

    *reply = NULL;
    if (argc != count) {
        return usage(c);
    }
    if (argv[0][0] == '\0' || strchr(argv[0], '=') != NULL) {
        output(c->err, TEXT_BAD_VARIABLE, argv[0]);
        return STATUS_USAGE;
    }
    request = request_new(c->command);
    request_own_domain(c, request);
    value_add_string(request, "name", argv[0]);
    if (count == 2) {
        value_add_string(request, "value", argv[1]);
    }
    return request_send(c, request, argv[0], reply, NULL);
}

static int command_setenv(struct context *c, int argc, char **argv)
{
    struct value *reply;
    int status = on_variable(c, argc, argv, 2, &reply);

    value_free(reply);
    return status;
}

static int command_unsetenv(struct context *c, int argc, char **argv)
{
    struct value *reply;
    int status = on_variable(c, argc, argv, 1, &reply);

    value_free(reply);
    return status;
}

static int command_getenv(struct context *c, int argc, char **argv)
{
    struct value *reply;
    const char *value;
    int status = on_variable(c, argc, argv, 1, &reply);

    if (status != 0) {
        return status;
    }
    value = value_get_string(reply, "value");
    if (value != NULL) {
        output(c->out, "%s\n", value);
    }
    else {
        status = bad_reply(c);
    }
    value_free(reply);
    return status;
}

static int command_limit(struct context *c, int argc, char **argv)
{
    const char *name = argc > 0 ? argv[0] : NULL;
    uint64_t limits[2] = {0, 0};
    const struct value *found;
    struct value *request;
    struct value *reply;
    int status;

    if (argc > 3) {
        return usage(c);
    }
    if (name != NULL && !parse_limit_name(name)) {
        output(c->err, TEXT_BAD_LIMIT_NAME, name);
        return STATUS_USAGE;
    }
    for (int i = 1; i < argc; i++) {
        if (!parse_limit(argv[i], &limits[i - 1])) {
            output(c->err, TEXT_BAD_LIMIT_VALUE, argv[i]);
            return STATUS_USAGE;
        }
    }
    request = request_new("limit");
    /* The limits are launchd's own, whoever asks. */
    value_add_string(request, "target", "system");
    if (name != NULL) {
        value_add_string(request, "name", name);
    }
    if (argc > 1) {
        value_add_uint64(request, "soft", limits[0]);
        value_add_uint64(request, "hard", limits[argc == 2 ? 0 : 1]);
        return request_do(c, request, name);
    }
    status = request_send(c, request, name, &reply, NULL);
    if (status != 0) {
        return status;
    }
    found = value_get_typed(reply, "limits", VALUE_ARRAY);
    status = found != NULL ? print_limits(c, found, name) : bad_reply(c);
    return finish(c, reply, NULL, status);
}

static int command_reboot(struct context *c, int argc, char **argv)
{
    /* The argument, and launchd's word for it. */
    static const struct {
        const char *name;
        const char *mode;
    } modes[] = {{"system", "restart"},
                 {"halt", "halt"},
                 {"userspace", "userspace"},
                 {"logout", "logout"},
                 {"apps", "apps"}};
    const char *name = argc > 0 ? argv[0] : modes[0].name;
    const char *mode = NULL;
    struct value *request;

    if (strcmp(name, "-s") == 0) {
        output(c->err, TEXT_OPTION_NOT_SUPPORTED, c->command, name);
        return STATUS_FAILED;
    }
    if (argc > 1) {
        return usage(c);
    }
    for (size_t i = 0; i < sizeof(modes) / sizeof(modes[0]); i++) {
        if (strcmp(name, modes[i].name) == 0) {
            mode = modes[i].mode;
        }
    }
    if (mode == NULL) {
        output(c->err, TEXT_BAD_REBOOT, name);
        return STATUS_USAGE;
    }
    request = request_new("reboot");
    value_add_string(request, "target", "system");
    value_add_string(request, "mode", mode);
    return request_do(c, request, name);
}

static int command_help(struct context *c, int argc, char **argv);

static const struct command {
    const char *name;
    int (*run)(struct context *c, int argc, char **argv);
    const char *usage;
    const char *summary;
} commands[] = {
#define COMMAND(id, name, arguments, summary) {name, command_##id, name " " arguments, summary},
    TEXT_COMMANDS(COMMAND)
#undef COMMAND
};

static const char *const unsupported[] = {TEXT_UNSUPPORTED_COMMANDS};

static const struct command *command_named(const char *name)
{
    for (size_t i = 0; i < sizeof(commands) / sizeof(commands[0]); i++) {
        if (strcmp(name, commands[i].name) == 0) {
            return &commands[i];
        }
    }
    return NULL;
}

/* Says why there is no such command. Never silence, and never success. */
static int no_command(struct context *c, const char *name)
{
    for (size_t i = 0; i < sizeof(unsupported) / sizeof(unsupported[0]); i++) {
        if (strcmp(name, unsupported[i]) == 0) {
            output(c->err, TEXT_NOT_SUPPORTED, name);
            return STATUS_FAILED;
        }
    }
    output(c->err, TEXT_UNKNOWN_COMMAND, name);
    return STATUS_USAGE;
}

int usage(struct context *c)
{
    output(c->err, TEXT_USAGE, command_named(c->command)->usage);
    return STATUS_USAGE;
}

static void help(FILE *file)
{
    output(file, TEXT_USAGE_ALL);
    for (size_t i = 0; i < sizeof(commands) / sizeof(commands[0]); i++) {
        output(file, TEXT_HELP_LINE, commands[i].usage, commands[i].summary);
    }
    output(file, TEXT_HELP_UNSUPPORTED);
    for (size_t i = 0; i < sizeof(unsupported) / sizeof(unsupported[0]); i++) {
        output(file, TEXT_HELP_NAME, unsupported[i]);
    }
}

static int command_help(struct context *c, int argc, char **argv)
{
    const struct command *command;

    if (argc > 1) {
        return usage(c);
    }
    if (argc == 0) {
        help(c->out);
        return 0;
    }
    command = command_named(argv[0]);
    if (command == NULL) {
        return no_command(c, argv[0]);
    }
    output(c->out, TEXT_HELP_LINE, command->usage, command->summary);
    return 0;
}

int launchctl_run(struct context *c, int argc, char **argv)
{
    const struct command *command;
    int status;

    if (argc < 2) {
        help(c->err);
        return STATUS_USAGE;
    }
    command = command_named(argv[1]);
    if (command == NULL) {
        return no_command(c, argv[1]);
    }
    c->command = command->name;
    status = command->run(c, argc - 2, argv + 2);
    errno = 0;
    if (fflush(c->out) != 0 || ferror(c->out)) {
        output(c->err, TEXT_CANNOT_WRITE, strerror(errno != 0 ? errno : EIO));
        status = status != 0 ? status : STATUS_FAILED;
    }
    return status;
}
