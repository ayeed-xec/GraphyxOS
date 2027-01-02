/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * SCNetworkReachability, written from the documentation in the public header
 * SystemConfiguration/SCNetworkReachability.h (ADR-1148). A target is judged against the kernel's
 * routing table and the flags of the interface its route leaves by: see reachability_core.h for
 * the decision and reachability_route.h for the messages of the routing socket.
 *
 * A scheduled target listens on a routing socket of its own. Every message there says that an
 * address, a route or an interface changed; the target is then judged again, and the client is
 * called when the flags differ from the ones it saw last.
 */

#include <CoreFoundation/CFRuntime.h>
#include <CoreFoundation/CoreFoundation.h>
#include <SystemConfiguration/SCNetworkReachability.h>

#include <arpa/inet.h>
#include <dispatch/dispatch.h>
#include <errno.h>
#include <fcntl.h>
#include <net/if.h>
#include <netdb.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdatomic.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

#include "reachability_core.h"
#include "reachability_route.h"

enum target_kind {
    TARGET_ADDRESS, /* one address, or a pair of them */
    TARGET_NAME,
};

struct __SCNetworkReachability {
    CFRuntimeBase base;

    enum target_kind kind;
    bool has_local, has_remote;
    struct sockaddr_storage local, remote;
    char *name; /* TARGET_NAME: the node name, UTF-8 */

    pthread_mutex_t lock;
    SCNetworkReachabilityCallBack callout;
    SCNetworkReachabilityContext context;

    /* Scheduling. All of it is guarded by lock. */
    dispatch_queue_t client_queue;      /* SetDispatchQueue */
    CFRunLoopSourceRef run_loop_source; /* ScheduleWithRunLoop */
    CFMutableArrayRef run_loops;        /* run loop, mode, run loop, mode, ... */
    dispatch_queue_t watch_queue;
    dispatch_source_t watch;
    bool seen_valid;
    SCNetworkReachabilityFlags seen;    /* what the client saw last */
    SCNetworkReachabilityFlags pending; /* what the run loop source will report */
};

static CFTypeID type_id = _kCFRuntimeNotATypeID;
static pthread_once_t type_once = PTHREAD_ONCE_INIT;

/*
 * The kernel answers a route request at once. A process is not held longer than this when the
 * answer does not come; the caller is then told that the flags are not known.
 */
enum { ANSWER_LIMIT_MS = 2000 };

/* --- judging ----------------------------------------------------------------------------- */

/*
 * The route to one address and its interface's flags. 0 with *route filled (found or not), -1
 * when the kernel could not be asked.
 */
static int route_look_up(const struct sockaddr *address, struct reach_route *route)
{
    static _Atomic int32_t sequences;
    uint8_t request[REACH_REQUEST_MAX];
    struct reach_answer answer;
    int32_t sequence = atomic_fetch_add(&sequences, 1) + 1;
    pid_t self = getpid();
    size_t size;
    int fd, result = -1;

    memset(route, 0, sizeof(*route));
    size = reach_request_write(request, sizeof(request), (const uint8_t *)address, address->sa_len,
                               sequence);
    if (size == 0) {
        errno = EAFNOSUPPORT;
        return -1;
    }
    fd = socket(PF_ROUTE, SOCK_RAW, AF_UNSPEC);
    if (fd == -1) {
        return -1;
    }
    (void)fcntl(fd, F_SETFD, FD_CLOEXEC);

    if (write(fd, request, size) == -1) {
        /* The kernel refuses the request itself when no route leads there. */
        if (errno == ESRCH || errno == ENETUNREACH || errno == EHOSTUNREACH) {
            result = 0;
        }
        goto done;
    }
    if (reach_answer_wait(fd, sequence, self, ANSWER_LIMIT_MS, &answer) == -1) {
        goto done;
    }
    result = 0;
    if (answer.error != 0) {
        goto done;
    }
    route->found = 1;
    route->route_flags = answer.route_flags;
    route->destination_is_local = (answer.route_flags & REACH_ROUTE_LOCAL) != 0;
    if (answer.interface_index != 0) {
        struct ifreq ask;
        int inet = socket(AF_INET, SOCK_DGRAM, 0);

        memset(&ask, 0, sizeof(ask));
        if (inet != -1) {
            if (if_indextoname(answer.interface_index, ask.ifr_name) != NULL &&
                ioctl(inet, SIOCGIFFLAGS, &ask) == 0) {
                if (ask.ifr_flags & IFF_UP) {
                    route->interface_flags |= REACH_INTERFACE_UP;
                }
                if (ask.ifr_flags & IFF_POINTOPOINT) {
                    route->interface_flags |= REACH_INTERFACE_POINT_TO_POINT;
                }
            }
            close(inet);
        }
    }

done:
    close(fd);
    return result;
}

