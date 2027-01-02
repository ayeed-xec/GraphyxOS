/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * A stream is known by its name and lives as long as a loaded job publishes it or a job has
 * something in it. What a job has in one stream is a feed: its subscriptions there, the events
 * that wait for it, and its request for the next one. Everything is found by a map, and a
 * request touches what it names and nothing else.
 *
 * The memory for a change is taken first, and linked only when all of it is there. What is no
 * longer wanted in numbers, the events of a job that goes and the removals that a publisher did
 * not ask for, is put aside in one step and freed a few in each call.
 */

#include "events.h"

#include "control_wire.h"
#include "demand.h"
#include "hash.h"
#include "map.h"
#include "platform.h"

#include <errno.h>
#include <string.h>

#define ACTIVITY_STREAM "com.apple.xpc.activity"
#define DEFINITION_STREAMS_MAX (PUBLISHER_STREAMS_MAX + JOB_SUBSCRIPTIONS_MAX)
#define TOKEN_AUDIT_SESSION 6
#define STREAM_SCOPE 0x73747265616d73ull

/* ---- what a property list says ---- */

struct entry_def {
    char *name;
    unsigned char *descriptor;
    size_t length;
};

struct stream_def {
    char *name;
    bool publishes;
    struct entry_def *entries;
    size_t nentries;
};

struct events_def {
    struct stream_def *streams; /* each name once */
    size_t nstreams;
    size_t nentries; /* of all streams */
};

/* ---- what launchd keeps ---- */

/* Something that waits in a row: for its turn, or to be freed. */
struct scrap {
    struct scrap *next;
};

struct fired {
    struct scrap scrap; /* first */
    uint64_t id;        /* what the process names it by when it has handled it */
    uint64_t token;     /* of the subscription it was fired for */
    size_t charged;     /* bytes that count for the user, 0 once they do not */
    unsigned runs;      /* that ended with it, handed out or there from their start */
    bool late;          /* it came while the job had a process, which may not have seen it */
    bool orphan;        /* its subscription went while the process had it */
    const unsigned char *payload;
    size_t payload_length;
    char name[];
};

struct subscription {
    struct scrap scrap;        /* first; once it is a removal for the publisher */
    struct map_node by_token;  /* in its stream */
    struct map_node by_name;   /* in the engine, with its feed */
    struct subscription *next; /* in its stream, in the order of the tokens */
    struct subscription **link;
    struct subscription *feed_next;
    struct subscription **feed_link;
    struct feed *feed; /* NULL once it is dead */
    uint64_t token;
    /* Of its job, kept here for the publisher: a dead one has no job any more. */
    uid_t uid;
    bool has_asid;
    uint32_t asid;
    /*
     * Removed, but in the answer that the publisher's process has not acknowledged: it
     * stays in the row of its stream, so that the same answer can be given again.
     */
    bool dead;
    size_t charged; /* bytes that count for the user */
    const unsigned char *descriptor;
    size_t descriptor_length;
    char name[];
};

/*
 * What one user has here. The bytes are those of the subscriptions, names and descriptors
 * with them, and of the events that wait for the user's jobs: at most USER_EVENT_BYTES_MAX,
 * 16 MiB. The 1024 subscriptions that a user may have take 4.7 MiB of it at the most (4096
 * bytes of descriptor, 513 of name and the record), so 11 MiB are always left for events,
 * which is more than 2600 of the largest. Not counted, because no user can make them grow:
 * for each feed the one event that its process has while the subscription is removed, and
 * what waits for the publisher's next request, which is one answer of 64 changes and a
 * removal for each subscription that the publisher was told before.
 */
struct user_events {
    struct map_node by_uid;
    uid_t uid;
    size_t count; /* subscriptions; it goes with the last */
    size_t bytes;
};

struct stream {
    struct map_node by_name;
    uint64_t serial;
    struct service_events *publisher; /* the loaded job that names it, or NULL */
    size_t nfeeds;
    struct map tokens;
    struct subscription *first;
    struct subscription **end;
    /* For the process of the publisher that runs now: */
    struct subscription *cursor; /* the first it has not been told, or NULL */
    uint64_t seen;               /* the last token it was told */
    struct scrap *gone;          /* removals of tokens it was told */
    struct scrap **gone_end;
    bool barrier; /* it was told that it knows all */
    /*
     * The last answer, until a request names its serial: the first batch_gone of the
     * removals, then batch_adds subscriptions from batch on, dead ones among them. A request
     * waits only while there is no such answer.
     */
    uint64_t answers; /* the serial of the last one */
    bool unacked;
    struct subscription *batch;
    size_t batch_adds;
    size_t batch_gone;
    bool batch_barrier;
    struct events_publisher_waiter *waiter;
    uint64_t limit; /* events that may wait for one job */
    char name[];
};

/* What one job has in one stream. It goes when it has nothing. */
struct feed {
    struct map_node by_key; /* in the engine */
    struct feed *next;      /* in its job */
    struct feed **link;
    struct service_events *job;
    struct stream *stream;
    struct subscription *first;
    size_t nsubscriptions;
    struct scrap *events; /* the oldest first */
    struct scrap **end;
    size_t count;
    size_t bytes; /* of its events that count for the user */
    bool handed;  /* the oldest was the answer to the process of now */
    struct events_subscriber_waiter *waiter;
};

struct service_events {
    struct service_events *next; /* in the engine */
    struct service_events **link;
    struct service *svc;
    uint64_t serial;
    bool loaded; /* by events_service_loaded: it stays until the service goes */
    pid_t pid;   /* the process of now, or 0 */
    uint64_t starts;
    struct user_events *user; /* while it has subscriptions */
    struct feed *feeds;
    size_t nfeeds;
    size_t bare; /* feeds without a subscription */
    size_t nsubscriptions;
    size_t waiting;     /* events in all its feeds */
    struct timer start; /* armed until the next turn, which tells the service that events wait */
    bool asked;         /* it was told, and has had no process since */
    struct stream *streams[PUBLISHER_STREAMS_MAX];
    size_t nstreams;
};

struct events_engine {
    struct map streams; /* by the hash of the name */
    struct map feeds;   /* by job and stream */
    struct map names;   /* subscriptions, by feed and name */
    struct map users;
    struct service_events *jobs;
    size_t njobs;
    uint64_t next_serial;
    struct scrap *trash;
};

/*
 * The last token. It is not in the engine, which goes with the last job: no token comes twice
 * as long as launchd lives.
 */
static uint64_t last_token;
/* The last id of an event, for the same reason. */
static uint64_t last_event;

static void *alloc_zeroed(const struct alloc *mem, size_t size)
{
    void *p = mem->alloc(mem->ctx, size);

    if (p != NULL) {
        memset(p, 0, size);
    }
    return p;
}

static void release(const struct alloc *mem, void *p)
{
    if (p != NULL) {
        mem->free(mem->ctx, p);
    }
}

/* ---- the property list ---- */

static char *copy_text(const struct alloc *mem, const char *text)
{
    size_t size = strlen(text) + 1;
    char *copy = mem->alloc(mem->ctx, size);

    if (copy != NULL) {
        memcpy(copy, text, size);
    }
    return copy;
}

