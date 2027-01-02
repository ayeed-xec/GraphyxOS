// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Expected values come from the rules in eventqueue.h: written out by hand in the directed
// parts, and from a second model of them (one array, moved along on every change) in the
// random part, never from what the queue printed.

#include "../appkit_pasteboard/failing.h"
#include "eventqueue.h"

#include <stdio.h>
#include <string.h>

static unsigned long checks, failed;

static void check(int ok, const char *what, int line)
{
    checks++;
    if (!ok) {
        failed++;
        if (failed <= 50)
            printf("FAIL line %d: %s\n", line, what);
    }
}
#define CHECK(condition) check((condition), #condition, __LINE__)

static uint64_t state = 0x9e3779b97f4a7c15u;
static unsigned random_below(unsigned bound) // xorshift64*, a fixed sequence
{
    state ^= state >> 12;
    state ^= state << 25;
    state ^= state >> 27;
    return (unsigned)(((state * 0x2545f4914f6cdd1du) >> 33) % bound);
}

// Objects are places in this array; each counts how often it was released.
#define OBJECTS 400000
static unsigned char released[OBJECTS];
static size_t objects;

static void release(void *object)
{
    (*(unsigned char *)object)++;
}

static void *new_object(void)
{
    if (objects == OBJECTS)
        return NULL;
    return &released[objects++];
}

static struct event_record of_type(uint32_t type, uint32_t number)
{
    return (struct event_record){.type = type, .number = number, .window = 7};
}

static bool same(const struct event_record *a, const struct event_record *b)
{
    return a->type == b->type && a->subtype == b->subtype && a->button == b->button &&
           a->window == b->window && a->number == b->number && a->modifiers == b->modifiers &&
           !(a->timestamp < b->timestamp) && !(a->timestamp > b->timestamp) &&
           !(a->window_x < b->window_x) && !(a->window_x > b->window_x) &&
           !(a->delta_x < b->delta_x) && !(a->delta_x > b->delta_x) && !(a->delta_y < b->delta_y) &&
           !(a->delta_y > b->delta_y) && a->click_count == b->click_count && a->phase == b->phase &&
           a->momentum_phase == b->momentum_phase && a->object == b->object;
}

// --- Directed --------------------------------------------------------------------------------

static void order_and_masks(void)
{
    struct event_queue *queue = event_queue_create(release);
    struct event_record event;
    uint64_t order = 99;
    CHECK(queue != NULL);
    CHECK(event_queue_count(queue) == 0);
    CHECK(event_queue_first(queue, EVENT_MASK_ANY) == NULL);
    CHECK(!event_queue_take(queue, EVENT_MASK_ANY, &event, &order) && order == 99);

    event = of_type(EVENT_KEY_DOWN, 1);
    CHECK(event_queue_post(queue, &event, false));
    event = of_type(EVENT_LEFT_DOWN, 2);
    CHECK(event_queue_post(queue, &event, false));
    event = of_type(EVENT_KEY_UP, 3);
    CHECK(event_queue_post(queue, &event, false));
    event = of_type(EVENT_APPLICATION_DEFINED, 4);
    CHECK(event_queue_post(queue, &event, true)); // first
    CHECK(event_queue_count(queue) == 4);

    CHECK(event_queue_first(queue, EVENT_MASK_ANY)->number == 4);
    CHECK(event_queue_first(queue, EVENT_MASK(EVENT_KEY_UP))->number == 3);
    CHECK(
        event_queue_first(queue, EVENT_MASK(EVENT_KEY_UP) | EVENT_MASK(EVENT_LEFT_DOWN))->number ==
        2);
    CHECK(event_queue_first(queue, EVENT_MASK(EVENT_SCROLL)) == NULL);
    CHECK(event_queue_first(queue, 0) == NULL);
    CHECK(event_queue_count(queue) == 4); // looking takes nothing

    CHECK(event_queue_take(queue, EVENT_MASK(EVENT_LEFT_DOWN), &event, &order));
    CHECK(event.number == 2 && order == 2);
    CHECK(!event_queue_take(queue, EVENT_MASK(EVENT_LEFT_DOWN), &event, NULL));
    CHECK(event_queue_take(queue, EVENT_MASK_ANY, &event, &order));
    CHECK(event.number == 4 && order == 4);
    CHECK(event_queue_take(queue, EVENT_MASK_ANY, &event, NULL) && event.number == 1);
    CHECK(event_queue_take(queue, EVENT_MASK_ANY, &event, NULL) && event.number == 3);
    CHECK(event_queue_count(queue) == 0);

    event = of_type(0, 1);
    CHECK(!event_queue_post(queue, &event, false));
    event = of_type(EVENT_TYPE_MAX + 1, 1);
    CHECK(!event_queue_post(queue, &event, false));
    event = of_type(EVENT_TYPE_MAX, 1);
    CHECK(event_queue_post(queue, &event, false));
    CHECK(event_queue_first(queue, UINT64_C(1) << 63) != NULL);
    event_queue_destroy(queue);
    event_queue_destroy(NULL);
}

