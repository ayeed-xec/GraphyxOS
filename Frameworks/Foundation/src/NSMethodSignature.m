/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "FoundationPrivate.h"
#include "NSMethodSignatureParse.h"
#include "NSMethodSignaturePrivate.h"

#include <os/lock.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* What a signature holds. The types and this struct itself are in `parsed`'s memory. */
struct sig_data {
    struct sig_type ret;
    struct sig_type *args;
    size_t count;
    size_t frame;
    unsigned vectors;
    bool oneway;
    bool callable;
    struct ns_sig_arg ret_info;
    struct ns_sig_arg *arg_infos;
    struct sig_parsed *parsed;
};

_Static_assert(sizeof(struct sig_data) <= SIG_ROOM_FOR_CALLER,
               "the parser keeps room for a sig_data in its first allocation");

/* `length` bytes as a C string that lives until the pool is emptied, for an exception text. */
static const char *spec_text(const char *spec, size_t length)
{
    NSMutableData *const text = [NSMutableData dataWithLength:length + 1];

    if (text == nil)
        return "";
    memcpy([text mutableBytes], spec, length);
    return [text bytes];
}

/* The exception for a string the reader gave up on. Nothing of the parse is left by now, so
   the texts come from the caller's string. */
static void raise_parse_error(const char *types, const struct sig_error *error)
    __attribute__((noreturn));
static void raise_parse_error(const char *types, const struct sig_error *error)
{
    const char *const at = types + error->at;

    switch (error->status) {
    case SIG_SIZE_UNSUPPORTED:
        _NSRaise(NSInvalidArgumentException,
                 @"NSGetSizeAndAlignment(): unsupported type encoding spec '%c' at '%s' in '%s'",
                 error->character, at, at);
    case SIG_SIZE_MALFORMED:
        _NSRaise(NSInvalidArgumentException,
                 @"NSGetSizeAndAlignment(): malformed %s spec at '%s' in '%s'", error->what, at,
                 at);
    case SIG_ARRAY_COUNT:
        _NSRaise(NSInvalidArgumentException,
                 @"NSGetSizeAndAlignment(): malformed array spec at '%s' in '%s' -- size "
                 @"is too large",
                 at, at);
    case SIG_STRUCT_SIZE:
        /* Open question (signature-probes.md, "struct larger than the address space"): what
           macOS does with such a struct is not measured. */
        _NSRaise(NSInvalidArgumentException,
                 @"NSGetSizeAndAlignment(): malformed struct spec at '%s' in '%s' -- size "
                 @"is too large",
                 at, at);
    case SIG_TOP_UNSUPPORTED:
        if (at[0] == '\0' || at[1] == '\0') {
            _NSRaise(NSInvalidArgumentException,
                     @"+[NSMethodSignature signatureWithObjCTypes:]: unsupported type encoding "
                     @"spec '%c'",
                     error->character);
        }
        _NSRaise(NSInvalidArgumentException,
                 @"+[NSMethodSignature signatureWithObjCTypes:]: unsupported type encoding spec "
                 @"'%c' in '%s'",
                 error->character, at);
    case SIG_TOP_RETURN:
        _NSRaise(NSInvalidArgumentException,
                 @"+[NSMethodSignature signatureWithObjCTypes:]: unsupported return type encoding "
                 @"spec '%s'",
                 spec_text(at, error->length));
    case SIG_TOP_ARRAY:
        _NSRaise(NSInvalidArgumentException,
                 @"+[NSMethodSignature signatureWithObjCTypes:]: array too small or too large in "
                 @"spec '%s'",
                 spec_text(at, error->length));
    case SIG_TOO_DEEP:
        /* Open question (signature-probes.md, "deep nesting"): macOS's limit, if it has one,
           is not measured. The text does not quote the string, which is long by nature. */
        _NSRaise(NSInvalidArgumentException,
                 @"+[NSMethodSignature signatureWithObjCTypes:]: type encoding spec is nested "
                 @"more than %d levels deep",
                 SIG_MOST_DEPTH);
    case SIG_OK:
    case SIG_NO_MEMORY:
    default:
        _NSRaise(NSMallocException,
                 @"*** +[NSMethodSignature signatureWithObjCTypes:]: no memory for the signature");
    }
}

