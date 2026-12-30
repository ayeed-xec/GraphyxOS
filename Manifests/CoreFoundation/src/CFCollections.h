/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * What the collection classes of CoreFoundation have in common. CFBridgedClasses.h has the
 * messages that CoreFoundation's functions send to them; here are those that the classes send
 * each other, and the helpers of CFCollections.m. Foundation's headers are the public ones.
 */

#ifndef CFCollections_h
#define CFCollections_h

#include "CoreFoundation_Prefix.h"

#include "CFBasicHash.h"
#include "CFInternal.h"
#include "CFRuntime_Internal.h"

/* The storage of these classes is CoreFoundation's own, which the compiler cannot know. */
#pragma clang diagnostic ignored "-Wbridge-cast"
#pragma clang diagnostic ignored "-Wcast-function-type-mismatch"
/* The methods of the public classes are in the categories of this header. */
#pragma clang diagnostic ignored "-Wincomplete-implementation"
#pragma clang diagnostic ignored "-Wobjc-protocol-method-implementation"
/* An initializer of a class cluster gives an object of another class. */
#pragma clang diagnostic ignored "-Wobjc-designated-initializers"

typedef signed long NSComparisonResult;
typedef NSComparisonResult (^NSComparator)(id first, id second);
typedef NSComparisonResult (*NSComparisonFunction)(id first, id second, void *context);

typedef NSUInteger NSEnumerationOptions;
enum { NSEnumerationConcurrent = 1, NSEnumerationReverse = 2 };

typedef NSUInteger NSSortOptions;
enum { NSSortConcurrent = 1, NSSortStable = 16 };

typedef NSUInteger NSBinarySearchingOptions;
enum {
    NSBinarySearchingFirstEqual = 1 << 8,
    NSBinarySearchingLastEqual = 1 << 9,
    NSBinarySearchingInsertionIndex = 1 << 10
};

enum { NSNotFound = NSIntegerMax };

static inline NSUInteger NSMaxRange(NSRange range)
{
    return range.location + range.length;
}

@class NSEnumerator, NSOrderedSet;

#pragma mark Classes

@interface NSEnumerator : NSObject <NSFastEnumeration>
- (id)nextObject;
- (NSArray *)allObjects;
@end

@interface NSOrderedSet : NSObject <NSCopying, NSMutableCopying, NSFastEnumeration>
- (id)initWithObjects:(id const *)objects count:(NSUInteger)count;
- (id)initWithOrderedSet:(NSOrderedSet *)other range:(NSRange)range copyItems:(BOOL)copy;
- (id)initWithArray:(NSArray *)array range:(NSRange)range copyItems:(BOOL)copy;
- (id)initWithSet:(NSSet *)set copyItems:(BOOL)copy;
- (NSUInteger)count;
- (id)objectAtIndex:(NSUInteger)index;
- (NSUInteger)indexOfObject:(id)object;
- (BOOL)containsObject:(id)object;
- (void)getObjects:(id *)objects range:(NSRange)range;
- (BOOL)isEqualToOrderedSet:(NSOrderedSet *)other;
- (void)enumerateObjectsWithOptions:(NSEnumerationOptions)options
                         usingBlock:(void (^)(id object, NSUInteger index, BOOL *stop))block;
- (NSString *)descriptionWithLocale:(id)locale indent:(NSUInteger)level;
@end

@interface NSMutableOrderedSet : NSOrderedSet
- (id)initWithCapacity:(NSUInteger)capacity;
- (void)insertObject:(id)object atIndex:(NSUInteger)index;
- (void)removeObjectAtIndex:(NSUInteger)index;
- (void)replaceObjectAtIndex:(NSUInteger)index withObject:(id)object;
- (void)addObject:(id)object;
- (void)removeObject:(id)object;
- (void)removeObjectsInRange:(NSRange)range;
- (void)removeAllObjects;
- (void)replaceObjectsInRange:(NSRange)range
                  withObjects:(id const *)objects
                        count:(NSUInteger)count;
- (void)sortRange:(NSRange)range
            options:(NSSortOptions)options
    usingComparator:(NSComparator)comparator;
@end

@interface NSObject (CFCollections)
- (id)copyWithZone:(struct _NSZone *)zone;
- (NSString *)descriptionWithLocale:(id)locale;
- (NSString *)descriptionWithLocale:(id)locale indent:(NSUInteger)level;
@end

/* Foundation's key-value coding is of phase F2; until then only collections have it. */
@interface NSObject (CFKeyValueCoding)
- (id)valueForKey:(NSString *)key;
- (void)setValue:(id)value forKey:(NSString *)key;
@end

