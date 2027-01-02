/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The test of event streams: one job publishes a stream, others are started by its events.
 *   publisher    owns the stream: prints what launchd tells it, and fires one event at every
 *                subscription, those that come after the barrier too
 *   subscriber   started by the event only. Its first run ends inside the handler, so the
 *                event comes again; the second run handles it
 *   outsider     a job that does not own the stream asks to be its publisher
 *   dynamic      a running job adds an entry of its own with xpc_set_event
 */

#include "../shared/guest.h"

#include <dispatch/dispatch.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <unistd.h>
#include <xpc/private.h>
#include <xpc/xpc.h>

#define STREAM "org.graphyx.test.stream"
/* More than the image has. */
#define TOKENS 64
/* launchd counts its tokens up from a small number: it never gets here. */
#define NO_TOKEN UINT64_MAX

/* ---- the publisher ---- */

static xpc_event_publisher_t publisher;
/* The subscriptions that came before the barrier. */
static uint64_t tokens[TOKENS];
static unsigned token_count;
static bool barrier;

static void fire(uint64_t token, const char *what)
{
    xpc_object_t payload = xpc_dictionary_create(NULL, NULL, 0);
    int result;

    xpc_dictionary_set_int64(payload, "Number", 42);
    xpc_dictionary_set_string(payload, "Text", "hello");
    result = xpc_event_publisher_fire(publisher, token, payload);
    xpc_release(payload);
    printf("events: publisher %s rc=%d\n", what, result);
    fflush(stdout);
}

static void added(uint64_t token, xpc_object_t descriptor)
{
    const char *key = xpc_dictionary_get_string(descriptor, "Key");

    printf("events: publisher add token=%llu uid=%d key=%s\n", (unsigned long long)token,
           (int)xpc_event_publisher_get_subscriber_uid(publisher, token),
           key != NULL ? key : "(none)");
    fflush(stdout);
    if (barrier) {
        fire(token, "fired");
    }
    else if (token_count < TOKENS) {
        tokens[token_count++] = token;
    }
    else {
        printf("events: publisher has more than %d subscriptions; FAIL\n", TOKENS);
        fflush(stdout);
    }
}

static void run_publisher(void)
{
    dispatch_queue_t queue = dispatch_queue_create("events.publisher", DISPATCH_QUEUE_SERIAL);

    publisher = xpc_event_publisher_create(STREAM, queue);
    xpc_event_publisher_set_handler(
        publisher, ^(xpc_event_publisher_action_t action, uint64_t token, xpc_object_t descriptor) {
          switch (action) {
          case XPC_EVENT_PUBLISHER_ACTION_ADD:
              added(token, descriptor);
              break;
          case XPC_EVENT_PUBLISHER_ACTION_REMOVE:
              printf("events: publisher remove\n");
              fflush(stdout);
              break;
          case XPC_EVENT_PUBLISHER_ACTION_INITIAL_BARRIER:
              printf("events: publisher barrier\n");
              fflush(stdout);
              barrier = true;
              for (unsigned i = 0; i < token_count; i++) {
                  fire(tokens[i], "fired");
              }
              fire(NO_TOKEN, "fire of unknown token");
              break;
          }
        });
    xpc_event_publisher_set_error_handler(publisher, ^(int error) {
      printf("events: publisher refused error=%d; FAIL\n", error);
      fflush(stdout);
    });
    xpc_event_publisher_activate(publisher);
    dispatch_main();
}

/* ---- the subscribers ---- */

/* Which start of the job this is, up to three: it makes the marker <tag>-<start>. */
static int count_start(const char *tag)
{
    char name[64];
    int start;

    for (start = 1; start < 3; start++) {
        snprintf(name, sizeof(name), "%s-%d", tag, start);
        if (!marker_exists(name)) {
            break;
        }
    }
    snprintf(name, sizeof(name), "%s-%d", tag, start);
    mark_done(name);
    return start;
}

static void print_event(const char *who, xpc_object_t event, int start)
{
    const char *name = xpc_dictionary_get_string(event, XPC_EVENT_KEY_NAME);
    const char *text = xpc_dictionary_get_string(event, "Text");

    printf("events: %s got name=%s number=%lld text=%s start=%d\n", who,
           name != NULL ? name : "(none)", (long long)xpc_dictionary_get_int64(event, "Number"),
           text != NULL ? text : "(none)", start);
    fflush(stdout);
}

static void run_subscriber(void)
{
    dispatch_queue_t queue = dispatch_queue_create("events.subscriber", DISPATCH_QUEUE_SERIAL);
    int start = count_start("events-start");

    xpc_set_event_stream_handler(STREAM, queue, ^(xpc_object_t event) {
      print_event("subscriber", event, start);
      if (start == 1) {
          /* Not handled: launchd starts the job again with the same event. */
          _exit(0);
      }
      /* After the handler has returned. */
      dispatch_async(queue, ^{
        printf("events: subscriber handled\n");
        fflush(stdout);
        mark_done("events");
      });
    });
    dispatch_main();
}

static void run_dynamic(void)
{
    dispatch_queue_t queue = dispatch_queue_create("events.dynamic", DISPATCH_QUEUE_SERIAL);
    xpc_object_t descriptor = xpc_dictionary_create(NULL, NULL, 0);
    int start = count_start("events-dynamic-start");

    xpc_dictionary_set_string(descriptor, "Key", "late");
    xpc_set_event(STREAM, "late", descriptor);
    xpc_release(descriptor);
    xpc_set_event_stream_handler(STREAM, queue, ^(xpc_object_t event) {
      print_event("dynamic", event, start);
      mark_done("events-dynamic");
    });
    dispatch_main();
}

static void run_outsider(void)
{
    dispatch_queue_t queue = dispatch_queue_create("events.outsider", DISPATCH_QUEUE_SERIAL);
    xpc_event_publisher_t other = xpc_event_publisher_create(STREAM, queue);

    xpc_event_publisher_set_handler(
        other, ^(xpc_event_publisher_action_t action, uint64_t token, xpc_object_t descriptor) {
          (void)descriptor;
          printf("events: outsider was told action=%d token=%llu; FAIL\n", (int)action,
                 (unsigned long long)token);
          fflush(stdout);
        });
    xpc_event_publisher_set_error_handler(other, ^(int error) {
      printf("events: outsider refused error=%d\n", error);
      fflush(stdout);
      mark_done("events-outsider");
      exit(0);
    });
    xpc_event_publisher_activate(other);
    dispatch_main();
}

int main(int argc, char **argv)
{
    const char *mode = argc > 1 ? argv[1] : "";

    if (strcmp(mode, "publisher") == 0) {
        run_publisher();
    }
    if (strcmp(mode, "subscriber") == 0) {
        run_subscriber();
    }
    if (strcmp(mode, "dynamic") == 0) {
        run_dynamic();
    }
    if (strcmp(mode, "outsider") == 0) {
        run_outsider();
    }
    printf("events: unknown mode %s; FAIL\n", mode);
    fflush(stdout);
    return 2;
}
