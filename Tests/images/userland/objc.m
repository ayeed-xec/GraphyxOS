/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The Objective-C runtime as a program sees it: classes and messages, objects
 * and their memory, blocks, libdispatch's objects, and classes that dlopen brings.
 * Without ARC; objc-arc.m has the checks that need it.
 */

#include "objc.h"
#include "crash.h"

#include <Block.h>
#include <dispatch/dispatch.h>
#include <dlfcn.h>
#include <objc/NSObject.h>
#include <objc/message.h>
#include <objc/objc-internal.h>
#include <objc/runtime.h>
#include <pthread.h>
#include <sched.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

int counted_alive;

static int loads[3], load_count, initialized_base, initialized_derived;

typedef struct {
    long a, b, c, d;
} Large;

@protocol Named
- (int)number;
@optional
- (int)missing;
@end

@interface Base : NSObject <Named> {
    int number;
}
@property(nonatomic, assign) int number;
@property(retain) id block;
- (Large)large:(long)n;
- (long double)longDouble;
- (float)half:(float)x;
+ (const char *)kind;
@end

@interface Derived : Base
@end

@interface Derived (Category)
- (int)fromCategory;
@end

@implementation Base
@synthesize number;
@synthesize block;
+ (void)load
{
    loads[load_count++] = 1;
}
+ (void)initialize
{
    if (self == [Base class])
        initialized_base++;
    else
        initialized_derived += initialized_base;
}
- (void)dealloc
{
    [block release];
    [super dealloc];
}
- (Large)large:(long)n
{
    return (Large){n, n + 1, n + 2, n + 3};
}
- (long double)longDouble
{
    return 1.25L;
}
- (float)half:(float)x
{
    return x / 2;
}
+ (const char *)kind
{
    return "base";
}
@end

@implementation Derived
+ (void)load
{
    loads[load_count++] = 2;
}
- (Large)large:(long)n
{
    return [super large:n * 2];
}
+ (const char *)kind
{
    return "derived";
}
@end

@implementation Derived (Category)
+ (void)load
{
    loads[load_count++] = 3;
}
- (int)fromCategory
{
    return self.number + 1;
}
@end

@interface Counted : NSObject
@end

@implementation Counted
- (instancetype)init
{
    __atomic_add_fetch(&counted_alive, 1, __ATOMIC_RELAXED);
    return [super init];
}
- (void)dealloc
{
    __atomic_sub_fetch(&counted_alive, 1, __ATOMIC_RELAXED);
    [super dealloc];
}
@end

/* Answers what it has no method for: one message by a method it adds, one through
 * another object. The second needs a forward handler. The runtime has only the place for
 * one; on macOS CoreFoundation puts its own there. */
@interface Forwarder : NSObject {
  @public
    id target;
}
@end

@interface NSObject (Unknown)
- (int)added;
- (int)number;
- (int)fromPlugin;
@end

static int added(id self, SEL _cmd)
{
    (void)self;
    return sel_isEqual(_cmd, @selector(added)) ? 77 : 0;
}

@implementation Forwarder
+ (BOOL)resolveInstanceMethod:(SEL)name
{
    if (name == @selector(added))
        return class_addMethod(self, name, (IMP)added, "i@:");
    return [super resolveInstanceMethod:name];
}
- (id)forwardingTargetForSelector:(SEL)name
{
    return name == @selector(number) ? target : nil;
}
@end

static int forward(id self, SEL name)
{
    id other = [self forwardingTargetForSelector:name];

    if (other == nil) {
        fprintf(stderr, "objc: %s does not answer %s\n", object_getClassName(self),
                sel_getName(name));
        abort();
    }
    return ((int (*)(id, SEL))objc_msgSend)(other, name);
}

static void messages(void)
{
    Derived *object = [[Derived alloc] init];
    Base *nothing = nil;
    Large large;

    CHECK(load_count == 3 && loads[0] == 1 && loads[1] == 2 && loads[2] == 3);
    CHECK(initialized_base == 1 && initialized_derived == 1);
    object.number = 41;
    CHECK(object.number == 41 && [object fromCategory] == 42);
    large = [object large:10];
    CHECK(large.a == 20 && large.d == 23);
    CHECK([object longDouble] == 1.25L && [object half:3] == 1.5F);
    CHECK(strcmp([Base kind], "base") == 0 && strcmp([Derived kind], "derived") == 0);
    large = [nothing large:1];
    CHECK([nothing number] == 0 && [nothing half:1] == 0 && [nothing longDouble] == 0);
    CHECK(large.a == 0 && large.b == 0 && large.c == 0 && large.d == 0);
    CHECK([object isKindOfClass:[Base class]] && ![object isMemberOfClass:[Base class]]);
    CHECK([object respondsToSelector:@selector(half:)] &&
          ![object respondsToSelector:@selector(missing)]);
    CHECK([Derived conformsToProtocol:@protocol(Named)] &&
          strcmp(protocol_getName(@protocol(Named)), "Named") == 0);
    [object release];
}

