/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * NSNotification, NSNotificationCenter and NSNotificationQueue as a program uses them, on this
 * system's own CoreFoundation run loop and runtime. Expected values that are "measured" are
 * lines of the probe foundation/notifications (Tests/probes/results, macOS 26.3); the others
 * are documented, or rules of this project (who owns what, and when it is released).
 */

#include "foundation.h"

#include <pthread.h>
#include <sys/time.h>

/* Several cases pass nil where the headers say nonnull, to see what happens. */
#pragma clang diagnostic ignored "-Wnonnull"

static NSMutableString *heard;

static void note(NSString *text)
{
    [heard appendString:text];
    [heard appendString:@" "];
}

/* What was noted since the last call, separated by spaces. */
static NSString *taken(void)
{
    NSUInteger const length = [heard length];
    NSString *const result =
        (length == 0) ? @"" : [heard substringWithRange:NSMakeRange(0, length - 1)];

    [heard setString:@""];
    return result;
}

static int hearers_alive;

@interface Hearer : NSObject {
  @public
    NSString *_label;
    void (^_action)(NSNotification *);
    int _count;
}
@end

@implementation Hearer

- (instancetype)init
{
    self = [super init];
    __atomic_fetch_add(&hearers_alive, 1, __ATOMIC_RELAXED);
    return self;
}

- (void)dealloc
{
    __atomic_fetch_sub(&hearers_alive, 1, __ATOMIC_RELAXED);
    [_label release];
    [_action release];
    [super dealloc];
}

- (void)got:(NSNotification *)notification
{
    note(_label);
    if (_action != nil)
        _action(notification);
}

- (void)gotNothing
{
    note(_label);
}

- (void)count:(NSNotification *)notification
{
    (void)notification;
    _count++;
}

- (void)a:(NSNotification *)notification
{
    (void)notification;
    note(@"a");
}

- (void)b:(NSNotification *)notification
{
    (void)notification;
    note(@"b");
}

- (void)c:(NSNotification *)notification
{
    (void)notification;
    note(@"c");
}

- (void)d:(NSNotification *)notification
{
    (void)notification;
    note(@"d");
}

- (void)e:(NSNotification *)notification
{
    (void)notification;
    note(@"e");
}

- (void)f:(NSNotification *)notification
{
    (void)notification;
    note(@"f");
}

@end

/* A hearer the caller owns. */
static Hearer *hearer(NSString *label, void (^action)(NSNotification *))
{
    Hearer *const one = [[Hearer alloc] init];

    one->_label = [label copy];
    one->_action = [action copy];
    return one;
}

static Hearer *listen(NSNotificationCenter *center, NSString *label, NSString *name, id object)
{
    Hearer *const one = hearer(label, nil);

    [center addObserver:one selector:@selector(got:) name:name object:object];
    return one;
}

static BOOL raises_named(NSString *name, void (^body)(void))
{
    @try {
        body();
    }
    @catch (NSException *exception) {
        return [[exception name] isEqualToString:name];
    }
    return NO;
}

/* ---- waiting for another thread, with a limit ---- */

struct gate {
    pthread_mutex_t lock;
    pthread_cond_t changed;
    BOOL open;
};

#define GATE_CLOSED                                                                                \
    {                                                                                              \
        PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, NO                                    \
    }

static void gate_open(struct gate *gate)
{
    pthread_mutex_lock(&gate->lock);
    gate->open = YES;
    pthread_cond_broadcast(&gate->changed);
    pthread_mutex_unlock(&gate->lock);
}

static BOOL gate_wait(struct gate *gate, int milliseconds)
{
    struct timeval now;
    struct timespec until;
    BOOL open;

    gettimeofday(&now, NULL);
    until.tv_sec = now.tv_sec + milliseconds / 1000;
    until.tv_nsec = (now.tv_usec + (milliseconds % 1000) * 1000L) * 1000L;
    if (until.tv_nsec >= 1000000000L) {
        until.tv_sec++;
        until.tv_nsec -= 1000000000L;
    }
    pthread_mutex_lock(&gate->lock);
    while (!gate->open)
        if (pthread_cond_timedwait(&gate->changed, &gate->lock, &until) != 0)
            break;
    open = gate->open;
    pthread_mutex_unlock(&gate->lock);
    return open;
}

/* Runs the block on a thread of its own, with a pool. The thread has its own copy of the
   block, and gives it up, with what it captured, before it ends. */
static void *thread_body(void *block)
{
    NSAutoreleasePool *const pool = [[NSAutoreleasePool alloc] init];

    ((void (^)(void))block)();
    [(id)block release];
    [pool drain];
    return NULL;
}

static pthread_t start_thread(void (^block)(void))
{
    pthread_t thread;

    CHECK(pthread_create(&thread, NULL, thread_body, [block copy]) == 0);
    return thread;
}

static void on_thread(void (^block)(void))
{
    CHECK(pthread_join(start_thread(block), NULL) == 0);
}

/* ---- NSNotification ---- */

static void notification_object(void)
{
    NSMutableString *const name = [NSMutableString stringWithString:@"N"];
    NSDictionary *const info = [NSDictionary dictionaryWithObject:@"v" forKey:@"k"];
    Hearer *const object = hearer(@"o", nil);
    int const before = hearers_alive;
    NSNotification *one = [[NSNotification alloc] initWithName:name object:object userInfo:info];

    /* Measured, R66: the class, that the name is copied and that object and userInfo are kept. */
    CHECK(strcmp(object_getClassName(one), "NSConcreteNotification") == 0);
    [name appendString:@"x"];
    CHECK([[one name] isEqualToString:@"N"]);
    CHECK([one object] == object);
    CHECK([one userInfo] == info);
    CHECK([one copy] == one);
    [one release];
    [object release];
    CHECK(hearers_alive == before);
    [one release];
    CHECK(hearers_alive == before - 1);

    NSNotification *const plain = [NSNotification notificationWithName:@"N" object:nil];
    NSNotification *const same = [NSNotification notificationWithName:@"N" object:nil];

    CHECK([plain userInfo] == nil && [plain object] == nil);
    CHECK([plain isEqual:same] && [plain hash] == [same hash]);
    CHECK([plain hash] == [@"N" hash]);
    CHECK(![plain isEqual:[NSNotification notificationWithName:@"M" object:nil]]);
    CHECK(![plain isEqual:[NSNotification notificationWithName:@"N" object:@"o"]]);
    CHECK(![plain isEqual:@"N"]);
    /* Measured, R66: notification/equality. An equal object at another address, another
       userInfo, and an empty userInfo against none all make two notifications differ. */
    NSDictionary *const a1 = [NSDictionary dictionaryWithObject:@"1" forKey:@"a"];
    NSNotification *const full = [NSNotification notificationWithName:@"N" object:@"o" userInfo:a1];

    CHECK([full
        isEqual:[NSNotification notificationWithName:@"N"
                                              object:@"o"
                                            userInfo:[NSDictionary dictionaryWithObject:@"1"
                                                                                 forKey:@"a"]]]);
    CHECK(
        ![full isEqual:[NSNotification notificationWithName:@"N"
                                                     object:[NSMutableString stringWithString:@"o"]
                                                   userInfo:a1]]);
    CHECK(![full
        isEqual:[NSNotification notificationWithName:@"N"
                                              object:@"o"
                                            userInfo:[NSDictionary dictionaryWithObject:@"2"
                                                                                 forKey:@"a"]]]);
    CHECK(![full isEqual:[NSNotification notificationWithName:@"N" object:@"o"]]);
    CHECK(![[NSNotification notificationWithName:@"N" object:nil
                                        userInfo:[NSDictionary dictionary]] isEqual:plain]);
    CHECK(![full isEqual:nil]);
    /* Measured, R66: notification/hash. Only the name counts. */
    CHECK([full hash] == [plain hash]);
    /* Measured, R66: notification/description-name-only and debugDescription. */
    CHECK([[plain description] hasPrefix:@"NSConcreteNotification 0x"]);
    CHECK([[plain description] hasSuffix:@" {name = N}"]);
    CHECK([[[NSNotification notificationWithName:@"N" object:@"o"] debugDescription]
        hasSuffix:@" {name = N; object = o}"]);
    /* Measured, R66. */
    CHECK([[[NSNotification notificationWithName:@"N" object:@"o"] description]
        hasSuffix:@"{name = N; object = o}"]);
    CHECK([NSNotification notificationWithName:(NSString *)nil object:nil] == nil);
    CHECK(raises_named(NSGenericException, ^{
      (void)[[NSNotification alloc] init];
    }));
}

