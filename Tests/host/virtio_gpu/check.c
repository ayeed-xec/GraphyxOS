/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "model.h"

static int checks, failed;

#define CHECK(condition, ...)                                                                      \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(condition)) {                                                                        \
            failed++;                                                                              \
            printf("FAIL %s:%d: %s: ", __func__, __LINE__, #condition);                            \
            printf(__VA_ARGS__);                                                                   \
            printf("\n");                                                                          \
        }                                                                                          \
    } while (0)

enum { W = 32, H = 16, LIST = 0x10000, PIXELS = 0x20000, STEP = 0x4000 };

struct machine {
    struct model model;
    struct vgpu gpu;
    uint32_t id[3];
};

static uint32_t *pixels(struct machine *m, int buffer)
{
    return (uint32_t *)(void *)(m->model.memory + PIXELS + buffer * STEP);
}

/* A buffer in two pieces, the second one before the first. */
static uint64_t list(struct machine *m, int buffer, uint32_t bytes)
{
    struct vgpu_entry *entries =
        (struct vgpu_entry *)(void *)(m->model.memory + LIST + buffer * 256);
    uint64_t bus = (uint64_t)MODEL_BUS + PIXELS + (uint64_t)buffer * STEP;

    entries[0] = (struct vgpu_entry){bus, bytes / 2, 0};
    entries[1] = (struct vgpu_entry){bus + bytes / 2, bytes - bytes / 2, 0};
    return (uint64_t)MODEL_BUS + LIST + (uint64_t)buffer * 256;
}

static void fill(struct machine *m, int buffer, uint32_t color)
{
    for (int i = 0; i < W * H; i++)
        pixels(m, buffer)[i] = color + (uint32_t)i;
}

static void prepare(struct machine *m)
{
    struct vgpu_host host;
    struct vgpu_layout layout = model_layout();

    memset(m, 0, sizeof(*m));
    model_init(&m->model);
    host = model_host(&m->model);
    virtio_gpu_init(&m->gpu, &host, model_memory(&m->model, 0), &layout, 0);
}

/* A started device with three buffers, the first of them shown. */
static int begin(struct machine *m)
{
    int result = virtio_gpu_start(&m->gpu);

    for (int i = 0; i < 3 && result == VGPU_OK; i++) {
        fill(m, i, 0x100000u * (uint32_t)(i + 1));
        result = virtio_gpu_create(&m->gpu, W, H, list(m, i, W * H * 4), 2, &m->id[i]);
    }
    return result == VGPU_OK ? virtio_gpu_show(&m->gpu, m->id[0]) : result;
}

static bool screen_is(struct machine *m, int buffer)
{
    return m->model.screen_width == W && m->model.screen_height == H &&
           memcmp(m->model.screen, pixels(m, buffer), W * H * 4) == 0;
}

static void finish(struct machine *m, const char *what)
{
    CHECK(!m->model.broken, "%s: the driver broke a rule: %s", what, m->model.broken);
    model_free(&m->model);
}

/* Lets the device work until the frame is finished. */
static int complete(struct machine *m, struct vgpu_events *events)
{
    int result = VGPU_OK;

    for (int i = 0; i < 5000; i++) {
        result = virtio_gpu_poll(&m->gpu, events);
        if (result != VGPU_OK || events->frame)
            return result;
        m->model.now += 1000;
        model_work(&m->model, 1);
    }
    return -1;
}

/* --- Finding the registers --- */

static uint8_t config[256];

static uint32_t config_read(void *context, uint32_t offset)
{
    uint32_t value = 0;

    (void)context;
    if (offset % 4 == 0 && offset <= 252)
        memcpy(&value, config + offset, 4);
    else
        CHECK(false, "reads configuration space at %u", offset);
    return value;
}

static void capability(uint8_t at, uint8_t next, uint8_t length, uint8_t type, uint8_t bar,
                       uint32_t offset, uint32_t size)
{
    const uint8_t head[8] = {9, next, length, type, bar, 0, 0, 0};
    const uint32_t multiplier = 4;

    memcpy(config + at, head, 8);
    memcpy(config + at + 8, &offset, 4);
    memcpy(config + at + 12, &size, 4);
    if (type == 2)
        memcpy(config + at + 16, &multiplier, 4);
}

