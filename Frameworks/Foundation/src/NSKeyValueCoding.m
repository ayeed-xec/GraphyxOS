/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "FoundationPrivate.h"
#include "NSKeyValueProxy.h"

#include <Foundation/NSArray.h>
#include <Foundation/NSData.h>
#include <Foundation/NSDecimalNumber.h>
#include <Foundation/NSDictionary.h>
#include <Foundation/NSException.h>
#include <Foundation/NSInvocation.h>
#include <Foundation/NSKeyValueCoding.h>
#include <Foundation/NSMethodSignature.h>
#include <Foundation/NSNull.h>
#include <Foundation/NSNumber.h>
#include <Foundation/NSOrderedSet.h>
#include <Foundation/NSSet.h>
#include <Foundation/NSString.h>
#include <Foundation/NSValue.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <os/lock.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

NSExceptionName const NSUndefinedKeyException = @"NSUnknownKeyException";
NSString *const NSTargetObjectUserInfoKey = @"NSTargetObjectUserInfoKey";
NSString *const NSUnknownUserInfoKey = @"NSUnknownUserInfoKey";

NSString *const NSAverageKeyValueOperator = @"avg";
NSString *const NSCountKeyValueOperator = @"count";
NSString *const NSDistinctUnionOfArraysKeyValueOperator = @"distinctUnionOfArrays";
NSString *const NSDistinctUnionOfObjectsKeyValueOperator = @"distinctUnionOfObjects";
NSString *const NSDistinctUnionOfSetsKeyValueOperator = @"distinctUnionOfSets";
NSString *const NSMaximumKeyValueOperator = @"max";
NSString *const NSMinimumKeyValueOperator = @"min";
NSString *const NSSumKeyValueOperator = @"sum";
NSString *const NSUnionOfArraysKeyValueOperator = @"unionOfArrays";
NSString *const NSUnionOfObjectsKeyValueOperator = @"unionOfObjects";
NSString *const NSUnionOfSetsKeyValueOperator = @"unionOfSets";

#pragma mark The table of keys

/* The search for a key's accessor or instance variable is done once for a class and a key and
   kept in one process-wide hash table, keyed by the class and the key's text.

   Readers take no lock. The table only grows: a slot goes from empty to an entry once and an
   entry is never freed, so a reader can walk a table while a writer adds to it. A writer takes
   the lock, and when the table is half full it fills a table twice the size and publishes that;
   the table it replaces stays allocated because a reader may still be in it (the sizes double,
   so all the replaced ones together are smaller than the one in use). A reader in a replaced
   table can miss an entry made after it; it then comes to the writer's path, which looks again
   under the lock. No lock on the reading side also means that the key's own -hash and
   -isEqualToString:, which a program can override, never run with a lock held: the writer
   compares a copy of the characters in a string of Foundation's own.

   Open (entry "cache-invalidation" of the probe requests): nothing tells this table that a
   class got a method later, by class_addMethod, a category in a bundle or an exchange of
   implementations, so an answer found before that stays. Apple's documentation describes the
   search and no way to repeat it. */

struct kv_table {
    size_t mask;
    _Atomic(struct kv_key *) slots[];
};

static _Atomic(struct kv_table *) kv_table_now;
static os_unfair_lock kv_table_lock = OS_UNFAIR_LOCK_INIT;
static size_t kv_table_count;

/* What the class field of a forgotten entry holds; no class is at this address. */
static char kv_no_class;

static inline NSUInteger kv_hash(Class cls, NSString *key)
{
    uintptr_t mixed =
        ((uintptr_t)[key hash] ^ ((uintptr_t)cls >> 3)) * (uintptr_t)0x9E3779B97F4A7C15;

    return (NSUInteger)(mixed ^ (mixed >> (sizeof mixed * 4)));
}

static struct kv_key *kv_key_find(Class cls, NSString *key, NSUInteger hash)
{
    struct kv_table *const table = atomic_load_explicit(&kv_table_now, memory_order_acquire);

    if (table == NULL)
        return NULL;
    for (size_t i = hash & table->mask;; i = (i + 1) & table->mask) {
        struct kv_key *const entry = atomic_load_explicit(&table->slots[i], memory_order_acquire);

        if (entry == NULL)
            return NULL;
        if (entry->hash == hash && atomic_load_explicit(&entry->cls, memory_order_relaxed) == cls &&
            (entry->key == key || [entry->key isEqualToString:key]))
            return entry;
    }
}

static void kv_table_put(struct kv_table *table, struct kv_key *entry)
{
    size_t i = entry->hash & table->mask;

    while (atomic_load_explicit(&table->slots[i], memory_order_relaxed) != NULL)
        i = (i + 1) & table->mask;
    atomic_store_explicit(&table->slots[i], entry, memory_order_release);
}

/* Attached to a class that has entries. The runtime releases what is attached to a class when
   the class is disposed of (objc_disposeClassPair), which is the one time a class pointer can
   come to name another class: the entries go then, so none of them is found for a new class at
   the same address. */
__attribute__((visibility("hidden")))
@interface _NSKeyValueClassWatch : NSObject {
  @public
    Class _watched;
}
@end

static char kv_watch_key;

@implementation _NSKeyValueClassWatch
- (void)dealloc
{
    /* When the class is disposed of, the runtime has taken its associations away before it
       releases them, so none is found here. When another thread attached its watch over this
       one, that watch is found: the class lives, and its entries stay. */
    if (objc_getAssociatedObject((id)_watched, &kv_watch_key) == nil)
        kv_forget_class(_watched);
    [super dealloc];
}
@end

static void kv_watch_class(Class cls)
{
    _NSKeyValueClassWatch *watch;

    if (objc_getAssociatedObject((id)cls, &kv_watch_key) != nil)
        return;
    watch = [[_NSKeyValueClassWatch alloc] init];
    watch->_watched = cls;
    /* Two threads may both come here: one watch replaces the other, which is released and
       sees that the class still has a watch. */
    objc_setAssociatedObject((id)cls, &kv_watch_key, watch, OBJC_ASSOCIATION_RETAIN);
    [watch release];
}

/* The characters of `key` in a string of Foundation's own. What is compared under the lock is
   this and the keys of the entries, so no method that a program wrote for its own string class
   runs there. */
static NSString *kv_key_copy(NSString *key)
{
    NSUInteger const length = [key length];
    unichar stack[64];
    unichar *const characters = length <= 64 ? stack : malloc(length * sizeof(unichar));
    NSString *copy;

    if (characters == NULL)
        _NSRaise(NSMallocException, @"*** key-value coding: out of memory");
    [key getCharacters:characters range:NSMakeRange(0, length)];
    copy = [[NSString alloc] initWithCharacters:characters length:length];
    if (characters != stack)
        free(characters);
    return copy;
}

static struct kv_key *kv_key_intern(Class cls, NSString *key, NSUInteger hash)
{
    NSString *copy = kv_key_copy(key);
    struct kv_key *entry;
    bool made = false;

