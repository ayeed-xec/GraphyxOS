// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// See model.h. CoreFoundation's stand-in is part of this file, because XPC's objects are made of
// it.
#include "../../host/cf_xpc_bridge/cf.c"

#include <errno.h>
#include <limits.h>
#include <math.h>
#include <sanitizer/lsan_interface.h>
#include <setjmp.h>
#include <strings.h>
#include <time.h>

#include "model.h"

enum { OTHER = UUID + 1, CONNECTION, FAILURE };
// The first word of an object of dispatch. Those of CoreFoundation begin with a small number, and a
// block with the address of its class.
#define DISPATCH_MAGIC 0x6469737061746368UL

void model_stop(const char *why)
{
    stop(why);
}

// Looks at every part of an object.
static void walk(CFTypeRef object, int depth)
{
    const struct cf *o = check(object, 0);

    if (depth > 200)
        stop("an object without end");
    if (o->type != ARRAY && o->type != SET && o->type != DICTIONARY)
        return;
    for (CFIndex i = 0; i < o->count; i++) {
        if (o->type == DICTIONARY && !(i & 1) ? o->holds_keys : o->holds_values)
            walk(o->items[i], depth + 1);
    }
}

// Blocks.

struct block {
    const void *class;
    int flags;
    int reserved;
    void (*invoke)(void *, ...);
    struct {
        unsigned long reserved, size;
        void (*copy)(void *, const void *);
        void (*dispose)(const void *);
    } *descriptor;
};
enum { BLOCK_REFERENCES = 0xffff, BLOCK_HEAP = 1 << 24, BLOCK_HELPERS = 1 << 25 };
enum { FIELD_OBJECT = 3, FIELD_BLOCK = 7, FIELD_BYREF = 8, FIELD_CALLER = 128 };
void *_NSConcreteStackBlock[32], *_NSConcreteGlobalBlock[32], *_NSConcreteMallocBlock[32];

struct byref {
    void *class;
    struct byref *forwarding;
    int flags;
    int size;
};

void *_Block_copy(const void *from);
void *_Block_copy(const void *from)
{
    struct block *block = (struct block *)(uintptr_t)from;
    struct block *copy;

    if (block == NULL || block->class == _NSConcreteGlobalBlock)
        return block;
    if (block->flags & BLOCK_HEAP) {
        block->flags++;
        return block;
    }
    if (block->class != _NSConcreteStackBlock)
        stop("not a block");
    copy = malloc(block->descriptor->size);
    if (copy == NULL)
        stop("no memory");
    memcpy(copy, block, block->descriptor->size);
    copy->class = _NSConcreteMallocBlock;
    copy->flags = (copy->flags & ~BLOCK_REFERENCES) | BLOCK_HEAP | 1;
    if (copy->flags & BLOCK_HELPERS)
        copy->descriptor->copy(copy, block);
    return copy;
}

void _Block_release(const void *from);
void _Block_release(const void *from)
{
    struct block *block = (struct block *)(uintptr_t)from;

    if (block == NULL || !(block->flags & BLOCK_HEAP))
        return;
    if ((--block->flags & BLOCK_REFERENCES) != 0)
        return;
    if (block->flags & BLOCK_HELPERS)
        block->descriptor->dispose(block);
    free(block);
}

void *objc_retain(void *object);
void objc_release(void *object);

void _Block_object_assign(void *to, const void *object, int flags);
void _Block_object_assign(void *to, const void *object, int flags)
{
    void *kept = (void *)(uintptr_t)object;

    if (flags & FIELD_CALLER) {
        // A variable marked __block: whoever wrote the program keeps what is in it alive.
    }
    else if ((flags & FIELD_BYREF) == FIELD_BYREF) {
        struct byref *from = kept;
        struct byref *copy = from->forwarding;

        if (!(copy->flags & BLOCK_HEAP)) {
            copy = malloc((size_t)from->size);
            if (copy == NULL)
                stop("no memory");
            memcpy(copy, from, (size_t)from->size);
            copy->flags = (from->flags & ~BLOCK_REFERENCES) | BLOCK_HEAP | 1;
            copy->forwarding = copy;
            from->forwarding = copy;
            if (from->flags & BLOCK_HELPERS) {
                void (**helpers)(void *, void *) = (void (**)(void *, void *))(copy + 1);
                helpers[0](copy, from);
            }
        }
        copy->flags++;
        kept = copy;
    }
    else if ((flags & FIELD_BLOCK) == FIELD_BLOCK) {
        kept = _Block_copy(object);
    }
    else {
        kept = objc_retain(kept);
    }
    memcpy(to, &kept, sizeof(kept));
}

void _Block_object_dispose(const void *object, int flags);
void _Block_object_dispose(const void *object, int flags)
{
    if (flags & FIELD_CALLER)
        return;
    if ((flags & FIELD_BYREF) == FIELD_BYREF) {
        struct byref *byref = ((struct byref *)(uintptr_t)object)->forwarding;

        // The frame that the variable came from has given its reference back like a block does.
        if (!(byref->flags & BLOCK_HEAP) || (--byref->flags & BLOCK_REFERENCES) != 0)
            return;
        if (byref->flags & BLOCK_HELPERS)
            ((void (**)(void *))(byref + 1))[1](byref);
        free(byref);
    }
    else if ((flags & FIELD_BLOCK) == FIELD_BLOCK) {
        _Block_release(object);
    }
    else {
        objc_release((void *)(uintptr_t)object);
    }
}

// The clock, in nanoseconds. It starts on 2026-12-31.
static uint64_t clock_now = 1798700000000000000ULL;
#define SECOND 1000000000ULL
#define SINCE_1970 978307200.0
// The date. It starts again every four years, because a long run lasts for centuries here.
static uint64_t wall_now(void)
{
    const uint64_t start = 1798700000000000000ULL;
    return start + (clock_now - start) % (1461 * 86400 * SECOND);
}

// Dispatch.

enum kind { QUEUE, TIMER, PROCESS, CHANNEL };
struct dispatch {
    unsigned long magic;
    enum kind kind;
    int references;
    int suspended;
    bool concurrent;
    bool cancelled;
    int running; // on the way out of dispatch_sync and of handlers
    struct dispatch *queue;
    uintptr_t handle;
    uint64_t due, interval;
    struct block *handler, *on_cancel;
    struct dispatch *next; // of the sources
};
static struct dispatch *sources_list;

struct work {
    struct work *next;
    struct dispatch *queue;
    struct block *block;
};
static struct work *work_first, **work_last = &work_first;
static struct dispatch global_queue = {DISPATCH_MAGIC, QUEUE, 1 << 30, 0, true, false, 0,
                                       NULL,           0,     0,       0, NULL, NULL,  NULL};
char _dispatch_source_type_timer[64], _dispatch_source_type_proc[64];

static struct dispatch *is_dispatch(void *object)
{
    struct dispatch *o = object;

    if (o == NULL || o->magic != DISPATCH_MAGIC || o->references <= 0)
        stop("not an object of dispatch");
    return o;
}

static struct dispatch *dispatch_make(enum kind kind, struct dispatch *queue)
{
    struct dispatch *o = calloc(1, sizeof(*o));

    if (o == NULL)
        stop("no memory");
    o->magic = DISPATCH_MAGIC;
    o->kind = kind;
    o->references = 1;
    o->queue = queue;
    o->due = UINT64_MAX;
    if (queue != NULL)
        is_dispatch(queue)->references++;
    return o;
}

void dispatch_retain(void *object);
void dispatch_retain(void *object)
{
    is_dispatch(object)->references++;
}

void dispatch_release(void *object);
void dispatch_release(void *object)
{
    struct dispatch *o = is_dispatch(object);

    if (--o->references != 0)
        return;
    if (o->suspended > 0 && o->kind != QUEUE)
        stop("the last reference to a source that is suspended");
    for (struct dispatch **at = &sources_list; *at != NULL; at = &(*at)->next) {
        if (*at == o) {
            *at = o->next;
            break;
        }
    }
    _Block_release(o->handler);
    _Block_release(o->on_cancel);
    if (o->queue != NULL)
        dispatch_release(o->queue);
    free(o);
}

// Runs the block on the queue, and what the queue does not allow stops the test.
static void empty_pool(void);
static int depth_of_work;
static void run_on(struct dispatch *queue, void (*function)(void *), void *context)
{
    if (queue->running != 0 && !queue->concurrent)
        stop("a queue waits for itself");
    queue->references++;
    queue->running++;
    depth_of_work++;
    function(context);
    if (--depth_of_work == 0)
        empty_pool();
    queue->running--;
    dispatch_release(queue);
}

static void invoke(void *block)
{
    ((struct block *)block)->invoke(block);
}

void *dispatch_queue_create(const char *label, void *attributes);
void *dispatch_queue_create(const char *label, void *attributes)
{
    struct dispatch *queue = dispatch_make(QUEUE, NULL);

    (void)label;
    queue->concurrent = attributes != NULL;
    return queue;
}
void *queue_with_target(const char *label, void *attributes,
                        void *target) __asm__("_dispatch_queue_create_with_target$V2");
void *queue_with_target(const char *label, void *attributes, void *target)
{
    (void)target;
    return dispatch_queue_create(label, attributes);
}
void *dispatch_get_global_queue(long identifier, unsigned long flags);
void *dispatch_get_global_queue(long identifier, unsigned long flags)
{
    (void)identifier, (void)flags;
    return &global_queue;
}

static void assert_running(void *queue)
{
    if (is_dispatch(queue)->running == 0)
        stop("not on the queue it has to be on");
}
void assert_queue(void *queue) __asm__("_dispatch_assert_queue$V2");
void assert_queue(void *queue)
{
    assert_running(queue);
}
void assert_queue_not(void *queue) __asm__("_dispatch_assert_queue_not$V2");
void assert_queue_not(void *queue)
{
    if (is_dispatch(queue)->running != 0)
        stop("on a queue it must not be on");
}
void dispatch_assert_queue_barrier(void *queue);
void dispatch_assert_queue_barrier(void *queue)
{
    assert_running(queue);
}

void dispatch_sync(void *queue, void *block);
void dispatch_sync(void *queue, void *block)
{
    run_on(is_dispatch(queue), invoke, block);
}
void dispatch_barrier_sync(void *queue, void *block);
void dispatch_barrier_sync(void *queue, void *block)
{
    if (is_dispatch(queue)->running != 0)
        stop("a queue waits for itself");
    run_on(queue, invoke, block);
}
void dispatch_sync_f(void *queue, void *context, void (*function)(void *));
void dispatch_sync_f(void *queue, void *context, void (*function)(void *))
{
    run_on(is_dispatch(queue), function, context);
}
void dispatch_async(void *queue, void *block);
void dispatch_async(void *queue, void *block)
{
    struct work *work = calloc(1, sizeof(*work));

    if (work == NULL)
        stop("no memory");
    is_dispatch(queue)->references++;
    work->queue = queue;
    work->block = _Block_copy(block);
    *work_last = work;
    work_last = &work->next;
}
void dispatch_barrier_async(void *queue, void *block);
void dispatch_barrier_async(void *queue, void *block)
{
    dispatch_async(queue, block);
}
void dispatch_once(long *token, void *block);
void dispatch_once(long *token, void *block)
{
    if (*token == 0) {
        *token = -1;
        invoke(block);
    }
}

void model_drain(void)
{
    for (int i = 0; work_first != NULL; i++) {
        struct work *work = work_first;

        if (i > 100000)
            stop("work without end");
        if (work->queue->suspended > 0)
            return;
        work_first = work->next;
        if (work_first == NULL)
            work_last = &work_first;
        run_on(work->queue, invoke, work->block);
        _Block_release(work->block);
        dispatch_release(work->queue);
        free(work);
    }
}

