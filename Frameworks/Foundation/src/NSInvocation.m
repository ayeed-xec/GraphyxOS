/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "FoundationPrivate.h"
#include "NSMethodSignaturePrivate.h"

#include <objc/runtime.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern void *_Block_copy(const void *block);
extern void _Block_release(const void *block);

/* Defined in NSInvocationTrampoline.c. */
extern void NSInvocationInvokeFrame(void *frame, IMP imp, size_t stackBytes, void *retregs)
    __attribute__((visibility("hidden")));

/* A buffer that holds only some argument may have its address passed here; the rest of the
   slot is zeroed. */
#define INV_REGISTER_BYTES 208
#define INV_STACK_BASE 224
#define INV_RETURN_POINTER 64
#define INV_RETURN_REGISTERS 80 /* x0, x1 then q0-q3 */

enum inv_owned_kind {
    INV_OWNED_OBJECT = 0,
    INV_OWNED_BLOCK = 1,
    INV_OWNED_CSTRING = 2,
};

struct inv_owned {
    void *pointer;
    unsigned char kind;
};

static bool is_block_object(id object)
{
    const char *const name = object_getClassName(object);

    return name != NULL && strstr(name, "Block") != NULL;
}

static void raise_bounds(const char *direction, NSInteger index, NSInteger upper)
{
    _NSRaise(NSInvalidArgumentException, @"-[NSInvocation %s]: index (%ld) out of bounds [-1, %ld]",
             direction, (long)index, (long)upper);
}

static void raise_null(const char *direction)
{
    _NSRaise(NSInvalidArgumentException, @"-[NSInvocation %s]: NULL address argument", direction);
}

@interface NSInvocation () {
    NSMethodSignature *_signature;
    unsigned char *_frame;
    unsigned char *_retregs;
    unsigned char *_retdata;
    size_t _frameLength;
    size_t _retLength;
    BOOL _retained;
    BOOL _invoked;
    void **_indirect;
    struct inv_owned *_owned;
    size_t _ownedCount;
    size_t _ownedCapacity;
}
- (instancetype)_initWithMethodSignature:(NSMethodSignature *)signature frame:(const void *)frame;
- (const struct ns_sig_arg *)_argumentInfo:(NSInteger)index;
- (void)_noteOwned:(void *)pointer kind:(unsigned char)kind;
- (void)_retainCurrentArguments;
- (void)_copyReturnValueInto:(void *)destination;
- (void)_copyReturnRegistersInto:(void *)frame;
- (void)_copyReturnValueInto:(unsigned char **)data length:(size_t *)length;
@end

@implementation NSInvocation

+ (NSInvocation *)invocationWithMethodSignature:(NSMethodSignature *)signature
{
    return [self _invocationWithMethodSignature:signature frame:NULL];
}

+ (NSInvocation *)_invocationWithMethodSignature:(NSMethodSignature *)signature
                                           frame:(const void *)frame
{
    if (signature == nil)
        _NSRaise(NSInvalidArgumentException,
                 @"+[NSInvocation _invocationWithMethodSignature:frame:]: method signature "
                 @"argument cannot be nil");
    return [[[self alloc] _initWithMethodSignature:signature frame:frame] autorelease];
}

- (instancetype)init
{
    [self release];
    return nil;
}