/* ---- NSNotificationCenter ---- */

static void center_order(void)
{
    NSNotificationCenter *center = [[NSNotificationCenter alloc] init];
    Hearer *kept[13];
    int count = 0;
    id const object = @"obj";

    CHECK([NSNotificationCenter defaultCenter] == [NSNotificationCenter defaultCenter]);
    CHECK(center != [NSNotificationCenter defaultCenter]);
    /* Measured, R66: center/description-empty and center/debugDescription-one. */
    CHECK([[center description] hasPrefix:@"<CFNotificationCenter 0x"]);
    CHECK([[center description] hasSuffix:@"]>"]);
    NSString *const debug = [NSString stringWithFormat:@"<NSNotificationCenter:%p>\n", center];

    CHECK([[center debugDescription] isEqualToString:debug]);
    for (int i = 1; i <= 5; i++)
        kept[count++] = listen(center, [NSString stringWithFormat:@"%d", i], @"N", nil);
    [center postNotificationName:@"N" object:nil];
    /* Measured, R66: order/same-key. */
    CHECK([taken() isEqualToString:@"1 2 3 4 5"]);
    [center release];

    /* Registration order also across the four places a registration can be in (measured, R66:
       order/mixed-rotated-0). */
    center = [[NSNotificationCenter alloc] init];
    for (int round = 0; round < 2; round++) {
        kept[count++] = listen(center, [NSString stringWithFormat:@"both%d", round], @"N", object);
        kept[count++] = listen(center, [NSString stringWithFormat:@"name%d", round], @"N", nil);
        kept[count++] = listen(center, [NSString stringWithFormat:@"object%d", round], nil, object);
        kept[count++] = listen(center, [NSString stringWithFormat:@"any%d", round], nil, nil);
    }
    [center postNotificationName:@"N" object:object];
    CHECK([taken() isEqualToString:@"both0 name0 object0 any0 both1 name1 object1 any1"]);
    /* Measured, R66: match/nil-posted-object and match/other-object. */
    [center postNotificationName:@"N" object:nil];
    CHECK([taken() isEqualToString:@"name0 any0 name1 any1"]);
    [center postNotificationName:@"N" object:@"other"];
    CHECK([taken() isEqualToString:@"name0 any0 name1 any1"]);
    [center postNotificationName:@"M" object:object];
    CHECK([taken() isEqualToString:@"object0 any0 object1 any1"]);
    /* An object is the same object, a name is an equal string (measured, R66: section match). */
    [center postNotificationName:@"N" object:[NSMutableString stringWithString:@"obj"]];
    CHECK([taken() isEqualToString:@"name0 any0 name1 any1"]);
    [center postNotificationName:[NSMutableString stringWithString:@"N"] object:object];
    CHECK([taken() isEqualToString:@"both0 name0 object0 any0 both1 name1 object1 any1"]);
    [center postNotificationName:@"n" object:nil];
    CHECK([taken() isEqualToString:@"any0 any1"]);
    /* Measured, R66: wrong/post-nil-name and wrong/post-nil. */
    [center postNotificationName:(NSString *)nil object:nil];
    CHECK([taken() isEqualToString:@""]);
    CHECK(raises_named(NSInvalidArgumentException, ^{
      [center postNotification:(NSNotification *)nil];
    }));
    [center release];
    for (int i = 0; i < count; i++)
        [kept[i] release];

    /* Measured, R66: order/after-removal-and-readd, match/added-twice, wrong/ cases. */
    center = [[NSNotificationCenter alloc] init];
    Hearer *const one = listen(center, @"1", @"N", nil);
    Hearer *const two = listen(center, @"2", @"N", nil);
    Hearer *const three = listen(center, @"3", @"N", nil);

    [center removeObserver:two];
    Hearer *const four = listen(center, @"4", @"N", nil);

    [center addObserver:two selector:@selector(got:) name:@"N" object:nil];
    [center removeObserver:one];
    [center addObserver:one selector:@selector(got:) name:@"N" object:nil];
    [center postNotificationName:@"N" object:nil];
    CHECK([taken() isEqualToString:@"3 4 2 1"]);
    [center addObserver:one selector:@selector(got:) name:@"N" object:nil];
    [center postNotificationName:@"N" object:nil];
    CHECK([taken() isEqualToString:@"3 4 2 1 1"]);
    [center removeObserver:one name:@"N" object:nil];
    [center removeObserver:nil];
    [center removeObserver:@"stranger"];
    [center addObserver:nil selector:@selector(got:) name:@"N" object:nil];
    [center addObserver:three selector:(SEL)NULL name:@"N" object:nil];
    [center addObserver:three selector:@selector(gotNothing) name:@"N" object:nil];
    [center postNotificationName:@"N" object:nil];
    CHECK([taken() isEqualToString:@"3 4 2 3"]);
    [center release];
    [one release];
    [two release];
    [three release];
    [four release];
}

/* Who of a..f still hears: a=(N,x) b=(N,y) c=(N,any) d=(M,x) e=(any,x) f=(any,any). */
static NSString *left_after(void (^removal)(NSNotificationCenter *center, Hearer *observer))
{
    NSNotificationCenter *const center = [[NSNotificationCenter alloc] init];
    Hearer *const observer = hearer(@"", nil);
    Hearer *const other = hearer(@"", nil);
    NSMutableString *const left = [NSMutableString string];
    id const x = @"x", y = @"y";

    [center addObserver:observer selector:@selector(a:) name:@"N" object:x];
    [center addObserver:observer selector:@selector(b:) name:@"N" object:y];
    [center addObserver:observer selector:@selector(c:) name:@"N" object:nil];
    [center addObserver:observer selector:@selector(d:) name:@"M" object:x];
    [center addObserver:observer selector:@selector(e:) name:nil object:x];
    [center addObserver:observer selector:@selector(f:) name:nil object:nil];
    [center addObserver:other selector:@selector(count:) name:@"N" object:x];
    removal(center, observer);
    (void)taken();
    [center postNotificationName:@"N" object:x];
    [center postNotificationName:@"N" object:y];
    [center postNotificationName:@"M" object:x];
    [center postNotificationName:@"Z" object:@"z"];
    NSString *const all = taken();

    for (NSString *letter in [NSArray arrayWithObjects:@"a", @"b", @"c", @"d", @"e", @"f", nil])
        if ([all rangeOfString:letter].location != NSNotFound)
            [left appendString:letter];
    /* Another observer's registration is never touched. */
    CHECK(other->_count == 1);
    [center release];
    [observer release];
    [other release];
    return left;
}

