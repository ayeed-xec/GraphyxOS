/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* The commands that read property lists, those for the Disabled key, and submit. */

#include "launchctl.h"
#include "parse.h"
#include "texts.h"

#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

/* What to do with each property list. */
struct work {
    const struct target *target; /* a domain; NULL is the caller's own */
    bool write;                  /* -w */
    bool force;                  /* -F */
    bool all;                    /* all agents there are, whatever their session */
};

/* Whether the change was made comes in *done, whether it lasts in the status. */
static int set_enabled(struct context *c, const struct target *service, bool enable, bool *done)
{
    struct value *request = request_new(enable ? "enable" : "disable");
    struct value *reply;
    char text[TARGET_MAX];
    bool saved = false;
    int status;

    *done = false;
    target_format(service, text);
    request_target(request, service);
    status = request_send(c, request, text, &reply, NULL);
    if (status != 0) {
        return status;
    }
    *done = true;
    /* A reply that does not say it was saved is no reason to promise it. */
    if (!value_get_bool(reply, "saved", &saved) || !saved) {
        const char *reason = value_get_string(reply, "reason");

        output(c->err, TEXT_NOT_SAVED, text);
        if (reason != NULL && *reason != '\0') {
            output(c->err, TEXT_REASON, reason);
        }
        status = STATUS_FAILED;
    }
    value_free(reply);
    return status;
}

static int command_set_enabled(struct context *c, int argc, char **argv, bool enable)
{
    struct target target;
    bool done;
    int status;

    if (argc != 1) {
        return usage(c);
    }
    status = parse_target(c, argv[0], TARGET_SERVICE, &target);
    return status != 0 ? status : set_enabled(c, &target, enable, &done);
}

int command_enable(struct context *c, int argc, char **argv)
{
    return command_set_enabled(c, argc, argv, true);
}

int command_disable(struct context *c, int argc, char **argv)
{
    return command_set_enabled(c, argc, argv, false);
}

/* The service of the list in the domain of the work, or in the one that has its overrides. */
static int service_of(struct context *c, const struct work *work, const struct job *job,
                      struct target *service)
{
    memset(service, 0, sizeof(*service));
    if (work->target != NULL) {
        *service = *work->target;
    }
    else if (c->euid == 0) {
        service->kind = DOMAIN_SYSTEM;
    }
    else {
        /* gui/<uid> and user/<uid> share one set (ADR-414). */
        service->kind = DOMAIN_USER;
        service->uid = c->euid;
    }
    if (c->platform->plist_label(c->platform->ctx, job->bytes, job->length, service->label) != 0 ||
        !target_label_valid(service->label)) {
        output(c->err, TEXT_FILE, job->path, TEXT_FILE_NO_LABEL);
        return STATUS_FAILED;
    }
    return 0;
}

static int load_job(struct context *c, const struct job *job, void *arg)
{
    const struct work *work = arg;
    struct value *request;
    struct value *reply;
    bool disabled = false;
    int64_t error;
    int unsaved = 0;
    int status;

    if (work->write) {
        struct target service;
        bool done;

        status = service_of(c, work, job, &service);
        if (status != 0) {
            return status;
        }
        /* First, so that the service is not loaded as a disabled one. */
        unsaved = set_enabled(c, &service, true, &done);
        if (!done) {
            return unsaved;
        }
    }
    request = request_new("bootstrap");
    if (work->target != NULL) {
        request_target(request, work->target);
    }
    else {
        request_own_domain(c, request);
    }
    if (work->force) {
        value_add_bool(request, "force", true);
    }
    value_add(request, "plist", value_bytes(VALUE_DATA, job->bytes, job->length));
    status = request_send_but(c, request, job->path, work->all ? LAUNCHD_WRONG_SESSION : 0, &reply,
                              &error);
    if (status != 0) {
        /* A directory may have jobs for other sessions; the user has been told. */
        return job->from_directory && error == LAUNCHD_WRONG_SESSION ? unsaved : status;
    }
    if (value_get(reply, "disabled") != NULL && !value_get_bool(reply, "disabled", &disabled)) {
        value_free(reply);
        return bad_reply(c);
    }
    value_free(reply);
    if (disabled) {
        output(c->err, TEXT_IS_DISABLED, job->path);
        if (work->force) {
            output(c->err, TEXT_FORCE_FAILED, job->path);
        }
        if (work->force || !job->from_directory) {
            return LAUNCHD_DISABLED;
        }
    }
    return unsaved;
}