/* 0, EINVAL for no name, ENOSPC for one that is too long. */
static int name_check(const char *name, size_t max)
{
    size_t length = strnlen(name, max + 1);

    return length == 0 ? EINVAL : length > max ? ENOSPC : 0;
}

/* The same for a stream that a job may have something in. */
static int stream_check(const char *name)
{
    int error = name_check(name, EVENT_STREAM_NAME_MAX);

    return error == 0 && strcmp(name, ACTIVITY_STREAM) == 0 ? EINVAL : error;
}

static int refuse(struct log *log, const char *label, const char *key, int error, const char *what)
{
    log_message(log, LOG_ERROR, "%s: %s: %s; not loaded", label, key, what);
    return error;
}

static void free_events_def(const struct alloc *mem, struct events_def *events)
{
    for (size_t i = 0; events->streams != NULL && i < events->nstreams; i++) {
        struct stream_def *stream = &events->streams[i];

        for (size_t j = 0; stream->entries != NULL && j < stream->nentries; j++) {
            release(mem, stream->entries[j].name);
            release(mem, stream->entries[j].descriptor);
        }
        release(mem, stream->entries);
        release(mem, stream->name);
    }
    release(mem, events->streams);
    mem->free(mem->ctx, events);
}

static struct stream_def *find_stream_def(struct events_def *events, const char *name)
{
    for (size_t i = 0; i < events->nstreams; i++) {
        if (strcmp(events->streams[i].name, name) == 0) {
            return &events->streams[i];
        }
    }
    return NULL;
}

/* The place of a name that the definition does not have yet. */
static int add_stream_def(const struct alloc *mem, struct events_def *events, const char *name,
                          struct stream_def **out)
{
    struct stream_def *stream = &events->streams[events->nstreams];

    stream->name = copy_text(mem, name);
    if (stream->name == NULL) {
        return ENOMEM;
    }
    events->nstreams++;
    *out = stream;
    return 0;
}

static int publish_name(const struct alloc *mem, struct log *log, const char *label,
                        struct events_def *events, const struct plist *value)
{
    static const char key[] = "PublishesEvents";
    struct stream_def *stream;
    const char *name;
    int error;

    if (value->type != PLIST_STRING ||
        memchr(value->u.string.bytes, '\0', value->u.string.len) != NULL) {
        return refuse(log, label, key, EINVAL, "a stream is named by a string");
    }
    name = value->u.string.bytes;
    error = name_check(name, EVENT_STREAM_NAME_MAX);
    if (error != 0 || strcmp(name, ACTIVITY_STREAM) == 0) {
        return refuse(log, label, key, error != 0 ? error : EINVAL,
                      error == ENOSPC ? "the name of a stream is too long" : "no name of a stream");
    }
    stream = find_stream_def(events, name);
    if (stream == NULL) {
        error = add_stream_def(mem, events, name, &stream);
    }
    if (error == 0) {
        stream->publishes = true;
    }
    return error;
}

static int parse_published(const struct alloc *mem, struct log *log, const char *label,
                           struct events_def *events, const struct plist *value)
{
    int error = 0;

    if (value->type != PLIST_ARRAY) {
        return publish_name(mem, log, label, events, value);
    }
    for (size_t i = 0; error == 0 && i < value->u.array.count; i++) {
        error = publish_name(mem, log, label, events, value->u.array.items[i]);
    }
    return error;
}

static bool counts(const char *stream, const struct plist *entries)
{
    return strcmp(stream, ACTIVITY_STREAM) != 0 && entries->type == PLIST_DICT &&
           entries->u.dict.count != 0;
}

static int parse_entries(const struct alloc *mem, struct log *log, const char *label,
                         struct stream_def *stream, const struct plist *entries)
{
    static const char key[] = "LaunchEvents";

    stream->entries = alloc_zeroed(mem, entries->u.dict.count * sizeof(*stream->entries));
    if (stream->entries == NULL) {
        return ENOMEM;
    }
    for (size_t i = 0; i < entries->u.dict.count; i++) {
        struct entry_def *entry = &stream->entries[stream->nentries];
        const char *name = entries->u.dict.keys[i];
        int error = name_check(name, EVENT_NAME_MAX);

        if (error != 0) {
            return refuse(log, label, key, error,
                          error == ENOSPC ? "the name of an event is too long"
                                          : "an event without a name");
        }
        entry->name = copy_text(mem, name);
        if (entry->name == NULL) {
            return ENOMEM;
        }
        stream->nentries++;
        error = control_encode_plist(mem, entries->u.dict.values[i], EVENT_VALUE_DEPTH,
                                     EVENT_VALUE_MAX, &entry->descriptor, &entry->length);
        if (error == EINVAL) {
            return refuse(log, label, key, error,
                          "a descriptor is a dictionary of at most 8 levels");
        }
        if (error == E2BIG) {
            return refuse(log, label, key, error, "a descriptor is too large");
        }
        if (error != 0) {
            return error;
        }
    }
    return 0;
}

static int parse_launch(const struct alloc *mem, struct log *log, const char *label,
                        struct events_def *events, const struct plist *value)
{
    static const char key[] = "LaunchEvents";

    for (size_t i = 0; i < value->u.dict.count; i++) {
        const struct plist *entries = value->u.dict.values[i];
        const char *name = value->u.dict.keys[i];
        struct stream_def *stream;
        int error;

        if (!counts(name, entries)) {
            continue;
        }
        error = name_check(name, EVENT_STREAM_NAME_MAX);
        if (error != 0) {
            return refuse(log, label, key, error,
                          error == ENOSPC ? "the name of a stream is too long"
                                          : "a stream without a name");
        }
        stream = find_stream_def(events, name);
        if (stream == NULL) {
            error = add_stream_def(mem, events, name, &stream);
        }
        if (error == 0) {
            error = parse_entries(mem, log, label, stream, entries);
        }
        if (error != 0) {
            return error;
        }
        events->nentries += stream->nentries;
    }
    return 0;
}

/* How many streams the two keys can name, or an error that is logged. */
static int measure(struct log *log, const char *label, const struct plist *published,
                   const struct plist *launch, size_t *nstreams)
{
    size_t nentries = 0;

    *nstreams = 0;
    if (published != NULL) {
        *nstreams = published->type == PLIST_ARRAY ? published->u.array.count : 1;
        if (*nstreams > PUBLISHER_STREAMS_MAX) {
            return refuse(log, label, "PublishesEvents", ENOSPC, "too many streams");
        }
    }
    if (launch == NULL) {
        return 0;
    }
    if (launch->type != PLIST_DICT) {
        return refuse(log, label, "LaunchEvents", EINVAL, "not a dictionary");
    }
    for (size_t i = 0; i < launch->u.dict.count; i++) {
        const struct plist *entries = launch->u.dict.values[i];

        if (strcmp(launch->u.dict.keys[i], ACTIVITY_STREAM) == 0) {
            continue;
        }
        if (entries->type != PLIST_DICT) {
            return refuse(log, label, "LaunchEvents", EINVAL, "a stream is not a dictionary");
        }
        if (entries->u.dict.count > JOB_SUBSCRIPTIONS_MAX - nentries) {
            return refuse(log, label, "LaunchEvents", ENOSPC, "too many events");
        }
        nentries += entries->u.dict.count;
        *nstreams += entries->u.dict.count != 0;
    }
    return 0;
}

