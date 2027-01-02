/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * NSMethodSignature as a program uses it: what it says about the methods of common classes and
 * about type strings, that one string gives one object, and what it does with strings that are
 * wrong, nested very deep or that name sizes no machine has.
 *
 * Layout numbers are checked only where the standards of both processors agree (the sizes of
 * types); the length of the frame is only checked to be there.
 */

#include "foundation.h"

#include <pthread.h>
#include <stdlib.h>

static NSMethodSignature *signature_of(const char *types)
{
    return [NSMethodSignature signatureWithObjCTypes:types];
}

/* Whether the string is refused with NSInvalidArgumentException, in this process. */
static BOOL refused(const char *types)
{
    @try {
        (void)signature_of(types);
    }
    @catch (NSException *exception) {
        return [[exception name] isEqualToString:NSInvalidArgumentException];
    }
    return NO;
}

/* `count` times `piece` between `head` and `tail`. The caller frees it. */
static char *repeated(const char *head, const char *piece, size_t count, const char *tail)
{
    const size_t head_length = strlen(head);
    const size_t piece_length = strlen(piece);
    char *const text = malloc(head_length + piece_length * count + strlen(tail) + 1);

    if (text == NULL)
        abort();
    memcpy(text, head, head_length);
    for (size_t i = 0; i < count; i++)
        memcpy(text + head_length + i * piece_length, piece, piece_length);
    strcpy(text + head_length + piece_length * count, tail);
    return text;
}

