/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef MODEL_H
#define MODEL_H

#include "virtio_gpu.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * A virtio-gpu device on the host, written from the same specification and
 * from the device's side of it. It works on commands only while the driver
 * waits or the test lets it, it checks every address the driver gives it, and
 * it can break each rule the driver relies on.
 */

enum {
    MODEL_BUS = 0x40000000, /* what the device adds to an offset in its memory */
    MODEL_RESOURCES = 16,
};
#ifndef MODEL_MEMORY
#define MODEL_MEMORY (1 << 20)
#define MODEL_SCREEN (64 * 64) /* the largest picture */
#endif

/* Lies, one at a time. */
enum lie {
    HONEST,
    SILENT,           /* takes commands and answers none */
    USED_INDEX_JUMPS, /* more answers than there are commands */
    USED_ID_WILD,     /* an answer for descriptor 60000 */
    USED_ID_MIDDLE,   /* an answer for the middle of a command */
    USED_ID_IDLE,     /* an answer for a command nobody sent */
    LENGTH_SHORT,
    LENGTH_LONG,
    LENGTH_HEADER, /* a header, and nothing of what was asked for */
    WRONG_TYPE,    /* an answer of another kind */
    WRONG_FENCE,
    NO_FENCE,
    ERROR_CODE_WILD, /* an error the specification does not have */
    TAKEN_OUT,       /* all reads are ones */
    NEEDS_RESET_NOW,
    LIES
};

struct model_resource {
    uint32_t id, width, height;
    uint32_t count;
    struct vgpu_entry entries[8];
    uint32_t *pixels;
};

struct model {
    /* What the test chooses. */
    uint64_t features;
    uint32_t queue_size[2];
    uint32_t queues;
    uint32_t notify_off[2];
    uint32_t scanouts;
    uint32_t enabled; /* a bit for each scanout */
    uint32_t width, height;
    uint32_t edid_size;
    uint8_t edid[1024];
    bool no_vectors, stuck_reset, refuse_features, refuse_ok;
    enum lie lie;
    int lie_after;        /* honest commands before the lie */
    int refuse_after;     /* the command after so many is refused, -1: none */
    bool pointer_answers; /* writes an answer to a pointer command; QEMU only takes it */
    bool shuffle;         /* works on commands in any order */
    bool paused;          /* works on nothing until it is let */
    bool restless;        /* its display changes again as soon as it is asked */
    uint32_t lazy;        /* works once in so many of the driver's waits */
    uint32_t slow_reset;  /* a reset takes so many of them, 0: none */
    uint32_t stop_at;     /* the machine stands still in this one, 0: never */
    uint64_t stop_time;   /* and for so long */
    uint32_t seed;

    /* Its state. */
    uint8_t *memory;
    uint64_t now;
    uint32_t feature_select, driver_select, queue_select, status, events;
    uint64_t accepted;
    uint16_t config_vector;
    struct {
        uint32_t size, enable, vector;
        uint64_t desc, avail, used;
        uint16_t seen, done;
        uint16_t waiting[64];
        uint32_t count;
        bool rung;
    } queue[2];
    struct model_resource resources[MODEL_RESOURCES];
    uint32_t shown; /* a resource */
    uint32_t shown_scanout;
    uint32_t cursor, cursor_scanout, cursor_x, cursor_y;
    uint32_t screen[MODEL_SCREEN]; /* what a person sees */
    uint32_t screen_width, screen_height;
    uint32_t commands, resets, flushes, waits;
    uint32_t pauses, resetting;
    const char *broken;                 /* a rule the driver broke */
    void (*watch)(struct model *model); /* after every command */
    void *watcher;
};

void model_init(struct model *model);
void model_free(struct model *model);
struct vgpu_host model_host(struct model *model);
struct vgpu_layout model_layout(void);
struct vgpu_memory model_memory(struct model *model, uint32_t offset);
void model_work(struct model *model, uint32_t commands);
struct model_resource *model_resource(struct model *model, uint32_t id);

#ifdef __cplusplus
}
#endif

#endif