uint64_t dispatch_time(uint64_t when, int64_t delta);
uint64_t dispatch_time(uint64_t when, int64_t delta)
{
    uint64_t result;

    if (when == UINT64_MAX)
        return when;
    if (when == 0 || when == UINT64_MAX - 1)
        when = clock_now;
    if (delta < 0)
        return when > (uint64_t)-delta ? when - (uint64_t)-delta : 1;
    return __builtin_add_overflow(when, (uint64_t)delta, &result) ? UINT64_MAX : result;
}
uint64_t dispatch_walltime(const struct timespec *when, int64_t delta);
uint64_t dispatch_walltime(const struct timespec *when, int64_t delta)
{
    return dispatch_time(
        when != NULL ? (uint64_t)when->tv_sec * SECOND + (uint64_t)when->tv_nsec : 0, delta);
}

void *dispatch_source_create(const void *type, uintptr_t handle, uintptr_t mask, void *queue);
void *dispatch_source_create(const void *type, uintptr_t handle, uintptr_t mask, void *queue)
{
    struct dispatch *source;

    (void)mask;
    if (type != _dispatch_source_type_timer && type != _dispatch_source_type_proc)
        stop("a kind of source that is not modelled");
    source = dispatch_make(type == _dispatch_source_type_timer ? TIMER : PROCESS,
                           queue != NULL ? queue : &global_queue);
    source->handle = handle;
    source->suspended = 1;
    source->next = sources_list;
    sources_list = source;
    return source;
}
void dispatch_source_set_event_handler(void *object, void *block);
void dispatch_source_set_event_handler(void *object, void *block)
{
    struct dispatch *source = is_dispatch(object);
    struct block *old = source->handler;

    source->handler = _Block_copy(block);
    _Block_release(old);
}
void dispatch_source_set_cancel_handler(void *object, void *block);
void dispatch_source_set_cancel_handler(void *object, void *block)
{
    struct dispatch *source = is_dispatch(object);
    struct block *old = source->on_cancel;

    source->on_cancel = _Block_copy(block);
    _Block_release(old);
}
void dispatch_source_set_timer(void *object, uint64_t start, uint64_t interval, uint64_t leeway);
void dispatch_source_set_timer(void *object, uint64_t start, uint64_t interval, uint64_t leeway)
{
    struct dispatch *source = is_dispatch(object);

    (void)leeway;
    if (source->kind != TIMER)
        stop("a time for what is not a timer");
    source->due = start == 0 ? clock_now : start;
    source->interval = interval;
}
void dispatch_source_cancel(void *object);
void dispatch_source_cancel(void *object)
{
    struct dispatch *source = is_dispatch(object);
    struct block *handler, *on_cancel;

    if (source->cancelled)
        return;
    // The blocks go once the source is cancelled: one may hold the source itself.
    source->cancelled = true;
    handler = source->handler;
    on_cancel = source->on_cancel;
    source->handler = source->on_cancel = NULL;
    if (on_cancel != NULL)
        dispatch_async(source->queue, on_cancel);
    _Block_release(on_cancel);
    _Block_release(handler);
}
long dispatch_source_testcancel(void *object);
long dispatch_source_testcancel(void *object)
{
    return is_dispatch(object)->cancelled;
}
void dispatch_resume(void *object);
void dispatch_resume(void *object)
{
    struct dispatch *o = is_dispatch(object);

    if (o->suspended == 0)
        stop("resumed more often than suspended");
    o->suspended--;
}
void dispatch_activate(void *object);
void dispatch_activate(void *object)
{
    struct dispatch *o = is_dispatch(object);

    if (o->suspended > 0)
        o->suspended--;
}
void dispatch_suspend(void *object);
void dispatch_suspend(void *object)
{
    is_dispatch(object)->suspended++;
}

static void fire(struct dispatch *source)
{
    source->references++;
    if (source->handler != NULL) {
        struct block *handler = _Block_copy(source->handler);
        run_on(source->queue, invoke, handler);
        _Block_release(handler);
    }
    dispatch_release(source);
    model_drain();
}

// dispatch_after is a timer that nobody can name.
void dispatch_after(uint64_t when, void *queue, void *block);
void dispatch_after(uint64_t when, void *queue, void *block)
{
    struct dispatch *source = dispatch_source_create(_dispatch_source_type_timer, 1, 0, queue);

    dispatch_source_set_event_handler(source, block);
    dispatch_source_set_timer(source, when, UINT64_MAX, 0);
    dispatch_resume(source);
}

void model_advance(uint64_t seconds)
{
    const uint64_t end = clock_now + seconds * SECOND;

    model_drain();
    // A timer that repeats often would take all the time there is for the test.
    for (int fired = 0; fired < 32; fired++) {
        struct dispatch *first = NULL;

        for (struct dispatch *at = sources_list; at != NULL; at = at->next) {
            if (at->kind == TIMER && !at->cancelled && at->suspended == 0 && at->due <= end &&
                (first == NULL || at->due < first->due))
                first = at;
        }
        if (first == NULL)
            break;
        if (first->due > clock_now)
            clock_now = first->due;
        if (first->interval == 0 || first->interval >= INT64_MAX)
            first->due = UINT64_MAX;
        else
            first->due = clock_now + first->interval;
        if (first->handle == 1) {
            fire(first);
            dispatch_release(first);
        }
        else {
            fire(first);
        }
    }
    clock_now = end;
}

void model_process_ends(int pid)
{
    for (bool again = true; again;) {
        again = false;
        for (struct dispatch *at = sources_list; at != NULL; at = at->next) {
            if (at->kind != PROCESS || at->cancelled || at->suspended > 0 ||
                at->handle != (uintptr_t)pid)
                continue;
            at->handle = 0; // it ends once
            fire(at);
            again = true;
            break;
        }
    }
    model_drain();
}

size_t model_process_remains(void)
{
    size_t count = 0;

    for (struct dispatch *at = sources_list; at != NULL; at = at->next)
        count += at->kind == PROCESS && at->handle == 0;
    return count;
}

// Objective-C, as far as powerd goes: references, and eight messages to dictionaries, arrays and
// strings.

void *objc_retain(void *object)
{
    if (object == NULL)
        return NULL;
    if (*(unsigned long *)object == DISPATCH_MAGIC)
        dispatch_retain(object);
    else if (*(void **)object == _NSConcreteStackBlock ||
             *(void **)object == _NSConcreteMallocBlock ||
             *(void **)object == _NSConcreteGlobalBlock)
        return _Block_copy(object);
    else
        CFRetain(object);
    return object;
}
void objc_release(void *object)
{
    if (object == NULL)
        return;
    if (*(unsigned long *)object == DISPATCH_MAGIC)
        dispatch_release(object);
    else if (*(void **)object == _NSConcreteStackBlock ||
             *(void **)object == _NSConcreteMallocBlock ||
             *(void **)object == _NSConcreteGlobalBlock)
        _Block_release(object);
    else
        CFRelease(object);
}
#define SAME_AS_RETAIN(name)                                                                       \
    void *name(void *object);                                                                      \
    void *name(void *object)                                                                       \
    {                                                                                              \
        return objc_retain(object);                                                                \
    }
SAME_AS_RETAIN(objc_retainBlock)
SAME_AS_RETAIN(objc_retainAutoreleasedReturnValue)

// What is given back later: once the outermost piece of work is done.
static struct later {
    struct later *next;
    void *object;
} *pool;

void *objc_autoreleaseReturnValue(void *object);
void *objc_autoreleaseReturnValue(void *object)
{
    struct later *later;

    if (object == NULL)
        return NULL;
    later = malloc(sizeof(*later));
    if (later == NULL)
        stop("no memory");
    *later = (struct later){pool, object};
    pool = later;
    return object;
}
void *objc_retainAutoreleaseReturnValue(void *object);
void *objc_retainAutoreleaseReturnValue(void *object)
{
    return objc_autoreleaseReturnValue(objc_retain(object));
}
void *objc_retainAutorelease(void *object);
void *objc_retainAutorelease(void *object)
{
    return objc_autoreleaseReturnValue(objc_retain(object));
}
static void empty_pool(void)
{
    while (pool != NULL) {
        struct later *later = pool;

        pool = later->next;
        objc_release(later->object);
        free(later);
    }
}

void objc_storeStrong(void **to, void *object);
void objc_storeStrong(void **to, void *object)
{
    void *old = *to;

    *to = objc_retain(object);
    objc_release(old);
}

char array_class[8] __asm__("OBJC_CLASS_$_NSMutableArray");
char dictionary_class[8] __asm__("OBJC_CLASS_$_NSMutableDictionary");
char string_class[8] __asm__("OBJC_CLASS_$_NSString");
void *objc_alloc(void *class);
void *objc_alloc(void *class)
{
    if (class == array_class)
        return (void *)(uintptr_t)CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks);
    if (class == dictionary_class)
        return CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks,
                                         &kCFTypeDictionaryValueCallBacks);
    stop("a class that is not modelled");
}
void *objc_alloc_init(void *class);
void *objc_alloc_init(void *class)
{
    return objc_alloc(class);
}

void CFDictionaryRemoveValue(CFMutableDictionaryRef dictionary, const void *key);
static void add_entry(const void *key, const void *value, void *to)
{
    CFDictionarySetValue(to, key, value);
}

static struct cf *formatted(const char *format, va_list arguments);

void *objc_msgSend(void *object, const char *name, ...);
void *objc_msgSend(void *object, const char *name, ...)
{
    va_list list;
    void *first;
    void *result = NULL;

    if (object == NULL)
        return NULL;
    va_start(list, name);
    first = va_arg(list, void *);
    if (strcmp(name, "initWithDictionary:") == 0 ||
        strcmp(name, "addEntriesFromDictionary:") == 0) {
        if (first != NULL)
            CFDictionaryApplyFunction(first, add_entry, object);
        result = object;
    }
    else if (strcmp(name, "addObject:") == 0)
        CFArrayAppendValue(object, first);
    else if (strcmp(name, "removeObjectForKey:") == 0)
        CFDictionaryRemoveValue(object, first);
    else if (strcmp(name, "isEqual:") == 0)
        result = (void *)(uintptr_t)(first != NULL && CFEqual(object, first));
    else if (strcmp(name, "length") == 0)
        result = (void *)check(object, 0)->length;
    else if (strcmp(name, "bytes") == 0)
        result = check(object, DATA)->bytes;
    else if (strcmp(name, "stringWithFormat:") == 0)
        result = objc_autoreleaseReturnValue(formatted(check(first, STRING)->bytes, list));
    else
        stop("a message that is not modelled");
    va_end(list);
    return result;
}

// Text.

static void describe(FILE *to, CFTypeRef object, int depth)
{
    const struct cf *o;

    if (object == NULL) {
        fputs("(null)", to);
        return;
    }
    o = check(object, 0);
    walk(object, 0);
    if (o->type == STRING)
        fwrite(o->bytes, 1, (size_t)o->length, to);
    else if (o->type == NUMBER)
        fprintf(to, "%lld", (long long)o->value.integer);
    else if (depth < 2 && o->type == DICTIONARY && o->holds_keys && o->holds_values) {
        for (CFIndex i = 0; i < o->count; i++)
            describe(to, o->items[i], depth + 1);
    }
    else
        fprintf(to, "<%lu>", o->type);
}

// printf with %@. Reads every argument, so a wrong one is found here.
static struct cf *formatted(const char *format, va_list arguments)
{
    char *text = NULL;
    size_t size = 0;
    FILE *to = open_memstream(&text, &size);
    struct cf *result;

