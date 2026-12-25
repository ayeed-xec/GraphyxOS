/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "AppKitPrivate.h"

#include <System/surface.h>

NSControlState *NSControlStateCreate(NSControlKind kind)
{
    NSControlState *state = calloc(1, sizeof *state);
    if (state == NULL)
        return NULL;
    state->kind = kind;
    state->enabled = true;
    state->fontSize = 13;
    state->color = NSColorLabel();
    state->font = NSFontSystemFontOfSize(state->fontSize);
    state->maximum = 1;
    return state;
}

void NSControlStateRelease(NSControlState *state)
{
    if (state == NULL)
        return;
    CTFontRelease(state->font);
    free(state);
}

void NSControlFireAction(NSControlState *state, NSView *view)
{
    if (state->action != NULL)
        state->action(state->target, view);
}

void NSControlSetTargetAction(NSView *control, void *target, NSControlAction action)
{
    if (control == NULL || control->control == NULL)
        return;
    control->control->target = target;
    control->control->action = action;
}

static void set_font(NSControlState *state, CGFloat size, bool bold)
{
    if (state->font != NULL)
        CTFontRelease(state->font);
    state->fontSize = size;
    state->font = bold ? NSFontBoldSystemFontOfSize(size) : NSFontSystemFontOfSize(size);
}

/* Drawing -------------------------------------------------------------- */

static void draw_string(CGContextRef context, NSControlState *state, const char *text, CGFloat x,
                        CGFloat y, NSColorRef color)
{
    CTFontDrawString(context, state->font, text, x, y, color);
}

static void draw_centered(CGContextRef context, CGRect bounds, NSControlState *state,
                          const char *text, NSColorRef color)
{
    CGSize size = CTFontMeasureString(state->font, text);
    CGFloat x = bounds.origin.x + (bounds.size.width - size.width) / 2;
    CGFloat y = bounds.origin.y + (bounds.size.height - state->fontSize) / 2;
    draw_string(context, state, text, x, y, color);
}

static void fill_ellipse(CGContextRef context, CGRect rect)
{
    CGContextBeginPath(context);
    CGContextAddEllipseInRect(context, rect);
    CGContextFillPath(context);
}

static void stroke_ellipse(CGContextRef context, CGRect rect)
{
    CGContextBeginPath(context);
    CGContextAddEllipseInRect(context, rect);
    CGContextStrokePath(context);
}

static void draw_check(CGContextRef context, CGRect box, NSColorRef color)
{
    CGContextSetStrokeColor(context, color);
    CGContextSetLineWidth(context, 2);
    CGContextBeginPath(context);
    CGContextMoveToPoint(context, box.origin.x + 3, box.origin.y + 8);
    CGContextAddLineToPoint(context, box.origin.x + 6.5, box.origin.y + 11.5);
    CGContextAddLineToPoint(context, box.origin.x + 13, box.origin.y + 4);
    CGContextStrokePath(context);
}

