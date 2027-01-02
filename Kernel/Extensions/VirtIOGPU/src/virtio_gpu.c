/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "virtio_gpu.h"

#ifdef KERNEL
#include <libkern/libkern.h>
#include <string.h>
#else
#include <string.h>
#endif

/* The common configuration structure (4.1.4.3). */
enum {
    DEVICE_FEATURE_SELECT = 0,
    DEVICE_FEATURE = 4,
    DRIVER_FEATURE_SELECT = 8,
    DRIVER_FEATURE = 12,
    CONFIG_VECTOR = 16,
    NUM_QUEUES = 18,
    DEVICE_STATUS = 20,
    QUEUE_SELECT = 22,
    QUEUE_SIZE = 24,
    QUEUE_VECTOR = 26,
    QUEUE_ENABLE = 28,
    QUEUE_NOTIFY_OFF = 30,
    QUEUE_DESC = 32,
    QUEUE_DRIVER = 40,
    QUEUE_DEVICE = 48,
    COMMON_SIZE = 56,
};

/* Device status (2.1). */
enum {
    ACKNOWLEDGE = 1,
    DRIVER = 2,
    DRIVER_OK = 4,
    FEATURES_OK = 8,
    NEEDS_RESET = 64,
};

/* Features: the first word is the device's own (5.7.3), the second is 6. */
#define FEATURE_EDID (1u << 1)
#define FEATURE_VERSION_1 (1u << 0)
#define FEATURE_ACCESS_PLATFORM (1u << 1)

/* The gpu's configuration (5.7.4). */
enum { EVENTS_READ = 0, EVENTS_CLEAR = 4, NUM_SCANOUTS = 8, DEVICE_SIZE = 16 };
#define EVENT_DISPLAY 1u

enum { CONTROL_QUEUE, CURSOR_QUEUE };

/* Commands and answers (5.7.6.7). */
enum {
    CMD_GET_DISPLAY_INFO = 0x0100,
    CMD_RESOURCE_CREATE_2D,
    CMD_RESOURCE_UNREF,
    CMD_SET_SCANOUT,
    CMD_RESOURCE_FLUSH,
    CMD_TRANSFER_TO_HOST_2D,
    CMD_RESOURCE_ATTACH_BACKING,
    CMD_GET_EDID = 0x010a,
    CMD_UPDATE_CURSOR = 0x0300,
    CMD_MOVE_CURSOR,
    RESP_OK_NODATA = 0x1100,
    RESP_OK_DISPLAY_INFO,
    RESP_OK_EDID = 0x1104,
    RESP_ERR_FIRST = 0x1200,
    RESP_ERR_LAST = 0x1205,
};
#define FLAG_FENCE 1u
#define FORMAT_B8G8R8A8 1u
#define FORMAT_B8G8R8X8 2u
#define MAX_SCANOUTS 16u

struct header {
    uint32_t type;
    uint32_t flags;
    uint64_t fence;
    uint32_t context;
    uint32_t ring;
};

struct rect_wire {
    uint32_t x, y, width, height;
};

/* Every request is one of these; none is longer than 64 bytes. */
union request {
    struct header header;
    struct {
        struct header header;
        uint32_t scanout, zero;
    } get_edid;
    struct {
        struct header header;
        uint32_t id, format, width, height;
    } create;
    struct {
        struct header header;
        uint32_t id, zero;
    } unref;
    struct {
        struct header header;
        struct rect_wire area;
        uint32_t scanout, id;
    } scanout;
    struct {
        struct header header;
        struct rect_wire area;
        uint32_t id, zero;
    } flush;
    struct {
        struct header header;
        struct rect_wire area;
        uint64_t offset;
        uint32_t id, zero;
    } transfer;
    struct {
        struct header header;
        uint32_t id, count;
    } attach;
    struct {
        struct header header;
        uint32_t scanout, x, y, zero;
        uint32_t id, hot_x, hot_y, zero2;
    } cursor;
};

struct display_info {
    struct header header;
    struct {
        struct rect_wire area;
        uint32_t enabled, flags;
    } modes[MAX_SCANOUTS];
};

struct edid_answer {
    struct header header;
    uint32_t size, zero;
    uint8_t edid[VGPU_EDID_MAX];
};

/* Split queues (2.7). */
struct descriptor {
    uint64_t bus;
    uint32_t length;
    uint16_t flags;
    uint16_t next;
};
#define DESC_NEXT 1u
#define DESC_WRITE 2u

struct available {
    uint16_t flags;
    uint16_t index;
    uint16_t ring[];
};

struct used {
    uint16_t flags;
    uint16_t index;
    struct {
        uint32_t id;
        uint32_t length;
    } ring[];
};

#define MAX_QUEUE 64u
#define MIN_QUEUE 16u
/* A command has three descriptors: the request, a list, the answer. */
#define PER_SLOT 3u

/* Where things are in the memory. A command is a request and an answer. */
#define CONTROL_RINGS 0u
#define CURSOR_RINGS 4096u
#define CONTROL_COMMANDS 8192u
#define CURSOR_COMMANDS 12288u
#define COMMAND_SIZE 128u
#define ANSWER_AT 96u
#define DISPLAY_ANSWER 16384u
#define EDID_ANSWER 20480u

_Static_assert(sizeof(union request) <= ANSWER_AT, "a request fits");
_Static_assert(sizeof(struct header) == 24 && sizeof(struct descriptor) == 16, "the layout");
_Static_assert(sizeof(struct display_info) == 408 && sizeof(struct edid_answer) == 1056, "answers");
_Static_assert(EDID_ANSWER + sizeof(struct edid_answer) <= VGPU_MEMORY_SIZE, "all of it fits");
_Static_assert(MAX_QUEUE / PER_SLOT == VGPU_SLOTS && MIN_QUEUE / PER_SLOT == VGPU_CURSOR_SLOTS,
               "a slot for every three descriptors");