int events_parse(const struct platform *platform, struct log *log, enum domain_kind kind,
                 const struct plist *plist, struct definition *def)
{
    const struct alloc mem = platform_alloc(platform);
    const struct plist *published = plist_dict_get(plist, "PublishesEvents");
    const struct plist *launch = plist_dict_get(plist, "LaunchEvents");
    const char *label = def->label;
    struct events_def *events;
    size_t nstreams;
    int error;

    if (published != NULL && kind != DOMAIN_SYSTEM) {
        log_message(log, LOG_NOTE,
                    "%s: PublishesEvents: only a job of the system domain publishes; ignored",
                    label);
        published = NULL;
    }
    error = measure(log, label, published, launch, &nstreams);
    if (error != 0 || nstreams == 0) {
        return error;
    }
    events = alloc_zeroed(&mem, sizeof(*events));
    if (events == NULL) {
        return ENOMEM;
    }
    events->streams = alloc_zeroed(&mem, nstreams * sizeof(*events->streams));
    if (events->streams == NULL) {
        error = ENOMEM;
    }
    if (error == 0 && published != NULL) {
        error = parse_published(&mem, log, label, events, published);
    }
    if (error == 0 && launch != NULL) {
        error = parse_launch(&mem, log, label, events, launch);
    }
    if (error != 0) {
        free_events_def(&mem, events);
        return error;
    }
    def->events = events;
    return 0;
}

void events_definition_free(const struct alloc *mem, struct definition *def)
{
    if (def->events != NULL) {
        free_events_def(mem, def->events);
        def->events = NULL;
    }
}

/* ---- finding ---- */

static uid_t owner_uid(const struct service *svc)
{
    const struct domain *domain = svc->domain;

    switch (domain->kind) {
    case DOMAIN_USER:
    case DOMAIN_GUI:
        return domain->owner.uid;
    case DOMAIN_PID:
        return domain->client.uid;
    case DOMAIN_SYSTEM:
        break;
    }
    return 0;
}

/* Only the domain of a process has one that launchd knows. */
static bool owner_session(const struct service *svc, uint32_t *asid)
{
    const struct domain *domain = svc->domain;

    *asid = domain->kind == DOMAIN_PID ? domain->client.token[TOKEN_AUDIT_SESSION] : 0;
    return domain->kind == DOMAIN_PID;
}

static struct stream *find_stream(const struct events_engine *engine, const char *name)
{
    struct map_node *node =
        engine != NULL ? map_first(&engine->streams, hash_string(STREAM_SCOPE, name)) : NULL;

    while (node != NULL) {
        struct stream *stream = MAP_ENTRY(node, struct stream, by_name);

        if (strcmp(stream->name, name) == 0) {
            return stream;
        }
        node = map_next(node);
    }
    return NULL;
}

static uint64_t feed_key(const struct service_events *job, const struct stream *stream)
{
    return job->serial * 0x9e3779b97f4a7c15ull + stream->serial;
}

static struct feed *find_feed(const struct events_engine *engine, const struct service_events *job,
                              const struct stream *stream)
{
    struct map_node *node = map_first(&engine->feeds, feed_key(job, stream));

    while (node != NULL) {
        struct feed *feed = MAP_ENTRY(node, struct feed, by_key);

        if (feed->job == job && feed->stream == stream) {
            return feed;
        }
        node = map_next(node);
    }
    return NULL;
}

static struct subscription *find_entry(const struct events_engine *engine, const struct feed *feed,
                                       const char *name)
{
    struct map_node *node = map_first(&engine->names, hash_string(feed->by_key.key, name));

    while (node != NULL) {
        struct subscription *sub = MAP_ENTRY(node, struct subscription, by_name);

        if (sub->feed == feed && strcmp(sub->name, name) == 0) {
            return sub;
        }
        node = map_next(node);
    }
    return NULL;
}

static struct user_events *find_user(const struct events_engine *engine, uid_t uid)
{
    return engine != NULL ? MAP_ENTRY(map_first(&engine->users, uid), struct user_events, by_uid)
                          : NULL;
}

/* ---- making: memory only, nothing is linked ---- */

static struct stream *make_stream(const struct alloc *mem, const char *name)
{
    size_t size = strlen(name) + 1;
    struct stream *stream = alloc_zeroed(mem, sizeof(*stream) + size);

    if (stream != NULL) {
        memcpy(stream->name, name, size);
        stream->end = &stream->first;
        stream->gone_end = &stream->gone;
        stream->limit = EVENT_QUEUE_MAX;
    }
    return stream;
}

static struct feed *make_feed(const struct alloc *mem)
{
    struct feed *feed = alloc_zeroed(mem, sizeof(*feed));

    if (feed != NULL) {
        feed->end = &feed->events;
    }
    return feed;
}

/* What a subscription counts for its user. */
static size_t subscription_bytes(const char *name, size_t length)
{
    return sizeof(struct subscription) + strlen(name) + 1 + length;
}

static struct subscription *make_subscription(const struct alloc *mem, const char *name,
                                              const unsigned char *descriptor, size_t length)
{
    size_t size = strlen(name) + 1;
    struct subscription *sub = alloc_zeroed(mem, sizeof(*sub) + size + length);

    if (sub != NULL) {
        sub->charged = subscription_bytes(name, length);
        memcpy(sub->name, name, size);
        memcpy(sub->name + size, descriptor, length);
        sub->descriptor = (const unsigned char *)sub->name + size;
        sub->descriptor_length = length;
    }
    return sub;
}

/* What an event counts for the user of its job. */
static size_t event_bytes(const char *name, size_t length)
{
    return sizeof(struct fired) + strlen(name) + 1 + length;
}

static struct fired *make_event(const struct alloc *mem, const char *name,
                                const unsigned char *payload, size_t length)
{
    size_t size = strlen(name) + 1;
    struct fired *event = alloc_zeroed(mem, sizeof(*event) + size + length);

    if (event != NULL) {
        event->charged = event_bytes(name, length);
        memcpy(event->name, name, size);
        if (length != 0) {
            memcpy(event->name + size, payload, length);
            event->payload = (const unsigned char *)event->name + size;
        }
        event->payload_length = length;
    }
    return event;
}

/* ---- linking: cannot fail ---- */

static void link_job(struct runtime *rt, struct service *svc, struct service_events *job)
{
    struct events_engine *engine = rt->events;

    job->svc = svc;
    job->serial = ++engine->next_serial;
    job->pid = svc->pid > 0 ? svc->pid : 0;
    job->starts = svc->starts;
    job->next = engine->jobs;
    job->link = &engine->jobs;
    if (job->next != NULL) {
        job->next->link = &job->next;
    }
    engine->jobs = job;
    engine->njobs++;
    svc->events = job;
}

static void link_stream(struct runtime *rt, struct stream *stream)
{
    struct events_engine *engine = rt->events;

    stream->serial = ++engine->next_serial;
    map_insert(&engine->streams, &rt->mem, &stream->by_name,
               hash_string(STREAM_SCOPE, stream->name));
}