static void common_methods(void)
{
    NSMethodSignature *signature = signature_of("v16@0:8");

    CHECK(signature != nil);
    CHECK([signature numberOfArguments] == 2);
    CHECK(strcmp([signature getArgumentTypeAtIndex:0], "@") == 0);
    CHECK(strcmp([signature getArgumentTypeAtIndex:1], ":") == 0);
    CHECK(strcmp([signature methodReturnType], "v") == 0);
    CHECK([signature methodReturnLength] == 0);
    CHECK(![signature isOneway]);
    CHECK([signature frameLength] > 0);

    /* -isEqual: returns a BOOL, which is `c` on one processor and `B` on the other. */
    signature = [NSObject instanceMethodSignatureForSelector:@selector(isEqual:)];
    CHECK(signature != nil);
    CHECK([signature numberOfArguments] == 3);
    CHECK(strcmp([signature getArgumentTypeAtIndex:2], "@") == 0);
    CHECK([signature methodReturnLength] == sizeof(BOOL));
    CHECK([signature frameLength] > 0);

    signature = [@"text" methodSignatureForSelector:@selector(length)];
    CHECK(signature != nil);
    CHECK([signature numberOfArguments] == 2);
    CHECK(strcmp([signature methodReturnType], @encode(NSUInteger)) == 0);
    CHECK([signature methodReturnLength] == sizeof(NSUInteger));

    signature = [@"text" methodSignatureForSelector:@selector(description)];
    CHECK(strcmp([signature methodReturnType], "@") == 0);
    CHECK([signature methodReturnLength] == sizeof(id));

    signature = [NSObject methodSignatureForSelector:@selector(alloc)];
    CHECK(signature != nil && [signature numberOfArguments] == 2);
    CHECK([NSObject instanceMethodSignatureForSelector:@selector(noSuchMethodAnywhere)] == nil);

    /* Types of every kind in one string; the sizes are the same under both standards. */
    signature = signature_of("d40@0:8{CGPoint=dd}16q32^v36");
    CHECK([signature numberOfArguments] == 5);
    CHECK(strcmp([signature getArgumentTypeAtIndex:2], "{CGPoint=dd}") == 0);
    CHECK(strcmp([signature getArgumentTypeAtIndex:3], "q") == 0);
    CHECK(strcmp([signature getArgumentTypeAtIndex:4], "^v") == 0);
    CHECK(strcmp([signature methodReturnType], "d") == 0);
    CHECK([signature methodReturnLength] == 8);
    CHECK([signature frameLength] > 0);

    signature = signature_of("{P=qq}@:");
    CHECK(strcmp([signature methodReturnType], "{P=qq}") == 0);
    CHECK([signature methodReturnLength] == 16);
    signature = signature_of("{L=qqqqq}@:f");
    CHECK([signature methodReturnLength] == 40);
    CHECK(strcmp([signature getArgumentTypeAtIndex:2], "f") == 0);
    signature = signature_of("c@:sSiIlLqQCB*#:");
    CHECK([signature numberOfArguments] == 15);
    CHECK([signature methodReturnLength] == 1);
    CHECK(strcmp([signature getArgumentTypeAtIndex:14], ":") == 0);

    /* Class names and member names are not part of the type that is given out for a member,
       but the argument keeps what was written. */
    signature = signature_of("v@:@\"NSString\"");
    CHECK(strcmp([signature getArgumentTypeAtIndex:2], "@\"NSString\"") == 0);
    signature = signature_of("v@:{P=\"x\"i\"y\"i}");
    CHECK(strcmp([signature getArgumentTypeAtIndex:2], "{P}") == 0);
    signature = signature_of("v@:@?<v@?>");
    CHECK(strcmp([signature getArgumentTypeAtIndex:2], "@?<v@?>") == 0);

    signature = signature_of("Vv@:");
    CHECK([signature isOneway]);
    CHECK(strcmp([signature methodReturnType], "Vv") == 0);
    CHECK(![signature_of("v@:Vv") isOneway]);
    CHECK(![signature_of("Vi@:") isOneway]);
    /* More qualifiers than the eight that were once kept: the ninth still counts. */
    signature = signature_of("rrrrrrrrVv@:");
    CHECK([signature isOneway]);
    CHECK(strcmp([signature methodReturnType], "rrrrrrrrVv") == 0);
    signature = signature_of("rrrrrrrrr{P=ii}@:");
    CHECK(strcmp([signature methodReturnType], "rrrrrrrrr{P=ii}") == 0);
    CHECK([signature_of("rrrrrrrrr@@:") isEqual:signature_of("rrrrrrrrr@\"NSString\"@:")]);

    CHECK(signature_of(NULL) == nil);
    CHECK(signature_of("") == nil);

    BOOL raised = NO;
    @try {
        (void)[signature_of("v@:i") getArgumentTypeAtIndex:3];
    }
    @catch (NSException *exception) {
        raised = [[exception name] isEqualToString:NSInvalidArgumentException];
    }
    CHECK(raised);

    NSString *const debug = [signature_of("v@:[4i]") debugDescription];
    CHECK([debug hasPrefix:@"<NSMethodSignature: "]);
    CHECK([debug rangeOfString:@"number of arguments = 3"].location != NSNotFound);
    CHECK([debug rangeOfString:@"type encoding ([) '[4i]'"].location != NSNotFound);
}

static void equality(void)
{
    NSMethodSignature *const plain = signature_of("v@:");
    NSMethodSignature *const offsets = signature_of("v16@0:8");

    /* The offsets are not part of the types. */
    CHECK(plain != offsets);
    CHECK([plain isEqual:offsets]);
    CHECK([plain hash] == [offsets hash]);
    CHECK([plain isEqual:plain]);
    CHECK(![plain isEqual:nil]);
    CHECK(![plain isEqual:@"v@:"]);
    CHECK(![plain isEqual:signature_of("v@:i")]);
    CHECK(![plain isEqual:signature_of("i@:")]);
    CHECK([signature_of("v@:@") isEqual:signature_of("v@:@\"NSString\"")]);
    CHECK([signature_of("{P=ii}@:") isEqual:signature_of("{P=ii}16@0:8")]);
    CHECK([signature_of("{P=ii}@:") hash] == [signature_of("{P=ii}16@0:8") hash]);
    CHECK(![signature_of("{P=ii}@:") isEqual:signature_of("{Q=ii}@:")]);
    CHECK(![signature_of("v@:q") isEqual:signature_of("v@:Q")]);
}

