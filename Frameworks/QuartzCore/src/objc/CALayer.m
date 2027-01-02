/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* CALayer over the core's layer. The lock is held for the core's calls, and not while the program
   is asked for an action or told of a change. */

#include "QuartzCorePrivate.h"

#include <objc/runtime.h>
#include <pthread.h>
#include <stdlib.h>

CALayer *layer_of(const struct ca_layer *core)
{
    return core != NULL ? (CALayer *)core->owner : nil;
}

static CGPoint point_out(struct ca_point p)
{
    return (CGPoint){p.x, p.y};
}

static CGRect rect_out(struct ca_rect r)
{
    return (CGRect){{r.origin.x, r.origin.y}, {r.size.width, r.size.height}};
}

static struct ca_rect rect_in(CGRect r)
{
    return (struct ca_rect){{r.origin.x, r.origin.y}, {r.size.width, r.size.height}};
}

static NSString *name_of(unsigned property)
{
    return [NSString stringWithUTF8String:ca_property_info(property).name];
}

/* The strings that macOS gives where nothing was set. */
static id initial_object(unsigned property)
{
    switch (property) {
    case CA_P_CONTENTS_GRAVITY:
        return kCAGravityResize;
    case CA_P_CONTENTS_FORMAT:
        return kCAContentsFormatRGBA8Uint;
    case CA_P_MINIFICATION_FILTER:
    case CA_P_MAGNIFICATION_FILTER:
        return kCAFilterLinear;
    case CA_P_CORNER_CURVE:
        return kCACornerCurveCircular;
    default:
        return nil;
    }
}

/* The class's numbers are integers, whatever the property's type. */
static id number_of(const struct ca_value *v, unsigned property)
{
    if (property == CA_P_MASKED_CORNERS || property == CA_P_EDGE_ANTIALIASING_MASK)
        return object_of(v, property);
    return [NSNumber numberWithInt:(int)v->number];
}

static struct ca_value read_value(CALayer *self, unsigned property)
{
    struct ca_value v;

    lock_layers();
    v = ca_layer_get(&state_of(self)->core, property);
    unlock_layers();
    return v;
}

static id read_object(CALayer *self, unsigned property)
{
    struct ca_value v;
    id object;

    lock_layers();
    v = ca_layer_get(&state_of(self)->core, property);
    object = [object_of(&v, property) retain];
    unlock_layers();
    return object != nil ? [object autorelease] : initial_object(property);
}

/* Runs the action for a change that was made: `from` is the value before it. */
static void run_action(CALayer *self, id<CAAction> action, NSString *key, id from)
{
    struct layer_state *s = state_of(self);
    NSString *outer_key = s->changed_key;
    id outer_from = s->changed_from;

    s->changed_key = key;
    s->changed_from = from;
    [action runActionForKey:key object:self arguments:nil];
    s->changed_key = outer_key;
    s->changed_from = outer_from;
}

static void change(CALayer *self, unsigned property, const struct ca_value *value)
{
    struct layer_state *s = state_of(self);
    struct ca_thread *thread = this_thread();
    enum ca_status status;
    struct ca_value old;
    id<CAAction> action = nil;
    NSString *key = nil;
    id from = nil;

    lock_layers();
    if (s->model != nil) {
        /* A copy for the presentation is not in any transaction. */
        status = ca_layer_set(&s->core, property, value);
        unlock_layers();
        raise_status(status, self, name_of(property));
        return;
    }
    old = ca_layer_get(&s->core, property);
    if (value->type != CA_NONE && ca_value_equal(&old, value)) {
        unlock_layers();
        return;
    }
    if (!ca_disabled(thread)) {
        from = [object_of(&old, property) retain];
        unlock_layers();
        key = name_of(property);
        action = [(id)[self actionForKey:key] retain];
        lock_layers();
    }
    status = ca_change(thread, &s->core, property, value);
    unlock_layers();
    if (status == CA_OK && action != nil)
        run_action(self, action, key, from);
    [(id)action release];
    [from release];
    raise_status(status, self, name_of(property));
    if (status == CA_OK && property == CA_P_BOUNDS &&
        (old.rect.size.width != value->rect.size.width ||
         old.rect.size.height != value->rect.size.height))
        [self resizeSublayersWithOldSize:(CGSize){old.rect.size.width, old.rect.size.height}];
}

/* An event of the layer that is no change of a property. */
static void run_event(CALayer *self, NSString *event)
{
    id<CAAction> action;

    if (ca_disabled(this_thread()))
        return;
    action = [(id)[self actionForKey:event] retain];
    if (action != nil)
        run_action(self, action, event, nil);
    [(id)action release];
}

/* The first value of a key in a style and the styles inside it. */
static id style_value(NSDictionary *style, NSString *key)
{
    while (style != nil) {
        id value = [style objectForKey:key];
        if (value != nil)
            return value;
        style = [style objectForKey:@"style"];
    }
    return nil;
}

@implementation CALayer

struct layer_state *state_of(CALayer *layer)
{
    return layer->_state;
}

+ (BOOL)resolveInstanceMethod:(SEL)selector
{
    return resolve_dynamic(self, selector) || [super resolveInstanceMethod:selector];
}

+ (instancetype)layer
{
    return [[[self alloc] init] autorelease];
}

- (instancetype)init
{
    self = [super init];
    if (self != nil) {
        _state = calloc(1, sizeof(*_state));
        if (_state == NULL) {
            [self release];
            raise_no_memory();
        }
        ca_layer_init(&_state->core, &quartz_host, self);
        /* A class may have defaults of its own for the properties here. */
        if ([self class] != [CALayer class])
            [self takeDefaults];
    }
    return self;
}

- (void)takeDefaults
{
    IMP plain = [CALayer methodForSelector:@selector(defaultValueForKey:)];

    if ([[self class] methodForSelector:@selector(defaultValueForKey:)] == plain)
        return;
    for (unsigned i = 0; i < CA_PROPERTY_LIMIT; i++) {
        struct ca_property_info info = ca_property_info(i);
        struct ca_value v;
        if (info.name == NULL)
            continue;
        enum ca_status status = CA_OK;
        v = value_of([[self class] defaultValueForKey:name_of(i)], info.type);
        lock_layers();
        if (v.type != CA_NONE)
            status = ca_layer_set(&_state->core, i, &v);
        unlock_layers();
        if (status == CA_NO_MEMORY)
            raise_no_memory();
    }
}