    if (to == NULL)
        stop("no memory");
    while (*format != 0) {
        char part[64] = "%";
        size_t used = 1;
        int longs = 0;

        if (*format != '%') {
            fputc(*format++, to);
            continue;
        }
        format++;
        if (*format == '{') {
            while (*format != 0 && *format++ != '}') {
            }
        }
        while (*format != 0 && strchr("-+ #0123456789.*", *format) != NULL && used < 40) {
            if (*format == '*')
                used += (size_t)snprintf(part + used, 16, "%d", va_arg(arguments, int));
            else
                part[used++] = *format;
            format++;
        }
        while (*format != 0 && strchr("hlqjzt", *format) != NULL) {
            longs += *format != 'h';
            format++;
        }
        part[used] = 0;
        switch (*format) {
        case '%':
            fputc('%', to);
            break;
        case '@':
            describe(to, va_arg(arguments, CFTypeRef), 0);
            break;
        case 's': {
            const char *string = va_arg(arguments, const char *);
            strcat(part, "s");
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wformat-nonliteral"
            fprintf(to, part, string != NULL ? string : "(null)");
            break;
        }
        case 'p':
            fprintf(to, "%p", va_arg(arguments, void *));
            break;
        case 'd':
        case 'i':
        case 'u':
        case 'x':
        case 'X':
        case 'o':
        case 'c': {
            const long value = longs ? va_arg(arguments, long) : va_arg(arguments, int);
            if (*format != 'c')
                strcat(part, "l");
            part[strlen(part) + 1] = 0;
            part[strlen(part)] = *format;
            if (*format == 'c')
                fprintf(to, part, (int)value);
            else
                fprintf(to, part, value);
            break;
        }
        case 'f':
        case 'g':
        case 'e':
            part[used] = *format, part[used + 1] = 0;
            fprintf(to, part, va_arg(arguments, double));
#pragma clang diagnostic pop
            break;
        default:
            stop("a conversion that is not modelled");
        }
        format++;
    }
    fclose(to);
    // A piece of a character, from a %.5s, is no text.
    for (size_t i = 0; i < size; i++) {
        if (text[i] & 0x80)
            text[i] = '?';
    }
    result = bytes(STRING, text, (CFIndex)size);
    free(text);
    return result;
}

CFStringRef CFStringCreateWithFormatAndArguments(CFAllocatorRef a, CFDictionaryRef options,
                                                 CFStringRef format, va_list arguments);
CFStringRef CFStringCreateWithFormatAndArguments(CFAllocatorRef a, CFDictionaryRef options,
                                                 CFStringRef format, va_list arguments)
{
    (void)a, (void)options;
    return formatted(check(format, STRING)->bytes, arguments);
}

static struct cf *changing(CFTypeRef object, CFTypeID type)
{
    struct cf *o = (struct cf *)(uintptr_t)check(object, type);

    if (o->references < 0)
        stop("a constant is changed");
    return o;
}

static void append_bytes(CFTypeRef object, const char *more, size_t size)
{
    struct cf *o = changing(object, STRING);

    o->bytes = realloc(o->bytes, (size_t)o->length + size + 1);
    if (o->bytes == NULL)
        stop("no memory");
    memcpy(o->bytes + o->length, more, size);
    o->length += (CFIndex)size;
    o->bytes[o->length] = 0;
}
CFTypeRef CFStringCreateMutable(CFAllocatorRef a, CFIndex most);
CFTypeRef CFStringCreateMutable(CFAllocatorRef a, CFIndex most)
{
    (void)a, (void)most;
    return bytes(STRING, "", 0);
}
void CFStringAppend(CFTypeRef to, CFStringRef more);
void CFStringAppend(CFTypeRef to, CFStringRef more)
{
    const struct cf *o = check(more, STRING);
    append_bytes(to, o->bytes, (size_t)o->length);
}
void CFStringAppendCString(CFTypeRef to, const char *more, CFStringEncoding e);
void CFStringAppendCString(CFTypeRef to, const char *more, CFStringEncoding e)
{
    (void)e;
    append_bytes(to, more, strlen(more));
}
void CFStringAppendFormat(CFTypeRef to, CFDictionaryRef options, CFStringRef format, ...);
void CFStringAppendFormat(CFTypeRef to, CFDictionaryRef options, CFStringRef format, ...)
{
    va_list list;
    struct cf *more;

    (void)options;
    va_start(list, format);
    more = formatted(check(format, STRING)->bytes, list);
    va_end(list);
    CFStringAppend(to, more);
    CFRelease(more);
}
CFIndex CFStringCompare(CFStringRef one, CFStringRef other, CFOptionFlags options);
CFIndex CFStringCompare(CFStringRef one, CFStringRef other, CFOptionFlags options)
{
    const struct cf *a = check(one, STRING), *b = check(other, STRING);
    const int order = options & 1 ? strcasecmp(a->bytes, b->bytes) : strcmp(a->bytes, b->bytes);

    return order < 0 ? -1 : order > 0;
}
CFRange CFStringFind(CFStringRef in, CFStringRef what, CFOptionFlags options);
CFRange CFStringFind(CFStringRef in, CFStringRef what, CFOptionFlags options)
{
    const char *all = check(in, STRING)->bytes;
    const char *at = strstr(all, check(what, STRING)->bytes);

    (void)options;
    return at != NULL ? CFRangeMake(at - all, CFStringGetLength(what)) : CFRangeMake(-1, 0);
}
Boolean CFStringHasPrefix(CFStringRef string, CFStringRef prefix);
Boolean CFStringHasPrefix(CFStringRef string, CFStringRef prefix)
{
    const struct cf *a = check(string, STRING), *b = check(prefix, STRING);
    return a->length >= b->length && memcmp(a->bytes, b->bytes, (size_t)b->length) == 0;
}
Boolean CFStringGetCString(CFStringRef string, char *buffer, CFIndex size, CFStringEncoding e);
Boolean CFStringGetCString(CFStringRef string, char *buffer, CFIndex size, CFStringEncoding e)
{
    const struct cf *o = check(string, STRING);

    (void)e;
    // CoreFoundation leaves an empty string when it does not fit.
    if (o->length >= size || (size_t)o->length != strlen(o->bytes)) {
        if (size > 0)
            buffer[0] = 0;
        return false;
    }
    memcpy(buffer, o->bytes, (size_t)o->length + 1);
    return true;
}
CFIndex CFStringGetMaximumSizeForEncoding(CFIndex length, CFStringEncoding e);
CFIndex CFStringGetMaximumSizeForEncoding(CFIndex length, CFStringEncoding e)
{
    (void)e;
    return length * 3;
}
CFStringRef CFStringCreateWithCStringNoCopy(CFAllocatorRef a, const char *text, CFStringEncoding e,
                                            CFAllocatorRef free_with);
CFStringRef CFStringCreateWithCStringNoCopy(CFAllocatorRef a, const char *text, CFStringEncoding e,
                                            CFAllocatorRef free_with)
{
    (void)free_with;
    return CFStringCreateWithCString(a, text, e);
}

// More of CoreFoundation's collections.

#undef kCFAllocatorDefault
const CFAllocatorRef kCFAllocatorDefault = NULL;
const CFAllocatorRef kCFAllocatorNull = NULL;
#undef kCFAbsoluteTimeIntervalSince1970
const double kCFAbsoluteTimeIntervalSince1970 = SINCE_1970;
const double kCFAbsoluteTimeIntervalSince1904 = 3061152000.0;

CFArrayRef CFArrayCreate(CFAllocatorRef a, const void **values, CFIndex count,
                         const CFArrayCallBacks *c);
CFArrayRef CFArrayCreate(CFAllocatorRef a, const void **values, CFIndex count,
                         const CFArrayCallBacks *c)
{
    CFMutableArrayRef array = CFArrayCreateMutable(a, 0, c);

    for (CFIndex i = 0; i < count; i++)
        CFArrayAppendValue(array, values[i]);
    return array;
}
CFMutableArrayRef CFArrayCreateMutableCopy(CFAllocatorRef a, CFIndex capacity, CFArrayRef from);
CFMutableArrayRef CFArrayCreateMutableCopy(CFAllocatorRef a, CFIndex capacity, CFArrayRef from)
{
    const struct cf *o = check(from, ARRAY);
    CFMutableArrayRef array = CFArrayCreateMutable(a, capacity, &kCFTypeArrayCallBacks);

    array->holds_values = o->holds_values;
    array->by_address = o->by_address;
    for (CFIndex i = 0; i < o->count; i++)
        CFArrayAppendValue(array, o->items[i]);
    return array;
}
CFIndex CFArrayGetFirstIndexOfValue(CFArrayRef array, CFRange range, const void *value);
CFIndex CFArrayGetFirstIndexOfValue(CFArrayRef array, CFRange range, const void *value)
{
    const struct cf *o = check(array, ARRAY);

    if (range.location < 0 || range.length < 0 || range.location + range.length > o->count)
        stop("a range outside the array");
    for (CFIndex i = range.location; i < range.location + range.length; i++) {
        if (o->equal ? o->equal(o->items[i], value)
                     : o->items[i] == value || (!o->by_address && CFEqual(o->items[i], value)))
            return i;
    }
    return -1;
}
Boolean CFArrayContainsValue(CFArrayRef array, CFRange range, const void *value);
Boolean CFArrayContainsValue(CFArrayRef array, CFRange range, const void *value)
{
    return CFArrayGetFirstIndexOfValue(array, range, value) >= 0;
}
void CFArrayInsertValueAtIndex(CFMutableArrayRef array, CFIndex at, const void *value);
void CFArrayInsertValueAtIndex(CFMutableArrayRef array, CFIndex at, const void *value)
{
    struct cf *o = changing(array, ARRAY);

    if (at < 0 || at > o->count)
        stop("index outside the array");
    CFArrayAppendValue(array, value);
    memmove(&o->items[at + 1], &o->items[at], (size_t)(o->count - 1 - at) * sizeof(*o->items));
    o->items[at] = value;
}
void CFArraySetValueAtIndex(CFMutableArrayRef array, CFIndex at, const void *value);
void CFArraySetValueAtIndex(CFMutableArrayRef array, CFIndex at, const void *value)
{
    struct cf *o = changing(array, ARRAY);
    const void *old;

    if (at == o->count) {
        CFArrayAppendValue(array, value);
        return;
    }
    old = CFArrayGetValueAtIndex(array, at);
    o->items[at] = o->holds_values ? CFRetain(value) : value;
    if (o->holds_values)
        CFRelease(old);
}
void CFArrayRemoveValueAtIndex(CFMutableArrayRef array, CFIndex at);
void CFArrayRemoveValueAtIndex(CFMutableArrayRef array, CFIndex at)
{
    struct cf *o = changing(array, ARRAY);
    const void *old = CFArrayGetValueAtIndex(array, at);

    o->count--;
    memmove(&o->items[at], &o->items[at + 1], (size_t)(o->count - at) * sizeof(*o->items));
    // The place of the next item is where append() looks for it: at a power of two it grows.
    o->items = realloc(o->items, (size_t)(2 * o->count + 1) * sizeof(*o->items));
    if (o->holds_values)
        CFRelease(old);
}
void CFArrayRemoveAllValues(CFMutableArrayRef array);
void CFArrayRemoveAllValues(CFMutableArrayRef array)
{
    while (CFArrayGetCount(array) > 0)
        CFArrayRemoveValueAtIndex(array, CFArrayGetCount(array) - 1);
}
void CFArrayAppendArray(CFMutableArrayRef array, CFArrayRef from, CFRange range);
void CFArrayAppendArray(CFMutableArrayRef array, CFArrayRef from, CFRange range)
{
    for (CFIndex i = 0; i < range.length; i++)
        CFArrayAppendValue(array, CFArrayGetValueAtIndex(from, range.location + i));
}
void CFArraySortValues(CFMutableArrayRef array, CFRange range,
                       CFIndex (*compare)(const void *, const void *, void *), void *context);
void CFArraySortValues(CFMutableArrayRef array, CFRange range,
                       CFIndex (*compare)(const void *, const void *, void *), void *context)
{
    struct cf *o = changing(array, ARRAY);

    if (range.location < 0 || range.length < 0 || range.location + range.length > o->count)
        stop("a range outside the array");
    for (CFIndex i = range.location + 1; i < range.location + range.length; i++) {
        for (CFIndex at = i;
             at > range.location && compare(o->items[at - 1], o->items[at], context) > 0; at--) {
            const void *value = o->items[at];
            o->items[at] = o->items[at - 1];
            o->items[at - 1] = value;
        }
    }
}

Boolean CFSetContainsValue(CFSetRef set, const void *value);
Boolean CFSetContainsValue(CFSetRef set, const void *value)
{
    return find(check(set, SET), value) != NULL;
}
void CFSetRemoveValue(CFMutableSetRef set, const void *value);
void CFSetRemoveValue(CFMutableSetRef set, const void *value)
{
    struct cf *o = changing(set, SET);
    const void **at = find(o, value);
    const void *old;

    if (at == NULL)
        return;
    old = *at;
    o->count--;
    memmove(at, at + 1, (size_t)(&o->items[o->count] - at) * sizeof(*at));
    o->items = realloc(o->items, (size_t)(2 * o->count + 1) * sizeof(*o->items));
    if (o->holds_values)
        CFRelease(old);
}
void CFSetRemoveAllValues(CFMutableSetRef set);
void CFSetRemoveAllValues(CFMutableSetRef set)
{
    while (CFSetGetCount(set) > 0)
        CFSetRemoveValue(set, set->items[0]);
}

