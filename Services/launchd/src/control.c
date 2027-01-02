/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The control requests (control.h). Every request goes the same way: the bytes
 * are checked, then version, op and target are read, then access_check says yes
 * or no, and only then is anything looked up. Who asks comes from the audit
 * token, never from the message.
 *
 * A reply right is used in three places only: respond(), when the handler has
 * returned, and waiting_done() and next_done(), when a record took the right along. Answers of a
 * few fields, which includes every error, are made in a buffer on the stack: a
 * change that was made is never reported as failed for want of memory, and a
 * client hears ENOMEM instead of nothing.
 */

#include "control.h"

#include "access.h"
#include "activity.h"
#include "control_wire.h"
#include "endpoint.h"
#include "events.h"
#include "manage.h"
#include "map.h"
#include "platform.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#define CONTROL_VERSION 1u
#define WAITING_MAX 256u
#define WAITING_USER_MAX 16u
/* Users together leave some, so that root can always end what they do. */
#define WAITING_ROOT 32u
/*
 * Requests for the next activity wait for days, so they take no place of the others. What
 * one user can have of them is bounded by activity.c: one for a process, and only while it
 * has an activity, of which a user has 256. These bound what many users have together.
 */
#define NEXT_MAX 4096u
#define NEXT_ROOT 1024u
/*
 * events-next and events-take wait in the same places, and nothing else bounds how many of
 * them the jobs of one user have. So one user has a share: an eighth of all, which is six
 * users' shares in what root leaves to them (4096 - 1024 = 6 * 512). A process has one
 * activity-next and one request for each stream it takes part in, so 512 is more than the
 * jobs of a user need. Root's own are bounded by NEXT_MAX alone: the system's daemons are
 * all root's.
 */
#define NEXT_USER_MAX 512u
#define OP_NAME_MAX 32
#define SIGNAL_MAX 31
/* What a list leaves for the fields after it, "truncated" among them. */
#define REPLY_ROOM 4096u
/* A handler's result: a waiter has the reply right now. */
#define ANSWERED_LATER (-1)

struct control {
    struct runtime *rt;
    struct waiting *waiting;
    size_t nwaiting;
    struct next_request *nexts;
    size_t nnexts;
    struct map next_users;       /* how many of them each user has, by uid */
    uint64_t unsupported_logged; /* criteria of activities */
};

/*
 * A request whose answer waits for a service or for the disk. It names neither
 * service nor domain: whoever calls done says all that the answer needs. After
 * control_destroy it has no control and no reply right, and lives on until then,
 * because manage.c and overrides.c still have it in their lists.
 */
struct waiting {
    struct waiting *next;
    struct waiting **link;
    struct control *control;
    struct alloc mem;
    control_reply_t reply;
    uint64_t message_id;
    uid_t uid;
    enum operation op;
    unsigned char *answer; /* what is said whatever the wait ends with, or NULL */
    size_t length;
    union {
        struct service_waiter service;
        struct override_waiter override;
    } on;
};

/* The requests of one user that are kept. It goes with the last. */
struct next_user {
    struct map_node by_uid;
    size_t count;
};

/*
 * An activity-next, events-next, events-take or wait-exit. As struct waiting, it may outlive its
 * control. One of the four waiters is used.
 */
struct next_request {
    struct next_request *next;
    struct next_request **link;
    struct control *control;
    struct next_user *user; /* while it is in the list of its control */
    struct alloc mem;
    control_reply_t reply;
    uint64_t message_id;
    struct activity_waiter waiter;
    struct events_publisher_waiter publisher;
    struct events_subscriber_waiter subscriber;
    struct service_waiter service;
};

/* Memory for a writer whose answer is known to be small. */
struct small {
    unsigned char bytes[1024];
};

enum target_rule {
    TARGET_NONE,    /* about launchd itself: "system" or nothing */
    TARGET_DOMAIN,  /* a domain, named */
    TARGET_SERVICE, /* a service, named */
    TARGET_ANY,     /* either, named */
    TARGET_SHORT,   /* a domain, or nothing for that of the port */
    TARGET_LABEL,   /* as TARGET_SHORT, and "label" */
    TARGET_LIST,    /* as TARGET_SHORT, and "label" if there is one */
    TARGET_SELF,    /* the process that asks: it needs no right for that */
};

struct request {
    struct control *control;
    struct runtime *rt;
    const struct control_request *in;
    struct control_view view;
    enum operation op;
    struct target target;
    enum access access;
    const char *reason; /* of an error; NULL when there is no more to say */
    struct control_writer out;
};

struct operation_entry {
    const char *name;
    enum operation op;
    enum target_rule rule;
    bool large; /* the answer has no small bound, so it needs memory */
    int (*run)(struct request *r);
};

/* ---- answers ---- */

static void *small_alloc(void *ctx, size_t size)
{
    struct small *small = ctx;

    return size <= sizeof(small->bytes) ? small->bytes : NULL;
}

/* The writer has one block, so to move it is to leave it where it is. */
static void *small_realloc(void *ctx, void *bytes, size_t size)
{
    (void)bytes;
    return small_alloc(ctx, size);
}

static void small_free(void *ctx, void *bytes)
{
    (void)ctx;
    (void)bytes;
}

static struct alloc small_memory(struct small *small)
{
    struct alloc mem = {small, small_alloc, small_realloc, small_free};

    return mem;
}

static void begin(struct control_writer *w, const struct alloc *mem, int error)
{
    control_writer_init(w, mem);
    control_put_uint64(w, "version", CONTROL_VERSION);
    control_put_int64(w, "error", error);
}

/*
 * Finishes the writer and sends what it has. 0 when the answer is on its way. An error
 * with *kept when there is no answer to send: the right is still there, for another one. An
 * error without it when the platform could not send the answer: the right went with it, and
 * the client has nothing.
 */
static int send(const struct platform *platform, control_reply_t reply, uint64_t message_id,
                struct control_writer *w, bool *kept)
{
    struct alloc mem = w->mem;
    unsigned char *bytes;
    size_t length;
    int error = control_writer_finish(w, message_id, &bytes, &length);

    *kept = error != 0;
    if (error != 0) {
        return error;
    }
    error = platform->control_reply(platform->ctx, reply, bytes, length);
    mem.free(mem.ctx, bytes);
    return error;
}

static void send_error(const struct platform *platform, control_reply_t reply, uint64_t message_id,
                       int error, const char *reason)
{
    struct small small;
    struct alloc mem = small_memory(&small);
    struct control_writer w;
    char text[256];
    bool kept;

    begin(&w, &mem, error);
    if (reason != NULL) {
        (void)snprintf(text, sizeof(text), "%s", reason);
        control_put_string(&w, "reason", text);
    }
    /* An error that cannot be sent is lost: the client sees that its right is gone. */
    if (send(platform, reply, message_id, &w, &kept) != 0 && kept) {
        (void)platform->control_reply(platform->ctx, reply, NULL, 0);
    }
}

static int fail(struct request *r, int error, const char *reason)
{
    r->reason = reason;
    return error;
}

static int no_service(struct request *r)
{
    return manage_find_domain(r->rt, &r->target) == NULL
               ? fail(r, MANAGE_NO_DOMAIN, "no such domain")
               : fail(r, MANAGE_NO_SERVICE, "no such service in the domain");
}

static struct domain *find_domain(struct request *r)
{
    struct domain *domain = manage_find_domain(r->rt, &r->target);