static void center_removal(void)
{
    CHECK([left_after(^(NSNotificationCenter *center, Hearer *observer) {
      (void)center;
      (void)observer;
    }) isEqualToString:@"abcdef"]);
    /* Measured, section remove: a nil name or object is "whatever it is". */
    CHECK([left_after(^(NSNotificationCenter *center, Hearer *observer) {
      [center removeObserver:observer];
    }) isEqualToString:@""]);
    CHECK([left_after(^(NSNotificationCenter *center, Hearer *observer) {
      [center removeObserver:observer name:nil object:nil];
    }) isEqualToString:@""]);
    CHECK([left_after(^(NSNotificationCenter *center, Hearer *observer) {
      [center removeObserver:observer name:@"N" object:nil];
    }) isEqualToString:@"def"]);
    CHECK([left_after(^(NSNotificationCenter *center, Hearer *observer) {
      [center removeObserver:observer name:nil object:@"x"];
    }) isEqualToString:@"bcf"]);
    CHECK([left_after(^(NSNotificationCenter *center, Hearer *observer) {
      [center removeObserver:observer name:@"N" object:@"x"];
    }) isEqualToString:@"bcdef"]);
    CHECK([left_after(^(NSNotificationCenter *center, Hearer *observer) {
      [center removeObserver:observer name:[NSMutableString stringWithString:@"N"] object:@"y"];
    }) isEqualToString:@"acdef"]);
    CHECK([left_after(^(NSNotificationCenter *center, Hearer *observer) {
      [center removeObserver:observer name:@"N" object:@"other"];
      [center removeObserver:observer name:@"Unknown" object:nil];
      [center removeObserver:nil name:@"N" object:@"x"];
    }) isEqualToString:@"abcdef"]);
}

static void center_during_post(void)
{
    NSNotificationCenter *center = [[NSNotificationCenter alloc] init];
    __block Hearer *later = nil;
    __block int times = 0;
    Hearer *one = hearer(@"one", ^(NSNotification *notification) {
      (void)notification;
      [center removeObserver:later];
    });

    /* Measured, R66: remove/later-observer-during-post. */
    [center addObserver:one selector:@selector(got:) name:@"N" object:nil];
    Hearer *two = listen(center, @"two", @"N", nil);
    Hearer *three = listen(center, @"three", @"N", nil);

    later = two;
    [center postNotificationName:@"N" object:nil];
    CHECK([taken() isEqualToString:@"one three"]);
    [center release];
    [one release];
    [two release];
    [three release];

    /* Measured, R66: remove/self-during-post. */
    center = [[NSNotificationCenter alloc] init];
    one = hearer(@"one", ^(NSNotification *notification) {
      (void)notification;
      [center removeObserver:later];
    });
    later = one;
    [center addObserver:one selector:@selector(got:) name:@"N" object:nil];
    two = listen(center, @"two", @"N", nil);
    [center postNotificationName:@"N" object:nil];
    note(@"again");
    [center postNotificationName:@"N" object:nil];
    CHECK([taken() isEqualToString:@"one two again two"]);
    [center release];
    [one release];
    [two release];

    /* Measured, R66: remove/later-token-during-post and wrong/block-raises. */
    center = [[NSNotificationCenter alloc] init];
    __block id later_token = nil;

    one = hearer(@"one", ^(NSNotification *notification) {
      (void)notification;
      [center removeObserver:later_token];
    });
    [center addObserver:one selector:@selector(got:) name:@"N" object:nil];
    later_token = [center addObserverForName:@"N"
                                      object:nil
                                       queue:nil
                                  usingBlock:^(NSNotification *notification) {
                                    (void)notification;
                                    note(@"block");
                                  }];
    [center postNotificationName:@"N" object:nil];
    CHECK([taken() isEqualToString:@"one"]);
    [center removeObserver:one];
    later_token = [center addObserverForName:@"N"
                                      object:nil
                                       queue:nil
                                  usingBlock:^(NSNotification *notification) {
                                    (void)notification;
                                    [NSException raise:@"Planned" format:@"by a block"];
                                  }];
    two = listen(center, @"two", @"N", nil);
    CHECK(raises_named(@"Planned", ^{
      [center postNotificationName:@"N" object:nil];
    }));
    CHECK([taken() isEqualToString:@""]);
    [center removeObserver:later_token];
    [center release];
    [one release];
    [two release];

    /* Measured, R66: add/during-post. */
    center = [[NSNotificationCenter alloc] init];
    Hearer *const late = hearer(@"late", nil);

    one = hearer(@"one", ^(NSNotification *notification) {
      (void)notification;
      if (times++ == 0)
          [center addObserver:late selector:@selector(got:) name:@"N" object:nil];
    });
    [center addObserver:one selector:@selector(got:) name:@"N" object:nil];
    two = listen(center, @"two", @"N", nil);
    [center postNotificationName:@"N" object:nil];
    note(@"again");
    [center postNotificationName:@"N" object:nil];
    CHECK([taken() isEqualToString:@"one two again one two late"]);
    [center release];
    [one release];
    [two release];
    [late release];

    /* Measured, R66: nested/post-in-post. */
    center = [[NSNotificationCenter alloc] init];
    times = 0;
    one = hearer(@"one", ^(NSNotification *notification) {
      (void)notification;
      if (times++ == 0) {
          note(@"[");
          [center postNotificationName:@"N" object:nil];
          note(@"]");
      }
    });
    [center addObserver:one selector:@selector(got:) name:@"N" object:nil];
    two = listen(center, @"two", @"N", nil);
    [center postNotificationName:@"N" object:nil];
    CHECK([taken() isEqualToString:@"one [ one two ] two"]);
    [center release];
    [one release];
    [two release];

    /* Measured, R66: wrong/observer-raises. The exception leaves the post, the observers behind the
       one that raised are not called, and the center works afterwards, from any thread. */
    center = [[NSNotificationCenter alloc] init];
    times = 0;
    one = hearer(@"one", ^(NSNotification *notification) {
      (void)notification;
      if (times++ == 0)
          [NSException raise:@"Planned" format:@"by one"];
    });
    [center addObserver:one selector:@selector(got:) name:@"N" object:nil];
    two = listen(center, @"two", @"N", nil);
    CHECK(raises_named(@"Planned", ^{
      [center postNotificationName:@"N" object:nil];
    }));
    CHECK([taken() isEqualToString:@"one"]);
    on_thread(^{
      Hearer *const extra = hearer(@"extra", nil);

      [center addObserver:extra selector:@selector(got:) name:@"N" object:nil];
      [center postNotificationName:@"N" object:nil];
      [center removeObserver:extra];
      [extra release];
    });
    CHECK([taken() isEqualToString:@"one two extra"]);
    [center release];
    [one release];
    [two release];
}