static void check_layout(void)
{
    struct vgpu_layout layout;

    memset(config, 0, sizeof(config));
    CHECK(virtio_gpu_layout(config_read, NULL, &layout) == VGPU_UNSUPPORTED, "no list");
    config[6] = 0x10;
    CHECK(virtio_gpu_layout(config_read, NULL, &layout) == VGPU_UNSUPPORTED, "an empty list");
    config[0x34] = 0x40;
    capability(0x40, 0x50, 16, 1, 7, 0, 4096); /* a reserved BAR: not this one */
    capability(0x50, 0x60, 16, 1, 4, 0, 4096);
    capability(0x60, 0x74, 20, 2, 4, 0x3000, 0x1000);
    capability(0x74, 0x84, 16, 4, 4, 0x2000, 0x1000);
    capability(0x84, 0x94, 16, 1, 2, 0, 4096); /* a second one: ignored */
    capability(0x94, 0, 16, 200, 4, 0, 4096);  /* a type from the future */
    CHECK(virtio_gpu_layout(config_read, NULL, &layout) == VGPU_OK, "a good list");
    CHECK(layout.region[VGPU_COMMON].bar == 4 && layout.region[VGPU_COMMON].offset == 0,
          "the first usable common structure");
    CHECK(layout.region[VGPU_NOTIFY].offset == 0x3000 && layout.notify_multiplier == 4,
          "doorbells");
    CHECK(layout.region[VGPU_DEVICE].offset == 0x2000, "the gpu's own");
    capability(0x50, 0x60, 16, 1, 4, 0xfffff000, 4096);
    CHECK(virtio_gpu_layout(config_read, NULL, &layout) == VGPU_OK &&
              layout.region[VGPU_COMMON].bar == 2,
          "a structure that wraps is passed over");
    capability(0x84, 0x94, 16, 1, 2, 0, 8);
    CHECK(virtio_gpu_layout(config_read, NULL, &layout) == VGPU_UNSUPPORTED, "too short");
    capability(0x50, 0x60, 16, 1, 4, 0, 4096);
    capability(0x94, 0x94, 16, 200, 4, 0, 0);
    CHECK(virtio_gpu_layout(config_read, NULL, &layout) == VGPU_OK, "a loop ends");
    config[0x34] = 0xfc;
    memcpy(config + 0xfc, "\x09\xfc\x10\x01", 4);
    CHECK(virtio_gpu_layout(config_read, NULL, &layout) == VGPU_UNSUPPORTED, "past the end");
    srand(7);
    for (int i = 0; i < 100000; i++) {
        for (int j = 0; j < 256; j++)
            config[j] = (uint8_t)rand();
        config[6] |= 0x10;
        if (virtio_gpu_layout(config_read, NULL, &layout) == VGPU_OK &&
            (layout.region[VGPU_COMMON].bar > 5 || layout.region[VGPU_COMMON].length < 56))
            CHECK(false, "accepts nonsense");
    }
}

/* --- Starting --- */

static void check_start(void)
{
    static const struct {
        const char *what;
        int result;
    } cases[] = {
        {"a good device", VGPU_OK},
        {"no version 1", VGPU_UNSUPPORTED},
        {"features refused", VGPU_UNSUPPORTED},
        {"one queue", VGPU_UNSUPPORTED},
        {"a queue that is too small", VGPU_UNSUPPORTED},
        {"a queue that is no power of two", VGPU_UNSUPPORTED},
        {"a doorbell outside of its registers", VGPU_UNSUPPORTED},
        {"no scanout", VGPU_UNSUPPORTED},
        {"17 scanouts", VGPU_UNSUPPORTED},
        {"no vectors", VGPU_FAILED},
        {"a reset that never ends", VGPU_FAILED},
        {"ready refused", VGPU_FAILED},
        {"no device", VGPU_GONE},
        {"a queue of 32768", VGPU_OK},
    };

    for (int i = 0; i < (int)(sizeof(cases) / sizeof(cases[0])); i++) {
        struct machine m;
        int result;

        prepare(&m);
        switch (i) {
        case 1:
            m.model.features = 3;
            break;
        case 2:
            m.model.refuse_features = true;
            break;
        case 3:
            m.model.queues = 1;
            break;
        case 4:
            m.model.queue_size[1] = 8;
            break;
        case 5:
            m.model.queue_size[0] = 100;
            break;
        case 6:
            m.model.notify_off[1] = 1024;
            break;
        case 7:
            m.model.scanouts = 0;
            break;
        case 8:
            m.model.scanouts = 17;
            break;
        case 9:
            m.model.no_vectors = true;
            break;
        case 10:
            m.model.stuck_reset = true;
            m.model.status = 15;
            break;
        case 11:
            m.model.refuse_ok = true;
            break;
        case 12:
            m.model.lie = TAKEN_OUT;
            break;
        case 13:
            m.model.queue_size[0] = 32768;
            break;
        default:
            break;
        }
        result = virtio_gpu_start(&m.gpu);
        CHECK(result == cases[i].result, "%s: %d", cases[i].what, result);
        if (result != VGPU_OK) {
            uint32_t id;

            CHECK(m.model.status == 0 || i == 10 || i == 12, "%s: left running", cases[i].what);
            CHECK(virtio_gpu_create(&m.gpu, W, H, MODEL_BUS, 1, &id) != VGPU_OK,
                  "%s: a buffer all the same", cases[i].what);
        }
        else {
            CHECK((m.model.accepted & ~((1ull << 32) | 2)) == 0, "takes only what it uses");
        }
        finish(&m, cases[i].what);
    }
}