static void link_feed(struct runtime *rt, struct service_events *job, struct stream *stream,
                      struct feed *feed)
{
    feed->job = job;
    feed->stream = stream;
    feed->next = job->feeds;
    feed->link = &job->feeds;
    if (feed->next != NULL) {
        feed->next->link = &feed->next;
    }
    job->feeds = feed;
    job->nfeeds++;
    job->bare++;
    stream->nfeeds++;
    map_insert(&rt->events->feeds, &rt->mem, &feed->by_key, feed_key(job, stream));
}

static void link_user(struct runtime *rt, struct user_events *user, uid_t uid)
{
    user->uid = uid;
    map_insert(&rt->events->users, &rt->mem, &user->by_uid, uid);
}

/* The subscription gets its token here. */
static void link_subscription(struct runtime *rt, struct feed *feed, struct user_events *user,
                              struct subscription *sub)
{
    struct service_events *job = feed->job;
    struct stream *stream = feed->stream;

    sub->feed = feed;
    sub->token = ++last_token;
    sub->uid = owner_uid(job->svc);
    sub->has_asid = owner_session(job->svc, &sub->asid);
    map_insert(&stream->tokens, &rt->mem, &sub->by_token, sub->token);
    map_insert(&rt->events->names, &rt->mem, &sub->by_name,
               hash_string(feed->by_key.key, sub->name));
    sub->next = NULL;
    sub->link = stream->end;
    *stream->end = sub;
    stream->end = &sub->next;
    if (stream->cursor == NULL) {
        stream->cursor = sub;
    }
    sub->feed_next = feed->first;
    sub->feed_link = &feed->first;
    if (sub->feed_next != NULL) {
        sub->feed_next->feed_link = &sub->feed_next;
    }
    feed->first = sub;
    if (feed->nsubscriptions++ == 0) {
        job->bare--;
    }
    job->nsubscriptions++;
    job->user = user;
    user->count++;
    user->bytes += sub->charged;
}

/* ---- freeing ---- */

/* A row of things goes to those that wait to be freed. end is that of the row. */
static void discard(struct events_engine *engine, struct scrap **first, struct scrap ***end)
{
    if (*first != NULL) {
        **end = engine->trash;
        engine->trash = *first;
        *first = NULL;
        *end = first;
    }
}

/* Frees some of them, and the engine when nothing is left for it to keep. */
static void reap(struct runtime *rt, bool all)
{
    struct events_engine *engine = rt->events;

    if (engine == NULL) {
        return;
    }
    for (unsigned n = 0; engine->trash != NULL && (all || n < EVENT_CHANGES_MAX); n++) {
        struct scrap *scrap = engine->trash;

        engine->trash = scrap->next;
        rt->mem.free(rt->mem.ctx, scrap);
    }
    if (engine->njobs == 0 && engine->trash == NULL) {
        map_free(&engine->streams, &rt->mem);
        map_free(&engine->feeds, &rt->mem);
        map_free(&engine->names, &rt->mem);
        map_free(&engine->users, &rt->mem);
        rt->mem.free(rt->mem.ctx, engine);
        rt->events = NULL;
    }
}

static void stream_settle(struct runtime *rt, struct stream *stream)
{
    if (stream->publisher == NULL && stream->nfeeds == 0) {
        map_remove(&rt->events->streams, &stream->by_name);
        map_free(&stream->tokens, &rt->mem);
        rt->mem.free(rt->mem.ctx, stream);
    }
}

static void free_feed(struct runtime *rt, struct feed *feed)
{
    struct stream *stream = feed->stream;

    map_remove(&rt->events->feeds, &feed->by_key);
    *feed->link = feed->next;
    if (feed->next != NULL) {
        feed->next->link = feed->link;
    }
    feed->job->nfeeds--;
    feed->job->bare--;
    stream->nfeeds--;
    rt->mem.free(rt->mem.ctx, feed);
    stream_settle(rt, stream);
}

static void feed_settle(struct runtime *rt, struct feed *feed)
{
    if (feed->nsubscriptions == 0 && feed->count == 0 && feed->waiter == NULL) {
        free_feed(rt, feed);
    }
}

/* A job that was not loaded with events goes when it has none. */
static void job_settle(struct runtime *rt, struct service *svc)
{
    struct service_events *job = svc->events;

    if (job != NULL && !job->loaded && job->nfeeds == 0 && job->nstreams == 0) {
        *job->link = job->next;
        if (job->next != NULL) {
            job->next->link = job->link;
        }
        rt->events->njobs--;
        svc->events = NULL;
        timer_disarm(&rt->timers, &job->start);
        rt->mem.free(rt->mem.ctx, job);
    }
}

/* Out of the row of its stream. */
static void leave_stream(struct stream *stream, struct subscription *sub)
{
    if (stream->cursor == sub) {
        stream->cursor = sub->next;
    }
    *sub->link = sub->next;
    if (sub->next != NULL) {
        sub->next->link = sub->link;
    }
    else {
        stream->end = sub->link;
    }
}

/* A removal for the publisher's process, which was told the token. */
static void tell_gone(struct stream *stream, struct subscription *sub)
{
    sub->scrap.next = NULL;
    *stream->gone_end = &sub->scrap;
    stream->gone_end = &sub->scrap.next;
}

static void count_event(struct runtime *rt, struct feed *feed, bool more);

/* The event counts for nobody any more. */
static void uncharge(struct feed *feed, struct fired *event)
{
    feed->bytes -= event->charged;
    if (feed->job->user != NULL) {
        feed->job->user->bytes -= event->charged;
    }
    event->charged = 0;
}

/*
 * The events that wait for the subscription go with it: nobody asked for them any more,
 * and the job is not started for them. The one that the process has stays until the
 * process says that it is handled, or ends. A feed has at most EVENT_QUEUE_MAX events, and
 * they are freed later, a few in each call.
 */
static void drop_events_of(struct runtime *rt, struct feed *feed, uint64_t token)
{
    struct scrap **link = &feed->events;

    while (*link != NULL) {
        struct fired *event = (struct fired *)(void *)*link;

        if (event->token != token) {
            link = &event->scrap.next;
        }
        else if (link == &feed->events && feed->handed) {
            event->orphan = true;
            uncharge(feed, event);
            link = &event->scrap.next;
        }
        else {
            uncharge(feed, event);
            *link = event->scrap.next;
            event->scrap.next = rt->events->trash;
            rt->events->trash = &event->scrap;
            count_event(rt, feed, false);
        }
    }
    feed->end = link;
}

/*
 * The subscription is no more. The publisher's process hears of it when it was told the
 * token; until then the memory stays, so that this never needs any.
 */
static void unlink_subscription(struct runtime *rt, struct subscription *sub)
{
    struct feed *feed = sub->feed;
    struct service_events *job = feed->job;
    struct stream *stream = feed->stream;
    struct user_events *user = job->user;

    /* First, while the user is there whom its events count for. */
    drop_events_of(rt, feed, sub->token);
    map_remove(&stream->tokens, &sub->by_token);
    map_remove(&rt->events->names, &sub->by_name);
    *sub->feed_link = sub->feed_next;
    if (sub->feed_next != NULL) {
        sub->feed_next->feed_link = sub->feed_link;
    }
    if (--feed->nsubscriptions == 0) {
        job->bare++;
    }
    if (--job->nsubscriptions == 0) {
        job->user = NULL;
    }
    user->bytes -= sub->charged;
    if (--user->count == 0) {
        map_remove(&rt->events->users, &user->by_uid);
        rt->mem.free(rt->mem.ctx, user);
    }
    sub->feed = NULL;
    if (stream->unacked && stream->batch != NULL && sub->token >= stream->batch->token &&
        sub->token <= stream->seen) {
        /* In the answer that may have to be given again: its removal follows that. */
        sub->dead = true;
        return;
    }
    leave_stream(stream, sub);
    if (stream->publisher != NULL && sub->token <= stream->seen) {
        tell_gone(stream, sub);
    }
    else {
        rt->mem.free(rt->mem.ctx, sub);
    }
}