    os_unfair_lock_lock(&kv_table_lock);
    entry = kv_key_find(cls, copy, hash);
    if (entry == NULL) {
        struct kv_table *table = atomic_load_explicit(&kv_table_now, memory_order_relaxed);

        entry = calloc(1, sizeof *entry);
        if (entry != NULL && (table == NULL || (kv_table_count + 1) * 2 > table->mask + 1)) {
            size_t const capacity = table == NULL ? 256 : (table->mask + 1) * 2;
            struct kv_table *const bigger =
                calloc(1, sizeof *bigger + capacity * sizeof bigger->slots[0]);

            if (bigger != NULL) {
                bigger->mask = capacity - 1;
                for (size_t i = 0; table != NULL && i <= table->mask; i++) {
                    struct kv_key *const old =
                        atomic_load_explicit(&table->slots[i], memory_order_relaxed);

                    if (old != NULL)
                        kv_table_put(bigger, old);
                }
                atomic_store_explicit(&kv_table_now, bigger, memory_order_release);
                table = bigger;
            }
            else {
                free(entry);
                entry = NULL;
            }
        }
        if (entry != NULL) {
            atomic_init(&entry->cls, cls);
            entry->key = copy;
            entry->hash = hash;
            copy = nil;
            kv_table_put(table, entry);
            kv_table_count++;
            made = true;
        }
    }
    os_unfair_lock_unlock(&kv_table_lock);
    [copy release];
    if (entry == NULL)
        _NSRaise(NSMallocException, @"*** key-value coding: out of memory");
    if (made)
        kv_watch_class(cls);
    return entry;
}

/* Entries are never freed: one that a reader already holds stays whole, with its key and what
   was found for it. A forgotten entry only stops being found, because no class is at the
   address its class field then holds. */
void kv_forget_class(Class cls)
{
    struct kv_table *table;

    os_unfair_lock_lock(&kv_table_lock);
    table = atomic_load_explicit(&kv_table_now, memory_order_relaxed);
    for (size_t i = 0; table != NULL && i <= table->mask; i++) {
        struct kv_key *const entry = atomic_load_explicit(&table->slots[i], memory_order_relaxed);

        if (entry != NULL && atomic_load_explicit(&entry->cls, memory_order_relaxed) == cls)
            atomic_store_explicit(&entry->cls, (Class)(void *)&kv_no_class, memory_order_relaxed);
    }
    os_unfair_lock_unlock(&kv_table_lock);
}

#pragma mark Accessor and variable lookup

static KVKind kv_kind(const char *type)
{
    switch (type[0]) {
    case '@':
    case '#':
        return KVObject;
    case 'c':
        return KVChar;
    case 'C':
        return KVUnsignedChar;
    case 's':
        return KVShort;
    case 'S':
        return KVUnsignedShort;
    case 'i':
        return KVInt;
    case 'I':
        return KVUnsignedInt;
    case 'l':
        return KVLong;
    case 'L':
        return KVUnsignedLong;
    case 'q':
        return KVLongLong;
    case 'Q':
        return KVUnsignedLongLong;
    case 'f':
        return KVFloat;
    case 'd':
        return KVDouble;
    case 'B':
        return KVBool;
    case '{':
        return KVStruct;
    default:
        return KVUnsupported;
    }
}

/* Writes prefix + key + suffix, or prefix + key + middle + key + suffix when there is a middle,
   with the key's first letter in upper case where asked. Answers the buffer given, or memory
   the caller frees when the name does not fit, or NULL for an empty name and for no memory. */
static char *kv_name(char *buffer, size_t size, const char *prefix, const char *key,
                     BOOL capitalize, const char *middle, const char *suffix)
{
    size_t const plen = strlen(prefix);
    size_t const klen = strlen(key);
    size_t const mlen = middle != NULL ? strlen(middle) : 0;
    size_t const slen = strlen(suffix);
    size_t const total = plen + klen + (middle != NULL ? mlen + klen : 0) + slen;
    char *name, *at;

    if (total == 0)
        return NULL;
    name = total < size ? buffer : malloc(total + 1);
    if (name == NULL)
        return NULL;
    at = name;
    memcpy(at, prefix, plen);
    at += plen;
    for (int pass = 0; pass < (middle != NULL ? 2 : 1); pass++) {
        if (pass == 1) {
            memcpy(at, middle, mlen);
            at += mlen;
        }
        memcpy(at, key, klen);
        if (capitalize && klen > 0 && at[0] >= 'a' && at[0] <= 'z')
            at[0] = (char)(at[0] - 32);
        at += klen;
    }
    memcpy(at, suffix, slen + 1);
    return name;
}

static SEL kv_selector_twice(const char *prefix, const char *key, BOOL capitalize,
                             const char *middle, const char *suffix)
{
    char buffer[256];
    char *const name = kv_name(buffer, sizeof buffer, prefix, key, capitalize, middle, suffix);
    SEL selector;

    if (name == NULL)
        return NULL;
    selector = sel_registerName(name);
    if (name != buffer)
        free(name);
    return selector;
}

static SEL kv_selector(const char *prefix, const char *key, BOOL capitalize, const char *suffix)
{
    return kv_selector_twice(prefix, key, capitalize, NULL, suffix);
}

/* The selector when the class has an instance method for it, and NULL when not. */
static SEL kv_class_selector(Class cls, const char *prefix, const char *key, BOOL capitalize,
                             const char *middle, const char *suffix)
{
    SEL const selector = kv_selector_twice(prefix, key, capitalize, middle, suffix);

    return selector != NULL && class_respondsToSelector(cls, selector) ? selector : NULL;
}

/* Removes the field names a compiler records in a struct's type encoding, as macOS's NSValue
   does: {CGPoint="x"d"y"d} becomes {CGPoint=dd}. */
static char *kv_canonical_type(const char *type)
{
    char *const result = malloc(strlen(type) + 1);
    size_t out = 0;
    BOOL quoted = NO;

    if (result == NULL)
        return NULL;
    for (const char *p = type; *p != '\0'; p++) {
        if (quoted) {
            if (*p == '"')
                quoted = NO;
            continue;
        }
        if (*p == '"') {
            quoted = YES;
            continue;
        }
        result[out++] = *p;
    }
    result[out] = '\0';
    return result;
}

/* The first candidate that is an instance method of the class taking no arguments beyond self
   and _cmd and returning a type key-value coding can box, or nothing. */
static BOOL kv_find_getter(Class cls, const char *key, struct kv_access *found)
{
    static const struct {
        const char *prefix;
        BOOL capitalize;
    } candidates[] = {
        {"get", YES}, {"", NO}, {"is", YES}, {"_get", YES}, {"_", NO},
    };

    for (size_t i = 0; i < sizeof candidates / sizeof candidates[0]; i++) {
        SEL const selector = kv_selector(candidates[i].prefix, key, candidates[i].capitalize, "");
        Method method;
        char type[8];
        KVKind kind;

        if (selector == NULL)
            continue;
        method = class_getInstanceMethod(cls, selector);
        if (method == NULL || method_getNumberOfArguments(method) != 2)
            continue;
        method_getReturnType(method, type, sizeof type);
        kind = type[0] == 'v' ? KVVoid : kv_kind(type);
        if (kind == KVUnsupported)
            continue;
        found->via = KVViaMethod;
        found->kind = (uint8_t)kind;
        found->code = type[0];
        found->selector = selector;
        found->imp = method_getImplementation(method);
        if (kind == KVStruct) {
            found->signature =
                [[NSMethodSignature signatureWithObjCTypes:method_getTypeEncoding(method)] retain];
            found->size = [found->signature methodReturnLength];
            found->type = [found->signature methodReturnType];
        }
        return YES;
    }
    return NO;
}