/* An observer whose class does its own reference counting and refuses weak references. */
@interface Unweak : Hearer
@end

@implementation Unweak

- (instancetype)retain
{
    return [super retain];
}

- (oneway void)release
{
    [super release];
}

- (BOOL)allowsWeakReference
{
    return NO;
}

- (BOOL)retainWeakReference
{
    return NO;
}

@end

static NSNotificationCenter *lifetime_center;

/* Takes itself out of the center in -dealloc, and once more puts itself in there. */
@interface SelfRemover : Hearer
@end

@implementation SelfRemover

- (void)dealloc
{
    [lifetime_center addObserver:self selector:@selector(got:) name:@"InDealloc" object:nil];
    [lifetime_center removeObserver:self];
    [super dealloc];
}

@end

static void center_lifetime(void)
{
    NSNotificationCenter *const center = [[NSNotificationCenter alloc] init];
    int const before = hearers_alive;
    __block Hearer *two = nil;
    __block int during = -1;

    lifetime_center = center;
    /* An observer is not retained, and a deallocated one is passed over (measured, R66:
       lifetime/observer-not-retained, lifetime/freed-observer-post). */
    Hearer *one = listen(center, @"one", @"N", nil);

    two = listen(center, @"two", @"N", nil);
    [center postNotificationName:@"N" object:nil];
    CHECK([taken() isEqualToString:@"one two"]);
    /* The post above left no reference behind, with or without a pool. */
    [one release];
    CHECK(hearers_alive == before + 1);
    [center postNotificationName:@"N" object:nil];
    CHECK([taken() isEqualToString:@"two"]);
    [center removeObserver:two];
    [two release];
    CHECK(hearers_alive == before);

    /* The observers of a post are held from its start to its end: one that loses its last
       other reference during the post is still alive and still called (measured, R66:
       lifetime/later-observer-freed-during-post "one alive=2 two"), and is gone when the post
       returns, not when a pool drains (measured, R66: lifetime/observer-retained-during-call). */
    one = hearer(@"one", ^(NSNotification *notification) {
      (void)notification;
      [two release];
      during = hearers_alive - before;
    });
    [center addObserver:one selector:@selector(got:) name:@"N" object:nil];
    two = listen(center, @"two", @"N", nil);
    [center postNotificationName:@"N" object:nil];
    CHECK(during == 2);
    CHECK(hearers_alive == before + 1);
    CHECK([taken() isEqualToString:@"one two"]);
    [center removeObserver:one];
    [one release];
    CHECK(hearers_alive == before);

    /* Removing an observer on a thread leaves no reference to any other observer in that
       thread's pool. */
    one = listen(center, @"one", @"N", nil);
    two = listen(center, @"two", @"N", nil);
    __block struct gate removed = GATE_CLOSED, finish = GATE_CLOSED;
    pthread_t const remover = start_thread(^{
      [center removeObserver:one];
      gate_open(&removed);
      (void)gate_wait(&finish, 10000);
    });

    CHECK(gate_wait(&removed, 10000));
    [two release];
    CHECK(hearers_alive == before + 1);
    gate_open(&finish);
    CHECK(pthread_join(remover, NULL) == 0);
    [one release];
    CHECK(hearers_alive == before);

    /* -removeObserver: from the observer's own -dealloc works, and so does registering there:
       the observer is known by its address where no weak reference can be made. */
    for (int i = 0; i < 10000; i++) {
        SelfRemover *const each = [[SelfRemover alloc] init];

        [center addObserver:each selector:@selector(got:) name:@"Rare" object:each];
        [each release];
    }
    CHECK(hearers_alive == before);
    [center postNotificationName:@"InDealloc" object:nil];
    [center postNotificationName:@"Rare" object:nil];
    CHECK([taken() isEqualToString:@""]);

    /* Observers that go without being removed: their registrations are dropped when the table
       is swept, while the live one among them keeps hearing. */
    one = listen(center, @"live", @"Swept", nil);
    for (int i = 0; i < 1000; i++) {
        Hearer *const each = hearer(@"dead", nil);

        [center addObserver:each
                   selector:@selector(got:)
                       name:(i % 2) ? @"Swept" : @"Never"
                     object:each];
        [each release];
    }
    [center postNotificationName:@"Swept" object:nil];
    CHECK([taken() isEqualToString:@"live"]);
    [center removeObserver:one];
    [one release];

    /* An observer that cannot be referenced weakly is kept as a plain pointer and is called
       (release notes of OS X 10.11). */
    Unweak *const unweak = [[Unweak alloc] init];

    unweak->_label = @"unweak";
    [center addObserver:unweak selector:@selector(got:) name:@"N" object:nil];
    [center postNotificationName:@"N" object:nil];
    CHECK([taken() isEqualToString:@"unweak"]);
    [center removeObserver:unweak];
    [center postNotificationName:@"N" object:nil];
    CHECK([taken() isEqualToString:@""]);
    [unweak release];

    /* A class and a proxy's target as observers (measured, R66: wrong/class-as-observer). */
    [center addObserver:[Hearer class] selector:@selector(heardByClass:) name:@"N" object:nil];
    [center postNotificationName:@"N" object:nil];
    CHECK([taken() isEqualToString:@"class"]);
    [center removeObserver:[Hearer class]];
    CHECK(hearers_alive == before);
    lifetime_center = nil;
    [center release];
}

@interface Hearer (ClassObserver)
+ (void)heardByClass:(NSNotification *)notification;
@end

@implementation Hearer (ClassObserver)
+ (void)heardByClass:(NSNotification *)notification
{
    (void)notification;
    note(@"class");
}
@end

static int centers_deallocated;

@interface CountedCenter : NSNotificationCenter
@end

@implementation CountedCenter
- (void)dealloc
{
    centers_deallocated++;
    [super dealloc];
}
@end

static struct gate in_dealloc = GATE_CLOSED, added_meanwhile = GATE_CLOSED;
static BOOL center_free_in_dealloc;

/* Its -dealloc waits for another thread to use the center. */
@interface Prober : NSObject
@end

@implementation Prober
- (void)dealloc
{
    gate_open(&in_dealloc);
    center_free_in_dealloc = gate_wait(&added_meanwhile, 3000);
    [super dealloc];
}
@end