    if (domain == NULL) {
        r->reason = "no such domain";
    }
    return domain;
}

/* ---- answers that wait ---- */

static struct waiting *waiting_begin(struct request *r, int *error)
{
    struct control *control = r->control;
    struct waiting *w;
    unsigned same = 0;

    /* The list is never longer than WAITING_MAX. */
    for (w = control->waiting; w != NULL; w = w->next) {
        same += w->uid == r->in->euid;
    }
    if (control->nwaiting >= WAITING_MAX ||
        (r->in->euid != 0 &&
         (same >= WAITING_USER_MAX || control->nwaiting >= WAITING_MAX - WAITING_ROOT))) {
        *error = fail(r, EAGAIN, "too many requests wait for an answer");
        return NULL;
    }
    w = r->rt->mem.alloc(r->rt->mem.ctx, sizeof(*w));
    if (w == NULL) {
        *error = ENOMEM;
        return NULL;
    }
    memset(w, 0, sizeof(*w));
    w->control = control;
    w->mem = r->rt->mem;
    w->reply = r->in->reply;
    w->message_id = r->view.message_id;
    w->uid = r->in->euid;
    w->op = r->op;
    w->next = control->waiting;
    w->link = &control->waiting;
    if (w->next != NULL) {
        w->next->link = &w->next;
    }
    control->waiting = w;
    control->nwaiting++;
    return w;
}

static void waiting_unlink(struct waiting *w)
{
    *w->link = w->next;
    if (w->next != NULL) {
        w->next->link = w->link;
    }
    w->control->nwaiting--;
    w->control = NULL;
}

/* The work has begun, and the record may be gone already; or it has not. */
static int waiting_begun(struct waiting *w, int error)
{
    if (error == 0) {
        return ANSWERED_LATER;
    }
    waiting_unlink(w);
    w->mem.free(w->mem.ctx, w);
    return error;
}

static void waiting_done(struct waiting *w, int error, pid_t pid)
{
    if (w->control != NULL && w->answer != NULL) {
        const struct platform *platform = w->control->rt->platform;

        waiting_unlink(w);
        /* What was asked for is done. An answer that is lost changes nothing of it. */
        (void)platform->control_reply(platform->ctx, w->reply, w->answer, w->length);
    }
    else if (w->control != NULL) {
        const struct platform *platform = w->control->rt->platform;
        bool saves = w->op == OP_ENABLE || w->op == OP_DISABLE;
        struct small small;
        struct alloc mem = small_memory(&small);
        struct control_writer out;
        char text[64];
        bool kept;

        waiting_unlink(w);
        /* The setting holds until the next restart even if it is not on the disk. */
        begin(&out, &mem, saves ? 0 : error);
        if (saves) {
            control_put_bool(&out, "saved", error == 0);
            if (error != 0) {
                (void)snprintf(text, sizeof(text), "the setting was not written: error %d", error);
                control_put_string(&out, "reason", text);
            }
        }
        else if (error == EINPROGRESS) {
            control_put_string(&out, "reason", "not finished yet");
        }
        if (w->op == OP_KICKSTART && pid > 0) {
            control_put_int64(&out, "pid", pid);
        }
        if (send(platform, w->reply, w->message_id, &out, &kept) != 0 && kept) {
            (void)platform->control_reply(platform->ctx, w->reply, NULL, 0);
        }
    }
    w->mem.free(w->mem.ctx, w->answer);
    w->mem.free(w->mem.ctx, w);
}

static void service_done(struct service_waiter *waiter, int error, pid_t pid)
{
    struct waiting *w = (void *)((char *)waiter - offsetof(struct waiting, on.service));

    waiting_done(w, error, pid);
}

static void override_done(struct override_waiter *waiter, int error)
{
    struct waiting *w = (void *)((char *)waiter - offsetof(struct waiting, on.override));

    waiting_done(w, error, 0);
}

/* ---- what is described ---- */

/*
 * After an entry of a list: whether it stays and the next one may come. One that
 * does not fit is taken back whole.
 */
static bool entry_fits(struct control_writer *w, struct control_mark mark, bool *truncated)
{
    if (w->error == E2BIG || (w->error == 0 && w->length > CONTROL_REPLY_MAX - REPLY_ROOM)) {
        control_rewind(w, mark);
        *truncated = true;
        return false;
    }
    return w->error == 0;
}

static void put_strings(struct control_writer *w, const char *key, char *const *strings,
                        size_t count, bool *truncated)
{
    control_open_array(w, key);
    for (size_t i = 0; i < count; i++) {
        struct control_mark mark = control_mark(w);

        control_put_string(w, NULL, strings[i]);
        if (!entry_fits(w, mark, truncated)) {
            break;
        }
    }
    control_close(w);
}

static void put_last_exit(struct control_writer *w, const struct service *service)
{
    if (service->last_exit_ms != 0) {
        control_put_int64(w, "last_exit_status", service->last_status);
        control_put_int64(w, "last_exit_signal", service->last_signal);
        if (exits_get(&service->exits, 0) != NULL) {
            char text[96];

            exits_describe(exits_get(&service->exits, 0), text, sizeof(text));
            control_put_string(w, "last_exit", text);
        }
    }
}

/* What the service has names for, those that it registered itself among them. */
static bool put_endpoints(struct control_writer *w, struct runtime *rt,
                          const struct service *service, bool with_label, bool *truncated)
{
    const struct endpoint *endpoint = endpoint_first_of(rt->endpoints, service->id);

    for (; endpoint != NULL; endpoint = endpoint->owner_next) {
        struct control_mark mark = control_mark(w);

        control_open_dictionary(w, NULL);
        control_put_string(w, "name", endpoint->name);
        control_put_bool(w, "active", endpoint->state == ENDPOINT_MOVED);
        if (with_label) {
            control_put_string(w, "label", service->def.label);
        }
        control_close(w);
        if (!entry_fits(w, mark, truncated)) {
            return false;
        }
    }
    return true;
}

static void put_target(struct control_writer *w, const char *key, const struct domain *domain)
{
    struct target target;
    char text[TARGET_MAX];

    memset(&target, 0, sizeof(target));
    manage_target_of(domain, &target);
    (void)target_format(&target, text);
    control_put_string(w, key, text);
}

static void describe_service(struct request *r, const struct service *service)
{
    const struct definition *def = &service->def;
    struct control_writer *w = &r->out;
    bool truncated = false;

    control_open_dictionary(w, "service");
    control_put_string(w, "label", def->label);
    put_target(w, "domain", service->domain);
    control_put_string(w, "state", state_name(service->state));
    if (def->program != NULL) {
        control_put_string(w, "program", def->program);
    }
    if (service->pid > 0) {
        control_put_int64(w, "pid", service->pid);
    }
    control_put_uint64(w, "runs", service->runs);
    control_put_uint64(w, "crashes", service->crashes);
    put_last_exit(w, service);
    control_put_string(w, "because", manage_because(service));
    control_put_uint64(w, "throttle_ms", def->throttle_ms);
    control_put_uint64(w, "exit_timeout_ms", def->exit_timeout_ms);
    control_put_bool(w, "disabled", service_disabled(service));
    control_open_array(w, "endpoints");
    (void)put_endpoints(w, r->rt, service, false, &truncated);
    control_close(w);
    if (r->access == ACCESS_FULL) {
        put_strings(w, "arguments", def->argv, def->nargv, &truncated);
        put_strings(w, "environment", def->envp, def->nenvp, &truncated);
    }
    control_close(w);
    if (truncated) {
        control_put_bool(w, "truncated", true);
    }
}