static void free_data(struct sig_data *data)
{
    struct sig_parsed *const parsed = data->parsed;

    free(data->arg_infos);
    /* `data` is part of what this frees. */
    sig_parsed_free(parsed);
}

/*
 * One signature per type string, for as long as the process runs: callers compare signatures
 * by address and keep them without a reference. The table is keyed by the bytes of the string
 * itself, open addressing with linear probing, so a hit costs one hash of the string and no
 * allocation. An unfair lock guards it: a hit holds the lock for a few loads only, which is
 * cheaper than what a reader-writer lock costs to take, and it is not a lock that any other
 * code can hold.
 */
struct sig_slot {
    uint64_t hash;
    size_t length;
    const char *types;
    NSMethodSignature *signature;
};

static os_unfair_lock cache_lock = OS_UNFAIR_LOCK_INIT;
static struct sig_slot *cache_slots;
static size_t cache_capacity;
static size_t cache_count;

/* FNV-1a over the string, which also finds its length. */
static uint64_t hash_types(const char *types, size_t *length)
{
    uint64_t hash = 1469598103934665603ULL;
    const char *p = types;

    for (; *p != '\0'; p++) {
        hash ^= (unsigned char)*p;
        hash *= 1099511628211ULL;
    }
    *length = (size_t)(p - types);
    /* The table takes the low bits; fold the better-mixed high ones into them. */
    return hash ^ (hash >> 32);
}

/* With the lock held. The slot of the string, or the free slot where it belongs. */
static struct sig_slot *cache_find(const char *types, size_t length, uint64_t hash)
{
    const size_t mask = cache_capacity - 1;
    size_t i = (size_t)hash & mask;

    for (;;) {
        struct sig_slot *const slot = &cache_slots[i];
        if (slot->signature == nil)
            return slot;
        if (slot->hash == hash && slot->length == length && memcmp(slot->types, types, length) == 0)
            return slot;
        i = (i + 1) & mask;
    }
}

static NSMethodSignature *cache_lookup(const char *types, size_t length, uint64_t hash)
{
    if (cache_capacity == 0)
        return nil;
    return cache_find(types, length, hash)->signature;
}

/* With the lock held, and the string not in the table. At most three slots of four are in
   use, so a probe always ends. `types` must live as long as the signature. */
static void cache_insert(const char *types, size_t length, uint64_t hash,
                         NSMethodSignature *signature)
{
    if (cache_count + 1 > cache_capacity / 4 * 3) {
        struct sig_slot *const old = cache_slots;
        const size_t old_capacity = cache_capacity;
        const size_t capacity = old_capacity == 0 ? 64 : old_capacity * 2;
        struct sig_slot *const slots = calloc(capacity, sizeof(*slots));

        if (slots == NULL || capacity < old_capacity)
            abort();
        cache_slots = slots;
        cache_capacity = capacity;
        for (size_t i = 0; i < old_capacity; i++) {
            if (old[i].signature != nil)
                *cache_find(old[i].types, old[i].length, old[i].hash) = old[i];
        }
        free(old);
    }
    struct sig_slot *const slot = cache_find(types, length, hash);
    slot->hash = hash;
    slot->length = length;
    slot->types = types;
    slot->signature = signature;
    cache_count++;
}