static void center_blocks(void)
{
    CountedCenter *center = [[CountedCenter alloc] init];
    int const before = hearers_alive;
    int const centers = centers_deallocated;
    Hearer *captured = hearer(@"captured", nil);
    Hearer *const one = listen(center, @"1", @"N", nil);
    NSAutoreleasePool *pool = [[NSAutoreleasePool alloc] init];
    id token =
        [center addObserverForName:@"N"
                            object:nil
                             queue:nil
                        usingBlock:^(NSNotification *notification) {
                          note([NSString stringWithFormat:@"block-%@-%@", [notification name],
                                                          captured -> _label]);
                        }];
    Hearer *const three = listen(center, @"3", @"N", nil);

    [captured release];
    /* Measured, R66: order/blocks-and-selectors, with the class of the token. */
    CHECK(strcmp(object_getClassName(token), "__NSObserver") == 0);
    CHECK([token conformsToProtocol:@protocol(NSObject)]);
    CHECK([token isKindOfClass:[NSObject class]]);
    [center postNotificationName:@"N" object:nil];
    CHECK([taken() isEqualToString:@"1 block-N-captured 3"]);
    /* The center keeps the block without the caller keeping the token (measured, R66:
       lifetime/token-dropped). */
    [token retain];
    [pool drain];
    CHECK(hearers_alive == before + 3);
    /* A token is removed whole even with a name it was never registered for, and the block
       and what it captured go at once though the token is still held (measured, R66:
       lifetime/token-removed-by-name, lifetime/token-removed-still-held). */
    [center removeObserver:token name:@"M" object:nil];
    CHECK(hearers_alive == before + 2);
    [center postNotificationName:@"N" object:nil];
    CHECK([taken() isEqualToString:@"1 3"]);
    [center removeObserver:token name:@"N" object:nil];
    [center postNotificationName:@"N" object:nil];
    CHECK([taken() isEqualToString:@"1 3"]);
    [center removeObserver:token];
    [token release];

    /* A block may remove its own registration while it runs. */
    __block id own = nil;

    own = [[center addObserverForName:nil
                               object:@"sender"
                                queue:nil
                           usingBlock:^(NSNotification *notification) {
                             note([notification name]);
                             [center removeObserver:own];
                           }] retain];
    [center postNotificationName:@"X" object:@"sender"];
    [center postNotificationName:@"Y" object:@"sender"];
    CHECK([taken() isEqualToString:@"X"]);
    [own release];

    /* Measured, R66: wrong/nil-block. */
    CHECK(raises_named(NSInvalidArgumentException, ^{
      (void)[center addObserverForName:@"N"
                                object:nil
                                 queue:nil
                            usingBlock:(void (^)(NSNotification *))nil];
    }));
    /* There is no NSOperationQueue yet: a queue is refused, and nothing is registered. */
    CHECK(raises_named(NSGenericException, ^{
      (void)[center addObserverForName:@"N"
                                object:nil
                                 queue:(NSOperationQueue *)@"queue"
                            usingBlock:^(NSNotification *notification) {
                              (void)notification;
                              note(@"queued");
                            }];
    }));
    [center postNotificationName:@"N" object:nil];
    CHECK([taken() isEqualToString:@"1 3"]);

    /* A center with only selector observers goes with its last reference; one with a block
       observer stays until that is removed (measured, R66: lifetime/center-freed-selector and
       lifetime/center-freed). */
    [center release];
    CHECK(centers_deallocated == centers + 1);
    [one release];
    [three release];

    center = [[CountedCenter alloc] init];
    pool = [[NSAutoreleasePool alloc] init];
    token = [[center addObserverForName:@"N"
                                 object:nil
                                  queue:nil
                             usingBlock:^(NSNotification *notification) {
                               (void)notification;
                               note(@"kept");
                             }] retain];
    [pool drain];
    [center release];
    CHECK(centers_deallocated == centers + 1);
    [center postNotificationName:@"N" object:nil];
    CHECK([taken() isEqualToString:@"kept"]);
    [center removeObserver:token];
    CHECK(centers_deallocated == centers + 2);
    [token release];

    /* What a block captured is released without the center's lock: while its -dealloc runs,
       another thread can register with the center. */
    NSNotificationCenter *const busy = [[NSNotificationCenter alloc] init];
    Prober *const prober = [[Prober alloc] init];
    Hearer *const bystander = hearer(@"bystander", nil);

    pool = [[NSAutoreleasePool alloc] init];
    token = [[busy addObserverForName:@"P"
                               object:nil
                                queue:nil
                           usingBlock:^(NSNotification *notification) {
                             (void)notification;
                             (void)prober;
                           }] retain];
    [pool drain];
    [prober release];
    pthread_t const adder = start_thread(^{
      if (gate_wait(&in_dealloc, 10000))
          [busy addObserver:bystander selector:@selector(got:) name:@"P" object:nil];
      gate_open(&added_meanwhile);
    });

    [busy removeObserver:token];
    CHECK(pthread_join(adder, NULL) == 0);
    CHECK(center_free_in_dealloc);
    [busy postNotificationName:@"P" object:nil];
    CHECK([taken() isEqualToString:@"bystander"]);
    [token release];
    [busy release];
    [bystander release];
    CHECK(hearers_alive == before);
}

/* ---- threads ---- */

enum { STRESS_ROUNDS = 1500 };

static NSNotificationCenter *stress_center;
static int stress_heard, stress_missed, stress_late;

@interface Hearer (Stress)
- (void)shared:(NSNotification *)notification;
@end

@implementation Hearer (Stress)
- (void)shared:(NSNotification *)notification
{
    (void)notification;
    __atomic_fetch_add(&stress_heard, 1, __ATOMIC_RELAXED);
}
@end

/* Registers, posts to itself, removes, posts again: its own post is heard exactly once while
   it is registered and not at all afterwards (measured, R66: stress/add-remove-post). */
static void stress_observer(NSString *name)
{
    for (int round = 0; round < STRESS_ROUNDS; round++) {
        NSAutoreleasePool *const pool = [[NSAutoreleasePool alloc] init];
        Hearer *const one = hearer(@"", nil);
        __block int by_block = 0;
        id token = nil;

        [stress_center addObserver:one selector:@selector(shared:) name:@"Shared" object:nil];
        if (round % 2 == 0)
            [stress_center addObserver:one selector:@selector(count:) name:name object:nil];
        else
            token = [stress_center addObserverForName:name
                                               object:nil
                                                queue:nil
                                           usingBlock:^(NSNotification *notification) {
                                             (void)notification;
                                             by_block++;
                                           }];
        [stress_center postNotificationName:name object:nil];
        if (one->_count + by_block != 1)
            __atomic_fetch_add(&stress_missed, 1, __ATOMIC_RELAXED);
        if (token != nil)
            [stress_center removeObserver:token];
        [stress_center removeObserver:one name:name object:nil];
        [stress_center postNotificationName:name object:nil];
        if (one->_count + by_block != 1)
            __atomic_fetch_add(&stress_late, 1, __ATOMIC_RELAXED);
        /* Every third stays registered for the shared name and goes without removal, while
           other threads post that name. */
        if (round % 3 != 0)
            [stress_center removeObserver:one];
        [one release];
        [pool drain];
    }
}