static int unload_job(struct context *c, const struct job *job, void *arg)
{
    const struct work *work = arg;
    struct target service;
    struct value *request;
    int first = 0;
    int status = service_of(c, work, job, &service);

    if (status != 0) {
        return status;
    }
    if (work->write) {
        bool done;

        /* First, so that nothing can start it again meanwhile. */
        first = set_enabled(c, &service, false, &done);
    }
    if (work->target != NULL) {
        request = request_new("bootout");
        request_target(request, &service);
    }
    else {
        request = request_new("remove");
        request_own_domain(c, request);
        value_add_string(request, "label", service.label);
    }
    status = request_do(c, request, job->path);
    return status != 0 ? status : first;
}

/* Returns the first status that is not 0, and an error when a path had nothing to load. */
static int visit_paths(struct context *c, int count, char **paths, job_visitor visit,
                       struct work *work)
{
    int first = 0;

    for (int i = 0; i < count; i++) {
        struct source source = {.path = paths[i]};
        const struct target *target = work->target;
        size_t found = 0;
        int status;

        if (c->euid == 0 && target != NULL &&
            (target->kind == DOMAIN_USER || target->kind == DOMAIN_GUI)) {
            /*
             * Root loads for the user what the user could load: the path is opened with the
             * user's rights, as the standard directories are. With root's rights a name that
             * the user put in a directory of theirs would show them a file only root may read.
             */
            source.as_user = true;
            source.user = target->uid;
        }
        status = files_visit(c, &source, visit, work, &found);
        if (status == 0 && found == 0) {
            output(c->err, TEXT_NOTHING_FOUND, paths[i]);
            status = STATUS_FAILED;
        }
        first = first != 0 ? first : status;
    }
    return first;
}

/* A standard directory, or one in the home of user. Those need not be there. */
static int visit_standard(struct context *c, const char *directory, const uid_t *user,
                          job_visitor visit, struct work *work, size_t *found)
{
    struct source source = {.optional = true, .root_only = user == NULL, .as_user = user != NULL};
    char home[PATH_MAX] = "";
    char path[PATH_MAX];
    int length;

    if (user != NULL) {
        int error = c->platform->home_directory(c->platform->ctx, *user, home, sizeof(home));

        if (error == 0 && home[0] != '/') {
            error = ENOENT;
        }
        if (error != 0) {
            output(c->err, TEXT_NO_HOME, (long long)*user, strerror(error));
            return STATUS_FAILED;
        }
        source.user = *user;
    }
    length = snprintf(path, sizeof(path), "%s%s%s", c->root, home, directory);
    if (length < 0 || (size_t)length >= sizeof(path)) {
        output(c->err, TEXT_FILE, directory, TEXT_FILE_NAME);
        return STATUS_FAILED;
    }
    source.path = path;
    return files_visit(c, &source, visit, work, found);
}

int command_bootstrap(struct context *c, int argc, char **argv)
{
    struct target target;
    struct work work = {.target = &target};
    struct value *request;
    size_t found = 0;
    int first;
    int status;

    if (argc < 1) {
        return usage(c);
    }
    status = parse_target(c, argv[0], TARGET_DOMAIN, &target);
    if (status != 0) {
        return status;
    }
    if (argc > 1) {
        return visit_paths(c, argc - 1, argv + 1, load_job, &work);
    }
    request = request_new("bootstrap");
    request_target(request, &target);
    first = request_do(c, request, argv[0]);
    if (first != 0 || (target.kind != DOMAIN_USER && target.kind != DOMAIN_GUI)) {
        return first;
    }
    /* Agents for other sessions are in the same directories: launchd takes those that fit. */
    work.all = true;
    first = visit_standard(c, "/System/Library/LaunchAgents", NULL, load_job, &work, &found);
    status = visit_standard(c, "/Library/LaunchAgents", NULL, load_job, &work, &found);
    first = first != 0 ? first : status;
    status = visit_standard(c, "/Library/LaunchAgents", &target.uid, load_job, &work, &found);
    return first != 0 ? first : status;
}

