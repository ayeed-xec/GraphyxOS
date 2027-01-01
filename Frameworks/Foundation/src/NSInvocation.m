/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * NSInvocation keeps a message as the frame MethodFrame.h describes: the argument registers and
 * the stack arguments as the trampoline loads them, and after a call the result registers. An
 * argument that the calling standard passes as the address of a copy has the copy in a buffer
 * of the invocation's own, and so has a result that the method writes to memory.
 */

#include "FoundationPrivate.h"
#include "NSMethodSignaturePrivate.h"

#include "NSMethodSignatureParse.h"
#include <objc/message.h>
#include <objc/runtime.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern void *_Block_copy(const void *block);
extern void _Block_release(const void *block);

#pragma GCC visibility push(hidden)
/* NSInvocationTrampoline.c */
extern void NSInvocationInvokeFrame(void *frame, IMP imp, size_t stackBytes, void *result,
                                    unsigned long x87);
NSInvocation *_NSInvocationCreateForwarded(NSMethodSignature *signature, const void *registers,
                                           const void *stack);
void _NSInvocationReturnForwarded(NSInvocation *invocation, void *registers, void *result);
#pragma GCC visibility pop

enum inv_owned_kind {
    INV_OWNED_OBJECT = 0,
    INV_OWNED_BLOCK = 1,
    INV_OWNED_CSTRING = 2,
};

struct inv_owned {
    void *pointer;
    unsigned char kind;
};

static void raise_bounds(const char *direction, NSInteger index, NSInteger upper)
{
    _NSRaise(NSInvalidArgumentException, @"-[NSInvocation %s]: index (%ld) out of bounds [-1, %ld]",
             direction, (long)index, (long)upper);
}

static void raise_null(const char *direction)
{
    _NSRaise(NSInvalidArgumentException, @"-[NSInvocation %s]: NULL address argument", direction);
}

static void release_owned(const struct inv_owned *owned)
{
    if (owned->pointer == NULL)
        return;
    if (owned->kind == INV_OWNED_OBJECT)
        [(id)owned->pointer release];
    else if (owned->kind == INV_OWNED_BLOCK)
        _Block_release(owned->pointer);
    else
        free(owned->pointer);
}

static void *allocate(size_t size)
{
    void *const memory = calloc(1, size > 0 ? size : 1);

    if (memory == NULL)
        _NSRaise(NSMallocException, @"*** NSInvocation: out of memory for %lu bytes",
                 (unsigned long)size);
    return memory;
}

/* An integer narrower than a register is passed widened, by its own sign: the method may read
   all of the register (both standards leave the widening to the caller on macOS). */
static bool widened(const struct ns_sig_arg *info, const void *source, uint64_t *word)
{
    if (info->place.size < 8 || info->size >= 8)
        return false;
    switch (info->code) {
    case 'c':
        *word = (uint64_t)(int64_t) * (const signed char *)source;
        return true;
    case 's':
        *word = (uint64_t)(int64_t) * (const short *)source;
        return true;
    case 'i':
    case 'l':
        *word = (uint64_t)(int64_t) * (const int *)source;
        return true;
    case 'C':
    case 'B':
        *word = *(const unsigned char *)source;
        return true;
    case 'S':
        *word = *(const unsigned short *)source;
        return true;
    case 'I':
    case 'L':
        *word = *(const unsigned int *)source;
        return true;
    default:
        return false;
    }
}

/* Copies a value to or from its pieces in `block`, the frame or the result registers. A piece in
   a vector register is written with the rest of the register cleared. */
static void write_pieces(unsigned char *block, const struct frame_place *place, const void *source)
{
    for (unsigned i = 0; i < place->piece_count; i++) {
        const struct frame_piece *const piece = &place->pieces[i];

        if (place->slot == FRAME_SLOT_VECTOR && piece->size < 16 && (piece->offset & 15) == 0)
            memset(block + piece->offset, 0, 16);
        memcpy(block + piece->offset, (const unsigned char *)source + piece->value_offset,
               piece->size);
    }
}

static void read_pieces(const unsigned char *block, const struct frame_place *place,
                        void *destination)
{
    for (unsigned i = 0; i < place->piece_count; i++) {
        const struct frame_piece *const piece = &place->pieces[i];

        memcpy((unsigned char *)destination + piece->value_offset, block + piece->offset,
               piece->size);
    }
}

@interface NSInvocation () {
  @package
    NSMethodSignature *_signature;
    const struct frame_rules *_rules;
    /* The frame, and after it the result registers. */
    unsigned char *_frame;
    unsigned char *_result;
    /* The result, if the method writes it to memory. */
    unsigned char *_resultMemory;
    /* For each argument passed as the address of a copy, the copy. */
    void **_copies;
    size_t _stackBytes;
    NSInteger _count;
    BOOL _retained;
    BOOL _invoked;
    /* What -retainArguments holds: one entry for the result, then one for each argument. */
    struct inv_owned *_owned;
}
- (instancetype)_initWithMethodSignature:(NSMethodSignature *)signature;
@end