static void center_threads(void)
{
    int const before = hearers_alive;
    pthread_t threads[5];
    Hearer *const steady = hearer(@"", nil);

    stress_center = [[NSNotificationCenter alloc] init];
    /* Hears only the posts of this thread, so its count needs no care. */
    [stress_center addObserver:steady selector:@selector(count:) name:@"Shared" object:steady];
    threads[0] = start_thread(^{
      stress_observer(@"Own0");
    });
    threads[1] = start_thread(^{
      stress_observer(@"Own1");
    });
    threads[2] = start_thread(^{
      stress_observer(@"Own2");
    });
    for (int i = 3; i < 5; i++)
        threads[i] = start_thread(^{
          for (int round = 0; round < STRESS_ROUNDS; round++)
              [stress_center postNotificationName:@"Shared" object:nil];
        });
    for (int round = 0; round < STRESS_ROUNDS; round++)
        [stress_center postNotificationName:@"Shared" object:steady];
    for (int i = 0; i < 5; i++)
        CHECK(pthread_join(threads[i], NULL) == 0);
    CHECK(stress_missed == 0);
    CHECK(stress_late == 0);
    /* An observer that stayed registered through all of it heard every post. */
    CHECK(steady->_count == STRESS_ROUNDS);
    CHECK(hearers_alive == before + 1);
    /* Nobody else is left: the others were removed, or went without being removed. */
    stress_heard = 0;
    [stress_center postNotificationName:@"Shared" object:steady];
    CHECK(stress_heard == 0);
    CHECK(steady->_count == STRESS_ROUNDS + 1);
    [stress_center release];
    stress_center = nil;
    [steady release];

    /* A block is called on the thread that posts (measured, R66: threads/delivery-thread). */
    NSNotificationCenter *const center = [[NSNotificationCenter alloc] init];
    __block pthread_t seen, poster;
    id const token = [center addObserverForName:@"N"
                                         object:nil
                                          queue:nil
                                     usingBlock:^(NSNotification *notification) {
                                       (void)notification;
                                       seen = pthread_self();
                                     }];

    on_thread(^{
      poster = pthread_self();
      [center postNotificationName:@"N" object:nil];
    });
    CHECK(pthread_equal(seen, poster));
    [center removeObserver:token];
    [center release];
}

/* ---- NSNotificationQueue ---- */

static CFStringRef const other_mode = CFSTR("other-mode");
static NSNotificationCenter *own;
static NSNotificationQueue *queue;

static void nothing(CFRunLoopTimerRef timer, void *info)
{
    (void)timer;
    (void)info;
}

/* A mode with nothing in it does not run; a timer far away keeps the modes of the current
   thread's run loop running. The caller invalidates and releases it. */
static CFRunLoopTimerRef keep_modes(void)
{
    CFRunLoopTimerRef const timer = CFRunLoopTimerCreate(
        kCFAllocatorDefault, CFAbsoluteTimeGetCurrent() + 1.0e9, 0, 0, 0, nothing, NULL);

    CFRunLoopAddTimer(CFRunLoopGetCurrent(), timer, kCFRunLoopDefaultMode);
    CFRunLoopAddTimer(CFRunLoopGetCurrent(), timer, other_mode);
    return timer;
}

static void run_mode(CFStringRef mode)
{
    (void)CFRunLoopRunInMode(mode, 0.02, false);
}

static void put(NSString *name, id object, NSString *info, NSPostingStyle style, NSUInteger mask,
                NSArray *modes)
{
    NSDictionary *const userInfo =
        (info != nil) ? [NSDictionary dictionaryWithObject:info forKey:@"i"] : nil;

    [queue enqueueNotification:[NSNotification notificationWithName:name
                                                             object:object
                                                           userInfo:userInfo]
                  postingStyle:style
                  coalesceMask:(NSNotificationCoalescing)mask
                      forModes:modes];
}

static void queue_styles(void)
{
    NSArray *const other = [NSArray arrayWithObject:(NSString *)other_mode];

    /* Measured, R66: section queue-style. */
    put(@"A", nil, nil, NSPostNow, 0, nil);
    note(@"enqueued");
    CHECK([taken() isEqualToString:@"A enqueued"]);
    put(@"A", nil, nil, NSPostASAP, 0, nil);
    note(@"enqueued");
    run_mode(kCFRunLoopDefaultMode);
    CHECK([taken() isEqualToString:@"enqueued A"]);
    put(@"A", nil, nil, NSPostWhenIdle, 0, nil);
    note(@"enqueued");
    run_mode(kCFRunLoopDefaultMode);
    CHECK([taken() isEqualToString:@"enqueued A"]);
    put(@"I", nil, @"1", NSPostWhenIdle, 0, nil);
    put(@"A", nil, @"2", NSPostASAP, 0, nil);
    put(@"I", nil, @"3", NSPostWhenIdle, 0, nil);
    put(@"A", nil, @"4", NSPostASAP, 0, nil);
    run_mode(kCFRunLoopDefaultMode);
    CHECK([taken() isEqualToString:@"A2 A4 I1 I3"]);

    __block int times = 0;
    id const again = [own addObserverForName:@"A"
                                      object:nil
                                       queue:nil
                                  usingBlock:^(NSNotification *notification) {
                                    (void)notification;
                                    if (times++ == 0)
                                        put(@"B", nil, nil, NSPostASAP, 0, nil);
                                  }];

    put(@"A", nil, @"1", NSPostASAP, 0, nil);
    put(@"C", nil, @"2", NSPostASAP, 0, nil);
    run_mode(kCFRunLoopDefaultMode);
    [own removeObserver:again];
    CHECK([taken() isEqualToString:@"A1 C2 B"]);

    static const int styles[] = {0, 4, 5};

    for (int i = 0; i < 3; i++) {
        put(@"A", nil, nil, (NSPostingStyle)styles[i], 0, nil);
        note(@"enqueued");
        run_mode(kCFRunLoopDefaultMode);
        CHECK([taken() isEqualToString:@"enqueued"]);
    }
    /* Measured, R66: queue-style/nil-notification, with its reason. */
    @try {
        [queue enqueueNotification:(NSNotification *)nil postingStyle:NSPostASAP];
        CHECK(NO);
    }
    @catch (NSException *exception) {
        CHECK([[exception name] isEqualToString:NSInvalidArgumentException]);
        CHECK([[exception reason]
            isEqualToString:@"*** -[__NSArrayM insertObject:atIndex:]: object cannot be nil"]);
    }

    /* Measured, R66: section queue-modes. */
    put(@"A", nil, @"1", NSPostASAP, 0, other);
    put(@"A", nil, @"2", NSPostWhenIdle, 0, other);
    put(@"A", nil, @"3", NSPostASAP, 0, nil);
    run_mode(kCFRunLoopDefaultMode);
    note(@"|");
    run_mode(other_mode);
    CHECK([taken() isEqualToString:@"A3 | A1 A2"]);
    put(@"A", nil, @"1", NSPostASAP, 0,
        [NSArray arrayWithObjects:(NSString *)other_mode, (NSString *)kCFRunLoopDefaultMode, nil]);
    run_mode(kCFRunLoopDefaultMode);
    note(@"|");
    run_mode(other_mode);
    CHECK([taken() isEqualToString:@"A1 |"]);
    put(@"A", nil, @"1", NSPostASAP, 0,
        [NSArray arrayWithObject:(NSString *)kCFRunLoopCommonModes]);
    put(@"A", nil, @"2", NSPostWhenIdle, 0,
        [NSArray arrayWithObject:[NSMutableString stringWithString:@"kCFRunLoopCommonModes"]]);
    /* The other mode is not a common mode; the default mode is. */
    run_mode(other_mode);
    note(@"|");
    run_mode(kCFRunLoopDefaultMode);
    CHECK([taken() isEqualToString:@"| A1 A2"]);
    put(@"A", nil, @"1", NSPostASAP, 0, [NSArray array]);
    run_mode(kCFRunLoopDefaultMode);
    CHECK([taken() isEqualToString:@"A1"]);
    put(@"A", nil, @"1", NSPostNow, 0, other);
    note(@"|");
    run_mode(other_mode);
    CHECK([taken() isEqualToString:@"A1 |"]);
}