static BOOL kv_find_setter(Class cls, const char *key, struct kv_access *found)
{
    static const char *const prefixes[] = {"set", "_set", "setIs"};

    for (size_t i = 0; i < sizeof prefixes / sizeof prefixes[0]; i++) {
        SEL const selector = kv_selector(prefixes[i], key, YES, ":");
        Method method;
        char type[8];
        KVKind kind;

        if (selector == NULL)
            continue;
        method = class_getInstanceMethod(cls, selector);
        if (method == NULL || method_getNumberOfArguments(method) != 3)
            continue;
        method_getArgumentType(method, 2, type, sizeof type);
        kind = kv_kind(type);
        if (kind == KVUnsupported)
            continue;
        found->via = KVViaMethod;
        found->kind = (uint8_t)kind;
        found->code = type[0];
        found->selector = selector;
        found->imp = method_getImplementation(method);
        if (kind == KVStruct) {
            found->signature =
                [[NSMethodSignature signatureWithObjCTypes:method_getTypeEncoding(method)] retain];
            found->type = [found->signature getArgumentTypeAtIndex:2];
            NSGetSizeAndAlignment(found->type, &found->size, NULL);
        }
        return YES;
    }
    return NO;
}

static BOOL kv_layout_has(const uint8_t *layout, ptrdiff_t word)
{
    ptrdiff_t index = 0;

    if (layout == NULL || word < 0)
        return NO;
    /* Each byte is a count of words to skip and a count of words that hold an object. */
    for (uint8_t byte; (byte = *layout) != 0; layout++) {
        index += byte >> 4;
        if (index > word)
            return NO;
        index += byte & 0x0F;
        if (index > word)
            return YES;
    }
    return NO;
}

/* Who owns the object in the instance variable, from the layouts the runtime publishes for the
   class that declares it (class_getIvarLayout and class_getWeakIvarLayout). */
static uint8_t kv_ivar_ownership(Class cls, Ivar ivar)
{
    const char *const name = ivar_getName(ivar);
    Class owner = cls;
    unsigned int count = 0;
    Ivar *own;
    ptrdiff_t start, word;
    const uint8_t *strong;

    for (Class up = class_getSuperclass(cls);
         up != Nil && name != NULL && class_getInstanceVariable(up, name) == ivar;
         up = class_getSuperclass(up))
        owner = up;
    /* A layout counts words from the class's first own instance variable, rounded up. */
    own = class_copyIvarList(owner, &count);
    start = ivar_getOffset(ivar);
    for (unsigned int i = 0; i < count; i++) {
        if (ivar_getOffset(own[i]) < start)
            start = ivar_getOffset(own[i]);
    }
    free(own);
    start = (ptrdiff_t)(((size_t)start + sizeof(id) - 1) & ~(sizeof(id) - 1));
    if (ivar_getOffset(ivar) < start)
        return KVOwnRuntime;
    word = (ivar_getOffset(ivar) - start) / (ptrdiff_t)sizeof(id);
    strong = class_getIvarLayout(owner);
    if (kv_layout_has(strong, word))
        return KVOwnStrong;
    if (kv_layout_has(class_getWeakIvarLayout(owner), word))
        return KVOwnWeak;
    /* Only a class compiled with ARC has a strong layout, and there an object that is in
       neither layout is unretained. */
    return strong != NULL ? KVOwnUnretained : KVOwnRuntime;
}

static BOOL kv_find_ivar(Class cls, const char *key, struct kv_access *found)
{
    static const struct {
        const char *prefix;
        BOOL capitalize;
    } candidates[] = {
        {"_", NO},
        {"_is", YES},
        {"", NO},
        {"is", YES},
    };

    if (!((BOOL(*)(id, SEL))objc_msgSend)((id)cls, @selector(accessInstanceVariablesDirectly)))
        return NO;
    for (size_t i = 0; i < sizeof candidates / sizeof candidates[0]; i++) {
        char buffer[256];
        char *const name = kv_name(buffer, sizeof buffer, candidates[i].prefix, key,
                                   candidates[i].capitalize, NULL, "");
        Ivar ivar;
        const char *type;
        KVKind kind;

        if (name == NULL)
            continue;
        ivar = class_getInstanceVariable(cls, name);
        if (name != buffer)
            free(name);
        if (ivar == NULL)
            continue;
        type = ivar_getTypeEncoding(ivar);
        if (type == NULL)
            continue;
        kind = kv_kind(type);
        if (kind == KVUnsupported)
            continue;
        found->via = KVViaIvar;
        found->kind = (uint8_t)kind;
        found->code = type[0];
        found->ivar = ivar;
        found->offset = ivar_getOffset(ivar);
        if (kind == KVObject)
            found->ownership = kv_ivar_ownership(cls, ivar);
        if (kind == KVStruct) {
            NSGetSizeAndAlignment(type, &found->size, NULL);
            found->type = kv_canonical_type(type);
            if (found->type == NULL)
                _NSRaise(NSMallocException, @"*** key-value coding: out of memory");
        }
        return YES;
    }
    return NO;
}

static void kv_find_collection(Class cls, const char *key, struct kv_collection *found)
{
    found->count = kv_class_selector(cls, "countOf", key, YES, NULL, "");
    found->objectAtIndex = kv_class_selector(cls, "objectIn", key, YES, NULL, "AtIndex:");
    found->objectsAtIndexes = kv_class_selector(cls, "", key, NO, NULL, "AtIndexes:");
    found->getRange = kv_class_selector(cls, "get", key, YES, NULL, ":range:");
    found->indexOfObject = kv_class_selector(cls, "indexIn", key, YES, NULL, "OfObject:");
    found->enumerator = kv_class_selector(cls, "enumeratorOf", key, YES, NULL, "");
    found->member = kv_class_selector(cls, "memberOf", key, YES, NULL, ":");
    found->insertObject = kv_class_selector(cls, "insertObject:in", key, YES, NULL, "AtIndex:");
    found->insertObjects = kv_class_selector(cls, "insert", key, YES, NULL, ":atIndexes:");
    found->removeObjectAtIndex =
        kv_class_selector(cls, "removeObjectFrom", key, YES, NULL, "AtIndex:");
    found->removeObjectsAtIndexes = kv_class_selector(cls, "remove", key, YES, NULL, "AtIndexes:");
    found->replaceObject =
        kv_class_selector(cls, "replaceObjectIn", key, YES, NULL, "AtIndex:withObject:");
    found->replaceObjects = kv_class_selector(cls, "replace", key, YES, "AtIndexes:with", ":");
    found->addObject = kv_class_selector(cls, "add", key, YES, NULL, "Object:");
    found->addSet = kv_class_selector(cls, "add", key, YES, NULL, ":");
    found->removeObject = kv_class_selector(cls, "remove", key, YES, NULL, "Object:");
    found->removeSet = kv_class_selector(cls, "remove", key, YES, NULL, ":");
    found->intersectSet = kv_class_selector(cls, "intersect", key, YES, NULL, ":");
    found->setSet = kv_class_selector(cls, "set", key, YES, NULL, ":");
}