/* Called for a presentation layer, to which the values come afterwards. A subclass copies its
   variables. */
- (instancetype)initWithLayer:(id)layer
{
    (void)layer;
    self = [super init];
    if (self != nil) {
        _state = calloc(1, sizeof(*_state));
        if (_state == NULL) {
            [self release];
            raise_no_memory();
        }
        ca_layer_init(&_state->core, &quartz_host, self);
    }
    return self;
}

- (void)showLayer:(CALayer *)layer
{
    struct layer_state *from = state_of(layer);
    enum ca_status status;

    lock_layers();
    /* What a subclass may have set is of no use here. */
    ca_layer_destroy(&_state->core);
    ca_layer_init(&_state->core, &quartz_host, self);
    status = ca_layer_present(
        &from->core, ca_layer_convert_time(NULL, &from->core, CACurrentMediaTime()), &_state->core);
    unlock_layers();
    _state->model = [layer retain];
    [_state->values release];
    _state->values = [from->values mutableCopy];
    [_state->name release];
    _state->name = [from->name copy];
    [_state->actions release];
    _state->actions = [from->actions copy];
    [_state->style release];
    _state->style = [from->style copy];
    if (status == CA_NO_MEMORY)
        raise_no_memory();
}

- (void)dealloc
{
    if (_state != NULL) {
        lock_layers();
        forget_animations(&_state->core);
        if (_state->model != nil)
            _state->core.parent = NULL;
        ca_layer_destroy(&_state->core);
        unlock_layers();
        objc_storeWeak(&_state->delegate, nil);
        [_state->layout_manager release];
        [_state->name release];
        [_state->actions release];
        [_state->style release];
        [_state->values release];
        [_state->above release];
        [_state->model release];
        free(_state);
    }
    [super dealloc];
}

- (instancetype)presentationLayer
{
    CALayer *copy;

    if (_state->model != nil)
        return self;
    if (!_state->core.shown)
        return nil;
    if (_state->copy != nil && _state->copy_turn == this_turn() && pthread_main_np())
        return [[_state->copy retain] autorelease];
    copy = [[[[self class] alloc] initWithLayer:self] autorelease];
    [copy showLayer:self];
    if (copy != nil && pthread_main_np()) {
        /* The turn has an end when the run loop is asked for one. */
        quartz_host.arm(NULL, this_thread());
        keep_for_turn(copy);
        _state->copy = copy;
        _state->copy_turn = this_turn();
    }
    return copy;
}

- (instancetype)modelLayer
{
    return _state->model != nil ? [[(id)_state->model retain] autorelease] : self;
}

- (void)setHosted:(BOOL)hosted
{
    struct ca_thread *thread = this_thread();
    enum ca_status status;

    lock_layers();
    status = ca_reserve(thread);
    if (status == CA_OK) {
        ca_layer_set_hosted(&_state->core, hosted);
        ca_mark(thread, &_state->core, CA_P_SUBLAYERS);
    }
    unlock_layers();
    raise_status(status, self, @"the host");
}

/* Key-value coding. */

/* Nil where the value is 0 or the identity, but for the switches. */
+ (id)defaultValueForKey:(NSString *)key
{
    unsigned property;
    enum ca_field field;
    struct ca_value v;
    id object;

    if ([key isEqualToString:@"duration"])
        return [NSNumber numberWithDouble:INFINITY];
    if ([key isEqualToString:@"speed"])
        return [NSNumber numberWithInt:1];
    if ([key isEqualToString:@"fillMode"])
        return kCAFillModeRemoved;
    if (!ca_property_find([key UTF8String], &property, &field) || field != CA_FIELD_WHOLE)
        return nil;
    v = ca_property_initial(property);
    switch (v.type) {
    case CA_NUMBER:
        if (property >= 32)
            return v.number == 0 ? nil : number_of(&v, property);
        break;
    case CA_POINT:
        if (v.point.x == 0 && v.point.y == 0)
            return nil;
        break;
    case CA_RECT:
        if (v.rect.size.width == 0 && v.rect.size.height == 0)
            return nil;
        break;
    case CA_TRANSFORM:
        return nil;
    default:
        break;
    }
    object = object_of(&v, property);
    return object != nil ? object : initial_object(property);
}

+ (BOOL)needsDisplayForKey:(NSString *)key
{
    (void)key;
    return NO;
}

- (BOOL)shouldArchiveValueForKey:(NSString *)key
{
    id value = [self valueForKey:key];
    unsigned property;
    enum ca_field field;

    if (value == nil || [value isEqual:[[self class] defaultValueForKey:key]])
        return NO;
    if (ca_property_find([key UTF8String], &property, &field) && field == CA_FIELD_WHOLE) {
        struct ca_value now = read_value(self, property);
        struct ca_value initial = ca_property_initial(property);
        return !ca_value_equal(&now, &initial);
    }
    return YES;
}

- (id)valueForKey:(NSString *)key
{
    unsigned property;
    enum ca_field field;
    id value;

    if (ca_property_find([key UTF8String], &property, &field) && field == CA_FIELD_WHOLE)
        return read_object(self, property);
    if (media_has_key(key)) {
        struct ca_media m;
        lock_layers();
        m = ca_layer_media(&_state->core);
        unlock_layers();
        return media_get(&m, key);
    }
    if ([key isEqualToString:@"frame"])
        return [NSValue valueWithRect:NSRectFromCGRect([self frame])];
    if ([key isEqualToString:@"sublayers"])
        return [self sublayers];
    if ([key isEqualToString:@"superlayer"])
        return [self superlayer];
    if ([key isEqualToString:@"mask"])
        return [self mask];
    if ([key isEqualToString:@"delegate"])
        return [self delegate];
    if ([key isEqualToString:@"layoutManager"])
        return [self layoutManager];
    if ([key isEqualToString:@"name"])
        return [self name];
    if ([key isEqualToString:@"actions"])
        return [self actions];
    if ([key isEqualToString:@"style"])
        return [self style];
    lock_layers();
    value = [[_state->values objectForKey:key] retain];
    unlock_layers();
    if (value != nil)
        return [value autorelease];
    value = style_value(_state->style, key);
    return value != nil ? value : [[self class] defaultValueForKey:key];
}