static void joining(void)
{
    struct event_queue *queue = event_queue_create(release);
    struct event_record a = of_type(EVENT_MOUSE_MOVED, 1);
    a.timestamp = 1;
    a.window_x = 10;
    a.delta_x = 3;
    a.delta_y = -1;
    struct event_record b = a;
    b.number = 2;
    b.timestamp = 2;
    b.window_x = 14;
    b.window_y = 5;
    b.screen_x = 6;
    b.screen_y = 8;
    b.delta_x = 4;
    b.delta_y = 0.5;
    b.pressure = 0.5f;
    b.click_count = 2;
    struct event_record out;

    event_queue_post(queue, &a, false);
    event_queue_post(queue, &b, false);
    CHECK(event_queue_count(queue) == 1);
    CHECK(event_queue_take(queue, EVENT_MASK_ANY, &out, NULL));
    struct event_record joined = b; // all of the new one, but for
    joined.number = 1;
    joined.delta_x = 7;
    joined.delta_y = -0.5;
    CHECK(same(&out, &joined));
    CHECK(out.window_y > 4.9 && out.screen_x > 5.9 && out.screen_y > 7.9 && out.pressure > 0.4f);

    // Each difference that keeps two apart.
    for (int difference = 0; difference < 9; difference++) {
        struct event_record first = a, second = b;
        uint32_t type = difference == 5 || difference == 6 ? EVENT_SCROLL : EVENT_LEFT_DRAGGED;
        first.type = second.type = type;
        switch (difference) {
        case 0:
            second.type = EVENT_RIGHT_DRAGGED;
            break;
        case 1:
            second.window = 8;
            break;
        case 2:
            second.button = 1;
            break;
        case 3:
            second.modifiers = 1u << 17;
            break;
        case 4:
            second.object = new_object();
            break;
        case 5:
            second.phase = EVENT_PHASE_ENDED;
            break;
        case 6:
            second.momentum_phase = EVENT_PHASE_BEGAN;
            break;
        case 7:
            first.object = new_object();
            break;
        case 8:
            break; // none: these do join
        }
        event_queue_post(queue, &first, false);
        event_queue_post(queue, &second, false);
        CHECK(event_queue_count(queue) == (difference == 8 ? 1u : 2u));
        event_queue_discard(queue, EVENT_MASK_ANY, 0);
    }

    // Types that are never joined.
    static const uint32_t apart[] = {
        EVENT_LEFT_DOWN,    EVENT_LEFT_UP,  EVENT_KEY_DOWN,      EVENT_MOUSE_ENTERED,
        EVENT_MOUSE_EXITED, EVENT_PERIODIC, EVENT_FLAGS_CHANGED, EVENT_APPLICATION_DEFINED};
    for (size_t i = 0; i < sizeof(apart) / sizeof(apart[0]); i++) {
        struct event_record event = of_type(apart[i], 1);
        event_queue_post(queue, &event, false);
        event_queue_post(queue, &event, false);
        CHECK(event_queue_count(queue) == 2);
        event_queue_discard(queue, EVENT_MASK_ANY, 0);
    }

    // An event between them keeps them apart, also when it was taken out since.
    struct event_record up = of_type(EVENT_LEFT_UP, 5);
    event_queue_post(queue, &a, false);
    event_queue_post(queue, &up, false);
    event_queue_take(queue, EVENT_MASK(EVENT_LEFT_UP), &out, NULL);
    event_queue_post(queue, &b, false);
    CHECK(event_queue_count(queue) == 2);
    event_queue_discard(queue, EVENT_MASK_ANY, 0);

    // One that went first is not joined to, and does not join.
    event_queue_post(queue, &a, false);
    event_queue_post(queue, &b, true);
    CHECK(event_queue_count(queue) == 2);
    event_queue_post(queue, &b, false);
    CHECK(event_queue_count(queue) == 3);
    event_queue_discard(queue, EVENT_MASK_ANY, 0);

    // Somebody looked at it and gave it an object: it stays as it was seen.
    event_queue_post(queue, &a, false);
    void *seen = new_object();
    event_queue_first(queue, EVENT_MASK_ANY)->object = seen;
    event_queue_post(queue, &b, false);
    CHECK(event_queue_count(queue) == 2);
    CHECK(event_queue_take(queue, EVENT_MASK_ANY, &out, NULL) && out.object == seen);
    CHECK(*(unsigned char *)seen == 0);
    event_queue_discard(queue, EVENT_MASK_ANY, 0);

    event_queue_set_mouse_joining(queue, false);
    event_queue_post(queue, &a, false);
    event_queue_post(queue, &b, false);
    CHECK(event_queue_count(queue) == 2);
    a.type = b.type = EVENT_SCROLL;
    event_queue_post(queue, &a, false);
    event_queue_post(queue, &b, false);
    CHECK(event_queue_count(queue) == 3); // scrolling in any case
    event_queue_destroy(queue);
}

