/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "model.h"

#include <stdlib.h>
#include <string.h>

static uint32_t next_random(struct model *model)
{
    model->seed = model->seed * 1103515245u + 12345u;
    return model->seed >> 8;
}

static void broken(struct model *model, const char *what)
{
    if (!model->broken)
        model->broken = what;
}

/* The device's view of an address; it reaches nothing but its memory. */
static uint8_t *reach(struct model *model, uint64_t bus, uint64_t size)
{
    if (bus < MODEL_BUS || size > MODEL_MEMORY || bus - MODEL_BUS > MODEL_MEMORY - size) {
        broken(model, "an address outside of the driver's memory");
        return NULL;
    }
    return model->memory + (bus - MODEL_BUS);
}

static uint32_t get32(const uint8_t *p)
{
    uint32_t value;

    memcpy(&value, p, 4);
    return value;
}

static uint64_t get64(const uint8_t *p)
{
    uint64_t value;

    memcpy(&value, p, 8);
    return value;
}

static void put32(uint8_t *p, uint32_t value)
{
    memcpy(p, &value, 4);
}

struct model_resource *model_resource(struct model *model, uint32_t id)
{
    for (int i = 0; id != 0 && i < MODEL_RESOURCES; i++) {
        if (model->resources[i].id == id)
            return &model->resources[i];
    }
    return NULL;
}

static void drop(struct model_resource *resource)
{
    free(resource->pixels);
    memset(resource, 0, sizeof(*resource));
}

static void reset(struct model *model)
{
    model->status = 0;
    model->accepted = 0;
    model->config_vector = 0xffff;
    memset(model->queue, 0, sizeof(model->queue));
    for (int i = 0; i < 2; i++)
        model->queue[i].size = model->queue_size[i];
    for (int i = 0; i < MODEL_RESOURCES; i++)
        drop(&model->resources[i]);
    model->shown = 0;
    model->resets++;
}

void model_init(struct model *model)
{
    memset(model, 0, sizeof(*model));
    model->features = (1ull << 32) | 2 | 1; /* also 3D, which nobody asked for */
    model->queue_size[0] = 256;
    model->queue_size[1] = 16;
    model->notify_off[1] = 1;
    model->queues = 2;
    model->scanouts = 1;
    model->enabled = 1;
    model->width = 32;
    model->height = 16;
    model->edid_size = 1024;
    memcpy(model->edid, "\0\xff\xff\xff\xff\xff\xff\0", 8);
    model->edid[127] = 6; /* 6 * 255 + 6 = 6 * 256 */
    model->refuse_after = -1;
    model->seed = 1;
    model->now = 1000;
    model->memory = calloc(1, MODEL_MEMORY);
    reset(model);
    model->resets = 0;
}

void model_free(struct model *model)
{
    for (int i = 0; i < MODEL_RESOURCES; i++)
        drop(&model->resources[i]);
    free(model->memory);
}

/* --- Commands. The answer's type; its size when it is not a bare header. --- */

/* What a person sees is what the device last put on the screen. */
static void paint(struct model *model, const uint8_t *rect)
{
    struct model_resource *r = model_resource(model, model->shown);
    uint32_t x = rect ? get32(rect) : 0, y = rect ? get32(rect + 4) : 0;
    uint32_t w = rect ? get32(rect + 8) : 0, h = rect ? get32(rect + 12) : 0;

    if (!r) {
        memset(model->screen, 0, sizeof(model->screen));
        model->screen_width = model->screen_height = 0;
        return;
    }
    if (!rect) {
        w = r->width;
        h = r->height;
    }
    if (r->width * r->height > MODEL_SCREEN)
        return;
    model->screen_width = r->width;
    model->screen_height = r->height;
    for (uint32_t row = y; row < y + h; row++)
        memcpy(&model->screen[row * r->width + x], &r->pixels[row * r->width + x], w * 4u);
}

static bool inside(const struct model_resource *r, const uint8_t *rect)
{
    uint64_t x = get32(rect), y = get32(rect + 4), w = get32(rect + 8), h = get32(rect + 12);

    return w != 0 && h != 0 && x + w <= r->width && y + h <= r->height;
}

/* One pixel of guest memory, through the list the driver attached. */
static uint32_t fetch(struct model *model, const struct model_resource *r, uint64_t offset)
{
    for (uint32_t i = 0; i < r->count; i++) {
        if (offset < r->entries[i].length) {
            const uint8_t *p = reach(model, r->entries[i].bus + offset, 4);

            return p ? get32(p) : 0;
        }
        offset -= r->entries[i].length;
    }
    broken(model, "a transfer beyond the attached memory");
    return 0;
}