static bool judge_address(const struct sockaddr *address, SCNetworkReachabilityFlags *flags)
{
    struct reach_route route;

    if (route_look_up(address, &route) == -1) {
        return false;
    }
    *flags = reach_flags(&route);
    return true;
}

/*
 * A name is as reachable as the first of its addresses that is reachable. A name that does not
 * resolve has no flags: the header's "cannot be reached" for a host that is not known.
 */
static bool judge_name(const char *name, SCNetworkReachabilityFlags *flags)
{
    struct addrinfo hints, *found = NULL, *each;

    memset(&hints, 0, sizeof(hints));
    hints.ai_socktype = SOCK_STREAM;
    *flags = 0;
    if (getaddrinfo(name, NULL, &hints, &found) != 0) {
        return true;
    }
    for (each = found; each != NULL; each = each->ai_next) {
        SCNetworkReachabilityFlags one;

        if (judge_address(each->ai_addr, &one) && (one & kSCNetworkReachabilityFlagsReachable)) {
            *flags = one;
            break;
        }
    }
    freeaddrinfo(found);
    return true;
}

/*
 * The header on a pair: with no remote address only the local one is of interest, and the other
 * way round. With both, the remote address is where packets go, so it is the one judged.
 */
static bool judge(SCNetworkReachabilityRef target, SCNetworkReachabilityFlags *flags)
{
    if (target->kind == TARGET_NAME) {
        return judge_name(target->name, flags);
    }
    if (target->has_remote) {
        return judge_address((const struct sockaddr *)&target->remote, flags);
    }
    return judge_address((const struct sockaddr *)&target->local, flags);
}

/* --- the type ---------------------------------------------------------------------------- */

static void target_finalize(CFTypeRef object)
{
    struct __SCNetworkReachability *target = (struct __SCNetworkReachability *)object;

    /* A scheduled target is kept alive by its watch, so nothing is scheduled here. */
    if (target->context.release != NULL && target->context.info != NULL) {
        target->context.release(target->context.info);
    }
    if (target->run_loops != NULL) {
        CFRelease(target->run_loops);
    }
    free(target->name);
    pthread_mutex_destroy(&target->lock);
}

static CFStringRef address_text(const struct sockaddr_storage *address)
{
    char host[NI_MAXHOST];

    if (getnameinfo((const struct sockaddr *)address, address->ss_len, host, sizeof(host), NULL, 0,
                    NI_NUMERICHOST) != 0) {
        return CFSTR("?");
    }
    return CFStringCreateWithCString(NULL, host, kCFStringEncodingASCII);
}

static CFStringRef target_describe(CFTypeRef object)
{
    const struct __SCNetworkReachability *target = object;
    CFAllocatorRef allocator = CFGetAllocator(object);
    CFMutableStringRef text = CFStringCreateMutable(allocator, 0);

    CFStringAppendFormat(text, NULL, CFSTR("<SCNetworkReachability %p [%p]> {"), object, allocator);
    if (target->kind == TARGET_NAME) {
        CFStringAppendFormat(text, NULL, CFSTR("name = %s"), target->name);
    }
    else {
        if (target->has_local) {
            CFStringRef address = address_text(&target->local);

            CFStringAppendFormat(text, NULL, CFSTR("local address = %@"), address);
            CFRelease(address);
        }
        if (target->has_remote) {
            CFStringRef address = address_text(&target->remote);

            CFStringAppendFormat(text, NULL, CFSTR("%saddress = %@"),
                                 target->has_local ? ", remote " : "", address);
            CFRelease(address);
        }
    }
    CFStringAppend(text, CFSTR("}"));
    return text;
}

static const CFRuntimeClass target_class = {
    .version = 0,
    .className = "SCNetworkReachability",
    .finalize = target_finalize,
    .copyDebugDesc = target_describe,
};

static void type_register(void)
{
    type_id = _CFRuntimeRegisterClass(&target_class);
}

CFTypeID SCNetworkReachabilityGetTypeID(void)
{
    pthread_once(&type_once, type_register);
    return type_id;
}

static struct __SCNetworkReachability *target_create(CFAllocatorRef allocator)
{
    struct __SCNetworkReachability *target;
    size_t extra = sizeof(*target) - sizeof(CFRuntimeBase);

