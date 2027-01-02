/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef VIRTIO_GPU_H
#define VIRTIO_GPU_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * The virtio-gpu side of the driver, from the OASIS Virtual I/O Device
 * specification 1.2: finding the registers (4.1.4), starting (3.1.1), split
 * queues (2.7) and the 2D commands (5.7.6). It knows nothing of IOKit, so
 * Tests/host/virtio_gpu runs it against a hostile model of the device.
 *
 * Nothing the device says is trusted. An answer that cannot be right marks the
 * device as failed (VGPU_FAILED); from then on nothing is sent, and what is in
 * flight stays the device's until virtio_gpu_start() has reset it.
 *
 * The caller makes sure that one thread at a time is in here.
 */

#ifdef __cplusplus
extern "C" {
#endif

enum {
    VGPU_OK = 0,
    VGPU_BUSY,        /* a frame is in flight, or no command is free */
    VGPU_INVALID,     /* the caller asked for what cannot be */
    VGPU_REFUSED,     /* the device answered with an error */
    VGPU_FAILED,      /* the device broke the rules or is silent: start again */
    VGPU_GONE,        /* the device is not there any more */
    VGPU_UNSUPPORTED, /* a device this driver does not speak to */
};

/* Finding the registers: the vendor capabilities of PCI configuration space. */
enum { VGPU_COMMON, VGPU_NOTIFY, VGPU_DEVICE, VGPU_REGIONS };

struct vgpu_region {
    uint8_t bar;
    uint32_t offset;
    uint32_t length;
};

struct vgpu_layout {
    struct vgpu_region region[VGPU_REGIONS];
    uint32_t notify_multiplier;
};

/* read returns 32 bits of configuration space at a multiple of four. */
int virtio_gpu_layout(uint32_t (*read)(void *context, uint32_t offset), void *context,
                      struct vgpu_layout *out);

struct vgpu_host {
    void *context;
    /* Little-endian registers of size 1, 2 or 4, inside the region. */
    uint32_t (*read)(void *context, int region, uint32_t offset, uint32_t size);
    void (*write)(void *context, int region, uint32_t offset, uint32_t size, uint32_t value);
    /* Never goes back. It may jump ahead when the whole machine stood still. */
    uint64_t (*microseconds)(void *context);
    void (*pause)(void *context);   /* a short wait, while polling */
    void (*barrier)(void *context); /* memory both sides see is in order */
    /*
     * An IOMMU is active and the addresses the core gets are not translated by it.
     * A device that keeps to one (VIRTIO_F_ACCESS_PLATFORM) is not supported then.
     */
    bool behind_iommu;
};

/* Memory for the queues and commands, zeroed, contiguous and of a page. */
#define VGPU_MEMORY_SIZE 32768u
#define VGPU_NO_VECTOR 0xffffu
#define VGPU_EDID_MAX 1024u
#define VGPU_MAX_SIZE 16384u /* pixels, in either direction */
#define VGPU_MAX_RECTS 16u
#define VGPU_MAX_ENTRIES 16384u
#define VGPU_BUFFERS 8u /* buffers that can exist at once */
#define VGPU_CURSOR_SIZE 64u

struct vgpu_memory {
    void *address;
    uint64_t bus;
};

struct vgpu_rect {
    uint32_t x, y, width, height;
};

/* A piece of a buffer's memory, as the device reads it. */
struct vgpu_entry {
    uint64_t bus;
    uint32_t length;
    uint32_t zero;
};

/* What the driver told the device, and tells it again after a reset. */
struct vgpu_buffer {
    uint32_t id; /* 0: free */
    uint32_t width, height;
    uint64_t entries; /* bus address of count vgpu_entry */
    uint32_t count;
    bool cursor;
    bool partial; /* the device may not have all of its pixels */
};

struct vgpu_queue {
    uint16_t size;
    uint16_t slots;
    uint16_t next;
    uint16_t seen;
    uint32_t doorbell;
    uint32_t commands; /* offset of the first command in the memory */
    void *desc, *avail, *used;
    uint64_t desc_bus, avail_bus, used_bus;
};

struct vgpu_slot {
    bool busy;
    bool frame; /* a part of the frame, not waited for */
    uint32_t expected;
    uint32_t answer_at; /* in the memory; the device can overwrite the descriptor */
    uint32_t answer_size;
    uint64_t fence;
    uint64_t deadline; /* in waited time */
};

#define VGPU_SLOTS 21u
#define VGPU_CURSOR_SLOTS 5u

struct vgpu {
    struct vgpu_host host;
    struct vgpu_memory memory;
    uint32_t notify_multiplier;
    uint32_t notify_length;
    uint16_t vector;
    bool running, failed, gone, has_edid;
    uint64_t clock;  /* when the time was last asked for, */
    uint64_t waited; /* and the sum of the steps between, each with a limit */
    uint32_t scanouts;
    uint32_t scanout;
    struct vgpu_queue control, pointer;
    struct vgpu_slot slots[VGPU_SLOTS];
    struct vgpu_slot pointer_slots[VGPU_CURSOR_SLOTS];
    uint64_t fence;
    uint32_t next_id;
    struct vgpu_buffer buffers[VGPU_BUFFERS];

    /* The display, as the device last described it. */
    bool connected;
    uint32_t preferred_width, preferred_height;
    uint32_t edid_length;
    uint8_t edid[VGPU_EDID_MAX];

    /* What is shown, and the frame on its way to be. */
    uint32_t shown; /* a buffer's identifier, 0: nothing */
    bool unsure;    /* a frame was refused half way: it may be another one */
    struct {
        bool active, flushing, refused;
        uint32_t parts;
        uint32_t id;
        uint64_t cookie;
        struct vgpu_rect area;
    } frame;
    uint32_t cursor;
    uint32_t cursor_x, cursor_y, hot_x, hot_y;
};

struct vgpu_events {
    bool display;    /* the display changed: read it again */
    bool frame;      /* the frame below is finished */
    int frame_error; /* VGPU_OK when it is on the screen */
    uint64_t cookie;
};

void virtio_gpu_init(struct vgpu *gpu, const struct vgpu_host *host, struct vgpu_memory memory,
                     const struct vgpu_layout *layout, uint16_t vector);

/*
 * Resets the device and starts it, the first time or again. Buffers made before
 * exist again afterwards, and the one shown is shown. A frame in flight is lost.
 */
int virtio_gpu_start(struct vgpu *gpu);

/* Silences the device: when this returns it reads no memory any more. */
int virtio_gpu_stop(struct vgpu *gpu);

/*
 * Asks which display is there, its preferred size and its EDID. When it is on
 * another output of the device, scanout changes: the old one shows nothing any
 * more, and what is shown and the pointer are the caller's to send again.
 */
int virtio_gpu_read_display(struct vgpu *gpu);

/*
 * A buffer of 32-bit pixels, blue in the lowest byte, rows without gaps. The
 * entries and what they name stay in place until the buffer is destroyed.
 */
int virtio_gpu_create(struct vgpu *gpu, uint32_t width, uint32_t height, uint64_t entries,
                      uint32_t count, uint32_t *id);
/* A pointer image: the same with alpha, VGPU_CURSOR_SIZE in both directions. */
int virtio_gpu_create_cursor(struct vgpu *gpu, uint64_t entries, uint32_t count, uint32_t *id);
/*
 * The buffer is gone after this, except when a frame of it is in flight or it is
 * on the screen while one is (VGPU_BUSY). After another error the device may still
 * read the memory, until a reset.
 */
int virtio_gpu_destroy(struct vgpu *gpu, uint32_t id);

/* Sends all of a buffer, shows it and waits until it is there. */
int virtio_gpu_show(struct vgpu *gpu, uint32_t id);
/* Shows nothing. */
int virtio_gpu_blank(struct vgpu *gpu);

/*
 * Begins to send the rectangles of a buffer and then to show it. The device
 * shows it only after it said that it has all of the pixels. One frame at a time.
 * The whole buffer is sent when the device does not have all of it: the first
 * time, after a reset, and after a frame of it that was refused. When the queue is
 * too short for the rectangles, one around them all is sent.
 */
int virtio_gpu_present(struct vgpu *gpu, uint32_t id, const struct vgpu_rect *rects, uint32_t count,
                       uint64_t cookie);

/*
 * What happened since the last call: after an interrupt, and at times without.
 * When it fails no frame is finished: a reset shows the picture of before.
 */
int virtio_gpu_poll(struct vgpu *gpu, struct vgpu_events *events);

/*
 * Waits until no frame is on its way, and says what happened meanwhile, as poll
 * does. A failure is reported too; each command has a limit, so this ends.
 */
int virtio_gpu_finish(struct vgpu *gpu, struct vgpu_events *events);

/* The pointer. Sending its image again after the memory changed is the caller's. */
int virtio_gpu_set_cursor(struct vgpu *gpu, uint32_t id, uint32_t hot_x, uint32_t hot_y);
int virtio_gpu_move_cursor(struct vgpu *gpu, uint32_t x, uint32_t y);

#ifdef __cplusplus
}
#endif

#endif