static void put_services(struct control_writer *w, const struct domain *domain, bool *truncated)
{
    control_open_array(w, "services");
    for (const struct service *s = domain->services; s != NULL; s = s->next) {
        struct control_mark mark = control_mark(w);

        control_open_dictionary(w, NULL);
        control_put_string(w, "label", s->def.label);
        if (s->pid > 0) {
            control_put_int64(w, "pid", s->pid);
        }
        put_last_exit(w, s);
        control_close(w);
        if (!entry_fits(w, mark, truncated)) {
            break;
        }
    }
    control_close(w);
}

static void describe_domain(struct request *r, struct domain *domain)
{
    const struct domain *parent = manage_parent(r->rt, domain);
    const struct environment *env = manage_environment(domain);
    struct control_writer *w = &r->out;
    bool truncated = false;

    control_open_dictionary(w, "domain");
    put_target(w, "target", domain);
    control_put_string(w, "type", session_type_name(session_type_of(domain->kind)));
    if (parent != NULL) {
        put_target(w, "parent", parent);
    }
    /* First, because it has a bound of its own and the services may take the rest. */
    if (r->access == ACCESS_FULL && env != NULL) {
        put_strings(w, "environment", env->entries, env->count, &truncated);
    }
    put_services(w, domain, &truncated);
    control_open_array(w, "endpoints");
    for (const struct service *s = domain->services; s != NULL; s = s->next) {
        if (!put_endpoints(w, r->rt, s, true, &truncated)) {
            break;
        }
    }
    control_close(w);
    control_close(w);
    if (truncated) {
        control_put_bool(w, "truncated", true);
    }
}

/* ---- one function for each op ---- */

/* bootstrap and submit of a service. */
/*
 * The job is loaded, and r->out says so. The answer goes out when the job is ready, so that who
 * has it can touch a path or connect at once. Without room to wait it goes out now.
 */
static int answer_when_ready(struct request *r, struct service *service)
{
    const struct platform *platform = r->rt->platform;
    struct waiting *w;
    unsigned char *bytes;
    size_t length;
    int error;

    if (manage_ready(service)) {
        return 0;
    }
    w = waiting_begin(r, &error);
    if (w == NULL) {
        r->reason = NULL;
        return 0;
    }
    error = control_writer_finish(&r->out, r->view.message_id, &bytes, &length);
    if (error != 0) {
        return waiting_begun(w, error);
    }
    w->answer = w->mem.alloc(w->mem.ctx, length);
    if (w->answer == NULL) {
        (void)waiting_begun(w, ENOMEM);
        (void)platform->control_reply(platform->ctx, r->in->reply, bytes, length);
        return ANSWERED_LATER;
    }
    memcpy(w->answer, bytes, length);
    w->length = length;
    w->on.service.done = service_done;
    manage_wait_ready(r->rt, service, &w->on.service);
    return ANSWERED_LATER;
}

static int load_service(struct request *r, bool with_disabled)
{
    const unsigned char *plist;
    size_t length;
    const char *why = NULL;
    struct service *service = NULL;
    struct domain *domain;
    bool force = false;
    int error = control_get_data(&r->view, "plist", &plist, &length);

    if (error != 0) {
        return fail(r, EINVAL, "\"plist\" has to be data");
    }
    if (control_get_bool(&r->view, "force", &force) == EINVAL) {
        return fail(r, EINVAL, "\"force\" has to be a bool");
    }
    domain = find_domain(r);
    if (domain == NULL) {
        return MANAGE_NO_DOMAIN;
    }
    error = manage_load(r->rt, domain, plist, length, force, &service, &why);
    if (error != 0) {
        return fail(r, error, why);
    }
    if (service != NULL) {
        control_put_string(&r->out, "label", service->def.label);
        if (with_disabled) {
            control_put_bool(&r->out, "disabled", service_disabled(service));
        }
        return answer_when_ready(r, service);
    }
    return 0;
}

static bool has_plist(const struct control_view *view)
{
    const unsigned char *bytes;
    size_t length;

    return control_get_data(view, "plist", &bytes, &length) != ENOENT;
}

/* A new domain is there when the saved state of its user has been read. */
static int run_bootstrap(struct request *r)
{
    struct waiting *w;
    int error;

    if (has_plist(&r->view)) {
        return load_service(r, true);
    }
    w = waiting_begin(r, &error);
    if (w == NULL) {
        return error;
    }
    w->on.service.condition = SERVICE_RUNS;
    w->on.service.done = service_done;
    return waiting_begun(w, manage_create_domain(r->rt, &r->target, &w->on.service));
}

static int run_submit(struct request *r)
{
    return load_service(r, false);
}

/* bootout of a service, and remove. */
static int run_remove(struct request *r)
{
    struct service *service = manage_find_service(r->rt, &r->target);
    struct waiting *w;
    int error;

    if (service == NULL) {
        return no_service(r);
    }
    w = waiting_begin(r, &error);
    if (w == NULL) {
        return error;
    }
    w->on.service.condition = SERVICE_GONE;
    w->on.service.done = service_done;
    return waiting_begun(w, manage_remove(r->rt, service, &w->on.service));
}

static int run_bootout(struct request *r)
{
    struct domain *domain;
    struct waiting *w;
    int error;

    if (r->target.label[0] != '\0') {
        return run_remove(r);
    }
    if (r->target.kind == DOMAIN_SYSTEM) {
        return fail(r, ENOTSUP, "the system domain ends with the system");
    }
    domain = find_domain(r);
    if (domain == NULL) {
        return MANAGE_NO_DOMAIN;
    }
    w = waiting_begin(r, &error);
    if (w == NULL) {
        return error;
    }
    w->on.service.condition = SERVICE_GONE;
    w->on.service.done = service_done;
    return waiting_begun(w, manage_end_domain(r->rt, domain, &w->on.service));
}

/* enable and disable. The label need not be loaded. */
static int run_enable(struct request *r)
{
    struct domain *domain = find_domain(r);
    struct waiting *w;
    int error;

    if (domain == NULL) {
        return MANAGE_NO_DOMAIN;
    }
    w = waiting_begin(r, &error);
    if (w == NULL) {
        return error;
    }
    w->on.override.done = override_done;
    return waiting_begun(
        w, manage_set_enabled(r->rt, domain, r->target.label, r->op == OP_ENABLE, &w->on.override));
}

static int run_kickstart(struct request *r)
{
    struct service *service;
    struct waiting *w;
    bool kill = false;
    int error = control_get_bool(&r->view, "kill", &kill);

    if (error != 0 && error != ENOENT) {
        return fail(r, EINVAL, "\"kill\" has to be a bool");
    }
    service = manage_find_service(r->rt, &r->target);
    if (service == NULL) {
        return no_service(r);
    }
    w = waiting_begin(r, &error);
    if (w == NULL) {
        return error;
    }
    w->on.service.condition = SERVICE_RUNS;
    w->on.service.done = service_done;
    return waiting_begun(w, manage_start(r->rt, service, kill, &w->on.service));
}

static int run_kill(struct request *r)
{
    struct service *service;
    int64_t signal;

    if (control_get_int64(&r->view, "signal", &signal) != 0) {
        return fail(r, EINVAL, "\"signal\" has to be an int64");
    }
    if (signal < 1 || signal > SIGNAL_MAX) {
        return fail(r, EINVAL, "no such signal");
    }
    /* A job that does not end holds up its domain: the signal has to reach it there, too. */
    service = manage_find_leaving(r->rt, &r->target);
    return service != NULL ? manage_signal(r->rt, service, (int)signal) : no_service(r);
}