#define RESET_LIMIT_US 1000000u
#define COMMAND_LIMIT_US 2000000u
/* Above the 100 ms after which the driver looks at a screen nobody draws on. */
#define STEP_LIMIT_US 200000u

/* --- Finding the registers (4.1.4) --- */

int virtio_gpu_layout(uint32_t (*read)(void *, uint32_t), void *context, struct vgpu_layout *out)
{
    static const uint32_t needed[VGPU_REGIONS] = {COMMON_SIZE, 2, DEVICE_SIZE};
    bool found[VGPU_REGIONS] = {false, false, false};
    uint32_t at;

    memset(out, 0, sizeof(*out));
    if (!((read(context, 4) >> 16) & 0x10)) /* no list of capabilities */
        return VGPU_UNSUPPORTED;
    at = read(context, 0x34) & 0xfc;
    /* 48 capabilities fill the space: a longer list is a loop. */
    for (uint32_t i = 0; i < 48 && at >= 0x40; i++) {
        uint32_t head = read(context, at);
        uint32_t length = (head >> 16) & 0xff;
        uint32_t type = head >> 24;
        int region = type == 1   ? VGPU_COMMON
                     : type == 2 ? VGPU_NOTIFY
                     : type == 4 ? VGPU_DEVICE
                                 : -1;

        if ((head & 0xff) == 0x09 && region >= 0 && !found[region] && at + length <= 0x100 &&
            length >= (region == VGPU_NOTIFY ? 20u : 16u)) {
            struct vgpu_region *r = &out->region[region];

            r->bar = (uint8_t)(read(context, at + 4) & 0xff);
            r->offset = read(context, at + 8);
            r->length = read(context, at + 12);
            /* The first one that can be used is the one to use (4.1.4). */
            if (r->bar <= 5 && r->length >= needed[region] && r->offset % 4 == 0 &&
                r->offset <= UINT32_MAX - r->length) {
                found[region] = true;
                if (region == VGPU_NOTIFY)
                    out->notify_multiplier = read(context, at + 16);
            }
        }
        at = (head >> 8) & 0xfc;
    }
    return found[VGPU_COMMON] && found[VGPU_NOTIFY] && found[VGPU_DEVICE] ? VGPU_OK
                                                                          : VGPU_UNSUPPORTED;
}

/* --- Registers --- */

static uint32_t common(struct vgpu *gpu, uint32_t offset, uint32_t size)
{
    return gpu->host.read(gpu->host.context, VGPU_COMMON, offset, size);
}

static void set_common(struct vgpu *gpu, uint32_t offset, uint32_t size, uint32_t value)
{
    gpu->host.write(gpu->host.context, VGPU_COMMON, offset, size, value);
}

static void set_common64(struct vgpu *gpu, uint32_t offset, uint64_t value)
{
    set_common(gpu, offset, 4, (uint32_t)value);
    set_common(gpu, offset + 4, 4, (uint32_t)(value >> 32));
}

/* A device that was taken out answers every read with ones. */
static bool is_gone(struct vgpu *gpu)
{
    if (common(gpu, DEVICE_STATUS, 1) == 0xff)
        gpu->gone = true;
    return gpu->gone;
}

/*
 * The time that the limits count. A virtual machine can stand still, and the device
 * with it, while the clock goes on: the host slept, or had no processor for it. What
 * passed between two looks at the clock counts for STEP_LIMIT_US at most, so a jump
 * is one step, and the device is looked at again before it is given up. A device that
 * is dead while the driver runs has the limits above, as the steps are short then.
 */
static uint64_t waited(struct vgpu *gpu)
{
    const uint64_t now = gpu->host.microseconds(gpu->host.context);
    const uint64_t step = now - gpu->clock;

    gpu->clock = now;
    gpu->waited += step < STEP_LIMIT_US ? step : STEP_LIMIT_US;
    return gpu->waited;
}

/*
 * From here on the device gets nothing more. A command it did not answer in time stays
 * in its slot: the device may still read what it names and write the answer, and
 * both are in memory of ours that is used for nothing else until virtio_gpu_start() has
 * seen the reset end. Nobody reads an answer that comes that late. When the reset does
 * not end either, the caller takes the bus away from the device (VGPU_FAILED of
 * virtio_gpu_stop()).
 */
static int fail(struct vgpu *gpu)
{
    gpu->failed = true;
    return is_gone(gpu) ? VGPU_GONE : VGPU_FAILED;
}

static int state(const struct vgpu *gpu)
{
    if (gpu->gone)
        return VGPU_GONE;
    return gpu->running && !gpu->failed ? VGPU_OK : VGPU_FAILED;
}

/* --- Starting and stopping --- */

void virtio_gpu_init(struct vgpu *gpu, const struct vgpu_host *host, struct vgpu_memory memory,
                     const struct vgpu_layout *layout, uint16_t vector)
{
    memset(gpu, 0, sizeof(*gpu));
    gpu->host = *host;
    gpu->memory = memory;
    gpu->notify_multiplier = layout->notify_multiplier;
    gpu->notify_length = layout->region[VGPU_NOTIFY].length;
    gpu->vector = vector;
    gpu->next_id = 1;
}

