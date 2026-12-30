/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* The parts that arrays, dictionaries, sets, ordered sets and data share. */

#include "CFCollections.h"

#include <dispatch/dispatch.h>
#include <stdatomic.h>

#pragma mark Exceptions

void __CFRaise(CFStringRef name, CFStringRef format, ...)
{
    va_list arguments;

    va_start(arguments, format);
    [NSException raise:(NSString *)name format:(NSString *)format arguments:arguments];
    va_end(arguments);
    __builtin_unreachable();
}

void __CFRaiseNil(id receiver, SEL selector, const char *what)
{
    __CFRaise(CFSTR("NSInvalidArgumentException"), CFSTR("*** -[%s %s]: %s cannot be nil"),
              object_getClassName(receiver), sel_getName(selector), what);
}

void __CFRaiseNilInList(id receiver, SEL selector, NSUInteger index)
{
    __CFRaise(CFSTR("NSInvalidArgumentException"),
              CFSTR("*** -[%s %s]: attempt to insert nil object from objects[%lu]"),
              object_getClassName(receiver), sel_getName(selector), (unsigned long)index);
}

void __CFRaiseIndex(id receiver, SEL selector, NSUInteger index, NSUInteger count)
{
    if (count == 0)
        __CFRaise(CFSTR("NSRangeException"),
                  CFSTR("*** -[%s %s]: index %lu beyond bounds for empty array"),
                  object_getClassName(receiver), sel_getName(selector), (unsigned long)index);
    __CFRaise(CFSTR("NSRangeException"), CFSTR("*** -[%s %s]: index %lu beyond bounds [0 .. %lu]"),
              object_getClassName(receiver), sel_getName(selector), (unsigned long)index,
              (unsigned long)count - 1);
}

void __CFRaiseRange(id receiver, SEL selector, NSRange range, NSUInteger count)
{
    if (count == 0)
        __CFRaise(CFSTR("NSRangeException"),
                  CFSTR("*** -[%s %s]: range {%lu, %lu} extends beyond bounds for empty array"),
                  object_getClassName(receiver), sel_getName(selector),
                  (unsigned long)range.location, (unsigned long)range.length);
    __CFRaise(CFSTR("NSRangeException"),
              CFSTR("*** -[%s %s]: range {%lu, %lu} extends beyond bounds [0 .. %lu]"),
              object_getClassName(receiver), sel_getName(selector), (unsigned long)range.location,
              (unsigned long)range.length, (unsigned long)count - 1);
}

void __CFRaiseMutated(id collection)
{
    __CFRaise(CFSTR("NSGenericException"),
              CFSTR("*** Collection <%s: %p> was mutated while being enumerated."),
              object_getClassName(collection), collection);
}

void __CFRaiseImmutable(id receiver, SEL selector)
{
    __CFRaise(CFSTR("NSInternalInconsistencyException"),
              CFSTR("-[%s %s]: mutating method sent to immutable object"),
              object_getClassName(receiver), sel_getName(selector));
}

void __CFRaiseAbstract(id receiver, SEL selector, const char *base)
{
    __CFRaise(CFSTR("NSInvalidArgumentException"),
              CFSTR("*** -[%s %s]: method only defined for abstract class.  Define -[%s %s]!"),
              base, sel_getName(selector), object_getClassName(receiver), sel_getName(selector));
}

void __CFRaiseNotConcrete(id receiver, SEL selector)
{
    __CFRaise(CFSTR("NSInvalidArgumentException"),
              CFSTR("*** initialization method -%s cannot be sent to an abstract object of class "
                    "%s: Create a concrete instance!"),
              sel_getName(selector), object_getClassName(receiver));
}

void __CFRaiseNoMemory(id receiver, SEL selector, NSUInteger count)
{
    __CFRaise(CFSTR("NSMallocException"), CFSTR("*** -[%s %s]: no memory for %lu objects"),
              object_getClassName(receiver), sel_getName(selector), (unsigned long)count);
}