static void forwarding(void)
{
    Forwarder *forwarder = [[Forwarder alloc] init];
    Base *base = [[Base alloc] init];

    base.number = 9;
    forwarder->target = base;
    CHECK([forwarder added] == 77 && [forwarder added] == 77);
    objc_setForwardHandler((void *)forward, (void *)forward);
    CHECK([forwarder number] == 9);
    [forwarder release];
    [base release];
}

static int swapped(id self, SEL _cmd)
{
    (void)self;
    (void)_cmd;
    return -1;
}

static void reflection(void)
{
    static const char key;
    Class made = objc_allocateClassPair([Base class], "Made", 8);
    Method number = class_getInstanceMethod([Base class], @selector(number));
    Counted *value = [[Counted alloc] init];
    IMP before;
    Ivar slot;
    id object;

    CHECK(made != Nil && class_addIvar(made, "slot", sizeof(long), 3, "l"));
    CHECK(class_addMethod(made, @selector(added), (IMP)added, "i@:"));
    objc_registerClassPair(made);
    CHECK(objc_getClass("Made") == made && class_getSuperclass(made) == [Base class]);
    object = [[made alloc] init];
    slot = class_getInstanceVariable(made, "slot");
    CHECK(slot != NULL && ivar_getOffset(slot) >= (ptrdiff_t)class_getInstanceSize([Base class]));
    CHECK([object added] == 77 && [object number] == 0);
    objc_setAssociatedObject(object, &key, value, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    [value release];
    CHECK(objc_getAssociatedObject(object, &key) == value && counted_alive == 1);
    [object release];
    CHECK(counted_alive == 0);
    objc_disposeClassPair(made);
    CHECK(objc_getClass("Made") == Nil);

    before = method_setImplementation(number, (IMP)swapped);
    object = [[Derived alloc] init];
    CHECK([object number] == -1);
    method_setImplementation(number, before);
    CHECK([object number] == 0);
    CHECK(strcmp(method_getTypeEncoding(number), "i16@0:8") == 0);
    CHECK(class_getProperty([Base class], "block") != NULL);
    [object release];
}

static void *leave_in_pool(void *unused)
{
    (void)unused;
    /* No pool: the thread's own is drained when it ends. */
    [[[Counted alloc] init] autorelease];
    return NULL;
}

static void memory(void)
{
    Counted *object = [[Counted alloc] init];
    void *pool, *inner;
    pthread_t thread;
    id weak = nil;

    for (int i = 0; i < 1000; i++)
        [object retain];
    CHECK([object retainCount] == 1001);
    for (int i = 0; i < 1000; i++)
        [object release];
    CHECK([object retainCount] == 1 && counted_alive == 1);
    objc_storeWeak(&weak, object);
    pool = objc_autoreleasePoolPush();
    CHECK(objc_loadWeak(&weak) == object && [object retainCount] == 2);
    objc_autoreleasePoolPop(pool);
    CHECK([object retainCount] == 1);

    pool = objc_autoreleasePoolPush();
    [object autorelease];
    inner = objc_autoreleasePoolPush();
    for (int i = 0; i < 2000; i++)
        [[[Counted alloc] init] autorelease];
    CHECK(counted_alive == 2001);
    objc_autoreleasePoolPop(inner);
    CHECK(counted_alive == 1);
    objc_autoreleasePoolPop(pool);
    CHECK(counted_alive == 0 && objc_loadWeak(&weak) == nil);
    objc_destroyWeak(&weak);

    CHECK(pthread_create(&thread, NULL, leave_in_pool, NULL) == 0 &&
          pthread_join(thread, NULL) == 0 && counted_alive == 0);
}

@interface Slow : NSObject
+ (int)ready;
@end

static int slow_ready, slow_runs;

@implementation Slow
+ (void)initialize
{
    slow_runs++;
    for (int i = 0; i < 100; i++)
        sched_yield();
    slow_ready = 1;
}
+ (int)ready
{
    return slow_ready;
}
@end

static int shared_sum;

static void *use_threads(void *lock)
{
    long failed = ![Slow ready];

    for (int i = 0; i < 2000; i++) {
        @synchronized((id)lock) {
            @synchronized((id)lock) {
                shared_sum++;
            }
        }
        [(id)lock retain];
        [(id)lock release];
    }
    return (void *)failed;
}

static void threads(void)
{
    enum { COUNT = 4 };
    Counted *lock = [[Counted alloc] init];
    pthread_t thread[COUNT];
    void *failed;

    for (int i = 0; i < COUNT; i++)
        CHECK(pthread_create(&thread[i], NULL, use_threads, lock) == 0);
    for (int i = 0; i < COUNT; i++)
        CHECK(pthread_join(thread[i], &failed) == 0 && failed == NULL);
    CHECK(slow_runs == 1 && shared_sum == COUNT * 2000 && [lock retainCount] == 1);
    [lock release];
}

static void blocks(void)
{
    __block int sum = 0;
    int captured = 5;
    id stack = ^(int n) {
      sum += n + captured;
    };
    /* -copy is a method of NSBlock, which CoreFoundation puts above these classes. */
    id heap = (id)_Block_copy(stack);
    Base *base = [[Base alloc] init];
    IMP implementation;

    CHECK([heap isKindOfClass:[NSObject class]] && [heap retain] == heap);
    [heap release];
    ((void (^)(int))heap)(1);
    CHECK(sum == 6);
    base.block = heap;
    ((void (^)(int))base.block)(2);
    CHECK(sum == 13);

    implementation = imp_implementationWithBlock(^int(id self, int n) {
      return self == base ? n * captured : 0;
    });
    CHECK(implementation != NULL &&
          class_addMethod([Base class], sel_registerName("times:"), implementation, "i@:i"));
    CHECK(((int (*)(id, SEL, int))objc_msgSend)(base, sel_registerName("times:"), 8) == 40);
    CHECK(imp_getBlock(implementation) != nil);
    [base release];
    [heap release];
}

static void queues(void)
{
    dispatch_queue_t queue = dispatch_queue_create("org.graphyx.test", NULL);
    dispatch_semaphore_t semaphore = dispatch_semaphore_create(0);
    dispatch_data_t data = dispatch_data_create("abc", 3, NULL, DISPATCH_DATA_DESTRUCTOR_DEFAULT);
    Counted *object = [[Counted alloc] init];

    CHECK(strcmp(object_getClassName((id)queue), "OS_dispatch_queue_serial") == 0);
    CHECK([(id)queue isKindOfClass:objc_getClass("OS_dispatch_queue")]);
    CHECK([(id)semaphore isKindOfClass:objc_getClass("OS_object")]);
    CHECK([(id)data retainCount] == 1 && dispatch_data_get_size(data) == 3);
    [(id)queue retain];
    [(id)queue release];
    dispatch_async(queue, ^{
      [object self];
      dispatch_semaphore_signal(semaphore);
    });
    CHECK(dispatch_semaphore_wait(semaphore, DISPATCH_TIME_FOREVER) == 0);
    dispatch_sync(queue, ^{
      [object self];
    });
    [object release];
    dispatch_barrier_sync(queue, ^{
                          });
    CHECK(counted_alive == 0);
    [(id)data release];
    [(id)semaphore release];
    dispatch_release(queue);
}

static void images(void)
{
    void *library = dlopen("/usr/lib/libobjcplugin.dylib", RTLD_NOW);
    int (*loaded)(void);
    Class added_class;

    if (library == NULL)
        printf("objc: %s\n", dlerror());
    CHECK(library != NULL && class_getImageName([NSObject class]) != NULL &&
          strcmp(class_getImageName([NSObject class]), "/usr/lib/libobjc.A.dylib") == 0);
    if (library == NULL)
        return;
    loaded = (int (*)(void))dlsym(library, "plugin_loaded");
    added_class = objc_getClass("Plugin");
    CHECK(loaded != NULL && loaded() == 1);
    CHECK(added_class != Nil && [[added_class new] number] == 5);
    CHECK([[NSObject new] fromPlugin] == 6);
}

int main(void)
{
    messages();
    forwarding();
    reflection();
    memory();
    threads();
    blocks();
    queues();
    images();
    failures += arc_checks();
    failures += exception_checks();
    return finish("objc");
}