int virtio_gpu_stop(struct vgpu *gpu)
{
    uint64_t limit;

    gpu->running = false;
    if (is_gone(gpu))
        return VGPU_GONE;
    set_common(gpu, DEVICE_STATUS, 1, 0);
    /* The reset is done when the status reads 0 (4.1.4.3.2). */
    limit = waited(gpu) + RESET_LIMIT_US;
    for (;;) {
        uint32_t status = common(gpu, DEVICE_STATUS, 1);

        if (status == 0)
            return VGPU_OK;
        if (status == 0xff) {
            gpu->gone = true;
            return VGPU_GONE;
        }
        if (waited(gpu) > limit) {
            gpu->failed = true;
            return VGPU_FAILED;
        }
        gpu->host.pause(gpu->host.context);
    }
}

static bool set_status(struct vgpu *gpu, uint32_t status)
{
    set_common(gpu, DEVICE_STATUS, 1, status);
    return common(gpu, DEVICE_STATUS, 1) == status;
}

static int start_queue(struct vgpu *gpu, struct vgpu_queue *queue, uint16_t number, uint32_t rings,
                       uint32_t commands, uint16_t limit)
{
    uint8_t *base = (uint8_t *)gpu->memory.address;
    uint32_t size, off;
    uint64_t doorbell;

    set_common(gpu, QUEUE_SELECT, 2, number);
    size = common(gpu, QUEUE_SIZE, 2);
    if (size < MIN_QUEUE || size > 32768 || (size & (size - 1)) != 0)
        return VGPU_UNSUPPORTED;
    if (size > limit)
        size = limit;
    set_common(gpu, QUEUE_SIZE, 2, size);
    off = common(gpu, QUEUE_NOTIFY_OFF, 2);
    doorbell = (uint64_t)off * gpu->notify_multiplier;
    if (doorbell % 2 != 0 || doorbell + 2 > gpu->notify_length)
        return VGPU_UNSUPPORTED;

    queue->size = (uint16_t)size;
    queue->slots = (uint16_t)(size / PER_SLOT);
    queue->next = 0;
    queue->seen = 0;
    queue->doorbell = (uint32_t)doorbell;
    queue->commands = commands;
    /* 64 descriptors are 1024 bytes, so each part has a quarter of a page. */
    queue->desc = base + rings;
    queue->avail = base + rings + 1024;
    queue->used = base + rings + 2048;
    queue->desc_bus = gpu->memory.bus + rings;
    queue->avail_bus = queue->desc_bus + 1024;
    queue->used_bus = queue->desc_bus + 2048;

    set_common(gpu, QUEUE_VECTOR, 2, gpu->vector);
    if (common(gpu, QUEUE_VECTOR, 2) != gpu->vector)
        return VGPU_FAILED;
    set_common64(gpu, QUEUE_DESC, queue->desc_bus);
    set_common64(gpu, QUEUE_DRIVER, queue->avail_bus);
    set_common64(gpu, QUEUE_DEVICE, queue->used_bus);
    set_common(gpu, QUEUE_ENABLE, 2, 1);
    return VGPU_OK;
}

static int negotiate(struct vgpu *gpu)
{
    uint32_t low, high;

    if (!set_status(gpu, ACKNOWLEDGE) || !set_status(gpu, ACKNOWLEDGE | DRIVER))
        return VGPU_FAILED;
    set_common(gpu, DEVICE_FEATURE_SELECT, 4, 0);
    low = common(gpu, DEVICE_FEATURE, 4) & FEATURE_EDID;
    set_common(gpu, DEVICE_FEATURE_SELECT, 4, 1);
    high = common(gpu, DEVICE_FEATURE, 4) & (FEATURE_VERSION_1 | FEATURE_ACCESS_PLATFORM);
    if (!(high & FEATURE_VERSION_1))
        return VGPU_UNSUPPORTED;
    if ((high & FEATURE_ACCESS_PLATFORM) && gpu->host.behind_iommu)
        return VGPU_UNSUPPORTED;
    set_common(gpu, DRIVER_FEATURE_SELECT, 4, 0);
    set_common(gpu, DRIVER_FEATURE, 4, low);
    set_common(gpu, DRIVER_FEATURE_SELECT, 4, 1);
    set_common(gpu, DRIVER_FEATURE, 4, high);
    if (!set_status(gpu, ACKNOWLEDGE | DRIVER | FEATURES_OK))
        return VGPU_UNSUPPORTED;
    gpu->has_edid = low != 0;
    return VGPU_OK;
}

static int restore(struct vgpu *gpu);

int virtio_gpu_start(struct vgpu *gpu)
{
    int result = virtio_gpu_stop(gpu);

    if (result != VGPU_OK)
        return result;
    gpu->failed = false;
    gpu->frame.active = false;
    memset(gpu->slots, 0, sizeof(gpu->slots));
    memset(gpu->pointer_slots, 0, sizeof(gpu->pointer_slots));
    memset(gpu->memory.address, 0, VGPU_MEMORY_SIZE);

    result = negotiate(gpu);
    if (result == VGPU_OK && common(gpu, NUM_QUEUES, 2) < 2)
        result = VGPU_UNSUPPORTED;
    if (result == VGPU_OK) {
        set_common(gpu, CONFIG_VECTOR, 2, gpu->vector);
        if (common(gpu, CONFIG_VECTOR, 2) != gpu->vector)
            result = VGPU_FAILED;
    }
    if (result == VGPU_OK)
        result = start_queue(gpu, &gpu->control, CONTROL_QUEUE, CONTROL_RINGS, CONTROL_COMMANDS,
                             MAX_QUEUE);
    if (result == VGPU_OK)
        result =
            start_queue(gpu, &gpu->pointer, CURSOR_QUEUE, CURSOR_RINGS, CURSOR_COMMANDS, MIN_QUEUE);
    if (result == VGPU_OK) {
        gpu->scanouts = gpu->host.read(gpu->host.context, VGPU_DEVICE, NUM_SCANOUTS, 4);
        if (gpu->scanouts < 1 || gpu->scanouts > MAX_SCANOUTS)
            result = VGPU_UNSUPPORTED;
    }
    if (result == VGPU_OK && !set_status(gpu, ACKNOWLEDGE | DRIVER | FEATURES_OK | DRIVER_OK))
        result = VGPU_FAILED;
    if (result == VGPU_OK) {
        gpu->running = true;
        result = restore(gpu);
    }
    if (result != VGPU_OK) {
        gpu->failed = true;
        if (is_gone(gpu))
            return VGPU_GONE;
        /* It keeps none of the memory. */
        (void)virtio_gpu_stop(gpu);
        gpu->failed = true;
    }
    return result;
}