static void check_display(void)
{
    struct machine m;
    struct vgpu_events events;

    prepare(&m);
    CHECK(virtio_gpu_start(&m.gpu) == VGPU_OK, "starts");
    CHECK(virtio_gpu_read_display(&m.gpu) == VGPU_OK && m.gpu.connected, "a display is there");
    CHECK(m.gpu.preferred_width == W && m.gpu.preferred_height == H, "its size");
    CHECK(m.gpu.edid_length == 128 && memcmp(m.gpu.edid, m.model.edid, 128) == 0, "its EDID");
    m.model.edid[126] = 1;
    m.model.edid[127] = 5;
    CHECK(virtio_gpu_read_display(&m.gpu) == VGPU_OK && m.gpu.edid_length == 256, "an extension");
    m.model.edid_size = 128;
    CHECK(virtio_gpu_read_display(&m.gpu) == VGPU_OK && m.gpu.edid_length == 0,
          "an extension that is not there");
    m.model.edid_size = UINT32_MAX;
    CHECK(virtio_gpu_read_display(&m.gpu) == VGPU_OK && m.gpu.edid_length == 0, "a wild size");
    m.model.edid_size = 1024;
    m.model.edid[127] = 9;
    CHECK(virtio_gpu_read_display(&m.gpu) == VGPU_OK && m.gpu.edid_length == 0, "a wrong sum");
    m.model.width = 1u << 31;
    CHECK(virtio_gpu_read_display(&m.gpu) == VGPU_OK && m.gpu.connected &&
              m.gpu.preferred_width == 0,
          "a wild size is no size");
    m.model.enabled = 0;
    m.model.events = 1;
    CHECK(virtio_gpu_poll(&m.gpu, &events) == VGPU_OK && events.display, "the change is told");
    CHECK(m.model.events == 0, "and cleared");
    CHECK(virtio_gpu_read_display(&m.gpu) == VGPU_OK && !m.gpu.connected, "unplugged");
    m.model.lie = LENGTH_HEADER;
    CHECK(virtio_gpu_read_display(&m.gpu) == VGPU_FAILED, "an answer without a display in it");
    finish(&m, "the display");

    /* Another output takes over. */
    prepare(&m);
    m.model.scanouts = 2;
    CHECK(begin(&m) == VGPU_OK, "begins");
    m.model.enabled = 2;
    CHECK(virtio_gpu_read_display(&m.gpu) == VGPU_OK && m.gpu.scanout == 1 && m.model.shown == 0,
          "the second output");
    CHECK(virtio_gpu_show(&m.gpu, m.id[0]) == VGPU_OK && m.model.shown_scanout == 1, "is used");
    finish(&m, "two outputs");
}

/* --- Showing --- */

static void check_present(void)
{
    static const struct vgpu_rect all = {0, 0, W, H}, one = {3, 5, 7, 2};
    static const struct vgpu_rect bad[] = {
        {0, 0, 0, 1}, {0, 0, 1, 0},   {W, 0, 1, 1},          {0, H, 1, 1},      {1, 0, W, 1},
        {0, 1, 1, H}, {1, 0, ~0u, 1}, {0xffffffff, 0, 2, 1}, {0, 2, 1, ~0u - 1}};
    struct machine m;
    struct vgpu_events events;
    uint32_t id;

    prepare(&m);
    CHECK(begin(&m) == VGPU_OK, "begins");
    CHECK(screen_is(&m, 0), "the first picture, byte for byte");
    CHECK(virtio_gpu_present(&m.gpu, m.id[1], &all, 1, 77) == VGPU_OK, "a swap");
    CHECK(virtio_gpu_present(&m.gpu, m.id[2], &all, 1, 78) == VGPU_BUSY, "one at a time");
    CHECK(virtio_gpu_destroy(&m.gpu, m.id[1]) == VGPU_BUSY, "a buffer on its way stays");
    CHECK(virtio_gpu_show(&m.gpu, m.id[0]) == VGPU_BUSY, "and nothing is shown over it");
    CHECK(virtio_gpu_poll(&m.gpu, &events) == VGPU_OK && !events.frame, "not finished yet");
    CHECK(complete(&m, &events) == VGPU_OK && events.cookie == 77 && events.frame_error == VGPU_OK,
          "finished");
    CHECK(screen_is(&m, 1), "the second picture");

    /* Damage: what is not named is not sent. */
    pixels(&m, 1)[0] = 0xdead;
    pixels(&m, 1)[5 * W + 3] = 0xbeef;
    CHECK(virtio_gpu_present(&m.gpu, m.id[1], &one, 1, 79) == VGPU_OK, "in place");
    CHECK(complete(&m, &events) == VGPU_OK && events.cookie == 79, "finished");
    CHECK(m.model.screen[5 * W + 3] == 0xbeef && m.model.screen[0] == 0x200000, "only the part");
    CHECK(virtio_gpu_present(&m.gpu, m.id[0], NULL, 0, 80) == VGPU_OK &&
              complete(&m, &events) == VGPU_OK && events.cookie == 80 && screen_is(&m, 0),
          "a swap without damage");

    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++)
        CHECK(virtio_gpu_present(&m.gpu, m.id[1], &bad[i], 1, 0) == VGPU_INVALID, "bad %zu", i);
    CHECK(virtio_gpu_present(&m.gpu, 12345, &all, 1, 0) == VGPU_INVALID, "no such buffer");
    CHECK(virtio_gpu_present(&m.gpu, 0, &all, 1, 0) == VGPU_INVALID, "buffer 0");
    CHECK(virtio_gpu_present(&m.gpu, m.id[1], &all, VGPU_MAX_RECTS + 1, 0) == VGPU_INVALID, "17");
    CHECK(virtio_gpu_create(&m.gpu, 0, H, MODEL_BUS, 1, &id) == VGPU_INVALID, "no width");
    CHECK(virtio_gpu_create(&m.gpu, W, VGPU_MAX_SIZE + 1, MODEL_BUS, 1, &id) == VGPU_INVALID,
          "big");

    CHECK(virtio_gpu_destroy(&m.gpu, m.id[0]) == VGPU_OK && m.model.shown == 0,
          "the buffer on the screen is taken off it first");
    CHECK(virtio_gpu_destroy(&m.gpu, m.id[0]) == VGPU_INVALID, "once");
    CHECK(virtio_gpu_destroy(&m.gpu, m.id[1]) == VGPU_OK, "the others too");
    CHECK(!model_resource(&m.model, m.id[1]), "the device forgot it");
    finish(&m, "showing");
}

/* After every command of the device, a person sees one whole frame. */
static int torn;