int command_bootout(struct context *c, int argc, char **argv)
{
    struct target target;
    struct work work = {.target = &target};
    struct value *request;
    int status;

    if (argc < 1) {
        return usage(c);
    }
    status = parse_target(c, argv[0], argc > 1 ? TARGET_DOMAIN : TARGET_ANY, &target);
    if (status != 0) {
        return status;
    }
    if (argc > 1) {
        return visit_paths(c, argc - 1, argv + 1, unload_job, &work);
    }
    request = request_new("bootout");
    request_target(request, &target);
    return request_do(c, request, argv[0]);
}

/* The domain whose session type is the one of -S. Returns a status. */
static int session_target(struct context *c, const char *type, struct target *target)
{
    memset(target, 0, sizeof(*target));
    target->uid = c->euid;
    if (strcmp(type, "Aqua") == 0) {
        target->kind = DOMAIN_GUI;
    }
    else if (strcmp(type, "Background") == 0) {
        target->kind = DOMAIN_USER;
    }
    else if (strcmp(type, "System") == 0) {
        target->kind = DOMAIN_SYSTEM;
        target->uid = 0;
    }
    else if (strcmp(type, "LoginWindow") == 0 || strcmp(type, "StandardIO") == 0) {
        output(c->err, TEXT_SESSION_NOT_SUPPORTED, type);
        return STATUS_FAILED;
    }
    else {
        output(c->err, TEXT_BAD_SESSION, type);
        return STATUS_USAGE;
    }
    return 0;
}

/* The directories of -D: those of daemons, or with -S those of agents. */
static int visit_search_domain(struct context *c, const char *domain, bool agents,
                               job_visitor visit, struct work *work)
{
    static const struct {
        const char *name;
        const char *daemons;
        const char *agents;
    } places[] = {
        {"system", "/System/Library/LaunchDaemons", "/System/Library/LaunchAgents"},
        {"local", "/Library/LaunchDaemons", "/Library/LaunchAgents"},
        {"network", "/Network/Library/LaunchDaemons", "/Network/Library/LaunchAgents"},
        {"user", NULL, "/Library/LaunchAgents"},
    };
    bool all = strcmp(domain, "all") == 0;
    bool matched = false;
    size_t found = 0;
    int first = 0;

    for (size_t i = 0; i < sizeof(places) / sizeof(places[0]); i++) {
        const char *directory = agents ? places[i].agents : places[i].daemons;
        int status;

        if (directory == NULL || (!all && strcmp(domain, places[i].name) != 0)) {
            continue;
        }
        matched = true;
        status = visit_standard(c, directory, places[i].daemons == NULL ? &c->euid : NULL, visit,
                                work, &found);
        first = first != 0 ? first : status;
    }
    if (!matched) {
        output(c->err, TEXT_BAD_SEARCH_DOMAIN, domain);
        return STATUS_USAGE;
    }
    if (first == 0 && found == 0) {
        output(c->err, TEXT_NOTHING_FOUND, domain);
        first = STATUS_FAILED;
    }
    return first;
}

static int load_or_unload(struct context *c, int argc, char **argv, job_visitor visit)
{
    struct options options = {.argc = argc, .argv = argv};
    struct target target;
    struct work work = {0};
    const char *search = NULL;
    int first = 0;
    int option;
    int status;

    while ((option = option_next(&options, "wFS:D:")) != 0) {
        switch (option) {
        case 'w':
            work.write = true;
            break;
        case 'F':
            work.force = true;
            break;
        case 'S':
            status = session_target(c, options.value, &target);
            if (status != 0) {
                return status;
            }
            work.target = &target;
            break;
        case 'D':
            search = options.value;
            break;
        default:
            return usage(c);
        }
    }
    if (search == NULL && options.index == argc) {
        return usage(c);
    }
    if (search != NULL) {
        /* An agent has no business in the system domain, which would take it. */
        bool agents = work.target != NULL && work.target->kind != DOMAIN_SYSTEM;

        first = visit_search_domain(c, search, agents, visit, &work);
        if (first == STATUS_USAGE) {
            return first;
        }
    }
    status = visit_paths(c, argc - options.index, argv + options.index, visit, &work);
    return first != 0 ? first : status;
}

int command_load(struct context *c, int argc, char **argv)
{
    return load_or_unload(c, argc, argv, load_job);
}

int command_unload(struct context *c, int argc, char **argv)
{
    return load_or_unload(c, argc, argv, unload_job);
}

