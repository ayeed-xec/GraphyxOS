/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "AppKitPrivate.h"

#include <System/surface.h>

/* Colours -------------------------------------------------------------- */

NSColorRef NSColorRGB(CGFloat r, CGFloat g, CGFloat b, CGFloat a)
{
    return CGColorCreateRGBA(r, g, b, a);
}

NSColorRef NSColorGray(CGFloat gray, CGFloat a)
{
    return CGColorCreateGray(gray, a);
}

static NSColorRef cached(CGColorRef *slot, CGFloat r, CGFloat g, CGFloat b, CGFloat a)
{
    if (*slot == NULL)
        *slot = CGColorCreateRGBA(r, g, b, a);
    return *slot;
}

NSColorRef NSColorLabel(void)
{
    static CGColorRef c;
    return cached(&c, 0.13, 0.13, 0.14, 1);
}

NSColorRef NSColorSecondaryLabel(void)
{
    static CGColorRef c;
    return cached(&c, 0.45, 0.45, 0.47, 1);
}

NSColorRef NSColorWindowBackground(void)
{
    static CGColorRef c;
    return cached(&c, 0.93, 0.93, 0.94, 1);
}

NSColorRef NSColorControlBackground(void)
{
    static CGColorRef c;
    return cached(&c, 1, 1, 1, 1);
}

NSColorRef NSColorControlBorder(void)
{
    static CGColorRef c;
    return cached(&c, 0.66, 0.66, 0.68, 1);
}

NSColorRef NSColorControlAccent(void)
{
    static CGColorRef c;
    return cached(&c, 0.0, 0.48, 1.0, 1);
}

NSColorRef NSColorSeparator(void)
{
    static CGColorRef c;
    return cached(&c, 0.78, 0.78, 0.8, 1);
}

/* Fonts ---------------------------------------------------------------- */

NSFontRef NSFontSystemFontOfSize(CGFloat size)
{
    return CTFontCreate("System", size);
}

NSFontRef NSFontBoldSystemFontOfSize(CGFloat size)
{
    return CTFontCreate("System Bold", size);
}

NSFontRef NSFontMonospacedSystemFontOfSize(CGFloat size)
{
    return CTFontCreate("Menlo", size);
}

void NSFontRelease(NSFontRef font)
{
    CTFontRelease(font);
}

/* Views ---------------------------------------------------------------- */

NSView *NSViewCreateWithFrame(CGRect frame)
{
    NSView *view = calloc(1, sizeof *view);
    if (view == NULL)
        return NULL;
    view->frame = frame;
    view->needsDisplay = true;
    return view;
}

static void view_release_tree(NSView *view)
{
    for (size_t i = 0; i < view->subviewCount; i++)
        view_release_tree(view->subviews[i]);
    free(view->subviews);
    if (view->control != NULL) {
        NSControlStateRelease(view->control);
        free(view->control);
    }
    free(view);
}

void NSViewRelease(NSView *view)
{
    if (view != NULL)
        view_release_tree(view);
}

void NSViewAddSubview(NSView *parent, NSView *child)
{
    if (parent == NULL || child == NULL)
        return;
    if (parent->subviewCount == parent->subviewCapacity) {
        size_t capacity = parent->subviewCapacity ? parent->subviewCapacity * 2 : 4;
        NSView **grown = realloc(parent->subviews, capacity * sizeof *grown);
        if (grown == NULL)
            return;
        parent->subviews = grown;
        parent->subviewCapacity = capacity;
    }
    child->superview = parent;
    parent->subviews[parent->subviewCount++] = child;
    parent->needsDisplay = true;
}

void NSViewRemoveFromSuperview(NSView *view)
{
    if (view == NULL || view->superview == NULL)
        return;
    NSView *parent = view->superview;
    for (size_t i = 0; i < parent->subviewCount; i++) {
        if (parent->subviews[i] != view)
            continue;
        memmove(&parent->subviews[i], &parent->subviews[i + 1],
                (parent->subviewCount - i - 1) * sizeof *parent->subviews);
        parent->subviewCount--;
        break;
    }
    view->superview = NULL;
    parent->needsDisplay = true;
}

NSView *NSViewSuperview(NSView *view)
{
    return view ? view->superview : NULL;
}
size_t NSViewSubviewCount(NSView *view)
{
    return view ? view->subviewCount : 0;
}
NSView *NSViewSubviewAt(NSView *view, size_t index)
{
    if (view == NULL || index >= view->subviewCount)
        return NULL;
    return view->subviews[index];
}

CGRect NSViewFrame(NSView *view)
{
    return view ? view->frame : CGRectMake(0, 0, 0, 0);
}

void NSViewSetFrame(NSView *view, CGRect frame)
{
    if (view == NULL)
        return;
    view->frame = frame;
    view->needsDisplay = true;
}