- (void)setValue:(id)value forKey:(NSString *)key
{
    unsigned property;
    enum ca_field field;
    id<CAAction> action;
    id from;

    if (ca_property_find([key UTF8String], &property, &field) && field == CA_FIELD_WHOLE) {
        enum ca_type type = ca_property_info(property).type;
        struct ca_value v = value_of(value, type);
        /* No value sets a number or a structure back. */
        if (value == nil && type != CA_OBJECT && type != CA_COLOR)
            v = ca_property_initial(property);
        else if (value != nil && v.type == CA_NONE)
            raise_status(CA_INVALID, self, key);
        change(self, property, &v);
        return;
    }
    if (media_has_key(key)) {
        struct ca_media m;
        lock_layers();
        m = ca_layer_media(&_state->core);
        unlock_layers();
        media_set(&m, key, value);
        [self setMedia:&m];
        return;
    }
    if ([key isEqualToString:@"frame"])
        [self setFrame:NSRectToCGRect([value rectValue])];
    else if ([key isEqualToString:@"sublayers"])
        [self setSublayers:value];
    else if ([key isEqualToString:@"mask"])
        [self setMask:value];
    else if ([key isEqualToString:@"delegate"])
        [self setDelegate:value];
    else if ([key isEqualToString:@"layoutManager"])
        [self setLayoutManager:value];
    else if ([key isEqualToString:@"name"])
        [self setName:value];
    else if ([key isEqualToString:@"actions"])
        [self setActions:value];
    else if ([key isEqualToString:@"style"])
        [self setStyle:value];
    else {
        bool quiet = _state->model != nil || ca_disabled(this_thread());
        from = quiet ? nil : [[self valueForKey:key] retain];
        action = quiet ? nil : [(id)[self actionForKey:key] retain];
        lock_layers();
        if (_state->values == nil)
            _state->values = [[NSMutableDictionary alloc] init];
        if (value != nil)
            [_state->values setObject:value forKey:key];
        else
            [_state->values removeObjectForKey:key];
        unlock_layers();
        if (action != nil)
            run_action(self, action, key, from);
        [(id)action release];
        [from release];
        if (_state->model == nil && [[self class] needsDisplayForKey:key])
            [self setNeedsDisplay];
    }
}

- (id)valueForKeyPath:(NSString *)keyPath
{
    unsigned property;
    enum ca_field field;
    NSRange dot = [keyPath rangeOfString:@"."];
    id first;

    if (dot.location == NSNotFound)
        return [self valueForKey:keyPath];
    if (ca_property_find([keyPath UTF8String], &property, &field)) {
        struct ca_value whole = read_value(self, property);
        struct ca_value part = ca_value_get(&whole, field);
        return object_of(&part, CA_PROPERTY_LIMIT);
    }
    first = [self valueForKey:[keyPath substringToIndex:dot.location]];
    return [first valueForKeyPath:[keyPath substringFromIndex:dot.location + 1]];
}

- (void)setValue:(id)value forKeyPath:(NSString *)keyPath
{
    unsigned property;
    enum ca_field field;
    NSRange dot = [keyPath rangeOfString:@"."];

    if (dot.location == NSNotFound) {
        [self setValue:value forKey:keyPath];
        return;
    }
    if (ca_property_find([keyPath UTF8String], &property, &field)) {
        struct ca_value whole = read_value(self, property);
        struct ca_value part = value_of(value, ca_field_type(whole.type, field));
        if (!ca_value_set(&whole, field, &part))
            raise_status(CA_INVALID, self, keyPath);
        change(self, property, &whole);
        return;
    }
    [[self valueForKey:[keyPath substringToIndex:dot.location]]
          setValue:value
        forKeyPath:[keyPath substringFromIndex:dot.location + 1]];
}

/* Properties. */

#define SWITCH(get, set, property)                                                                 \
    -(BOOL)get                                                                                     \
    {                                                                                              \
        return read_value(self, property).number != 0;                                             \
    }                                                                                              \
    -(void)set : (BOOL)flag                                                                        \
    {                                                                                              \
        struct ca_value v = ca_number(flag ? 1 : 0);                                               \
        change(self, property, &v);                                                                \
    }

#define NUMBER(get, set, ctype, property)                                                          \
    -(ctype)get                                                                                    \
    {                                                                                              \
        return (ctype)read_value(self, property).number;                                           \
    }                                                                                              \
    -(void)set : (ctype)number                                                                     \
    {                                                                                              \
        struct ca_value v = ca_number((double)number);                                             \
        change(self, property, &v);                                                                \
    }

#define STRUCT(get, set, ctype, member, kind, property)                                            \
    -(ctype)get                                                                                    \
    {                                                                                              \
        struct ca_value v = read_value(self, property);                                            \
        ctype r;                                                                                   \
        _Static_assert(sizeof(r) == sizeof(v.member), "laid out alike");                           \
        memcpy(&r, &v.member, sizeof(r));                                                          \
        return r;                                                                                  \
    }                                                                                              \
    -(void)set : (ctype)value                                                                      \
    {                                                                                              \
        struct ca_value v = {.type = kind};                                                        \
        memcpy(&v.member, &value, sizeof(value));                                                  \
        change(self, property, &v);                                                                \
    }

#define OBJECT(get, set, ctype, property)                                                          \
    -(ctype)get                                                                                    \
    {                                                                                              \
        return read_object(self, property);                                                        \
    }                                                                                              \
    -(void)set : (ctype)object                                                                     \
    {                                                                                              \
        struct ca_value v = value_of(object, CA_OBJECT);                                           \
        change(self, property, &v);                                                                \
    }

