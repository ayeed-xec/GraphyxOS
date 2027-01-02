// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The service without Mach: its control, the engines of its cards and its settings, between
// programs that send messages and cards that drift, stand still, and are pulled out. The suite
// turns the clock and runs the threads' turns when they want them.

#include <CoreAudio/AudioHardwareDeprecated.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "control.h"
#include "world.h"

static unsigned long checks, failures;

#define CHECK(condition, ...)                                                                      \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(condition)) {                                                                        \
            failures++;                                                                            \
            if (failures < 30) {                                                                   \
                printf("line %d: ", __LINE__);                                                     \
                printf(__VA_ARGS__);                                                               \
                printf("\n");                                                                      \
            }                                                                                      \
        }                                                                                          \
    } while (0)

enum { CARDS = 2, FRAMES = 4096, HEARD = 300000, PROGRAMS = 4, MARGIN = 48 };
#define SAFETY (MARGIN + AUDIO_GRID)

static uint64_t now = 5000000000;
static uint64_t turn_at = UINT64_MAX; // of the control
static struct control *control;
static char saved[SETTINGS_MOST];
static size_t saved_size;
static unsigned saves, shared, pages, told;
static struct audio_address last_told;

static uint64_t random_state = 88172645463325252u;
static uint32_t any(void)
{
    random_state ^= random_state << 13;
    random_state ^= random_state >> 7;
    random_state ^= random_state << 17;
    return (uint32_t)(random_state >> 20);
}

// ---- cards

static struct device {
    bool plugged, plays, stuck, refuses;
    unsigned starts, lost;
    double rate, drift;
    uint32_t format;
    uint64_t begun; // when it was started
    uint64_t played;
    _Alignas(8) uint8_t ring[FRAMES * 8];
    float heard[HEARD * 2];
    struct engine *engine;
    uint64_t wake;
    struct audio_clock_page *page;
} devices[CARDS];

static double frame_of(const struct device *device)
{
    return (double)(now - device->begun) * device->rate * device->drift / 1e9;
}

static bool pair(void *context, uint64_t *frame, uint64_t *ticks)
{
    const struct device *device = context;
    const uint64_t eighth = device->played / (FRAMES / 8) * (FRAMES / 8);
    if (!device->plays || eighth == 0) {
        *frame = 0;
        *ticks = device->begun;
        return device->plays;
    }
    *frame = eighth;
    // The time was read up to 20 microseconds off.
    const uint32_t noise = (uint32_t)(eighth * 2654435761u) % 20000;
    *ticks =
        device->begun + (uint64_t)((double)eighth / device->rate / device->drift * 1e9) + noise;
    return true;
}

static void play(struct device *device)
{
    if (!device->plays || device->stuck) {
        return;
    }
    const double frame = frame_of(device);
    while ((double)device->played < frame) {
        uint8_t *place = device->ring + device->played % FRAMES * 8;
        if (device->played < HEARD) {
            for (int c = 0; c < 2; c++) {
                int32_t value;
                memcpy(&value, place + 4 * c, 4);
                device->heard[device->played * 2 + (unsigned)c] = (float)value * 0x1p-31f;
            }
        }
        memset(place, 0, 8);
        device->played++;
    }
}

static struct engine_card card_of_device(struct device *device)
{
    return (struct engine_card){.format = {.encoding = AUDIO_SIGNED,
                                           .bytes = 4,
                                           .bits = 24,
                                           .aligned_high = true,
                                           .interleaved = true,
                                           .channels = 2,
                                           .frame_bytes = 8,
                                           .rate = device->rate},
                                .ring = device->ring,
                                .frames = FRAMES,
                                .margin = MARGIN,
                                .pair = pair,
                                .context = device};
}

// ---- what the control asks for