static int run_start(struct request *r)
{
    struct service *service = manage_find_service(r->rt, &r->target);

    return service != NULL ? manage_start(r->rt, service, false, NULL) : no_service(r);
}

static int run_stop(struct request *r)
{
    struct service *service = manage_find_service(r->rt, &r->target);

    return service != NULL ? manage_stop(r->rt, service) : no_service(r);
}

/* print, and list with a label. */
static int run_print(struct request *r)
{
    if (r->target.label[0] != '\0') {
        const struct service *service = manage_find_leaving(r->rt, &r->target);

        if (service == NULL) {
            return no_service(r);
        }
        describe_service(r, service);
    }
    else {
        struct domain *domain = find_domain(r);

        if (domain == NULL) {
            return MANAGE_NO_DOMAIN;
        }
        describe_domain(r, domain);
    }
    return 0;
}

static int run_list(struct request *r)
{
    const struct domain *domain;
    bool truncated = false;

    if (r->target.label[0] != '\0') {
        return run_print(r);
    }
    domain = find_domain(r);
    if (domain == NULL) {
        return MANAGE_NO_DOMAIN;
    }
    put_services(&r->out, domain, &truncated);
    if (truncated) {
        control_put_bool(&r->out, "truncated", true);
    }
    return 0;
}

struct override_list {
    struct control_writer *w;
    bool truncated;
};

static bool put_override(void *ctx, const char *label, bool enabled)
{
    struct override_list *list = ctx;
    struct control_mark mark = control_mark(list->w);

    control_put_bool(list->w, label, !enabled);
    return entry_fits(list->w, mark, &list->truncated);
}

static int run_print_disabled(struct request *r)
{
    struct override_list list = {.w = &r->out};
    const struct domain *domain = find_domain(r);
    const struct overrides *set;
    const char *problem;
    int error = 0;

    if (domain == NULL) {
        return MANAGE_NO_DOMAIN;
    }
    set = manage_overrides(r->rt, domain);
    control_open_dictionary(&r->out, "services");
    if (set != NULL) {
        overrides_each(set, put_override, &list);
    }
    control_close(&r->out);
    if (list.truncated) {
        control_put_bool(&r->out, "truncated", true);
    }
    problem = set != NULL ? overrides_problem(set, &error) : NULL;
    if (problem != NULL) {
        control_put_string(&r->out, "problem", problem);
        if (error != 0) {
            control_put_int64(&r->out, "problem_error", error);
        }
    }
    return 0;
}

static int run_blame(struct request *r)
{
    const struct service *service = manage_find_service(r->rt, &r->target);

    if (service == NULL) {
        return no_service(r);
    }
    control_put_string(&r->out, "because", manage_because(service));
    return 0;
}

/* setenv, getenv and unsetenv. */
static int run_environment(struct request *r)
{
    const struct alloc *mem = &r->rt->mem;
    size_t size = r->in->length; /* holds both strings: they lie in it side by side */
    struct domain *domain;
    struct environment *env;
    char *name;
    int error = ENOMEM;

    name = mem->alloc(mem->ctx, size);
    if (name == NULL) {
        return ENOMEM;
    }
    if (control_get_string(&r->view, "name", name, size) != 0) {
        mem->free(mem->ctx, name);
        return fail(r, EINVAL, "\"name\" has to be a string");
    }
    domain = find_domain(r);
    env = domain != NULL ? manage_environment(domain) : NULL;
    if (domain == NULL) {
        error = MANAGE_NO_DOMAIN;
    }
    else if (env == NULL) {
        error = ENOTSUP;
    }
    else if (r->op == OP_SETENV) {
        size_t used = strlen(name) + 1;
        char *value = name + used;

        error = control_get_string(&r->view, "value", value, size - used) == 0
                    ? environment_set(env, mem, name, value)
                    : fail(r, EINVAL, "\"value\" has to be a string");
        if (error == E2BIG) {
            r->reason = "a job of the domain could not start with it";
        }
    }
    else if (r->op == OP_UNSETENV) {
        error = environment_unset(env, mem, name);
        if (error == ENOENT) {
            r->reason = "the domain has no such variable";
        }
    }
    else {
        const char *value = environment_get(env, name);

        error = value != NULL ? 0 : fail(r, ENOENT, "the domain has no such variable");
        if (value != NULL) {
            control_put_string(&r->out, "value", value);
        }
    }
    mem->free(mem->ctx, name);
    return error;
}

/* The words of launchctl(1), in its order. */
static const struct {
    const char *name;
    enum rlimit_key key;
} limit_names[] = {
    {"cpu", LIMIT_CPU},         {"filesize", LIMIT_FSIZE}, {"data", LIMIT_DATA},
    {"stack", LIMIT_STACK},     {"core", LIMIT_CORE},      {"rss", LIMIT_RSS},
    {"memlock", LIMIT_MEMLOCK}, {"maxproc", LIMIT_NPROC},  {"maxfiles", LIMIT_NOFILE},
};

#define LIMIT_NAMES (sizeof(limit_names) / sizeof(limit_names[0]))

/* On the wire the largest number is "unlimited"; in struct limit that is below 0. */
static int get_limit(const struct control_view *view, const char *key, bool *have, int64_t *value)
{
    uint64_t number;
    int error = control_get_uint64(view, key, &number);

    if (error == ENOENT) {
        return 0;
    }
    if (error != 0 || (number > INT64_MAX && number != UINT64_MAX)) {
        return EINVAL;
    }
    *have = true;
    *value = number == UINT64_MAX ? -1 : (int64_t)number;
    return 0;
}

static void put_limit(struct control_writer *w, const char *key, bool have, int64_t value)
{
    if (have) {
        control_put_uint64(w, key, value < 0 ? UINT64_MAX : (uint64_t)value);
    }
}

static int run_limit(struct request *r)
{
    char name[16];
    size_t first = 0;
    size_t end = LIMIT_NAMES;
    struct limit limit = {0};
    struct limit now = {0};
    int error = control_get_string(&r->view, "name", name, sizeof(name));

    if (error == EINVAL) {
        return fail(r, EINVAL, "\"name\" has to be a string");
    }
    if (error != ENOENT) {
        while (error == 0 && first < end && strcmp(limit_names[first].name, name) != 0) {
            first++;
        }
        if (error != 0 || first == end) {
            return fail(r, EINVAL, "no such limit");
        }
        end = first + 1;
    }
    if (r->op == OP_LIMIT_SET) {
        if (error == ENOENT) {
            return fail(r, EINVAL, "no limit is named");
        }
        if (get_limit(&r->view, "soft", &limit.have_soft, &limit.soft) != 0 ||
            get_limit(&r->view, "hard", &limit.have_hard, &limit.hard) != 0) {
            return fail(r, EINVAL, "\"soft\" and \"hard\" have to be uint64");
        }
        /* The one that is not given stays. */
        error = manage_limit_get(r->rt, limit_names[first].key, &now);
        if (error != 0) {
            return error;
        }
        if (!limit.have_soft) {
            limit.soft = now.soft;
        }
        if (!limit.have_hard) {
            limit.hard = now.hard;
        }
        limit.have_soft = true;
        limit.have_hard = true;
        error = manage_limit_set(r->rt, limit_names[first].key, &limit);
        return error != EINVAL ? error : fail(r, error, "the soft limit is above the hard one");
    }
    control_open_array(&r->out, "limits");
    for (; first < end; first++) {
        memset(&limit, 0, sizeof(limit));
        error = manage_limit_get(r->rt, limit_names[first].key, &limit);
        if (error != 0) {
            return error;
        }
        control_open_dictionary(&r->out, NULL);
        control_put_string(&r->out, "name", limit_names[first].name);
        put_limit(&r->out, "soft", limit.have_soft, limit.soft);
        put_limit(&r->out, "hard", limit.have_hard, limit.hard);
        control_close(&r->out);
    }
    control_close(&r->out);
    return 0;
}