/* The scalars of a type for the calling standard: members of structs and arrays, opened. */
static void add_scalars(const struct sig_type *type, size_t base, struct frame_value *value,
                        bool *whole)
{
    if (type->code == '{') {
        if (type->has_bitfield || type->incomplete)
            *whole = false;
        for (size_t i = 0; i < type->nfields; i++)
            add_scalars(type->fields[i], base + type->field_offsets[i], value, whole);
        return;
    }
    if (type->code == '[') {
        /* Elements without a size have no scalars, however many there are said to be. */
        if (type->element->size == 0)
            return;
        for (size_t i = 0; i < type->count && *whole; i++)
            add_scalars(type->element, base + i * type->element->size, value, whole);
        return;
    }
    if (type->size == 0)
        return;
    if (value->count == FRAME_MOST_SCALARS || type->size > 16) {
        *whole = false;
        return;
    }
    struct frame_scalar *const scalar = &value->scalars[value->count++];
    scalar->offset = (unsigned short)base;
    scalar->size = (unsigned char)type->size;
    if (type->code == 'f' || type->code == 'd')
        scalar->kind = FRAME_SCALAR_FLOAT;
    else if (type->code == 'D')
        scalar->kind = sizeof(long double) > 8 ? FRAME_SCALAR_X87 : FRAME_SCALAR_FLOAT;
    else
        scalar->kind = FRAME_SCALAR_INTEGER;
}

/* A type as the calling standard sees it. An array alone is not passed by value and a struct
   whose size is not known takes no place, so both have no size here. */
static void frame_value_of(const struct sig_type *type, struct frame_value *value)
{
    bool whole = true;

    memset(value, 0, sizeof(*value));
    value->aggregate = type->kind == SIG_STRUCT || type->code == '{';
    if (type->kind == SIG_VOID || type->kind == SIG_ARRAY)
        return;
    value->size = type->size;
    value->alignment = type->align < 1 ? 1 : type->align;
    if (type->size <= FRAME_MOST_SCALARS)
        add_scalars(type, 0, value, &whole);
    if (!whole || type->size > FRAME_MOST_SCALARS)
        value->count = 0;
}

static void fill_info(struct ns_sig_arg *info, const struct sig_type *type)
{
    info->size = type->size;
    info->code = type->code;
    info->object = type->code == '@';
    info->block = type->code == '@' && type->is_block;
    info->cstring = type->code == '*';
    info->members = type->code == '{' && info->place.slot == FRAME_SLOT_VECTOR &&
                    info->place.piece_count > 0 && frame_rules_native() == &frame_rules_arm64;
    info->unknown = type->code == '{' && type->size == 0;
}

static bool types_equal(const struct sig_type *a, const struct sig_type *b)
{
    return strcmp(a->key, b->key) == 0;
}

@interface NSMethodSignature () {
    struct sig_data *_data;
}
- (instancetype)_initWithData:(struct sig_data *)data;
- (const struct ns_sig_arg *)_returnInfo;
- (const struct ns_sig_arg *)_argumentInfoAtIndex:(unsigned long)index;
- (unsigned)_vectorCount;
@end

@implementation NSMethodSignature

- (instancetype)init
{
    [self release];
    return nil;
}

- (instancetype)_initWithData:(struct sig_data *)data
{
    self = [super init];
    _data = data;
    return self;
}

- (void)dealloc
{
    if (_data != NULL)
        free_data(_data);
    [super dealloc];
}