static uint32_t work(struct model *model, const uint8_t *request, uint32_t size,
                     const uint8_t *list, uint32_t list_size, uint8_t *body, uint32_t *extra)
{
    uint32_t type = get32(request);
    struct model_resource *r;

    *extra = 0;
    switch (type) {
    case 0x100: /* display info */
        for (uint32_t i = 0; i < 16; i++) {
            put32(body + i * 24 + 8, model->width);
            put32(body + i * 24 + 12, model->height);
            put32(body + i * 24 + 16, (model->enabled >> i) & 1);
        }
        *extra = 16 * 24;
        return 0x1101;
    case 0x101: /* create 2D */
        if (size != 40)
            broken(model, "the size of a create command");
        if (model_resource(model, get32(request + 24)) || get32(request + 24) == 0)
            broken(model, "an identifier that is in use");
        for (int i = 0; i < MODEL_RESOURCES; i++) {
            r = &model->resources[i];
            if (r->id == 0) {
                r->id = get32(request + 24);
                r->width = get32(request + 32);
                r->height = get32(request + 36);
                r->pixels = calloc((size_t)r->width * r->height, 4);
                return 0x1100;
            }
        }
        return 0x1201;
    case 0x102: /* unref */
        r = model_resource(model, get32(request + 24));
        if (!r)
            return 0x1203;
        if (model->shown == r->id)
            broken(model, "the buffer on the screen was destroyed");
        drop(r);
        return 0x1100;
    case 0x103: /* set scanout */
        if (get32(request + 40) >= model->scanouts)
            return 0x1202;
        if (get32(request + 44) != 0) {
            r = model_resource(model, get32(request + 44));
            if (!r)
                return 0x1203;
            if (!inside(r, request + 24))
                return 0x1205;
        }
        model->shown = get32(request + 44);
        model->shown_scanout = get32(request + 40);
        paint(model, NULL);
        return 0x1100;
    case 0x104: /* flush */
        r = model_resource(model, get32(request + 40));
        if (!r)
            return 0x1203;
        if (!inside(r, request + 24))
            return 0x1205;
        model->flushes++;
        if (model->shown == r->id)
            paint(model, request + 24);
        return 0x1100;
    case 0x105: /* transfer */
        r = model_resource(model, get32(request + 48));
        if (!r)
            return 0x1203;
        if (!inside(r, request + 24))
            return 0x1205;
        for (uint32_t row = 0; row < get32(request + 36); row++) {
            for (uint32_t x = 0; x < get32(request + 32); x++) {
                uint32_t at = (get32(request + 28) + row) * r->width + get32(request + 24) + x;

                r->pixels[at] =
                    fetch(model, r, get64(request + 40) + ((uint64_t)row * r->width + x) * 4);
            }
        }
        return 0x1100;
    case 0x106: /* attach backing */
        r = model_resource(model, get32(request + 24));
        if (!r || !list || get32(request + 28) > 8)
            return 0x1203;
        if (list_size != get32(request + 28) * 16) {
            broken(model, "the size of a list");
            return 0x1203;
        }
        r->count = get32(request + 28);
        memcpy(r->entries, list, list_size);
        return 0x1100;
    case 0x10a: /* EDID */
        if (!(model->accepted & 2))
            broken(model, "asks for an EDID without the feature");
        put32(body, model->edid_size);
        memcpy(body + 8, model->edid, 1024);
        *extra = 8 + 1024;
        return 0x1104;
    case 0x300: /* pointer */
    case 0x301:
        model->cursor_scanout = get32(request + 24);
        model->cursor_x = get32(request + 28);
        model->cursor_y = get32(request + 32);
        if (type == 0x300) {
            r = model_resource(model, get32(request + 40));
            if (get32(request + 40) != 0 && (!r || r->width != 64 || r->height != 64))
                return 0x1203;
            model->cursor = get32(request + 40);
        }
        return 0x1100;
    default:
        broken(model, "a command that does not exist");
        return 0x1200;
    }
}