#define COPIED(get, set, ctype, property)                                                          \
    -(ctype)get                                                                                    \
    {                                                                                              \
        return read_object(self, property);                                                        \
    }                                                                                              \
    -(void)set : (ctype)object                                                                     \
    {                                                                                              \
        struct ca_value v;                                                                         \
        object = [object copy];                                                                    \
        v = value_of(object, CA_OBJECT);                                                           \
        change(self, property, &v);                                                                \
        [object release];                                                                          \
    }

#define REFERENCE(get, set, ctype, property)                                                       \
    -(ctype)get                                                                                    \
    {                                                                                              \
        return (ctype)read_object(self, property);                                                 \
    }                                                                                              \
    -(void)set : (ctype)object                                                                     \
    {                                                                                              \
        struct ca_value v = value_of((id)object, ca_property_info(property).type);                 \
        change(self, property, &v);                                                                \
    }

/* clang-format off */
SWITCH(isHidden, setHidden, CA_P_HIDDEN)
SWITCH(isDoubleSided, setDoubleSided, CA_P_DOUBLE_SIDED)
SWITCH(isGeometryFlipped, setGeometryFlipped, CA_P_GEOMETRY_FLIPPED)
SWITCH(masksToBounds, setMasksToBounds, CA_P_MASKS_TO_BOUNDS)
SWITCH(isOpaque, setOpaque, CA_P_OPAQUE)
SWITCH(needsDisplayOnBoundsChange, setNeedsDisplayOnBoundsChange, CA_P_NEEDS_DISPLAY_ON_BOUNDS_CHANGE)
SWITCH(drawsAsynchronously, setDrawsAsynchronously, CA_P_DRAWS_ASYNCHRONOUSLY)
SWITCH(allowsEdgeAntialiasing, setAllowsEdgeAntialiasing, CA_P_ALLOWS_EDGE_ANTIALIASING)
SWITCH(allowsGroupOpacity, setAllowsGroupOpacity, CA_P_ALLOWS_GROUP_OPACITY)
SWITCH(shouldRasterize, setShouldRasterize, CA_P_SHOULD_RASTERIZE)
NUMBER(zPosition, setZPosition, CGFloat, CA_P_Z_POSITION)
NUMBER(anchorPointZ, setAnchorPointZ, CGFloat, CA_P_ANCHOR_POINT_Z)
NUMBER(opacity, setOpacity, float, CA_P_OPACITY)
NUMBER(contentsScale, setContentsScale, CGFloat, CA_P_CONTENTS_SCALE)
NUMBER(minificationFilterBias, setMinificationFilterBias, float, CA_P_MINIFICATION_FILTER_BIAS)
NUMBER(cornerRadius, setCornerRadius, CGFloat, CA_P_CORNER_RADIUS)
NUMBER(maskedCorners, setMaskedCorners, CACornerMask, CA_P_MASKED_CORNERS)
NUMBER(borderWidth, setBorderWidth, CGFloat, CA_P_BORDER_WIDTH)
NUMBER(shadowOpacity, setShadowOpacity, float, CA_P_SHADOW_OPACITY)
NUMBER(shadowRadius, setShadowRadius, CGFloat, CA_P_SHADOW_RADIUS)
NUMBER(edgeAntialiasingMask, setEdgeAntialiasingMask, CAEdgeAntialiasingMask, CA_P_EDGE_ANTIALIASING_MASK)
NUMBER(rasterizationScale, setRasterizationScale, CGFloat, CA_P_RASTERIZATION_SCALE)
NUMBER(autoresizingMask, setAutoresizingMask, CAAutoresizingMask, CA_P_AUTORESIZING_MASK)
STRUCT(bounds, setBounds, CGRect, rect, CA_RECT, CA_P_BOUNDS)
STRUCT(position, setPosition, CGPoint, point, CA_POINT, CA_P_POSITION)
STRUCT(anchorPoint, setAnchorPoint, CGPoint, point, CA_POINT, CA_P_ANCHOR_POINT)
STRUCT(transform, setTransform, CATransform3D, transform, CA_TRANSFORM, CA_P_TRANSFORM)
STRUCT(sublayerTransform, setSublayerTransform, CATransform3D, transform, CA_TRANSFORM, CA_P_SUBLAYER_TRANSFORM)
STRUCT(contentsRect, setContentsRect, CGRect, rect, CA_RECT, CA_P_CONTENTS_RECT)
STRUCT(contentsCenter, setContentsCenter, CGRect, rect, CA_RECT, CA_P_CONTENTS_CENTER)
STRUCT(shadowOffset, setShadowOffset, CGSize, size, CA_SIZE, CA_P_SHADOW_OFFSET)
OBJECT(contents, setContents, id, CA_P_CONTENTS)
COPIED(contentsGravity, setContentsGravity, CALayerContentsGravity, CA_P_CONTENTS_GRAVITY)
COPIED(contentsFormat, setContentsFormat, CALayerContentsFormat, CA_P_CONTENTS_FORMAT)
COPIED(minificationFilter, setMinificationFilter, CALayerContentsFilter, CA_P_MINIFICATION_FILTER)
COPIED(magnificationFilter, setMagnificationFilter, CALayerContentsFilter, CA_P_MAGNIFICATION_FILTER)
COPIED(cornerCurve, setCornerCurve, CALayerCornerCurve, CA_P_CORNER_CURVE)
OBJECT(compositingFilter, setCompositingFilter, id, CA_P_COMPOSITING_FILTER)
COPIED(filters, setFilters, NSArray *, CA_P_FILTERS)
COPIED(backgroundFilters, setBackgroundFilters, NSArray *, CA_P_BACKGROUND_FILTERS)
REFERENCE(backgroundColor, setBackgroundColor, CGColorRef, CA_P_BACKGROUND_COLOR)
REFERENCE(borderColor, setBorderColor, CGColorRef, CA_P_BORDER_COLOR)
REFERENCE(shadowColor, setShadowColor, CGColorRef, CA_P_SHADOW_COLOR)
REFERENCE(shadowPath, setShadowPath, CGPathRef, CA_P_SHADOW_PATH)
/* clang-format on */