+ (NSMethodSignature *)signatureWithObjCTypes:(const char *)types
{
    if (types == NULL || types[0] == '\0')
        return nil;
    if (frame_rules_native() == NULL) {
        _NSRaise(NSInternalInconsistencyException,
                 @"*** +[NSMethodSignature signatureWithObjCTypes:]: this processor has no rules "
                 @"for where the arguments of a call are");
    }

    size_t length;
    const uint64_t hash = hash_types(types, &length);

    os_unfair_lock_lock(&cache_lock);
    NSMethodSignature *const found = cache_lookup(types, length, hash);
    os_unfair_lock_unlock(&cache_lock);
    /* The table keeps its signatures for good, so this one needs no reference here. */
    if (found != nil)
        return found;

    struct sig_error error;
    struct sig_parsed *const parsed = sig_parse(types, &error);
    if (parsed == NULL)
        raise_parse_error(types, &error);
    struct sig_data *const data = sig_parsed_allocate(parsed, sizeof(*data));
    if (data == NULL) {
        sig_parsed_free(parsed);
        error.status = SIG_NO_MEMORY;
        raise_parse_error(types, &error);
    }
    data->parsed = parsed;
    data->ret = parsed->ret;
    data->args = parsed->args;
    data->count = parsed->count;
    data->oneway = parsed->oneway;
    data->callable = parsed->callable;

    const struct frame_rules *const rules = frame_rules_native();
    struct frame_state state;
    struct frame_value value;

    frame_value_of(&data->ret, &value);
    rules->begin(&state, &value, &data->ret_info.place);
    fill_info(&data->ret_info, &data->ret);
    if (data->count > 0) {
        data->arg_infos = calloc(data->count, sizeof(*data->arg_infos));
        if (data->arg_infos == NULL)
            abort();
    }
    for (size_t i = 0; i < data->count; i++) {
        frame_value_of(&data->args[i], &value);
        rules->argument(&state, &value, &data->arg_infos[i].place);
        fill_info(&data->arg_infos[i], &data->args[i]);
    }
    data->vectors = state.vector;
    data->frame = data->count == 0 ? 0 : frame_length(rules, &state);
    /* More on the stack than a frame is made for: the sizes print, and nothing is called. */
    if (state.too_long)
        data->callable = false;

    NSMethodSignature *const signature = [[NSMethodSignature alloc] _initWithData:data];
    if (signature == nil) {
        free_data(data);
        return nil;
    }
    os_unfair_lock_lock(&cache_lock);
    /* Another thread may have made one meanwhile; the first stays the only one. */
    NSMethodSignature *const first = cache_lookup(types, length, hash);
    if (first == nil)
        cache_insert(parsed->types, length, hash, signature);
    os_unfair_lock_unlock(&cache_lock);
    if (first != nil) {
        [signature release];
        return first;
    }
    /* The reference from alloc is the table's. */
    return signature;
}

- (NSUInteger)numberOfArguments
{
    return _data->count;
}

- (const char *)getArgumentTypeAtIndex:(NSUInteger)idx
{
    if (idx >= _data->count) {
        _NSRaise(NSInvalidArgumentException,
                 @"-[NSMethodSignature getArgumentTypeAtIndex:]: index (%lu) out of bounds "
                 @"[0, %ld]",
                 (unsigned long)idx, (long)_data->count - 1);
    }
    return _data->args[idx].text;
}

- (NSUInteger)frameLength
{
    return _data->frame;
}

- (BOOL)isOneway
{
    return _data->oneway ? YES : NO;
}

- (const char *)methodReturnType
{
    return _data->ret.text;
}

- (NSUInteger)methodReturnLength
{
    return _data->ret.size;
}

- (BOOL)isEqual:(id)object
{
    if (self == object)
        return YES;
    if (object == nil || ![object isKindOfClass:[NSMethodSignature class]])
        return NO;
    const NSMethodSignature *const other = object;
    if (!types_equal(&_data->ret, &other->_data->ret) || _data->count != other->_data->count)
        return NO;
    for (size_t i = 0; i < _data->count; i++) {
        if (!types_equal(&_data->args[i], &other->_data->args[i]))
            return NO;
    }
    return YES;
}

- (NSUInteger)hash
{
    uint64_t hash = 1469598103934665603ULL;

    for (size_t i = 0; i <= _data->count; i++) {
        const char *const text = i == 0 ? _data->ret.text : _data->args[i - 1].text;
        for (const char *p = text; *p != '\0'; p++) {
            hash ^= (unsigned char)*p;
            hash *= 1099511628211ULL;
        }
        hash ^= 0xff;
        hash *= 1099511628211ULL;
    }
    return (NSUInteger)hash;
}

- (NSString *)description
{
    return [NSString stringWithFormat:@"<NSMethodSignature: %p>", (void *)self];
}

- (const struct ns_sig_arg *)_returnInfo
{
    return &_data->ret_info;
}

- (unsigned)_vectorCount
{
    return _data->vectors;
}

- (const struct ns_sig_arg *)_argumentInfoAtIndex:(unsigned long)index
{
    return &_data->arg_infos[index];
}

/* A function and not a method, so that it adds no selector to a public class; it is here
   because only the implementation sees the instance variable. */
bool _NSMethodSignatureIsCallable(NSMethodSignature *signature)
{
    return signature != nil && signature->_data->callable;
}

