// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "convert.h"

#include <math.h>

struct screen_rect convert_rect_from_server(struct ws_rect rect, int32_t primary_height)
{
    return (struct screen_rect){
        .x = rect.x,
        .y = (double)primary_height - ((double)rect.y + rect.height),
        .width = rect.width,
        .height = rect.height,
    };
}

// The nearest whole number, a half upwards. Not floor(value + 0.5), whose sum is itself
// rounded and gives 1 for the number just below a half.
static double nearest(double value)
{
    double below = floor(value);
    return value - below >= 0.5 ? below + 1 : below;
}

static double limited(double value, double low, double high)
{
    return value < low ? low : value > high ? high : value;
}

static int32_t side(double wanted, double rounded)
{
    return (int32_t)limited(rounded, wanted > 0 ? 1 : 0, WS_SIZE_MAX);
}

bool convert_rect_to_server(struct screen_rect rect, int32_t primary_height, struct ws_rect *out)
{
    if (!isfinite(rect.x) || !isfinite(rect.y) || !isfinite(rect.width) || !isfinite(rect.height) ||
        rect.width < 0 || rect.height < 0)
        return false;
    // Rounded in AppKit's direction and turned over afterwards, so that a half goes the same
    // way for every height of the screen. The far edges may be infinite; the limits hold them.
    double left = nearest(rect.x);
    double right = nearest(rect.x + rect.width);
    double bottom = nearest(rect.y);
    double top = nearest(rect.y + rect.height);
    int32_t height = side(rect.height, top - bottom);
    // From the bottom when the height was raised or cut, so that the place AppKit names holds.
    out->x = (int32_t)limited(left, -WS_COORD_MAX, WS_COORD_MAX);
    out->y = (int32_t)limited(primary_height - (bottom + height), -WS_COORD_MAX, WS_COORD_MAX);
    out->width = side(rect.width, right - left);
    out->height = height;
    return true;
}

uint8_t convert_phase(uint8_t device_phase)
{
    // The left numbers are kIOHIDEventPhase... of IOHIDFamily's IOHIDEventTypes.h.
    static const struct {
        uint8_t device, event;
    } bits[] = {
        {1u << 0, EVENT_PHASE_BEGAN},     {1u << 1, EVENT_PHASE_CHANGED},
        {1u << 2, EVENT_PHASE_ENDED},     {1u << 3, EVENT_PHASE_CANCELLED},
        {1u << 7, EVENT_PHASE_MAY_BEGIN},
    };
    unsigned phase = EVENT_PHASE_NONE;
    for (unsigned i = 0; i < sizeof(bits) / sizeof(bits[0]); i++)
        if ((device_phase & bits[i].device) != 0)
            phase |= bits[i].event;
    return (uint8_t)phase;
}

static uint32_t by_button(uint16_t button, enum event_type left, enum event_type right,
                          enum event_type other)
{
    return button == 0 ? left : button == 1 ? right : other;
}

bool convert_event(const struct ws_event *event, int32_t primary_height, int32_t window_height,
                   struct event_record *out)
{
    struct event_record record = {
        .window = event->window,
        .number = event->number,
        .modifiers = event->modifiers,
        // Whole seconds apart from the rest, so that a long uptime keeps its nanoseconds as
        // well as a double can.
        .timestamp =
            (double)(event->time_ns / 1000000000u) + (double)(event->time_ns % 1000000000u) / 1e9,
    };
    bool has_place = true;
    switch (event->type) {
    case WS_EVENT_MOUSE_DOWN:
        record.type = by_button(event->button, EVENT_LEFT_DOWN, EVENT_RIGHT_DOWN, EVENT_OTHER_DOWN);
        break;
    case WS_EVENT_MOUSE_UP:
        record.type = by_button(event->button, EVENT_LEFT_UP, EVENT_RIGHT_UP, EVENT_OTHER_UP);
        break;
    case WS_EVENT_MOUSE_DRAGGED:
        record.type =
            by_button(event->button, EVENT_LEFT_DRAGGED, EVENT_RIGHT_DRAGGED, EVENT_OTHER_DRAGGED);
        break;
    case WS_EVENT_MOUSE_MOVED:
        record.type = EVENT_MOUSE_MOVED;
        break;
    case WS_EVENT_MOUSE_ENTERED:
        record.type = EVENT_MOUSE_ENTERED;
        break;
    case WS_EVENT_MOUSE_EXITED:
        record.type = EVENT_MOUSE_EXITED;
        break;
    case WS_EVENT_SCROLL:
        record.type = EVENT_SCROLL;
        record.phase = convert_phase(event->phase);
        record.momentum_phase = convert_phase(event->momentum_phase);
        break;
    case WS_EVENT_KEY_DOWN:
        record.type = EVENT_KEY_DOWN;
        record.repeat = event->repeat;
        has_place = false;
        break;
    case WS_EVENT_KEY_UP:
        record.type = EVENT_KEY_UP;
        has_place = false;
        break;
    case WS_EVENT_FLAGS_CHANGED:
        record.type = EVENT_FLAGS_CHANGED;
        has_place = false;
        break;
    case WS_EVENT_APP_ACTIVATED:
        record.type = EVENT_APPKIT_DEFINED;
        record.subtype = EVENT_SUBTYPE_ACTIVATED;
        has_place = false;
        break;
    case WS_EVENT_APP_DEACTIVATED:
        record.type = EVENT_APPKIT_DEFINED;
        record.subtype = EVENT_SUBTYPE_DEACTIVATED;
        has_place = false;
        break;
    default:
        return false;
    }
    if (has_place) {
        record.button = event->button;
        record.click_count = event->click_count;
        record.pressure = event->pressure;
        record.delta_x = event->delta_x;
        record.delta_y = event->delta_y;
        record.screen_x = event->x;
        record.screen_y = primary_height - event->y;
        record.window_x = event->window_x;
        record.window_y = window_height - event->window_y;
    }
    else {
        record.key_code = event->key_code;
    }
    *out = record;
    return true;
}