static void turn_engine(struct device *device)
{
    if (device->engine == NULL) {
        return;
    }
    device->wake = engine_turn(device->engine, now);
    if (device->engine->ended) {
        engine_over(device->engine);
        device->engine = NULL;
        device->wake = UINT64_MAX;
    }
}
static uint64_t get_now(void *context)
{
    (void)context;
    return now;
}
static void pause_control(void *context)
{
    (void)context;
    now += 1000000;
    for (unsigned k = 0; k < CARDS; k++) {
        play(&devices[k]);
        turn_engine(&devices[k]);
    }
}
static void *share(void *context, uint32_t client, uint32_t key, size_t size)
{
    (void)context;
    (void)client;
    (void)key;
    shared++;
    return calloc(1, size);
}
static void unshare(void *context, uint32_t client, uint32_t key, void *memory, size_t size)
{
    (void)context;
    (void)client;
    (void)key;
    (void)size;
    shared--;
    free(memory);
}
static void stop_programs(unsigned k);
static struct audio_clock_page *new_page(void *context, uint32_t key)
{
    (void)context;
    pages++;
    return devices[key].page = calloc(1, sizeof(struct audio_clock_page));
}
static void end_page(void *context, uint32_t key, struct audio_clock_page *page)
{
    (void)context;
    (void)key;
    pages--;
    CHECK(atomic_load(&page->running) == 0, "its clock does not run any more");
    stop_programs(key); // theirs stays in their memory, here it is gone
    free(page);
}
static void tell(void *context, uint32_t client, const void *message, size_t size)
{
    (void)context;
    (void)client;
    struct audio_message head;
    const void *nothing, *value;
    CHECK(audio_message_read(message, size, &head, &nothing, &value) &&
              head.kind == AUDIO_MESSAGE_NOTICE,
          "a notice");
    memcpy(&last_told, value, sizeof last_told);
    told++;
}
static void save(void *context, const char *text, size_t size)
{
    (void)context;
    memcpy(saved, text, size);
    saved_size = size;
    saves++;
}
static bool begin_thread(void *context, uint32_t key, struct engine *engine)
{
    (void)context;
    devices[key].engine = engine;
    devices[key].wake = UINT64_MAX;
    return true;
}
static void wake(void *context, uint32_t key)
{
    (void)context;
    if (devices[key].wake == UINT64_MAX) {
        devices[key].wake = now;
    }
}
static bool start(void *context, uint32_t key)
{
    (void)context;
    struct device *device = &devices[key];
    device->starts++;
    if (device->refuses) {
        return false;
    }
    memset(device->ring, 0, sizeof device->ring);
    device->plays = true;
    device->begun = now + 3000000; // it needs a moment
    now = device->begun;
    device->played = 0;
    return true;
}
static void stop(void *context, uint32_t key)
{
    (void)context;
    devices[key].plays = false;
}
static bool set(void *context, uint32_t key, double rate, uint32_t format, struct engine_card *card)
{
    (void)context;
    CHECK(!devices[key].plays, "a card is changed while it plays");
    devices[key].rate = rate;
    devices[key].format = format;
    *card = card_of_device(&devices[key]);
    return !devices[key].refuses;
}
static void lost(void *context, uint32_t key)
{
    (void)context;
    devices[key].lost++;
    devices[key].plugged = false;
}

static void begin(void)
{
    const struct control_calls calls = {.now = get_now,
                                        .ticks_per_second = 1e9,
                                        .pause = pause_control,
                                        .share = share,
                                        .unshare = unshare,
                                        .page = new_page,
                                        .unpage = end_page,
                                        .tell = tell,
                                        .save = save,
                                        .thread = begin_thread,
                                        .wake = wake,
                                        .start = start,
                                        .stop = stop,
                                        .set = set,
                                        .lost = lost};
    control = control_make(&calls, saved, saved_size);
    turn_at = now;
}