- (instancetype)_initWithMethodSignature:(NSMethodSignature *)signature frame:(const void *)frame
{
    NSInteger const count = (NSInteger)[signature numberOfArguments];
    const struct ns_sig_arg *ret;
    size_t alloc;

    self = [super init];
    if (self == nil)
        return nil;
    _signature = [signature retain];
    _frameLength = [signature frameLength];
    alloc = (_frameLength > INV_STACK_BASE ? _frameLength : INV_STACK_BASE) + INV_RETURN_REGISTERS;
    _frame = calloc(1, alloc);
    if (_frame == NULL)
        abort();
    _retregs = _frame + alloc - INV_RETURN_REGISTERS;
    _retLength = [signature methodReturnLength];
    ret = _NSMethodSignatureReturnInfo(signature);
    if (ret->place.indirect && _retLength < ret->size)
        _retLength = ret->size;
    if (count > 0) {
        _indirect = calloc((size_t)count, sizeof(*_indirect));
        if (_indirect == NULL)
            abort();
    }
    for (NSInteger i = 0; i < count; i++) {
        const struct ns_sig_arg *const info =
            _NSMethodSignatureArgumentInfo(signature, (unsigned long)i);
        if (info->place.indirect) {
            void *const buffer = calloc(1, info->size);
            if (buffer == NULL)
                abort();
            _indirect[i] = buffer;
            *(void **)(_frame + info->place.offset) = buffer;
        }
    }
    if (frame != NULL && _frameLength > 0)
        memcpy(_frame, frame, _frameLength);
    return self;
}

