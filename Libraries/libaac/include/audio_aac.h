// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The GRAPHYX Authors

// AAC, the "low complexity" kind: one packet after another, decoded into floats.

#ifndef AUDIO_AAC_H
#define AUDIO_AAC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define AUDIO_AAC_FRAMES 1024u // of a packet
#define AUDIO_AAC_CHANNELS 8u
#define AUDIO_AAC_LOW 2u // the number of this kind in ISO 14496-3, and in format flags

// What goes with every stream. A caller that has no cookie, as with ADTS, sets `object`, `rate` and
// `config` and calls audio_aac_complete.
struct audio_aac_info {
    uint32_t object;
    uint32_t rate;
    uint32_t config;   // ISO 14496-3, table 1.19; 0 when the cookie tells the channels one by one
    uint32_t channels; // in the order of the stream: front, side, back, with the middle one first
    // The stream also says how to add a second octave (SBR), and the rate that it has then. That is
    // not decoded yet: what comes out has `rate`.
    uint32_t whole_rate;
    uint8_t elements[AUDIO_AAC_CHANNELS]; // one channel (0), two (1) or the low one (3)
    uint8_t element_count;
};

// Reads the cookie: the descriptors of an MPEG-4 file, or what is in them (AudioSpecificConfig).
// False when it is broken, or of a kind that is not decoded.
bool audio_aac_read_info(const uint8_t *cookie, size_t count, struct audio_aac_info *info);
bool audio_aac_complete(struct audio_aac_info *info);

// A decoder in memory of the caller, aligned to 16 bytes.
struct audio_aac;
size_t audio_aac_size(const struct audio_aac_info *info);
struct audio_aac *audio_aac_init(void *memory, const struct audio_aac_info *info);
// Forgets the sound before, for a jump to another place.
void audio_aac_reset(struct audio_aac *aac);

// Decodes a packet into AUDIO_AAC_FRAMES frames with the channels side by side. Returns how many
// bytes were used: a packet of an ADTS file can hold several that follow one another. When it is
// damaged, `whole` is false, its frames fade out what was before, and all bytes count as used.
size_t audio_aac_decode(struct audio_aac *aac, const uint8_t *bytes, size_t count, float *samples,
                        bool *whole);

#endif