static void whole(struct model *model)
{
    struct machine *m = model->watcher;

    if (model->shown == 0)
        return;
    for (int i = 0; i < 3; i++) {
        if (memcmp(model->screen, pixels(m, i), W * H * 4) == 0)
            return;
    }
    torn++;
}

static void check_tearing(void)
{
    for (uint32_t seed = 1; seed <= 200; seed++) {
        struct machine m;
        struct vgpu_events events;
        struct vgpu_rect rects[VGPU_MAX_RECTS];
        int now = 0;

        prepare(&m);
        CHECK(begin(&m) == VGPU_OK, "begins");
        m.model.shuffle = true;
        m.model.seed = seed;
        m.model.watcher = &m;
        m.model.watch = whole;
        for (uint32_t i = 0; i < VGPU_MAX_RECTS; i++)
            rects[i] = (struct vgpu_rect){0, i, W, 1};
        for (uint32_t frame = 0; frame < 12; frame++) {
            now = now == 1 ? 2 : 1;
            fill(&m, now, seed * 0x10000u + frame * 0x1000u);
            CHECK(virtio_gpu_present(&m.gpu, m.id[now], rects, VGPU_MAX_RECTS, frame) == VGPU_OK,
                  "frame %u", frame);
            CHECK(complete(&m, &events) == VGPU_OK && events.cookie == frame, "frame %u", frame);
            CHECK(screen_is(&m, now), "frame %u is on the screen", frame);
        }
        finish(&m, "swaps in any order");
    }
    CHECK(torn == 0, "%d times a mixture of frames was seen", torn);
}

/* --- A device that lies --- */

static void check_lies(void)
{
    static const struct vgpu_rect all = {0, 0, W, H};

    for (int lie = SILENT; lie < LIES; lie++) {
        if (lie == LENGTH_HEADER) /* the truth for these commands: see check_display */
            continue;
        for (int after = 0; after < 14; after++) {
            struct machine m;
            struct vgpu_events events;
            int result;
            uint64_t before;

            prepare(&m);
            m.model.lie = (enum lie)lie;
            m.model.lie_after = after;
            before = m.model.now;
            result = begin(&m);
            if (result == VGPU_OK)
                result = virtio_gpu_present(&m.gpu, m.id[1], &all, 1, 1);
            if (result == VGPU_OK)
                result = complete(&m, &events);
            /* The lie may come after the last command. */
            CHECK(result == VGPU_FAILED || result == VGPU_GONE ||
                      (result == VGPU_OK && (int)m.model.commands <= after),
                  "lie %d after %d: %d", lie, after, result);
            CHECK((result == VGPU_GONE) == (lie == TAKEN_OUT) || result == VGPU_OK,
                  "lie %d after %d: %d", lie, after, result);
            CHECK(m.model.now - before < 5000000, "lie %d after %d: too long", lie, after);
            if (result != VGPU_OK) {
                uint32_t commands = m.model.commands;

                CHECK(virtio_gpu_present(&m.gpu, m.id[1], &all, 1, 1) != VGPU_OK, "goes on");
                CHECK(virtio_gpu_poll(&m.gpu, &events) != VGPU_OK, "goes on");
                CHECK(m.model.commands == commands, "sends on");
            }
            if (result == VGPU_FAILED) {
                bool shown = m.gpu.shown != 0;

                /* It comes to its senses: one reset, and the picture is back. */
                m.model.lie = HONEST;
                CHECK(virtio_gpu_start(&m.gpu) == VGPU_OK, "lie %d after %d: again", lie, after);
                CHECK(!shown || m.model.shown == m.gpu.shown, "the picture is back");
                CHECK(!shown || screen_is(&m, m.gpu.shown == m.id[0] ? 0 : 1), "all of it");
            }
            CHECK(!m.model.broken, "lie %d after %d: %s", lie, after, m.model.broken);
            m.model.broken = NULL;
            finish(&m, "a lie");
        }
    }
}

/* Every command refused in turn: nothing is lost that was there. */
static void check_refusals(void)
{
    static const struct vgpu_rect all = {0, 0, W, H};

    for (int refused = 0; refused < 16; refused++) {
        struct machine m;
        struct vgpu_events events;
        uint32_t old, id = 0;
        int result;

        prepare(&m);
        m.model.refuse_after = refused;
        result = begin(&m);
        CHECK(result == (refused < 9 ? VGPU_REFUSED : VGPU_OK), "command %d: %d", refused, result);
        CHECK(!m.gpu.failed, "a refusal is an answer");
        if (result != VGPU_OK) {
            /* A refused buffer leaves nothing behind in the device. */
            uint32_t known = 0, there = 0;

            for (uint32_t i = 0; i < VGPU_BUFFERS; i++)
                known += m.gpu.buffers[i].id != 0;
            for (int i = 0; i < MODEL_RESOURCES; i++)
                there += m.model.resources[i].id != 0;
            CHECK(known == there, "command %d: %u buffers, %u resources", refused, known, there);
            finish(&m, "a refusal");
            continue;
        }
        old = m.gpu.shown;
        if (virtio_gpu_present(&m.gpu, m.id[1], &all, 1, 5) == VGPU_OK) {
            CHECK(complete(&m, &events) == VGPU_OK && events.frame, "the frame ends");
            if (refused >= 9 && refused <= 11) {
                CHECK(events.frame_error == VGPU_REFUSED, "command %d is reported", refused);
                CHECK(refused != 9 || (m.gpu.shown == old && screen_is(&m, 0)), "the old picture");
            }
        }
        result = virtio_gpu_create(&m.gpu, 8, 8, list(&m, 3, 256), 2, &id);
        if (result == VGPU_OK)
            CHECK(virtio_gpu_destroy(&m.gpu, id) != VGPU_FAILED, "command %d", refused);
        finish(&m, "a refusal");
    }
}