/* The getter search of valueForKey:: an accessor method, then the collection accessors, then
   an instance variable. */
static void kv_search_getter(Class cls, const char *key, struct kv_access *found)
{
    if (kv_find_getter(cls, key, found))
        return;
    if (kv_class_selector(cls, "countOf", key, YES, NULL, "") != NULL) {
        struct kv_collection accessors;

        kv_find_collection(cls, key, &accessors);
        if (accessors.objectAtIndex != NULL || accessors.objectsAtIndexes != NULL) {
            found->via = KVViaCollection;
            found->family = accessors.indexOfObject != NULL ? KVFamilyOrderedSet : KVFamilyArray;
            return;
        }
        if (accessors.enumerator != NULL && accessors.member != NULL) {
            found->via = KVViaCollection;
            found->family = KVFamilySet;
            return;
        }
    }
    kv_find_ivar(cls, key, found);
}

static void kv_search_validator(Class cls, const char *key, struct kv_access *found)
{
    SEL const selector = kv_selector("validate", key, YES, ":error:");
    Method const method = selector != NULL ? class_getInstanceMethod(cls, selector) : NULL;

    if (method == NULL || method_getNumberOfArguments(method) != 4)
        return;
    found->via = KVViaMethod;
    found->selector = selector;
    found->imp = method_getImplementation(method);
}

static const struct kv_access kv_undefined = {.via = KVViaUndefined};

static void kv_access_free(struct kv_access *access)
{
    [access->signature release];
    if (access->via == KVViaIvar)
        free((void *)access->type);
    free(access);
}

/* Does the search for one part of a key and remembers the answer. A key that nothing is found
   for gets no entry: a class that answers any key in valueForUndefinedKey: would otherwise
   fill the table with every key it was ever asked. */
static const struct kv_access *kv_resolve(Class cls, NSString *key, NSUInteger hash, int part,
                                          struct kv_key **entry)
{
    struct kv_access found;
    struct kv_access *copy;
    const struct kv_access *expected = NULL;
    const char *const name = [key UTF8String];

    memset(&found, 0, sizeof found);
    if (name != NULL) {
        if (part == KVPartGetter)
            kv_search_getter(cls, name, &found);
        else if (part == KVPartValidator)
            kv_search_validator(cls, name, &found);
        else if (!kv_find_setter(cls, name, &found))
            kv_find_ivar(cls, name, &found);
    }
    if (found.via == KVViaUndefined) {
        if (*entry != NULL)
            atomic_compare_exchange_strong(&(*entry)->parts[part], &expected, &kv_undefined);
        return &kv_undefined;
    }
    copy = malloc(sizeof *copy);
    if (copy == NULL) {
        [found.signature release];
        if (found.via == KVViaIvar)
            free((void *)found.type);
        _NSRaise(NSMallocException, @"*** key-value coding: out of memory");
    }
    *copy = found;
    if (*entry == NULL) {
        @try {
            *entry = kv_key_intern(cls, key, hash);
        }
        @catch (id exception) {
            kv_access_free(copy);
            @throw;
        }
    }
    if (atomic_compare_exchange_strong(&(*entry)->parts[part], &expected, copy))
        return copy;
    /* Another thread did the same search first; its answer is the one everybody uses. */
    kv_access_free(copy);
    return expected;
}

/* One lookup in the table for the way to a key; the search runs only the first time. */
static inline const struct kv_access *kv_access_of(Class cls, NSString *key, int part,
                                                   struct kv_key **entry)
{
    NSUInteger const hash = kv_hash(cls, key);
    const struct kv_access *access = NULL;

    *entry = kv_key_find(cls, key, hash);
    if (*entry != NULL)
        access = atomic_load_explicit(&(*entry)->parts[part], memory_order_acquire);
    if (access == NULL)
        access = kv_resolve(cls, key, hash, part, entry);
    return access;
}

struct kv_key *kv_key_of_object(id object, NSString *key)
{
    Class const cls = object_getClass(object);
    NSUInteger const hash = kv_hash(cls, key);
    struct kv_key *const entry = kv_key_find(cls, key, hash);

    return entry != NULL ? entry : kv_key_intern(cls, key, hash);
}

static const struct kv_access *kv_key_part(struct kv_key *entry, int part)
{
    const struct kv_access *const access =
        atomic_load_explicit(&entry->parts[part], memory_order_acquire);

    if (access != NULL)
        return access;
    return kv_resolve(atomic_load_explicit(&entry->cls, memory_order_relaxed), entry->key,
                      entry->hash, part, &entry);
}

const struct kv_access *kv_key_getter(struct kv_key *entry)
{
    return kv_key_part(entry, KVPartGetter);
}

const struct kv_access *kv_key_setter(struct kv_key *entry)
{
    return kv_key_part(entry, KVPartSetter);
}

const struct kv_collection *kv_key_collection(struct kv_key *entry)
{
    const struct kv_collection *expected =
        atomic_load_explicit(&entry->collection, memory_order_acquire);
    struct kv_collection *found;
    const char *name;

    if (expected != NULL)
        return expected;
    found = calloc(1, sizeof *found);
    if (found == NULL)
        _NSRaise(NSMallocException, @"*** key-value coding: out of memory");
    /* A key without a UTF-8 form has no accessor: every selector stays NULL. */
    name = [entry->key UTF8String];
    if (name != NULL)
        kv_find_collection(atomic_load_explicit(&entry->cls, memory_order_relaxed), name, found);
    if (atomic_compare_exchange_strong(&entry->collection, &expected, found))
        return found;
    free(found);
    return expected;
}

#pragma mark Conversion between objects and values

/* How each number type is called, unboxed and boxed:
   X(kind, C type, conversion selector, its return type, NSNumber constructor, its argument type).
   The constructors are the ones macOS was measured to use (probe foundation/kvc, type-get). */
#define KV_NUMBERS(X)                                                                              \
    X(KVChar, char, charValue, char, numberWithChar:, char)                                        \
    X(KVUnsignedChar, unsigned char, unsignedCharValue, unsigned char, numberWithShort:, short)    \
    X(KVShort, short, shortValue, short, numberWithShort:, short)                                  \
    X(KVUnsignedShort, unsigned short, unsignedShortValue, unsigned short, numberWithInt:, int)    \
    X(KVInt, int, intValue, int, numberWithInt:, int)                                              \
    X(KVUnsignedInt, unsigned int, unsignedIntValue, unsigned int, numberWithLongLong:, long long) \
    X(KVLong, long, longLongValue, long long, numberWithLongLong:, long long)                      \
    X(KVUnsignedLong, unsigned long, unsignedLongLongValue, unsigned long long,                    \
      numberWithUnsignedLongLong:, unsigned long long)                                             \
    X(KVLongLong, long long, longLongValue, long long, numberWithLongLong:, long long)             \
    X(KVUnsignedLongLong, unsigned long long, unsignedLongLongValue, unsigned long long,           \
      numberWithUnsignedLongLong:, unsigned long long)                                             \
    X(KVFloat, float, floatValue, float, numberWithFloat:, float)                                  \
    X(KVDouble, double, doubleValue, double, numberWithDouble:, double)                            \
    X(KVBool, bool, boolValue, BOOL, numberWithBool:, BOOL)