void __CFRaiseWrongClass(id receiver, SEL selector, const char *what)
{
    __CFRaise(CFSTR("NSInvalidArgumentException"), CFSTR("*** -[%s %s]: %s"),
              object_getClassName(receiver), sel_getName(selector), what);
}

void __CFRaiseCapacity(id receiver, SEL selector, NSUInteger capacity)
{
    __CFRaise(CFSTR("NSInvalidArgumentException"),
              CFSTR("*** -[%s %s]: capacity (%lu) is ridiculous"), object_getClassName(receiver),
              sel_getName(selector), (unsigned long)capacity);
}

#pragma mark Lists of objects

id __CFAllocateObject(Class cls, id receiver, SEL selector)
{
    id const object = class_createInstance(cls, 0);

    if (object == nil)
        __CFRaiseNoMemory(receiver, selector, 1);
    return object;
}

id *__CFAllocateObjectList(id receiver, SEL selector, NSUInteger count)
{
    id *const list = count > CF_COUNT_MAX ? NULL : malloc(count * sizeof(id));

    if (list == NULL)
        __CFRaiseNoMemory(receiver, selector, count);
    return list;
}

void __CFFreeObjectList(id **list)
{
    free(*list);
}

void __CFCheckObjects(id receiver, SEL selector, id const *objects, NSUInteger count)
{
    if (objects == NULL && count > 0)
        __CFRaise(CFSTR("NSInvalidArgumentException"),
                  CFSTR("*** -[%s %s]: pointer to objects array is NULL but length is %lu"),
                  object_getClassName(receiver), sel_getName(selector), (unsigned long)count);
    __CFCheckCapacity(receiver, selector, count);
    for (NSUInteger i = 0; i < count; i++) {
        if (objects[i] == nil)
            __CFRaiseNilInList(receiver, selector, i);
    }
}

void __CFCollectArguments(__CFArgumentList *list, id receiver, SEL selector, id first,
                          va_list arguments)
{
    for (id object = first; object != nil; object = va_arg(arguments, id)) {
        if (list->count == list->capacity) {
            NSUInteger const capacity = list->capacity == 0 ? 16 : list->capacity * 2;
            id *const objects = realloc(list->objects, capacity * sizeof(id));

            if (objects == NULL)
                __CFRaiseNoMemory(receiver, selector, capacity);
            list->objects = objects;
            list->capacity = capacity;
        }
        list->objects[list->count++] = object;
    }
}

void __CFFreeArguments(__CFArgumentList *list)
{
    free(list->objects);
}

NSUInteger __CFCopyOut(id<NSFastEnumeration> collection, id *objects, NSUInteger count)
{
    NSUInteger filled = 0;

    for (id object in collection) {
        if (filled == count)
            break;
        objects[filled++] = object;
    }
    /* A subclass can have fewer than its -count says. */
    for (NSUInteger i = filled; i < count; i++)
        objects[i] = nil;
    return filled;
}

void __CFKeepObjects(id const *objects, NSUInteger count)
{
    for (NSUInteger i = 0; i < count; i++)
        [[objects[i] retain] autorelease];
}

id __CFCheckNew(CFTypeRef object, id receiver, SEL selector)
{
    if (object == NULL)
        __CFRaiseNoMemory(receiver, selector, 1);
    return (id)object;
}

id __CFAutoreleaseNew(CFTypeRef object, id receiver, SEL selector)
{
    return [__CFCheckNew(object, receiver, selector) autorelease];
}

void __CFSortObjects(id receiver, SEL selector, id *objects, NSUInteger count,
                     NSSortOptions options, NSComparator comparator, unsigned long const *mutations)
{
    unsigned long const start = __CFMutationCount(mutations);

    if (comparator == NULL)
        __CFRaiseNil(receiver, selector, "comparator");
    /* An object pointer is a value of CFIndex's size; the comparator gets it back as it was. */
    if (!_CFTrySortValues((CFIndex *)objects, (CFIndex)count, options,
                          ^CFComparisonResult(CFIndex first, CFIndex second) {
                            NSComparisonResult const order = comparator((id)first, (id)second);

                            if (__CFMutationCount(mutations) != start)
                                __CFRaiseMutated(receiver);
                            return order;
                          }))
        __CFRaiseNoMemory(receiver, selector, count);
}