/* How a type is placed for the debug description, as macOS prints it. */
enum sig_print_mode {
    SIG_PRINT_PLACE,   /* in a register or on the stack */
    SIG_PRINT_HFA,     /* member slots of a homogeneous float aggregate in vector registers */
    SIG_PRINT_MEMORY,  /* inside an indirect struct: frame is the memory offset and size */
    SIG_PRINT_POINTER, /* below an explicit pointer: zero frames, memory offsets only */
    SIG_PRINT_INDIRECT /* the struct behind a byref argument or return value */
};

struct sig_print_pos {
    struct frame_place place;
    size_t memory;
};

/* How many types one return value or argument may print. macOS prints every element of every
   array, and a string can ask for more of them than there is memory: `^[65536[65536[65536c]]]`
   is 2^48 elements. An array that does not fit in what is left prints without its elements.
   The largest array of scalars that can be an argument, 65536 elements, fits. */
#define SIG_PRINT_MOST ((size_t)1 << 18)

/* How many types `type` prints, itself included; SIZE_MAX when that is not a number. */
static size_t print_count(const struct sig_type *type)
{
    size_t total = 1;

    if (type->code == '^') {
        if (type->nfields > 0 && type->fields[0]->kind != SIG_VOID) {
            const size_t inner = print_count(type->fields[0]);
            return inner == SIZE_MAX ? SIZE_MAX : inner + 1;
        }
        return 1;
    }
    if (type->code == '[') {
        const size_t each = print_count(type->element);
        if (type->count == 0)
            return 1;
        if (each > (SIZE_MAX - 1) / type->count)
            return SIZE_MAX;
        return 1 + each * type->count;
    }
    if (type->code != '{' || type->nfields == 0 || type->size == 0)
        return 1;
    for (size_t i = 0; i < type->nfields; i++) {
        const size_t inner = print_count(type->fields[i]);
        if (inner > SIZE_MAX - total)
            return SIZE_MAX;
        total += inner;
    }
    return total;
}

static NSString *sig_pad(size_t indent)
{
    return [@"" stringByPaddingToLength:indent withString:@" " startingAtIndex:0];
}

static void append_flags(NSMutableString *text, NSString *pad, const struct sig_type *type,
                         bool pointer_flag)
{
    NSMutableArray *const flags = [NSMutableArray array];
    const char code = type->code;

    if (code == '@') {
        [flags addObject:@"isObject"];
        if (type->is_block)
            [flags addObject:@"isBlock"];
    }
    else if (code == 'c' || code == 's' || code == 'i' || code == 'l' || code == 'q' ||
             code == 't') {
        [flags addObject:@"isSigned"];
    }
    else if (code == 'C' || code == 'S' || code == 'I' || code == 'L' || code == 'Q' ||
             code == 'T' || code == 'B') {
        [flags addObject:@"isUnsigned"];
    }
    else if (code == 'f' || code == 'd' || code == 'D') {
        [flags addObject:@"isFloat"];
    }
    else if (code == '*') {
        [flags addObject:@"isCString"];
    }
    else if (code == '{') {
        [flags addObject:@"isStruct"];
    }
    else if (code == '[') {
        [flags addObject:@"isArray"];
    }
    if (pointer_flag)
        [flags addObject:@"isPointer"];
    [text appendFormat:@"%@flags {%@}\n", pad, [flags componentsJoinedByString:@", "]];
}

static void append_modifiers(NSMutableString *text, NSString *pad, const struct sig_type *type)
{
    NSMutableArray *const modifiers = [NSMutableArray array];

    for (size_t i = 0; i < type->nmods; i++) {
        switch (type->mods[i]) {
        case 'r':
            [modifiers addObject:@"const"];
            break;
        case 'n':
            [modifiers addObject:@"in"];
            break;
        case 'N':
            [modifiers addObject:@"inout"];
            break;
        case 'o':
            [modifiers addObject:@"out"];
            break;
        case 'O':
            [modifiers addObject:@"bycopy"];
            break;
        case 'R':
            [modifiers addObject:@"byref"];
            break;
        case 'V':
            [modifiers addObject:@"oneway"];
            break;
        default:
            break;
        }
    }
    [text appendFormat:@"%@modifiers {%@}\n", pad, [modifiers componentsJoinedByString:@", "]];
}

