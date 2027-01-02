// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// libFuzzer plays programs that send anything to the service, while cards come and go. The input is
// a list of steps. After each of them the hub and the world outside have to agree.

#include "world.h"

#include <stdio.h>
#include <stdlib.h>

#define HAVE(condition)                                                                            \
    do {                                                                                           \
        if (!(condition)) {                                                                        \
            fprintf(stderr, "line %d: %s\n", __LINE__, #condition);                                \
            abort();                                                                               \
        }                                                                                          \
    } while (0)

int LLVMFuzzerTestOneInput(const uint8_t *bytes, size_t size);

static struct world world;

static uint8_t take(const uint8_t **bytes, size_t *size)
{
    if (*size == 0) {
        return 0;
    }
    (*size)--;
    return *(*bytes)++;
}

static uint32_t take_word(const uint8_t **bytes, size_t *size)
{
    uint32_t word = 0;
    for (int i = 0; i < 4; i++) {
        word = word << 8 | take(bytes, size);
    }
    return word;
}

static void agree(void)
{
    const struct hub *hub = &world.hub;
    HAVE(world.wrong == 0);
    for (size_t d = 0; d < HUB_DEVICES; d++) {
        const struct hub_device *device = &hub->devices[d];
        uint32_t running = 0;
        for (uint32_t c = 0; c < 8; c++) {
            const struct hub_client *client = &hub->clients[c];
            if (!client->there) {
                continue;
            }
            HAVE(device->there || (!client->open[d] && !client->running[d]));
            HAVE(!client->running[d] || client->open[d]);
            if (device->there) {
                HAVE(client->open[d] == world.open[c][device->key]);
                HAVE(client->running[d] == world.running[c][device->key]);
                HAVE(!client->running[d] || device->hog == 0 || device->hog == c + 1);
                running += client->running[d];
            }
        }
        if (device->there) {
            HAVE(device->running == running);
            HAVE(device->hog == 0 || hub->clients[device->hog - 1].there);
            HAVE(device->scalar >= 0 && device->scalar <= 1);
            HAVE(device->format < device->info.format_count);
        }
    }
}

// A whole message of good form, with what the input says in it: the way in for everything behind
// the first check.
static size_t good_message(const uint8_t **bytes, size_t *size, uint64_t *to)
{
    static const uint32_t scopes[] = {'glob', 'outp', 'inpt', 0};
    static const uint32_t words[] = {
        'clas', 'dOut', 'dIn ', 'sOut', 'uidd', 'stmo', 'dev#', 'ownd', 'nsrt', 'oink', 'fsiz',
        'slay', 'srnd', 'volm', 'vold', 'v2db', 'db2v', 'mute', 'sfmt', 'pft ', 'pfta', 'sfma',
        'pft#', 'sfm#', 'lcsv', 'lcdv', 'lcsd', 'lcds', 'bcvl', 'lnam', 'uid ', 'stm#'};
    uint8_t qualifier[64], value[64];
    const uint8_t choice = take(bytes, size);
    struct audio_message head = {.kind = choice % AUDIO_MESSAGE_KINDS,
                                 .room = take(bytes, size) * 8u,
                                 .qualifier_size = choice & 0x80 ? take(bytes, size) % 64 : 0,
                                 .value_size = take(bytes, size) % 64};
    // 1 is the system; then come the numbers of the devices, and one behind them.
    const uint8_t object = take(bytes, size) % 48;
    head.address.object = object == 0 ? 1 : world.hub.devices[object / 12].id + object % 12;
    head.address.selector = words[take(bytes, size) % 32];
    head.address.scope = scopes[take(bytes, size) % 4];
    head.address.element = take(bytes, size) / 128;
    for (size_t i = 0; i < 64; i++) {
        qualifier[i] = i < head.qualifier_size ? take(bytes, size) : 0;
        value[i] = i < head.value_size ? take(bytes, size) : 0;
    }
    return audio_message_write(to, &head, qualifier, value);
}

int LLVMFuzzerTestOneInput(const uint8_t *bytes, size_t size)
{
    static uint64_t message[AUDIO_MESSAGE_MOST / 8], answer[AUDIO_MESSAGE_MOST / 8];
    world_init(&world);
    const struct hub_device_info first = world_card("first", true);
    HAVE(hub_device_add(&world.hub, 1, &first, 48000, 0) != 0);
    while (size > 0) {
        const uint8_t step = take(&bytes, &size);
        const uint32_t c = step >> 5;
        struct hub_client *client = &world.hub.clients[c];
        switch (step & 15) {
        case 0: {
            const uint32_t new = hub_client_add(&world.hub, (int32_t)c, step & 16);
            if (new >= 8) { // no more than these
                hub_client_remove(&world.hub, new);
            }
            break;
        }
        case 1:
            if (client->there) {
                hub_client_remove(&world.hub, c);
            }
            break;
        case 2: {
            char uid[] = "card 0";
            uid[5] = (char)('0' + c);
            struct hub_device_info info = world_card(uid, step & 16);
            if (take(&bytes, &size) == 0) { // a card that says anything
                uint8_t *all = (uint8_t *)&info;
                const size_t count = take(&bytes, &size);
                for (size_t i = 0; i < count; i++) {
                    const size_t place = take_word(&bytes, &size) % sizeof info;
                    if (place < offsetof(struct hub_device_info, hidden)) {
                        all[place] = take(&bytes, &size);
                    }
                }
            }
            hub_device_add(&world.hub, 1 + c, &info, 44100, step & 1);
            break;
        }
        case 3:
            hub_device_remove(&world.hub, 1 + c);
            break;
        case 4:
            hub_device_rate(&world.hub, 1 + c, step & 16 ? 96000 : 44100);
            break;
        case 5:
            world.refuse = step & 16;
            break;
        case 6:
            if (client->there) {
                hub_client_trust(&world.hub, c, step & 16);
            }
            break;
        default: {
            if (!client->there) {
                break;
            }
            size_t sent;
            if (step & 8) {
                sent = good_message(&bytes, &size, message);
            }
            else {
                sent = take(&bytes, &size);
                sent = sent < size ? sent : size;
                memcpy(message, bytes, sent);
                bytes += sent;
                size -= sent;
            }
            const size_t came = hub_answer(&world.hub, c, message, sent, answer);
            if (came == 0) { // the service lets such a program go
                hub_client_remove(&world.hub, c);
                break;
            }
            struct audio_message asked, head;
            const void *qualifier, *value;
            memcpy(&asked, message, sizeof asked);
            HAVE(audio_message_read(answer, came, &head, &qualifier, &value));
            HAVE(head.turn == asked.turn && head.kind == asked.kind);
            HAVE(head.kind != AUDIO_MESSAGE_GET || head.value_size <= asked.room);
        }
        }
        agree();
    }
    return 0;
}

#ifdef SEEDS
int main(int count, char **names)
{
    (void)count;
    // Programs that come, say hello and ask for something.
    for (unsigned k = 0; k < 64; k++) {
        char path[4096];
        snprintf(path, sizeof path, "%s/%u", names[1], k);
        FILE *file = fopen(path, "wb");
        if (file == NULL) {
            return 1;
        }
        const uint8_t bytes[] = {0x10,
                                 0x08,
                                 1,
                                 0,
                                 0,
                                 1,
                                 0,
                                 0,
                                 0,
                                 0x08,
                                 5,
                                 255,
                                 0,
                                 1,
                                 0,
                                 0,
                                 0,
                                 0x08,
                                 8,
                                 255,
                                 0,
                                 1,
                                 0,
                                 0,
                                 0,
                                 0x08,
                                 (uint8_t)(2 + k % 4),
                                 255,
                                 4,
                                 (uint8_t)(1 + k % 12),
                                 (uint8_t)(k % 32),
                                 (uint8_t)(k % 3),
                                 0,
                                 0,
                                 0,
                                 0,
                                 63};
        fwrite(bytes, 1, sizeof bytes, file);
        fclose(file);
    }
    return 0;
}
#endif