static int run_reboot(struct request *r)
{
    char mode[OP_NAME_MAX] = "";
    enum shutdown_mode kind;
    int error;

    error = control_get_string(&r->view, "mode", mode, sizeof(mode));
    if (error == EINVAL) {
        return fail(r, EINVAL, "\"mode\" has to be a string");
    }
    if (error == E2BIG) {
        return fail(r, EINVAL, "\"mode\" is not known");
    }
    if (mode[0] == '\0' || strcmp(mode, "system") == 0 || strcmp(mode, "restart") == 0) {
        kind = SHUTDOWN_RESTART;
    }
    else if (strcmp(mode, "halt") == 0) {
        kind = SHUTDOWN_HALT;
    }
    else if (strcmp(mode, "userspace") == 0 || strcmp(mode, "logout") == 0 ||
             strcmp(mode, "apps") == 0) {
        return fail(r, ENOTSUP, "not supported");
    }
    else {
        return fail(r, EINVAL, "\"mode\" is not known");
    }
    error = shutdown_begin(r->rt, kind, r->rt->platform->clock_monotonic_ms(r->rt->platform->ctx));
    if (error != 0) {
        return fail(r, error, error == EALREADY ? "the system is already going down" : "refused");
    }
    log_message(&r->rt->log, LOG_NOTE, "pid %d asked for the end of the system", (int)r->in->pid);
    return 0;
}

/* ---- activities ---- */

/* The bits of "unsupported": what a client named and launchd cannot see. */
static const char *const unsupported_criteria[] = {
    "AllowBattery",        "RequireScreenSleep", "PreventDeviceSleep",
    "RequireBatteryLevel", "RequireHDDSpinning", "Priority",
};

#define UNSUPPORTED_CRITERIA (sizeof(unsupported_criteria) / sizeof(unsupported_criteria[0]))

static struct activity_caller caller_of(const struct request *r)
{
    struct activity_caller caller;

    caller.pid = r->in->pid;
    caller.pid_version = r->in->token[7];
    caller.uid = r->in->euid;
    return caller;
}

static int get_identifier(struct request *r, char name[ACTIVITY_NAME_MAX])
{
    return control_get_string(&r->view, "identifier", name, ACTIVITY_NAME_MAX) == 0
               ? 0
               : fail(r, EINVAL, "\"identifier\" has to be a string of at most 127 bytes");
}

/* Seconds; 0 when there is no such key. */
static bool get_time(const struct control_view *view, const char *key, uint64_t *ms)
{
    uint64_t seconds = 0;
    int error = control_get_uint64(view, key, &seconds);

    if ((error != 0 && error != ENOENT) || seconds > MAX_SECONDS) {
        return false;
    }
    *ms = seconds * 1000u;
    return true;
}

static void log_unsupported(struct request *r, const char *name)
{
    uint64_t criteria = 0;

    (void)control_get_uint64(&r->view, "unsupported", &criteria);
    for (size_t i = 0; i < UNSUPPORTED_CRITERIA; i++) {
        uint64_t bit = 1u << i;

        if ((criteria & bit) != 0 && (r->control->unsupported_logged & bit) == 0) {
            r->control->unsupported_logged |= bit;
            log_message(&r->rt->log, LOG_NOTE, "activity %s: %s: not supported; ignored", name,
                        unsupported_criteria[i]);
        }
    }
}

static int put_activity(struct request *r, const struct activity_caller *caller, const char *name)
{
    struct activity_criteria criteria;
    enum activity_state state;
    int error = activity_get(r->rt, caller, name, &criteria, &state);

    if (error == 0) {
        control_put_uint64(&r->out, "state", (uint64_t)state);
        control_put_uint64(&r->out, "delay", criteria.delay_ms / 1000u);
        control_put_uint64(&r->out, "grace_period", criteria.grace_ms / 1000u);
        control_put_uint64(&r->out, "interval", criteria.interval_ms / 1000u);
        control_put_bool(&r->out, "repeating", criteria.repeating);
    }
    return error;
}

static int run_activity_set(struct request *r)
{
    struct activity_caller caller = caller_of(r);
    struct activity_criteria criteria = {0};
    char name[ACTIVITY_NAME_MAX];
    bool check_in = false;
    int error = get_identifier(r, name);

    if (error != 0) {
        return error;
    }
    if (control_get_bool(&r->view, "check_in", &check_in) == EINVAL ||
        control_get_bool(&r->view, "repeating", &criteria.repeating) == EINVAL ||
        !get_time(&r->view, "delay", &criteria.delay_ms) ||
        !get_time(&r->view, "grace_period", &criteria.grace_ms) ||
        !get_time(&r->view, "interval", &criteria.interval_ms)) {
        return fail(r, EINVAL, "the criteria are not valid");
    }
    error = activity_set(r->rt, &caller, name, check_in ? NULL : &criteria);
    if (error == ENOSPC) {
        return fail(r, error, "too many activities");
    }
    if (error != 0) {
        return error;
    }
    if (!check_in) {
        log_unsupported(r, name);
    }
    return put_activity(r, &caller, name);
}

static int run_activity_unset(struct request *r)
{
    struct activity_caller caller = caller_of(r);
    char name[ACTIVITY_NAME_MAX];
    int error = get_identifier(r, name);

    return error != 0 ? error : activity_unset(r->rt, &caller, name);
}

/* Without "state" it only asks. */
static int run_activity_state(struct request *r)
{
    struct activity_caller caller = caller_of(r);
    char name[ACTIVITY_NAME_MAX];
    uint64_t state = 0;
    int error = get_identifier(r, name);

    if (error != 0) {
        return error;
    }
    error = control_get_uint64(&r->view, "state", &state);
    if (error == ENOENT) {
        error = put_activity(r, &caller, name);
    }
    else if (error != 0 || state > ACTIVITY_DONE) {
        return fail(r, EINVAL, "\"state\" is no state");
    }
    else {
        error = activity_report(r->rt, &caller, name, (enum activity_state)state);
    }
    control_put_bool(&r->out, "defer", r->rt->shutting_down);
    return error;
}

static void next_unlink(struct next_request *n)
{
    *n->link = n->next;
    if (n->next != NULL) {
        n->next->link = n->link;
    }
    if (--n->user->count == 0) {
        map_remove(&n->control->next_users, &n->user->by_uid);
        n->mem.free(n->mem.ctx, n->user);
    }
    n->user = NULL;
    n->control->nnexts--;
    n->control = NULL;
}

static void next_done(struct activity_waiter *waiter, int error, const char *name,
                      enum activity_state state)
{
    struct next_request *n = (void *)((char *)waiter - offsetof(struct next_request, waiter));