NSUInteger __CFSearchSorted(id receiver, SEL selector, id object, NSRange range,
                            NSBinarySearchingOptions options, NSComparator comparator,
                            id (^objectAtIndex)(NSUInteger index))
{
    NSUInteger low = range.location, high = NSMaxRange(range), found = NSNotFound;
    BOOL const last = (options & NSBinarySearchingLastEqual) != 0;
    BOOL const first = (options & NSBinarySearchingFirstEqual) != 0;
    BOOL const insertion = (options & NSBinarySearchingInsertionIndex) != 0;

    if (first && last)
        __CFRaiseWrongClass(receiver, selector,
                            "NSBinarySearchingFirstEqual and NSBinarySearchingLastEqual "
                            "options cannot both be specified");
    if (object == nil)
        __CFRaiseNil(receiver, selector, "object");
    if (comparator == NULL)
        __CFRaiseNil(receiver, selector, "comparator");
    while (low < high) {
        NSUInteger const middle = low + (high - low) / 2;
        NSComparisonResult const order = comparator(objectAtIndex(middle), object);

        if (order == kCFCompareEqualTo) {
            found = middle;
            if (!first && !last)
                return middle;
        }
        if (order < 0 || (order == kCFCompareEqualTo && last))
            low = middle + 1;
        else
            high = middle;
    }
    /* With one of the two options `low` is the first object that is not before the equal ones, or
       the first one after them. */
    return insertion ? low : found;
}

#pragma mark Enumeration

void __CFEnumerateIndexes(id collection, NSUInteger count, NSEnumerationOptions options,
                          unsigned long const *mutations, void (^body)(NSUInteger, BOOL *))
{
    BOOL const reverse = (options & NSEnumerationReverse) != 0;
    unsigned long const start = __CFMutationCount(mutations);

    if (count > 1 && (options & NSEnumerationConcurrent) != 0) {
        _Atomic(BOOL) stopped = NO;
        _Atomic(BOOL) *const stoppedPointer = &stopped;

        dispatch_apply(count, DISPATCH_APPLY_AUTO, ^(size_t i) {
          BOOL stop = NO;

          if (atomic_load_explicit(stoppedPointer, memory_order_relaxed))
              return;
          body(reverse ? count - 1 - i : i, &stop);
          if (stop)
              atomic_store_explicit(stoppedPointer, YES, memory_order_relaxed);
        });
        if (__CFMutationCount(mutations) != start)
            __CFRaiseMutated(collection);
        return;
    }
    BOOL stop = NO;
    for (NSUInteger i = 0; i < count; i++) {
        body(reverse ? count - 1 - i : i, &stop);
        /* A body that ends the loop may have changed the collection. */
        if (stop)
            return;
        if (__CFMutationCount(mutations) != start)
            __CFRaiseMutated(collection);
    }
}

NSUInteger __CFEnumerateByIndex(id collection, NSUInteger count, NSFastEnumerationState *state,
                                id *buffer, NSUInteger length)
{
    NSUInteger const start = state->state;
    NSUInteger filled = 0;

    /* The compiler's loop compares extra[0] with its value after the first batch, so a class
       without a count of its changes is checked once for each batch. */
    if (start == 0)
        state->mutationsPtr = &state->extra[0];
    state->extra[0] = count;
    state->itemsPtr = buffer;
    while (filled < length && start + filled < count) {
        buffer[filled] = [collection objectAtIndex:start + filled];
        filled++;
    }
    state->state = start + filled;
    return filled;
}

