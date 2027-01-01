/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "QuartzCorePrivate.h"

#include <objc/runtime.h>

static bool is_type(id object, const char *type)
{
    return [object isKindOfClass:[NSValue class]] && ![object isKindOfClass:[NSNumber class]] &&
           strcmp([object objCType], type) == 0;
}

/* A point, size or vector may also be given as an array of numbers. */
static int numbers_in(id object, double out[4])
{
    int n = 0;

    if (![object isKindOfClass:[NSArray class]] || [object count] > 4)
        return 0;
    for (id each in object) {
        if (![each isKindOfClass:[NSNumber class]])
            return 0;
        out[n++] = [each doubleValue];
    }
    return n;
}

struct ca_value value_of(id object, enum ca_type type)
{
    struct ca_value v = {.type = type};
    double n[4] = {0};
    int count;

    if (object == nil || object == [NSNull null])
        return CA_NO_VALUE;
    count = numbers_in(object, n);
    switch (type) {
    case CA_NUMBER:
        if (![object isKindOfClass:[NSNumber class]])
            return CA_NO_VALUE;
        v.number = [object doubleValue];
        return v;
    case CA_POINT:
        if (is_type(object, @encode(CGPoint)))
            [object getValue:&v.point size:sizeof(v.point)];
        else if (count == 2)
            v.point = (struct ca_point){n[0], n[1]};
        else
            return CA_NO_VALUE;
        return v;
    case CA_SIZE:
        if (is_type(object, @encode(CGSize)))
            [object getValue:&v.size size:sizeof(v.size)];
        else if (count == 2)
            v.size = (struct ca_size){n[0], n[1]};
        else
            return CA_NO_VALUE;
        return v;
    case CA_RECT:
        if (is_type(object, @encode(CGRect)))
            [object getValue:&v.rect size:sizeof(v.rect)];
        else if (count == 4)
            v.rect = (struct ca_rect){{n[0], n[1]}, {n[2], n[3]}};
        else
            return CA_NO_VALUE;
        return v;
    case CA_VECTOR:
        if (count != 3)
            return CA_NO_VALUE;
        v.vector = (struct ca_vector3){n[0], n[1], n[2]};
        return v;
    case CA_TRANSFORM:
        if (!is_type(object, @encode(CATransform3D)))
            return CA_NO_VALUE;
        [object getValue:&v.transform size:sizeof(v.transform)];
        return v;
    case CA_COLOR:
        /* Its components are read once CoreGraphics' colors are there; until then a color is kept
           and given back, and an animation of one goes from the one to the other. */
        v.color.source = object;
        return v;
    case CA_OBJECT:
        v.object = object;
        return v;
    case CA_NONE:
        break;
    }
    return CA_NO_VALUE;
}

/* As the type of the layer's own property. */
static id number_object(double number, unsigned property)
{
    if (property < 32)
        return [NSNumber numberWithBool:number != 0];
    switch (property) {
    case CA_P_OPACITY:
    case CA_P_SHADOW_OPACITY:
    case CA_P_MINIFICATION_FILTER_BIAS:
        return [NSNumber numberWithFloat:(float)number];
    case CA_P_MASKED_CORNERS:
    case CA_P_EDGE_ANTIALIASING_MASK:
    case CA_P_AUTORESIZING_MASK:
        return [NSNumber numberWithUnsignedInteger:(NSUInteger)number];
    default:
        return [NSNumber numberWithDouble:number];
    }
}

id object_of(const struct ca_value *v, unsigned property)
{
    switch (v->type) {
    case CA_NUMBER:
        return number_object(v->number, property);
    case CA_POINT:
        return [NSValue valueWithBytes:&v->point objCType:@encode(CGPoint)];
    case CA_SIZE:
        return [NSValue valueWithBytes:&v->size objCType:@encode(CGSize)];
    case CA_RECT:
        return [NSValue valueWithBytes:&v->rect objCType:@encode(CGRect)];
    case CA_TRANSFORM:
        return [NSValue valueWithBytes:&v->transform objCType:@encode(CATransform3D)];
    case CA_COLOR:
        return (id)v->color.source;
    case CA_OBJECT:
        return (id)v->object;
    case CA_VECTOR:
    case CA_NONE:
        break;
    }
    return nil;
}