/* --- Commands --- */

static struct vgpu_slot *slots_of(struct vgpu *gpu, struct vgpu_queue *queue)
{
    return queue == &gpu->control ? gpu->slots : gpu->pointer_slots;
}

static uint32_t free_slots(struct vgpu *gpu, struct vgpu_queue *queue)
{
    const struct vgpu_slot *slots = slots_of(gpu, queue);
    uint32_t count = 0;

    for (uint32_t i = 0; i < queue->slots; i++)
        count += !slots[i].busy;
    return count;
}

/* Where the answer goes when it does not fit beside the request. */
struct answer {
    uint32_t type;
    uint32_t size;
    uint32_t at; /* in the memory, 0: beside the request */
};

static const struct answer NO_DATA = {RESP_OK_NODATA, sizeof(struct header), 0};

/* Returns the slot, or -1 when none is free. The doorbell is for later. */
static int submit(struct vgpu *gpu, struct vgpu_queue *queue, union request *request,
                  uint32_t request_size, struct answer answer, uint64_t list, uint32_t list_size,
                  bool frame)
{
    struct vgpu_slot *slots = slots_of(gpu, queue);
    struct available *avail = queue->avail;
    struct descriptor *desc = queue->desc;
    uint32_t at, command, i;

    for (i = 0; i < queue->slots && slots[i].busy; i++)
        ;
    if (i == queue->slots)
        return -1;
    command = queue->commands + i * COMMAND_SIZE;
    if (answer.at == 0)
        answer.at = command + ANSWER_AT;

    request->header.flags = FLAG_FENCE;
    request->header.fence = ++gpu->fence;
    memcpy((uint8_t *)gpu->memory.address + command, request, request_size);
    memset((uint8_t *)gpu->memory.address + answer.at, 0, answer.size);

    slots[i].busy = true;
    slots[i].frame = frame;
    slots[i].expected = answer.type;
    slots[i].answer_at = answer.at;
    slots[i].answer_size = answer.size;
    slots[i].fence = gpu->fence;
    slots[i].deadline = waited(gpu) + COMMAND_LIMIT_US;

    at = i * PER_SLOT;
    desc[at] = (struct descriptor){gpu->memory.bus + command, request_size, DESC_NEXT,
                                   (uint16_t)(list_size ? at + 1 : at + 2)};
    if (list_size)
        desc[at + 1] = (struct descriptor){list, list_size, DESC_NEXT, (uint16_t)(at + 2)};
    desc[at + 2] = (struct descriptor){gpu->memory.bus + answer.at, answer.size, DESC_WRITE, 0};
    avail->ring[queue->next % queue->size] = (uint16_t)at;
    /* The device sees the command before it sees the index, and the index
     * before the doorbell. */
    gpu->host.barrier(gpu->host.context);
    queue->next++;
    *(volatile uint16_t *)&avail->index = queue->next;
    gpu->host.barrier(gpu->host.context);
    return (int)i;
}

static void ring(struct vgpu *gpu, struct vgpu_queue *queue)
{
    gpu->host.write(gpu->host.context, VGPU_NOTIFY, queue->doorbell, 2,
                    queue == &gpu->control ? CONTROL_QUEUE : CURSOR_QUEUE);
}

/* Is the answer in a slot one to this command? It is copied before it is read. */
static int check_answer(struct vgpu *gpu, const struct vgpu_queue *queue,
                        const struct vgpu_slot *slot, uint32_t length)
{
    struct header header;

    /* QEMU takes a pointer command and writes nothing. There is nothing to learn
     * from the answer either: a pointer that is refused stays as it was. */
    if (queue == &gpu->pointer && length == 0)
        return VGPU_OK;
    memcpy(&header, (const uint8_t *)gpu->memory.address + slot->answer_at, sizeof(header));
    if (length < sizeof(header) || length > slot->answer_size || !(header.flags & FLAG_FENCE) ||
        header.fence != slot->fence)
        return VGPU_FAILED;
    if (header.type == slot->expected)
        return length == slot->answer_size ? VGPU_OK : VGPU_FAILED;
    if (header.type >= RESP_ERR_FIRST && header.type <= RESP_ERR_LAST)
        return VGPU_REFUSED;
    return VGPU_FAILED;
}

/*
 * Takes the next answer off a queue. Returns the slot, -1 when there is none,
 * or -2 when the ring makes no sense.
 */