CFDictionaryRef CFDictionaryCreate(CFAllocatorRef a, const void **keys, const void **values,
                                   CFIndex count, const CFDictionaryKeyCallBacks *k,
                                   const CFDictionaryValueCallBacks *v);
CFDictionaryRef CFDictionaryCreate(CFAllocatorRef a, const void **keys, const void **values,
                                   CFIndex count, const CFDictionaryKeyCallBacks *k,
                                   const CFDictionaryValueCallBacks *v)
{
    CFMutableDictionaryRef dictionary = CFDictionaryCreateMutable(a, 0, k, v);

    for (CFIndex i = 0; i < count; i++)
        CFDictionaryAddValue(dictionary, keys[i], values[i]);
    return dictionary;
}
CFMutableDictionaryRef CFDictionaryCreateMutableCopy(CFAllocatorRef a, CFIndex capacity,
                                                     CFDictionaryRef from);
CFMutableDictionaryRef CFDictionaryCreateMutableCopy(CFAllocatorRef a, CFIndex capacity,
                                                     CFDictionaryRef from)
{
    const struct cf *o = check(from, DICTIONARY);
    struct cf *copy = CFDictionaryCreateMutable(a, capacity, &kCFTypeDictionaryKeyCallBacks,
                                                &kCFTypeDictionaryValueCallBacks);

    copy->holds_keys = o->holds_keys;
    copy->holds_values = o->holds_values;
    copy->by_address = o->by_address;
    CFDictionaryApplyFunction(from, add_entry, copy);
    return copy;
}
CFDictionaryRef CFDictionaryCreateCopy(CFAllocatorRef a, CFDictionaryRef from);
CFDictionaryRef CFDictionaryCreateCopy(CFAllocatorRef a, CFDictionaryRef from)
{
    return CFDictionaryCreateMutableCopy(a, 0, from);
}
Boolean CFDictionaryContainsKey(CFDictionaryRef dictionary, const void *key);
Boolean CFDictionaryContainsKey(CFDictionaryRef dictionary, const void *key)
{
    return find(check(dictionary, DICTIONARY), key) != NULL;
}
Boolean CFDictionaryGetValueIfPresent(CFDictionaryRef dictionary, const void *key,
                                      const void **value);
Boolean CFDictionaryGetValueIfPresent(CFDictionaryRef dictionary, const void *key,
                                      const void **value)
{
    const void **at = find(check(dictionary, DICTIONARY), key);

    if (at != NULL && value != NULL)
        *value = at[1];
    return at != NULL;
}
void CFDictionaryRemoveValue(CFMutableDictionaryRef dictionary, const void *key)
{
    struct cf *o = changing(dictionary, DICTIONARY);
    const void **at = find(o, key);
    const void *old_key, *old_value;

    if (at == NULL)
        return;
    old_key = at[0], old_value = at[1];
    o->count -= 2;
    memmove(at, at + 2, (size_t)(&o->items[o->count] - at) * sizeof(*at));
    o->items = realloc(o->items, (size_t)(2 * o->count + 2) * sizeof(*o->items));
    if (o->holds_keys)
        CFRelease(old_key);
    if (o->holds_values)
        CFRelease(old_value);
}
void CFDictionaryRemoveAllValues(CFMutableDictionaryRef dictionary);
void CFDictionaryRemoveAllValues(CFMutableDictionaryRef dictionary)
{
    while (CFDictionaryGetCount(dictionary) > 0)
        CFDictionaryRemoveValue(dictionary, dictionary->items[0]);
}

CFIndex CFNumberCompare(CFNumberRef one, CFNumberRef other, void *context);
CFIndex CFNumberCompare(CFNumberRef one, CFNumberRef other, void *context)
{
    double a = 0, b = 0;

    (void)context;
    if (CFEqual(one, other))
        return 0;
    CFNumberGetValue(one, kCFNumberDoubleType, &a);
    CFNumberGetValue(other, kCFNumberDoubleType, &b);
    return a < b ? -1 : 1;
}

CFDataRef CFDataCreateWithBytesNoCopy(CFAllocatorRef a, const UInt8 *from, CFIndex length,
                                      CFAllocatorRef free_with);
CFDataRef CFDataCreateWithBytesNoCopy(CFAllocatorRef a, const UInt8 *from, CFIndex length,
                                      CFAllocatorRef free_with)
{
    (void)free_with;
    return CFDataCreate(a, from, length);
}

// Dates and the calendar, in UTC.

double CFAbsoluteTimeGetCurrent(void);
double CFAbsoluteTimeGetCurrent(void)
{
    return (double)wall_now() / 1e9 - SINCE_1970;
}
CFIndex CFDateCompare(CFDateRef one, CFDateRef other, void *context);
CFIndex CFDateCompare(CFDateRef one, CFDateRef other, void *context)
{
    const double a = CFDateGetAbsoluteTime(one), b = CFDateGetAbsoluteTime(other);

    (void)context;
    return a < b ? -1 : a > b;
}
double CFDateGetTimeIntervalSinceDate(CFDateRef one, CFDateRef other);
double CFDateGetTimeIntervalSinceDate(CFDateRef one, CFDateRef other)
{
    return CFDateGetAbsoluteTime(one) - CFDateGetAbsoluteTime(other);
}

static CFTypeRef other(void)
{
    return create(OTHER);
}
const CFTypeRef kCFGregorianCalendar =
    &(const struct cf){.type = STRING, .references = -1, .bytes = "gregorian", .length = 9};
CFTypeRef CFCalendarCreateWithIdentifier(CFAllocatorRef a, CFTypeRef identifier);
CFTypeRef CFCalendarCreateWithIdentifier(CFAllocatorRef a, CFTypeRef identifier)
{
    (void)a, (void)identifier;
    return other();
}

static int *component(struct tm *tm, char name)
{
    switch (name) {
    case 'y':
        return &tm->tm_year;
    case 'M':
        return &tm->tm_mon;
    case 'd':
        return &tm->tm_mday;
    case 'H':
        return &tm->tm_hour;
    case 'm':
        return &tm->tm_min;
    case 's':
        return &tm->tm_sec;
    case 'E':
        return &tm->tm_wday;
    }
    stop("a part of a date that is not modelled");
}
static int first_of(char name)
{
    return name == 'y' ? 1900 : name == 'M' || name == 'E';
}
Boolean CFCalendarDecomposeAbsoluteTime(CFTypeRef calendar, double at, const char *parts, ...);
Boolean CFCalendarDecomposeAbsoluteTime(CFTypeRef calendar, double at, const char *parts, ...)
{
    struct tm tm = {0};
    // As far as a year is a number.
    const double least = -6e16, most = 6e16;
    const time_t seconds = (time_t)whole(fmin(fmax(at, least), most) + SINCE_1970);
    va_list list;

    check(calendar, OTHER);
    gmtime_r(&seconds, &tm);
    va_start(list, parts);
    for (; *parts != 0; parts++)
        *va_arg(list, int *) =
            (int)((unsigned)*component(&tm, *parts) + (unsigned)first_of(*parts));
    va_end(list);
    return true;
}
Boolean CFCalendarComposeAbsoluteTime(CFTypeRef calendar, double *at, const char *parts, ...);
Boolean CFCalendarComposeAbsoluteTime(CFTypeRef calendar, double *at, const char *parts, ...)
{
    struct tm tm = {.tm_mday = 1, .tm_year = 101};
    va_list list;

    check(calendar, OTHER);
    va_start(list, parts);
    for (; *parts != 0; parts++)
        *component(&tm, *parts) = (int)((unsigned)va_arg(list, int) - (unsigned)first_of(*parts));
    va_end(list);
    *at = (double)timegm(&tm) - SINCE_1970;
    return true;
}
Boolean CFCalendarAddComponents(CFTypeRef calendar, double *at, CFOptionFlags options,
                                const char *parts, ...);
Boolean CFCalendarAddComponents(CFTypeRef calendar, double *at, CFOptionFlags options,
                                const char *parts, ...)
{
    va_list list;

    (void)options;
    check(calendar, OTHER);
    if (strcmp(parts, "d") != 0)
        stop("a part of a date that is not modelled");
    va_start(list, parts);
    *at += 86400.0 * va_arg(list, int);
    va_end(list);
    return true;
}
CFTypeRef CFDateFormatterCreate(CFAllocatorRef a, CFTypeRef locale, CFIndex date, CFIndex time);
CFTypeRef CFDateFormatterCreate(CFAllocatorRef a, CFTypeRef locale, CFIndex date, CFIndex time)
{
    (void)a, (void)locale, (void)date, (void)time;
    return other();
}
CFStringRef CFDateFormatterCreateStringWithDate(CFAllocatorRef a, CFTypeRef formatter,
                                                CFDateRef date);
CFStringRef CFDateFormatterCreateStringWithDate(CFAllocatorRef a, CFTypeRef formatter,
                                                CFDateRef date)
{
    (void)a;
    check(formatter, OTHER);
    check(date, DATE);
    return bytes(STRING, "a date", 6);
}
void CFTimeZoneResetSystem(void);
void CFTimeZoneResetSystem(void) {}
CFTypeRef CFTimeZoneCopySystem(void);
CFTypeRef CFTimeZoneCopySystem(void)
{
    return other();
}
double CFTimeZoneGetSecondsFromGMT(CFTypeRef zone, double at);
double CFTimeZoneGetSecondsFromGMT(CFTypeRef zone, double at)
{
    (void)at;
    check(zone, OTHER);
    return 0;
}

CFTypeRef CFUUIDCreate(CFAllocatorRef a);
CFTypeRef CFUUIDCreate(CFAllocatorRef a)
{
    static CFUUIDBytes next;

    next.byte[15]++;
    return CFUUIDCreateFromUUIDBytes(a, next);
}
CFStringRef CFUUIDCreateString(CFAllocatorRef a, CFUUIDRef uuid);
CFStringRef CFUUIDCreateString(CFAllocatorRef a, CFUUIDRef uuid)
{
    (void)a;
    check(uuid, UUID);
    return bytes(STRING, "00000000-0000-0000-0000-000000000000", 36);
}

// Files: there are none, and no settings.

CFTypeRef CFURLCreateWithFileSystemPath(CFAllocatorRef a, CFStringRef path, CFIndex style,
                                        Boolean d);
CFTypeRef CFURLCreateWithFileSystemPath(CFAllocatorRef a, CFStringRef path, CFIndex style,
                                        Boolean d)
{
    (void)a, (void)style, (void)d;
    check(path, STRING);
    return other();
}
Boolean CFURLGetFileSystemRepresentation(CFTypeRef url, Boolean all, UInt8 *buffer, CFIndex size);
Boolean CFURLGetFileSystemRepresentation(CFTypeRef url, Boolean all, UInt8 *buffer, CFIndex size)
{
    (void)url, (void)all, (void)buffer, (void)size;
    return false;
}
CFTypeRef CFReadStreamCreateWithFile(CFAllocatorRef a, CFTypeRef url);
CFTypeRef CFReadStreamCreateWithFile(CFAllocatorRef a, CFTypeRef url)
{
    (void)a, (void)url;
    return NULL;
}
Boolean CFReadStreamOpen(CFTypeRef stream);
Boolean CFReadStreamOpen(CFTypeRef stream)
{
    (void)stream;
    return false;
}
void CFReadStreamClose(CFTypeRef stream);
void CFReadStreamClose(CFTypeRef stream)
{
    (void)stream;
}
CFTypeRef CFPropertyListCreateWithStream(CFAllocatorRef a, CFTypeRef stream, CFIndex length,
                                         CFOptionFlags options, CFIndex *format, CFTypeRef *error);
