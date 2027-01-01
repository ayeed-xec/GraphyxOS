/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef FOUNDATION_NSKEYVALUEPROXY_H
#define FOUNDATION_NSKEYVALUEPROXY_H

#include <Foundation/NSKeyValueCoding.h>
#include <Foundation/NSMethodSignature.h>
#include <objc/runtime.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>

/* What NSKeyValueCoding.m and NSKeyValueProxy.m share: the cached answer to "how does this class
   reach this key", and the proxies built on it. Nothing here is visible outside Foundation. */
#pragma GCC visibility push(hidden)

/* The type of a value key-value coding can carry. */
typedef enum {
    KVUnsupported = 0,
    KVObject,
    KVChar,
    KVUnsignedChar,
    KVShort,
    KVUnsignedShort,
    KVInt,
    KVUnsignedInt,
    KVLong,
    KVUnsignedLong,
    KVLongLong,
    KVUnsignedLongLong,
    KVFloat,
    KVDouble,
    KVBool,
    KVStruct,
    /* A getter that returns nothing: it is called and the value is nil. */
    KVVoid,
} KVKind;

/* Where the value of a key is. */
enum {
    KVViaUndefined = 0,
    KVViaMethod,
    /* countOf<Key> and its companions: valueForKey: answers a collection proxy. */
    KVViaCollection,
    KVViaIvar,
};

/* Who owns the object in an instance variable. */
enum {
    KVOwnStrong = 0,
    KVOwnWeak,
    KVOwnUnretained,
    /* The class has no strong layout, so it is compiled without ARC or it has no strong instance
       variable at all; only the runtime can tell which, and it is asked when a value is set. */
    KVOwnRuntime,
};

/* The kind of collection a proxy stands for. The first three are what valueForKey: answers. */
enum {
    KVFamilyArray = 0,
    KVFamilySet,
    KVFamilyOrderedSet,
    KVFamilyMutableArray,
    KVFamilyMutableSet,
    KVFamilyMutableOrderedSet,
    KVFamilyCount,
};

/* One resolved way to a key: found once, never changed afterwards. */
struct kv_access {
    uint8_t via;
    uint8_t kind;
    uint8_t ownership;
    uint8_t family;
    /* The first character of the type encoding. */
    char code;
    SEL selector;
    IMP imp;
    Ivar ivar;
    ptrdiff_t offset;
    /* The size and the encoding without field names, for a struct. */
    NSUInteger size;
    const char *type;
    NSMethodSignature *signature;
};

/* The collection accessors of a key, each NULL when the class does not have it. */
struct kv_collection {
    SEL count;
    SEL objectAtIndex;
    SEL objectsAtIndexes;
    SEL getRange;
    SEL indexOfObject;
    SEL enumerator;
    SEL member;
    SEL insertObject;
    SEL insertObjects;
    SEL removeObjectAtIndex;
    SEL removeObjectsAtIndexes;
    SEL replaceObject;
    SEL replaceObjects;
    SEL addObject;
    SEL addSet;
    SEL removeObject;
    SEL removeSet;
    SEL intersectSet;
    SEL setSet;
};

enum { KVPartGetter = 0, KVPartSetter, KVPartValidator, KVPartCount };

/* What is known about one key of one class. An entry is made once and lives as long as the
   process; its parts are filled in when they are first asked for. */
struct kv_key {
    _Atomic(Class) cls;
    NSString *key;
    NSUInteger hash;
    _Atomic(const struct kv_access *) parts[KVPartCount];
    _Atomic(const struct kv_collection *) collection;
};

/* The entry of the object's class for the key; it is made when there is none yet. */
struct kv_key *kv_key_of_object(id object, NSString *key);
const struct kv_access *kv_key_getter(struct kv_key *entry);
const struct kv_access *kv_key_setter(struct kv_key *entry);
const struct kv_collection *kv_key_collection(struct kv_key *entry);

/* Forgets what is known about a class that is going away, so that another class at the same
   address does not inherit it. */
void kv_forget_class(Class cls);

/* Reads and writes an object instance variable as its owner would. */
id kv_read_object_ivar(id object, const struct kv_access *access);
void kv_write_object_ivar(id object, const struct kv_access *access, id value);

/* The proxy valueForKey: answers for a key with collection accessors, and the ones of the
   mutable...ValueForKey: methods. While a proxy is alive the same one is answered again; it
   retains the object and the object does not know about it. */
id kv_collection_get_proxy(id object, struct kv_key *entry, int family);
id kv_mutable_proxy(id object, NSString *key, int family);

#pragma GCC visibility pop

#endif