static int take(struct vgpu *gpu, struct vgpu_queue *queue, int *result)
{
    struct vgpu_slot *slots = slots_of(gpu, queue);
    struct used *used = queue->used;
    uint16_t index = *(volatile uint16_t *)&used->index;
    uint32_t id, length;

    if (index == queue->seen)
        return -1;
    if ((uint16_t)(index - queue->seen) > queue->slots)
        return -2;
    gpu->host.barrier(gpu->host.context);
    id = *(volatile uint32_t *)&used->ring[queue->seen % queue->size].id;
    length = *(volatile uint32_t *)&used->ring[queue->seen % queue->size].length;
    if (id % PER_SLOT != 0 || id / PER_SLOT >= queue->slots || !slots[id / PER_SLOT].busy)
        return -2;
    queue->seen++;
    id /= PER_SLOT;
    slots[id].busy = false;
    *result = check_answer(gpu, queue, &slots[id], length);
    return *result == VGPU_FAILED ? -2 : (int)id;
}

static void frame_part(struct vgpu *gpu, int result);

/* Takes everything there is; wanted is set when that slot is answered. */
static int drain(struct vgpu *gpu, int wanted, bool *answered, int *result)
{
    int slot, status = VGPU_OK;

    while ((slot = take(gpu, &gpu->control, &status)) >= 0) {
        if (slot == wanted && !gpu->slots[slot].frame) {
            *answered = true;
            *result = status;
        }
        else if (gpu->slots[slot].frame) {
            frame_part(gpu, status);
            if (gpu->failed)
                return fail(gpu);
        }
    }
    if (slot == -2)
        return fail(gpu);
    /* The pointer's answers carry nothing: a refusal leaves it as it was. */
    while ((slot = take(gpu, &gpu->pointer, &status)) >= 0)
        ;
    return slot == -2 ? fail(gpu) : VGPU_OK;
}

/* Sends one command and waits for its answer. */
static int command(struct vgpu *gpu, union request *request, uint32_t size, struct answer answer,
                   uint64_t list, uint32_t list_size)
{
    bool answered = false;
    int slot, error, result = state(gpu);

    if (result != VGPU_OK)
        return result;
    slot = submit(gpu, &gpu->control, request, size, answer, list, list_size, false);
    if (slot < 0)
        return VGPU_BUSY;
    ring(gpu, &gpu->control);
    for (;;) {
        error = drain(gpu, slot, &answered, &result);
        if (error != VGPU_OK)
            return error;
        if (answered)
            return result;
        if (waited(gpu) > gpu->slots[slot].deadline)
            return fail(gpu);
        gpu->host.pause(gpu->host.context);
    }
}

#define SIMPLE(gpu, request, part)                                                                 \
    command((gpu), &(request), (uint32_t)sizeof((request).part), NO_DATA, 0, 0)

/* --- The display --- */

static int send_cursor(struct vgpu *gpu, uint32_t type);

int virtio_gpu_read_display(struct vgpu *gpu)
{
    const struct answer info_answer = {RESP_OK_DISPLAY_INFO, sizeof(struct display_info),
                                       DISPLAY_ANSWER};
    const struct answer edid_answer = {RESP_OK_EDID, sizeof(struct edid_answer), EDID_ANSWER};
    union request request;
    struct display_info info;
    uint32_t scanout, size, sum = 0;
    int result;

    memset(&request, 0, sizeof(request));
    request.header.type = CMD_GET_DISPLAY_INFO;
    result = command(gpu, &request, sizeof(request.header), info_answer, 0, 0);
    if (result != VGPU_OK)
        return result;
    memcpy(&info, (uint8_t *)gpu->memory.address + DISPLAY_ANSWER, sizeof(info));
    for (scanout = 0; scanout < gpu->scanouts && !info.modes[scanout].enabled; scanout++)
        ;
    gpu->connected = scanout < gpu->scanouts;
    gpu->preferred_width = gpu->preferred_height = 0;
    gpu->edid_length = 0;
    if (!gpu->connected)
        return VGPU_OK;
    if (scanout != gpu->scanout) {
        /* Another output of the device: the first one lets go. */
        if (gpu->cursor != 0) {
            gpu->cursor = 0;
            (void)send_cursor(gpu, CMD_UPDATE_CURSOR);
        }
        result = gpu->shown != 0 ? virtio_gpu_blank(gpu) : VGPU_OK;
        if (result != VGPU_OK)
            return result;
    }
    gpu->scanout = scanout;
    /* A size that cannot be is no size; the display is there all the same. */
    if (info.modes[scanout].area.width <= VGPU_MAX_SIZE &&
        info.modes[scanout].area.height <= VGPU_MAX_SIZE) {
        gpu->preferred_width = info.modes[scanout].area.width;
        gpu->preferred_height = info.modes[scanout].area.height;
    }
    if (!gpu->has_edid)
        return VGPU_OK;

    memset(&request, 0, sizeof(request));
    request.header.type = CMD_GET_EDID;
    request.get_edid.scanout = scanout;
    result = command(gpu, &request, sizeof(request.get_edid), edid_answer, 0, 0);
    if (result == VGPU_REFUSED)
        return VGPU_OK;
    if (result != VGPU_OK)
        return result;
    memcpy(&size, (uint8_t *)gpu->memory.address + EDID_ANSWER + sizeof(struct header),
           sizeof(size));
    memcpy(gpu->edid, (uint8_t *)gpu->memory.address + EDID_ANSWER + sizeof(struct header) + 8,
           sizeof(gpu->edid));
    /* The first block has a sum of 0 and says how many follow it. */
    for (uint32_t i = 0; i < 128; i++)
        sum += gpu->edid[i];
    if (size >= 128 && size <= VGPU_EDID_MAX && size % 128 == 0 && (sum & 0xff) == 0 &&
        (gpu->edid[126] + 1u) * 128 <= size)
        gpu->edid_length = (gpu->edid[126] + 1u) * 128;
    return VGPU_OK;
}