void NSControlDraw(NSControlState *state, CGRect bounds, CGContextRef context)
{
    switch (state->kind) {
    case NSControlKindButton: {
        NSColorRef text = state->enabled ? NSColorLabel() : NSColorSecondaryLabel();
        if (!state->checkbox) {
            NSColorRef fill = state->pressed && state->enabled ? NSColorControlAccent()
                                                               : NSColorControlBackground();
            CGContextSetFillColor(context, fill);
            CGContextFillRect(context, bounds);
            CGContextSetStrokeColor(context, state->pressed && state->enabled
                                                 ? NSColorControlAccent()
                                                 : NSColorControlBorder());
            CGContextSetLineWidth(context, 1);
            CGContextStrokeRect(context, bounds);
        }
        if (state->checkbox) {
            CGRect box = CGRectMake(bounds.origin.x,
                                    bounds.origin.y + (bounds.size.height - 16) / 2, 16, 16);
            CGContextSetFillColor(context,
                                  state->on ? NSColorControlAccent() : NSColorControlBackground());
            CGContextFillRect(context, box);
            CGContextSetLineWidth(context, 1);
            CGContextSetStrokeColor(context,
                                    state->on ? NSColorControlAccent() : NSColorControlBorder());
            CGContextStrokeRect(context, box);
            if (state->on)
                draw_check(context, box, CGColorCreateRGBA(1, 1, 1, 1));
            draw_string(context, state, state->title, bounds.origin.x + 24,
                        bounds.origin.y + (bounds.size.height - state->fontSize) / 2, text);
        }
        else {
            draw_centered(context, bounds, state, state->title, text);
        }
        break;
    }
    case NSControlKindTextField: {
        CGContextSetFillColor(context, NSColorControlBackground());
        CGContextFillRect(context, bounds);
        CGContextSetLineWidth(context, state->focused ? 2 : 1);
        CGContextSetStrokeColor(context,
                                state->focused ? NSColorControlAccent() : NSColorControlBorder());
        CGContextStrokeRect(context, bounds);

        CGFloat y = bounds.origin.y + (bounds.size.height - state->fontSize) / 2;
        CGFloat x = bounds.origin.x + 8;
        if (state->text[0] != '\0') {
            draw_string(context, state, state->text, x, y, NSColorLabel());
        }
        else if (state->placeholder[0] != '\0') {
            draw_string(context, state, state->placeholder, x, y, NSColorSecondaryLabel());
        }
        if (state->focused) {
            CGSize upToCursor = CTFontMeasureString(state->font, state->text);
            CGFloat cx = x + (state->text[0] ? upToCursor.width : 0);
            CGContextSetFillColor(context, NSColorControlAccent());
            CGContextFillRect(context, CGRectMake(cx, y, 1.5, state->fontSize));
        }
        break;
    }
    case NSControlKindSlider: {
        CGFloat midY = bounds.origin.y + bounds.size.height / 2;
        CGRect track = CGRectMake(bounds.origin.x + 8, midY - 2, bounds.size.width - 16, 4);
        CGContextSetFillColor(context, NSColorSeparator());
        CGContextFillRect(context, track);

        CGFloat span = state->maximum - state->minimum;
        CGFloat fraction = span > 0 ? (state->value - state->minimum) / span : 0;
        if (fraction < 0)
            fraction = 0;
        if (fraction > 1)
            fraction = 1;
        CGContextSetFillColor(context, NSColorControlAccent());
        CGContextFillRect(context, CGRectMake(track.origin.x, track.origin.y,
                                              track.size.width * fraction, track.size.height));

        CGFloat knobX = track.origin.x + track.size.width * fraction;
        CGRect knob = CGRectMake(knobX - 7, midY - 7, 14, 14);
        CGContextSetFillColor(context, NSColorControlBackground());
        fill_ellipse(context, knob);
        CGContextSetStrokeColor(context, NSColorControlBorder());
        CGContextSetLineWidth(context, 1);
        stroke_ellipse(context, knob);
        break;
    }
    case NSControlKindProgress: {
        CGRect track = CGRectMake(bounds.origin.x, bounds.origin.y + bounds.size.height / 2 - 3,
                                  bounds.size.width, 6);
        CGContextSetFillColor(context, NSColorSeparator());
        CGContextFillRect(context, track);
        CGFloat value = state->value;
        if (value < 0)
            value = 0;
        if (value > 1)
            value = 1;
        CGContextSetFillColor(context, NSColorControlAccent());
        CGContextFillRect(context, CGRectMake(track.origin.x, track.origin.y,
                                              track.size.width * value, track.size.height));
        break;
    }
    case NSControlKindLabel:
        draw_string(context, state, state->title, bounds.origin.x,
                    bounds.origin.y + (bounds.size.height - state->fontSize) / 2, state->color);
        break;
    case NSControlKindNone:
        break;
    }
}

/* Mouse and keyboard --------------------------------------------------- */

