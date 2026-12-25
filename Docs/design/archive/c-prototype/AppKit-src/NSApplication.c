/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "AppKitPrivate.h"

#include <System/surface.h>

/* Events --------------------------------------------------------------- */

static NSEvent *event_create(NSEventType type)
{
    NSEvent *event = calloc(1, sizeof *event);
    if (event != NULL)
        event->type = type;
    return event;
}

NSEvent *NSEventMouseCreate(NSEventType type, CGPoint locationInWindow)
{
    NSEvent *event = event_create(type);
    if (event == NULL)
        return NULL;
    event->location = locationInWindow;
    return event;
}

NSEvent *NSEventKeyCreate(uint16_t keyCode, const char *characters)
{
    NSEvent *event = event_create(NSEventTypeKeyDown);
    if (event == NULL)
        return NULL;
    event->keyCode = keyCode;
    if (characters != NULL)
        strncpy(event->characters, characters, sizeof event->characters - 1);
    return event;
}

void NSEventRelease(NSEvent *event)
{
    free(event);
}
NSEventType NSEventGetType(NSEvent *event)
{
    return event ? event->type : 0;
}
CGPoint NSEventLocationInWindow(NSEvent *event)
{
    return event ? event->location : CGPointMake(0, 0);
}
const char *NSEventCharacters(NSEvent *event)
{
    return event ? event->characters : "";
}
uint16_t NSEventKeyCode(NSEvent *event)
{
    return event ? event->keyCode : 0;
}

/* Application ---------------------------------------------------------- */

NSApplication *NSApplicationShared(void)
{
    static NSApplication *shared;
    if (shared == NULL) {
        shared = calloc(1, sizeof *shared);
        if (shared != NULL)
            shared->running = false;
    }
    return shared;
}

void NSApplicationSetDelegate(NSApplication *application, const NSApplicationDelegate *delegate)
{
    if (application == NULL || delegate == NULL)
        return;
    application->delegate = *delegate;
}

void NSApplicationAddWindow(NSApplication *application, NSWindow *window)
{
    if (application == NULL || window == NULL)
        return;
    if (application->windowCount == application->windowCapacity) {
        size_t capacity = application->windowCapacity ? application->windowCapacity * 2 : 4;
        NSWindow **grown = realloc(application->windows, capacity * sizeof *grown);
        if (grown == NULL)
            return;
        application->windows = grown;
        application->windowCapacity = capacity;
    }
    /* index 0 is the front window */
    memmove(&application->windows[1], &application->windows[0],
            application->windowCount * sizeof *application->windows);
    application->windows[0] = window;
    application->windowCount++;
}

size_t NSApplicationWindowCount(NSApplication *application)
{
    return application ? application->windowCount : 0;
}

NSWindow *NSApplicationWindowAt(NSApplication *application, size_t index)
{
    if (application == NULL || index >= application->windowCount)
        return NULL;
    return application->windows[index];
}

NSWindow *NSApplicationKeyWindow(NSApplication *application)
{
    if (application == NULL)
        return NULL;
    for (size_t i = 0; i < application->windowCount; i++)
        if (application->windows[i]->visible)
            return application->windows[i];
    return NULL;
}

void NSApplicationPostEvent(NSApplication *application, NSEvent *event)
{
    if (application == NULL || event == NULL)
        return;
    if (application->eventCount == application->eventCapacity) {
        size_t capacity = application->eventCapacity ? application->eventCapacity * 2 : 8;
        NSEvent **grown = realloc(application->events, capacity * sizeof *grown);
        if (grown == NULL)
            return;
        application->events = grown;
        application->eventCapacity = capacity;
    }
    application->events[application->eventCount++] = event;
}

size_t NSApplicationRun(NSApplication *application)
{
    if (application == NULL)
        return 0;

    if (!application->running) {
        application->running = true;
        application->stopped = false;
        if (application->delegate.applicationDidFinishLaunching != NULL)
            application->delegate.applicationDidFinishLaunching(application,
                                                                application->delegate.info);
    }

    size_t dispatched = 0;
    while (!application->stopped && application->eventHead < application->eventCount) {
        NSEvent *event = application->events[application->eventHead++];
        NSWindow *window = NSApplicationKeyWindow(application);
        if (window != NULL)
            NSWindowDispatchEvent(window, event);
        NSEventRelease(event);
        dispatched++;
    }

    application->eventHead = 0;
    application->eventCount = 0;

    if (application->stopped) {
        application->running = false;
        if (application->delegate.applicationWillTerminate != NULL)
            application->delegate.applicationWillTerminate(application, application->delegate.info);
    }
    return dispatched;
}

void NSApplicationStop(NSApplication *application)
{
    if (application == NULL)
        return;
    application->stopped = true;
}

bool NSApplicationIsRunning(NSApplication *application)
{
    return application ? application->running : false;
}