/* --- Buffers --- */

static struct vgpu_buffer *find(struct vgpu *gpu, uint32_t id)
{
    for (uint32_t i = 0; id != 0 && i < VGPU_BUFFERS; i++) {
        if (gpu->buffers[i].id == id)
            return &gpu->buffers[i];
    }
    return NULL;
}

static int unref(struct vgpu *gpu, uint32_t id)
{
    union request request;

    memset(&request, 0, sizeof(request));
    request.header.type = CMD_RESOURCE_UNREF;
    request.unref.id = id;
    return SIMPLE(gpu, request, unref);
}

/* Makes a buffer known to the device, or nothing. */
static int announce(struct vgpu *gpu, const struct vgpu_buffer *buffer)
{
    union request request;
    int result;

    memset(&request, 0, sizeof(request));
    request.header.type = CMD_RESOURCE_CREATE_2D;
    request.create.id = buffer->id;
    request.create.format = buffer->cursor ? FORMAT_B8G8R8A8 : FORMAT_B8G8R8X8;
    request.create.width = buffer->width;
    request.create.height = buffer->height;
    result = SIMPLE(gpu, request, create);
    if (result != VGPU_OK)
        return result;
    memset(&request, 0, sizeof(request));
    request.header.type = CMD_RESOURCE_ATTACH_BACKING;
    request.attach.id = buffer->id;
    request.attach.count = buffer->count;
    result = command(gpu, &request, sizeof(request.attach), NO_DATA, buffer->entries,
                     buffer->count * (uint32_t)sizeof(struct vgpu_entry));
    if (result == VGPU_REFUSED) {
        /* A device that fails now may have the memory: only a reset takes it back. */
        const int undone = unref(gpu, buffer->id);

        if (undone != VGPU_OK && undone != VGPU_REFUSED)
            return undone;
    }
    return result;
}

static int create(struct vgpu *gpu, struct vgpu_buffer want, uint32_t *id)
{
    struct vgpu_buffer *buffer;
    int result = state(gpu);
    uint32_t i;

    if (result != VGPU_OK)
        return result;
    if (want.width == 0 || want.height == 0 || want.width > VGPU_MAX_SIZE ||
        want.height > VGPU_MAX_SIZE || want.count == 0 || want.count > VGPU_MAX_ENTRIES)
        return VGPU_INVALID;
    for (i = 0; i < VGPU_BUFFERS && gpu->buffers[i].id != 0; i++)
        ;
    if (i == VGPU_BUFFERS)
        return VGPU_BUSY;
    buffer = &gpu->buffers[i];
    /* 0 means no buffer, and an identifier in use is skipped. */
    while (gpu->next_id == 0 || find(gpu, gpu->next_id) != NULL)
        gpu->next_id++;
    want.id = gpu->next_id++;
    result = announce(gpu, &want);
    if (result != VGPU_OK)
        return result;
    *buffer = want;
    *id = want.id;
    return VGPU_OK;
}

int virtio_gpu_create(struct vgpu *gpu, uint32_t width, uint32_t height, uint64_t entries,
                      uint32_t count, uint32_t *id)
{
    return create(gpu, (struct vgpu_buffer){0, width, height, entries, count, false, true}, id);
}

int virtio_gpu_create_cursor(struct vgpu *gpu, uint64_t entries, uint32_t count, uint32_t *id)
{
    return create(
        gpu,
        (struct vgpu_buffer){0, VGPU_CURSOR_SIZE, VGPU_CURSOR_SIZE, entries, count, true, true},
        id);
}

int virtio_gpu_destroy(struct vgpu *gpu, uint32_t id)
{
    struct vgpu_buffer *buffer = find(gpu, id);
    int blanked = VGPU_OK, result;

    if (!buffer)
        return VGPU_INVALID;
    if (gpu->frame.active && (gpu->frame.id == id || gpu->shown == id || gpu->unsure))
        return VGPU_BUSY;
    if (gpu->shown == id || gpu->unsure) {
        blanked = virtio_gpu_blank(gpu);
        gpu->shown = 0;
    }
    if (gpu->cursor == id)
        (void)virtio_gpu_set_cursor(gpu, 0, 0, 0);
    /* Whatever happens it is not made again, so a reset ends the device's use. */
    buffer->id = 0;
    result = state(gpu);
    if (result == VGPU_OK)
        result = unref(gpu, id);
    return result == VGPU_OK ? blanked : result;
}

/* --- Showing --- */

static union request transfer_request(const struct vgpu_buffer *buffer, struct vgpu_rect area)
{
    union request request;

    memset(&request, 0, sizeof(request));
    request.header.type = CMD_TRANSFER_TO_HOST_2D;
    request.transfer.area = (struct rect_wire){area.x, area.y, area.width, area.height};
    request.transfer.offset = ((uint64_t)area.y * buffer->width + area.x) * 4;
    request.transfer.id = buffer->id;
    return request;
}

static union request scanout_request(const struct vgpu *gpu, const struct vgpu_buffer *buffer)
{
    union request request;

    memset(&request, 0, sizeof(request));
    request.header.type = CMD_SET_SCANOUT;
    request.scanout.scanout = gpu->scanout;
    if (buffer) {
        request.scanout.area = (struct rect_wire){0, 0, buffer->width, buffer->height};
        request.scanout.id = buffer->id;
    }
    return request;
}