static void append_type(NSMutableString *text, const struct sig_type *type,
                        enum sig_print_mode mode, struct sig_print_pos pos, size_t indent,
                        bool pointer_flag, size_t *budget)
{
    NSString *const pad = sig_pad(indent);
    long offset = 0;
    long size = 0;
    long adjust = 0;

    switch (mode) {
    case SIG_PRINT_PLACE:
    case SIG_PRINT_HFA:
        offset = pos.place.offset;
        size = pos.place.size;
        adjust = pos.place.adjust;
        break;
    case SIG_PRINT_MEMORY:
        offset = (long)pos.memory;
        size = (long)type->size;
        break;
    case SIG_PRINT_POINTER:
    case SIG_PRINT_INDIRECT:
    default:
        break;
    }

    /* macOS leaves the pointer flag off a pointer to void; every other pointer carries it. */
    const bool is_pointer =
        pointer_flag ||
        (type->code == '^' && !(type->nfields > 0 && type->fields[0]->kind == SIG_VOID));

    if (*budget > 0)
        *budget -= 1;
    [text appendFormat:@"%@type encoding (%c) '%s'\n", pad, type->code, type->text];
    append_flags(text, pad, type, is_pointer);
    append_modifiers(text, pad, type);
    [text
        appendFormat:@"%@frame {offset = %ld, offset adjust = 0, size = %ld, size adjust = %ld}\n",
                     pad, offset, size, adjust];
    [text appendFormat:@"%@memory {offset = %zu, size = %zu}\n", pad, pos.memory, type->size];
    if (type->class_name != NULL)
        [text appendFormat:@"%@    class '%s'\n", pad, type->class_name];

    if (type->code == '^') {
        if (type->nfields > 0 && type->fields[0]->kind != SIG_VOID) {
            struct sig_print_pos const child = {{0, 0, 0, 0, false}, 0};
            append_type(text, type->fields[0], SIG_PRINT_POINTER, child, indent + 4,
                        type->fields[0]->code == '[', budget);
        }
        return;
    }
    if (type->code == '[') {
        const size_t each = print_count(type->element);
        if (type->count == 0 || each > *budget / type->count)
            return;
        for (size_t i = 0; i < type->count; i++) {
            struct sig_print_pos child = pos;
            const size_t step = i * type->element->size;
            child.memory = pos.memory + step;
            if (mode == SIG_PRINT_PLACE) {
                child.place.offset = pos.place.offset + (long)step;
                child.place.size = (long)type->element->size;
                child.place.adjust = 0;
                append_type(text, type->element, SIG_PRINT_PLACE, child, indent + 4, false, budget);
            }
            else if (mode == SIG_PRINT_MEMORY) {
                append_type(text, type->element, SIG_PRINT_MEMORY, child, indent + 4, false,
                            budget);
            }
            else {
                append_type(text, type->element, SIG_PRINT_POINTER, child, indent + 4, false,
                            budget);
            }
        }
        return;
    }
    /* A struct of size zero has unknown contents (empty, or only bitfields); macOS prints no
       children for it. */
    if (type->code != '{' || type->nfields == 0 || type->size == 0)
        return;

    if (mode == SIG_PRINT_HFA) {
        size_t unit = 0;
        for (size_t i = 0; i < type->nfields; i++) {
            const struct sig_type *const field = type->fields[i];
            struct sig_print_pos child = pos;
            size_t units = 1;

            child.memory = pos.memory + type->field_offsets[i];
            child.place.offset = pos.place.offset + (long)(unit * 16);
            child.place.adjust = 0;
            if (field->code == '{') {
                units = field->hfa > 0 ? (size_t)field->hfa : 0;
                child.place.size = (long)units * 16;
                append_type(text, field, SIG_PRINT_HFA, child, indent + 4, false, budget);
            }
            else {
                child.place.size = 16;
                child.place.adjust = (long)field->size - 16;
                append_type(text, field, SIG_PRINT_PLACE, child, indent + 4, false, budget);
            }
            unit += units;
        }
        return;
    }
    for (size_t i = 0; i < type->nfields; i++) {
        const struct sig_type *const field = type->fields[i];
        struct sig_print_pos child = pos;
        const size_t step = type->field_offsets[i];

        child.memory = pos.memory + step;
        if (mode == SIG_PRINT_MEMORY) {
            append_type(text, field, SIG_PRINT_MEMORY, child, indent + 4, false, budget);
        }
        else if (mode == SIG_PRINT_POINTER) {
            append_type(text, field, SIG_PRINT_POINTER, child, indent + 4, false, budget);
        }
        else {
            child.place.offset = pos.place.offset + (long)step;
            child.place.size = (long)field->size;
            child.place.adjust = 0;
            append_type(text, field, SIG_PRINT_PLACE, child, indent + 4, false, budget);
        }
    }
}