/* ---- the publisher's side ---- */

static void end_publisher_waiter(struct stream *stream, int error)
{
    struct events_publisher_waiter *waiter = stream->waiter;

    if (waiter != NULL) {
        stream->waiter = NULL;
        (void)waiter->done(waiter, error, NULL, 0, false, 0);
    }
}

/*
 * Answers the request that waits: with the last answer again while no request has named
 * it, else when there is something the process has not been told. Nothing counts as told
 * before the answer is on its way, and the memory of what it told stays until a request
 * names the answer.
 */
static void tell(struct stream *stream)
{
    struct events_publisher_waiter *waiter = stream->waiter;
    struct events_change changes[EVENT_CHANGES_MAX];
    bool again = stream->unacked;
    struct scrap *gone = stream->gone;
    struct subscription *cursor = again ? stream->batch : stream->cursor;
    size_t gone_max = again ? stream->batch_gone : EVENT_CHANGES_MAX;
    uint64_t seen = stream->seen;
    size_t count = 0;
    size_t ngone;
    size_t nadds = 0;
    bool barrier;

    if (waiter == NULL || (!again && gone == NULL && cursor == NULL && stream->barrier)) {
        return;
    }
    memset(changes, 0, sizeof(changes));
    for (; count < gone_max && gone != NULL; gone = gone->next) {
        changes[count++].token = ((const struct subscription *)(const void *)gone)->token;
    }
    ngone = count;
    for (; cursor != NULL && (again ? nadds < stream->batch_adds : count < EVENT_CHANGES_MAX);
         cursor = cursor->next) {
        struct events_change *change = &changes[count++];

        change->add = true;
        change->token = cursor->token;
        change->descriptor = cursor->descriptor;
        change->descriptor_length = cursor->descriptor_length;
        change->uid = cursor->uid;
        change->has_asid = cursor->has_asid;
        change->asid = cursor->asid;
        seen = cursor->token;
        nadds++;
    }
    barrier = again ? stream->batch_barrier : !stream->barrier && cursor == NULL;
    stream->waiter = NULL;
    if (!waiter->done(waiter, 0, changes, count, barrier, stream->answers + (again ? 0 : 1)) ||
        again) {
        return;
    }
    stream->answers++;
    stream->unacked = true;
    stream->batch = nadds != 0 ? stream->cursor : NULL;
    stream->batch_adds = nadds;
    stream->batch_gone = ngone;
    stream->batch_barrier = barrier;
    stream->cursor = cursor;
    stream->seen = seen;
    stream->barrier = stream->barrier || barrier;
}

/*
 * The process has taken in the last answer. Its removals are freed, and what it added and
 * is gone since is a removal now: at most EVENT_CHANGES_MAX of both.
 */
static void acknowledged(struct runtime *rt, struct stream *stream)
{
    struct subscription *sub = stream->batch;

    for (size_t i = 0; i < stream->batch_gone; i++) {
        struct scrap *scrap = stream->gone;

        stream->gone = scrap->next;
        rt->mem.free(rt->mem.ctx, scrap);
    }
    if (stream->gone == NULL) {
        stream->gone_end = &stream->gone;
    }
    for (size_t i = 0; i < stream->batch_adds; i++) {
        struct subscription *next = sub->next;

        if (sub->dead) {
            leave_stream(stream, sub);
            tell_gone(stream, sub);
        }
        sub = next;
    }
    stream->unacked = false;
    stream->batch = NULL;
    stream->batch_adds = 0;
    stream->batch_gone = 0;
    stream->batch_barrier = false;
}

/*
 * No process knows anything of the stream any more, and what the last one set for it is
 * forgotten.
 */
static void forget_told(struct runtime *rt, struct stream *stream)
{
    struct subscription *sub = stream->batch;

    end_publisher_waiter(stream, ECANCELED);
    for (size_t i = 0; i < stream->batch_adds; i++) {
        struct subscription *next = sub->next;

        if (sub->dead) {
            leave_stream(stream, sub);
            sub->scrap.next = rt->events->trash;
            rt->events->trash = &sub->scrap;
        }
        sub = next;
    }
    discard(rt->events, &stream->gone, &stream->gone_end);
    stream->cursor = stream->first;
    stream->seen = 0;
    stream->barrier = false;
    stream->answers = 0;
    stream->unacked = false;
    stream->batch = NULL;
    stream->batch_adds = 0;
    stream->batch_gone = 0;
    stream->batch_barrier = false;
    stream->limit = EVENT_QUEUE_MAX;
}

/* ---- the subscriber's side ---- */

/*
 * Whether events wait for the job is another answer now, or it has a process or none. The
 * start is for the next turn: the one who asks is in the middle of a request, and the start
 * may free the service.
 */
static void wanted_changed(struct runtime *rt, struct service *svc)
{
    struct service_events *job = svc->events;

    if (job == NULL) {
        return;
    }
    if (svc->pid > 0) {
        job->asked = false;
    }
    if (job->waiting != 0 && svc->pid <= 0 && !job->asked && !rt->shutting_down) {
        if (!job->start.armed) {
            job->start.event = TIMER_EVENTS;
            timer_arm(&rt->timers, &job->start,
                      rt->platform->clock_monotonic_ms(rt->platform->ctx));
        }
    }
    else {
        timer_disarm(&rt->timers, &job->start);
    }
}

void events_timer(struct runtime *rt, struct timer *timer, uint64_t now_ms)
{
    struct service_events *job = (void *)((char *)timer - offsetof(struct service_events, start));
    struct event_arg arg;

    if (rt->shutting_down || job->waiting == 0 || job->svc->pid > 0) {
        return;
    }
    /*
     * Once for each time that it is without a process: the service keeps this as a demand
     * through its throttle, a program that does not start and the time that it is disabled.
     * Asking again in every turn would keep launchd from sleeping.
     */
    job->asked = true;
    memset(&arg, 0, sizeof(arg));
    arg.now_ms = now_ms;
    /* It may be freed by this, and the job with it. */
    (void)runtime_event(rt, job->svc, EV_STREAM, &arg);
}

static void count_event(struct runtime *rt, struct feed *feed, bool more)
{
    struct service_events *job = feed->job;

    if (more) {
        feed->count++;
        if (job->waiting++ == 0) {
            wanted_changed(rt, job->svc);
        }
    }
    else {
        feed->count--;
        if (--job->waiting == 0) {
            wanted_changed(rt, job->svc);
        }
    }
}