static void discarding(void)
{
    struct event_queue *queue = event_queue_create(release);
    struct event_record event;
    void *first = new_object(), *second = new_object(), *third = new_object();
    uint64_t order;

    event = of_type(EVENT_APPLICATION_DEFINED, 0);
    event.object = first;
    event_queue_post(queue, &event, false);
    event = of_type(EVENT_KEY_DOWN, 1);
    event_queue_post(queue, &event, false);
    event = of_type(EVENT_APPLICATION_DEFINED, 0);
    event.object = second;
    event_queue_post(queue, &event, false);
    event.object = third;
    event_queue_post(queue, &event, true); // first in the queue, last to arrive

    CHECK(event_queue_take(queue, EVENT_MASK(EVENT_KEY_DOWN), &event, &order));
    CHECK(event_queue_discard(queue, EVENT_MASK(EVENT_KEY_DOWN), order) == 0);
    CHECK(event_queue_discard(queue, EVENT_MASK(EVENT_APPLICATION_DEFINED), order) == 1);
    CHECK(*(unsigned char *)first == 1 && *(unsigned char *)second == 0 &&
          *(unsigned char *)third == 0);
    CHECK(event_queue_take(queue, EVENT_MASK_ANY, &event, NULL) && event.object == third);
    event_queue_destroy(queue);
    CHECK(*(unsigned char *)second == 1); // the queue had it
    CHECK(*(unsigned char *)third == 0);  // the caller has it
}

static struct event_queue *busy;
static int posts_left;
static void release_and_post(void *object)
{
    release(object);
    if (posts_left > 0) {
        posts_left--;
        struct event_record event = of_type(EVENT_APPLICATION_DEFINED, 0);
        event.object = new_object();
        event_queue_post(busy, &event, false);
        event_queue_discard(busy, EVENT_MASK(EVENT_KEY_DOWN), 0);
    }
}