/* The conversion selector is sent as a message: an object without it raises the runtime's
   unrecognized-selector exception, as on macOS. */
#define KV_UNBOX(value, cType, unboxName, unboxType)                                               \
    ((cType)((unboxType(*)(id, SEL))objc_msgSend)(value, @selector(unboxName)))

enum { KVStackBytes = 128 };

/* The bytes of a struct value, `size` of them, in `stack` or in autoreleased memory when they
   do not fit there.

   A value that holds fewer bytes than the destination is copied and the rest is zero; macOS
   accepts such a value without an exception (probe foundation/kvc, type-set-wrong
   range-into-rect and number-into-point). A value that holds more cannot be copied without
   writing past the destination, and raises NSInvalidArgumentException as -getValue:size: is
   documented to for a size that does not match. Open (entry "struct-size" of the probe
   requests): what macOS stores for the smaller value and what it does with the larger one. */
static void *kv_struct_bytes(id object, NSString *key, id value, NSUInteger size, char *stack)
{
    void *const bytes =
        size <= KVStackBytes ? (void *)stack : [[NSMutableData dataWithLength:size] mutableBytes];

    memset(bytes, 0, size);
    /* Something that is no NSValue gets -getValue: at once and raises for that selector. */
    if ([value respondsToSelector:@selector(objCType)]) {
        const char *const type =
            ((const char *(*)(id, SEL))objc_msgSend)(value, @selector(objCType));
        NSUInteger held = 0;

        NSGetSizeAndAlignment(type, &held, NULL);
        if (held > size)
            _NSRaise(NSInvalidArgumentException,
                     @"[<%s %p> setValue:forKey:]: a value of type %s (%lu bytes) does not fit "
                     @"the %lu bytes of the key %@.",
                     object_getClassName(object), (void *)object, type, (unsigned long)held,
                     (unsigned long)size, key);
    }
    ((void (*)(id, SEL, void *))objc_msgSend)(value, @selector(getValue:), bytes);
    return bytes;
}

#pragma mark Calling accessors

/* A getter is called through its implementation, cast to the function type of its return
   type, so each type comes back the way its calling convention returns it. A struct goes
   through NSInvocation, which knows where every struct is returned. */
static id kv_call_getter(id object, const struct kv_access *access)
{
    IMP const imp = access->imp;
    SEL const sel = access->selector;

    switch (access->kind) {
    case KVObject:
        return ((id(*)(id, SEL))imp)(object, sel);
    case KVVoid:
        ((void (*)(id, SEL))imp)(object, sel);
        return nil;
#define KV_CALL_GET(kindName, cType, unboxName, unboxType, boxName, boxType)                       \
    case kindName:                                                                                 \
        return [NSNumber boxName(boxType)((cType(*)(id, SEL))imp)(object, sel)];
        KV_NUMBERS(KV_CALL_GET)
#undef KV_CALL_GET
    case KVStruct: {
        NSInvocation *const invocation =
            [NSInvocation invocationWithMethodSignature:access->signature];
        char stack[KVStackBytes];
        void *const bytes = access->size <= KVStackBytes
                                ? (void *)stack
                                : [[NSMutableData dataWithLength:access->size] mutableBytes];

        memset(bytes, 0, access->size);
        [invocation setTarget:object];
        [invocation setSelector:sel];
        [invocation invoke];
        if (access->size != 0)
            [invocation getReturnValue:bytes];
        return [NSValue valueWithBytes:bytes objCType:access->type];
    }
    default:
        return nil;
    }
}

static void kv_call_setter(id object, NSString *key, const struct kv_access *access, id value)
{
    IMP const imp = access->imp;
    SEL const sel = access->selector;

    switch (access->kind) {
    case KVObject:
        ((void (*)(id, SEL, id))imp)(object, sel, value);
        return;
#define KV_CALL_SET(kindName, cType, unboxName, unboxType, boxName, boxType)                       \
    case kindName: {                                                                               \
        cType const converted = KV_UNBOX(value, cType, unboxName, unboxType);                      \
        ((void (*)(id, SEL, cType))imp)(object, sel, converted);                                   \
        return;                                                                                    \
    }
        KV_NUMBERS(KV_CALL_SET)
#undef KV_CALL_SET
    case KVStruct: {
        char stack[KVStackBytes];
        void *const bytes = kv_struct_bytes(object, key, value, access->size, stack);
        NSInvocation *const invocation =
            [NSInvocation invocationWithMethodSignature:access->signature];

        [invocation setTarget:object];
        [invocation setSelector:sel];
        [invocation setArgument:bytes atIndex:2];
        [invocation invoke];
        return;
    }
    default:
        return;
    }
}

#pragma mark Instance variables

id kv_read_object_ivar(id object, const struct kv_access *access)
{
    id *const slot = (id *)(void *)((char *)(void *)object + access->offset);
    id value;

    if (access->ownership == KVOwnWeak)
        return objc_loadWeak(slot);
    value = *slot;
    /* The caller gets a reference of its own, so the value outlives a later set of the key.
       An unretained variable may hold an object that is gone; it is handed over untouched. */
    return access->ownership == KVOwnUnretained ? value : [[value retain] autorelease];
}

/* The one place that stores into an object's instance variable directly. */
void kv_write_object_ivar(id object, const struct kv_access *access, id value)
{
    id *const slot = (id *)(void *)((char *)(void *)object + access->offset);

    switch (access->ownership) {
    case KVOwnWeak:
        objc_storeWeak(slot, value);
        return;
    case KVOwnStrong: {
        id const old = *slot;

        *slot = [value retain];
        [old release];
        return;
    }
    case KVOwnUnretained:
        *slot = value;
        return;
    default:
        /* The runtime knows whether the class is compiled with ARC: it retains where the
           class would, and stores an unretained variable as it is. */
        object_setIvarWithStrongDefault(object, access->ivar, value);
        return;
    }
}

static id kv_read_ivar(id object, const struct kv_access *access)
{
    const char *const address = (const char *)(void *)object + access->offset;

    switch (access->kind) {
    case KVObject:
        return kv_read_object_ivar(object, access);
#define KV_READ(kindName, cType, unboxName, unboxType, boxName, boxType)                           \
    case kindName: {                                                                               \
        cType stored;                                                                              \
        memcpy(&stored, address, sizeof stored);                                                   \
        return [NSNumber boxName(boxType) stored];                                                 \
    }
        KV_NUMBERS(KV_READ)
#undef KV_READ
    case KVStruct:
        return [NSValue valueWithBytes:address objCType:access->type];
    default:
        return nil;
    }
}

static void kv_write_ivar(id object, NSString *key, const struct kv_access *access, id value)
{
    char *const address = (char *)(void *)object + access->offset;

    switch (access->kind) {
    case KVObject:
        kv_write_object_ivar(object, access, value);
        return;
#define KV_WRITE(kindName, cType, unboxName, unboxType, boxName, boxType)                          \
    case kindName: {                                                                               \
        cType const converted = KV_UNBOX(value, cType, unboxName, unboxType);                      \
        memcpy(address, &converted, sizeof converted);                                             \
        return;                                                                                    \
    }
        KV_NUMBERS(KV_WRITE)
#undef KV_WRITE
    case KVStruct: {
        char stack[KVStackBytes];
        /* The variable is written only after the value gave its bytes, so a value that
           raises leaves it as it was. */
        const void *const bytes = kv_struct_bytes(object, key, value, access->size, stack);

        memcpy(address, bytes, access->size);
        return;
    }
    default:
        return;
    }
}