/* Takes the oldest event of the feed out of it and frees it. */
static void drop_first(struct runtime *rt, struct feed *feed)
{
    struct scrap *scrap = feed->events;

    uncharge(feed, (struct fired *)(void *)scrap);
    feed->events = scrap->next;
    if (feed->events == NULL) {
        feed->end = &feed->events;
    }
    feed->handed = false;
    rt->mem.free(rt->mem.ctx, scrap);
    count_event(rt, feed, false);
}

static void end_subscriber_waiter(struct feed *feed, int error)
{
    struct events_subscriber_waiter *waiter = feed->waiter;

    if (waiter != NULL) {
        feed->waiter = NULL;
        (void)waiter->done(waiter, error, NULL, NULL, 0, 0);
    }
}

/* The oldest event is the answer to the request that waits. It stays until the next one. */
static void hand(struct feed *feed)
{
    struct events_subscriber_waiter *waiter = feed->waiter;
    const struct fired *event = (const struct fired *)(const void *)feed->events;

    if (waiter == NULL || event == NULL || feed->handed) {
        return;
    }
    feed->waiter = NULL;
    feed->handed =
        waiter->done(waiter, 0, event->name, event->payload, event->payload_length, event->id);
}

/* ---- processes ---- */

static void process_ended(struct runtime *rt, struct service_events *job)
{
    struct feed *next;

    for (size_t i = 0; i < job->nstreams; i++) {
        forget_told(rt, job->streams[i]);
    }
    for (struct feed *feed = job->feeds; feed != NULL; feed = next) {
        next = feed->next;
        end_subscriber_waiter(feed, ECANCELED);
        if (feed->events != NULL && ((const struct fired *)(const void *)feed->events)->orphan) {
            /* Its subscription went while the process had it: nobody waits for it. */
            drop_first(rt, feed);
        }
        /*
         * A run that was handed the first event counts, and so does one that had it from
         * its start and never asked: such a job would be started for the same event for
         * ever. One that came while the process was ending is no fault of the job.
         */
        if (feed->events != NULL) {
            struct fired *event = (struct fired *)(void *)feed->events;
            bool counts = feed->handed || !event->late;

            feed->handed = false;
            event->late = false;
            if (counts && ++event->runs >= EVENT_DELIVERIES_MAX) {
                log_message_for(&rt->log, owner_uid(job->svc), LOG_ERROR,
                                "%s: an event of the stream %s is dropped: the job ended %u "
                                "times without asking for the next one",
                                job->svc->def.label, feed->stream->name, EVENT_DELIVERIES_MAX);
                drop_first(rt, feed);
            }
        }
        feed_settle(rt, feed);
    }
}

/* What the service says of its process is what the job knows. */
static void sync(struct runtime *rt, struct service_events *job)
{
    const struct service *svc = job->svc;
    pid_t pid = svc->pid > 0 ? svc->pid : 0;

    if (pid != job->pid || svc->starts != job->starts) {
        if (job->pid != 0) {
            process_ended(rt, job);
        }
        job->pid = pid;
        job->starts = svc->starts;
    }
}

/*
 * The job whose main process asks, or NULL. The pid is that of the process launchd started,
 * and the version is that with which this process asked first: a program it executes later
 * is not it. That is kept with the service, for as long as it has this process: what is
 * kept here goes when the job has nothing in any stream.
 */
static struct service *asking(struct runtime *rt, const struct events_caller *caller)
{
    struct service *svc = caller->pid > 0 ? runtime_service_of_pid(rt, caller->pid) : NULL;

    if (svc == NULL || svc->pid != caller->pid) {
        return NULL;
    }
    if (svc->events != NULL) {
        sync(rt, svc->events);
    }
    if (svc->events_run != 0 && svc->events_run == svc->starts) {
        if (svc->events_version != caller->pid_version) {
            return NULL;
        }
    }
    else {
        svc->events_run = svc->starts;
        svc->events_version = caller->pid_version;
    }
    return svc;
}

/* The end of every request. */
static int finish(struct runtime *rt, struct service *svc, int error)
{
    if (svc != NULL) {
        job_settle(rt, svc);
    }
    reap(rt, false);
    return error;
}

/* The stream, when the job of the caller publishes it. */
static struct stream *published(struct runtime *rt, const struct service *svc, const char *name)
{
    struct stream *stream;

    if (svc == NULL || svc->events == NULL || name_check(name, EVENT_STREAM_NAME_MAX) != 0) {
        return NULL;
    }
    stream = find_stream(rt->events, name);
    return stream != NULL && stream->publisher == svc->events ? stream : NULL;
}

/* ---- the life of a service ---- */

struct loading {
    struct events_engine *engine; /* these three when they are new */
    struct service_events *job;
    struct user_events *user;
    struct stream *streams[DEFINITION_STREAMS_MAX];
    bool fresh[DEFINITION_STREAMS_MAX];
    struct feed *feeds[DEFINITION_STREAMS_MAX];
    struct subscription *subs[JOB_SUBSCRIPTIONS_MAX];
    size_t nsubs;
};

static void loading_free(const struct alloc *mem, struct loading *l, size_t nstreams)
{
    for (size_t i = 0; i < nstreams; i++) {
        if (l->fresh[i]) {
            release(mem, l->streams[i]);
        }
        release(mem, l->feeds[i]);
    }
    for (size_t i = 0; i < l->nsubs; i++) {
        release(mem, l->subs[i]);
    }
    release(mem, l->user);
    release(mem, l->job);
    release(mem, l->engine);
}

/* All the memory that loading the definition takes, or none. */
static int loading_make(struct runtime *rt, const struct events_def *def, bool need_user,
                        struct loading *l)
{
    const struct alloc *mem = &rt->mem;
    bool failed = false;

    if (rt->events == NULL) {
        l->engine = alloc_zeroed(mem, sizeof(*l->engine));
        failed = l->engine == NULL;
    }
    l->job = alloc_zeroed(mem, sizeof(*l->job));
    failed = failed || l->job == NULL;
    if (need_user) {
        l->user = alloc_zeroed(mem, sizeof(*l->user));
        failed = failed || l->user == NULL;
    }
    for (size_t i = 0; !failed && i < def->nstreams; i++) {
        const struct stream_def *stream = &def->streams[i];

        l->streams[i] = find_stream(rt->events, stream->name);
        if (l->streams[i] == NULL) {
            l->streams[i] = make_stream(mem, stream->name);
            l->fresh[i] = true;
            failed = l->streams[i] == NULL;
        }
        if (!failed && stream->nentries != 0) {
            l->feeds[i] = make_feed(mem);
            failed = l->feeds[i] == NULL;
        }
        for (size_t j = 0; !failed && j < stream->nentries; j++) {
            const struct entry_def *entry = &stream->entries[j];

            l->subs[l->nsubs] =
                make_subscription(mem, entry->name, entry->descriptor, entry->length);
            failed = l->subs[l->nsubs] == NULL;
            l->nsubs += !failed;
        }
    }
    if (failed) {
        loading_free(mem, l, def->nstreams);
        return ENOMEM;
    }
    return 0;
}