CFTypeRef CFPropertyListCreateWithStream(CFAllocatorRef a, CFTypeRef stream, CFIndex length,
                                         CFOptionFlags options, CFIndex *format, CFTypeRef *error)
{
    (void)a, (void)stream, (void)length, (void)options, (void)format, (void)error;
    return NULL;
}
CFTypeRef CFPreferencesCopyValue(CFStringRef key, CFStringRef program, CFStringRef user,
                                 CFStringRef host);
CFTypeRef CFPreferencesCopyValue(CFStringRef key, CFStringRef program, CFStringRef user,
                                 CFStringRef host)
{
    (void)key, (void)program, (void)user, (void)host;
    return NULL;
}
void CFPreferencesSetValue(CFStringRef key, CFTypeRef value, CFStringRef program, CFStringRef user,
                           CFStringRef host);
void CFPreferencesSetValue(CFStringRef key, CFTypeRef value, CFStringRef program, CFStringRef user,
                           CFStringRef host)
{
    (void)key, (void)program, (void)user, (void)host;
    if (value != NULL)
        walk(value, 0);
}
Boolean CFPreferencesSynchronize(CFStringRef program, CFStringRef user, CFStringRef host);
Boolean CFPreferencesSynchronize(CFStringRef program, CFStringRef user, CFStringRef host)
{
    (void)program, (void)user, (void)host;
    return true;
}
const CFStringRef kCFPreferencesAnyUser =
    &(const struct cf){.type = STRING, .references = -1, .bytes = "any", .length = 3};
const CFStringRef kCFPreferencesCurrentHost =
    &(const struct cf){.type = STRING, .references = -1, .bytes = "host", .length = 4};
static CFTypeRef last_list;
const void *model_last_list(void)
{
    return last_list;
}
CFDataRef CFPropertyListCreateData(CFAllocatorRef a, CFTypeRef list, CFIndex format,
                                   CFOptionFlags options, CFTypeRef *error);
CFDataRef CFPropertyListCreateData(CFAllocatorRef a, CFTypeRef list, CFIndex format,
                                   CFOptionFlags options, CFTypeRef *error)
{
    (void)a, (void)format, (void)options, (void)error;
    walk(list, 0);
    if (last_list != NULL)
        CFRelease(last_list);
    last_list = CFRetain(list);
    return bytes(DATA, "a list", 6);
}
CFDataRef IOCFSerialize(CFTypeRef object, CFOptionFlags options);
CFDataRef IOCFSerialize(CFTypeRef object, CFOptionFlags options)
{
    return CFPropertyListCreateData(NULL, object, 0, options, NULL);
}

// XPC. Its objects are CoreFoundation's; a type is the address of its number.

CFTypeID _xpc_type_array = ARRAY, _xpc_type_dictionary = DICTIONARY,
         _xpc_type_connection = CONNECTION, _xpc_type_error = FAILURE, other_type = NONE;
const char *const _xpc_error_key_description = "XPCErrorDescription";

const CFTypeID *xpc_get_type(CFTypeRef object);
const CFTypeID *xpc_get_type(CFTypeRef object)
{
    switch (check(object, 0)->type) {
    case ARRAY:
        return &_xpc_type_array;
    case DICTIONARY:
        return &_xpc_type_dictionary;
    case CONNECTION:
        return &_xpc_type_connection;
    case FAILURE:
        return &_xpc_type_error;
    }
    return &other_type;
}
CFTypeRef xpc_retain(CFTypeRef object);
CFTypeRef xpc_retain(CFTypeRef object)
{
    return CFRetain(object);
}
void xpc_release(CFTypeRef object);
void xpc_release(CFTypeRef object)
{
    CFRelease(object);
}
CFMutableDictionaryRef xpc_dictionary_create(const char *const *keys, CFTypeRef *values,
                                             size_t count);
CFMutableDictionaryRef xpc_dictionary_create(const char *const *keys, CFTypeRef *values,
                                             size_t count)
{
    (void)keys, (void)values;
    if (count != 0)
        stop("a dictionary of XPC with values from the start");
    return CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks,
                                     &kCFTypeDictionaryValueCallBacks);
}
CFMutableDictionaryRef xpc_dictionary_create_reply(CFTypeRef message);
CFMutableDictionaryRef xpc_dictionary_create_reply(CFTypeRef message)
{
    check(message, DICTIONARY);
    return xpc_dictionary_create(NULL, NULL, 0);
}
CFTypeRef xpc_dictionary_get_value(CFTypeRef dictionary, const char *key);
CFTypeRef xpc_dictionary_get_value(CFTypeRef dictionary, const char *key)
{
    const struct cf *o = check(dictionary, 0);

    // XPC answers so for what is no dictionary.
    if (o->type != DICTIONARY)
        return NULL;
    for (CFIndex i = 0; i < o->count; i += 2) {
        if (strcmp(check(o->items[i], STRING)->bytes, key) == 0)
            return o->items[i + 1];
    }
    return NULL;
}
static const struct cf *value_of(CFTypeRef dictionary, const char *key, CFTypeID type)
{
    CFTypeRef value = xpc_dictionary_get_value(dictionary, key);
    return value != NULL && check(value, 0)->type == type ? check(value, 0) : NULL;
}
bool xpc_dictionary_get_bool(CFTypeRef dictionary, const char *key);
bool xpc_dictionary_get_bool(CFTypeRef dictionary, const char *key)
{
    const struct cf *value = value_of(dictionary, key, BOOLEAN);
    return value != NULL && value->value.integer != 0;
}
uint64_t xpc_dictionary_get_uint64(CFTypeRef dictionary, const char *key);
uint64_t xpc_dictionary_get_uint64(CFTypeRef dictionary, const char *key)
{
    const struct cf *value = value_of(dictionary, key, NUMBER);
    return value != NULL ? (uint64_t)value->value.integer : 0;
}
int64_t xpc_dictionary_get_int64(CFTypeRef dictionary, const char *key);
int64_t xpc_dictionary_get_int64(CFTypeRef dictionary, const char *key)
{
    return (int64_t)xpc_dictionary_get_uint64(dictionary, key);
}
const char *xpc_dictionary_get_string(CFTypeRef dictionary, const char *key);
const char *xpc_dictionary_get_string(CFTypeRef dictionary, const char *key)
{
    const struct cf *value;

    if (check(dictionary, 0)->type == FAILURE)
        return "Connection invalid";
    value = value_of(dictionary, key, STRING);
    return value != NULL ? value->bytes : NULL;
}
void xpc_dictionary_set_value(CFMutableDictionaryRef dictionary, const char *key, CFTypeRef value);
void xpc_dictionary_set_value(CFMutableDictionaryRef dictionary, const char *key, CFTypeRef value)
{
    CFStringRef name = CFStringCreateWithCString(NULL, key, kCFStringEncodingUTF8);

    if (value != NULL)
        CFDictionarySetValue(dictionary, name, value);
    else
        CFDictionaryRemoveValue(dictionary, name);
    CFRelease(name);
}
void xpc_dictionary_set_uint64(CFMutableDictionaryRef dictionary, const char *key, uint64_t value);
void xpc_dictionary_set_uint64(CFMutableDictionaryRef dictionary, const char *key, uint64_t value)
{
    CFNumberRef number = CFNumberCreate(NULL, kCFNumberSInt64Type, &value);

    xpc_dictionary_set_value(dictionary, key, number);
    CFRelease(number);
}
void xpc_dictionary_set_bool(CFMutableDictionaryRef dictionary, const char *key, bool value);
void xpc_dictionary_set_bool(CFMutableDictionaryRef dictionary, const char *key, bool value)
{
    xpc_dictionary_set_value(dictionary, key, value ? kCFBooleanTrue : kCFBooleanFalse);
}

static const void *copy_all(const void *object)
{
    const struct cf *o = check(object, 0);
    struct cf *copy;

    if (o->type != ARRAY && o->type != DICTIONARY)
        return CFRetain(object);
    copy = create(o->type);
    copy->holds_keys = copy->holds_values = true;
    for (CFIndex i = 0; i < o->count; i++)
        append(copy, copy_all(o->items[i]));
    return copy;
}
// The bridge has a fuzz target of its own, Tests/host/cf_xpc_bridge.
CFTypeRef _CFXPCCreateCFObjectFromXPCObject(CFTypeRef object);
CFTypeRef _CFXPCCreateCFObjectFromXPCObject(CFTypeRef object)
{
    return object != NULL ? copy_all(object) : NULL;
}
CFTypeRef _CFXPCCreateCFObjectFromXPCMessage(CFTypeRef message);
CFTypeRef _CFXPCCreateCFObjectFromXPCMessage(CFTypeRef message)
{
    return message != NULL && check(message, 0)->type == DICTIONARY ? copy_all(message) : NULL;
}
CFTypeRef _CFXPCCreateXPCObjectFromCFObject(CFTypeRef object);
CFTypeRef _CFXPCCreateXPCObjectFromCFObject(CFTypeRef object)
{
    if (object == NULL)
        return NULL;
    walk(object, 0);
    return copy_all(object);
}

// A connection keeps its numbers where a number keeps its value, and its handler as its characters.
static struct block *listener;

static struct cf *is_connection(CFTypeRef object)
{
    return (struct cf *)(uintptr_t)check(object, CONNECTION);
}
CFTypeRef xpc_connection_create_mach_service(const char *name, void *queue, uint64_t flags);
CFTypeRef xpc_connection_create_mach_service(const char *name, void *queue, uint64_t flags)
{
    (void)name, (void)queue, (void)flags;
    return create(CONNECTION);
}
void xpc_connection_set_target_queue(CFTypeRef connection, void *queue);
void xpc_connection_set_target_queue(CFTypeRef connection, void *queue)
{
    struct cf *o = is_connection(connection);

    is_dispatch(queue);
    o->length = 0;
    o->items = queue; // count stays 0, so nobody takes it for a list
}
void xpc_connection_set_event_handler(CFTypeRef connection, void *block);
void xpc_connection_set_event_handler(CFTypeRef connection, void *block)
{
    struct cf *o = is_connection(connection);

    if (o->value.wide.low == 0) { // no program is at the other end: it is the service
        _Block_release(listener);
        listener = _Block_copy(block);
        return;
    }
    _Block_release(o->bytes);
    o->bytes = _Block_copy(block);
}
void xpc_connection_resume(CFTypeRef connection);
void xpc_connection_resume(CFTypeRef connection)
{
    is_connection(connection);
}
void xpc_connection_cancel(CFTypeRef connection);
void xpc_connection_cancel(CFTypeRef connection)
{
    is_connection(connection)->length = 1;
}
int xpc_connection_get_pid(CFTypeRef connection);
int xpc_connection_get_pid(CFTypeRef connection)
{
    return (int)is_connection(connection)->value.wide.low;
}
unsigned xpc_connection_get_euid(CFTypeRef connection);
unsigned xpc_connection_get_euid(CFTypeRef connection)
{
    return (unsigned)is_connection(connection)->value.wide.high;
}
unsigned xpc_connection_get_egid(CFTypeRef connection);
unsigned xpc_connection_get_egid(CFTypeRef connection)
{
    return xpc_connection_get_euid(connection);
}
void xpc_connection_get_audit_token(CFTypeRef connection, uint32_t token[8]);
void xpc_connection_get_audit_token(CFTypeRef connection, uint32_t token[8])
{
    const uint32_t euid = xpc_connection_get_euid(connection);
    const uint32_t from[8] = {euid, euid, euid,
                              euid, euid, (uint32_t)xpc_connection_get_pid(connection)};
    memcpy(token, from, sizeof(from));
}
void xpc_connection_send_message(CFTypeRef connection, CFTypeRef message);
void xpc_connection_send_message(CFTypeRef connection, CFTypeRef message)
{
    is_connection(connection);
    check(message, DICTIONARY);
    walk(message, 0);
}

static struct question {
    struct question *next;
    struct dispatch *queue;
    struct block *handler;
} *questions;

void xpc_connection_send_message_with_reply(CFTypeRef connection, CFTypeRef message, void *queue,
                                            void *handler);