#pragma mark Keys

static void kv_raise_nil_key(id object, const char *method, const char *what)
    __attribute__((noreturn));

static void kv_raise_nil_key(id object, const char *method, const char *what)
{
    _NSRaise(NSInvalidArgumentException, @"*** -[%s %s]: attempt to %s a nil key",
             object_getClassName(object), method, what);
}

/* NSObject's valueForKey:. A collection also comes here for a key it does not treat itself. */
static id kv_value_for_key(id object, NSString *key)
{
    struct kv_key *entry;
    const struct kv_access *access;

    if (key == nil)
        kv_raise_nil_key(object, "valueForKey:", "retrieve a value for");
    access = kv_access_of(object_getClass(object), key, KVPartGetter, &entry);
    switch (access->via) {
    case KVViaMethod:
        return kv_call_getter(object, access);
    case KVViaCollection:
        return kv_collection_get_proxy(object, entry, access->family);
    case KVViaIvar:
        return kv_read_ivar(object, access);
    default:
        return [object valueForUndefinedKey:key];
    }
}

static void kv_set_value_for_key(id object, id value, NSString *key)
{
    struct kv_key *entry;
    const struct kv_access *access;

    if (key == nil)
        kv_raise_nil_key(object, "setValue:forKey:", "set a value for");
    access = kv_access_of(object_getClass(object), key, KVPartSetter, &entry);
    if (access->via == KVViaUndefined) {
        [object setValue:value forUndefinedKey:key];
        return;
    }
    if (value == nil && access->kind != KVObject) {
        [object setNilValueForKey:key];
        return;
    }
    if (access->via == KVViaMethod)
        kv_call_setter(object, key, access, value);
    else
        kv_write_ivar(object, key, access, value);
}

/* Open (entry "validate-empty-key" of the probe requests): a nil key is looked up as the empty
   key, so a method named validate:error: answers for it; macOS was measured only on a class
   without that method. */
static BOOL kv_validate(id object, id *ioValue, NSString *key, NSError **outError)
{
    struct kv_key *entry;
    const struct kv_access *const access =
        kv_access_of(object_getClass(object), key != nil ? key : @"", KVPartValidator, &entry);

    if (access->via != KVViaMethod)
        return YES;
    return ((BOOL(*)(id, SEL, id *, NSError **))access->imp)(object, access->selector, ioValue,
                                                             outError);
}

#pragma mark Key paths

/* A key path is its first key and the path after the first '.'; the rest is the business of
   the object the first key answers, which may be a collection with an operator or a class with
   a key-path method of its own. */
static BOOL kv_split_path(NSString *path, NSString **head, NSString **tail)
{
    NSRange const dot = [path rangeOfString:@"." options:NSLiteralSearch];

    if (dot.location == NSNotFound)
        return NO;
    *head = [path substringToIndex:dot.location];
    *tail = [path substringFromIndex:dot.location + 1];
    return YES;
}

static id kv_value_for_key_path(id object, NSString *keyPath)
{
    NSString *head, *tail;

    if (keyPath == nil)
        kv_raise_nil_key(object, "valueForKey:", "retrieve a value for");
    if (!kv_split_path(keyPath, &head, &tail))
        return [object valueForKey:keyPath];
    return [[object valueForKey:head] valueForKeyPath:tail];
}

#pragma mark Collection operators

/* The collection operators of valueForKeyPath:, as macOS 26.3 evaluates them (probe
   foundation/kvc, sections operator-* and container cases):

   valueForKey: and valueForKeyPath: on an array, set or ordered set whose key starts with '@'
   name an operator up to the first '.' and the key path applied to each member after it.
   @count answers the receiver's count whatever follows it; any other name without a following
   key path is an ordinary lookup of that name on the collection itself, as NSObject does it,
   which fails with the undefined-key exception when the collection has no such method. A
   dictionary answers @count with its count and raises the invalid-argument exception for any
   other operator that has a following key path.
   @sum, @avg, @min and @max work on arrays, sets and ordered sets; @unionOfObjects,
   @unionOfArrays and @unionOfSets on arrays only; @distinctUnionOfObjects,
   @distinctUnionOfArrays and @distinctUnionOfSets on arrays and sets, not ordered sets. An
   operator the receiver's class does not implement raises NSInvalidArgumentException with
   "[<Class address> valueForKeyPath:]: this class does not implement the <name> operation."

   @sum and @avg are NSDecimalNumber arithmetic over [value decimalValue] of each member's
   key-path value; nil values are skipped, @avg divides by the receiver's full count, an
   empty @sum is zero and an empty @avg, @min or @max is nil. @min and @max keep the first
   of equal values and compare with compare:, so dates, strings and a program's own classes
   work, and a value that cannot be compared raises from compare: itself. Unions gather each
   member's value; the distinct ones accumulate in an NSMutableSet and answer
   [set allObjects] for an array receiver or the mutable set itself for a set receiver; the
   plain ones answer the NSMutableArray they accumulated into. @unionOfArrays adds members'
   values with -addObjectsFromArray:, @unionOfSets the same into its array, and
   @distinctUnionOfSets merges them with -unionSet:, so a member of the wrong kind raises that
   method's NSInvalidArgumentException. */

enum {
    KVOpCount,
    KVOpSum,
    KVOpAvg,
    KVOpMin,
    KVOpMax,
    KVOpUnionOfObjects,
    KVOpDistinctUnionOfObjects,
    KVOpUnionOfArrays,
    KVOpDistinctUnionOfArrays,
    KVOpUnionOfSets,
    KVOpDistinctUnionOfSets,
    KVOpUnknown,
};

/* Open (entry "operator-by-category" of the probe requests): whether macOS finds an operator
   a program adds in a category of its own; here the list is closed. */
static const struct {
    const char *name;
    int op;
    BOOL arrays;
    BOOL sets;
    BOOL orderedSets;
} kv_operators[] = {
    {"count", KVOpCount, YES, YES, YES},
    {"sum", KVOpSum, YES, YES, YES},
    {"avg", KVOpAvg, YES, YES, YES},
    {"min", KVOpMin, YES, YES, YES},
    {"max", KVOpMax, YES, YES, YES},
    {"unionOfObjects", KVOpUnionOfObjects, YES, NO, NO},
    {"distinctUnionOfObjects", KVOpDistinctUnionOfObjects, YES, YES, NO},
    {"unionOfArrays", KVOpUnionOfArrays, YES, NO, NO},
    {"distinctUnionOfArrays", KVOpDistinctUnionOfArrays, YES, YES, NO},
    {"unionOfSets", KVOpUnionOfSets, YES, NO, NO},
    {"distinctUnionOfSets", KVOpDistinctUnionOfSets, YES, YES, NO},
};

/* A number and a string both answer -decimalValue; the declaration on NSNumber gives the
   compiler the return convention of an NSDecimal. */