#define SHARED_THREADS 4
#define SHARED_STRINGS 200

static NSMethodSignature *shared_seen[SHARED_THREADS][SHARED_STRINGS];

/* Every thread asks for the same strings, none of which was asked for before. */
static void *shared_ask(void *context)
{
    NSMethodSignature **const seen = context;

    for (int i = 0; i < SHARED_STRINGS; i++) {
        NSAutoreleasePool *const pool = [[NSAutoreleasePool alloc] init];
        char types[40];

        snprintf(types, sizeof(types), "v%d@0:8q%d", 24 + i, 16 + i);
        seen[i] = signature_of(types);
        [pool drain];
    }
    return NULL;
}

static void one_instance(void)
{
    NSMethodSignature *const first = signature_of("v@:q^v");

    CHECK(first == signature_of("v@:q^v"));
    CHECK(first != signature_of("v@:q^i"));

    /* The string is the key, not its address, and the caller's memory is not kept. */
    char *const types = strdup("q@:q^vd");
    NSMethodSignature *const made = signature_of(types);
    memset(types, 'x', strlen(types));
    free(types);
    NSMethodSignature *const again = signature_of("q@:q^vd");
    CHECK(made == again);
    CHECK([again numberOfArguments] == 5);
    CHECK(strcmp([again getArgumentTypeAtIndex:4], "d") == 0);

    /* It outlives the pool it was first made in. */
    NSMethodSignature *inside;
    @autoreleasepool {
        inside = signature_of("f@:fff");
    }
    CHECK(signature_of("f@:fff") == inside);
    CHECK([inside numberOfArguments] == 5);

    /* Bytes that are no text in any encoding are a key like any other. */
    NSMethodSignature *const bytes = signature_of("v@:{\xff\xfe=i}");
    CHECK(bytes != nil && bytes == signature_of("v@:{\xff\xfe=i}"));

    /* Enough strings to make the table grow several times; each is still found. */
    enum { MANY = 3000 };
    NSMethodSignature **const many = calloc(MANY, sizeof(*many));
    BOOL same = many != NULL;
    for (int i = 0; same && i < MANY; i++) {
        char text[40];
        snprintf(text, sizeof(text), "v%d@0:8i%d", 100000 + i, i);
        many[i] = signature_of(text);
    }
    for (int i = 0; same && i < MANY; i++) {
        char text[40];
        snprintf(text, sizeof(text), "v%d@0:8i%d", 100000 + i, i);
        same = many[i] != nil && many[i] == signature_of(text) &&
               [many[i] numberOfArguments] == 3 && (i == 0 || many[i] != many[i - 1]);
    }
    CHECK(same);
    free(many);

    pthread_t threads[SHARED_THREADS];
    BOOL started = YES;
    for (int i = 0; i < SHARED_THREADS; i++)
        started = pthread_create(&threads[i], NULL, shared_ask, shared_seen[i]) == 0 && started;
    CHECK(started);
    for (int i = 0; i < SHARED_THREADS; i++)
        pthread_join(threads[i], NULL);
    BOOL shared = YES;
    for (int i = 0; i < SHARED_STRINGS; i++) {
        for (int thread = 1; thread < SHARED_THREADS; thread++)
            shared =
                shared && shared_seen[0][i] != nil && shared_seen[thread][i] == shared_seen[0][i];
    }
    CHECK(shared);
    /* Still alive after the pools of the threads that made them are gone. */
    CHECK([shared_seen[0][SHARED_STRINGS - 1] numberOfArguments] == 3);
}

