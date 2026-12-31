// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Windows whose pixels are the patterns that Tests/boot/display/look.c finds again on the screen.
// P[0] has one that is as large as the display, and P[1] a small one in front of it. A line
// "display: look ..." says what must be seen until "display: next".

#ifndef SCENE_H
#define SCENE_H

#include "programs.h"

#define SCENE_MS 4000 // how long a picture stays, for the host to look

extern struct ws_rect scene_small; // where P[1]'s window is

struct ws_rect scene_size(void);    // of the display, as the server says; 0 by 0 for none
struct ws_rect scene_display(void); // the same, when there is one: it may come after the server
void scene_start(struct ws_rect screen); // both windows, with pictures 1 and 2
// A program's window shows a picture as the screen has it at that place.
void scene_paint(size_t program, uint32_t picture, struct ws_rect at);
void scene_stay(uint32_t milliseconds); // the programs go on meanwhile
// The screen has to have picture `picture`, and at scene_small `other`, 0 for none.
void scene_look(uint32_t picture, struct ws_rect screen, uint32_t other);
// Pictures 6 and 7 in turn, each for one frame, and then 1. Nobody may see a part of both.
// Returns how many there were.
uint32_t scene_flip(struct ws_rect screen, uint32_t milliseconds);

#endif