    target = (struct __SCNetworkReachability *)_CFRuntimeCreateInstance(
        allocator, SCNetworkReachabilityGetTypeID(), (CFIndex)extra, NULL);
    if (target == NULL) {
        return NULL;
    }
    memset((uint8_t *)target + sizeof(CFRuntimeBase), 0, extra);
    pthread_mutex_init(&target->lock, NULL);
    return target;
}

/* Copies an address of a family this file can judge; false for any other. */
static bool address_copy(struct sockaddr_storage *to, const struct sockaddr *from)
{
    if (!(from->sa_family == AF_INET && from->sa_len == sizeof(struct sockaddr_in)) &&
        !(from->sa_family == AF_INET6 && from->sa_len == sizeof(struct sockaddr_in6))) {
        return false;
    }
    memset(to, 0, sizeof(*to));
    memcpy(to, from, from->sa_len);
    return true;
}

SCNetworkReachabilityRef
SCNetworkReachabilityCreateWithAddressPair(CFAllocatorRef allocator,
                                           const struct sockaddr *localAddress,
                                           const struct sockaddr *remoteAddress)
{
    struct __SCNetworkReachability *target;

    if (localAddress == NULL && remoteAddress == NULL) {
        return NULL;
    }
    target = target_create(allocator);
    if (target == NULL) {
        return NULL;
    }
    target->kind = TARGET_ADDRESS;
    if (localAddress != NULL) {
        target->has_local = address_copy(&target->local, localAddress);
    }
    if (remoteAddress != NULL) {
        target->has_remote = address_copy(&target->remote, remoteAddress);
    }
    if ((localAddress != NULL && !target->has_local) ||
        (remoteAddress != NULL && !target->has_remote)) {
        CFRelease(target);
        return NULL;
    }
    return target;
}

SCNetworkReachabilityRef SCNetworkReachabilityCreateWithAddress(CFAllocatorRef allocator,
                                                                const struct sockaddr *address)
{
    if (address == NULL) {
        return NULL;
    }
    return SCNetworkReachabilityCreateWithAddressPair(allocator, NULL, address);
}

SCNetworkReachabilityRef SCNetworkReachabilityCreateWithName(CFAllocatorRef allocator,
                                                             const char *nodename)
{
    struct __SCNetworkReachability *target;
    struct sockaddr_in four;
    struct sockaddr_in6 six;

    if (nodename == NULL || nodename[0] == '\0') {
        return NULL;
    }
    /* A name that is an address in text is that address. */
    memset(&four, 0, sizeof(four));
    four.sin_len = sizeof(four);
    four.sin_family = AF_INET;
    if (inet_pton(AF_INET, nodename, &four.sin_addr) == 1) {
        return SCNetworkReachabilityCreateWithAddress(allocator, (const struct sockaddr *)&four);
    }
    memset(&six, 0, sizeof(six));
    six.sin6_len = sizeof(six);
    six.sin6_family = AF_INET6;
    if (inet_pton(AF_INET6, nodename, &six.sin6_addr) == 1) {
        return SCNetworkReachabilityCreateWithAddress(allocator, (const struct sockaddr *)&six);
    }

    target = target_create(allocator);
    if (target == NULL) {
        return NULL;
    }
    target->kind = TARGET_NAME;
    target->name = strdup(nodename);
    if (target->name == NULL) {
        CFRelease(target);
        return NULL;
    }
    return target;
}

Boolean SCNetworkReachabilityGetFlags(SCNetworkReachabilityRef target,
                                      SCNetworkReachabilityFlags *flags)
{
    SCNetworkReachabilityFlags now = 0;

    if (target == NULL || flags == NULL ||
        CFGetTypeID(target) != SCNetworkReachabilityGetTypeID()) {
        return FALSE;
    }
    if (!judge(target, &now)) {
        return FALSE;
    }
    *flags = now;
    return TRUE;
}

/* --- telling the client ------------------------------------------------------------------ */

Boolean SCNetworkReachabilitySetCallback(SCNetworkReachabilityRef const_target,
                                         SCNetworkReachabilityCallBack callout,
                                         SCNetworkReachabilityContext *context)
{
    struct __SCNetworkReachability *target = (struct __SCNetworkReachability *)const_target;
    SCNetworkReachabilityContext old;

    if (target == NULL || CFGetTypeID(target) != SCNetworkReachabilityGetTypeID()) {
        return FALSE;
    }
    pthread_mutex_lock(&target->lock);
    old = target->context;
    memset(&target->context, 0, sizeof(target->context));
    target->callout = callout;
    if (callout != NULL && context != NULL) {
        target->context = *context;
        if (context->retain != NULL && context->info != NULL) {
            target->context.info = (void *)context->retain(context->info);
        }
    }
    pthread_mutex_unlock(&target->lock);
    if (old.release != NULL && old.info != NULL) {
        old.release(old.info);
    }
    return TRUE;
}