static void malformed(void)
{
    static const char *const strings[] = {
        "r",
        "^",
        "v@:^",
        "v@:x",
        "v@:\"x\"",
        "v@:(u=i)",
        "v@:{a=(u=i)}",
        "v@:(u=i",
        "v@:{a=i",
        "v@:{a",
        "v@:{a=b}",
        "v@:{a=\"x",
        /* A member name as the last thing in the string. */
        "v@:{a=\"x\"",
        "v@:{a=i\"x\"",
        "v@:[2i",
        "v@:[]",
        "v@:[2]",
        "v@:@\"NSString",
        "v@:@?<v@?",
        "[2i]@:",
        "v@:[0i]",
        "v@:[65537c]",
    };

    for (size_t i = 0; i < sizeof(strings) / sizeof(strings[0]); i++) {
        if (!refused(strings[i]))
            printf("not refused: %s\n", strings[i]);
        CHECK(refused(strings[i]));
    }
    /* A string that was refused is not remembered as good. */
    CHECK(refused("v@:x") && refused("v@:x"));

    /* 100 000 strings refused late, after members were read. The parser frees what it built
       before it raises (Tests/host/foundation_signature_parse counts that); here the process
       must simply get through them. */
    BOOL all = YES;
    for (int round = 0; round < 100 && all; round++) {
        NSAutoreleasePool *const pool = [[NSAutoreleasePool alloc] init];
        for (int i = 0; i < 1000 && all; i++)
            all = refused("v@:{a=i{b=^{c=dd}[4q]}(u=i)}");
        [pool drain];
    }
    CHECK(all);
}

static void deep_and_huge(void)
{
    char *types;

    /* Nesting has a limit, so a string cannot use up the stack. Each in a child process: a
       crash there is a failed check here, not the end of the program. */
    types = repeated("v@:", "^", 100000, "i");
    CHECK(raises(NSInvalidArgumentException, ^{
      (void)signature_of(types);
    }));
    free(types);
    types = repeated("", "^", 100000, "v@:");
    CHECK(raises(NSInvalidArgumentException, ^{
      (void)signature_of(types);
    }));
    free(types);
    types = repeated("v@:", "{a=", 100000, "i");
    CHECK(raises(NSInvalidArgumentException, ^{
      (void)signature_of(types);
    }));
    free(types);
    types = repeated("v@:", "^{a=[2", 100000, "i");
    CHECK(raises(NSInvalidArgumentException, ^{
      (void)signature_of(types);
    }));
    free(types);
    types = repeated("v@:", "{", 100000, "");
    {
        char *const whole = repeated(types, "}", 100000, "");
        CHECK(survives(^{
          (void)[signature_of(whole) numberOfArguments];
        }));
        free(whole);
    }
    free(types);

    /* What programs really have is far below the limit. */
    types = repeated("v@:", "^", 100, "i");
    CHECK([signature_of(types) numberOfArguments] == 3);
    free(types);
    types = repeated("v@:", "{a=", 100, "i");
    {
        char *const whole = repeated(types, "}", 100, "q");
        CHECK([signature_of(whole) numberOfArguments] == 4);
        free(whole);
    }
    free(types);

    /* Counts and sizes that are not numbers of the machine. */
    CHECK(refused("v@:^[99999999999999999999999999c]"));
    CHECK(refused("v@:{a=[9223372036854775807c][9223372036854775807c][2c]}"));
    CHECK(refused("v@:{a=[9223372036854775807c]q}"));
    CHECK([signature_of("v@:^[9223372036854775807q]") numberOfArguments] == 3);
    CHECK([signature_of("v@:^{a=[70000q]}q") numberOfArguments] == 4);

    /* 2^48 elements behind a pointer: the description ends, and is not 2^48 lines long. */
    CHECK(survives(^{
      NSString *const text = [signature_of("v@:^[65536[65536[65536c]]]") debugDescription];
      if ([text length] == 0 || [text length] > 100000)
          abort();
    }));
    /* An array that a program can really have still prints every element. */
    CHECK(survives(^{
      NSString *const text = [signature_of("v@:[20000c]") debugDescription];
      if ([text length] < 20000 * 50)
          abort();
    }));
}

struct tally signature_checks(void)
{
    NSAutoreleasePool *pool = [[NSAutoreleasePool alloc] init];

    common_methods();
    equality();
    one_instance();
    malformed();
    deep_and_huge();
    [pool drain];
    return (struct tally){checks, failures};
}
