// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The world of a program that plays: the service's hub and mixers in the same process, and cards
// that play their rings. The suite turns the clock itself; with threads, it is the computer's.

#ifndef COREAUDIO_WORLD_H
#define COREAUDIO_WORLD_H

#include <CoreAudio/CoreAudio.h>
#include <stdbool.h>
#include <stdint.h>

#include "hub.h"
#include "mixer.h"

enum { PLUGS = 200, CARDS = 3, CARD_FRAMES = 4096, HEARD = 400000, WORLD_MARGIN = 48 };

struct card {
    bool there;
    AudioObjectID id;
    uint32_t channels;
    struct audio_line line;
    struct audio_clock_page *page; // a new one each time it is plugged in
    float ring[CARD_FRAMES * 4];
    struct mixer mixer;
    uint64_t service; // when its thread wakes
    uint64_t played;
    float *heard; // HEARD frames
    void *memory; // the ring of the program
    struct audio_ring program;
    bool plays; // the program does
};

extern struct hub world_hub;
extern struct card world_cards[CARDS];
extern bool world_off;    // there is no service
extern bool world_refuse; // it cannot open or start anything

void world_begin(void);
void world_end(void);
// The service ends, and another one has the same cards.
void world_restart(void);
// Cards 0 and 1 have two channels, 0 has a microphone too; 2 has streams of 2 and 1.
void world_plug(unsigned card);
void world_unplug(unsigned card);
// The service's thread for a card, and the card, up to now.
void world_turn(unsigned card, uint64_t now);

#endif