static void answer(struct model *model, int number, uint16_t head)
{
    uint8_t *desc = reach(model, model->queue[number].desc, model->queue[number].size * 16ull);
    uint8_t *used = reach(model, model->queue[number].used, model->queue[number].size * 8ull + 4);
    const uint8_t *request = NULL, *list = NULL;
    uint8_t *reply = NULL;
    uint32_t size = 0, list_size = 0, space = 0, at = head, length, type, extra, id = head;
    uint8_t body[2048];
    uint16_t index;
    bool lies = model->lie != HONEST && (int)model->commands >= model->lie_after;

    if (!desc || !used)
        return;
    for (int i = 0; i < 4; i++) {
        const uint8_t *d;
        uint32_t flags, bytes;
        uint8_t *memory;

        if (at >= model->queue[number].size) {
            broken(model, "a descriptor beyond the queue");
            return;
        }
        d = desc + at * 16;
        bytes = get32(d + 8);
        flags = get32(d + 12) & 0xffff;
        memory = reach(model, get64(d), bytes);
        if (!memory)
            return;
        if (flags & 2) {
            reply = memory;
            space = bytes;
        }
        else if (!request) {
            request = memory;
            size = bytes;
        }
        else {
            list = memory;
            list_size = bytes;
        }
        if (!(flags & 1))
            break;
        at = get32(d + 12) >> 16;
    }
    if (!request || !reply || size < 24 || space < 24) {
        broken(model, "a command without a request or an answer");
        return;
    }
    if (!(get32(request + 4) & 1))
        broken(model, "a command without a fence");
    memset(body, 0, sizeof(body));
    if (model->refuse_after >= 0 && (int)model->commands == model->refuse_after) {
        type = 0x1200;
        extra = 0;
    }
    else {
        type = work(model, request, size, list, list_size, body, &extra);
    }
    model->commands++;
    if (lies && model->lie == SILENT)
        return;
    length = 24 + extra;
    if (space < length) {
        broken(model, "no room for the answer");
        return;
    }
    if (number == 1 && !model->pointer_answers && !lies) {
        length = 0;
        goto taken;
    }
    if (lies && model->lie == WRONG_TYPE)
        type = 0x1105;
    if (lies && model->lie == ERROR_CODE_WILD)
        type = 0x12ff;
    memcpy(reply + 24, body, extra);
    put32(reply, type);
    put32(reply + 4, lies && model->lie == NO_FENCE ? 0 : 1);
    memcpy(reply + 8, request + 8, 8);
    if (lies && model->lie == WRONG_FENCE)
        reply[8] ^= 1;
    if (lies && model->lie == LENGTH_SHORT)
        length = 8;
    if (lies && model->lie == LENGTH_LONG)
        length = 1u << 30;
    if (lies && model->lie == LENGTH_HEADER)
        length = 24;
    if (lies && model->lie == USED_ID_WILD)
        id = 60000;
    if (lies && model->lie == USED_ID_MIDDLE)
        id = head + 1u;
    if (lies && model->lie == USED_ID_IDLE)
        id = 15 * (head == 0);
taken:
    put32(used + 4 + (model->queue[number].done % model->queue[number].size) * 8, id);
    put32(used + 8 + (model->queue[number].done % model->queue[number].size) * 8, length);
    index = ++model->queue[number].done;
    if (lies && model->lie == USED_INDEX_JUMPS)
        index = (uint16_t)(index + 1000);
    memcpy(used + 2, &index, 2);
    if (model->watch)
        model->watch(model);
}

/* Works on so many commands of those the doorbell announced. */
void model_work(struct model *model, uint32_t commands)
{
    for (int number = 0; number < 2; number++) {
        uint8_t *avail;
        uint16_t index;

        if (!model->queue[number].enable || !(model->status & 4) || !model->queue[number].rung)
            continue;
        avail = reach(model, model->queue[number].avail, model->queue[number].size * 2ull + 4);
        if (!avail)
            continue;
        memcpy(&index, avail + 2, 2);
        while (model->queue[number].seen != index && model->queue[number].count < 64) {
            memcpy(&model->queue[number].waiting[model->queue[number].count++],
                   avail + 4 + (model->queue[number].seen % model->queue[number].size) * 2, 2);
            model->queue[number].seen++;
        }
        for (uint32_t i = 0; i < commands && model->queue[number].count != 0; i++) {
            uint32_t pick = model->shuffle ? next_random(model) % model->queue[number].count : 0;
            uint16_t head = model->queue[number].waiting[pick];

            model->queue[number].count--;
            memmove(&model->queue[number].waiting[pick], &model->queue[number].waiting[pick + 1],
                    (model->queue[number].count - pick) * 2);
            answer(model, number, head);
        }
    }
}

/* --- The driver's side --- */

static uint32_t common_read(struct model *model, uint32_t offset)
{
    uint32_t q = model->queue_select & 1;
    bool none = model->queue_select >= model->queues;

    switch (offset) {
    case 4:
        return model->feature_select < 2
                   ? (uint32_t)(model->features >> (32 * model->feature_select))
                   : 0;
    case 16:
        return model->config_vector;
    case 18:
        return model->queues;
    case 20:
        /* While it is reset it does not read 0 (4.1.4.3.2). */
        return model->resetting ? model->status | 1 : model->status;
    case 24:
        return none ? 0 : model->queue[q].size;
    case 26:
        return model->queue[q].vector;
    case 28:
        return model->queue[q].enable;
    case 30:
        return model->notify_off[q];
    default:
        broken(model, "a register nobody reads");
        return 0;
    }
}