void xpc_connection_send_message_with_reply(CFTypeRef connection, CFTypeRef message, void *queue,
                                            void *handler)
{
    struct question *question = calloc(1, sizeof(*question));
    struct question **last = &questions;

    xpc_connection_send_message(connection, message);
    if (question == NULL)
        stop("no memory");
    is_dispatch(queue)->references++;
    question->queue = queue;
    question->handler = _Block_copy(handler);
    while (*last != NULL)
        last = &(*last)->next;
    *last = question;
}

struct delivery {
    struct block *handler;
    const void *object;
};
static void deliver(void *context)
{
    struct delivery *delivery = context;
    ((void (*)(void *, const void *))(void *)delivery->handler->invoke)(delivery->handler,
                                                                        delivery->object);
}

bool model_answer(const void *reply)
{
    struct question *question = questions;
    struct cf *failure = create(FAILURE);

    if (question != NULL) {
        struct delivery delivery = {question->handler, reply != NULL ? reply : failure};

        questions = question->next;
        run_on(question->queue, deliver, &delivery);
        _Block_release(question->handler);
        dispatch_release(question->queue);
        free(question);
        model_drain();
    }
    CFRelease(failure);
    return question != NULL;
}

static void send_to(CFTypeRef connection, struct block *handler, CFTypeRef object)
{
    struct cf *o = is_connection(connection);
    struct delivery delivery = {handler, object};

    if (handler == NULL || o->items == NULL)
        stop("nobody listens to the connection");
    CFRetain(connection);
    handler = _Block_copy(handler);
    run_on((struct dispatch *)(void *)o->items, deliver, &delivery);
    _Block_release(handler);
    model_drain();
    CFRelease(connection);
}

void *model_connect(int pid, unsigned euid)
{
    struct cf *o = create(CONNECTION);
    struct delivery delivery = {listener, o};

    if (listener == NULL)
        stop("powerd has no XPC service");
    o->value.wide.low = (uint64_t)pid;
    o->value.wide.high = euid;
    deliver(&delivery);
    model_drain();
    return o;
}
void model_send(void *connection, const void *message)
{
    if (is_connection(connection)->length == 0)
        send_to(connection, (struct block *)(void *)is_connection(connection)->bytes, message);
}
void model_disconnect(void *connection)
{
    struct cf *o = is_connection(connection);
    struct cf *failure = create(FAILURE);
    struct block *handler = (struct block *)(void *)o->bytes;

    send_to(connection, handler, failure);
    CFRelease(failure);
    o->bytes = NULL;
    o->items = NULL;
    _Block_release(handler);
    CFRelease(connection);
}

// Mach.

uint32_t mach_task_self_ = 0x103, bootstrap_port = 0x107;
const uint32_t kIOMainPortDefault = 0;
char NDR_record[8];

static struct memory {
    struct memory *next;
    void *at;
    size_t size;
} *memory;

int vm_allocate(uint32_t task, uintptr_t *at, size_t size, int flags);
int vm_allocate(uint32_t task, uintptr_t *at, size_t size, int flags)
{
    struct memory *one = calloc(1, sizeof(*one));

    (void)task, (void)flags;
    if (one == NULL || (one->at = calloc(1, size != 0 ? size : 1)) == NULL)
        stop("no memory");
    one->size = size;
    one->next = memory;
    memory = one;
    *at = (uintptr_t)one->at;
    return 0;
}
int vm_deallocate(uint32_t task, uintptr_t at, size_t size);
int vm_deallocate(uint32_t task, uintptr_t at, size_t size)
{
    (void)task;
    if (at == 0 && size == 0)
        return 0;
    for (struct memory **link = &memory; *link != NULL; link = &(*link)->next) {
        struct memory *one = *link;

        if ((uintptr_t)one->at != at)
            continue;
        if (one->size != size)
            stop("part of the memory of a message is given back");
        *link = one->next;
        free(one->at);
        free(one);
        return 0;
    }
    stop("memory is given back that is not there");
}
uintptr_t model_memory(const void *from, size_t size)
{
    uintptr_t at;

    if (size == 0)
        return 0;
    vm_allocate(0, &at, size, 1);
    memcpy((void *)at, from, size);
    return at;
}
size_t model_memory_live(void)
{
    size_t count = 0;

    for (struct memory *at = memory; at != NULL; at = at->next)
        count++;
    return count;
}

#define RETURNS(type, name, value, ...)                                                            \
    type name(__VA_ARGS__);                                                                        \
    type name(__VA_ARGS__)                                                                         \
    {                                                                                              \
        return value;                                                                              \
    }
static uint32_t next_port = 0x1003;
RETURNS(uint32_t, mach_host_self, 0x10b, void)
RETURNS(int, mach_msg, 0, void *m, int o, uint32_t s, uint32_t r, uint32_t n, uint32_t t,
        uint32_t y)
RETURNS(int, mach_port_deallocate, 0, uint32_t task, uint32_t name)
RETURNS(int, host_request_notification, 0, uint32_t host, int kind, uint32_t port)
RETURNS(uint32_t, mig_get_reply_port, 0, void)
void mach_msg_destroy(void *message);
void mach_msg_destroy(void *message)
{
    (void)message;
}
void mig_put_reply_port(uint32_t port);
void mig_put_reply_port(uint32_t port)
{
    (void)port;
}
void mig_dealloc_reply_port(uint32_t port);
void mig_dealloc_reply_port(uint32_t port)
{
    (void)port;
}
int mach_port_allocate(uint32_t task, int right, uint32_t *name);
int mach_port_allocate(uint32_t task, int right, uint32_t *name)
{
    (void)task, (void)right;
    *name = next_port += 4;
    return 0;
}
int bootstrap_check_in(uint32_t bootstrap, const char *name, uint32_t *port);
int bootstrap_check_in(uint32_t bootstrap, const char *name, uint32_t *port)
{
    (void)bootstrap, (void)name;
    *port = next_port += 4;
    return 0;
}
int bootstrap_look_up(uint32_t bootstrap, const char *name, uint32_t *port);
int bootstrap_look_up(uint32_t bootstrap, const char *name, uint32_t *port)
{
    (void)bootstrap, (void)name;
    *port = 0;
    return 1102;
}
int task_get_special_port(uint32_t task, int which, uint32_t *port);
int task_get_special_port(uint32_t task, int which, uint32_t *port)
{
    (void)task, (void)which;
    *port = bootstrap_port;
    return 0;
}
uint64_t mach_absolute_time(void);
uint64_t mach_absolute_time(void)
{
    return clock_now - 1798600000000000000ULL;
}
uint64_t mach_continuous_time(void);
uint64_t mach_continuous_time(void)
{
    return mach_absolute_time();
}
int mach_get_times(uint64_t *absolute, uint64_t *continuous, struct timespec *wall);
int mach_get_times(uint64_t *absolute, uint64_t *continuous, struct timespec *wall)
{
    if (absolute != NULL)
        *absolute = mach_absolute_time();
    if (continuous != NULL)
        *continuous = mach_absolute_time();
    if (wall != NULL)
        *wall = (struct timespec){(time_t)(wall_now() / SECOND), (long)(wall_now() % SECOND)};
    return 0;
}
int mach_timebase_info(uint32_t *ratio);
int mach_timebase_info(uint32_t *ratio)
{
    ratio[0] = ratio[1] = 1;
    return 0;
}
static struct dispatch *service_queue;
void *dispatch_mach_create_f(const char *label, void *queue, void *context, void *handler);
void *dispatch_mach_create_f(const char *label, void *queue, void *context, void *handler)
{
    (void)label, (void)context, (void)handler;
    service_queue = is_dispatch(queue);
    return dispatch_make(CHANNEL, queue);
}
void dispatch_mach_connect(void *channel, uint32_t receive, uint32_t send, void *checkin);
void dispatch_mach_connect(void *channel, uint32_t receive, uint32_t send, void *checkin)
{
    (void)receive, (void)send, (void)checkin;
    is_dispatch(channel);
}
RETURNS(bool, dispatch_mach_mig_demux, false, void *c, void *s, size_t n, void *m)
RETURNS(void *, dispatch_mach_msg_get_msg, NULL, void *m, size_t *s)

// IOKit: a root domain that takes everything and has no properties, and nothing else.

struct listener {
    void (*callback)(void *, uint32_t, uint32_t, void *);
    void *context;
    uint32_t name;
};
// powerd listens for up to 45 seconds after each dark wake, and the 64 steps of the fuzz target can
// be 128 messages about wakes with no time between them.
enum { LISTENERS = 160 };
static struct listener listeners[LISTENERS];
static size_t listeners_count;
enum { ROOT_DOMAIN = 0x2003, ROOT_CONNECT = 0x2007 };

int IOServiceAddInterestNotification(void *port, uint32_t service, const char *kind,
                                     void (*callback)(void *, uint32_t, uint32_t, void *),
                                     void *context, uint32_t *notification);
int IOServiceAddInterestNotification(void *port, uint32_t service, const char *kind,
                                     void (*callback)(void *, uint32_t, uint32_t, void *),
                                     void *context, uint32_t *notification)
{
    (void)port, (void)service, (void)kind;
    if (listeners_count == LISTENERS)
        stop("more listeners than places");
    *notification = next_port += 4;
    listeners[listeners_count++] = (struct listener){callback, context, *notification};
    return 0;
}
int IOObjectRelease(uint32_t object);
int IOObjectRelease(uint32_t object)
{
    for (size_t i = 0; i < listeners_count; i++) {
        if (listeners[i].name == object) {
            memmove(&listeners[i], &listeners[i + 1], (--listeners_count - i) * sizeof(*listeners));
            break;
        }
    }
    return 0;
}
void model_kernel_says(uint32_t message, void *argument)
{
    for (size_t i = 0; i < listeners_count; i++)
        listeners[i].callback(listeners[i].context, ROOT_DOMAIN, message, argument);
    model_drain();
}
static struct listener power_callback;
uint32_t IORegisterForSystemPower(void *context, void **port, void *callback, uint32_t *notifier);
uint32_t IORegisterForSystemPower(void *context, void **port, void *callback, uint32_t *notifier)
{
    power_callback.callback = callback;
    power_callback.context = context;
    *port = (void *)(uintptr_t)other();
    *notifier = next_port += 4;
    return ROOT_CONNECT;
}
void model_kernel_asks(uint32_t message, long identifier)
{
    if (power_callback.callback == NULL)
        stop("powerd does not listen to the kernel");
    power_callback.callback(power_callback.context, ROOT_DOMAIN, message,
                            (void *)(uintptr_t)identifier);
    model_drain();
}
RETURNS(void *, IONotificationPortCreate, (void *)(uintptr_t)other(), uint32_t main)
void IONotificationPortDestroy(void *port);
void IONotificationPortDestroy(void *port)
{
    CFRelease(port);
}
void IONotificationPortSetDispatchQueue(void *port, void *queue);
void IONotificationPortSetDispatchQueue(void *port, void *queue)
{
    (void)port;
    is_dispatch(queue);
}
CFMutableDictionaryRef IOServiceMatching(const char *name);
CFMutableDictionaryRef IOServiceMatching(const char *name)
{
    (void)name;
    return xpc_dictionary_create(NULL, NULL, 0);
}
uint32_t IOServiceGetMatchingService(uint32_t main, CFTypeRef matching);
uint32_t IOServiceGetMatchingService(uint32_t main, CFTypeRef matching)
{
    (void)main;
    if (matching != NULL)
        CFRelease(matching);
    return 0;
}
int IOServiceGetMatchingServices(uint32_t main, CFTypeRef matching, uint32_t *iterator);
int IOServiceGetMatchingServices(uint32_t main, CFTypeRef matching, uint32_t *iterator)
{
    *iterator = 0;
    IOServiceGetMatchingService(main, matching);
    return 0;
}
int IOServiceAddMatchingNotification(void *port, const char *kind, CFTypeRef matching,
                                     void *callback, void *context, uint32_t *iterator);
int IOServiceAddMatchingNotification(void *port, const char *kind, CFTypeRef matching,
                                     void *callback, void *context, uint32_t *iterator)
{
    (void)port, (void)kind, (void)callback, (void)context;
    return IOServiceGetMatchingServices(0, matching, iterator);
}
RETURNS(uint32_t, IOIteratorNext, 0, uint32_t iterator)
RETURNS(uint32_t, IORegistryEntryFromPath, ROOT_DOMAIN, uint32_t main, const char *path)
RETURNS(CFTypeRef, IORegistryEntryCreateCFProperty, NULL, uint32_t e, CFStringRef k, void *a,
        uint32_t o)