/*
 * The device took the new buffer for its screen and refused the rest. Nobody
 * knows then what it shows, so the next frame says it again, and a buffer that
 * goes away is off the screen first.
 */
static void check_half_shown(void)
{
    static const struct vgpu_rect all = {0, 0, W, H};

    for (int again = 0; again < 2; again++) {
        struct machine m;
        struct vgpu_events events;

        prepare(&m);
        m.model.refuse_after = 11;
        CHECK(begin(&m) == VGPU_OK, "begins");
        CHECK(virtio_gpu_present(&m.gpu, m.id[1], &all, 1, 5) == VGPU_OK, "a frame");
        CHECK(complete(&m, &events) == VGPU_OK && events.frame_error == VGPU_REFUSED &&
                  m.model.shown == m.id[1],
              "its last command is refused");
        m.model.refuse_after = -1;
        if (again) {
            fill(&m, 0, 0x700000);
            CHECK(virtio_gpu_present(&m.gpu, m.id[0], &all, 1, 6) == VGPU_OK, "the old buffer");
            CHECK(complete(&m, &events) == VGPU_OK && events.frame_error == VGPU_OK &&
                      screen_is(&m, 0),
                  "is on the screen again");
        }
        CHECK(virtio_gpu_destroy(&m.gpu, m.id[1]) == VGPU_OK, "the new buffer goes");
        finish(&m, "half shown");
    }
}

/* A frame that ends in the same look as the device: the caller hears of the
 * failure only, and what is shown after the reset is what it was told last. */
static void check_done_and_failed(void)
{
    static const struct vgpu_rect all = {0, 0, W, H};
    struct machine m;
    struct vgpu_events events;

    prepare(&m);
    CHECK(begin(&m) == VGPU_OK, "begins");
    CHECK(virtio_gpu_present(&m.gpu, m.id[1], &all, 1, 5) == VGPU_OK, "a frame");
    for (int i = 0; i < 100 && m.model.commands < 12; i++) {
        CHECK(virtio_gpu_poll(&m.gpu, &events) == VGPU_OK && !events.frame, "on its way");
        model_work(&m.model, 1);
    }
    m.model.lie = NEEDS_RESET_NOW;
    m.model.lie_after = 0;
    CHECK(virtio_gpu_poll(&m.gpu, &events) == VGPU_FAILED && !events.frame, "it fails");
    m.model.lie = HONEST;
    CHECK(virtio_gpu_start(&m.gpu) == VGPU_OK && m.model.shown == m.id[0] && screen_is(&m, 0),
          "the picture of before is back");
    finish(&m, "done and failed");
}

/* What a refused frame did not bring comes with the next one of that buffer,
 * which may name other rectangles, or none. */
static void check_lost_part(void)
{
    static const struct vgpu_rect two[2] = {{0, 0, W, 1}, {0, 1, W, 1}}, third = {0, 2, W, 1};
    static const struct vgpu_rect outside = {0, H, W, 1};

    /* The device never had the buffer, or had all of it before. */
    for (uint32_t round = 0; round < 4; round++) {
        const uint32_t count = round & 1;
        struct machine m;
        struct vgpu_events events;

        prepare(&m);
        CHECK(begin(&m) == VGPU_OK, "begins");
        if (round & 2) {
            for (uint32_t i = 1; i <= 2; i++)
                CHECK(virtio_gpu_present(&m.gpu, m.id[i], two, 2, i) == VGPU_OK &&
                          complete(&m, &events) == VGPU_OK && screen_is(&m, (int)i),
                      "had all of it");
        }
        fill(&m, 1, 0x900000);
        m.model.refuse_after = (int)m.model.commands;
        CHECK(virtio_gpu_present(&m.gpu, m.id[1], two, 2, 1) == VGPU_OK &&
                  complete(&m, &events) == VGPU_OK && events.frame_error == VGPU_REFUSED,
              "a part is refused");
        m.model.refuse_after = -1;
        CHECK(virtio_gpu_present(&m.gpu, m.id[1], &outside, 1, 2) == VGPU_INVALID, "still checked");
        CHECK(virtio_gpu_present(&m.gpu, m.id[1], &third, count, 2) == VGPU_OK &&
                  complete(&m, &events) == VGPU_OK && events.frame_error == VGPU_OK &&
                  screen_is(&m, 1),
              "all of it is there");
        finish(&m, "a lost part");
    }
}

/* A short queue takes any number of rectangles, and each of them arrives. */
static void check_many_rects(void)
{
    static const uint32_t sizes[] = {16, 32, 64, 256};

    for (int i = 0; i < 4 * 2; i++) {
        struct vgpu_rect rects[VGPU_MAX_RECTS];
        struct machine m;
        struct vgpu_events events;

        prepare(&m);
        m.model.queue_size[0] = sizes[i / 2];
        CHECK(begin(&m) == VGPU_OK, "begins");
        for (uint32_t count = 1; count <= VGPU_MAX_RECTS; count++) {
            /* On the screen, and one the device has or does not have. */
            uint32_t to = i & 1 ? 1 : 0;

            for (uint32_t r = 0; r < count; r++) {
                rects[r] = (struct vgpu_rect){(r * 7 + count) % W, r, 1, 1};
                pixels(&m, (int)to)[r * W + rects[r].x] ^= 0x5a5a00 + count;
            }
            CHECK(virtio_gpu_present(&m.gpu, m.id[to], rects, count, count) == VGPU_OK,
                  "a queue of %u takes %u rectangles", sizes[i / 2], count);
            CHECK(complete(&m, &events) == VGPU_OK && events.cookie == count &&
                      screen_is(&m, (int)to),
                  "a queue of %u, %u rectangles: all are there", sizes[i / 2], count);
        }
        finish(&m, "many rectangles");
    }
}