- (CGRect)frame
{
    CGRect r;

    lock_layers();
    r = rect_out(ca_layer_frame(&_state->core));
    unlock_layers();
    return r;
}

- (void)setFrame:(CGRect)frame
{
    /* The core works the two properties out on a layer that is not in the tree. */
    struct ca_layer moved;
    enum ca_status status;
    struct ca_value v;

    lock_layers();
    moved = _state->core;
    status = ca_layer_set_frame(&moved, rect_in(frame));
    unlock_layers();
    raise_status(status, self, @"frame");
    v = (struct ca_value){.type = CA_POINT, .point = moved.position};
    change(self, CA_P_POSITION, &v);
    v = (struct ca_value){.type = CA_RECT, .rect = moved.bounds};
    change(self, CA_P_BOUNDS, &v);
}

- (BOOL)contentsAreFlipped
{
    BOOL flipped = NO;

    lock_layers();
    for (const struct ca_layer *l = &_state->core; l != NULL; l = l->parent)
        flipped ^= (l->switches >> CA_P_GEOMETRY_FLIPPED) & 1;
    unlock_layers();
    return flipped;
}

- (NSString *)name
{
    return [[_state->name retain] autorelease];
}

- (void)setName:(NSString *)name
{
    name = [name copy];
    [_state->name release];
    _state->name = name;
}

- (id<CALayerDelegate>)delegate
{
    return objc_loadWeak(&_state->delegate);
}

- (void)setDelegate:(id<CALayerDelegate>)delegate
{
    objc_storeWeak(&_state->delegate, delegate);
}

- (NSDictionary *)style
{
    return [[_state->style retain] autorelease];
}

- (void)setStyle:(NSDictionary *)style
{
    style = [style copy];
    [_state->style release];
    _state->style = style;
}

- (NSDictionary<NSString *, id<CAAction>> *)actions
{
    return [[_state->actions retain] autorelease];
}

- (void)setActions:(NSDictionary<NSString *, id<CAAction>> *)actions
{
    actions = [actions copy];
    [_state->actions release];
    _state->actions = actions;
}

/* Timing. */

- (void)setMedia:(const struct ca_media *)media
{
    struct ca_thread *thread = this_thread();
    enum ca_status status = CA_OK;

    lock_layers();
    if (_state->model == nil)
        status = ca_reserve(thread);
    if (status == CA_OK)
        status = ca_layer_set_media(&_state->core, media);
    if (status == CA_OK && _state->model == nil)
        ca_mark(thread, &_state->core, CA_P_TIMING);
    if (status == CA_OK)
        watch_animations(NULL);
    unlock_layers();
    raise_status(status, self, @"timing");
}

- (struct ca_media)media
{
    struct ca_media m;

    lock_layers();
    m = ca_layer_media(&_state->core);
    unlock_layers();
    return m;
}

#define TIMING(get, set, ctype, field)                                                             \
    -(ctype)get                                                                                    \
    {                                                                                              \
        return (ctype)[self media].field;                                                          \
    }                                                                                              \
    -(void)set : (ctype)value                                                                      \
    {                                                                                              \
        struct ca_media m = [self media];                                                          \
        m.field = value;                                                                           \
        [self setMedia:&m];                                                                        \
    }

/* clang-format off */
TIMING(beginTime, setBeginTime, CFTimeInterval, begin)
TIMING(duration, setDuration, CFTimeInterval, duration)
TIMING(speed, setSpeed, float, speed)
TIMING(timeOffset, setTimeOffset, CFTimeInterval, offset)
TIMING(repeatCount, setRepeatCount, float, repeat_count)
TIMING(repeatDuration, setRepeatDuration, CFTimeInterval, repeat_duration)
TIMING(autoreverses, setAutoreverses, BOOL, autoreverses)
/* clang-format on */

- (CAMediaTimingFillMode)fillMode
{
    return fill_name([self media].fill);
}

- (void)setFillMode:(CAMediaTimingFillMode)mode
{
    struct ca_media m = [self media];

    m.fill = fill_named(mode);
    [self setMedia:&m];
}

/* The tree. */

/* The superlayer of a copy is a copy, which it keeps from when it is first asked for. */
static void set_above(CALayer *self, CALayer *above)
{
    struct layer_state *s = state_of(self);

    lock_layers();
    if (s->above == nil && above != nil) {
        s->above = [above retain];
        s->core.parent = &state_of(above)->core;
    }
    unlock_layers();
}

static CALayer *parent_of(CALayer *self)
{
    struct layer_state *s = state_of(self);
    bool missing = s->model != nil && s->above == nil;
    struct ca_layer *from = missing ? &state_of(s->model)->core : &s->core;
    CALayer *parent;

    lock_layers();
    parent = [(from->parent != NULL ? retain_layer(from->parent) : nil) autorelease];
    unlock_layers();
    if (!missing)
        return parent;
    /* Without the lock: a copy may be of the program's class. */
    parent = [parent presentationLayer];
    set_above(self, parent);
    return parent;
}

static void find_parents(CALayer *self)
{
    while (self != nil && state_of(self)->model != nil)
        self = parent_of(self);
}

- (CALayer *)superlayer
{
    return parent_of(self);
}

/* The copy of a layer of the model, below this copy. */
- (CALayer *)copyBelow:(CALayer *)layer
{
    CALayer *copy = [layer presentationLayer];

    if (copy != nil)
        set_above(copy, self);
    return copy;
}

- (NSArray<__kindof CALayer *> *)sublayers
{
    struct ca_layer *from = _state->model != nil ? &state_of(_state->model)->core : &_state->core;
    NSMutableArray *list = nil;

    lock_layers();
    if (from->child_count > 0) {
        list = [NSMutableArray arrayWithCapacity:from->child_count];
        for (uint32_t i = 0; i < from->child_count; i++)
            [list addObject:layer_of(from->children[i])];
    }
    unlock_layers();
    if (_state->model != nil && list != nil) {
        NSMutableArray *copies = [NSMutableArray arrayWithCapacity:[list count]];
        for (CALayer *each in list) {
            CALayer *copy = [self copyBelow:each];
            if (copy != nil)
                [copies addObject:copy];
        }
        list = copies;
    }
    return list;
}