static AudioObjectID plug(unsigned k)
{
    struct device *device = &devices[k];
    memset(device, 0, sizeof *device);
    device->plugged = true;
    device->rate = 48000;
    device->drift = k == 0 ? 1.00007 : 0.9999;
    device->format = 1;
    char uid[] = "uid 0";
    uid[4] = (char)('0' + k);
    struct hub_device_info info = world_card(uid, false);
    info.safety[HUB_OUTPUT] = SAFETY;
    const struct engine_card card = card_of_device(device);
    return control_plug(control, k, &info, 48000, 1, &card);
}

// ---- programs

static struct program {
    uint32_t client;
    AudioObjectID device;
    unsigned k;
    bool plays;
    uint32_t cycle;
    struct audio_ring ring;
    uint64_t next, first;
    uint32_t jumps;
    bool placed;
    uint64_t wake;
} programs[PROGRAMS];

static void stop_programs(unsigned k)
{
    for (unsigned p = 0; p < PROGRAMS; p++) {
        programs[p].plays &= programs[p].k != k;
    }
}

static int32_t ask_about(uint32_t client, enum audio_message_kind kind,
                         const struct audio_address *address, const void *value, uint32_t size,
                         void *answer, uint32_t room)
{
    _Alignas(8) uint8_t bytes[AUDIO_MESSAGE_MOST], back[AUDIO_MESSAGE_MOST];
    const struct audio_message head = {
        .kind = (uint16_t)kind, .address = *address, .room = room, .value_size = size};
    const size_t got = control_answer(control, client, bytes,
                                      audio_message_write(bytes, &head, NULL, value), back);
    struct audio_message result;
    const void *nothing, *data;
    if (!audio_message_read(back, got, &result, &nothing, &data)) {
        return -1;
    }
    if (result.value_size > 0 && result.value_size <= room) {
        memcpy(answer, data, result.value_size);
    }
    turn_at = now; // the control looks after its cards when it has answered
    return result.status;
}

static int32_t ask(uint32_t client, enum audio_message_kind kind, AudioObjectID object)
{
    struct audio_opened opened;
    return ask_about(client, kind, &(struct audio_address){.object = object}, NULL, 0, &opened,
                     sizeof opened);
}

static int32_t set_value(uint32_t client, AudioObjectID object, uint32_t selector, uint32_t scope,
                         const void *value, uint32_t size)
{
    return ask_about(client, AUDIO_MESSAGE_SET, &(struct audio_address){object, selector, scope, 0},
                     value, size, NULL, 0);
}

static void join(struct program *program, unsigned k, AudioObjectID device, uint32_t cycle,
                 bool trusted)
{
    *program = (struct program){.device = device, .k = k, .cycle = cycle};
    program->client = control_join(control, 100, trusted);
    CHECK(ask(program->client, AUDIO_MESSAGE_HELLO, 0) == 0, "hello");
    CHECK(set_value(program->client, device, kAudioDevicePropertyBufferFrameSize,
                    kAudioObjectPropertyScopeGlobal, &cycle, sizeof cycle) == 0,
          "its size");
    CHECK(ask(program->client, AUDIO_MESSAGE_OPEN, device) == 0, "open");
    uint32_t key;
    void *ring;
    size_t size;
    CHECK(control_shared(control, program->client, device, &key, &ring, &size) && key == k &&
              size == audio_ring_size(2, HUB_RING_FRAMES),
          "its memory");
    program->ring = audio_ring_at(ring, 2, HUB_RING_FRAMES);
}

static void start_program(struct program *program)
{
    CHECK(ask(program->client, AUDIO_MESSAGE_START, program->device) == 0, "start");
    program->plays = true;
    program->placed = false;
    program->first = 0;
    program->wake = now;
}

static void stop_program(struct program *program)
{
    CHECK(ask(program->client, AUDIO_MESSAGE_STOP, program->device) == 0, "stop");
    program->plays = false;
}

static float sample(uint32_t client, uint64_t frame, uint32_t channel)
{
    const uint32_t mixed = (uint32_t)(frame * 2654435761u + client * 40503u + channel * 977u);
    return (float)((int32_t)(mixed >> 20) - 2048) * 0x1p-15f;
}