int events_service_loaded(struct runtime *rt, struct service *svc)
{
    const struct events_def *def = svc->def.events;
    bool publishes = svc->domain->kind == DOMAIN_SYSTEM;
    uid_t uid = owner_uid(svc);
    struct user_events *user = find_user(rt->events, uid);
    struct service_events *job;
    struct loading l;
    size_t nsubs = 0;
    size_t npublished = 0;
    size_t bytes = 0;
    int error;

    if (def == NULL || svc->events != NULL) {
        return 0;
    }
    for (size_t i = 0; i < def->nstreams && i < DEFINITION_STREAMS_MAX; i++) {
        const struct stream_def *stream = &def->streams[i];

        for (size_t j = 0; j < stream->nentries && j < JOB_SUBSCRIPTIONS_MAX; j++) {
            bytes += subscription_bytes(stream->entries[j].name, stream->entries[j].length);
        }
    }
    if (bytes > USER_EVENT_BYTES_MAX - (user != NULL ? user->bytes : 0)) {
        return ENOSPC;
    }
    if (def->nstreams > DEFINITION_STREAMS_MAX || def->nentries > JOB_SUBSCRIPTIONS_MAX ||
        def->nentries > UINT64_MAX - last_token ||
        def->nentries > USER_SUBSCRIPTIONS_MAX - (user != NULL ? user->count : 0)) {
        return ENOSPC;
    }
    for (size_t i = 0; publishes && i < def->nstreams; i++) {
        const struct stream *stream =
            def->streams[i].publishes ? find_stream(rt->events, def->streams[i].name) : NULL;

        npublished += def->streams[i].publishes;
        if (stream != NULL && stream->publisher != NULL) {
            return EEXIST;
        }
    }
    if (npublished > PUBLISHER_STREAMS_MAX) {
        return ENOSPC;
    }
    memset(&l, 0, sizeof(l));
    error = loading_make(rt, def, user == NULL && def->nentries != 0, &l);
    if (error != 0) {
        return error;
    }
    if (l.engine != NULL) {
        rt->events = l.engine;
    }
    job = l.job;
    link_job(rt, svc, job);
    job->loaded = true;
    if (l.user != NULL) {
        user = l.user;
        link_user(rt, user, uid);
    }
    for (size_t i = 0; i < def->nstreams; i++) {
        const struct stream_def *stream_def = &def->streams[i];
        struct stream *stream = l.streams[i];

        if (l.fresh[i]) {
            link_stream(rt, stream);
        }
        if (publishes && stream_def->publishes) {
            stream->publisher = job;
            job->streams[job->nstreams++] = stream;
        }
        if (l.feeds[i] != NULL) {
            link_feed(rt, job, stream, l.feeds[i]);
        }
        for (size_t j = 0; j < stream_def->nentries; j++) {
            link_subscription(rt, l.feeds[i], user, l.subs[nsubs++]);
        }
        /* A stream that nothing holds was named by a user's PublishesEvents alone. */
        stream_settle(rt, stream);
    }
    for (size_t i = 0; i < def->nstreams; i++) {
        struct stream *stream = find_stream(rt->events, def->streams[i].name);

        if (stream != NULL) {
            tell(stream);
        }
    }
    return 0;
}

void events_service_changed(struct runtime *rt, struct service *svc)
{
    if (svc->events != NULL) {
        sync(rt, svc->events);
    }
    (void)finish(rt, svc, 0);
    wanted_changed(rt, svc);
}

void events_service_gone(struct runtime *rt, struct service *svc)
{
    struct service_events *job = svc->events;

    if (job == NULL) {
        return;
    }
    /* Nobody is told that events wait or do not: the service is going. */
    for (size_t i = 0; i < job->nstreams; i++) {
        struct stream *stream = job->streams[i];

        forget_told(rt, stream);
        stream->publisher = NULL;
        /* One in which the job has a feed goes with that. */
        stream_settle(rt, stream);
    }
    job->nstreams = 0;
    while (job->feeds != NULL) {
        struct feed *feed = job->feeds;
        struct stream *stream = feed->stream;

        end_subscriber_waiter(feed, ECANCELED);
        /* Its events first, all at once: they count for the user of the subscriptions. */
        if (job->user != NULL) {
            job->user->bytes -= feed->bytes;
        }
        feed->bytes = 0;
        discard(rt->events, &feed->events, &feed->end);
        feed->count = 0;
        feed->handed = false;
        while (feed->first != NULL) {
            unlink_subscription(rt, feed->first);
        }
        /* Before the feed, with which the stream may go. */
        tell(stream);
        free_feed(rt, feed);
    }
    job->waiting = 0;
    job->loaded = false;
    (void)finish(rt, svc, 0);
}

bool events_wanted(const struct runtime *rt, const struct service *svc)
{
    (void)rt;
    return svc->events != NULL && svc->events->waiting != 0;
}

void events_free(struct runtime *rt)
{
    while (rt->events != NULL && rt->events->jobs != NULL) {
        events_service_gone(rt, rt->events->jobs->svc);
    }
    reap(rt, true);
}

/* ---- the requests ---- */

int events_next(struct runtime *rt, const struct events_caller *caller, const char *name,
                uint64_t after, struct events_publisher_waiter *waiter)
{
    struct service *svc = asking(rt, caller);
    struct stream *stream = published(rt, svc, name);

    if (stream == NULL) {
        return finish(rt, svc, EPERM);
    }
    end_publisher_waiter(stream, ECANCELED);
    if (stream->unacked && after == stream->answers) {
        acknowledged(rt, stream);
    }
    waiter->pid = caller->pid;
    stream->waiter = waiter;
    tell(stream);
    return finish(rt, svc, 0);
}

int events_fire(struct runtime *rt, const struct events_caller *caller, const char *name,
                uint64_t token, const unsigned char *payload, size_t payload_length)
{
    struct service *svc = asking(rt, caller);
    struct stream *stream = published(rt, svc, name);
    struct subscription *sub;
    struct user_events *user;
    struct fired *event;
    struct feed *feed;

    if (stream == NULL) {
        return finish(rt, svc, EPERM);
    }
    if (rt->shutting_down) {
        return finish(rt, svc, ESHUTDOWN);
    }
    if (payload_length > EVENT_VALUE_MAX) {
        return finish(rt, svc, E2BIG);
    }
    if (payload == NULL ? payload_length != 0
                        : control_check_plain(payload, payload_length, EVENT_VALUE_DEPTH,
                                              EVENT_VALUE_MAX) != 0) {
        return finish(rt, svc, EINVAL);
    }
    sub = MAP_ENTRY(map_first(&stream->tokens, token), struct subscription, by_token);
    if (sub == NULL) {
        return finish(rt, svc, ESRCH);
    }
    feed = sub->feed;
    sync(rt, feed->job);
    /* A job with a subscription has its user. */
    user = feed->job->user;
    if (feed->count >= stream->limit ||
        event_bytes(sub->name, payload_length) > USER_EVENT_BYTES_MAX - user->bytes) {
        return finish(rt, svc, ENOBUFS);
    }
    event = make_event(&rt->mem, sub->name, payload, payload_length);
    if (event == NULL) {
        return finish(rt, svc, ENOMEM);
    }
    if (++last_event == 0) {
        last_event = 1;
    }
    event->id = last_event;
    event->token = sub->token;
    user->bytes += event->charged;
    feed->bytes += event->charged;
    event->late = feed->job->pid != 0;
    *feed->end = &event->scrap;
    feed->end = &event->scrap.next;
    count_event(rt, feed, true);
    hand(feed);
    return finish(rt, svc, 0);
}