- (CALayer *)mask
{
    struct ca_layer *from = _state->model != nil ? &state_of(_state->model)->core : &_state->core;
    CALayer *mask;

    lock_layers();
    mask = [[layer_of(from->mask) retain] autorelease];
    unlock_layers();
    return mask != nil && _state->model != nil ? [self copyBelow:mask] : mask;
}

- (void)refuseChange
{
    if (_state->model != nil)
        [NSException raise:NSInternalInconsistencyException
                    format:@"%@ is a presentation layer; its tree cannot be changed", self];
}

- (void)insert:(CALayer *)layer at:(size_t)index
{
    struct ca_thread *thread = this_thread();
    enum ca_status status;
    struct ca_layer *core;
    struct ca_layer *old;
    bool was_mask;

    [self refuseChange];
    if (layer == nil)
        return;
    [layer refuseChange];
    core = &state_of(layer)->core;
    lock_layers();
    old = core->parent;
    was_mask = core->is_mask;
    status = ca_reserve(thread);
    if (status == CA_OK)
        status = ca_layer_insert(&_state->core, core, index);
    if (status == CA_OK) {
        ca_mark(thread, &_state->core, CA_P_SUBLAYERS);
        if (old != NULL && old != &_state->core && ca_reserve(thread) == CA_OK)
            ca_mark(thread, old, was_mask ? CA_P_MASK : CA_P_SUBLAYERS);
    }
    unlock_layers();
    raise_status(status, layer, @"the place in the tree");
    if (status == CA_OK && old != &_state->core) {
        run_event(layer, kCAOnOrderIn);
        [self invalidateLayout];
    }
}

- (void)addSublayer:(CALayer *)layer
{
    [self insert:layer at:SIZE_MAX];
}

- (void)insertSublayer:(CALayer *)layer atIndex:(unsigned)idx
{
    [self insert:layer at:idx];
}

/* Where the sibling stands when `without` is not counted. */
- (size_t)placeOf:(CALayer *)sibling without:(CALayer *)without
{
    size_t place = 0;

    for (uint32_t i = 0; i < _state->core.child_count; i++) {
        CALayer *each = layer_of(_state->core.children[i]);
        if (each == sibling)
            return place;
        place += each != without;
    }
    return SIZE_MAX;
}

- (void)insertSublayer:(CALayer *)layer below:(CALayer *)sibling
{
    size_t place;

    lock_layers();
    place = [self placeOf:sibling without:layer];
    unlock_layers();
    [self insert:layer at:place == SIZE_MAX ? 0 : place];
}

- (void)insertSublayer:(CALayer *)layer above:(CALayer *)sibling
{
    size_t place;

    lock_layers();
    place = [self placeOf:sibling without:layer];
    unlock_layers();
    [self insert:layer at:place == SIZE_MAX ? place : place + 1];
}

- (void)replaceSublayer:(CALayer *)oldLayer with:(CALayer *)newLayer
{
    size_t place;

    if (oldLayer == newLayer)
        return;
    lock_layers();
    place = [self placeOf:oldLayer without:newLayer];
    unlock_layers();
    if (place == SIZE_MAX)
        return;
    if (newLayer != nil)
        [self insert:newLayer at:place];
    [oldLayer removeFromSuperlayer];
}

- (void)setSublayers:(NSArray<__kindof CALayer *> *)sublayers
{
    NSArray *old = [self sublayers];

    [self refuseChange];
    sublayers = [[sublayers copy] autorelease];
    for (CALayer *each in old) {
        if (![sublayers containsObject:each])
            [each removeFromSuperlayer];
    }
    for (CALayer *each in sublayers)
        [self insert:each at:SIZE_MAX];
    run_event(self, @"sublayers");
}

- (void)removeFromSuperlayer
{
    struct ca_thread *thread = this_thread();
    enum ca_status status = CA_SAME;
    struct ca_layer *parent;
    CALayer *above = nil;

    [self refuseChange];
    [[self retain] autorelease];
    lock_layers();
    parent = _state->core.parent;
    if (parent != NULL) {
        status = ca_reserve(thread);
        if (status == CA_OK) {
            above = retain_layer(parent);
            ca_mark(thread, parent, _state->core.is_mask ? CA_P_MASK : CA_P_SUBLAYERS);
            ca_layer_remove(&_state->core);
        }
    }
    unlock_layers();
    raise_status(status, self, @"the place in the tree");
    if (status == CA_OK) {
        run_event(self, kCAOnOrderOut);
        [above invalidateLayout];
    }
    [above release];
}

- (void)setMask:(CALayer *)mask
{
    struct ca_thread *thread = this_thread();
    enum ca_status status;

    [self refuseChange];
    [mask refuseChange];
    lock_layers();
    status = ca_reserve(thread);
    if (status == CA_OK)
        status = ca_layer_set_mask(&_state->core, mask != nil ? &state_of(mask)->core : NULL);
    if (status == CA_OK)
        ca_mark(thread, &_state->core, CA_P_MASK);
    unlock_layers();
    raise_status(status, mask, @"the place as a mask");
    if (status == CA_OK)
        run_event(self, @"mask");
}

/* Geometry between layers. */

static bool convert(CALayer *from, CALayer *to, struct ca_point p, struct ca_point *out)
{
    bool ok;

    find_parents(from);
    find_parents(to);
    lock_layers();
    ok = ca_layer_convert_point(&state_of(from)->core, &state_of(to)->core, p, out);
    unlock_layers();
    return ok;
}

/* A point that cannot be carried over comes back as it is. */
- (CGPoint)convertPoint:(CGPoint)p fromLayer:(CALayer *)l
{
    struct ca_point r = {p.x, p.y};

    if (l == nil) {
        CGPoint origin = [self frame].origin;
        return (CGPoint){p.x - origin.x, p.y - origin.y};
    }
    return convert(l, self, r, &r) ? point_out(r) : p;
}