static void turn_program(struct program *program)
{
    struct audio_line line;
    uint64_t from;
    if (!audio_clock_page_read(devices[program->k].page, &line) || !line.running ||
        !audio_ring_taken(&program->ring, &from)) {
        program->placed = false;
        program->wake = now + 1000000;
        return;
    }
    if (!program->placed || program->jumps != line.jumps) {
        program->next =
            audio_cycle_first(&line, now, program->placed ? 0 : from, program->cycle, SAFETY);
        program->first = program->next;
        program->jumps = line.jumps;
        program->placed = true;
    }
    program->wake = audio_cycle_wake(&line, program->next, program->cycle, SAFETY);
    if (program->wake <= now) {
        float samples[HUB_MOST_FRAMES * 2];
        for (uint32_t i = 0; i < program->cycle * 2; i++) {
            samples[i] = sample(program->client, program->next + i / 2, i % 2);
        }
        audio_ring_write(&program->ring, program->next, samples, program->cycle);
        program->next += program->cycle;
        program->wake = audio_cycle_wake(&line, program->next, program->cycle, SAFETY);
    }
}

// Turns the clock.
static void run(double seconds)
{
    const uint64_t end = now + (uint64_t)(seconds * 1e9);
    while (now < end) {
        for (unsigned p = 0; p < PROGRAMS; p++) {
            if (programs[p].plays && programs[p].wake <= now) {
                turn_program(&programs[p]);
            }
        }
        for (unsigned k = 0; k < CARDS; k++) {
            play(&devices[k]);
            if (devices[k].engine != NULL && devices[k].wake <= now) {
                turn_engine(&devices[k]);
            }
        }
        if (turn_at <= now) {
            turn_at = control_turn(control);
        }
        uint64_t next = turn_at < end ? turn_at : end;
        for (unsigned k = 0; k < CARDS; k++) {
            next = devices[k].engine != NULL && devices[k].wake < next ? devices[k].wake : next;
        }
        for (unsigned p = 0; p < PROGRAMS; p++) {
            next = programs[p].plays && programs[p].wake < next ? programs[p].wake : next;
        }
        now = next > now ? next : now + 1;
    }
    for (unsigned k = 0; k < CARDS; k++) {
        play(&devices[k]);
    }
}

static unsigned wrong(unsigned k, uint64_t from, uint64_t to, uint32_t mask, float factor)
{
    unsigned count = from >= to || to > HEARD;
    for (uint64_t frame = from; frame < to && frame < HEARD; frame++) {
        for (uint32_t c = 0; c < 2; c++) {
            float sum = 0;
            for (unsigned p = 0; p < PROGRAMS; p++) {
                sum += mask >> p & 1 ? sample(programs[p].client, frame, c) : 0;
            }
            count += fabsf(devices[k].heard[frame * 2 + c] - sum * factor) > 0x1p-23f;
        }
    }
    return count;
}

// ---- the checks