/* Calls the client with flags, on the thread or queue the client chose. */
static void client_call(struct __SCNetworkReachability *target, SCNetworkReachabilityFlags flags)
{
    SCNetworkReachabilityCallBack callout;
    void *info;
    const void *(*retain)(const void *);
    void (*release)(const void *);

    pthread_mutex_lock(&target->lock);
    callout = target->callout;
    info = target->context.info;
    retain = target->context.retain;
    release = target->context.release;
    if (callout != NULL && retain != NULL && info != NULL) {
        info = (void *)retain(info);
    }
    pthread_mutex_unlock(&target->lock);
    if (callout == NULL) {
        return;
    }
    callout(target, flags, info);
    if (retain != NULL && release != NULL && info != NULL) {
        release(info);
    }
}

static void run_loop_perform(void *info)
{
    struct __SCNetworkReachability *target = info;
    SCNetworkReachabilityFlags flags;

    pthread_mutex_lock(&target->lock);
    flags = target->pending;
    pthread_mutex_unlock(&target->lock);
    client_call(target, flags);
}

/* On the watch queue: the routing socket spoke, so judge again and report a change. */
static void watch_event(struct __SCNetworkReachability *target, int fd)
{
    uint8_t message[2048];
    SCNetworkReachabilityFlags now;
    dispatch_queue_t queue = NULL;
    bool changed;

    while (read(fd, message, sizeof(message)) > 0) {
        /* What changed does not matter: every message leads to the same question. */
    }
    if (!judge(target, &now)) {
        return;
    }
    pthread_mutex_lock(&target->lock);
    changed = target->watch != NULL && (!target->seen_valid || target->seen != now);
    if (changed) {
        bool first = !target->seen_valid;

        target->seen = now;
        target->seen_valid = true;
        /* The first judgement is what later ones are compared with; it is not a change. */
        if (first) {
            changed = false;
        }
    }
    if (changed) {
        if (target->client_queue != NULL) {
            queue = target->client_queue;
            dispatch_retain(queue);
        }
        else if (target->run_loop_source != NULL) {
            CFIndex at, count = CFArrayGetCount(target->run_loops);

            target->pending = now;
            CFRunLoopSourceSignal(target->run_loop_source);
            for (at = 0; at < count; at += 2) {
                CFRunLoopWakeUp((CFRunLoopRef)CFArrayGetValueAtIndex(target->run_loops, at));
            }
        }
    }
    pthread_mutex_unlock(&target->lock);
    if (queue != NULL) {
        CFRetain(target);
        dispatch_async(queue, ^{
          client_call(target, now);
          CFRelease(target);
        });
        dispatch_release(queue);
    }
}

/* With lock held. The watch keeps the target alive until it is cancelled. */
static bool watch_start(struct __SCNetworkReachability *target)
{
    int fd;

    if (target->watch != NULL) {
        return true;
    }
    fd = socket(PF_ROUTE, SOCK_RAW, AF_UNSPEC);
    if (fd == -1) {
        return false;
    }
    (void)fcntl(fd, F_SETFD, FD_CLOEXEC);
    (void)fcntl(fd, F_SETFL, O_NONBLOCK);
    target->watch_queue =
        dispatch_queue_create("SCNetworkReachability.watch", DISPATCH_QUEUE_SERIAL);
    target->watch =
        dispatch_source_create(DISPATCH_SOURCE_TYPE_READ, (uintptr_t)fd, 0, target->watch_queue);
    if (target->watch == NULL) {
        dispatch_release(target->watch_queue);
        target->watch_queue = NULL;
        close(fd);
        return false;
    }
    CFRetain(target);
    dispatch_source_set_event_handler(target->watch, ^{
      watch_event(target, fd);
    });
    dispatch_source_set_cancel_handler(target->watch, ^{
      close(fd);
      CFRelease(target);
    });
    target->seen_valid = false;
    dispatch_resume(target->watch);
    /* The flags at this moment, to compare later ones with. */
    dispatch_async(target->watch_queue, ^{
      watch_event(target, fd);
    });
    return true;
}

/* With lock held. */
static void watch_stop(struct __SCNetworkReachability *target)
{
    if (target->watch == NULL) {
        return;
    }
    dispatch_source_cancel(target->watch);
    dispatch_release(target->watch);
    dispatch_release(target->watch_queue);
    target->watch = NULL;
    target->watch_queue = NULL;
    target->seen_valid = false;
}