int events_limit(struct runtime *rt, const struct events_caller *caller, const char *name,
                 uint64_t queued)
{
    struct service *svc = asking(rt, caller);
    struct stream *stream = published(rt, svc, name);

    if (stream == NULL) {
        return finish(rt, svc, EPERM);
    }
    if (queued == 0) {
        return finish(rt, svc, EINVAL);
    }
    stream->limit = queued < EVENT_QUEUE_MAX ? queued : EVENT_QUEUE_MAX;
    return finish(rt, svc, 0);
}

/* What a request of a subscriber needs and is not there yet. */
struct joining {
    struct events_engine *engine;
    struct service_events *job;
    struct stream *stream;
    struct feed *feed;
    struct user_events *user;
    struct subscription *sub;
};

static int joining_failed(const struct alloc *mem, struct joining *j)
{
    release(mem, j->sub);
    release(mem, j->user);
    release(mem, j->feed);
    release(mem, j->stream);
    release(mem, j->job);
    release(mem, j->engine);
    return ENOMEM;
}

/* Memory for the feed of the job in the stream, and for all that it hangs on. */
static bool joining_make(struct runtime *rt, const struct service *svc, const char *name,
                         struct joining *j)
{
    if (rt->events == NULL) {
        j->engine = alloc_zeroed(&rt->mem, sizeof(*j->engine));
        if (j->engine == NULL) {
            return false;
        }
    }
    if (svc->events == NULL) {
        j->job = alloc_zeroed(&rt->mem, sizeof(*j->job));
        if (j->job == NULL) {
            return false;
        }
    }
    if (find_stream(rt->events, name) == NULL) {
        j->stream = make_stream(&rt->mem, name);
        if (j->stream == NULL) {
            return false;
        }
    }
    j->feed = make_feed(&rt->mem);
    return j->feed != NULL;
}

/* Links it, and gives the feed. */
static struct feed *joining_link(struct runtime *rt, struct service *svc, const char *name,
                                 struct joining *j)
{
    struct stream *stream = j->stream;

    if (j->engine != NULL) {
        rt->events = j->engine;
    }
    if (j->job != NULL) {
        link_job(rt, svc, j->job);
    }
    if (stream != NULL) {
        link_stream(rt, stream);
    }
    else {
        stream = find_stream(rt->events, name);
    }
    link_feed(rt, svc->events, stream, j->feed);
    return j->feed;
}

static struct feed *feed_of(struct runtime *rt, const struct service *svc, const char *name)
{
    struct stream *stream = svc->events != NULL ? find_stream(rt->events, name) : NULL;

    return stream != NULL ? find_feed(rt->events, svc->events, stream) : NULL;
}

int events_take(struct runtime *rt, const struct events_caller *caller, const char *name,
                uint64_t handled, struct events_subscriber_waiter *waiter)
{
    struct service *svc = asking(rt, caller);
    struct joining j;
    struct feed *feed;
    int error;

    if (svc == NULL) {
        return finish(rt, NULL, EPERM);
    }
    error = stream_check(name);
    if (error != 0) {
        return finish(rt, svc, error);
    }
    feed = feed_of(rt, svc, name);
    if (feed == NULL) {
        if (svc->events != NULL && svc->events->bare >= JOB_SUBSCRIPTIONS_MAX) {
            return finish(rt, svc, ENOSPC);
        }
        memset(&j, 0, sizeof(j));
        if (!joining_make(rt, svc, name, &j)) {
            return finish(rt, svc, joining_failed(&rt->mem, &j));
        }
        feed = joining_link(rt, svc, name, &j);
    }
    end_subscriber_waiter(feed, ECANCELED);
    if (feed->handed && handled != 0 &&
        handled == ((const struct fired *)(const void *)feed->events)->id) {
        /* The process names the event that it was handed: it is handled. */
        drop_first(rt, feed);
    }
    else {
        /* It names nothing, or another one: the oldest is its answer, again if need be. */
        feed->handed = false;
    }
    waiter->pid = caller->pid;
    feed->waiter = waiter;
    hand(feed);
    return finish(rt, svc, 0);
}

static int remove_entry(struct runtime *rt, struct subscription *sub)
{
    struct feed *feed;

    if (sub == NULL) {
        /* What is not there is gone as well: removing it twice is no error. */
        return 0;
    }
    feed = sub->feed;
    unlink_subscription(rt, sub);
    tell(feed->stream);
    feed_settle(rt, feed);
    return 0;
}

int events_set(struct runtime *rt, const struct events_caller *caller, const char *stream_name,
               const char *name, const unsigned char *descriptor, size_t descriptor_length)
{
    struct service *svc = asking(rt, caller);
    struct subscription *old;
    struct user_events *user;
    struct joining j;
    struct feed *feed;
    int error;

    if (svc == NULL) {
        return finish(rt, NULL, EPERM);
    }
    error = stream_check(stream_name);
    if (error == 0) {
        error = name_check(name, EVENT_NAME_MAX);
    }
    if (error == 0 && descriptor != NULL) {
        error = descriptor_length > EVENT_VALUE_MAX
                    ? E2BIG
                    : control_check_plain(descriptor, descriptor_length, EVENT_VALUE_DEPTH,
                                          EVENT_VALUE_MAX);
    }
    if (error != 0) {
        return finish(rt, svc, error);
    }
    feed = feed_of(rt, svc, stream_name);
    old = feed != NULL ? find_entry(rt->events, feed, name) : NULL;
    if (descriptor == NULL) {
        return finish(rt, svc, remove_entry(rt, old));
    }
    user = find_user(rt->events, owner_uid(svc));
    if (last_token == UINT64_MAX ||
        (old == NULL &&
         ((svc->events != NULL && svc->events->nsubscriptions >= JOB_SUBSCRIPTIONS_MAX) ||
          (user != NULL && user->count >= USER_SUBSCRIPTIONS_MAX))) ||
        (user != NULL &&
         subscription_bytes(name, descriptor_length) >
             USER_EVENT_BYTES_MAX - user->bytes + (old != NULL ? old->charged : 0))) {
        return finish(rt, svc, ENOSPC);
    }
    memset(&j, 0, sizeof(j));
    if (feed == NULL && !joining_make(rt, svc, stream_name, &j)) {
        return finish(rt, svc, joining_failed(&rt->mem, &j));
    }
    if (user == NULL) {
        j.user = alloc_zeroed(&rt->mem, sizeof(*j.user));
    }
    j.sub = make_subscription(&rt->mem, name, descriptor, descriptor_length);
    if ((user == NULL && j.user == NULL) || j.sub == NULL) {
        return finish(rt, svc, joining_failed(&rt->mem, &j));
    }
    if (feed == NULL) {
        feed = joining_link(rt, svc, stream_name, &j);
    }
    if (user == NULL) {
        user = j.user;
        link_user(rt, user, owner_uid(svc));
    }
    link_subscription(rt, feed, user, j.sub);
    if (old != NULL) {
        /* After the new one, so that the user and the feed stay. */
        unlink_subscription(rt, old);
    }
    tell(feed->stream);
    return finish(rt, svc, 0);
}