CGRect NSViewBounds(NSView *view)
{
    if (view == NULL)
        return CGRectMake(0, 0, 0, 0);
    return CGRectMake(0, 0, view->frame.size.width, view->frame.size.height);
}

CGRect NSViewFrameInWindow(NSView *view)
{
    CGRect frame = NSViewFrame(view);
    CGPoint origin = frame.origin;
    for (NSView *v = NSViewSuperview(view); v != NULL; v = NSViewSuperview(v)) {
        origin.x += v->frame.origin.x;
        origin.y += v->frame.origin.y;
    }
    return CGRectMake(origin.x, origin.y, frame.size.width, frame.size.height);
}

void NSViewSetHidden(NSView *view, bool hidden)
{
    if (view != NULL)
        view->hidden = hidden;
}

bool NSViewIsHidden(NSView *view)
{
    return view ? view->hidden : true;
}

void NSViewSetNeedsDisplay(NSView *view, bool needed)
{
    if (view != NULL)
        view->needsDisplay = needed;
}

bool NSViewNeedsDisplay(NSView *view)
{
    return view ? view->needsDisplay : false;
}

void NSViewSetBackgroundColor(NSView *view, NSColorRef color)
{
    if (view != NULL)
        view->background = color;
}

NSColorRef NSViewBackgroundColor(NSView *view)
{
    return view ? view->background : NULL;
}

void NSViewSetDrawFunc(NSView *view, NSViewDrawFunc draw, void *info)
{
    if (view == NULL)
        return;
    view->draw = draw;
    view->drawInfo = info;
}

void NSViewDrawSelf(NSView *view, CGContextRef context)
{
    if (view->background != NULL) {
        CGContextSetFillColor(context, view->background);
        CGContextFillRect(context, NSViewBounds(view));
    }
    if (view->draw != NULL) {
        view->draw(view, context, view->drawInfo);
        return;
    }
    if (view->control != NULL)
        NSControlDraw(view->control, NSViewBounds(view), context);
}

void NSViewDrawTree(NSView *view, CGContextRef context)
{
    if (view->hidden)
        return;

    CGContextSaveGState(context);
    CGContextClipToRect(context, NSViewBounds(view));
    NSViewDrawSelf(view, context);
    for (size_t i = 0; i < view->subviewCount; i++) {
        NSView *child = view->subviews[i];
        if (child->hidden)
            continue;
        CGContextSaveGState(context);
        CGContextTranslateCTM(context, child->frame.origin.x, child->frame.origin.y);
        NSViewDrawTree(child, context);
        CGContextRestoreGState(context);
    }
    CGContextRestoreGState(context);
    view->needsDisplay = false;
}

NSView *NSViewHitTest(NSView *view, CGPoint pointInRoot)
{
    if (view == NULL || view->hidden)
        return NULL;
    if (!CGRectContainsPoint(NSViewBounds(view), pointInRoot))
        return NULL;
    for (size_t i = view->subviewCount; i > 0; i--) {
        NSView *child = view->subviews[i - 1];
        CGPoint inChild = CGPointMake(pointInRoot.x - child->frame.origin.x,
                                      pointInRoot.y - child->frame.origin.y);
        NSView *hit = NSViewHitTest(child, inChild);
        if (hit != NULL)
            return hit;
    }
    return view;
}

bool NSViewAcceptsFirstResponder(NSView *view)
{
    return view != NULL && view->control != NULL && view->control->kind == NSControlKindTextField;
}

void NSViewMouseDown(NSView *view, NSEvent *event)
{
    if (view == NULL || event == NULL)
        return;
    CGRect frame = NSViewFrameInWindow(view);
    CGPoint local =
        CGPointMake(event->location.x - frame.origin.x, event->location.y - frame.origin.y);
    if (view->control != NULL && NSControlMouseDown(view->control, view, local))
        return;
    /* Unhandled: up the responder chain, which is the superview chain. */
    if (view->superview != NULL)
        NSViewMouseDown(view->superview, event);
}

void NSViewMouseUp(NSView *view, NSEvent *event)
{
    if (view == NULL || event == NULL)
        return;
    CGRect frame = NSViewFrameInWindow(view);
    CGPoint local =
        CGPointMake(event->location.x - frame.origin.x, event->location.y - frame.origin.y);
    if (view->control != NULL && NSControlMouseUp(view->control, view, local))
        return;
    if (view->superview != NULL)
        NSViewMouseUp(view->superview, event);
}

void NSViewKeyDown(NSView *view, NSEvent *event)
{
    if (view == NULL || event == NULL)
        return;
    if (view->control != NULL && NSControlKeyDown(view->control, view, event))
        return;
    if (view->superview != NULL)
        NSViewKeyDown(view->superview, event);
}