/* ---- submit ---- */

/* The text of a property list; once failed, the rest changes nothing. */
struct writer {
    char *bytes;
    size_t length;
    int error;
};

static void write_bytes(struct writer *w, const char *bytes, size_t length)
{
    if (w->error == 0 && length > PLIST_FILE_MAX - w->length) {
        w->error = E2BIG;
    }
    if (w->error == 0) {
        memcpy(w->bytes + w->length, bytes, length);
        w->length += length;
    }
}

static void write_text(struct writer *w, const char *text)
{
    write_bytes(w, text, strlen(text));
}

/* XML 1.0 has no way to write most control characters, and is made of characters. */
static bool fits_xml(const char *text)
{
    const unsigned char *bytes = (const unsigned char *)text;
    size_t length = strlen(text);

    for (size_t i = 0; i < length;) {
        unsigned c;
        size_t size = utf8_decode(bytes + i, length - i, &c);

        if (size == 0 || (c < 0x20 && c != '\t' && c != '\n' && c != '\r') || c == 0xfffe ||
            c == 0xffff) {
            return false;
        }
        i += size;
    }
    return true;
}

static void write_string(struct writer *w, const char *text)
{
    write_text(w, "<string>");
    for (; *text != '\0'; text++) {
        switch (*text) {
        case '&':
            write_text(w, "&amp;");
            break;
        case '<':
            write_text(w, "&lt;");
            break;
        case '>':
            write_text(w, "&gt;");
            break;
        case '\r':
            /* As itself it would be read as a line feed. */
            write_text(w, "&#13;");
            break;
        default:
            write_bytes(w, text, 1);
        }
    }
    write_text(w, "</string>\n");
}

static void write_pair(struct writer *w, const char *key, const char *value)
{
    if (value != NULL) {
        write_text(w, "<key>");
        write_text(w, key);
        write_text(w, "</key>");
        write_string(w, value);
    }
}

int command_submit(struct context *c, int argc, char **argv)
{
    struct options options = {.argc = argc, .argv = argv};
    const char *label = NULL;
    const char *program = NULL;
    const char *out = NULL;
    const char *err = NULL;
    struct writer w = {0};
    struct value *request;
    int option;

    while ((option = option_next(&options, "l:p:o:e:")) != 0) {
        switch (option) {
        case 'l':
            label = options.value;
            break;
        case 'p':
            program = options.value;
            break;
        case 'o':
            out = options.value;
            break;
        case 'e':
            err = options.value;
            break;
        default:
            return usage(c);
        }
    }
    if (label == NULL || options.index == argc) {
        return usage(c);
    }
    if (!target_label_valid(label)) {
        output(c->err, TEXT_BAD_LABEL, label);
        return STATUS_USAGE;
    }
    for (int i = 0; i < argc; i++) {
        if (!fits_xml(argv[i])) {
            output(c->err, TEXT_BAD_ARGUMENT, argv[i]);
            return STATUS_USAGE;
        }
    }
    w.bytes = malloc(PLIST_FILE_MAX);
    if (w.bytes == NULL) {
        output(c->err, TEXT_NO_MEMORY);
        return STATUS_FAILED;
    }
    write_text(&w, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<plist version=\"1.0\">\n<dict>\n");
    write_pair(&w, "Label", label);
    write_pair(&w, "Program", program);
    write_text(&w, "<key>ProgramArguments</key><array>\n");
    for (int i = options.index; i < argc; i++) {
        write_string(&w, argv[i]);
    }
    write_text(&w, "</array>\n");
    write_pair(&w, "StandardOutPath", out);
    write_pair(&w, "StandardErrorPath", err);
    /* The manual page: submit also keeps the program alive in the event of failure. */
    write_text(&w, "<key>RunAtLoad</key><true/>\n"
                   "<key>KeepAlive</key><dict><key>SuccessfulExit</key><false/></dict>\n"
                   "</dict>\n</plist>\n");
    if (w.error != 0) {
        free(w.bytes);
        output(c->err, TEXT_SUBMIT_TOO_LARGE);
        return STATUS_USAGE;
    }
    request = request_new("submit");
    request_own_domain(c, request);
    value_add(request, "plist", value_bytes(VALUE_DATA, w.bytes, w.length));
    free(w.bytes);
    return request_do(c, request, label);
}