static NSDecimal kv_decimal_of(id value)
{
    return [(NSNumber *)value decimalValue];
}

/* Sums are NSDecimal arithmetic rather than -decimalNumberByAdding: because macOS's sums
   propagate a NaN operand to a NaN result instead of raising NSDecimalNumberOverflowException. */
static NSDecimal kv_decimal_sum(id collection, NSString *rest)
{
    NSDecimal total = [[NSDecimalNumber zero] decimalValue];

    for (id member in collection) {
        id const value = [member valueForKeyPath:rest];
        NSDecimal piece, sum;

        if (value == nil)
            continue;
        piece = kv_decimal_of(value);
        NSDecimalAdd(&sum, &total, &piece, NSRoundPlain);
        total = sum;
    }
    return total;
}

static id kv_distinct_result(id collection, NSMutableSet *values)
{
    return [collection isKindOfClass:[NSArray class]] ? [values allObjects] : values;
}

static id kv_evaluate_operator(id collection, int op, NSString *rest)
{
    switch (op) {
    case KVOpCount:
        return [NSNumber numberWithUnsignedInteger:[collection count]];
    case KVOpSum:
        return [NSDecimalNumber decimalNumberWithDecimal:kv_decimal_sum(collection, rest)];
    case KVOpAvg: {
        NSUInteger const count = [collection count];
        NSDecimal total, divisor, quotient;

        if (count == 0)
            return nil;
        total = kv_decimal_sum(collection, rest);
        divisor = kv_decimal_of([NSNumber numberWithUnsignedInteger:count]);
        NSDecimalDivide(&quotient, &total, &divisor, NSRoundPlain);
        return [NSDecimalNumber decimalNumberWithDecimal:quotient];
    }
    case KVOpMin:
    case KVOpMax: {
        id best = nil;

        for (id member in collection) {
            id const value = [member valueForKeyPath:rest];
            NSComparisonResult order;

            if (value == nil)
                continue;
            if (best == nil) {
                best = value;
                continue;
            }
            order = ((NSComparisonResult(*)(id, SEL, id))objc_msgSend)(best, @selector(compare:),
                                                                       value);
            if ((op == KVOpMin && order == NSOrderedDescending) ||
                (op == KVOpMax && order == NSOrderedAscending))
                best = value;
        }
        return best;
    }
    case KVOpUnionOfObjects: {
        NSMutableArray *const values = [NSMutableArray array];

        for (id member in collection) {
            id const value = [member valueForKeyPath:rest];

            if (value != nil)
                [values addObject:value];
        }
        return values;
    }
    case KVOpDistinctUnionOfObjects: {
        NSMutableSet *const values = [NSMutableSet set];

        for (id member in collection) {
            id const value = [member valueForKeyPath:rest];

            if (value != nil)
                [values addObject:value];
        }
        return kv_distinct_result(collection, values);
    }
    case KVOpUnionOfArrays:
    case KVOpUnionOfSets: {
        NSMutableArray *const values = [NSMutableArray array];

        for (id member in collection) {
            id const value = [member valueForKeyPath:rest];

            if (value != nil)
                [values addObjectsFromArray:value];
        }
        return values;
    }
    case KVOpDistinctUnionOfArrays: {
        NSMutableSet *const values = [NSMutableSet set];

        for (id member in collection) {
            id const value = [member valueForKeyPath:rest];

            if (value != nil)
                [values addObjectsFromArray:value];
        }
        return kv_distinct_result(collection, values);
    }
    case KVOpDistinctUnionOfSets: {
        NSMutableSet *const values = [NSMutableSet set];

        for (id member in collection) {
            id const value = [member valueForKeyPath:rest];

            if (value != nil)
                [values unionSet:value];
        }
        return kv_distinct_result(collection, values);
    }
    default:
        return nil;
    }
}

/* Called for a key or key path that starts with '@' on a collection. */
static id kv_collection_value_for_key_path(id collection, NSString *keyPath)
{
    NSString *name = [keyPath substringFromIndex:1];
    NSString *rest = nil;
    BOOL const path = kv_split_path(name, &name, &rest);
    BOOL const isArray = [collection isKindOfClass:[NSArray class]];
    BOOL const isSet = [collection isKindOfClass:[NSSet class]];
    BOOL const isOrderedSet = [collection isKindOfClass:[NSOrderedSet class]];
    BOOL supported = NO;
    int op = KVOpUnknown;
    const char *bytes;

    if ([name isEqualToString:@"count"])
        return [NSNumber numberWithUnsignedInteger:[collection count]];
    /* Open (entry "at-name-without-path" of the probe requests): macOS was measured with names
       the collection has no method for, and with @allKeys on a dictionary's valueForKey:. */
    if (!path)
        return kv_value_for_key(collection, name);
    bytes = [name UTF8String];
    if (bytes != NULL) {
        for (size_t i = 0; i < sizeof kv_operators / sizeof kv_operators[0]; i++) {
            if (strcmp(bytes, kv_operators[i].name) != 0)
                continue;
            op = kv_operators[i].op;
            supported = (isArray && kv_operators[i].arrays) || (isSet && kv_operators[i].sets) ||
                        (isOrderedSet && kv_operators[i].orderedSets);
            break;
        }
    }
    if (!supported)
        _NSRaise(NSInvalidArgumentException,
                 @"[<%s %p> valueForKeyPath:]: this class does not implement the %@ operation.",
                 object_getClassName(collection), (void *)collection, name);
    return kv_evaluate_operator(collection, op, rest);
}

#pragma mark Undefined keys

/* Both undefined-key methods raise the same exception, whose userInfo names the receiver and the
   key as macOS's does. */
static id kv_raise_undefined(id object, NSString *selectorName, NSString *key)
    __attribute__((noreturn));

static id kv_raise_undefined(id object, NSString *selectorName, NSString *key)
{
    NSString *reason = [NSString
        stringWithFormat:@"[<%s %p> %@:]: this class is not key value coding-compliant for the "
                         @"key %@.",
                         object_getClassName(object), (void *)object, selectorName, key];
    NSDictionary *info =
        [NSDictionary dictionaryWithObjectsAndKeys:object, NSTargetObjectUserInfoKey, key,
                                                   NSUnknownUserInfoKey, nil];
    @throw [NSException exceptionWithName:NSUndefinedKeyException reason:reason userInfo:info];
}

#pragma mark NSObject

@implementation NSObject (NSKeyValueCoding)

+ (BOOL)accessInstanceVariablesDirectly
{
    return YES;
}

- (id)valueForKey:(NSString *)key
{
    return kv_value_for_key(self, key);
}

- (void)setValue:(id)value forKey:(NSString *)key
{
    kv_set_value_for_key(self, value, key);
}

- (id)valueForKeyPath:(NSString *)keyPath
{
    return kv_value_for_key_path(self, keyPath);
}

- (void)setValue:(id)value forKeyPath:(NSString *)keyPath
{
    NSString *head, *tail;

    if (keyPath == nil)
        kv_raise_nil_key(self, "setValue:forKey:", "set a value for");
    if (!kv_split_path(keyPath, &head, &tail)) {
        [self setValue:value forKey:keyPath];
        return;
    }
    [[self valueForKey:head] setValue:value forKeyPath:tail];
}