    if (n->control != NULL) {
        const struct platform *platform = n->control->rt->platform;
        struct small small;
        struct alloc mem = small_memory(&small);
        struct control_writer out;
        bool kept;

        next_unlink(n);
        begin(&out, &mem, error);
        if (error == 0) {
            control_put_string(&out, "identifier", name);
            control_put_uint64(&out, "state", (uint64_t)state);
        }
        /*
         * activity.c needs no word of an answer that is lost: it gives the same activity
         * to the next request until the process reports a state of it.
         */
        if (send(platform, n->reply, n->message_id, &out, &kept) != 0 && kept) {
            (void)platform->control_reply(platform->ctx, n->reply, NULL, 0);
        }
    }
    n->mem.free(n->mem.ctx, n);
}

/* A record for a request that is answered later, in the list of its control. 0, EAGAIN, ENOMEM. */
static int next_new(struct request *r, struct next_request **out)
{
    struct control *control = r->control;
    uid_t uid = r->in->euid;
    struct next_user *user =
        MAP_ENTRY(map_first(&control->next_users, uid), struct next_user, by_uid);
    struct next_user *made = NULL;
    struct next_request *n;

    if (control->nnexts >= (uid == 0 ? NEXT_MAX : NEXT_MAX - NEXT_ROOT)) {
        return fail(r, EAGAIN, "too many requests wait for an answer");
    }
    if (uid != 0 && user != NULL && user->count >= NEXT_USER_MAX) {
        return fail(r, EAGAIN, "too many requests of this user wait for an answer");
    }
    n = r->rt->mem.alloc(r->rt->mem.ctx, sizeof(*n));
    if (n != NULL && user == NULL) {
        made = r->rt->mem.alloc(r->rt->mem.ctx, sizeof(*made));
        if (made == NULL) {
            r->rt->mem.free(r->rt->mem.ctx, n);
            n = NULL;
        }
    }
    if (n == NULL) {
        return ENOMEM;
    }
    if (made != NULL) {
        memset(made, 0, sizeof(*made));
        map_insert(&control->next_users, &r->rt->mem, &made->by_uid, uid);
        user = made;
    }
    user->count++;
    memset(n, 0, sizeof(*n));
    n->user = user;
    n->control = control;
    n->mem = r->rt->mem;
    n->reply = r->in->reply;
    n->message_id = r->view.message_id;
    n->next = control->nexts;
    n->link = &control->nexts;
    if (n->next != NULL) {
        n->next->link = &n->next;
    }
    control->nexts = n;
    control->nnexts++;
    *out = n;
    return 0;
}

static int run_activity_next(struct request *r)
{
    struct activity_caller caller = caller_of(r);
    struct next_request *n;
    int error = next_new(r, &n);

    if (error != 0) {
        return error;
    }
    n->waiter.done = next_done;
    error = activity_wait(r->rt, &caller, &n->waiter);
    if (error == 0) {
        return ANSWERED_LATER; /* the record may be gone already */
    }
    next_unlink(n);
    n->mem.free(n->mem.ctx, n);
    return error;
}

/* ---- the end of a job ---- */

static void wait_exit_done(struct service_waiter *waiter, int error, pid_t pid)
{
    struct next_request *n = (void *)((char *)waiter - offsetof(struct next_request, service));
    const struct exit_record *record = waiter->exit;

    (void)pid;
    if (n->control != NULL) {
        const struct platform *platform = n->control->rt->platform;
        struct small small;
        struct alloc mem = small_memory(&small);
        struct control_writer out;
        bool kept;

        next_unlink(n);
        begin(&out, &mem, error);
        if (error == 0 && record != NULL) {
            control_put_int64(&out, "pid", record->pid);
            control_put_int64(&out, "status", record->status);
            control_put_int64(&out, "signal", record->signal);
            control_put_uint64(&out, "reason_space", record->reason.space);
            control_put_uint64(&out, "reason_code", record->reason.code);
            control_put_uint64(&out, "ran_ms", record->ran_ms);
            control_put_bool(&out, "by_launchd", record->by_launchd);
            control_put_bool(&out, "timed_out", record->timed_out);
        }
        if (send(platform, n->reply, n->message_id, &out, &kept) != 0 && kept) {
            (void)platform->control_reply(platform->ctx, n->reply, NULL, 0);
        }
    }
    n->mem.free(n->mem.ctx, n);
}

static int run_wait_exit(struct request *r)
{
    struct service *service = manage_find_service(r->rt, &r->target);
    struct next_request *n;
    int error;

    if (service == NULL) {
        return no_service(r);
    }
    /* It may wait as long as the job runs, so it does not take one of the few short waits. */
    error = next_new(r, &n);
    if (error != 0) {
        return error;
    }
    n->service.done = wait_exit_done;
    manage_wait_exit(r->rt, service, &n->service);
    return ANSWERED_LATER;
}

/* ---- event streams (events.c) ---- */

static struct events_caller events_caller_of(const struct request *r)
{
    struct events_caller caller;

    caller.pid = r->in->pid;
    caller.pid_version = r->in->token[7];
    caller.uid = r->in->euid;
    return caller;
}

static int get_stream(struct request *r, char name[EVENT_STREAM_NAME_MAX + 1])
{
    return control_get_string(&r->view, "stream", name, EVENT_STREAM_NAME_MAX + 1) == 0
               ? 0
               : fail(r, EINVAL, "\"stream\" is no name of a stream");
}

/*
 * The answer of a request that waited. It can be long, so its memory is launchd's; without
 * it the request is answered with ENOMEM. False when the answer is not on its way, for want
 * of memory here or because the platform could not send it: the engine is told that nothing
 * was said.
 */
static bool send_waited(struct next_request *n, struct control_writer *out)
{
    const struct platform *platform = n->control->rt->platform;
    control_reply_t reply = n->reply;
    uint64_t message_id = n->message_id;
    bool kept;
    bool sent = send(platform, reply, message_id, out, &kept) == 0;

    if (kept) {
        control_writer_dispose(out);
        send_error(platform, reply, message_id, ENOMEM, NULL);
    }
    return sent;
}

static bool events_next_done(struct events_publisher_waiter *waiter, int error,
                             const struct events_change *changes, size_t count, bool barrier,
                             uint64_t serial)
{
    struct next_request *n = (void *)((char *)waiter - offsetof(struct next_request, publisher));
    bool sent = false;

    if (n->control != NULL) {
        struct control_writer out;

        if (error != 0) {
            send_error(n->control->rt->platform, n->reply, n->message_id, error, NULL);
        }
        else {
            begin(&out, &n->mem, 0);
            control_open_array(&out, "changes");
            for (size_t i = 0; i < count; i++) {
                control_open_dictionary(&out, NULL);
                control_put_bool(&out, "add", changes[i].add);
                control_put_uint64(&out, "token", changes[i].token);
                if (changes[i].add) {
                    control_put_plain(&out, "descriptor", changes[i].descriptor,
                                      changes[i].descriptor_length);
                    control_put_uint64(&out, "uid", changes[i].uid);
                    if (changes[i].has_asid) {
                        control_put_int64(&out, "asid", changes[i].asid);
                    }
                }
                control_close(&out);
            }
            control_close(&out);
            control_put_bool(&out, "barrier", barrier);
            control_put_uint64(&out, "serial", serial);
            sent = send_waited(n, &out);
        }
        next_unlink(n);
    }
    n->mem.free(n->mem.ctx, n);
    return sent;
}

