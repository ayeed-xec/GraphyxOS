/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "AppKitPrivate.h"

#include <System/surface.h>

CGFloat NSWindowTitlebarHeight(void)
{
    return 28;
}

NSWindow *NSWindowCreate(CGRect contentRect, const char *title)
{
    NSWindow *window = calloc(1, sizeof *window);
    if (window == NULL)
        return NULL;
    CGRect content = CGRectStandardize(contentRect);
    window->frame = CGRectMake(content.origin.x, content.origin.y, content.size.width,
                               content.size.height + NSWindowTitlebarHeight());
    window->contentView =
        NSViewCreateWithFrame(CGRectMake(0, 0, content.size.width, content.size.height));
    window->contentView->background = NSColorWindowBackground();
    if (title != NULL)
        strncpy(window->title, title, sizeof window->title - 1);
    return window;
}

void NSWindowRelease(NSWindow *window)
{
    if (window == NULL)
        return;
    NSViewRelease(window->contentView);
    free(window);
}

void NSWindowSetContentView(NSWindow *window, NSView *view)
{
    if (window == NULL || view == NULL)
        return;
    if (window->contentView != NULL)
        NSViewRelease(window->contentView);
    view->frame = CGRectMake(0, 0, window->frame.size.width,
                             window->frame.size.height - NSWindowTitlebarHeight());
    window->contentView = view;
}

NSView *NSWindowContentView(NSWindow *window)
{
    return window ? window->contentView : NULL;
}

void NSWindowSetTitle(NSWindow *window, const char *title)
{
    if (window == NULL)
        return;
    if (title == NULL)
        title = "";
    strncpy(window->title, title, sizeof window->title - 1);
    window->title[sizeof window->title - 1] = '\0';
}

const char *NSWindowTitle(NSWindow *window)
{
    return window ? window->title : "";
}

CGRect NSWindowFrame(NSWindow *window)
{
    return window ? window->frame : CGRectMake(0, 0, 0, 0);
}

void NSWindowSetFrame(NSWindow *window, CGRect frame)
{
    if (window == NULL)
        return;
    window->frame = CGRectStandardize(frame);
    if (window->contentView != NULL) {
        window->contentView->frame = CGRectMake(
            0, 0, window->frame.size.width, window->frame.size.height - NSWindowTitlebarHeight());
    }
}

void NSWindowMakeKeyAndOrderFront(NSWindow *window)
{
    if (window != NULL)
        window->visible = true;
}

void NSWindowOrderOut(NSWindow *window)
{
    if (window != NULL)
        window->visible = false;
}

bool NSWindowIsVisible(NSWindow *window)
{
    return window ? window->visible : false;
}

void NSWindowClose(NSWindow *window)
{
    if (window != NULL)
        window->visible = false;
}

/* Compositing ---------------------------------------------------------- */

static void draw_titlebar(NSWindow *window, CGContextRef context)
{
    CGFloat width = window->frame.size.width;
    CGFloat height = NSWindowTitlebarHeight();

    CGContextSetFillColor(context, CGColorCreateRGBA(0.90, 0.90, 0.91, 1));
    CGContextFillRect(context, CGRectMake(0, 0, width, height));
    CGContextSetFillColor(context, NSColorSeparator());
    CGContextFillRect(context, CGRectMake(0, height - 1, width, 1));

    /* close, minimise, zoom */
    CGContextSetFillColor(context, CGColorCreateRGBA(0.98, 0.42, 0.38, 1));
    CGContextBeginPath(context);
    CGContextAddEllipseInRect(context, CGRectMake(12, height / 2 - 6, 12, 12));
    CGContextFillPath(context);
    CGContextSetFillColor(context, CGColorCreateRGBA(0.98, 0.74, 0.25, 1));
    CGContextBeginPath(context);
    CGContextAddEllipseInRect(context, CGRectMake(30, height / 2 - 6, 12, 12));
    CGContextFillPath(context);
    CGContextSetFillColor(context, CGColorCreateRGBA(0.30, 0.79, 0.31, 1));
    CGContextBeginPath(context);
    CGContextAddEllipseInRect(context, CGRectMake(48, height / 2 - 6, 12, 12));
    CGContextFillPath(context);

    NSFontRef font = NSFontBoldSystemFontOfSize(13);
    CGSize size = CTFontMeasureString(font, window->title);
    CTFontDrawString(context, font, window->title, (width - size.width) / 2, (height - 13) / 2 + 1,
                     CGColorCreateRGBA(0.25, 0.25, 0.27, 1));
    CTFontRelease(font);
}

CGImageRef NSWindowSnapshot(NSWindow *window)
{
    if (window == NULL)
        return NULL;
    size_t width = (size_t)(window->frame.size.width + 0.5);
    size_t height = (size_t)(window->frame.size.height + 0.5);
    CGImageRef image = CGImageCreate(width, height);
    if (image == NULL)
        return NULL;

    CGContextRef context = CGContextCreate(image);
    CGContextSetFillColor(context, NSColorWindowBackground());
    CGContextFillRect(context, CGRectMake(0, 0, (CGFloat)width, (CGFloat)height));
    draw_titlebar(window, context);

    if (window->contentView != NULL) {
        CGContextSaveGState(context);
        CGContextTranslateCTM(context, 0, NSWindowTitlebarHeight());
        CGContextClipToRect(
            context, CGRectMake(0, 0, (CGFloat)width, (CGFloat)height - NSWindowTitlebarHeight()));
        NSViewDrawTree(window->contentView, context);
        CGContextRestoreGState(context);
    }

    CGContextRelease(context);
    return image;
}

bool NSWindowSnapshotPixel(CGImageRef image, size_t x, size_t y, CGFloat rgba[4])
{
    if (image == NULL || x >= CGImageGetWidth(image) || y >= CGImageGetHeight(image))
        return false;
    uint8_t *p = CGImageGetData(image) + y * CGImageGetBytesPerRow(image) + x * 4;
    for (int i = 0; i < 4; i++)
        rgba[i] = p[i] / 255.0;
    return true;
}

void NSWindowDispatchEvent(NSWindow *window, NSEvent *event)
{
    if (window == NULL || event == NULL || window->contentView == NULL)
        return;

    switch (event->type) {
    case NSEventTypeMouseDown: {
        NSEvent local = *event;
        local.location.y -= NSWindowTitlebarHeight();
        NSView *hit = NSViewHitTest(window->contentView, local.location);
        window->mouseDownView = hit;
        if (hit != NULL) {
            if (NSViewAcceptsFirstResponder(hit)) {
                if (window->firstResponder != NULL && window->firstResponder->control != NULL)
                    window->firstResponder->control->focused = false;
                window->firstResponder = hit;
            }
            NSViewMouseDown(hit, &local);
        }
        break;
    }
    case NSEventTypeMouseUp: {
        NSEvent local = *event;
        local.location.y -= NSWindowTitlebarHeight();
        if (window->mouseDownView != NULL)
            NSViewMouseUp(window->mouseDownView, &local);
        window->mouseDownView = NULL;
        break;
    }
    case NSEventTypeMouseMoved:
        break;
    case NSEventTypeKeyDown:
        if (window->firstResponder != NULL)
            NSViewKeyDown(window->firstResponder, event);
        else
            NSViewKeyDown(window->contentView, event);
        break;
    }
}