static CGFloat slider_fraction(NSControlState *state, NSView *view, CGFloat x)
{
    CGFloat width = NSViewBounds(view).size.width - 16;
    CGFloat fraction = width > 0 ? (x - 8) / width : 0;
    if (fraction < 0)
        fraction = 0;
    if (fraction > 1)
        fraction = 1;
    state->value = state->minimum + fraction * (state->maximum - state->minimum);
    return fraction;
}

bool NSControlMouseDown(NSControlState *state, NSView *view, CGPoint pointInView)
{
    switch (state->kind) {
    case NSControlKindButton:
        if (!state->enabled)
            return true;
        state->pressed = true;
        return true;
    case NSControlKindTextField:
        state->focused = true;
        state->cursor = strlen(state->text);
        return true;
    case NSControlKindSlider:
        slider_fraction(state, view, pointInView.x);
        NSControlFireAction(state, view);
        return true;
    default:
        return false;
    }
}

bool NSControlMouseUp(NSControlState *state, NSView *view, CGPoint pointInView)
{
    switch (state->kind) {
    case NSControlKindButton: {
        if (!state->pressed || !state->enabled)
            return true;
        state->pressed = false;
        if (CGRectContainsPoint(NSViewBounds(view), pointInView)) {
            if (state->checkbox)
                state->on = !state->on;
            NSControlFireAction(state, view);
        }
        return true;
    }
    case NSControlKindTextField:
    case NSControlKindSlider:
        return true;
    default:
        return false;
    }
}

static void text_insert(NSControlState *state, char ch)
{
    size_t length = strlen(state->text);
    if (length + 1 >= NS_TEXT_CAPACITY)
        return;
    if (state->cursor > length)
        state->cursor = length;
    memmove(state->text + state->cursor + 1, state->text + state->cursor,
            length - state->cursor + 1);
    state->text[state->cursor++] = ch;
}

static void text_backspace(NSControlState *state)
{
    size_t length = strlen(state->text);
    if (state->cursor == 0 || length == 0)
        return;
    memmove(state->text + state->cursor - 1, state->text + state->cursor,
            length - state->cursor + 1);
    state->cursor--;
}

bool NSControlKeyDown(NSControlState *state, NSView *view, NSEvent *event)
{
    if (state->kind != NSControlKindTextField || !state->focused)
        return false;
    unsigned char ch = (unsigned char)event->characters[0];
    if (event->keyCode == 51 || ch == 0x7f) {
        text_backspace(state);
        return true;
    }
    if (event->keyCode == 36 || ch == 0x0d || ch == 0x03) {
        NSControlFireAction(state, view);
        return true;
    }
    for (const char *p = event->characters; *p; p++) {
        if ((unsigned char)*p >= 0x20 && (unsigned char)*p < 0x7f)
            text_insert(state, *p);
    }
    return true;
}

/* Controls ------------------------------------------------------------- */

static NSView *control_create(CGRect frame, NSControlKind kind)
{
    NSView *view = NSViewCreateWithFrame(frame);
    if (view == NULL)
        return NULL;
    view->control = NSControlStateCreate(kind);
    if (view->control == NULL) {
        NSViewRelease(view);
        return NULL;
    }
    return view;
}

NSButton *NSButtonCreateWithFrame(CGRect frame, const char *title)
{
    NSView *button = control_create(frame, NSControlKindButton);
    if (button == NULL)
        return NULL;
    NSButtonSetTitle(button, title);
    return button;
}

void NSButtonSetTitle(NSButton *button, const char *title)
{
    if (button == NULL || button->control == NULL)
        return;
    if (title == NULL)
        title = "";
    strncpy(button->control->title, title, sizeof button->control->title - 1);
}

const char *NSButtonTitle(NSButton *button)
{
    return button && button->control ? button->control->title : "";
}

void NSButtonSetCheckbox(NSButton *button, bool checkbox)
{
    if (button != NULL && button->control != NULL)
        button->control->checkbox = checkbox;
}