/* Only the device's side writes these for good; an evil device writes them all. */
static void overwrite_rings(struct model *model)
{
    memset(model->memory, 0xff, 2048);
    memset(model->memory + 4096, 0xff, 2048);
}

static void check_overwritten(void)
{
    struct machine m;

    prepare(&m);
    m.model.watch = overwrite_rings;
    CHECK(begin(&m) == VGPU_OK && screen_is(&m, 0), "the driver reads none of its descriptors");
    m.model.watch = NULL;
    m.model.broken = NULL;
    finish(&m, "descriptors overwritten");
}

/* After a frame that went half way, a picture that is shown again is the one. */
static void check_shown_again(void)
{
    static const struct vgpu_rect all = {0, 0, W, H};
    struct machine m;
    struct vgpu_events events;

    prepare(&m);
    CHECK(begin(&m) == VGPU_OK, "begins");
    m.model.refuse_after = (int)m.model.commands + 2;
    CHECK(virtio_gpu_present(&m.gpu, m.id[1], &all, 1, 1) == VGPU_OK &&
              complete(&m, &events) == VGPU_OK && events.frame_error == VGPU_REFUSED,
          "half way");
    CHECK(virtio_gpu_show(&m.gpu, m.id[0]) == VGPU_OK && screen_is(&m, 0), "shown again");
    CHECK(virtio_gpu_destroy(&m.gpu, m.id[2]) == VGPU_OK && m.model.shown == m.id[0],
          "it stays when another buffer goes");
    finish(&m, "shown again");
}

/* The memory was refused, and then the device is silent: it may have both. */
static void check_refused_and_failed(void)
{
    struct machine m;
    uint32_t id = 0;

    prepare(&m);
    CHECK(virtio_gpu_start(&m.gpu) == VGPU_OK, "starts");
    m.model.refuse_after = 1;
    m.model.lie = SILENT;
    m.model.lie_after = 2;
    CHECK(virtio_gpu_create(&m.gpu, W, H, list(&m, 0, W * H * 4), 2, &id) == VGPU_FAILED,
          "the caller hears that a reset is needed");
    finish(&m, "refused and failed");
}

/* The pointer leaves an output with the display. */
static void check_other_output(void)
{
    struct machine m;
    uint32_t id;

    prepare(&m);
    m.model.scanouts = 2;
    CHECK(begin(&m) == VGPU_OK && virtio_gpu_read_display(&m.gpu) == VGPU_OK, "begins");
    CHECK(virtio_gpu_create_cursor(&m.gpu, list(&m, 3, 64 * 64 * 4), 2, &id) == VGPU_OK &&
              virtio_gpu_set_cursor(&m.gpu, id, 0, 0) == VGPU_OK,
          "a pointer");
    model_work(&m.model, 1);
    CHECK(m.model.cursor == id && m.model.cursor_scanout == 0, "on the first output");
    m.model.enabled = 2;
    CHECK(virtio_gpu_read_display(&m.gpu) == VGPU_OK, "the display moves");
    model_work(&m.model, 1);
    CHECK(m.model.cursor == 0 && m.model.cursor_scanout == 0, "the first output lets it go");
    CHECK(virtio_gpu_show(&m.gpu, m.id[0]) == VGPU_OK &&
              virtio_gpu_set_cursor(&m.gpu, id, 0, 0) == VGPU_OK,
          "again");
    model_work(&m.model, 1);
    CHECK(m.model.cursor == id && m.model.cursor_scanout == 1 && m.model.shown_scanout == 1,
          "both are on the other one");
    finish(&m, "another output");
}

/* A reset takes the pixels of every buffer from the device. */
static void check_reset_buffers(void)
{
    static const struct vgpu_rect line = {0, 2, W, 1};
    struct machine m;
    struct vgpu_events events;

    prepare(&m);
    CHECK(begin(&m) == VGPU_OK, "begins");
    for (uint32_t i = 1; i <= 2; i++)
        CHECK(virtio_gpu_present(&m.gpu, m.id[i], &line, 1, i) == VGPU_OK &&
                  complete(&m, &events) == VGPU_OK,
              "both are there");
    CHECK(virtio_gpu_start(&m.gpu) == VGPU_OK && screen_is(&m, 2), "a reset");
    CHECK(virtio_gpu_present(&m.gpu, m.id[1], &line, 1, 3) == VGPU_OK &&
              complete(&m, &events) == VGPU_OK && screen_is(&m, 1),
          "all of the other one is sent again");
    finish(&m, "a reset");
}