- (id)valueForUndefinedKey:(NSString *)key
{
    return kv_raise_undefined(self, @"valueForUndefinedKey", key);
}

- (void)setValue:(id)value forUndefinedKey:(NSString *)key
{
    (void)value;
    kv_raise_undefined(self, @"setValue:forUndefinedKey", key);
}

- (void)setNilValueForKey:(NSString *)key
{
    _NSRaise(NSInvalidArgumentException,
             @"[<%s %p> setNilValueForKey]: could not set nil as the value for the key %@.",
             object_getClassName(self), (void *)self, key);
}

- (NSDictionary *)dictionaryWithValuesForKeys:(NSArray *)keys
{
    NSUInteger count = [keys count];
    NSMutableDictionary *values = [NSMutableDictionary dictionaryWithCapacity:count];

    for (NSUInteger i = 0; i < count; i++) {
        NSString *key = [keys objectAtIndex:i];
        id value = [self valueForKey:key];
        [values setObject:value == nil ? [NSNull null] : value forKey:key];
    }
    return [[values copy] autorelease];
}

- (void)setValuesForKeysWithDictionary:(NSDictionary *)keyedValues
{
    for (NSString *key in keyedValues) {
        id value = [keyedValues objectForKey:key];

        [self setValue:value == [NSNull null] ? nil : value forKey:key];
    }
}

- (BOOL)validateValue:(id *)ioValue forKey:(NSString *)inKey error:(NSError **)outError
{
    return kv_validate(self, ioValue, inKey, outError);
}

- (BOOL)validateValue:(id *)ioValue forKeyPath:(NSString *)inKeyPath error:(NSError **)outError
{
    NSString *head, *tail;

    if (inKeyPath == nil)
        kv_raise_nil_key(self, "valueForKey:", "retrieve a value for");
    if (!kv_split_path(inKeyPath, &head, &tail))
        return [self validateValue:ioValue forKey:inKeyPath error:outError];
    return [[self valueForKey:head] validateValue:ioValue forKeyPath:tail error:outError];
}

- (NSMutableArray *)mutableArrayValueForKey:(NSString *)key
{
    if (key == nil)
        kv_raise_nil_key(self, "mutableArrayValueForKey:", "retrieve a value for");
    return kv_mutable_proxy(self, key, KVFamilyMutableArray);
}

- (NSMutableSet *)mutableSetValueForKey:(NSString *)key
{
    if (key == nil)
        kv_raise_nil_key(self, "mutableSetValueForKey:", "retrieve a value for");
    return kv_mutable_proxy(self, key, KVFamilyMutableSet);
}

- (NSMutableOrderedSet *)mutableOrderedSetValueForKey:(NSString *)key
{
    if (key == nil)
        kv_raise_nil_key(self, "mutableOrderedSetValueForKey:", "retrieve a value for");
    return kv_mutable_proxy(self, key, KVFamilyMutableOrderedSet);
}

- (NSMutableArray *)mutableArrayValueForKeyPath:(NSString *)keyPath
{
    NSString *head, *tail;

    if (keyPath == nil)
        kv_raise_nil_key(self, "mutableArrayValueForKeyPath:", "retrieve a value for");
    if (!kv_split_path(keyPath, &head, &tail))
        return [self mutableArrayValueForKey:keyPath];
    return [[self valueForKey:head] mutableArrayValueForKeyPath:tail];
}

- (NSMutableSet *)mutableSetValueForKeyPath:(NSString *)keyPath
{
    NSString *head, *tail;

    if (keyPath == nil)
        kv_raise_nil_key(self, "mutableSetValueForKeyPath:", "retrieve a value for");
    if (!kv_split_path(keyPath, &head, &tail))
        return [self mutableSetValueForKey:keyPath];
    return [[self valueForKey:head] mutableSetValueForKeyPath:tail];
}

- (NSMutableOrderedSet *)mutableOrderedSetValueForKeyPath:(NSString *)keyPath
{
    NSString *head, *tail;

    if (keyPath == nil)
        kv_raise_nil_key(self, "mutableOrderedSetValueForKeyPath:", "retrieve a value for");
    if (!kv_split_path(keyPath, &head, &tail))
        return [self mutableOrderedSetValueForKey:keyPath];
    return [[self valueForKey:head] mutableOrderedSetValueForKeyPath:tail];
}

@end

#pragma mark Collections

/* The collection classes' side of key-value coding: an '@' key or key path is an operator,
   anything else maps valueForKey: over the members (CoreFoundation's own methods do the
   same for plain keys; these categories replace them so the operator keys reach the code
   above). Arrays and ordered sets keep NSNull for members whose value is nil; sets leave
   those members out. */

@implementation NSArray (NSKeyValueCodingCollections)

- (id)valueForKey:(NSString *)key
{
    NSMutableArray *values;

    if (key != nil && [key hasPrefix:@"@"])
        return kv_collection_value_for_key_path(self, key);
    values = [NSMutableArray arrayWithCapacity:[self count]];
    for (id object in self) {
        id value = [object valueForKey:key];

        [values addObject:value == nil ? [NSNull null] : value];
    }
    return [[values copy] autorelease];
}

- (id)valueForKeyPath:(NSString *)keyPath
{
    if (keyPath != nil && [keyPath hasPrefix:@"@"])
        return kv_collection_value_for_key_path(self, keyPath);
    return kv_value_for_key_path(self, keyPath);
}

@end

@implementation NSSet (NSKeyValueCodingCollections)

- (id)valueForKey:(NSString *)key
{
    NSMutableSet *values;

    if (key != nil && [key hasPrefix:@"@"])
        return kv_collection_value_for_key_path(self, key);
    values = [NSMutableSet set];
    for (id object in self) {
        id value = [object valueForKey:key];

        if (value != nil)
            [values addObject:value];
    }
    return [[values copy] autorelease];
}

- (id)valueForKeyPath:(NSString *)keyPath
{
    if (keyPath != nil && [keyPath hasPrefix:@"@"])
        return kv_collection_value_for_key_path(self, keyPath);
    return kv_value_for_key_path(self, keyPath);
}

@end

@implementation NSOrderedSet (NSKeyValueCodingCollections)

- (id)valueForKey:(NSString *)key
{
    NSMutableOrderedSet *values;

    if (key != nil && [key hasPrefix:@"@"])
        return kv_collection_value_for_key_path(self, key);
    values = [[[NSMutableOrderedSet alloc] init] autorelease];
    for (id object in self) {
        id value = [object valueForKey:key];

        if (value != nil)
            [values addObject:value];
    }
    return [[values copy] autorelease];
}

- (id)valueForKeyPath:(NSString *)keyPath
{
    if (keyPath != nil && [keyPath hasPrefix:@"@"])
        return kv_collection_value_for_key_path(self, keyPath);
    return kv_value_for_key_path(self, keyPath);
}

@end

@implementation NSDictionary (NSKeyValueCodingCollections)

- (id)valueForKeyPath:(NSString *)keyPath
{
    if (keyPath != nil && [keyPath hasPrefix:@"@"])
        return kv_collection_value_for_key_path(self, keyPath);
    return kv_value_for_key_path(self, keyPath);
}

@end