int IORegistryEntryCreateCFProperties(uint32_t entry, CFTypeRef *properties, void *a,
                                      uint32_t options);
int IORegistryEntryCreateCFProperties(uint32_t entry, CFTypeRef *properties, void *a,
                                      uint32_t options)
{
    (void)entry, (void)a, (void)options;
    *properties = NULL;
    return -1;
}
int IORegistryEntrySetCFProperty(uint32_t entry, CFStringRef key, CFTypeRef value);
int IORegistryEntrySetCFProperty(uint32_t entry, CFStringRef key, CFTypeRef value)
{
    (void)entry;
    check(key, STRING);
    walk(value, 0);
    return 0;
}
int IOServiceOpen(uint32_t service, uint32_t task, uint32_t type, uint32_t *connect);
int IOServiceOpen(uint32_t service, uint32_t task, uint32_t type, uint32_t *connect)
{
    (void)service, (void)task, (void)type;
    *connect = ROOT_CONNECT;
    return 0;
}
RETURNS(int, IOServiceClose, 0, uint32_t connect)
int IOConnectCallMethod(uint32_t connect, uint32_t selector, const uint64_t *in, uint32_t in_count,
                        const void *in_struct, size_t in_size, uint64_t *out, uint32_t *out_count,
                        void *out_struct, size_t *out_size);
int IOConnectCallMethod(uint32_t connect, uint32_t selector, const uint64_t *in, uint32_t in_count,
                        const void *in_struct, size_t in_size, uint64_t *out, uint32_t *out_count,
                        void *out_struct, size_t *out_size)
{
    (void)connect, (void)selector, (void)in, (void)in_count, (void)in_struct, (void)in_size;
    if (out != NULL && out_count != NULL)
        memset(out, 0, *out_count * sizeof(*out));
    if (out_struct != NULL && out_size != NULL)
        memset(out_struct, 0, *out_size);
    return 0;
}
RETURNS(int, IOAllowPowerChange, 0, uint32_t connect, long identifier)
RETURNS(int, IOCancelPowerChange, 0, uint32_t connect, long identifier)

// The parts of IOKit.framework that read and keep settings: there are no settings.
#define REFUSED ((int)0xe00002bc)
RETURNS(int, IONoteToSelfSupported, 0, void)
RETURNS(int, IOCopyModel, REFUSED, char **model, uint32_t *major, uint32_t *minor)
RETURNS(CFTypeRef, IOPMCopyActivePMPreferences, NULL, void)
RETURNS(CFTypeRef, IOPMCopyPMPreferences, NULL, void)
RETURNS(CFTypeRef, IOPMCopyPreferencesOnFile, NULL, void)
RETURNS(CFTypeRef, IOPMCopySystemPowerSettings, NULL, void)
RETURNS(CFTypeRef, IOPMCopyUPSShutdownLevels, NULL, CFStringRef which)
RETURNS(int, IOPMSetUPSShutdownLevels, REFUSED, CFStringRef which, CFTypeRef levels)
RETURNS(int, IOPMCopyCPUPowerStatus, REFUSED, CFTypeRef *status)
RETURNS(int, IOPMCopySleepPreventersList, REFUSED, int kind, CFTypeRef *list)
RETURNS(int, IOPMCopySleepPreventersListWithID, REFUSED, int kind, CFTypeRef *list)
RETURNS(bool, IOPMFeatureIsAvailable, true, CFStringRef feature, CFStringRef source)
RETURNS(bool, IOPMFeatureIsAvailableWithSupportedTable, true, CFStringRef f, CFStringRef s,
        CFTypeRef t)
RETURNS(uint32_t, IOPMFindPowerManagement, ROOT_CONNECT, uint32_t main)
RETURNS(int, IOPMGetLastWakeTime, REFUSED, uint64_t *when, uint64_t *adjusted)
RETURNS(int, IOPMGetThermalWarningLevel, REFUSED, uint32_t *level)
enum { CAPABILITY_CPU = 1, CAPABILITY_VIDEO = 2, CAPABILITY_AUDIO = 4 };
RETURNS(bool, IOPMIsADarkWake, (c & CAPABILITY_CPU) && !(c & CAPABILITY_VIDEO), uint32_t c)
RETURNS(bool, IOPMIsASleep, !(c & CAPABILITY_CPU), uint32_t c)
RETURNS(bool, IOPMIsAUserWake, (c & CAPABILITY_VIDEO) != 0, uint32_t c)
RETURNS(void *, IOPMRegisterPrefsChangeNotification, NULL, void *queue, void *block)
RETURNS(int, IOPMSchedulePowerEvent, 0, CFDateRef when, CFStringRef who, CFStringRef type)
RETURNS(int, IOPMSetAggressiveness, 0, uint32_t connect, uint64_t type, uint64_t level)
RETURNS(int, IOPMSetPMPreference, 0, CFStringRef key, CFTypeRef value, CFStringRef source)
RETURNS(int, IOPMSetPMPreferences, 0, CFTypeRef all)
RETURNS(int, IOPMSetSystemPowerSetting, 0, CFStringRef key, CFTypeRef value)
RETURNS(int, IOPMSleepSystemWithOptions, 0, uint32_t connect, CFTypeRef options)
RETURNS(CFTypeRef, IOPMSleepWakeCopyUUID, NULL, void)
RETURNS(CFTypeRef, IOPSPowerSourceSupported, kCFBooleanFalse, CFTypeRef blob, CFStringRef type)
RETURNS(int, IOPSRequestBatteryUpdate, 0, int type)
RETURNS(int, IOPlatformCopyFeatureDefault, REFUSED, CFStringRef key, CFTypeRef *value)

// Notifications go nowhere.
RETURNS(uint32_t, notify_post, 0, const char *name)
RETURNS(uint32_t, notify_cancel, 0, int token)
RETURNS(uint32_t, notify_set_state, 0, int token, uint64_t state)
uint32_t notify_get_state(int token, uint64_t *state);
uint32_t notify_get_state(int token, uint64_t *state)
{
    (void)token;
    *state = 0;
    return 0;
}
uint32_t notify_register_check(const char *name, int *token);
uint32_t notify_register_check(const char *name, int *token)
{
    static int next = 1;

    (void)name;
    *token = next++;
    return 0;
}
uint32_t notify_register_dispatch(const char *name, int *token, void *queue, void *block);
uint32_t notify_register_dispatch(const char *name, int *token, void *queue, void *block)
{
    (void)queue, (void)block;
    return notify_register_check(name, token);
}
uint32_t notify_register_mach_port(const char *name, uint32_t *port, int flags, int *token);
uint32_t notify_register_mach_port(const char *name, uint32_t *port, int flags, int *token)
{
    (void)flags;
    *port = next_port += 4;
    return notify_register_check(name, token);
}
const char *const kOSThermalNotificationPressureLevelName = "com.apple.system.thermalpressurelevel";

// The log reads its arguments and forgets them.
char _os_log_default[64];
void *os_log_create(const char *subsystem, const char *category);
void *os_log_create(const char *subsystem, const char *category)
{
    (void)subsystem, (void)category;
    return _os_log_default;
}
RETURNS(bool, os_log_type_enabled, true, void *log, uint8_t type)
static void read_arguments(const char *format, va_list list)
{
    CFRelease(formatted(format, list));
}
void _os_log_internal(void *image, void *log, uint8_t type, const char *format, ...);
void _os_log_internal(void *image, void *log, uint8_t type, const char *format, ...)
{
    va_list list;

    (void)image, (void)log, (void)type;
    va_start(list, format);
    read_arguments(format, list);
    va_end(list);
}
void system_log(int priority, const char *format, ...) __asm__("_syslog$DARWIN_EXTSN");
void system_log(int priority, const char *format, ...)
{
    va_list list;

    (void)priority;
    va_start(list, format);
    read_arguments(format, list);
    va_end(list);
}
static char asl_object[8];
RETURNS(void *, asl_new, asl_object, uint32_t type)
RETURNS(void *, asl_open_path, asl_object, const char *path, uint32_t options)
RETURNS(int, asl_send, 0, void *client, void *message)
RETURNS(void *, asl_match, NULL, void *c, void *q, size_t *l, size_t s, size_t n, uint32_t d, int w)
RETURNS(const char *, asl_get, NULL, void *message, const char *key)
RETURNS(void *, asl_get_index, NULL, void *list, size_t index)
RETURNS(size_t, asl_count, 0, void *list)
void asl_release(void *object);
void asl_release(void *object)
{
    (void)object;
}
void asl_free(void *object);
void asl_free(void *object)
{
    (void)object;
}
void asl_append(void *list, void *object);
void asl_append(void *list, void *object)
{
    (void)list, (void)object;
}
int asl_set(void *message, const char *key, const char *value);
int asl_set(void *message, const char *key, const char *value)
{
    (void)message;
    return strlen(key) + (value != NULL ? strlen(value) : 0) > 0 ? 0 : -1;
}
RETURNS(int, asl_set_query, 0, void *m, const char *k, const char *v, uint32_t o)
int asl_log(void *client, void *message, int level, const char *format, ...);
int asl_log(void *client, void *message, int level, const char *format, ...)
{
    va_list list;

    (void)client, (void)message, (void)level;
    va_start(list, format);
    read_arguments(format, list);
    va_end(list);
    return 0;
}
RETURNS(int, kdebug_trace, 0, uint32_t code, uint64_t a, uint64_t b, uint64_t c, uint64_t d)

// Processes, and what powerd asks libSystem. The names that Linux has too are given the prefix
// "model_" by run.sh, so that nothing powerd does reaches the machine the test runs on.
int proc_name(int pid, char *buffer, uint32_t size);
int proc_name(int pid, char *buffer, uint32_t size)
{
    // A name is bytes, and need not be text. A process that is gone has none.
    if (pid % 4 == 0)
        return 0;
    return snprintf(buffer, size, pid % 4 == 3 ? "program \xff%d" : "program %d", pid);
}
RETURNS(int, proc_pidinfo, 0, int pid, int flavor, uint64_t argument, void *buffer, int size)
int *model_error(void) __asm__("__error");
int *model_error(void)
{
    return &errno;
}
#define SYSTEM(type, name, value, ...)                                                             \
    type model_##name(__VA_ARGS__);                                                                \
    type model_##name(__VA_ARGS__)                                                                 \
    {                                                                                              \
        errno = EPERM;                                                                             \
        return value;                                                                              \
    }