/* Waiting for a frame ends, however often the display changes meanwhile. */
static void check_restless(void)
{
    static const struct vgpu_rect all = {0, 0, W, H};

    for (int silent = 0; silent < 2; silent++) {
        struct machine m;
        struct vgpu_events events;
        uint64_t before;

        prepare(&m);
        CHECK(begin(&m) == VGPU_OK, "begins");
        m.model.restless = true;
        m.model.paused = silent != 0;
        before = m.model.now;
        CHECK(virtio_gpu_present(&m.gpu, m.id[1], &all, 1, 7) == VGPU_OK, "a frame");
        CHECK(virtio_gpu_finish(&m.gpu, &events) == (silent ? VGPU_FAILED : VGPU_OK), "it ends");
        CHECK(events.display && events.frame == !silent, "and both are told");
        CHECK(silent || (events.cookie == 7 && screen_is(&m, 1)), "the frame is there");
        CHECK(m.model.now - before < 5000000, "in time");
        finish(&m, "restless");
    }
}

/* All that the driver waits for, once. */
static int life(struct machine *m)
{
    static const struct vgpu_rect all = {0, 0, W, H};
    struct vgpu_events events;
    int result = begin(m);

    if (result == VGPU_OK)
        result = virtio_gpu_read_display(&m->gpu);
    if (result == VGPU_OK)
        result = virtio_gpu_present(&m->gpu, m->id[1], &all, 1, 7);
    if (result == VGPU_OK)
        result = virtio_gpu_finish(&m->gpu, &events);
    if (result == VGPU_OK)
        result = virtio_gpu_start(&m->gpu);
    return result;
}

/* The whole machine stands still for a minute, in each of the driver's waits: the clock
 * went on, but the device had no time to answer. */
static void check_machine_stopped(void)
{
    static const struct vgpu_rect all = {0, 0, W, H};
    struct machine m;
    struct vgpu_events events;
    uint32_t at = 0, lost = 0;
    bool more = true;

    while (more) {
        prepare(&m);
        m.model.lazy = 2;
        m.model.slow_reset = 3;
        m.model.stop_at = ++at;
        m.model.stop_time = 60000000;
        lost += life(&m) != VGPU_OK || !screen_is(&m, 1);
        more = m.model.pauses >= at;
        finish(&m, "a machine that stood still");
    }
    CHECK(at > 20, "only %u waits", at);
    CHECK(lost == 0, "%u of %u displays are lost", lost, at);

    /* The same while the timer looks for a frame. */
    prepare(&m);
    CHECK(begin(&m) == VGPU_OK, "begins");
    CHECK(virtio_gpu_present(&m.gpu, m.id[1], &all, 1, 8) == VGPU_OK, "a frame");
    m.model.now += 60000000;
    CHECK(virtio_gpu_poll(&m.gpu, &events) == VGPU_OK && !events.frame, "it may still come");
    CHECK(complete(&m, &events) == VGPU_OK && events.cookie == 8 && screen_is(&m, 1), "it does");
    finish(&m, "a frame of a machine that stood still");
}

/* A device that is dead while the driver runs is let go after the time it has. */
static void check_dead(void)
{
    struct machine m;
    uint64_t before;
    uint32_t pauses;

    prepare(&m);
    CHECK(begin(&m) == VGPU_OK, "begins");
    m.model.paused = true;
    before = m.model.now;
    CHECK(virtio_gpu_show(&m.gpu, m.id[1]) == VGPU_FAILED, "no answer");
    before = m.model.now - before;
    CHECK(before >= 2000000 && before < 2300000, "after %llu us", (unsigned long long)before);

    /* What it does late goes to memory that is still its own, and changes nothing. */
    m.model.paused = false;
    for (int i = 0; i < 10; i++)
        model_work(&m.model, 1);
    CHECK(virtio_gpu_show(&m.gpu, m.id[1]) == VGPU_FAILED, "a late answer mends nothing");
    CHECK(virtio_gpu_destroy(&m.gpu, m.id[2]) == VGPU_FAILED, "its memory is the device's");
    CHECK(virtio_gpu_start(&m.gpu) == VGPU_OK && screen_is(&m, 0), "a reset does");
    CHECK(!model_resource(&m.model, m.id[2]), "and the buffer was not made again");

    m.model.stuck_reset = true;
    before = m.model.now;
    CHECK(virtio_gpu_start(&m.gpu) == VGPU_FAILED, "a reset that never ends");
    before = m.model.now - before;
    CHECK(before >= 1000000 && before < 1200000, "after %llu us", (unsigned long long)before);
    finish(&m, "a dead device");

    /* Every wait is a long one: the driver gives up all the same. */
    prepare(&m);
    CHECK(begin(&m) == VGPU_OK, "begins");
    CHECK(virtio_gpu_present(&m.gpu, m.id[1], &(struct vgpu_rect){0, 0, W, H}, 1, 1) == VGPU_OK,
          "a frame");
    for (pauses = 0; pauses < 1000; pauses++) {
        struct vgpu_events events;

        m.model.now += 5000000;
        if (virtio_gpu_poll(&m.gpu, &events) != VGPU_OK)
            break;
    }
    CHECK(pauses >= 5 && pauses <= 20, "after %u looks", pauses);
    finish(&m, "a dead device on a slow machine");
}