@interface NSArray (CFCollections)
+ (id)array;
+ (id)arrayWithObjects:(id const *)objects count:(NSUInteger)count;
- (id)initWithObjects:(id const *)objects count:(NSUInteger)count;
- (void)getObjects:(id *)objects;
- (id)objectAtIndexedSubscript:(NSUInteger)index;
- (id)firstObject;
- (id)lastObject;
- (BOOL)containsObject:(id)object;
- (BOOL)isEqualToArray:(NSArray *)other;
- (NSUInteger)indexOfObject:(id)object;
- (NSUInteger)indexOfObject:(id)object inRange:(NSRange)range;
- (NSUInteger)indexOfObjectIdenticalTo:(id)object;
- (NSUInteger)indexOfObjectIdenticalTo:(id)object inRange:(NSRange)range;
- (NSEnumerator *)objectEnumerator;
- (NSEnumerator *)reverseObjectEnumerator;
- (void)enumerateObjectsWithOptions:(NSEnumerationOptions)options
                         usingBlock:(void (^)(id object, NSUInteger index, BOOL *stop))block;
/* The objects if they are in one block of memory, which stays until the array changes, else NULL.
 */
- (id const *)__contiguousObjects;
/* The word that counts the changes, NULL if there is none. */
- (unsigned long const *)__mutations;
- (NSArray *)sortedArrayWithOptions:(NSSortOptions)options usingComparator:(NSComparator)comparator;
- (NSString *)descriptionWithLocale:(id)locale indent:(NSUInteger)level;
@end

@interface NSMutableArray (CFCollections)
- (id)initWithCapacity:(NSUInteger)capacity;
- (void)removeLastObject;
- (void)replaceObjectAtIndex:(NSUInteger)index withObject:(id)object;
- (void)removeObjectsInRange:(NSRange)range;
- (void)removeObject:(id)object inRange:(NSRange)range;
- (void)removeObjectIdenticalTo:(id)object inRange:(NSRange)range;
- (void)sortWithOptions:(NSSortOptions)options usingComparator:(NSComparator)comparator;
@end

@interface NSDictionary (CFCollections)
- (id)initWithObjects:(id const *)objects forKeys:(id const *)keys count:(NSUInteger)count;
- (id)initWithDictionary:(NSDictionary *)other copyItems:(BOOL)copy;
- (id)objectForKeyedSubscript:(id)key;
- (NSEnumerator *)keyEnumerator;
- (NSEnumerator *)objectEnumerator;
- (NSArray *)allKeys;
- (NSArray *)allValues;
- (BOOL)isEqualToDictionary:(NSDictionary *)other;
- (void)getObjects:(id *)objects andKeys:(id *)keys count:(NSUInteger)count;
- (void)enumerateKeysAndObjectsUsingBlock:(void (^)(id key, id object, BOOL *stop))block;
- (NSArray *)keysSortedByValueWithOptions:(NSSortOptions)options
                          usingComparator:(NSComparator)comparator;
- (NSSet *)keysOfEntriesWithOptions:(NSEnumerationOptions)options
                        passingTest:(BOOL (^)(id key, id object, BOOL *stop))predicate;
- (NSString *)descriptionWithLocale:(id)locale indent:(NSUInteger)level;
@end

@interface NSMutableDictionary (CFCollections)
- (id)initWithCapacity:(NSUInteger)capacity;
- (void)setObject:(id)object forKey:(id)key;
- (void)addEntriesFromDictionary:(NSDictionary *)other;
@end

@interface NSSet (CFCollections)
+ (id)setWithArray:(NSArray *)array;
- (id)initWithObjects:(id const *)objects count:(NSUInteger)count;
- (NSArray *)allObjects;
- (id)anyObject;
- (NSEnumerator *)objectEnumerator;
- (BOOL)isEqualToSet:(NSSet *)other;
- (BOOL)isSubsetOfSet:(NSSet *)other;
- (BOOL)intersectsSet:(NSSet *)other;
- (void)enumerateObjectsWithOptions:(NSEnumerationOptions)options
                         usingBlock:(void (^)(id object, BOOL *stop))block;
- (NSSet *)objectsWithOptions:(NSEnumerationOptions)options
                  passingTest:(BOOL (^)(id object, BOOL *stop))predicate;
@end

@interface NSMutableSet (CFCollections)
- (id)initWithCapacity:(NSUInteger)capacity;
- (void)minusSet:(NSSet *)other;
- (void)unionSet:(NSSet *)other;
- (void)intersectSet:(NSSet *)other;
@end