bool NSButtonIsCheckbox(NSButton *button)
{
    return button && button->control ? button->control->checkbox : false;
}

void NSButtonSetState(NSButton *button, bool on)
{
    if (button != NULL && button->control != NULL)
        button->control->on = on;
}

bool NSButtonGetState(NSButton *button)
{
    return button && button->control ? button->control->on : false;
}

void NSButtonSetEnabled(NSButton *button, bool enabled)
{
    if (button != NULL && button->control != NULL)
        button->control->enabled = enabled;
}

bool NSButtonIsEnabled(NSButton *button)
{
    return button && button->control ? button->control->enabled : false;
}

NSTextField *NSTextFieldCreateWithFrame(CGRect frame, const char *string)
{
    NSView *field = control_create(frame, NSControlKindTextField);
    if (field == NULL)
        return NULL;
    NSTextFieldSetStringValue(field, string);
    return field;
}

void NSTextFieldSetStringValue(NSTextField *field, const char *value)
{
    if (field == NULL || field->control == NULL)
        return;
    if (value == NULL)
        value = "";
    strncpy(field->control->text, value, sizeof field->control->text - 1);
    field->control->cursor = strlen(field->control->text);
}

const char *NSTextFieldStringValue(NSTextField *field)
{
    return field && field->control ? field->control->text : "";
}

void NSTextFieldSetPlaceholder(NSTextField *field, const char *placeholder)
{
    if (field == NULL || field->control == NULL)
        return;
    if (placeholder == NULL)
        placeholder = "";
    strncpy(field->control->placeholder, placeholder, sizeof field->control->placeholder - 1);
}

NSLabel *NSLabelCreateWithFrame(CGRect frame, const char *text)
{
    NSView *label = control_create(frame, NSControlKindLabel);
    if (label == NULL)
        return NULL;
    NSLabelSetStringValue(label, text);
    return label;
}

void NSLabelSetStringValue(NSLabel *label, const char *text)
{
    if (label == NULL || label->control == NULL)
        return;
    if (text == NULL)
        text = "";
    strncpy(label->control->title, text, sizeof label->control->title - 1);
}

const char *NSLabelStringValue(NSLabel *label)
{
    return label && label->control ? label->control->title : "";
}

void NSLabelSetFontSize(NSLabel *label, CGFloat size)
{
    if (label != NULL && label->control != NULL)
        set_font(label->control, size, false);
}

void NSLabelSetColor(NSLabel *label, NSColorRef color)
{
    if (label != NULL && label->control != NULL)
        label->control->color = color;
}

NSSlider *NSSliderCreateWithFrame(CGRect frame, CGFloat minimum, CGFloat maximum, CGFloat value)
{
    NSView *slider = control_create(frame, NSControlKindSlider);
    if (slider == NULL)
        return NULL;
    slider->control->minimum = minimum;
    slider->control->maximum = maximum;
    slider->control->value = value;
    return slider;
}

CGFloat NSSliderGetValue(NSSlider *slider)
{
    return slider && slider->control ? slider->control->value : 0;
}

void NSSliderSetValue(NSSlider *slider, CGFloat value)
{
    if (slider == NULL || slider->control == NULL)
        return;
    if (value < slider->control->minimum)
        value = slider->control->minimum;
    if (value > slider->control->maximum)
        value = slider->control->maximum;
    slider->control->value = value;
}

NSProgressIndicator *NSProgressIndicatorCreateWithFrame(CGRect frame)
{
    return control_create(frame, NSControlKindProgress);
}

void NSProgressIndicatorSetDoubleValue(NSProgressIndicator *indicator, CGFloat value)
{
    if (indicator != NULL && indicator->control != NULL)
        indicator->control->value = value;
}

CGFloat NSProgressIndicatorDoubleValue(NSProgressIndicator *indicator)
{
    return indicator && indicator->control ? indicator->control->value : 0;
}