static void release_that_changes_the_queue(void)
{
    size_t before = objects;
    busy = event_queue_create(release_and_post);
    for (int i = 0; i < 6; i++) {
        struct event_record event = of_type(i % 2 ? EVENT_KEY_DOWN : EVENT_APPLICATION_DEFINED, 0);
        event.object = new_object();
        event_queue_post(busy, &event, false);
    }
    posts_left = 2;
    CHECK(event_queue_discard(busy, EVENT_MASK(EVENT_APPLICATION_DEFINED), 0) == 3);
    CHECK(event_queue_count(busy) == 2); // the two posted by the releases; the keys are gone
    posts_left = 3;
    event_queue_destroy(busy);
    CHECK(objects == before + 6 + 2 + 3);
    for (size_t i = before; i < objects; i++)
        CHECK(released[i] == 1);
}

static void memory(void)
{
    failing_countdown = 1;
    CHECK(event_queue_create(release) == NULL);
    struct event_queue *queue = event_queue_create(release);
    struct event_record event = of_type(EVENT_LEFT_UP, 1);
    event.object = new_object();

    failing_countdown = 1;
    CHECK(!event_queue_post(queue, &event, false));
    CHECK(event_queue_count(queue) == 0);
    CHECK(*(unsigned char *)event.object == 0); // still the caller's

    for (long fail_at = 1; fail_at <= 300; fail_at += 13) {
        failing_countdown = fail_at;
        CHECK(!event_queue_reserve(queue, 300)); // the sanitizer sees a node that is lost
    }
    failing_countdown = 0;
    CHECK(event_queue_reserve(queue, 300));
    event.object = NULL;
    for (int i = 0; i < 300; i++) {
        failing_countdown = 1; // no post may ask for memory now
        CHECK(event_queue_post(queue, &event, i % 3 == 0));
    }
    CHECK(!event_queue_post(queue, &event, false));
    failing_countdown = 0;
    CHECK(event_queue_discard(queue, EVENT_MASK_ANY, 0) == 300);

    // A steady stream needs no memory.
    for (int i = 0; i < 1000; i++) {
        failing_countdown = 1;
        CHECK(event_queue_post(queue, &event, false));
        CHECK(event_queue_take(queue, EVENT_MASK_ANY, &event, NULL));
    }
    failing_countdown = 0;
    event_queue_destroy(queue);
}

// --- The second model ------------------------------------------------------------------------

#define MODEL_MAX 600
static struct {
    struct event_record event;
    uint64_t order;
} model[MODEL_MAX];
static size_t model_count;
static uint64_t model_order;
static bool model_joins;

static void model_remove(size_t at)
{
    memmove(&model[at], &model[at + 1], (model_count - at - 1) * sizeof(model[0]));
    model_count--;
}

static void model_post(const struct event_record *event, bool first)
{
    bool motion = event->type == 5 || event->type == 6 || event->type == 7 || event->type == 27;
    if (!first && model_count > 0 && model[model_count - 1].order == model_order &&
        ((motion && model_joins) || event->type == 22)) {
        struct event_record *last = &model[model_count - 1].event;
        if (event->object == NULL && last->object == NULL && event->type == last->type &&
            event->window == last->window && event->button == last->button &&
            event->modifiers == last->modifiers && event->phase == last->phase &&
            event->momentum_phase == last->momentum_phase) {
            struct event_record next = *event;
            next.number = last->number;
            next.subtype = last->subtype;
            next.delta_x += last->delta_x;
            next.delta_y += last->delta_y;
            *last = next;
            return;
        }
    }
    size_t at = first ? 0 : model_count;
    memmove(&model[at + 1], &model[at], (model_count - at) * sizeof(model[0]));
    model[at].event = *event;
    model[at].order = ++model_order;
    model_count++;
}