@implementation NSInvocation

+ (NSInvocation *)invocationWithMethodSignature:(NSMethodSignature *)signature
{
    return [self _invocationWithMethodSignature:signature frame:NULL];
}

/* The name macOS raises with; `frame` is not read. */
+ (NSInvocation *)_invocationWithMethodSignature:(NSMethodSignature *)signature
                                           frame:(const void *)frame
{
    (void)frame;
    if (signature == nil)
        _NSRaise(NSInvalidArgumentException,
                 @"+[NSInvocation _invocationWithMethodSignature:frame:]: method signature "
                 @"argument cannot be nil");
    return [[[self alloc] _initWithMethodSignature:signature] autorelease];
}

- (instancetype)init
{
    [self release];
    return nil;
}

- (instancetype)_initWithMethodSignature:(NSMethodSignature *)signature
{
    const struct ns_sig_arg *result;
    size_t length;

    self = [super init];
    if (self == nil)
        return nil;
    _signature = [signature retain];
    _rules = frame_rules_native();
    _count = (NSInteger)[signature numberOfArguments];
    length = [signature frameLength];
    if (length < _rules->stack_base)
        length = _rules->stack_base;
    /* The trampoline copies the stack in words of 16 bytes. */
    _stackBytes = (length - _rules->stack_base + 15) & ~(size_t)15;
    _frame = allocate(_rules->stack_base + _stackBytes + FRAME_RESULT_BYTES);
    _result = _frame + _rules->stack_base + _stackBytes;
    result = _NSMethodSignatureReturnInfo(signature);
    if (result->place.indirect)
        _resultMemory = allocate(result->size);
    if (_count > 0)
        _copies = allocate((size_t)_count * sizeof(*_copies));
    for (NSInteger i = 0; i < _count; i++) {
        const struct ns_sig_arg *const info =
            _NSMethodSignatureArgumentInfo(signature, (unsigned long)i);
        if (info->place.indirect) {
            _copies[i] = allocate(info->size);
            memcpy(_frame + info->place.offset, &_copies[i], sizeof(void *));
        }
    }
    return self;
}

- (void)dealloc
{
    for (NSInteger i = 0; _owned != NULL && i <= _count; i++)
        release_owned(&_owned[i]);
    free(_owned);
    for (NSInteger i = 0; _copies != NULL && i < _count; i++)
        free(_copies[i]);
    free(_copies);
    free(_resultMemory);
    free(_frame);
    [_signature release];
    [super dealloc];
}

- (NSMethodSignature *)methodSignature
{
    return _signature;
}

- (BOOL)argumentsRetained
{
    return _retained;
}

/* Holds `pointer` for the result (-1) or an argument, in place of what was held for it. */
- (void)_noteOwned:(void *)pointer kind:(unsigned char)kind atIndex:(NSInteger)idx
{
    struct inv_owned const old = _owned[idx + 1];

    _owned[idx + 1].pointer = pointer;
    _owned[idx + 1].kind = kind;
    release_owned(&old);
}

- (void)_readArgument:(const struct ns_sig_arg *)info into:(void *)destination
{
    if (info->place.indirect) {
        void *copy;
        memcpy(&copy, _frame + info->place.offset, sizeof(copy));
        memcpy(destination, copy, info->size);
    }
    else if (info->place.slot == FRAME_SLOT_STACK)
        memcpy(destination, _frame + info->place.offset, info->size);
    else
        read_pieces(_frame, &info->place, destination);
}

- (void)_writeArgument:(const struct ns_sig_arg *)info from:(const void *)source
{
    uint64_t word;

    if (info->place.indirect) {
        void *copy;
        memcpy(&copy, _frame + info->place.offset, sizeof(copy));
        memcpy(copy, source, info->size);
    }
    else if (widened(info, source, &word))
        memcpy(_frame + info->place.offset, &word, sizeof(word));
    else if (info->place.slot == FRAME_SLOT_STACK)
        memcpy(_frame + info->place.offset, source, info->size);
    else
        write_pieces(_frame, &info->place, source);
}

- (void)_readResult:(const struct ns_sig_arg *)info into:(void *)destination
{
    if (info->place.indirect)
        memcpy(destination, _resultMemory, info->size);
    else
        read_pieces(_result, &info->place, destination);
}

- (void)_writeResult:(const struct ns_sig_arg *)info from:(const void *)source
{
    uint64_t word;

    if (info->place.indirect)
        memcpy(_resultMemory, source, info->size);
    else if (widened(info, source, &word))
        memcpy(_result, &word, sizeof(word));
    else
        write_pieces(_result, &info->place, source);
}