- (CGPoint)convertPoint:(CGPoint)p toLayer:(CALayer *)l
{
    struct ca_point r = {p.x, p.y};

    if (l == nil) {
        CGPoint origin = [self frame].origin;
        return (CGPoint){p.x + origin.x, p.y + origin.y};
    }
    return convert(self, l, r, &r) ? point_out(r) : p;
}

static CGRect convert_rect(CALayer *from, CALayer *to, CGRect r)
{
    struct ca_rect out;
    bool ok;

    find_parents(from);
    find_parents(to);
    lock_layers();
    ok = ca_layer_convert_rect(&state_of(from)->core, &state_of(to)->core, rect_in(r), &out);
    unlock_layers();
    return ok ? rect_out(out) : r;
}

- (CGRect)convertRect:(CGRect)r fromLayer:(CALayer *)l
{
    if (l == nil)
        return (CGRect){[self convertPoint:r.origin fromLayer:nil], r.size};
    return convert_rect(l, self, r);
}

- (CGRect)convertRect:(CGRect)r toLayer:(CALayer *)l
{
    if (l == nil)
        return (CGRect){[self convertPoint:r.origin toLayer:nil], r.size};
    return convert_rect(self, l, r);
}

static CFTimeInterval convert_time(CALayer *from, CALayer *to, CFTimeInterval t)
{
    find_parents(from);
    find_parents(to);
    lock_layers();
    t = ca_layer_convert_time(from != nil ? &state_of(from)->core : NULL,
                              to != nil ? &state_of(to)->core : NULL, t);
    unlock_layers();
    return t;
}

- (CFTimeInterval)convertTime:(CFTimeInterval)t fromLayer:(CALayer *)l
{
    return convert_time(l, self, t);
}

- (CFTimeInterval)convertTime:(CFTimeInterval)t toLayer:(CALayer *)l
{
    return convert_time(self, l, t);
}

- (BOOL)containsPoint:(CGPoint)p
{
    BOOL inside;

    lock_layers();
    inside = ca_layer_contains(&_state->core, (struct ca_point){p.x, p.y});
    unlock_layers();
    return inside;
}

/* As ca_layer_hit, but through the methods, which a subclass may have of its own. */
- (CALayer *)hitTest:(CGPoint)p
{
    struct ca_point own = {p.x, p.y};
    NSArray *below;
    NSUInteger count;
    struct ca_layer **order;
    CALayer *found = nil;
    bool seen;
    bool inside;

    find_parents(self);
    lock_layers();
    seen = ca_layer_point_down(&_state->core, own, &own);
    unlock_layers();
    if (!seen || [self isHidden] || [self opacity] == 0)
        return nil;
    inside = [self containsPoint:point_out(own)];
    if (!inside && [self masksToBounds])
        return nil;
    if ([self mask] != nil && [[self mask] hitTest:point_out(own)] == nil)
        return nil;
    below = [self sublayers];
    count = [below count];
    if (count == 0)
        return inside ? self : nil;
    order = malloc(count * sizeof(*order));
    if (order == NULL)
        raise_no_memory();
    for (NSUInteger i = 0; i < count; i++)
        order[i] = &state_of([below objectAtIndex:i])->core;
    lock_layers();
    ca_layer_sort(&quartz_host, order, count);
    unlock_layers();
    for (NSUInteger i = count; found == nil && i > 0; i--)
        found = [layer_of(order[i - 1]) hitTest:point_out(own)];
    free(order);
    return found != nil ? found : inside ? self : nil;
}

/* Layout. */

- (id<CALayoutManager>)layoutManager
{
    return [[_state->layout_manager retain] autorelease];
}

- (void)setLayoutManager:(id<CALayoutManager>)manager
{
    [(id)manager retain];
    [_state->layout_manager release];
    _state->layout_manager = manager;
    [self setNeedsLayout];
}

- (void)invalidateLayout
{
    if ([_state->layout_manager respondsToSelector:@selector(invalidateLayoutOfLayer:)])
        [_state->layout_manager invalidateLayoutOfLayer:self];
}

- (CGSize)preferredFrameSize
{
    if ([_state->layout_manager respondsToSelector:@selector(preferredSizeOfLayer:)])
        return [_state->layout_manager preferredSizeOfLayer:self];
    return [self bounds].size;
}

- (void)setNeedsLayout
{
    struct ca_thread *thread = this_thread();
    enum ca_status status = CA_OK;

    lock_layers();
    if (_state->model == nil)
        status = ca_set_needs_layout(thread, &_state->core);
    unlock_layers();
    raise_status(status, self, @"layout");
    [self invalidateLayout];
}

- (BOOL)needsLayout
{
    return _state->core.needs_layout;
}

- (void)layoutIfNeeded
{
    lock_layers();
    ca_layout_if_needed(&_state->core);
    unlock_layers();
}

- (void)layoutSublayers
{
    id delegate = [self delegate];

    if ([delegate respondsToSelector:@selector(layoutSublayersOfLayer:)])
        [delegate layoutSublayersOfLayer:self];
    else if ([_state->layout_manager respondsToSelector:@selector(layoutSublayersOfLayer:)])
        [_state->layout_manager layoutSublayersOfLayer:self];
}

- (void)resizeSublayersWithOldSize:(CGSize)size
{
    for (CALayer *each in [self sublayers])
        [each resizeWithOldSuperlayerSize:size];
}

- (void)resizeWithOldSuperlayerSize:(CGSize)size
{
    CAAutoresizingMask mask = [self autoresizingMask];
    CALayer *above = [self superlayer];
    CGSize now;

    if (mask == kCALayerNotSizable || above == nil)
        return;
    now = [above bounds].size;
    [self setFrame:rect_out(ca_autoresize(mask, rect_in([self frame]),
                                          (struct ca_size){size.width, size.height},
                                          (struct ca_size){now.width, now.height}))];
}

/* Display. */

- (void)setNeedsDisplay
{
    struct ca_thread *thread = this_thread();
    enum ca_status status = CA_OK;

    lock_layers();
    if (_state->model == nil)
        status = ca_set_needs_display(thread, &_state->core);
    unlock_layers();
    raise_status(status, self, @"display");
}