NSUInteger __CFEnumerateList(id const *objects, NSUInteger count, unsigned long const *mutations,
                             NSFastEnumerationState *state)
{
    static unsigned long const never = 0;

    if (state->state != 0)
        return 0;
    state->state = 1;
    state->itemsPtr = (id *)objects;
    state->mutationsPtr = (unsigned long *)(mutations == NULL ? &never : mutations);
    return count;
}

#pragma mark Descriptions

void __CFAppendIndent(CFMutableStringRef text, NSUInteger level)
{
    for (NSUInteger i = 0; i < level; i++)
        CFStringAppend(text, CFSTR("    "));
}

/* The characters that an old property list has without quotes, see ADR-501. */
static BOOL isBare(UniChar character)
{
    return (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z') ||
           (character >= '0' && character <= '9') || character == '_';
}

static void appendEscaped(CFMutableStringRef text, UniChar character)
{
    static char const named[] = "\a\b\t\n\v\f\r";
    static char const letters[] = "abtnvfr";
    char const *const name =
        character != 0 && character < 0x80 ? strchr(named, (char)character) : NULL;

    if (name != NULL)
        CFStringAppendFormat(text, NULL, CFSTR("\\%c"), letters[name - named]);
    else if (character == '"' || character == '\\')
        CFStringAppendFormat(text, NULL, CFSTR("\\%c"), (char)character);
    else if (character >= 0x80)
        CFStringAppendFormat(text, NULL, CFSTR("\\U%04x"), character);
    else if (character < ' ' || character == 0x7f)
        CFStringAppendFormat(text, NULL, CFSTR("\\%03o"), character);
    else
        CFStringAppendCharacters(text, &character, 1);
}

static void appendQuoted(CFMutableStringRef text, CFStringRef string)
{
    CFIndex const length = CFStringGetLength(string);
    CFStringInlineBuffer buffer;
    CFIndex bare = 0;

    CFStringInitInlineBuffer(string, &buffer, CFRangeMake(0, length));
    while (bare < length && isBare(CFStringGetCharacterFromInlineBuffer(&buffer, bare)))
        bare++;
    if (length > 0 && bare == length) {
        CFStringAppend(text, string);
        return;
    }
    CFStringAppend(text, CFSTR("\""));
    for (CFIndex i = 0; i < length; i++)
        appendEscaped(text, CFStringGetCharacterFromInlineBuffer(&buffer, i));
    CFStringAppend(text, CFSTR("\""));
}

void __CFAppendObject(CFMutableStringRef text, id object, id locale, NSUInteger level)
{
    CFStringRef description;

    if ([object respondsToSelector:@selector(descriptionWithLocale:indent:)]) {
        description = (CFStringRef)[object descriptionWithLocale:locale indent:level];
        if (description != NULL)
            CFStringAppend(text, description);
        return;
    }
    if (locale != nil && [object respondsToSelector:@selector(descriptionWithLocale:)])
        description = (CFStringRef)[object descriptionWithLocale:locale];
    else
        description = (CFStringRef)[object description];
    appendQuoted(text, description == NULL ? CFSTR("(null)") : description);
}

NSString *__CFDescribeList(id<NSFastEnumeration> objects, NSUInteger count, CFStringRef open,
                           CFStringRef close, id locale, NSUInteger level)
{
    CFMutableStringRef const text = (CFMutableStringRef)__CFAutoreleaseNew(
        CFStringCreateMutable(kCFAllocatorSystemDefault, 0), (id)objects,
        @selector(descriptionWithLocale:indent:));
    NSUInteger i = 0;

    __CFAppendIndent(text, level);
    CFStringAppend(text, open);
    CFStringAppend(text, CFSTR("\n"));
    for (id object in objects) {
        __CFAppendIndent(text, level + 1);
        __CFAppendObject(text, object, locale, level + 1);
        CFStringAppend(text, ++i < count ? CFSTR(",\n") : CFSTR("\n"));
    }
    __CFAppendIndent(text, level);
    CFStringAppend(text, close);
    return (NSString *)text;
}