/* Takes a reference of its own to what the result (-1) or an argument names, lets go of the
   one it had for it, and gives what to store. */
- (void *)_own:(void *)pointer for:(const struct ns_sig_arg *)info atIndex:(NSInteger)idx
{
    void *kept = pointer;
    unsigned char kind = INV_OWNED_OBJECT;

    if (pointer == NULL)
        ;
    else if (info->block) {
        kept = _Block_copy(pointer);
        kind = INV_OWNED_BLOCK;
    }
    else if (info->object)
        [(id)pointer retain];
    else {
        kept = strdup(pointer);
        kind = INV_OWNED_CSTRING;
        if (kept == NULL)
            _NSRaise(NSMallocException, @"*** NSInvocation: out of memory");
    }
    [self _noteOwned:kept kind:kind atIndex:idx];
    return kept;
}

/* The result belongs to the invocation as the arguments do. */
- (void)_ownResult
{
    const struct ns_sig_arg *const result = _NSMethodSignatureReturnInfo(_signature);
    void *object;

    if (!_retained || !result->object || result->place.indirect)
        return;
    [self _readResult:result into:&object];
    if (object != NULL)
        [(id)object retain];
    [self _noteOwned:object kind:INV_OWNED_OBJECT atIndex:-1];
}

- (void)retainArguments
{
    if (_retained)
        return;
    _owned = allocate(((size_t)_count + 1) * sizeof(*_owned));
    _retained = YES;
    for (NSInteger i = 0; i < _count; i++) {
        const struct ns_sig_arg *const info =
            _NSMethodSignatureArgumentInfo(_signature, (unsigned long)i);
        void *pointer, *kept;

        if (!info->object && !info->cstring)
            continue;
        [self _readArgument:info into:&pointer];
        kept = [self _own:pointer for:info atIndex:i];
        if (kept != pointer)
            [self _writeArgument:info from:&kept];
    }
    if (_invoked)
        [self _ownResult];
}

- (id)target
{
    id target = nil;

    if (_count > 0)
        [self _readArgument:_NSMethodSignatureArgumentInfo(_signature, 0) into:&target];
    return target;
}

- (void)setTarget:(id)target
{
    if (_count > 0)
        [self setArgument:&target atIndex:0];
}

- (SEL)selector
{
    SEL selector = NULL;

    if (_count > 1)
        [self _readArgument:_NSMethodSignatureArgumentInfo(_signature, 1) into:&selector];
    return selector;
}

- (void)setSelector:(SEL)selector
{
    [self setArgument:&selector atIndex:1];
}

- (void)getReturnValue:(void *)retLoc
{
    [self getArgument:retLoc atIndex:-1];
}

- (void)setReturnValue:(void *)retLoc
{
    [self setArgument:retLoc atIndex:-1];
}

- (const struct ns_sig_arg *)_infoAtIndex:(NSInteger)idx
                                 location:(const void *)location
                                   method:(const char *)method
                                     verb:(const char *)verb
{
    const struct ns_sig_arg *info;

    if (idx < -1 || idx >= _count)
        raise_bounds(method, idx, _count - 1);
    if (location == NULL)
        raise_null(method);
    info = idx < 0 ? _NSMethodSignatureReturnInfo(_signature)
                   : _NSMethodSignatureArgumentInfo(_signature, (unsigned long)idx);
    /* macOS stops the process here (measured, R66). */
    if (idx < 0 && info->code == 'v')
        __builtin_trap();
    if (info->unknown)
        _NSRaise(NSInvalidArgumentException,
                 @"-[NSInvocation %s]: struct with unknown contents found while %s argument at "
                 @"index %ld",
                 method, verb, (long)idx);
    return info;
}

- (void)getArgument:(void *)argumentLocation atIndex:(NSInteger)idx
{
    const struct ns_sig_arg *const info = [self _infoAtIndex:idx
                                                    location:argumentLocation
                                                      method:"getArgument:atIndex:"
                                                        verb:"getting"];
    if (idx < 0)
        [self _readResult:info into:argumentLocation];
    else
        [self _readArgument:info into:argumentLocation];
}

- (void)setArgument:(void *)argumentLocation atIndex:(NSInteger)idx
{
    const struct ns_sig_arg *const info = [self _infoAtIndex:idx
                                                    location:argumentLocation
                                                      method:"setArgument:atIndex:"
                                                        verb:"setting"];
    if (idx < 0) {
        [self _writeResult:info from:argumentLocation];
        [self _ownResult];
        return;
    }
    if (_retained && (info->object || info->cstring)) {
        void *pointer;
        memcpy(&pointer, argumentLocation, sizeof(pointer));
        pointer = [self _own:pointer for:info atIndex:idx];
        [self _writeArgument:info from:&pointer];
        return;
    }
    [self _writeArgument:info from:argumentLocation];
}