static union request flush_request(const struct vgpu_buffer *buffer, struct vgpu_rect area)
{
    union request request;

    memset(&request, 0, sizeof(request));
    request.header.type = CMD_RESOURCE_FLUSH;
    request.flush.area = (struct rect_wire){area.x, area.y, area.width, area.height};
    request.flush.id = buffer->id;
    return request;
}

int virtio_gpu_show(struct vgpu *gpu, uint32_t id)
{
    struct vgpu_buffer *buffer = find(gpu, id);
    union request request;
    struct vgpu_rect all;
    int result;

    if (!buffer || buffer->cursor)
        return VGPU_INVALID;
    if (gpu->frame.active)
        return VGPU_BUSY;
    all = (struct vgpu_rect){0, 0, buffer->width, buffer->height};
    buffer->partial = true;
    request = transfer_request(buffer, all);
    result = SIMPLE(gpu, request, transfer);
    if (result != VGPU_OK)
        return result;
    buffer->partial = false;
    request = scanout_request(gpu, buffer);
    result = SIMPLE(gpu, request, scanout);
    if (result != VGPU_OK)
        return result;
    gpu->shown = id;
    gpu->unsure = false;
    request = flush_request(buffer, all);
    return SIMPLE(gpu, request, flush);
}

int virtio_gpu_blank(struct vgpu *gpu)
{
    union request request = scanout_request(gpu, NULL);
    int result;

    if (gpu->frame.active)
        return VGPU_BUSY;
    result = SIMPLE(gpu, request, scanout);
    if (result != VGPU_REFUSED) {
        gpu->shown = 0;
        gpu->unsure = false;
    }
    return result;
}

int virtio_gpu_present(struct vgpu *gpu, uint32_t id, const struct vgpu_rect *rects, uint32_t count,
                       uint64_t cookie)
{
    struct vgpu_buffer *buffer = find(gpu, id);
    struct vgpu_rect all;
    uint32_t left = UINT32_MAX, top = UINT32_MAX, right = 0, bottom = 0;
    int result = state(gpu);

    if (result != VGPU_OK)
        return result;
    if (!buffer || buffer->cursor || count > VGPU_MAX_RECTS)
        return VGPU_INVALID;
    for (uint32_t i = 0; i < count; i++) {
        const struct vgpu_rect *r = &rects[i];

        if (r->width == 0 || r->height == 0 || r->x >= buffer->width || r->y >= buffer->height ||
            r->width > buffer->width - r->x || r->height > buffer->height - r->y)
            return VGPU_INVALID;
        left = r->x < left ? r->x : left;
        top = r->y < top ? r->y : top;
        right = r->x + r->width > right ? r->x + r->width : right;
        bottom = r->y + r->height > bottom ? r->y + r->height : bottom;
    }
    if (buffer->partial) {
        all = (struct vgpu_rect){0, 0, buffer->width, buffer->height};
        rects = &all;
        count = 1;
    }
    else if (count > gpu->control.slots) {
        /* The rest of the buffer is what the device has already. */
        all = (struct vgpu_rect){left, top, right - left, bottom - top};
        rects = &all;
        count = 1;
    }
    /* What shows the frame takes two, once these are answered. */
    if (gpu->frame.active || free_slots(gpu, &gpu->control) < (count > 2 ? count : 2))
        return VGPU_BUSY;
    /* Another buffer than the one shown is new to the screen in all of it. */
    if (gpu->shown != id || gpu->unsure || count == 0 || buffer->partial) {
        left = top = 0;
        right = buffer->width;
        bottom = buffer->height;
    }
    /* Until the device has said that it has it. */
    if (count != 0)
        buffer->partial = true;
    gpu->frame.active = true;
    gpu->frame.flushing = false;
    gpu->frame.refused = false;
    gpu->frame.id = id;
    gpu->frame.cookie = cookie;
    gpu->frame.area = (struct vgpu_rect){left, top, right - left, bottom - top};
    gpu->frame.parts = count;
    for (uint32_t i = 0; i < count; i++) {
        union request request = transfer_request(buffer, rects[i]);

        (void)submit(gpu, &gpu->control, &request, sizeof(request.transfer), NO_DATA, 0, 0, true);
    }
    if (count != 0) {
        ring(gpu, &gpu->control);
        return VGPU_OK;
    }
    /* Nothing changed in it: it only has to be shown. */
    gpu->frame.parts = 1;
    frame_part(gpu, VGPU_OK);
    return gpu->failed ? fail(gpu) : VGPU_OK;
}

/*
 * A command of the frame is answered. Once the device has all pixels the buffer
 * is shown; once that is answered too, poll() reports the frame.
 */
static void frame_part(struct vgpu *gpu, int result)
{
    struct vgpu_buffer *buffer = find(gpu, gpu->frame.id);
    union request request;

    if (!gpu->frame.active || gpu->frame.parts == 0) {
        gpu->failed = true;
        return;
    }
    if (result != VGPU_OK)
        gpu->frame.refused = true;
    if (--gpu->frame.parts != 0 || gpu->frame.flushing || gpu->frame.refused || !buffer)
        return;
    gpu->frame.flushing = true;
    buffer->partial = false;
    if (gpu->shown != gpu->frame.id || gpu->unsure) {
        request = scanout_request(gpu, buffer);
        if (submit(gpu, &gpu->control, &request, sizeof(request.scanout), NO_DATA, 0, 0, true) < 0)
            gpu->frame.refused = true;
        else
            gpu->frame.parts++;
    }
    request = flush_request(buffer, gpu->frame.area);
    if (submit(gpu, &gpu->control, &request, sizeof(request.flush), NO_DATA, 0, 0, true) < 0)
        gpu->frame.refused = true;
    else
        gpu->frame.parts++;
    if (gpu->frame.parts != 0)
        ring(gpu, &gpu->control);
}