static bool events_take_done(struct events_subscriber_waiter *waiter, int error, const char *name,
                             const unsigned char *payload, size_t payload_length, uint64_t id)
{
    struct next_request *n = (void *)((char *)waiter - offsetof(struct next_request, subscriber));
    bool sent = false;

    if (n->control != NULL) {
        struct control_writer out;

        if (error != 0) {
            send_error(n->control->rt->platform, n->reply, n->message_id, error, NULL);
        }
        else {
            begin(&out, &n->mem, 0);
            control_put_string(&out, "name", name);
            control_put_uint64(&out, "id", id);
            if (payload != NULL) {
                control_put_plain(&out, "payload", payload, payload_length);
            }
            sent = send_waited(n, &out);
        }
        next_unlink(n);
    }
    n->mem.free(n->mem.ctx, n);
    return sent;
}

static int run_events_wait(struct request *r, bool publisher)
{
    struct events_caller caller = events_caller_of(r);
    char stream[EVENT_STREAM_NAME_MAX + 1];
    const char *key = publisher ? "after" : "handled";
    struct next_request *n;
    uint64_t seen = 0;
    int error = get_stream(r, stream);

    /* What the process has taken in of the answers before: without the key, nothing. */
    if (error == 0 && control_get_uint64(&r->view, key, &seen) != 0 &&
        control_get_uint64(&r->view, key, &seen) != ENOENT) {
        return fail(r, EINVAL,
                    publisher ? "\"after\" is no serial" : "\"handled\" is no id of an event");
    }
    if (error == 0) {
        error = next_new(r, &n);
    }
    if (error != 0) {
        return error;
    }
    n->publisher.done = events_next_done;
    n->subscriber.done = events_take_done;
    error = publisher ? events_next(r->rt, &caller, stream, seen, &n->publisher)
                      : events_take(r->rt, &caller, stream, seen, &n->subscriber);
    if (error == 0) {
        return ANSWERED_LATER; /* the record may be gone already */
    }
    next_unlink(n);
    n->mem.free(n->mem.ctx, n);
    return error;
}

static int run_events_next(struct request *r)
{
    return run_events_wait(r, true);
}

static int run_events_take(struct request *r)
{
    return run_events_wait(r, false);
}

/* A dictionary of plain values of the request: ENOENT when it has none. */
static int get_plain(struct request *r, const char *key, const unsigned char **bytes,
                     size_t *length)
{
    int error = control_get_plain(&r->view, key, EVENT_VALUE_DEPTH, EVENT_VALUE_MAX, bytes, length);

    if (error == E2BIG) {
        return fail(r, error, "the value is too long");
    }
    if (error == EINVAL) {
        return fail(r, error, "the value is no dictionary of plain values");
    }
    return error;
}

static int run_events_fire(struct request *r)
{
    struct events_caller caller = events_caller_of(r);
    char stream[EVENT_STREAM_NAME_MAX + 1];
    const unsigned char *payload = NULL;
    size_t length = 0;
    uint64_t token;
    int error = get_stream(r, stream);

    if (error != 0) {
        return error;
    }
    if (control_get_uint64(&r->view, "token", &token) != 0) {
        return fail(r, EINVAL, "\"token\" is no token");
    }
    error = get_plain(r, "payload", &payload, &length);
    if (error != 0 && error != ENOENT) {
        return error;
    }
    return events_fire(r->rt, &caller, stream, token, payload, length);
}

static int run_events_set(struct request *r)
{
    struct events_caller caller = events_caller_of(r);
    char stream[EVENT_STREAM_NAME_MAX + 1];
    char name[EVENT_NAME_MAX + 1];
    const unsigned char *descriptor = NULL;
    size_t length = 0;
    int error = get_stream(r, stream);

    if (error != 0) {
        return error;
    }
    error = control_get_string(&r->view, "name", name, sizeof(name));
    if (error != 0) {
        return fail(r, error == E2BIG ? E2BIG : EINVAL, "\"name\" is no name of an event");
    }
    error = get_plain(r, "descriptor", &descriptor, &length);
    if (error != 0 && error != ENOENT) {
        return error;
    }
    error = events_set(r->rt, &caller, stream, name, descriptor, length);
    if (error == ENOSPC) {
        return fail(r, error, "too many subscriptions");
    }
    return error;
}

static int run_events_limit(struct request *r)
{
    struct events_caller caller = events_caller_of(r);
    char stream[EVENT_STREAM_NAME_MAX + 1];
    uint64_t queued;
    int error = get_stream(r, stream);

    if (error != 0) {
        return error;
    }
    if (control_get_uint64(&r->view, "queued", &queued) != 0) {
        return fail(r, EINVAL, "\"queued\" is no number");
    }
    return events_limit(r->rt, &caller, stream, queued);
}

/* ---- the way of every request ---- */

static const struct operation_entry operations[] = {
    {"bootstrap", OP_BOOTSTRAP, TARGET_DOMAIN, false, run_bootstrap},
    {"bootout", OP_BOOTOUT, TARGET_ANY, false, run_bootout},
    {"enable", OP_ENABLE, TARGET_SERVICE, false, run_enable},
    {"disable", OP_DISABLE, TARGET_SERVICE, false, run_enable},
    {"kickstart", OP_KICKSTART, TARGET_SERVICE, false, run_kickstart},
    {"kill", OP_KILL, TARGET_SERVICE, false, run_kill},
    {"print", OP_PRINT, TARGET_ANY, true, run_print},
    {"print-disabled", OP_PRINT_DISABLED, TARGET_DOMAIN, true, run_print_disabled},
    {"blame", OP_BLAME, TARGET_SERVICE, true, run_blame},
    {"list", OP_LIST, TARGET_LIST, true, run_list},
    {"setenv", OP_SETENV, TARGET_SHORT, false, run_environment},
    {"getenv", OP_GETENV, TARGET_SHORT, true, run_environment},
    {"unsetenv", OP_UNSETENV, TARGET_SHORT, false, run_environment},
    {"limit", OP_LIMIT_GET, TARGET_NONE, false, run_limit},
    {"submit", OP_SUBMIT, TARGET_SHORT, false, run_submit},
    {"remove", OP_REMOVE, TARGET_LABEL, false, run_remove},
    {"start", OP_START, TARGET_LABEL, false, run_start},
    {"stop", OP_STOP, TARGET_LABEL, false, run_stop},
    {"reboot", OP_REBOOT, TARGET_NONE, false, run_reboot},
    {"wait-exit", OP_WAIT_EXIT, TARGET_SERVICE, false, run_wait_exit},
    /* What a process does with its own activities is no question for access_check. */
    {"activity-set", OP_COUNT, TARGET_SELF, false, run_activity_set},
    {"activity-unset", OP_COUNT, TARGET_SELF, false, run_activity_unset},
    {"activity-state", OP_COUNT, TARGET_SELF, false, run_activity_state},
    {"activity-next", OP_COUNT, TARGET_SELF, false, run_activity_next},
    /* Nor what a job does with the event streams that are its own. */
    {"events-next", OP_COUNT, TARGET_SELF, false, run_events_next},
    {"events-fire", OP_COUNT, TARGET_SELF, false, run_events_fire},
    {"events-take", OP_COUNT, TARGET_SELF, false, run_events_take},
    {"events-set", OP_COUNT, TARGET_SELF, false, run_events_set},
    {"events-limit", OP_COUNT, TARGET_SELF, false, run_events_limit},
};