/* The panic path: another instance, on its own memory, over a stuck one. */
static void check_takeover(void)
{
    static const struct vgpu_rect all = {0, 0, W, H};
    struct machine m;
    struct vgpu second;
    struct vgpu_layout layout = model_layout();
    struct vgpu_host host;
    uint32_t id;

    prepare(&m);
    CHECK(begin(&m) == VGPU_OK, "begins");
    CHECK(virtio_gpu_present(&m.gpu, m.id[1], &all, 1, 1) == VGPU_OK, "a frame is in flight");
    host = model_host(&m.model);
    virtio_gpu_init(&second, &host, model_memory(&m.model, VGPU_MEMORY_SIZE), &layout,
                    VGPU_NO_VECTOR);
    CHECK(virtio_gpu_start(&second) == VGPU_OK, "the second one starts");
    CHECK(virtio_gpu_create(&second, W, H, list(&m, 0, W * H * 4), 2, &id) == VGPU_OK &&
              virtio_gpu_show(&second, id) == VGPU_OK && screen_is(&m, 0),
          "and shows the console");
    CHECK(m.model.config_vector == 0xffff, "without interrupts");
    finish(&m, "taking over");
}

static void check_pointer(bool answers)
{
    struct machine m;
    struct vgpu_events events;
    uint32_t id, result = 0;

    prepare(&m);
    m.model.pointer_answers = answers;
    CHECK(begin(&m) == VGPU_OK, "begins");
    CHECK(virtio_gpu_create_cursor(&m.gpu, list(&m, 3, 64 * 64 * 4), 2, &id) == VGPU_OK, "image");
    CHECK(virtio_gpu_set_cursor(&m.gpu, m.id[0], 0, 0) == VGPU_INVALID, "a buffer is no pointer");
    CHECK(virtio_gpu_show(&m.gpu, id) == VGPU_INVALID, "a pointer is no picture");
    CHECK(virtio_gpu_set_cursor(&m.gpu, id, 64, 0) == VGPU_INVALID, "a wild hot spot");
    CHECK(virtio_gpu_set_cursor(&m.gpu, id, 3, 4) == VGPU_OK, "is set");
    CHECK(virtio_gpu_move_cursor(&m.gpu, 11, 12) == VGPU_OK, "is moved");
    for (int i = 0; i < 4; i++)
        model_work(&m.model, 1);
    CHECK(virtio_gpu_poll(&m.gpu, &events) == VGPU_OK, "answered");
    CHECK(m.model.cursor == id && m.model.cursor_x == 11 && m.model.cursor_y == 12, "is there");
    m.model.paused = true;
    for (int i = 0; i < 50; i++)
        result |= virtio_gpu_move_cursor(&m.gpu, (uint32_t)i, 0) == VGPU_BUSY;
    CHECK(result, "more moves than there is room for are refused");
    m.model.paused = false;
    CHECK(virtio_gpu_start(&m.gpu) == VGPU_OK, "again");
    for (int i = 0; i < 4; i++)
        model_work(&m.model, 1);
    CHECK(m.model.cursor == id, "the pointer is back after a reset");
    CHECK(virtio_gpu_destroy(&m.gpu, id) == VGPU_OK, "is destroyed");
    finish(&m, "the pointer");
}

/* 65536 commands and more, so that every index wraps. */
static void check_wrap(void)
{
    static const struct vgpu_rect one = {0, 0, 1, 1};
    struct machine m;
    struct vgpu_events events;
    int bad = 0;

    prepare(&m);
    CHECK(begin(&m) == VGPU_OK, "begins");
    for (uint32_t i = 0; i < 40000; i++) {
        bad += virtio_gpu_present(&m.gpu, m.id[0], &one, 1, i) != VGPU_OK;
        bad += complete(&m, &events) != VGPU_OK || events.cookie != i;
    }
    CHECK(bad == 0, "%d of 40000 frames", bad);
    finish(&m, "wrapping");
}

/* The device writes noise wherever it may write. */
static void check_noise(void)
{
    static const struct vgpu_rect all = {0, 0, W, H};

    for (uint32_t seed = 1; seed <= 3000; seed++) {
        struct machine m;
        struct vgpu_events events;
        uint64_t before;

        prepare(&m);
        srand(seed);
        if (begin(&m) != VGPU_OK)
            CHECK(false, "begins");
        before = m.model.now;
        for (int i = 0; i < 12; i++) {
            /* All that the device can write to: the rings of both queues with their
             * descriptors, the commands and the answers. Before a frame and in it. */
            for (int late = 0; late < 2; late++) {
                uint32_t at = rand() & 1 ? (rand() & 1 ? 4096u : 0u) + (uint32_t)rand() % 2568
                                         : 8192u + (uint32_t)rand() % 14000;

                m.model.memory[at] = (uint8_t)rand();
                if (late == 0)
                    (void)virtio_gpu_present(&m.gpu, m.id[1 + (i & 1)], &all, 1, 1);
            }
            if (m.gpu.frame.active)
                (void)complete(&m, &events);
            if (m.gpu.failed && !m.gpu.gone)
                CHECK(virtio_gpu_start(&m.gpu) == VGPU_OK, "seed %u: again", seed);
        }
        CHECK(m.model.now - before < 60000000, "seed %u: too long", seed);
        m.model.broken = NULL; /* noise in its own rings confuses the model too */
        finish(&m, "noise");
    }
}

int main(void)
{
    check_layout();
    check_start();
    check_display();
    check_present();
    check_tearing();
    check_lies();
    check_refusals();
    check_half_shown();
    check_done_and_failed();
    check_lost_part();
    check_many_rects();
    check_overwritten();
    check_shown_again();
    check_refused_and_failed();
    check_other_output();
    check_reset_buffers();
    check_restless();
    check_machine_stopped();
    check_dead();
    check_takeover();
    check_pointer(false);
    check_pointer(true);
    check_wrap();
    check_noise();
    printf("virtio_gpu: %d checks, %d failed\n", checks, failed);
    return failed != 0;
}