static void check_playing(void)
{
    begin();
    const AudioObjectID card = plug(0);
    CHECK(card != 0, "a card");
    join(&programs[0], 0, card, 512, true);
    run(0.1);
    CHECK(devices[0].starts == 0, "nobody plays, and the card stands");
    start_program(&programs[0]);
    const uint64_t asked = now;
    run(3);
    CHECK(devices[0].starts == 1 && wrong(0, programs[0].first, devices[0].played - 10, 1, 1) == 0,
          "%u wrong samples", wrong(0, programs[0].first, devices[0].played - 10, 1, 1));
    CHECK(programs[0].first < 2400, "first heard at frame %llu",
          (unsigned long long)programs[0].first);
    (void)asked;
    double rate = 0;
    struct audio_address address = {card, kAudioDevicePropertyActualSampleRate,
                                    kAudioObjectPropertyScopeGlobal, 0};
    ask_about(programs[0].client, AUDIO_MESSAGE_GET, &address, NULL, 0, &rate, sizeof rate);
    CHECK(fabs(rate / 48000 / 1.00007 - 1) < 1e-4, "the card's rate is %f", rate);

    // A second one with small buffers, and one that is not heard.
    join(&programs[1], 0, card, 64, true);
    join(&programs[2], 0, card, 256, false);
    start_program(&programs[1]);
    start_program(&programs[2]);
    run(0.5);
    const uint64_t both = devices[0].played;
    run(0.5);
    CHECK(wrong(0, both, devices[0].played - 10, 3, 1) == 0, "the two that are heard");
    control_trust(control, programs[2].client, true);
    run(0.1);
    const uint64_t all = devices[0].played;
    run(0.3);
    CHECK(wrong(0, all, devices[0].played - 10, 7, 1) == 0, "and all three");

    // Leaving without a word.
    control_leave(control, programs[1].client);
    programs[1].plays = false;
    run(0.2);
    CHECK(shared == 2, "its memory is given back");
    CHECK(programs[0].plays && atomic_load(&devices[0].engine->skipped) == 0, "no frame was late");
    stop_program(&programs[2]);
    stop_program(&programs[0]);
    run(0.5);
    CHECK(devices[0].plays, "the card runs on for a moment");
    run(1);
    CHECK(!devices[0].plays, "and then stands");
    start_program(&programs[0]);
    run(1);
    CHECK(devices[0].starts == 2 && wrong(0, programs[0].first, devices[0].played - 10, 1, 1) == 0,
          "it starts again");
}

static void check_changes(void)
{
    const AudioObjectID card = programs[0].device;
    const double rate = 44100;
    CHECK(set_value(programs[0].client, card, kAudioDevicePropertyNominalSampleRate,
                    kAudioObjectPropertyScopeGlobal, &rate, sizeof rate) == 0,
          "another rate");
    run(1);
    // It was in the middle of its sound, and comes back softly.
    CHECK(devices[0].rate == 44100 && devices[0].played < 45000 &&
              wrong(0, programs[0].first + AUDIO_TAIL, devices[0].played - 10, 1, 1) == 0,
          "it plays at the other rate");
    const float volume = 0.5f;
    CHECK(set_value(programs[0].client, card, kAudioDevicePropertyVolumeScalar,
                    kAudioObjectPropertyScopeOutput, &volume, sizeof volume) == 0,
          "the volume");
    run(0.1);
    const uint64_t from = devices[0].played;
    run(0.5);
    CHECK(wrong(0, from, devices[0].played - 10, 1, powf(10, -32.0f / 20)) == 0, "half the way");
    const uint32_t mono = 1;
    CHECK(set_value(programs[0].client, kAudioObjectSystemObject,
                    kAudioHardwarePropertyMixStereoToMono, kAudioObjectPropertyScopeGlobal, &mono,
                    sizeof mono) == 0,
          "mono");
    run(0.2);
    const float *heard = &devices[0].heard[(devices[0].played - 100) * 2];
    CHECK(heard[0] == heard[1], "both sides are the same");

    // Everything is there after a restart of the service, also the rate.
    CHECK(saves >= 3, "it was kept");
    programs[0].plays = programs[2].plays = false;
    control_end(control);
    CHECK(shared == 0 && pages == 0, "all memory was given back: %u, %u", shared, pages);
    begin();
    const AudioObjectID again = plug(0);
    CHECK(devices[0].rate == 44100, "the rate was kept");
    join(&programs[0], 0, again, 512, true);
    float kept = 0;
    struct audio_address address = {again, kAudioDevicePropertyVolumeScalar,
                                    kAudioObjectPropertyScopeOutput, 0};
    ask_about(programs[0].client, AUDIO_MESSAGE_GET, &address, NULL, 0, &kept, sizeof kept);
    CHECK(kept == 0.5f, "and the volume, %g", (double)kept);
    const float full = 1;
    set_value(programs[0].client, again, kAudioDevicePropertyVolumeScalar,
              kAudioObjectPropertyScopeOutput, &full, sizeof full);
    const uint32_t no = 0;
    set_value(programs[0].client, kAudioObjectSystemObject, kAudioHardwarePropertyMixStereoToMono,
              kAudioObjectPropertyScopeGlobal, &no, sizeof no);
}