static const struct operation_entry *operation_named(const char *name)
{
    for (size_t i = 0; i < sizeof(operations) / sizeof(operations[0]); i++) {
        if (strcmp(operations[i].name, name) == 0) {
            return &operations[i];
        }
    }
    return NULL;
}

/*
 * What a request without a target means: the domain of the port it came on. The
 * port of another user's domain counts as the system's, so that a right that went
 * astray shows nothing (ADR-410).
 */
static int short_target(struct request *r)
{
    const struct domain *domain = manage_domain_of_scope(r->rt, r->in->scope);

    memset(&r->target, 0, sizeof(r->target));
    if (domain == NULL) {
        return fail(r, MANAGE_NO_DOMAIN, "the caller's domain has ended");
    }
    /* Whose it is comes first: only its user hears that a domain has ended. */
    manage_target_of(domain, &r->target);
    r->target.label[0] = '\0';
    if ((r->target.kind == DOMAIN_USER || r->target.kind == DOMAIN_GUI) && r->in->euid != 0 &&
        r->in->euid != r->target.uid) {
        memset(&r->target, 0, sizeof(r->target));
        r->target.kind = DOMAIN_SYSTEM;
        return 0;
    }
    if (domain->ended) {
        return fail(r, MANAGE_NO_DOMAIN, "the caller's domain has ended");
    }
    return 0;
}

static int read_target(struct request *r, enum target_rule rule)
{
    char text[TARGET_MAX];
    int error = control_get_string(&r->view, "target", text, sizeof(text));

    if (error == ENOENT) {
        if (rule == TARGET_NONE) {
            r->target.kind = DOMAIN_SYSTEM;
            return 0;
        }
        /* "launchctl load" does not name the domain that the service goes into. */
        if ((rule == TARGET_DOMAIN && !(r->op == OP_BOOTSTRAP && has_plist(&r->view))) ||
            rule == TARGET_SERVICE || rule == TARGET_ANY) {
            return fail(r, EINVAL, "there is no \"target\"");
        }
        error = short_target(r);
    }
    else if (error != 0) {
        return fail(r, EINVAL, "\"target\" is no target");
    }
    else {
        error = target_parse(text, &r->target);
        if (error != 0) {
            return fail(r, error, "\"target\" is no target");
        }
        if (rule == TARGET_SERVICE && r->target.label[0] == '\0') {
            return fail(r, EINVAL, "the target names no service");
        }
        if (rule != TARGET_SERVICE && rule != TARGET_ANY && r->target.label[0] != '\0') {
            return fail(r, EINVAL, "the target has to be a domain");
        }
        if (rule == TARGET_NONE && r->target.kind != DOMAIN_SYSTEM) {
            return fail(r, EINVAL, "the target has to be the system");
        }
    }
    if (error != 0 || (rule != TARGET_LABEL && rule != TARGET_LIST)) {
        return error;
    }
    error = control_get_string(&r->view, "label", r->target.label, sizeof(r->target.label));
    if (error == ENOENT && rule == TARGET_LIST) {
        return 0;
    }
    if (error != 0 || !target_label_valid(r->target.label)) {
        return fail(r, EINVAL, "\"label\" is no label");
    }
    return 0;
}

/* Version, op, target and rights. Nothing is looked up but the domain of the port. */
static int admit(struct request *r, const struct operation_entry **entry)
{
    char name[OP_NAME_MAX];
    enum subject subject;
    uint64_t version;
    uint64_t number;
    int error;

    if (control_get_uint64(&r->view, "version", &version) != 0) {
        return fail(r, EINVAL, "\"version\" has to be a uint64");
    }
    if (version != CONTROL_VERSION) {
        return EPROTONOSUPPORT;
    }
    error = control_get_string(&r->view, "op", name, sizeof(name));
    if (error == ENOENT || error == EINVAL) {
        return fail(r, EINVAL, "\"op\" has to be a string");
    }
    *entry = error == 0 ? operation_named(name) : NULL;
    if (*entry == NULL) {
        return fail(r, ENOTSUP, "no such operation");
    }
    r->op = (*entry)->op;
    if (r->op == OP_LIMIT_GET && (control_get_uint64(&r->view, "soft", &number) != ENOENT ||
                                  control_get_uint64(&r->view, "hard", &number) != ENOENT)) {
        r->op = OP_LIMIT_SET;
    }
    if ((*entry)->rule == TARGET_SELF) {
        return 0;
    }
    error = read_target(r, (*entry)->rule);
    if (error != 0) {
        return error;
    }
    subject = r->op == OP_SUBMIT || r->target.label[0] != '\0' ||
                      (r->op == OP_BOOTSTRAP && has_plist(&r->view))
                  ? SUBJECT_SERVICE
                  : SUBJECT_DOMAIN;
    return access_check(r->op, subject, &r->target, r->in->euid, &r->access);
}

static void respond(struct request *r, int error)
{
    const struct platform *platform = r->rt->platform;
    bool kept;

    if (error == 0) {
        error = send(platform, r->in->reply, r->view.message_id, &r->out, &kept);
        if (error == 0 || !kept) {
            /* Sent, or lost with its right: what was asked for is done either way. */
            return;
        }
        r->reason = NULL;
    }
    else {
        control_writer_dispose(&r->out);
    }
    send_error(platform, r->in->reply, r->view.message_id, error, r->reason);
}

void control_handle(struct control *control, const struct control_request *request)
{
    const struct platform *platform = control->rt->platform;
    const struct operation_entry *entry = NULL;
    struct request r;
    struct small small;
    struct alloc mem;
    uid_t before;
    int error;

    memset(&r, 0, sizeof(r));
    r.control = control;
    r.rt = control->rt;
    r.in = request;
    r.access = ACCESS_REDUCED;
    error = control_view_init(&r.view, request->bytes, request->length);
    if (error != 0 && r.view.body == NULL) {
        /* Nobody who speaks this protocol sent it. */
        (void)platform->control_reply(platform->ctx, request->reply, NULL, 0);
        return;
    }
    if (error == 0) {
        error = admit(&r, &entry);
    }
    if (error != 0) {
        send_error(platform, request->reply, r.view.message_id, error, r.reason);
        return;
    }
    mem = entry->large ? r.rt->mem : small_memory(&small);
    begin(&r.out, &mem, 0);
    before = log_about(&r.rt->log, request->euid);
    error = entry->run(&r);
    (void)log_about(&r.rt->log, before);
    if (error == ANSWERED_LATER) {
        control_writer_dispose(&r.out);
        return;
    }
    respond(&r, error);
}

struct control *control_create(struct runtime *rt)
{
    struct control *control = rt->mem.alloc(rt->mem.ctx, sizeof(*control));

    if (control != NULL) {
        memset(control, 0, sizeof(*control));
        control->rt = rt;
    }
    return control;
}

void control_destroy(struct control *control)
{
    const struct platform *platform;

    if (control == NULL) {
        return;
    }
    platform = control->rt->platform;
    while (control->waiting != NULL) {
        struct waiting *w = control->waiting;

        waiting_unlink(w);
        (void)platform->control_reply(platform->ctx, w->reply, NULL, 0);
    }
    while (control->nexts != NULL) {
        struct next_request *n = control->nexts;

        next_unlink(n);
        (void)platform->control_reply(platform->ctx, n->reply, NULL, 0);
    }
    map_free(&control->next_users, &control->rt->mem);
    control->rt->mem.free(control->rt->mem.ctx, control);
}