int virtio_gpu_poll(struct vgpu *gpu, struct vgpu_events *events)
{
    uint64_t now;
    uint32_t bits;
    bool answered = false;
    int result = state(gpu), ignored = 0;

    memset(events, 0, sizeof(*events));
    if (result != VGPU_OK)
        return result;
    result = drain(gpu, -1, &answered, &ignored);
    if (result != VGPU_OK)
        return result;
    now = waited(gpu);
    for (uint32_t i = 0; i < gpu->control.slots; i++) {
        if (gpu->slots[i].busy && now > gpu->slots[i].deadline)
            return fail(gpu);
    }
    for (uint32_t i = 0; i < gpu->pointer.slots; i++) {
        if (gpu->pointer_slots[i].busy && now > gpu->pointer_slots[i].deadline)
            return fail(gpu);
    }
    if (is_gone(gpu))
        return VGPU_GONE;
    if (common(gpu, DEVICE_STATUS, 1) & NEEDS_RESET)
        return fail(gpu);
    bits = gpu->host.read(gpu->host.context, VGPU_DEVICE, EVENTS_READ, 4);
    if (bits & EVENT_DISPLAY) {
        gpu->host.write(gpu->host.context, VGPU_DEVICE, EVENTS_CLEAR, 4, EVENT_DISPLAY);
        events->display = true;
    }
    if (gpu->frame.active && gpu->frame.parts == 0) {
        gpu->frame.active = false;
        events->frame = true;
        events->cookie = gpu->frame.cookie;
        events->frame_error = gpu->frame.refused ? VGPU_REFUSED : VGPU_OK;
        if (!gpu->frame.refused) {
            gpu->shown = gpu->frame.id;
            gpu->unsure = false;
        }
        else if (gpu->frame.flushing) {
            gpu->unsure = true;
        }
    }
    return VGPU_OK;
}

int virtio_gpu_finish(struct vgpu *gpu, struct vgpu_events *events)
{
    struct vgpu_events now;
    int result;

    memset(events, 0, sizeof(*events));
    while (gpu->frame.active) {
        result = virtio_gpu_poll(gpu, &now);
        now.display = now.display || events->display;
        *events = now;
        if (result != VGPU_OK)
            return result;
        if (gpu->frame.active)
            gpu->host.pause(gpu->host.context);
    }
    return VGPU_OK;
}

/* --- The pointer (5.7.6.10) --- */

static int send_cursor(struct vgpu *gpu, uint32_t type)
{
    union request request;
    int result = state(gpu);

    if (result != VGPU_OK)
        return result;
    memset(&request, 0, sizeof(request));
    request.header.type = type;
    request.cursor.scanout = gpu->scanout;
    request.cursor.x = gpu->cursor_x;
    request.cursor.y = gpu->cursor_y;
    request.cursor.id = gpu->cursor;
    request.cursor.hot_x = gpu->hot_x;
    request.cursor.hot_y = gpu->hot_y;
    if (submit(gpu, &gpu->pointer, &request, sizeof(request.cursor), NO_DATA, 0, 0, false) < 0)
        return VGPU_BUSY;
    ring(gpu, &gpu->pointer);
    return VGPU_OK;
}

int virtio_gpu_set_cursor(struct vgpu *gpu, uint32_t id, uint32_t hot_x, uint32_t hot_y)
{
    const struct vgpu_buffer *buffer = find(gpu, id);

    if (id != 0) {
        union request request;
        int result;

        if (!buffer || !buffer->cursor || hot_x >= VGPU_CURSOR_SIZE || hot_y >= VGPU_CURSOR_SIZE)
            return VGPU_INVALID;
        request =
            transfer_request(buffer, (struct vgpu_rect){0, 0, VGPU_CURSOR_SIZE, VGPU_CURSOR_SIZE});
        result = SIMPLE(gpu, request, transfer);
        if (result != VGPU_OK)
            return result;
    }
    gpu->cursor = id;
    gpu->hot_x = hot_x;
    gpu->hot_y = hot_y;
    return send_cursor(gpu, CMD_UPDATE_CURSOR);
}

int virtio_gpu_move_cursor(struct vgpu *gpu, uint32_t x, uint32_t y)
{
    gpu->cursor_x = x;
    gpu->cursor_y = y;
    return send_cursor(gpu, CMD_MOVE_CURSOR);
}

/* --- After a reset --- */

static int restore(struct vgpu *gpu)
{
    uint32_t shown = gpu->shown, cursor = gpu->cursor;
    int result = VGPU_OK;

    gpu->shown = 0;
    gpu->unsure = false;
    gpu->cursor = 0;
    for (uint32_t i = 0; i < VGPU_BUFFERS && result == VGPU_OK; i++) {
        gpu->buffers[i].partial = true;
        if (gpu->buffers[i].id != 0)
            result = announce(gpu, &gpu->buffers[i]);
    }
    if (result == VGPU_OK && shown != 0)
        result = virtio_gpu_show(gpu, shown);
    if (result == VGPU_OK && cursor != 0)
        result = virtio_gpu_set_cursor(gpu, cursor, gpu->hot_x, gpu->hot_y);
    /* What is shown is asked for again if the device comes back another time. */
    if (result != VGPU_OK) {
        gpu->shown = shown;
        gpu->cursor = cursor;
    }
    return result;
}