Boolean SCNetworkReachabilitySetDispatchQueue(SCNetworkReachabilityRef const_target,
                                              dispatch_queue_t queue)
{
    struct __SCNetworkReachability *target = (struct __SCNetworkReachability *)const_target;
    Boolean done = FALSE;

    if (target == NULL || CFGetTypeID(target) != SCNetworkReachabilityGetTypeID()) {
        return FALSE;
    }
    pthread_mutex_lock(&target->lock);
    if (target->run_loop_source != NULL) {
        /* A target reports on run loops or on a queue, not on both. */
    }
    else if (queue == NULL) {
        if (target->client_queue != NULL) {
            dispatch_release(target->client_queue);
            target->client_queue = NULL;
            watch_stop(target);
            done = TRUE;
        }
    }
    else if (target->client_queue == NULL) {
        dispatch_retain(queue);
        target->client_queue = queue;
        if (watch_start(target)) {
            done = TRUE;
        }
        else {
            dispatch_release(queue);
            target->client_queue = NULL;
        }
    }
    pthread_mutex_unlock(&target->lock);
    return done;
}

Boolean SCNetworkReachabilityScheduleWithRunLoop(SCNetworkReachabilityRef const_target,
                                                 CFRunLoopRef runLoop, CFStringRef runLoopMode)
{
    struct __SCNetworkReachability *target = (struct __SCNetworkReachability *)const_target;
    Boolean done = FALSE;

    if (target == NULL || runLoop == NULL || runLoopMode == NULL ||
        CFGetTypeID(target) != SCNetworkReachabilityGetTypeID()) {
        return FALSE;
    }
    pthread_mutex_lock(&target->lock);
    if (target->client_queue != NULL) {
        goto out;
    }
    if (target->run_loop_source == NULL) {
        /* The source keeps the target for as long as the source itself lives. */
        CFRunLoopSourceContext source = {.version = 0,
                                         .info = target,
                                         .retain = CFRetain,
                                         .release = CFRelease,
                                         .perform = run_loop_perform};

        target->run_loop_source = CFRunLoopSourceCreate(CFGetAllocator(target), 0, &source);
        if (target->run_loop_source == NULL) {
            goto out;
        }
        if (target->run_loops == NULL) {
            target->run_loops =
                CFArrayCreateMutable(CFGetAllocator(target), 0, &kCFTypeArrayCallBacks);
        }
        if (target->run_loops == NULL || !watch_start(target)) {
            CFRelease(target->run_loop_source);
            target->run_loop_source = NULL;
            goto out;
        }
    }
    CFArrayAppendValue(target->run_loops, runLoop);
    CFArrayAppendValue(target->run_loops, runLoopMode);
    CFRunLoopAddSource(runLoop, target->run_loop_source, runLoopMode);
    done = TRUE;
out:
    pthread_mutex_unlock(&target->lock);
    return done;
}

Boolean SCNetworkReachabilityUnscheduleFromRunLoop(SCNetworkReachabilityRef const_target,
                                                   CFRunLoopRef runLoop, CFStringRef runLoopMode)
{
    struct __SCNetworkReachability *target = (struct __SCNetworkReachability *)const_target;
    Boolean done = FALSE;
    CFIndex at, count;

    if (target == NULL || runLoop == NULL || runLoopMode == NULL ||
        CFGetTypeID(target) != SCNetworkReachabilityGetTypeID()) {
        return FALSE;
    }
    pthread_mutex_lock(&target->lock);
    count = target->run_loop_source != NULL ? CFArrayGetCount(target->run_loops) : 0;
    for (at = 0; at < count; at += 2) {
        if (CFEqual(CFArrayGetValueAtIndex(target->run_loops, at), runLoop) &&
            CFEqual(CFArrayGetValueAtIndex(target->run_loops, at + 1), runLoopMode)) {
            CFRunLoopRemoveSource(runLoop, target->run_loop_source, runLoopMode);
            CFArrayRemoveValueAtIndex(target->run_loops, at + 1);
            CFArrayRemoveValueAtIndex(target->run_loops, at);
            done = TRUE;
            break;
        }
    }
    if (done && CFArrayGetCount(target->run_loops) == 0) {
        CFRunLoopSourceInvalidate(target->run_loop_source);
        CFRelease(target->run_loop_source);
        target->run_loop_source = NULL;
        watch_stop(target);
    }
    pthread_mutex_unlock(&target->lock);
    return done;
}