/* Timing. */

NSString *fill_name(enum ca_fill fill)
{
    switch (fill) {
    case CA_FILL_FORWARDS:
        return kCAFillModeForwards;
    case CA_FILL_BACKWARDS:
        return kCAFillModeBackwards;
    case CA_FILL_BOTH:
        return kCAFillModeBoth;
    case CA_FILL_REMOVED:
        break;
    }
    return kCAFillModeRemoved;
}

enum ca_fill fill_named(NSString *name)
{
    if ([name isEqualToString:kCAFillModeForwards])
        return CA_FILL_FORWARDS;
    if ([name isEqualToString:kCAFillModeBackwards])
        return CA_FILL_BACKWARDS;
    if ([name isEqualToString:kCAFillModeBoth])
        return CA_FILL_BOTH;
    return CA_FILL_REMOVED;
}

static NSString *const timing_keys[] = {
    @"beginTime",   @"duration",       @"speed",        @"timeOffset",
    @"repeatCount", @"repeatDuration", @"autoreverses", @"fillMode",
};

static unsigned timing_index(NSString *key)
{
    unsigned i = 0;

    while (i < 8 && ![timing_keys[i] isEqualToString:key])
        i++;
    return i;
}

bool media_has_key(NSString *key)
{
    return timing_index(key) < 8;
}

id media_get(const struct ca_media *m, NSString *key)
{
    switch (timing_index(key)) {
    case 0:
        return [NSNumber numberWithDouble:m->begin];
    case 1:
        return [NSNumber numberWithDouble:m->duration];
    case 2:
        return [NSNumber numberWithFloat:(float)m->speed];
    case 3:
        return [NSNumber numberWithDouble:m->offset];
    case 4:
        return [NSNumber numberWithFloat:(float)m->repeat_count];
    case 5:
        return [NSNumber numberWithDouble:m->repeat_duration];
    case 6:
        return [NSNumber numberWithBool:m->autoreverses];
    case 7:
        return fill_name(m->fill);
    default:
        return nil;
    }
}

bool media_set(struct ca_media *m, NSString *key, id value)
{
    unsigned i = timing_index(key);
    double n = i < 7 ? [value doubleValue] : 0;

    switch (i) {
    case 0:
        m->begin = n;
        return true;
    case 1:
        m->duration = n;
        return true;
    case 2:
        m->speed = n;
        return true;
    case 3:
        m->offset = n;
        return true;
    case 4:
        m->repeat_count = n;
        return true;
    case 5:
        m->repeat_duration = n;
        return true;
    case 6:
        m->autoreverses = n != 0;
        return true;
    case 7:
        m->fill = fill_named(value);
        return true;
    default:
        return false;
    }
}

/* @dynamic properties. The key is in the selector: key, isKey, setKey:. */

static NSString *key_of(SEL selector)
{
    const char *name = sel_getName(selector);
    size_t length = strlen(name);
    char key[256];

    if (length > 4 && length < sizeof(key) && strncmp(name, "set", 3) == 0 &&
        name[length - 1] == ':') {
        memcpy(key, name + 3, length - 4);
        key[length - 4] = 0;
        /* "URL" of setURL: stays as it is. */
        if (!(key[0] >= 'A' && key[0] <= 'Z' && key[1] >= 'A' && key[1] <= 'Z') && key[0] >= 'A' &&
            key[0] <= 'Z')
            key[0] = (char)(key[0] - 'A' + 'a');
        return [NSString stringWithUTF8String:key];
    }
    return [NSString stringWithUTF8String:name];
}

#define NUMBER_ACCESSOR(name, ctype, message, make)                                                \
    static ctype get_##name(id self, SEL _cmd)                                                     \
    {                                                                                              \
        return (ctype)[[self valueForKey:key_of(_cmd)] message];                                   \
    }                                                                                              \
    static void set_##name(id self, SEL _cmd, ctype value)                                         \
    {                                                                                              \
        [self setValue:[NSNumber make:value] forKey:key_of(_cmd)];                                 \
    }