- (void)setNeedsDisplayInRect:(CGRect)r
{
    if (r.size.width != 0 && r.size.height != 0)
        [self setNeedsDisplay];
}

- (BOOL)needsDisplay
{
    return _state->core.needs_display;
}

- (void)displayIfNeeded
{
    bool needed;

    lock_layers();
    needed = _state->core.needs_display;
    _state->core.needs_display = false;
    unlock_layers();
    if (needed)
        [self display];
}

- (void)display
{
    id delegate = [self delegate];

    /* A bitmap for drawInContext: comes with CoreGraphics' contexts. */
    if ([delegate respondsToSelector:@selector(displayLayer:)])
        [delegate displayLayer:self];
}

- (void)drawInContext:(CGContextRef)ctx
{
    id delegate = [self delegate];

    if ([delegate respondsToSelector:@selector(drawLayer:inContext:)])
        [delegate drawLayer:self inContext:ctx];
}

/* Actions. */

+ (id<CAAction>)defaultActionForKey:(NSString *)event
{
    (void)event;
    return nil;
}

/* The value on screen, without a copy of the layer when nothing moves it. */
static id shown_value(CALayer *self, unsigned property)
{
    CALayer *copy;

    if (state_of(self)->core.entry_count == 0)
        return read_object(self, property);
    copy = [self presentationLayer];
    return read_object(copy != nil ? copy : self, property);
}

/* The duration stays open until it is added. */
static CAAnimation *automatic(CAAnimation *animation)
{
    [animation setFillMode:kCAFillModeBackwards];
    [animation
        setTimingFunction:[CAMediaTimingFunction functionWithName:kCAMediaTimingFunctionDefault]];
    return animation;
}

- (id<CAAction>)actionForKey:(NSString *)event
{
    id delegate = [self delegate];
    id action = nil;
    unsigned property;
    enum ca_field field;
    unsigned traits;

    if ([delegate respondsToSelector:@selector(actionForLayer:forKey:)])
        action = [delegate actionForLayer:self forKey:event];
    if (action == nil)
        action = [_state->actions objectForKey:event];
    for (NSDictionary *style = _state->style; action == nil && style != nil;
         style = [style objectForKey:@"style"])
        action = [[style objectForKey:@"actions"] objectForKey:event];
    if (action == nil)
        action = [[self class] defaultActionForKey:event];
    if (action != nil)
        return action == [NSNull null] ? nil : action;

    /* What is not shown changes at once. So does a background that had no color. */
    if (!_state->core.shown)
        return nil;
    if ([event isEqualToString:@"sublayers"] || [event isEqualToString:@"mask"])
        return automatic([CATransition animation]);
    if (!ca_property_find([event UTF8String], &property, &field) || field != CA_FIELD_WHOLE ||
        (property == CA_P_BACKGROUND_COLOR && [self backgroundColor] == NULL))
        return nil;
    traits = ca_property_info(property).traits;
    if (traits & CA_TRAIT_ANIMATES) {
        CABasicAnimation *animation = [CABasicAnimation animationWithKeyPath:event];
        [animation setFromValue:shown_value(self, property)];
        return automatic(animation);
    }
    return traits & CA_TRAIT_FADES ? automatic([CATransition animation]) : nil;
}

/* Animations. */

- (void)addAnimation:(CAAnimation *)anim forKey:(NSString *)key
{
    struct ca_thread *thread = this_thread();
    CAAnimationRecord *record;
    CAAnimation *copy;
    enum ca_status status;

    [self refuseChange];
    if (anim == nil)
        [NSException raise:NSInvalidArgumentException format:@"no animation to add to %@", self];
    copy = [anim copy];
    /* A transaction's function takes the place of the animation's own. */
    if ([CATransaction animationTimingFunction] != nil)
        [copy setTimingFunction:[CATransaction animationTimingFunction]];
    record = [CAAnimationRecord recordFor:copy layer:self];
    [copy release];
    if ([copy isKindOfClass:[CATransition class]])
        key = kCATransition;
    lock_layers();
    status = ca_add_animation(thread, &_state->core, [key UTF8String], &record -> animation, record,
                              ![copy isRemovedOnCompletion]);
    if (status == CA_OK)
        [copy media]->duration = record->animation.media.duration;
    [copy seal];
    unlock_layers();
    raise_status(status, self, @"the animation");
}

- (void)removeAllAnimations
{
    struct ca_thread *thread = this_thread();
    enum ca_status status;

    lock_layers();
    status = ca_remove_all_animations(thread, &_state->core);
    unlock_layers();
    raise_status(status, self, @"the animations");
}

- (void)removeAnimationForKey:(NSString *)key
{
    struct ca_thread *thread = this_thread();
    enum ca_status status;

    if (key == nil)
        return;
    lock_layers();
    status = ca_remove_animation(thread, &_state->core, [key UTF8String]);
    unlock_layers();
    raise_status(status, self, key);
}

- (NSArray<NSString *> *)animationKeys
{
    NSMutableArray *keys = [NSMutableArray array];

    lock_layers();
    for (size_t i = 0; i < _state->core.entry_count; i++) {
        if (_state->core.entries[i].key != NULL)
            [keys addObject:[NSString stringWithUTF8String:_state->core.entries[i].key]];
    }
    unlock_layers();
    return [keys count] != 0 ? keys : nil;
}

- (CAAnimation *)animationForKey:(NSString *)key
{
    CAAnimation *animation = nil;
    size_t i;

    if (key == nil)
        return nil;
    lock_layers();
    i = ca_layer_find_animation(&_state->core, [key UTF8String]);
    if (i < _state->core.entry_count)
        animation = [((CAAnimationRecord *)_state->core.entries[i].object)->object retain];
    unlock_layers();
    return [animation autorelease];
}

@end

@implementation NSNull (CAActionAdditions)

- (void)runActionForKey:(NSString *)event object:(id)anObject arguments:(NSDictionary *)dict
{
    (void)event;
    (void)anObject;
    (void)dict;
}

@end