SYSTEM(int, kill, -1, int pid, int signal)
SYSTEM(int, unlink, -1, const char *path)
SYSTEM(int, mkdir, -1, const char *path, int mode)
SYSTEM(int, lchmod, -1, const char *path, int mode)
SYSTEM(int, open, -1, const char *path, int flags, int mode)
SYSTEM(int, close, 0, int file)
SYSTEM(int, fchmod, -1, int file, int mode)
SYSTEM(int, fcntl, -1, int file, int what, long argument)
SYSTEM(int, stat, -1, const char *path, void *to)
SYSTEM(int, lstat, -1, const char *path, void *to)
SYSTEM(int, fstat, -1, int file, void *to)
SYSTEM(int, statfs, -1, const char *path, void *to)
SYSTEM(int, waitpid, -1, int pid, int *status, int options)
SYSTEM(int, usleep, 0, unsigned time)
SYSTEM(int, sysctlbyname, -1, const char *name, void *old, size_t *size, void *new, size_t new_size)
SYSTEM(void *, getpwuid, NULL, unsigned uid)
SYSTEM(void *, getgrnam, NULL, const char *name)
SYSTEM(int, getgrouplist, -1, const char *name, int group, int *groups, int *count)
SYSTEM(char *, getenv, NULL, const char *name)
SYSTEM(void *, getutxent, NULL, void)
SYSTEM(int, posix_spawn, EPERM, int *pid, const char *p, void *f, void *a, char **v, char **e)
SYSTEM(int, posix_spawn_file_actions_init, 0, void *actions)
SYSTEM(int, posix_spawn_file_actions_destroy, 0, void *actions)
SYSTEM(int, posix_spawn_file_actions_addopen, 0, void *a, int f, const char *p, int o, int m)
SYSTEM(int, getpid, 90, void)
void model_setutxent(void);
void model_setutxent(void) {}
void model_endutxent(void);
void model_endutxent(void) {}
time_t model_time(time_t *to);
time_t model_time(time_t *to)
{
    const time_t now = (time_t)(wall_now() / SECOND);

    if (to != NULL)
        *to = now;
    return now;
}
int model_clock_gettime(int clock, struct timespec *to);
int model_clock_gettime(int clock, struct timespec *to)
{
    (void)clock;
    return mach_get_times(NULL, NULL, to);
}
char ***_NSGetEnviron(void);
char ***_NSGetEnviron(void)
{
    static char *none[1], **all = none;
    return &all;
}
void uuid_generate(unsigned char uuid[16]);
void uuid_generate(unsigned char uuid[16])
{
    memset(uuid, 7, 16);
}
void uuid_unparse_upper(const unsigned char uuid[16], char text[37]);
void uuid_unparse_upper(const unsigned char uuid[16], char text[37])
{
    (void)uuid;
    strcpy(text, "00000000-0000-0000-0000-000000000000");
}
char *strnstr(const char *in, const char *what, size_t size);
char *strnstr(const char *in, const char *what, size_t size)
{
    char *at = strstr(in, what);
    return at != NULL && (size_t)(at - in) + strlen(what) <= size ? at : NULL;
}
// Written out, so that the sanitizer sees what they touch.
size_t model_strlcpy(char *to, const char *from, size_t size);
size_t model_strlcpy(char *to, const char *from, size_t size)
{
    size_t at = 0;

    for (; from[at] != 0; at++) {
        if (at + 1 < size)
            to[at] = from[at];
    }
    if (size != 0)
        to[at < size ? at : size - 1] = 0;
    return at;
}
size_t model_strlcat(char *to, const char *from, size_t size);
size_t model_strlcat(char *to, const char *from, size_t size)
{
    const size_t used = strnlen(to, size);

    return used + model_strlcpy(to + used, from, size - used);
}
_Noreturn void model_assert(const char *function, const char *file, int line,
                            const char *what) __asm__("__assert_rtn");
_Noreturn void model_assert(const char *function, const char *file, int line, const char *what)
{
    fprintf(stderr, "%s:%d: %s: %s\n", file, line, function, what);
    abort();
}

// The two frameworks that powerd opens by itself. Of SystemConfiguration there is the store of
// settings, in memory, and no more.
static struct cf *settings;
static CFTypeRef settings_open(CFAllocatorRef a, CFStringRef name, CFStringRef file)
{
    (void)a;
    check(name, STRING);
    check(file, STRING);
    if (settings == NULL)
        settings = xpc_dictionary_create(NULL, NULL, 0);
    return other();
}
static CFTypeRef settings_get(CFTypeRef session, CFStringRef key)
{
    check(session, OTHER);
    return CFDictionaryGetValue(settings, key);
}
static Boolean settings_set(CFTypeRef session, CFStringRef key, CFTypeRef value)
{
    CFTypeRef copy;

    check(session, OTHER);
    walk(value, 0);
    // What powerd changes later in its own list does not change the store.
    copy = copy_all(value);
    CFDictionarySetValue(settings, key, copy);
    CFRelease(copy);
    return true;
}
static Boolean settings_remove(CFTypeRef session, CFStringRef key)
{
    check(session, OTHER);
    CFDictionaryRemoveValue(settings, key);
    return true;
}
static int settings_locked;
static Boolean settings_lock(CFTypeRef session, Boolean wait)
{
    (void)wait;
    check(session, OTHER);
    if (settings_locked++ != 0)
        stop("the settings are locked twice");
    return true;
}
static Boolean settings_unlock(CFTypeRef session)
{
    check(session, OTHER);
    if (settings_locked == 0)
        return false;
    settings_locked--;
    return true;
}
static Boolean settings_commit(CFTypeRef session)
{
    check(session, OTHER);
    return true;
}

static bool all_entitled;
void model_entitle(bool all)
{
    all_entitled = all;
}
static CFTypeRef entitlement(CFTypeRef task, CFStringRef name, CFTypeRef *error)
{
    (void)error;
    check(task, OTHER);
    check(name, STRING);
    return all_entitled ? CFRetain(kCFBooleanTrue) : NULL;
}
struct token {
    uint32_t value[8];
};
static CFTypeRef task_create_for(CFAllocatorRef a, struct token token)
{
    (void)a, (void)token;
    return other();
}
void *model_dlopen(const char *path, int mode);
void *model_dlopen(const char *path, int mode)
{
    (void)mode;
    (void)path;
    return &all_entitled;
}
void *model_dlsym(void *image, const char *name);
void *model_dlsym(void *image, const char *name)
{
    static const struct {
        const char *name;
        void *function;
    } there[] = {
        {"SecTaskCreateWithAuditToken", (void *)task_create_for},
        {"SecTaskCopyValueForEntitlement", (void *)entitlement},
        {"SCPreferencesCreate", (void *)settings_open},
        {"SCPreferencesGetValue", (void *)settings_get},
        {"SCPreferencesSetValue", (void *)settings_set},
        {"SCPreferencesRemoveValue", (void *)settings_remove},
        {"SCPreferencesLock", (void *)settings_lock},
        {"SCPreferencesUnlock", (void *)settings_unlock},
        {"SCPreferencesCommitChanges", (void *)settings_commit},
    };

    (void)image;
    for (size_t i = 0; i < sizeof(there) / sizeof(*there); i++) {
        if (strcmp(there[i].name, name) == 0)
            return there[i].function;
    }
    return NULL;
}

// powerd logs objects through this function, with what OS_LOG knows of "%{public}@".
void log_with_objects(void *log, uint8_t type, const char *format, ...);
void log_with_objects(void *log, uint8_t type, const char *format, ...)
{
    va_list list;

    (void)log, (void)type;
    va_start(list, format);
    read_arguments(format, list);
    va_end(list);
}

// Property lists. The bytes are not XML but a form of this test: a tag, and what it says follows.
// So every change of a byte is another list, and none is refused for its syntax alone.

static const char *const names[] = {
#include "names.h"
};
size_t model_name(const char *name)
{
    for (size_t i = 0; i < sizeof(names) / sizeof(*names); i++) {
        if (strcmp(names[i], name) == 0)
            return i;
    }
    stop("a string that has no number");
}
struct bytes {
    const uint8_t *at;
    size_t left;
};
static uint64_t take(struct bytes *from, size_t size)
{
    uint64_t value = 0;

    if (size > from->left)
        size = from->left;
    memcpy(&value, from->at, size);
    from->at += size;
    from->left -= size;
    return value;
}
enum { MOST_DEPTH = 6 };
static struct cf *object_of(struct bytes *from, int depth)
{
    struct cf *o;
    double real;
    int64_t integer;
    size_t size;

    if (from->left == 0)
        return NULL;
    switch (take(from, 1) % 12) {
    case 0:
        return (struct cf *)(uintptr_t)CFRetain(kCFBooleanFalse);
    case 1:
        return (struct cf *)(uintptr_t)CFRetain(kCFBooleanTrue);
    case 2:
        integer = (int64_t)take(from, 8);
        return (struct cf *)(uintptr_t)CFNumberCreate(NULL, kCFNumberSInt64Type, &integer);
    case 3:
        integer = (int8_t)take(from, 1);
        return (struct cf *)(uintptr_t)CFNumberCreate(NULL, kCFNumberSInt64Type, &integer);
    case 4:
        integer = (int64_t)take(from, 8);
        memcpy(&real, &integer, sizeof(real));
        return (struct cf *)(uintptr_t)CFNumberCreate(NULL, kCFNumberDoubleType, &real);
    case 5:
    case 6:
        size = take(from, 1) % (sizeof(names) / sizeof(*names));
        return bytes(STRING, names[size], (CFIndex)strlen(names[size]));
    case 7:
    case 8:
        // Characters of one byte, so that a string is always one.
        size = take(from, 1);
        size = size > from->left ? from->left : size;
        o = bytes(STRING, (const char *)from->at, (CFIndex)size);
        for (size_t i = 0; i < size; i++)
            o->bytes[i] &= 0x7f;
        from->at += size, from->left -= size;
        return o;
    case 9:
        // A date near now, or any.
        integer = (int64_t)take(from, 8);
        memcpy(&real, &integer, sizeof(real));
        if (integer >> 32 == 0)
            real = CFAbsoluteTimeGetCurrent() + (double)(int32_t)integer;
        return (struct cf *)(uintptr_t)CFDateCreate(NULL, real);
    case 10:
        o = create(ARRAY);
        break;
    default:
        o = create(DICTIONARY);
        break;
    }
    o->holds_keys = o->holds_values = true;
    for (size = take(from, 1) % 32; size > 0 && depth < MOST_DEPTH; size--) {
        struct cf *key = NULL;
        struct cf *value;

        if (o->type == DICTIONARY) {
            // A name for the most part: the top bit says that the characters follow.
            const size_t which = take(from, 1);
            if (which & 0x80)
                key = object_of(&(struct bytes){(const uint8_t[]){7, 1, (uint8_t)which}, 3}, 0);
            else
                key = bytes(STRING, names[which % (sizeof(names) / sizeof(*names))],
                            (CFIndex)strlen(names[which % (sizeof(names) / sizeof(*names))]));
        }
        value = object_of(from, depth + 1);
        if (value != NULL && key != NULL)
            CFDictionarySetValue(o, key, value);
        else if (value != NULL)
            CFArrayAppendValue(o, value);
        if (key != NULL)
            CFRelease(key);
        if (value == NULL)
            break;
        CFRelease(value);
    }
    return o;
}
const void *model_object(const uint8_t *from, size_t size)
{
    return object_of(&(struct bytes){from, size}, 0);
}
CFTypeRef CFPropertyListCreateWithData(CFAllocatorRef a, CFDataRef data, CFOptionFlags options,
                                       CFIndex *format, CFTypeRef *error);
CFTypeRef CFPropertyListCreateWithData(CFAllocatorRef a, CFDataRef data, CFOptionFlags options,
                                       CFIndex *format, CFTypeRef *error)
{
    (void)a, (void)options, (void)format;
    if (error != NULL)
        *error = NULL;
    return model_object(CFDataGetBytePtr(data), (size_t)CFDataGetLength(data));
}
CFTypeRef IOCFUnserializeWithSize(const char *from, size_t size, CFAllocatorRef a, CFOptionFlags o,
                                  CFStringRef *error);
CFTypeRef IOCFUnserializeWithSize(const char *from, size_t size, CFAllocatorRef a, CFOptionFlags o,
                                  CFStringRef *error)
{
    (void)a, (void)o;
    if (error != NULL)
        *error = NULL;
    return from != NULL ? model_object((const uint8_t *)from, size) : NULL;
}

CFTypeRef IOCFUnserialize(const char *from, CFAllocatorRef a, CFOptionFlags o, CFStringRef *error);
CFTypeRef IOCFUnserialize(const char *from, CFAllocatorRef a, CFOptionFlags o, CFStringRef *error)
{
    (void)from, (void)a, (void)o, (void)error;
    stop("bytes of a message are read without their size");
}

void model_serve(void (*function)(void *), void *context)
{
    if (service_queue == NULL)
        stop("powerd has no Mach service");
    run_on(service_queue, function, context);
    model_drain();
}

int powerd_main(int argc, char **argv);
static jmp_buf started;
_Noreturn void dispatch_main(void);
_Noreturn void dispatch_main(void)
{
    longjmp(started, 1);
}
void model_start(void)
{
    // What powerd makes once and keeps is no leak.
    __lsan_disable();
    if (setjmp(started) == 0) {
        powerd_main(0, NULL);
        stop("powerd ended at its start");
    }
    model_drain();
    __lsan_enable();
}

void __objc_personality_v0(void);
void __objc_personality_v0(void)
{
    stop("an exception");
}