- (void)invokeUsingIMP:(IMP)imp
{
    const struct ns_sig_arg *const result = _NSMethodSignatureReturnInfo(_signature);

    /* A value whose size the type string does not give has no place, and those after it
       would be in wrong ones. */
    if (!_NSMethodSignatureIsCallable(_signature))
        _NSRaise(NSInvalidArgumentException,
                 @"-[NSInvocation invoke]: the method signature has a value of unknown size, so "
                 @"the method cannot be called");
    if (result->place.indirect)
        memcpy(_frame + _rules->result_address, &_resultMemory, sizeof(void *));
    if (_rules->vector_count != SIZE_MAX)
        _frame[_rules->vector_count] = (unsigned char)_NSMethodSignatureVectorCount(_signature);
    NSInvocationInvokeFrame(_frame, imp, _stackBytes, _result, result->place.x87);
    _invoked = YES;
    [self _ownResult];
}

- (void)invoke
{
    id const target = [self target];
    SEL const selector = [self selector];
    Class cls;

    /* A message to nil does nothing, and answers zero. */
    if (target == nil) {
        const struct ns_sig_arg *const result = _NSMethodSignatureReturnInfo(_signature);
        memset(_result, 0, FRAME_RESULT_BYTES);
        if (_resultMemory != NULL)
            memset(_resultMemory, 0, result->size);
        _invoked = YES;
        [self _ownResult];
        return;
    }
    if (selector == NULL) {
        [target doesNotRecognizeSelector:selector];
        return;
    }
    cls = object_getClass(target);
#if defined(__x86_64__)
    /* A method that nobody has leads to the forwarding handler, which has to be the one for
       the kind of result. */
    if (_NSMethodSignatureReturnInfo(_signature)->place.indirect) {
        [self invokeUsingIMP:class_getMethodImplementation_stret(cls, selector)];
        return;
    }
#endif
    [self invokeUsingIMP:class_getMethodImplementation(cls, selector)];
}

- (void)invokeWithTarget:(id)target
{
    [self setTarget:target];
    [self invoke];
}

/* macOS gives the invocation itself (measured, R66). */
- (id)copyWithZone:(NSZone *)zone
{
    (void)zone;
    return [self retain];
}

@end

/* The invocation of a message that nothing implements, from the registers the forwarding
   handler saved and the arguments on its caller's stack. The invocation may be kept, so what the
   caller passed by address is copied. */
NSInvocation *_NSInvocationCreateForwarded(NSMethodSignature *signature, const void *registers,
                                           const void *stack)
{
    NSInvocation *const invocation = [[NSInvocation alloc] _initWithMethodSignature:signature];
    size_t const length = [signature frameLength];

    memcpy(invocation->_frame, registers, invocation->_rules->register_bytes);
    if (length > invocation->_rules->stack_base)
        memcpy(invocation->_frame + invocation->_rules->stack_base, stack,
               length - invocation->_rules->stack_base);
    for (NSInteger i = 0; i < invocation->_count; i++) {
        const struct ns_sig_arg *const info =
            _NSMethodSignatureArgumentInfo(signature, (unsigned long)i);
        if (info->place.indirect) {
            void *theirs;
            memcpy(&theirs, invocation->_frame + info->place.offset, sizeof(theirs));
            memcpy(invocation->_copies[i], theirs, info->size);
            memcpy(invocation->_frame + info->place.offset, &invocation->_copies[i],
                   sizeof(void *));
        }
    }
    return [invocation autorelease];
}

/* Gives the result of a forwarded invocation to the handler: the result registers after its
   frame, or the memory its caller named in `registers`. */
void _NSInvocationReturnForwarded(NSInvocation *invocation, void *registers, void *result)
{
    const struct ns_sig_arg *const info = _NSMethodSignatureReturnInfo(invocation->_signature);
    const struct frame_rules *const rules = invocation->_rules;

    memcpy(result, invocation->_result, FRAME_RESULT_BYTES);
    if (info->place.indirect) {
        void *theirs;
        memcpy(&theirs, (const unsigned char *)registers + rules->result_address, sizeof(theirs));
        if (theirs != NULL)
            memcpy(theirs, invocation->_resultMemory, info->size);
        /* Where the address goes as an argument, the function gives it back. */
        if (rules->result_address < rules->register_bytes && rules == &frame_rules_x86_64)
            memcpy(result, &theirs, sizeof(theirs));
    }
#if defined(__x86_64__)
    ((unsigned char *)registers)[56] = info->place.x87;
#endif
}
