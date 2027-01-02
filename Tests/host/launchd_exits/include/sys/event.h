/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef MODEL_EVENT_H
#define MODEL_EVENT_H

#include_next <sys/event.h>

#define EVFILT_READ (-1)
#define EVFILT_WRITE (-2)
#define EVFILT_PROC (-5)
#define EVFILT_SIGNAL (-6)
#define EVFILT_FS (-9)
#define EV_ONESHOT 0x0010
#define NOTE_EXIT 0x80000000u
#define NOTE_EXEC 0x20000000u

int kqueue(void);

#endif