/* Prints the return value or one argument at `indent`. A struct passed or returned by
   reference prints as an `out` pointer to the struct. */
static void append_value(NSMutableString *text, const struct sig_type *type,
                         const struct ns_sig_arg *info, size_t indent)
{
    struct sig_print_pos pos;
    size_t left = SIG_PRINT_MOST;
    size_t *const budget = &left;

    memset(&pos, 0, sizeof(pos));
    pos.place = info->place;
    if (info->place.indirect && info->place.slot != FRAME_SLOT_NONE) {
        NSString *const pad = sig_pad(indent);
        struct sig_print_pos child;

        memset(&child, 0, sizeof(child));

        [text appendFormat:@"%@type encoding (^) '^%s'\n", pad, type->text];
        [text appendFormat:@"%@flags {isPointer}\n", pad];
        [text appendFormat:@"%@modifiers {out}\n", pad];
        [text
            appendFormat:@"%@frame {offset = %ld, offset adjust = 0, size = 8, size adjust = 0}\n",
                         pad, info->place.offset];
        [text appendFormat:@"%@memory {offset = 0, size = 8}\n", pad];
        append_type(text, type, SIG_PRINT_INDIRECT, child, indent + 4, false, budget);
        return;
    }
    if (info->place.indirect) {
        append_type(text, type, SIG_PRINT_INDIRECT, pos, indent, false, budget);
        return;
    }
    append_type(text, type, info->members ? SIG_PRINT_HFA : SIG_PRINT_PLACE, pos, indent, false,
                budget);
}

- (NSString *)debugDescription
{
    NSMutableString *const text = [NSMutableString string];

    [text appendFormat:@"<NSMethodSignature: %p>\n", (void *)self];
    [text appendFormat:@"    number of arguments = %lu\n", (unsigned long)_data->count];
    [text appendFormat:@"    frame size = %lu\n", (unsigned long)_data->frame];
    /* Where a result in memory has a message function of its own. */
    [text appendFormat:@"    is special struct return? %s\n",
                       _data->ret_info.place.indirect && frame_rules_native() == &frame_rules_x86_64
                           ? "YES"
                           : "NO"];

    [text appendString:@"    return value: -------- -------- -------- --------\n"];
    append_value(text, &_data->ret, &_data->ret_info, 8);
    for (size_t i = 0; i < _data->count; i++) {
        [text appendFormat:@"    argument %lu: -------- -------- -------- --------\n",
                           (unsigned long)i];
        append_value(text, &_data->args[i], &_data->arg_infos[i], 8);
    }
    return text;
}

@end

const struct ns_sig_arg *_NSMethodSignatureReturnInfo(NSMethodSignature *signature)
{
    return [signature _returnInfo];
}

unsigned _NSMethodSignatureVectorCount(NSMethodSignature *signature)
{
    return [signature _vectorCount];
}

const struct ns_sig_arg *_NSMethodSignatureArgumentInfo(NSMethodSignature *signature,
                                                        unsigned long index)
{
    return [signature _argumentInfoAtIndex:index];
}