- (void)dealloc
{
    for (size_t i = 0; i < _ownedCount; i++) {
        void *const pointer = _owned[i].pointer;
        if (pointer == NULL)
            continue;
        if (_owned[i].kind == INV_OWNED_OBJECT)
            [(id)pointer release];
        else if (_owned[i].kind == INV_OWNED_BLOCK)
            _Block_release(pointer);
        else
            free(pointer);
    }
    free(_owned);
    free(_indirect);
    free(_retdata);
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

- (void)_noteOwned:(void *)pointer kind:(unsigned char)kind
{
    if (_ownedCount == _ownedCapacity) {
        size_t const capacity = _ownedCapacity == 0 ? 8 : _ownedCapacity * 2;
        struct inv_owned *const grown = realloc(_owned, capacity * sizeof(*grown));
        if (grown == NULL)
            abort();
        _owned = grown;
        _ownedCapacity = capacity;
    }
    _owned[_ownedCount].pointer = pointer;
    _owned[_ownedCount].kind = kind;
    _ownedCount++;
}

- (const struct ns_sig_arg *)_argumentInfo:(NSInteger)index
{
    if (index < 0)
        return _NSMethodSignatureReturnInfo(_signature);
    return _NSMethodSignatureArgumentInfo(_signature, (unsigned long)index);
}

- (void)_retainCurrentArguments
{
    NSInteger const count = (NSInteger)[_signature numberOfArguments];

    for (NSInteger i = 0; i < count; i++) {
        const struct ns_sig_arg *const info =
            _NSMethodSignatureArgumentInfo(_signature, (unsigned long)i);
        unsigned char *const slot = _frame + info->place.offset;
        if (info->object) {
            id const object = *(id *)slot;
            if (object == nil)
                continue;
            if (info->block) {
                void *const copy = _Block_copy(object);
                [self _noteOwned:copy kind:INV_OWNED_BLOCK];
                *(void **)slot = copy;
            }
            else {
                [object retain];
                [self _noteOwned:object kind:INV_OWNED_OBJECT];
            }
        }
        else if (info->cstring) {
            const char *const string = *(const char **)slot;
            if (string == NULL)
                continue;
            char *const copy = strdup(string);
            [self _noteOwned:copy kind:INV_OWNED_CSTRING];
            *(char **)slot = copy;
        }
    }
}

- (void)retainArguments
{
    const struct ns_sig_arg *ret;

    if (_retained)
        return;
    _retained = YES;
    [self _retainCurrentArguments];
    ret = _NSMethodSignatureReturnInfo(_signature);
    if (_invoked && ret->object) {
        id const result = *(id *)_retregs;
        if (result != nil) {
            [result retain];
            [self _noteOwned:result kind:INV_OWNED_OBJECT];
        }
    }
}

- (id)target
{
    return *(id *)_frame;
}

- (void)setTarget:(id)target
{
    [self setArgument:&target atIndex:0];
}

- (SEL)selector
{
    return *(SEL *)(_frame + 8);
}

- (void)setSelector:(SEL)selector
{
    [self setArgument:&selector atIndex:1];
}

/* Reads/writes the value a placement describes. */
- (void)_readValue:(const struct ns_sig_arg *)info into:(void *)destination isReturn:(BOOL)isReturn
{
    if (isReturn) {
        if (info->place.indirect) {
            if (_retdata != NULL)
                memcpy(destination, _retdata, info->size);
            return;
        }
        if (info->place.slot == NS_SIG_SLOT_FPR) {
            unsigned char *const base = _retregs + 16 + (info->place.offset - 80);
            if (info->hfa) {
                for (unsigned short u = 0; u < info->units; u++)
                    memcpy((unsigned char *)destination + (size_t)u * info->unit_size,
                           base + (size_t)u * 16, info->unit_size);
            }
            else {
                memcpy(destination, base, info->size);
            }
            return;
        }
        memcpy(destination, _retregs + info->place.offset, info->size);
        return;
    }
    if (info->place.indirect) {
        const void *const buffer = *(void **)(_frame + info->place.offset);
        memcpy(destination, buffer, info->size);
        return;
    }
    if (info->hfa && info->place.slot == NS_SIG_SLOT_FPR) {
        for (unsigned short u = 0; u < info->units; u++)
            memcpy((unsigned char *)destination + (size_t)u * info->unit_size,
                   _frame + info->place.offset + (size_t)u * 16, info->unit_size);
        return;
    }
    memcpy(destination, _frame + info->place.offset, info->size);
}

- (void)_writeValue:(const struct ns_sig_arg *)info
               from:(const void *)source
           isReturn:(BOOL)isReturn
{
    if (isReturn) {
        if (info->place.indirect) {
            if (_retdata == NULL) {
                _retdata = calloc(1, info->size);
                if (_retdata == NULL)
                    abort();
            }
            memcpy(_retdata, source, info->size);
            return;
        }
        if (info->place.slot == NS_SIG_SLOT_FPR) {
            unsigned char *const base = _retregs + 16 + (info->place.offset - 80);
            if (info->hfa) {
                for (unsigned short u = 0; u < info->units; u++) {
                    memset(base + (size_t)u * 16, 0, 16);
                    memcpy(base + (size_t)u * 16,
                           (const unsigned char *)source + (size_t)u * info->unit_size,
                           info->unit_size);
                }
            }
            else {
                memset(base, 0, 16);
                memcpy(base, source, info->size);
            }
            return;
        }
        memset(_retregs + info->place.offset, 0, 16);
        memcpy(_retregs + info->place.offset, source, info->size);
        return;
    }
    if (info->place.indirect) {
        void *const buffer = *(void **)(_frame + info->place.offset);
        memcpy(buffer, source, info->size);
        return;
    }
    if (info->hfa && info->place.slot == NS_SIG_SLOT_FPR) {
        for (unsigned short u = 0; u < info->units; u++) {
            unsigned char *const slot = _frame + info->place.offset + (size_t)u * 16;
            memset(slot, 0, 16);
            memcpy(slot, (const unsigned char *)source + (size_t)u * info->unit_size,
                   info->unit_size);
        }
        return;
    }
    {
        unsigned char *const slot = _frame + info->place.offset;
        size_t const span =
            (size_t)info->place.size > info->size ? (size_t)info->place.size : info->size;
        memset(slot, 0, span);
        memcpy(slot, source, info->size);
    }
}

- (void)getReturnValue:(void *)retLoc
{
    [self getArgument:retLoc atIndex:-1];
}

- (void)setReturnValue:(void *)retLoc
{
    [self setArgument:retLoc atIndex:-1];
}

- (void)getArgument:(void *)argumentLocation atIndex:(NSInteger)idx
{
    NSInteger const count = (NSInteger)[_signature numberOfArguments];
    const struct ns_sig_arg *info;

    if (idx < -1 || idx >= count)
        raise_bounds("getArgument:atIndex:", idx, count - 1);
    if (argumentLocation == NULL)
        raise_null("getArgument:atIndex:");
    info = [self _argumentInfo:idx];
    if (idx < 0 && info->code == 'v')
        __builtin_trap();
    if (info->unknown)
        _NSRaise(NSInvalidArgumentException,
                 @"-[NSInvocation getArgument:atIndex:]: struct with unknown contents found "
                 @"while getting argument at index %ld",
                 (long)idx);
    [self _readValue:info into:argumentLocation isReturn:idx < 0];
}

- (void)setArgument:(void *)argumentLocation atIndex:(NSInteger)idx
{
    NSInteger const count = (NSInteger)[_signature numberOfArguments];
    const struct ns_sig_arg *info;

    if (idx < -1 || idx >= count)
        raise_bounds("setArgument:atIndex:", idx, count - 1);
    if (argumentLocation == NULL)
        raise_null("setArgument:atIndex:");
    info = [self _argumentInfo:idx];
    if (idx < 0 && info->code == 'v')
        __builtin_trap();
    if (info->unknown)
        _NSRaise(NSInvalidArgumentException,
                 @"-[NSInvocation setArgument:atIndex:]: struct with unknown contents found "
                 @"while setting argument at index %ld",
                 (long)idx);
    if (idx >= 0 && _retained) {
        if (info->object) {
            id const object = *(id *)argumentLocation;
            if (object != nil) {
                if (info->block) {
                    void *const copy = _Block_copy(object);
                    [self _noteOwned:copy kind:INV_OWNED_BLOCK];
                    [self _writeValue:info from:&copy isReturn:NO];
                }
                else {
                    [object retain];
                    [self _noteOwned:object kind:INV_OWNED_OBJECT];
                    [self _writeValue:info from:&object isReturn:NO];
                }
            }
            else {
                [self _writeValue:info from:&object isReturn:NO];
            }
            return;
        }
        if (info->cstring) {
            const char *const string = *(const char **)argumentLocation;
            if (string != NULL) {
                char *const copy = strdup(string);
                [self _noteOwned:copy kind:INV_OWNED_CSTRING];
                [self _writeValue:info from:&copy isReturn:NO];
            }
            else {
                [self _writeValue:info from:&string isReturn:NO];
            }
            return;
        }
    }
    [self _writeValue:info from:argumentLocation isReturn:idx < 0];
}

- (void)invokeUsingIMP:(IMP)imp
{
    const struct ns_sig_arg *const ret = _NSMethodSignatureReturnInfo(_signature);
    size_t const stackBytes = _frameLength > INV_STACK_BASE ? _frameLength - INV_STACK_BASE : 0;

    if ([self target] == nil)
        return;
    if (imp == NULL) {
        void (*const null_imp)(void) = NULL;
        null_imp();
        return;
    }
    if (ret->place.indirect) {
        if (_retdata == NULL) {
            _retdata = calloc(1, ret->size);
            if (_retdata == NULL)
                abort();
        }
        *(void **)(_frame + INV_RETURN_POINTER) = _retdata;
    }
    NSInvocationInvokeFrame(_frame, imp, stackBytes, _retregs);
    _invoked = YES;
    if (_retained && ret->object) {
        id const result = *(id *)_retregs;
        if (result != nil) {
            [result retain];
            [self _noteOwned:result kind:INV_OWNED_OBJECT];
        }
    }
}

- (void)invoke
{
    id const target = [self target];
    SEL selector;
    IMP imp;

    if (target == nil)
        return;
    if (is_block_object(target)) {
        imp = *(IMP *)((unsigned char *)target + 16);
        [self invokeUsingIMP:imp];
        return;
    }
    selector = [self selector];
    if (selector == NULL) {
        [target doesNotRecognizeSelector:selector];
        return;
    }
    imp = class_getMethodImplementation(object_getClass(target), selector);
    [self invokeUsingIMP:imp];
}

- (void)invokeWithTarget:(id)target
{
    [self setTarget:target];
    [self invoke];
}

- (id)copyWithZone:(NSZone *)zone
{
    NSInvocation *const copy =
        [[NSInvocation allocWithZone:zone] _initWithMethodSignature:_signature frame:NULL];
    NSInteger const count = (NSInteger)[_signature numberOfArguments];

    memcpy(copy->_frame, _frame, _frameLength);
    for (NSInteger i = 0; i < count; i++) {
        const struct ns_sig_arg *const info =
            _NSMethodSignatureArgumentInfo(_signature, (unsigned long)i);
        if (info->place.indirect) {
            memcpy(copy->_indirect[i], _indirect[i], info->size);
            *(void **)(copy->_frame + info->place.offset) = copy->_indirect[i];
        }
    }
    memcpy(copy->_retregs, _retregs, INV_RETURN_REGISTERS);
    if (_retdata != NULL) {
        copy->_retdata = malloc(_retLength > 0 ? _retLength : 1);
        if (copy->_retdata == NULL)
            abort();
        memcpy(copy->_retdata, _retdata, _retLength);
    }
    *(void **)(copy->_frame + INV_RETURN_POINTER) = NULL;
    if (_retained) {
        copy->_retained = YES;
        [copy _retainCurrentArguments];
    }
    return copy;
}

- (void)_appendValue:(const struct ns_sig_arg *)info
                  to:(NSMutableString *)text
                from:(const unsigned char *)bytes
{
    char buffer[128];

    switch (info->code) {
    case 'v':
        [text appendString:@"{v} void"];
        break;
    case '@':
        snprintf(buffer, sizeof(buffer), "{@} %p", *(void *const *)bytes);
        [text appendFormat:@"%s", buffer];
        break;
    case ':': {
        SEL const selector = *(const SEL *)bytes;
        [text appendFormat:@"{:} %s", selector == NULL ? "(null)" : sel_getName(selector)];
        break;
    }
    case 'c':
    case 's':
    case 'i':
    case 'l':
    case 'q':
        snprintf(buffer, sizeof(buffer), "{%c} %lld", info->code,
                 info->size == 1   ? (long long)*(const signed char *)bytes
                 : info->size == 2 ? (long long)*(const short *)bytes
                 : info->size == 4 ? (long long)*(const int *)bytes
                                   : (long long)*(const long long *)bytes);
        [text appendFormat:@"%s", buffer];
        break;
    case 'C':
    case 'S':
    case 'I':
    case 'L':
    case 'Q':
        snprintf(buffer, sizeof(buffer), "{%c} %llu", info->code,
                 info->size == 1   ? (unsigned long long)*(const unsigned char *)bytes
                 : info->size == 2 ? (unsigned long long)*(const unsigned short *)bytes
                 : info->size == 4 ? (unsigned long long)*(const unsigned int *)bytes
                                   : (unsigned long long)*(const unsigned long long *)bytes);
        [text appendFormat:@"%s", buffer];
        break;
    case 'B':
        [text appendFormat:@"{B} %s", *(const unsigned char *)bytes != 0 ? "YES" : "NO"];
        break;
    case 'f':
        snprintf(buffer, sizeof(buffer), "{f} %g", (double)*(const float *)bytes);
        [text appendFormat:@"%s", buffer];
        break;
    case 'd':
        snprintf(buffer, sizeof(buffer), "{d} %g", *(const double *)bytes);
        [text appendFormat:@"%s", buffer];
        break;
    case '*':
        snprintf(buffer, sizeof(buffer), "{*} \"%s\"", *(char *const *)bytes);
        [text appendFormat:@"%s", buffer];
        break;
    case '^':
        snprintf(buffer, sizeof(buffer), "{^} %p", *(void *const *)bytes);
        [text appendFormat:@"%s", buffer];
        break;
    default:
        snprintf(buffer, sizeof(buffer), "{%c} <%lu bytes>", info->code, (unsigned long)info->size);
        [text appendFormat:@"%s", buffer];
        break;
    }
}

- (void)_appendReturnTo:(NSMutableString *)text
{
    unsigned char bytes[64];

    [text appendString:@"return value: "];
    if (_retLength <= sizeof(bytes)) {
        const struct ns_sig_arg *const info = _NSMethodSignatureReturnInfo(_signature);
        memset(bytes, 0, sizeof(bytes));
        [self _readValue:info into:bytes isReturn:YES];
        [self _appendValue:info to:text from:bytes];
    }
    else {
        [text appendFormat:@"{%c} <%lu bytes>", _NSMethodSignatureReturnInfo(_signature)->code,
                           (unsigned long)_retLength];
    }
    [text appendString:@"\n"];
}

- (NSString *)debugDescription
{
    NSMutableString *const text = [NSMutableString string];
    NSInteger const count = (NSInteger)[_signature numberOfArguments];
    unsigned char bytes[64];

    [text appendFormat:@"<NSInvocation: %p>\n", (void *)self];
    [self _appendReturnTo:text];
    for (NSInteger i = 0; i < count; i++) {
        const struct ns_sig_arg *const info =
            _NSMethodSignatureArgumentInfo(_signature, (unsigned long)i);
        if (i == 0)
            [text appendString:@"target: "];
        else if (i == 1)
            [text appendString:@"selector: "];
        else
            [text appendFormat:@"argument %ld: ", (long)i];
        if (info->size <= sizeof(bytes)) {
            memset(bytes, 0, sizeof(bytes));
            [self _readValue:info into:bytes isReturn:NO];
            [self _appendValue:info to:text from:bytes];
        }
        else {
            [text appendFormat:@"{%c} <%lu bytes>", info->code, (unsigned long)info->size];
        }
        [text appendString:@"\n"];
    }
    return text;
}

- (void)_copyReturnRegistersInto:(void *)frame
{
    memcpy(frame, _retregs, 16);
    memcpy((unsigned char *)frame + 80, _retregs + 16, 64);
}

- (void)_copyReturnValueInto:(unsigned char **)data length:(size_t *)length
{
    if (_retdata != NULL) {
        *data = _retdata;
        *length = _retLength;
    }
}

@end

/* Creates an invocation from the register and stack frame a forwarding handler captured. */
__attribute__((visibility("hidden"))) NSInvocation *
_NSInvocationCreateFromFrame(NSMethodSignature *signature, const void *frame)
{
    return [[[NSInvocation alloc] _initWithMethodSignature:signature frame:frame] autorelease];
}

/* Copies the return value of a forwarded invocation into the caller's frame registers (x0,
   x1 at 0, q0-q3 at 80) or, for an indirect return, into the buffer x8 points at in the
   caller's captured frame (at 64). */
__attribute__((visibility("hidden"))) void
_NSInvocationCopyReturnIntoCallerFrame(NSInvocation *invocation, void *callerFrame)
{
    NSMethodSignature *const signature = [invocation methodSignature];
    const struct ns_sig_arg *const ret = _NSMethodSignatureReturnInfo(signature);
    unsigned char *const frame = callerFrame;

    if (ret->place.indirect) {
        void *const buffer = *(void **)(frame + INV_RETURN_POINTER);
        if (buffer != NULL) {
            unsigned char *data = NULL;
            size_t length = 0;

            [invocation _copyReturnValueInto:&data length:&length];
            if (data != NULL)
                memcpy(buffer, data, length);
        }
        return;
    }
    memset(frame, 0, 16);
    memset(frame + 80, 0, 64);
    [invocation _copyReturnRegistersInto:frame];
}
