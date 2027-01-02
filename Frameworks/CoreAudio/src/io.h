// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The callbacks of this program, and the thread for each device that calls them.

#ifndef IO_H
#define IO_H

#include <CoreAudio/CoreAudio.h>
#include <stdbool.h>
#include <stdint.h>

// The program asked for buffers of another size.
void io_frames_changed(AudioObjectID device);
// A device may be gone: this one, or with kAudioObjectUnknown any of them.
void io_look_after(AudioObjectID device);
// A device whose callbacks needed too long since it was last asked for, or kAudioObjectUnknown.
AudioObjectID io_overloaded(void);

// Whether anything of this program is heard.
void io_set_audible(bool audible);
bool io_audible(void);

// Which streams a callback uses: `on` has a number for each stream of that way.
OSStatus io_usage(AudioObjectID device, AudioDeviceIOProcID proc, bool input, bool set,
                  UInt32 count, UInt32 *on);

// The service was restarted: what plays goes on with the new one.
void io_renew(void);

// Stops everything and gives the streams back.
void io_unload(void);

// What the thread of a device does when it is woken at `now`. Returns when to wake it again.
struct io_device;
struct io_device *io_device(AudioObjectID device); // one that was started before, or NULL
uint64_t io_turn(struct io_device *device, uint64_t now);

#endif