static void queue_coalescing(void)
{
    static NSString *const by_mask[] = {@"A1 B2 A3 A4", @"A1 B2", @"A1 A3", @"A1 B2 A3"};
    static NSString *const dequeued[] = {@"A1 B2 A3 | A4", @"B2 |", @"A3 |", @"B2 A3 |"};
    NSArray *const other = [NSArray arrayWithObject:(NSString *)other_mode];
    NSUInteger const both = NSNotificationCoalescingOnName | NSNotificationCoalescingOnSender;
    id const x = @"x", y = @"y";

    /* Measured, R66: section queue-coalesce. */
    for (NSUInteger mask = 0; mask < 4; mask++) {
        put(@"A", x, @"1", NSPostASAP, mask, nil);
        put(@"B", x, @"2", NSPostASAP, mask, nil);
        put(@"A", y, @"3", NSPostASAP, mask, nil);
        put(@"A", x, @"4", NSPostASAP, mask, nil);
        run_mode(kCFRunLoopDefaultMode);
        CHECK([taken() isEqualToString:by_mask[mask]]);
    }
    /* The short form coalesces on name and sender. */
    [queue enqueueNotification:[NSNotification notificationWithName:@"S" object:x]
                  postingStyle:NSPostASAP];
    [queue enqueueNotification:[NSNotification notificationWithName:@"S" object:y]
                  postingStyle:NSPostASAP];
    [queue enqueueNotification:[NSNotification notificationWithName:@"S" object:x]
                  postingStyle:NSPostASAP];
    run_mode(kCFRunLoopDefaultMode);
    CHECK([taken() isEqualToString:@"S S"]);
    put(@"A", x, @"1", NSPostASAP, both, nil);
    put([NSMutableString stringWithString:@"A"], [NSMutableString stringWithString:@"x"], @"2",
        NSPostASAP, both, nil);
    put([NSMutableString stringWithString:@"A"], x, @"3", NSPostASAP, both, nil);
    run_mode(kCFRunLoopDefaultMode);
    CHECK([taken() isEqualToString:@"A1 A2"]);
    /* Measured, R66: queue-coalesce/later-mask-decides. */
    put(@"A", x, @"1", NSPostASAP, 0, nil);
    put(@"A", x, @"2", NSPostASAP, 0, nil);
    put(@"A", x, @"3", NSPostASAP, both, nil);
    put(@"A", x, @"4", NSPostASAP, 0, nil);
    run_mode(kCFRunLoopDefaultMode);
    CHECK([taken() isEqualToString:@"A1 A4"]);
    put(@"A", x, @"1", NSPostASAP, both, nil);
    put(@"A", x, @"2", NSPostNow, both, nil);
    note(@"enqueued");
    run_mode(kCFRunLoopDefaultMode);
    CHECK([taken() isEqualToString:@"A2 enqueued"]);
    put(@"A", x, @"1", NSPostWhenIdle, both, nil);
    put(@"A", x, @"2", NSPostASAP, both, nil);
    put(@"A", x, @"3", NSPostWhenIdle, both, nil);
    run_mode(kCFRunLoopDefaultMode);
    CHECK([taken() isEqualToString:@"A2"]);
    put(@"A", x, @"1", NSPostASAP, both, nil);
    put(@"A", x, @"2", NSPostWhenIdle, both, nil);
    put(@"C", nil, @"3", NSPostASAP, 0, nil);
    run_mode(kCFRunLoopDefaultMode);
    CHECK([taken() isEqualToString:@"A1 C3"]);
    put(@"A", x, @"1", NSPostWhenIdle, both, nil);
    put(@"C", nil, @"2", NSPostASAP, 0, nil);
    put(@"A", x, @"3", NSPostASAP, both, nil);
    run_mode(kCFRunLoopDefaultMode);
    CHECK([taken() isEqualToString:@"C2 A3"]);
    put(@"A", x, @"1", NSPostASAP, both, nil);
    put(@"C", nil, @"2", NSPostASAP, 0, nil);
    put(@"A", x, @"3", NSPostASAP, both, nil);
    put(@"D", nil, @"4", NSPostASAP, 0, nil);
    run_mode(kCFRunLoopDefaultMode);
    CHECK([taken() isEqualToString:@"A1 C2 D4"]);
    put(@"A", x, @"1", NSPostASAP, 0, nil);
    put(@"C", nil, @"2", NSPostASAP, 0, nil);
    put(@"A", x, @"3", NSPostASAP, 0, nil);
    put(@"A", x, @"4", NSPostASAP, both, nil);
    run_mode(kCFRunLoopDefaultMode);
    CHECK([taken() isEqualToString:@"A1 C2"]);
    /* Matching does not look at the modes. */
    put(@"A", x, @"1", NSPostASAP, both, other);
    put(@"A", x, @"2", NSPostASAP, both, nil);
    run_mode(other_mode);
    note(@"|");
    run_mode(kCFRunLoopDefaultMode);
    CHECK([taken() isEqualToString:@"A1 |"]);

    /* Measured, R66: section queue-dequeue. */
    for (NSUInteger mask = 0; mask < 4; mask++) {
        put(@"A", x, @"1", NSPostASAP, 0, nil);
        put(@"B", x, @"2", NSPostWhenIdle, 0, nil);
        put(@"A", y, @"3", NSPostWhenIdle, 0, nil);
        put(@"A", x, @"4", NSPostASAP, 0, other);
        [queue dequeueNotificationsMatching:[NSNotification notificationWithName:@"A" object:x]
                               coalesceMask:mask];
        run_mode(kCFRunLoopDefaultMode);
        note(@"|");
        run_mode(other_mode);
        CHECK([taken() isEqualToString:dequeued[mask]]);
    }
}

static int queues_deallocated;

@interface CountedQueue : NSNotificationQueue
@end

@implementation CountedQueue
- (void)dealloc
{
    queues_deallocated++;
    [super dealloc];
}
@end

static void queue_lifetime(void)
{
    int const before = hearers_alive;
    int const queues = queues_deallocated;
    NSAutoreleasePool *pool = [[NSAutoreleasePool alloc] init];
    Hearer *object = hearer(@"object", nil);

    /* The waiting notification, and so its object, is kept until it is posted (measured, R66:
       queue-lifetime/object-retained-while-waiting). */
    put(@"A", object, nil, NSPostASAP, 0, nil);
    [object release];
    [pool drain];
    CHECK(hearers_alive == before + 1);
    pool = [[NSAutoreleasePool alloc] init];
    run_mode(kCFRunLoopDefaultMode);
    [pool drain];
    CHECK(hearers_alive == before);
    CHECK([taken() isEqualToString:@"A"]);

    /* A queue that is released while something waits in it still posts it (measured, R66:
       queue-lifetime/queue-dropped-before-run), and goes once its run loop has found nothing
       more to post. */
    CountedQueue *dropped = [[CountedQueue alloc] initWithNotificationCenter:own];

    [dropped enqueueNotification:[NSNotification notificationWithName:@"Dropped" object:nil]
                    postingStyle:NSPostWhenIdle];
    [dropped release];
    CHECK(queues_deallocated == queues);
    run_mode(kCFRunLoopDefaultMode);
    CHECK([taken() isEqualToString:@"Dropped"]);
    run_mode(kCFRunLoopDefaultMode);
    CHECK(queues_deallocated == queues + 1);

    /* A queue without a center takes notifications and posts nowhere. */
    NSNotificationQueue *const nowhere =
        [[NSNotificationQueue alloc] initWithNotificationCenter:nil];

    [nowhere enqueueNotification:[NSNotification notificationWithName:@"A" object:nil]
                    postingStyle:NSPostNow];
    [nowhere enqueueNotification:[NSNotification notificationWithName:@"A" object:nil]
                    postingStyle:NSPostASAP];
    run_mode(kCFRunLoopDefaultMode);
    run_mode(kCFRunLoopDefaultMode);
    [nowhere release];
    CHECK([taken() isEqualToString:@""]);
}