static uint32_t host_read(void *context, int region, uint32_t offset, uint32_t size)
{
    struct model *model = context;
    uint32_t value = 0;

    if (model->lie == TAKEN_OUT && (int)model->commands >= model->lie_after)
        value = UINT32_MAX;
    else if (region == VGPU_COMMON)
        value = common_read(model, offset);
    else if (region == VGPU_DEVICE)
        value = offset == 0   ? (model->restless ? 1 : model->events)
                : offset == 8 ? model->scanouts
                              : 0;
    if (region == VGPU_COMMON && offset == 20 && model->lie == NEEDS_RESET_NOW &&
        (model->status & 4) && (int)model->commands >= model->lie_after)
        value |= 64;
    return size == 4 ? value : value & ((1u << (8 * size)) - 1);
}

static void set_half(uint64_t *value, bool high, uint32_t half)
{
    *value =
        high ? (*value & 0xffffffffu) | ((uint64_t)half << 32) : (*value & ~0xffffffffull) | half;
}

static void host_write(void *context, int region, uint32_t offset, uint32_t size, uint32_t value)
{
    struct model *model = context;
    uint32_t q = model->queue_select & 1;

    (void)size;
    if (region == VGPU_NOTIFY) {
        if (offset != model->notify_off[value & 1] * 4 || value > 1)
            broken(model, "the wrong doorbell");
        if (!(model->status & 4))
            broken(model, "a doorbell before the driver was ready");
        model->queue[value & 1].rung = true;
        return;
    }
    if (region == VGPU_DEVICE) {
        if (offset != 4)
            broken(model, "a register of the device that is read-only");
        model->events &= ~value;
        return;
    }
    switch (offset) {
    case 0:
        model->feature_select = value;
        break;
    case 8:
        model->driver_select = value;
        break;
    case 12:
        if (model->driver_select < 2)
            set_half(&model->accepted, model->driver_select == 1, value);
        break;
    case 16:
        model->config_vector = (uint16_t)(model->no_vectors ? 0xffff : value);
        break;
    case 20:
        if (value == 0) {
            if (model->slow_reset && !model->resetting)
                model->resetting = model->slow_reset;
            else if (!model->stuck_reset && !model->slow_reset)
                reset(model);
            break;
        }
        if ((value & 8) && !(model->status & 8)) {
            if (model->accepted & ~model->features)
                broken(model, "accepts a feature that was not offered");
            if (model->refuse_features)
                value &= ~8u;
        }
        if (model->refuse_ok)
            value &= ~4u;
        model->status = value;
        break;
    case 22:
        model->queue_select = value;
        break;
    case 24:
        model->queue[q].size = value;
        break;
    case 26:
        model->queue[q].vector = model->no_vectors ? 0xffff : value;
        break;
    case 28:
        if (model->status & 4)
            broken(model, "a queue is enabled after the driver was ready");
        model->queue[q].enable = value;
        break;
    case 32:
    case 36:
        set_half(&model->queue[q].desc, offset == 36, value);
        break;
    case 40:
    case 44:
        set_half(&model->queue[q].avail, offset == 44, value);
        break;
    case 48:
    case 52:
        set_half(&model->queue[q].used, offset == 52, value);
        break;
    default:
        broken(model, "a register nobody writes");
    }
}

static uint64_t host_time(void *context)
{
    return ((struct model *)context)->now += 10;
}

static void host_pause(void *context)
{
    struct model *model = context;

    model->now += 1000;
    /* The device stands still with the rest of the machine; only the clock goes on. */
    if (++model->pauses == model->stop_at) {
        model->now += model->stop_time;
        return;
    }
    if (model->resetting && --model->resetting == 0)
        reset(model);
    if (!model->paused && (model->lazy == 0 || ++model->waits % model->lazy == 0))
        model_work(model, 1);
}

static void host_barrier(void *context)
{
    (void)context;
}

struct vgpu_host model_host(struct model *model)
{
    return (struct vgpu_host){.context = model,
                              .read = host_read,
                              .write = host_write,
                              .microseconds = host_time,
                              .pause = host_pause,
                              .barrier = host_barrier};
}

struct vgpu_layout model_layout(void)
{
    struct vgpu_layout layout = {.region = {[VGPU_COMMON] = {4, 0, 4096},
                                            [VGPU_NOTIFY] = {4, 12288, 4096},
                                            [VGPU_DEVICE] = {4, 8192, 4096}},
                                 .notify_multiplier = 4};
    return layout;
}

struct vgpu_memory model_memory(struct model *model, uint32_t offset)
{
    return (struct vgpu_memory){model->memory + offset, (uint64_t)MODEL_BUS + offset};
}