#pragma mark Storage of CoreFoundation's own

CF_PRIVATE Boolean _CFArrayTryReserve(CFMutableArrayRef array, CFIndex count);
CF_PRIVATE Boolean _CFArrayTryReplaceValues(CFMutableArrayRef array, CFRange range,
                                            const void **values, CFIndex count);
CF_PRIVATE void _CFArrayRemoveAllValues(CFMutableArrayRef array);
CF_PRIVATE void _CFArrayArrangeValues(CFMutableArrayRef array, const void **values, CFIndex count,
                                      const void **gone, CFIndex goneCount);
CF_PRIVATE Boolean _CFArrayIsMutable(CFArrayRef array);
CF_PRIVATE Boolean _CFArrayHoldsObjects(CFArrayRef array);
CF_PRIVATE Boolean _CFArrayValuesAreEqual(CFArrayRef array, const void *value1, const void *value2);
CF_PRIVATE const void **_CFArrayGetValuesPtr(CFArrayRef array);
CF_PRIVATE unsigned long *_CFArrayGetMutationsPtr(CFArrayRef array);
CF_PRIVATE CFIndex _CFNonObjCArrayGetCount(CFArrayRef array);
CF_PRIVATE Boolean _CFTrySortValues(CFIndex *values, CFIndex count, CFOptionFlags options,
                                    CFComparisonResult (^compare)(CFIndex, CFIndex));

/* Gives an object of a CoreFoundation type the class whose methods it is to have. */
CF_INLINE id __CFAsObjectOf(CFTypeRef object, Class class)
{
    if (object != NULL)
        ((CFRuntimeBase *)object)->_cfisa = (uintptr_t) class;
    return (id)object;
}

#pragma mark Reference counts

extern CFTypeRef _CFNonObjCRetain(CFTypeRef cf);
extern CFIndex _CFNonObjCGetRetainCount(CFTypeRef cf);
extern void _CFNonObjCRelease(CFTypeRef cf);
extern Boolean _CFNonObjCEqual(CFTypeRef cf1, CFTypeRef cf2);
extern CFTypeRef _CFTryRetain(CFTypeRef cf);
extern Boolean _CFIsDeallocating(CFTypeRef cf);

/* The methods of an object whose references CFRuntime.c counts. */
#define CF_STORAGE_LIFECYCLE(classTypeID)                                                          \
    -(id)retain                                                                                    \
    {                                                                                              \
        return (id)_CFNonObjCRetain((CFTypeRef)self);                                              \
    }                                                                                              \
    -(oneway void)release                                                                          \
    {                                                                                              \
        _CFNonObjCRelease((CFTypeRef)self);                                                        \
    }                                                                                              \
    -(NSUInteger)retainCount                                                                       \
    {                                                                                              \
        return (NSUInteger)_CFNonObjCGetRetainCount((CFTypeRef)self);                              \
    }                                                                                              \
    -(BOOL)_tryRetain                                                                              \
    {                                                                                              \
        return _CFTryRetain((CFTypeRef)self) != NULL;                                              \
    }                                                                                              \
    -(BOOL)_isDeallocating                                                                         \
    {                                                                                              \
        return _CFIsDeallocating((CFTypeRef)self);                                                 \
    }                                                                                              \
    -(BOOL)allowsWeakReference                                                                     \
    {                                                                                              \
        return !_CFIsDeallocating((CFTypeRef)self);                                                \
    }                                                                                              \
    -(BOOL)retainWeakReference                                                                     \
    {                                                                                              \
        return _CFTryRetain((CFTypeRef)self) != NULL;                                              \
    }                                                                                              \
    -(CFTypeID)_cfTypeID                                                                           \
    {                                                                                              \
        return (classTypeID);                                                                      \
    }

/* The methods of an object that the process has once and keeps. */
#define CF_STATIC_LIFECYCLE                                                                        \
    -(id)retain                                                                                    \
    {                                                                                              \
        return self;                                                                               \
    }                                                                                              \
    -(oneway void)release{} - (id)autorelease                                                      \
    {                                                                                              \
        return self;                                                                               \
    }                                                                                              \
    -(NSUInteger)retainCount                                                                       \
    {                                                                                              \
        return NSUIntegerMax;                                                                      \
    }                                                                                              \
    -(BOOL)_tryRetain                                                                              \
    {                                                                                              \
        return YES;                                                                                \
    }                                                                                              \
    -(BOOL)_isDeallocating                                                                         \
    {                                                                                              \
        return NO;                                                                                 \
    }                                                                                              \
    -(BOOL)allowsWeakReference                                                                     \
    {                                                                                              \
        return YES;                                                                                \
    }                                                                                              \
    -(BOOL)retainWeakReference                                                                     \
    {                                                                                              \
        return YES;                                                                                \
    }