static void check_standing_still(void)
{
    start_program(&programs[0]);
    run(1);
    // Once, and it goes on after a new start.
    const unsigned starts = devices[0].starts;
    devices[0].stuck = true;
    run(0.35);
    devices[0].stuck = false;
    run(1);
    CHECK(devices[0].starts == starts + 1 && devices[0].lost == 0, "started again");
    CHECK(wrong(0, programs[0].first + AUDIO_TAIL, devices[0].played - 10, 1, 1) == 0,
          "and as before");
    run(11);
    // For ever: it is started three times, and then given up.
    const unsigned before = told;
    devices[0].stuck = true;
    run(3);
    programs[0].plays = false;
    CHECK(devices[0].lost == 1 && devices[0].starts == starts + 4, "%u starts",
          devices[0].starts - starts);
    CHECK(told > before, "programs are told");
    CHECK(ask(programs[0].client, AUDIO_MESSAGE_START, programs[0].device) ==
              kAudioHardwareBadDeviceError,
          "it is not there any more");
    CHECK(shared == 0 && pages == 0, "its memory was given back");

    // A card that cannot start.
    const AudioObjectID card = plug(0);
    devices[0].refuses = true;
    CHECK(ask(programs[0].client, AUDIO_MESSAGE_OPEN, card) == 0, "open");
    CHECK(ask(programs[0].client, AUDIO_MESSAGE_START, card) == kAudioHardwareUnspecifiedError,
          "it does not start");
    devices[0].refuses = false;
    CHECK(ask(programs[0].client, AUDIO_MESSAGE_START, card) == 0, "now it does");
    run(0.1);
    control_unplug(control, 0);
    devices[0].plugged = false;
    run(0.1);
    CHECK(shared == 0 && pages == 0, "pulled out while it plays");
}

// Programs and cards that come and go in any order, and nothing is left at the end.
static void check_any_order(void)
{
    AudioObjectID ids[CARDS] = {plug(0), plug(1)};
    struct {
        bool there, open[CARDS];
        uint32_t client;
    } some[12] = {0};
    for (int step = 0; step < 4000; step++) {
        const unsigned p = any() % 12, k = any() % CARDS;
        switch (any() % 9) {
        case 0:
            if (!some[p].there) {
                some[p].client = control_join(control, (int32_t)p, any() % 4 != 0);
                some[p].there = true;
                ask(some[p].client, AUDIO_MESSAGE_HELLO, 0);
            }
            break;
        case 1:
            if (some[p].there && any() % 3 == 0) {
                control_leave(control, some[p].client);
                some[p].there = false;
            }
            break;
        case 2:
        case 3:
            if (some[p].there) {
                ask(some[p].client, AUDIO_MESSAGE_OPEN, ids[k]);
                ask(some[p].client, AUDIO_MESSAGE_START, ids[k]);
            }
            break;
        case 4:
            if (some[p].there) {
                ask(some[p].client, any() % 2 ? AUDIO_MESSAGE_STOP : AUDIO_MESSAGE_CLOSE, ids[k]);
            }
            break;
        case 5:
            if (any() % 20 == 0) {
                control_unplug(control, k);
                ids[k] = plug(k);
                CHECK(ids[k] != 0, "a card comes back");
            }
            break;
        case 6:
            if (some[p].there) {
                const uint32_t frames = any() % 5000;
                set_value(some[p].client, ids[k], kAudioDevicePropertyBufferFrameSize,
                          kAudioObjectPropertyScopeGlobal, &frames, sizeof frames);
            }
            break;
        case 7:
            if (some[p].there && any() % 10 == 0) {
                const double rate = any() % 2 ? 48000 : 96000;
                set_value(some[p].client, ids[k], kAudioDevicePropertyNominalSampleRate,
                          kAudioObjectPropertyScopeGlobal, &rate, sizeof rate);
            }
            break;
        default:
            run((double)(any() % 100) / 1000);
            break;
        }
    }
    CHECK(devices[0].lost + devices[1].lost == 0, "no card was given up");
    control_end(control);
    CHECK(shared == 0 && pages == 0 && devices[0].engine == NULL && devices[1].engine == NULL,
          "nothing is left: %u, %u", shared, pages);
}