static void queue_threads(void)
{
    int const before = hearers_alive;
    NSNotificationQueue *const mine = [NSNotificationQueue defaultQueue];
    __block NSNotificationQueue *theirs = nil;
    __block BOOL stable = NO;
    __block pthread_t enqueuer, poster;
    __block BOOL posted = NO;

    /* Measured, R66: queue-default/identity and posts-to-default-center. */
    CHECK(mine != nil && mine == [NSNotificationQueue defaultQueue]);
    CHECK([mine isMemberOfClass:[NSNotificationQueue class]]);
    on_thread(^{
      theirs = [NSNotificationQueue defaultQueue];
      stable = theirs == [NSNotificationQueue defaultQueue];
    });
    CHECK(theirs != nil && theirs != mine && stable);
    id const token =
        [[NSNotificationCenter defaultCenter] addObserverForName:@"D"
                                                          object:nil
                                                           queue:nil
                                                      usingBlock:^(NSNotification *notification) {
                                                        (void)notification;
                                                        note(@"default-center");
                                                      }];
    NSNotificationQueue *const made = [[NSNotificationQueue alloc] init];

    [mine enqueueNotification:[NSNotification notificationWithName:@"D" object:nil]
                 postingStyle:NSPostNow];
    [made enqueueNotification:[NSNotification notificationWithName:@"D" object:nil]
                 postingStyle:NSPostNow];
    [made release];
    CHECK([taken() isEqualToString:@"default-center default-center"]);
    [[NSNotificationCenter defaultCenter] removeObserver:token];

    /* What a thread enqueues belongs to that thread's run loop. A thread that ends without
       running it takes the notification with it (measured, R66:
       queue-lifetime/enqueued-on-other-thread): no other thread posts it later. */
    on_thread(^{
      Hearer *const object = hearer(@"object", nil);

      put(@"T", object, nil, NSPostASAP, 0, nil);
      [object release];
    });
    CHECK(hearers_alive == before);
    put(@"B", nil, nil, NSPostASAP, 0, nil);
    run_mode(kCFRunLoopDefaultMode);
    CHECK([taken() isEqualToString:@"B"]);

    /* The same with the thread's own default queue, which goes with the thread. */
    on_thread(^{
      Hearer *const object = hearer(@"object", nil);

      [[NSNotificationQueue defaultQueue]
          enqueueNotification:[NSNotification notificationWithName:@"L" object:object]
                 postingStyle:NSPostWhenIdle];
      [object release];
    });
    CHECK(hearers_alive == before);

    /* A thread that runs its run loop posts what it enqueued, itself, while this thread, with
       the same queue, posts only its own. */
    id const watcher = [own addObserverForName:@"W"
                                        object:nil
                                         queue:nil
                                    usingBlock:^(NSNotification *notification) {
                                      (void)notification;
                                      poster = pthread_self();
                                      posted = YES;
                                    }];

    on_thread(^{
      CFRunLoopTimerRef const timer = keep_modes();

      enqueuer = pthread_self();
      [queue enqueueNotification:[NSNotification notificationWithName:@"W" object:nil]
                    postingStyle:NSPostASAP];
      run_mode(kCFRunLoopDefaultMode);
      CFRunLoopTimerInvalidate(timer);
      CFRelease(timer);
    });
    CHECK(posted && pthread_equal(poster, enqueuer));
    [own removeObserver:watcher];
    (void)taken();
}

/* Last: an exception that leaves a run loop leaves that run loop's own books open. */
static void queue_exception(void)
{
    int const before = hearers_alive;
    int const queues = queues_deallocated;
    CountedQueue *const raising = [[CountedQueue alloc] initWithNotificationCenter:own];
    NSAutoreleasePool *const pool = [[NSAutoreleasePool alloc] init];
    Hearer *const object = hearer(@"object", nil);
    BOOL caught = NO;
    id const raiser = [own addObserverForName:@"X"
                                       object:nil
                                        queue:nil
                                   usingBlock:^(NSNotification *notification) {
                                     (void)notification;
                                     [NSException raise:@"Planned" format:@"by an observer"];
                                   }];

    /* The exception of an observer leaves the run loop; the notification that was being posted
       is released, the ones behind it stay, and the queue goes on posting afterwards. */
    [raising enqueueNotification:[NSNotification notificationWithName:@"X" object:object]
                    postingStyle:NSPostASAP];
    [raising enqueueNotification:[NSNotification notificationWithName:@"Y" object:object]
                    postingStyle:NSPostASAP
                    coalesceMask:0
                        forModes:nil];
    [object release];
    [pool drain];
    CHECK(hearers_alive == before + 1);
    @try {
        run_mode(kCFRunLoopDefaultMode);
    }
    @catch (NSException *exception) {
        caught = [[exception name] isEqualToString:@"Planned"];
    }
    CHECK(caught);
    CHECK([taken() isEqualToString:@"X"]);
    CHECK(hearers_alive == before + 1);
    run_mode(kCFRunLoopDefaultMode);
    CHECK([taken() isEqualToString:@"Y"]);
    CHECK(hearers_alive == before);
    [raising enqueueNotification:[NSNotification notificationWithName:@"Z" object:nil]
                    postingStyle:NSPostWhenIdle];
    [raising release];
    run_mode(kCFRunLoopDefaultMode);
    CHECK([taken() isEqualToString:@"Z"]);
    run_mode(kCFRunLoopDefaultMode);
    CHECK(queues_deallocated == queues + 1);
    [own removeObserver:raiser];
}

struct tally notification_checks(void)
{
    NSAutoreleasePool *pool = [[NSAutoreleasePool alloc] init];

    heard = [[NSMutableString alloc] init];
    notification_object();
    center_order();
    center_removal();
    center_during_post();
    center_lifetime();
    center_blocks();
    center_threads();

    CFRunLoopTimerRef const timer = keep_modes();

    own = [[NSNotificationCenter alloc] init];
    queue = [[NSNotificationQueue alloc] initWithNotificationCenter:own];
    /* Notes every notification of `own` as its name and the "i" of its userInfo. */
    id const all = [own addObserverForName:nil
                                    object:nil
                                     queue:nil
                                usingBlock:^(NSNotification *notification) {
                                  id const info = [[notification userInfo] objectForKey:@"i"];

                                  note([NSString stringWithFormat:@"%@%@", [notification name],
                                                                  info != nil ? info : @""]);
                                }];

    queue_styles();
    queue_coalescing();
    queue_lifetime();
    queue_threads();
    queue_exception();
    [own removeObserver:all];
    [queue release];
    [own release];
    CFRunLoopTimerInvalidate(timer);
    CFRelease(timer);
    [heard release];
    [pool drain];
    return (struct tally){checks, failures};
}