/* An object without instance variables, made by the linker: only its class is in it. The runtime
   has to know the class before the first message, so it is an objc_nonlazy_class. */
#define CF_STATIC_OBJECT(name, className)                                                          \
    extern char const name##_class[] __asm__("_OBJC_CLASS_$_" className);                          \
    static struct {                                                                                \
        void const *isa;                                                                           \
        uintptr_t reserved;                                                                        \
    } name = {name##_class, 0}

/* +alloc of a hidden class, whose name a program has from [object class]. An object that nobody
   gave storage would have nothing to read, so it is what +alloc of the public class gives. */
#define CF_ALLOC_GIVES(name)                                                                       \
    +(id)allocWithZone : (struct _NSZone *)zone                                                    \
    {                                                                                              \
        (void)zone;                                                                                \
        return (id) & (name);                                                                      \
    }

#pragma mark Exceptions

/* The names as the runtime has them: a class for `receiver` and a method for `selector`. */
#define CF_NORETURN __attribute__((noreturn, cold))

CF_PRIVATE CF_NORETURN void __CFRaise(CFStringRef name, CFStringRef format, ...);
/* `*** -[class selector]: what cannot be nil` */
CF_PRIVATE CF_NORETURN void __CFRaiseNil(id receiver, SEL selector, const char *what);
/* `*** -[class selector]: attempt to insert nil object from objects[index]` */
CF_PRIVATE CF_NORETURN void __CFRaiseNilInList(id receiver, SEL selector, NSUInteger index);
/* `*** -[class selector]: index 5 beyond bounds [0 .. 1]` */
CF_PRIVATE CF_NORETURN void __CFRaiseIndex(id receiver, SEL selector, NSUInteger index,
                                           NSUInteger count);
CF_PRIVATE CF_NORETURN void __CFRaiseRange(id receiver, SEL selector, NSRange range,
                                           NSUInteger count);
/* `*** Collection <class: address> was mutated while being enumerated.` */
CF_PRIVATE CF_NORETURN void __CFRaiseMutated(id collection);
/* A mutating message to an object that a CF function made immutable. */
CF_PRIVATE CF_NORETURN void __CFRaiseImmutable(id receiver, SEL selector);
/* A method that a subclass has to have. */
CF_PRIVATE CF_NORETURN void __CFRaiseAbstract(id receiver, SEL selector, const char *base);
/* An initializer of a cluster sent to a subclass that has no storage for it (ADR-323). */
CF_PRIVATE CF_NORETURN void __CFRaiseNotConcrete(id receiver, SEL selector);
CF_PRIVATE CF_NORETURN void __CFRaiseNoMemory(id receiver, SEL selector, NSUInteger count);
CF_PRIVATE CF_NORETURN void __CFRaiseWrongClass(id receiver, SEL selector, const char *what);

/* More objects than this no address space holds. */
#define CF_COUNT_MAX ((NSUInteger)LONG_MAX / 4 / sizeof(id))

CF_PRIVATE CF_NORETURN void __CFRaiseCapacity(id receiver, SEL selector, NSUInteger capacity);

CF_INLINE void __CFCheckCapacity(id receiver, SEL selector, NSUInteger capacity)
{
    if (capacity > CF_COUNT_MAX)
        __CFRaiseCapacity(receiver, selector, capacity);
}

CF_INLINE void __CFCheckRange(id receiver, SEL selector, NSRange range, NSUInteger count)
{
    if (range.location > count || range.length > count - range.location)
        __CFRaiseRange(receiver, selector, range, count);
}

#pragma mark Lists of objects

/* Equality of two objects in a collection, where most of the equal ones are the same. */
CF_INLINE BOOL __CFObjectsEqual(id first, id second)
{
    return first == second || [first isEqual:second];
}

/*
 * A list of `count` objects for the time of one call: on the stack when it is short, and freed at
 * the end of the scope, also when an exception ends it.
 */
#define CF_OBJECTS_ON_STACK 64
#define CF_OBJECT_LIST(name, count)                                                                \
    id name##OnStack[CF_OBJECTS_ON_STACK];                                                         \
    __attribute__((cleanup(__CFFreeObjectList))) id *name##OnHeap =                                \
        (count) > CF_OBJECTS_ON_STACK ? __CFAllocateObjectList(self, _cmd, (count)) : NULL;        \
    id *const name = (count) > CF_OBJECTS_ON_STACK ? name##OnHeap : name##OnStack

/* An object of a hidden class, or an exception. +alloc ends the process without memory. */
CF_PRIVATE id __CFAllocateObject(Class cls, id receiver, SEL selector);
CF_PRIVATE id *__CFAllocateObjectList(id receiver, SEL selector, NSUInteger count);
CF_PRIVATE void __CFFreeObjectList(id **list);

/* Raises if one of the objects is nil. */
CF_PRIVATE void __CFCheckObjects(id receiver, SEL selector, id const *objects, NSUInteger count);

/* The arguments of a method like arrayWithObjects:, which end with nil. The objects are not
   retained. */
typedef struct {
    id *objects;
    NSUInteger count, capacity;
} __CFArgumentList;

CF_PRIVATE void __CFCollectArguments(__CFArgumentList *list, id receiver, SEL selector, id first,
                                     va_list arguments);
CF_PRIVATE void __CFFreeArguments(__CFArgumentList *list);

/* The objects of any collection, in the order it enumerates them. They are not retained. */
CF_PRIVATE NSUInteger __CFCopyOut(id<NSFastEnumeration> collection, id *objects, NSUInteger count);

/* Sorts the pointers. Without memory it raises, and when `mutations` changes, because the objects
   are not retained: a comparator that changes the collection it sorts may have released them. */
CF_PRIVATE void __CFSortObjects(id receiver, SEL selector, id *objects, NSUInteger count,
                                NSSortOptions options, NSComparator comparator,
                                unsigned long const *mutations);

/* Keeps the objects of a list until the pool is drained. A subclass of a program has no count of
   its changes to look at, and may let go of an object as soon as its place has another. */
CF_PRIVATE void __CFKeepObjects(id const *objects, NSUInteger count);

/* What __mutations gave, to be compared after a call that can run any code. */
CF_INLINE unsigned long __CFMutationCount(unsigned long const *mutations)
{
    return mutations == NULL ? 0 : *mutations;
}

/* A new object that there may have been no memory for; the second is autoreleased. */
CF_PRIVATE id __CFCheckNew(CFTypeRef object, id receiver, SEL selector);
CF_PRIVATE id __CFAutoreleaseNew(CFTypeRef object, id receiver, SEL selector);

/* Where a comparator puts `object` in a sorted list, see indexOfObject:inSortedRange:... */
CF_PRIVATE NSUInteger __CFSearchSorted(id receiver, SEL selector, id object, NSRange range,
                                       NSBinarySearchingOptions options, NSComparator comparator,
                                       id (^objectAtIndex)(NSUInteger index));

/* Runs `body` for each index, on several threads if the options ask for it. It ends early after
   one has set *stop, and raises if `mutations` changes. */
CF_PRIVATE void __CFEnumerateIndexes(id collection, NSUInteger count, NSEnumerationOptions options,
                                     unsigned long const *mutations,
                                     void (^body)(NSUInteger index, BOOL *stop));

/* Fast enumeration for a class with only `count` and `objectAtIndex:`. */
CF_PRIVATE NSUInteger __CFEnumerateByIndex(id collection, NSUInteger count,
                                           NSFastEnumerationState *state, id *buffer,
                                           NSUInteger length);
/* The same for a list in memory, all of which goes out at once. */
CF_PRIVATE NSUInteger __CFEnumerateList(id const *objects, NSUInteger count,
                                        unsigned long const *mutations,
                                        NSFastEnumerationState *state);

#pragma mark Enumerators

/* Each keeps the collection until it has given the last object. */
CF_PRIVATE NSEnumerator *__CFEnumeratorOf(id<NSFastEnumeration> collection);
CF_PRIVATE NSEnumerator *__CFReverseEnumeratorOf(id collection);
CF_PRIVATE NSEnumerator *__CFEmptyEnumerator(void);
CF_PRIVATE NSEnumerator *__CFSingleObjectEnumerator(id object);

#pragma mark Descriptions

/* Writes the text of one object of a collection: what ADR-501 says about indents and quotes. */
CF_PRIVATE void __CFAppendObject(CFMutableStringRef text, id object, id locale, NSUInteger level);
CF_PRIVATE void __CFAppendIndent(CFMutableStringRef text, NSUInteger level);
/* The text of a whole collection: `open`, each object on its own line, `close`. */
CF_PRIVATE NSString *__CFDescribeList(id<NSFastEnumeration> objects, NSUInteger count,
                                      CFStringRef open, CFStringRef close, id locale,
                                      NSUInteger level);

#endif /* CFCollections_h */