static bool reads(const char *text)
{
    struct settings settings;
    return settings_read(&settings, text, strlen(text));
}

static void check_settings(void)
{
    static struct settings settings, other;
    memset(&settings, 0, sizeof settings);
    strcpy(settings.wished[0], "a \xc3\xa4 b");
    settings.mono = true;
    for (unsigned d = 0; d < SETTINGS_DEVICES + 5; d++) {
        struct settings_device one = {
            .rate = 48000 + d, .format = d, .volume = 0.25f, .mute = d & 1};
        snprintf(one.uid, sizeof one.uid, "device number %u", d);
        settings_keep(&settings, &one);
    }
    char text[SETTINGS_MOST];
    const size_t size = settings_write(&settings, text);
    CHECK(settings_read(&other, text, size) && memcmp(&other, &settings, sizeof other) == 0,
          "what was written is read");
    CHECK(settings.count == SETTINGS_DEVICES &&
              settings_find(&settings, "device number 0") == NULL &&
              settings_find(&settings, "device number 68")->rate == 48068,
          "the newest");
    struct settings_device bad = {.uid = "two\nlines", .rate = 1, .volume = 1};
    settings_keep(&settings, &bad);
    CHECK(settings_find(&settings, bad.uid) == NULL, "a UID that no line can have");

    CHECK(reads("coreaudiod 1\n") && !reads("") && !reads("coreaudiod 1") &&
              !reads("coreaudiod 2\n"),
          "the first line");
    CHECK(!reads("coreaudiod 1\noutput a\noutput b\n") && !reads("coreaudiod 1\nmono 2\n") &&
              !reads("coreaudiod 1\nmono 1 \n") && !reads("coreaudiod 1\nwhat\n") &&
              !reads("coreaudiod 1\noutput \n"),
          "lines that are not ours");
    CHECK(reads("coreaudiod 1\ndevice 1 0 0 0 a\n") && !reads("coreaudiod 1\ndevice 1 0 0 2 a\n") &&
              !reads("coreaudiod 1\ndevice 1 0 1000001 0 a\n") &&
              !reads("coreaudiod 1\ndevice 1234567890 0 0 0 a\n") &&
              !reads("coreaudiod 1\ndevice 1 0 0 0 a\ndevice 1 0 0 0 a\n"),
          "devices");
    for (unsigned turn = 0; turn < 20000; turn++) { // whatever the file is
        char broken[SETTINGS_MOST];
        memcpy(broken, text, size);
        const unsigned changes = 1 + any() % 3;
        for (unsigned c = 0; c < changes; c++) {
            broken[any() % 400] = any() % 3 ? "0 1\nad"[any() % 6] : (char)any();
        }
        char *exact = malloc(400);
        memcpy(exact, broken, 400);
        const size_t length = any() % 401;
        if (settings_read(&other, exact, length)) {
            char back[SETTINGS_MOST];
            static struct settings third;
            checks++;
            failures += !settings_read(&third, back, settings_write(&other, back)) ||
                        memcmp(&third, &other, sizeof other) != 0;
        }
        free(exact);
    }
}

int main(void)
{
    setvbuf(stdout, NULL, _IOLBF, 0);
    check_settings();
    check_playing();
    check_changes();
    check_standing_still();
    check_any_order();
    printf("coreaudiod_control: %lu checks, %lu failed\n", checks, failures);
    return failures != 0;
}