static void against_the_model(void)
{
    static const uint32_t types[] = {1, 2, 5, 5, 5, 6, 6, 10, 11, 13, 15, 22, 22, 27, 63};
    struct event_queue *queue = event_queue_create(release);
    uint64_t last_taken = 0;
    size_t first_object = objects;
    static unsigned char expected[OBJECTS];
    model_joins = true;

    for (unsigned step = 0; step < 300000; step++) {
        uint64_t mask = EVENT_MASK_ANY;
        if (random_below(3) != 0) {
            mask = 0;
            for (unsigned i = random_below(4); i > 0; i--)
                mask |= EVENT_MASK(types[random_below(15)]);
        }
        unsigned action = random_below(model_count > 500 ? 40 : 100);
        size_t at = 0;
        while (at < model_count && ((UINT64_C(1) << model[at].event.type) & mask) == 0)
            at++;
        if (action < 30) {
            struct event_record event = {0};
            uint64_t order = 0;
            bool got = event_queue_take(queue, mask, &event, &order);
            CHECK(got == (at < model_count));
            if (got && at < model_count) {
                CHECK(same(&event, &model[at].event));
                CHECK(order == model[at].order);
                last_taken = order;
                model_remove(at);
            }
        }
        else if (action < 32) {
            uint64_t before = random_below(2) ? last_taken : 0;
            size_t dropped = 0;
            for (size_t i = 0; i < model_count;) {
                if (((UINT64_C(1) << model[i].event.type) & mask) != 0 &&
                    (before == 0 || model[i].order < before)) {
                    if (model[i].event.object != NULL)
                        expected[(unsigned char *)model[i].event.object - released]++;
                    model_remove(i);
                    dropped++;
                }
                else {
                    i++;
                }
            }
            CHECK(event_queue_discard(queue, mask, before) == dropped);
        }
        else if (action < 40) {
            struct event_record *event = event_queue_first(queue, mask);
            CHECK((event != NULL) == (at < model_count));
            if (event != NULL && at < model_count) {
                CHECK(same(event, &model[at].event));
                if (event->object == NULL && random_below(4) == 0)
                    event->object = model[at].event.object = new_object();
            }
        }
        else if (action == 40) {
            model_joins = !model_joins;
            event_queue_set_mouse_joining(queue, model_joins);
        }
        else {
            struct event_record event = of_type(types[random_below(15)], step + 1);
            event.window = 1 + random_below(2);
            event.modifiers = random_below(5) == 0 ? 1u << 17 : 0;
            event.timestamp = step;
            event.window_x = random_below(100);
            event.delta_x = random_below(9);
            event.delta_y = -(double)random_below(9);
            event.click_count = (uint16_t)random_below(3);
            event.phase = (uint8_t)(event.type == 22 ? random_below(2) : 0);
            bool first = random_below(12) == 0;
            if (random_below(6) == 0)
                event.object = new_object();
            failing_happened = false;
            failing_countdown = random_below(4) == 0 ? 1 : 0;
            bool posted = event_queue_post(queue, &event, first);
            failing_countdown = 0;
            CHECK(posted == !failing_happened);
            if (posted)
                model_post(&event, first);
        }
        CHECK(event_queue_count(queue) == model_count);
    }
    for (size_t i = 0; i < model_count; i++)
        if (model[i].event.object != NULL)
            expected[(unsigned char *)model[i].event.object - released]++;
    event_queue_destroy(queue);
    CHECK(objects < OBJECTS);
    CHECK(memcmp(released + first_object, expected + first_object, objects - first_object) == 0);
}

int main(void)
{
    order_and_masks();
    joining();
    discarding();
    release_that_changes_the_queue();
    memory();
    against_the_model();
    printf("appkit_eventqueue: %lu checks, %lu failed\n", checks, failed);
    return failed != 0;
}