#define STRUCT_ACCESSOR(name, ctype)                                                               \
    static ctype get_##name(id self, SEL _cmd)                                                     \
    {                                                                                              \
        ctype value;                                                                               \
        NSValue *box = [self valueForKey:key_of(_cmd)];                                            \
        memset(&value, 0, sizeof(value));                                                          \
        if (is_type(box, @encode(ctype)))                                                          \
            [box getValue:&value size:sizeof(value)];                                              \
        return value;                                                                              \
    }                                                                                              \
    static void set_##name(id self, SEL _cmd, ctype value)                                         \
    {                                                                                              \
        [self setValue:[NSValue valueWithBytes:&value objCType:@encode(ctype)]                     \
                forKey:key_of(_cmd)];                                                              \
    }

NUMBER_ACCESSOR(double, double, doubleValue, numberWithDouble)
NUMBER_ACCESSOR(float, float, floatValue, numberWithFloat)
NUMBER_ACCESSOR(bool, bool, boolValue, numberWithBool)
NUMBER_ACCESSOR(char, signed char, charValue, numberWithChar)
NUMBER_ACCESSOR(int, int, intValue, numberWithInt)
NUMBER_ACCESSOR(uint, unsigned, unsignedIntValue, numberWithUnsignedInt)
NUMBER_ACCESSOR(long, long long, longLongValue, numberWithLongLong)
NUMBER_ACCESSOR(ulong, unsigned long long, unsignedLongLongValue, numberWithUnsignedLongLong)
STRUCT_ACCESSOR(point, CGPoint)
STRUCT_ACCESSOR(size, CGSize)
STRUCT_ACCESSOR(rect, CGRect)
STRUCT_ACCESSOR(transform, CATransform3D)

static id get_object(id self, SEL _cmd)
{
    return [self valueForKey:key_of(_cmd)];
}

static void set_object(id self, SEL _cmd, id value)
{
    [self setValue:value forKey:key_of(_cmd)];
}

static void set_copy(id self, SEL _cmd, id value)
{
    value = [value copy];
    [self setValue:value forKey:key_of(_cmd)];
    [value release];
}

static const struct {
    const char *type;
    IMP get, set;
} accessors[] = {
    {"d", (IMP)get_double, (IMP)set_double},
    {"f", (IMP)get_float, (IMP)set_float},
    {"B", (IMP)get_bool, (IMP)set_bool},
    {"c", (IMP)get_char, (IMP)set_char},
    {"i", (IMP)get_int, (IMP)set_int},
    {"I", (IMP)get_uint, (IMP)set_uint},
    {"q", (IMP)get_long, (IMP)set_long},
    {"Q", (IMP)get_ulong, (IMP)set_ulong},
    {@encode(CGPoint), (IMP)get_point, (IMP)set_point},
    {@encode(CGSize), (IMP)get_size, (IMP)set_size},
    {@encode(CGRect), (IMP)get_rect, (IMP)set_rect},
    {@encode(CATransform3D), (IMP)get_transform, (IMP)set_transform},
    {"@", (IMP)get_object, (IMP)set_object},
};

BOOL resolve_dynamic(Class cls, SEL selector)
{
    const char *key = [key_of(selector) UTF8String];
    bool set = strchr(sel_getName(selector), ':') != NULL;
    objc_property_t property = class_getProperty(cls, key);
    char *dynamic = property != NULL ? property_copyAttributeValue(property, "D") : NULL;
    char *type = dynamic != NULL ? property_copyAttributeValue(property, "T") : NULL;
    BOOL made = NO;

    for (size_t i = 0; type != NULL && i < sizeof(accessors) / sizeof(accessors[0]); i++) {
        char signature[256];
        IMP imp = set ? accessors[i].set : accessors[i].get;
        /* An object's type goes on with its class. */
        if (accessors[i].type[0] == '@' ? type[0] != '@' : strcmp(type, accessors[i].type) != 0)
            continue;
        if (set && type[0] == '@') {
            char *copies = property_copyAttributeValue(property, "C");
            if (copies != NULL)
                imp = (IMP)set_copy;
            free(copies);
        }
        snprintf(signature, sizeof(signature), set ? "v@:%s" : "%s@:", accessors[i].type);
        made = class_addMethod(cls, selector, imp, signature);
        break;
    }
    free(type);
    free(dynamic);
    return made;
}
