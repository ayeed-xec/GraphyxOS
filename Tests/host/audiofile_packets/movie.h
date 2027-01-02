// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Makes small MPEG-4 files, atom by atom.

#ifndef AUDIOFILE_MOVIE_H
#define AUDIOFILE_MOVIE_H

#include "../audiofile_wav/memory.h"
#include "audio_packets.h"
#include "audio_text.h"
#include "parts.h"

struct movie {
    uint8_t bytes[6000];
    size_t at;
};

static void add(struct movie *m, uint64_t value, size_t bytes)
{
    if (m->at + bytes > sizeof m->bytes) {
        abort();
    }
    for (; bytes > 8; bytes--) {
        m->bytes[m->at++] = 0;
    }
    put_big(m->bytes + m->at, value, bytes);
    m->at += bytes;
}
static void add_text(struct movie *m, const char *text)
{
    while (*text != 0) {
        add(m, (uint8_t)*text++, 1);
    }
}
static size_t begin(struct movie *m, const char *name)
{
    add(m, 0, 4);
    add_text(m, name);
    return m->at - 8;
}
static void end(struct movie *m, size_t atom)
{
    put_big(m->bytes + atom, m->at - atom, 4);
}

// What a file is made with. The sizes are those of the packets, which hold 1, 1, 1, 2, 2 ... .
enum { PACKETS = 7 };
static const uint32_t sizes[PACKETS] = {3, 15, 1, 9, 12, 2, 5};

struct plan {
    const char *brand, *format; // "mp4a", "alac" or another one
    uint32_t stream;            // the kind of stream of mp4a
    uint32_t version;           // of the sound description
    uint32_t size_bits;         // 32, or 4, 8, 16 for the other table; 0 for one size of all
    bool wide;                  // numbers with 64 bits
    bool sound_first;           // mdat before moov
    bool edit, gapless, in_wave;
};

static void add_description(struct movie *m, const struct plan *plan)
{
    const size_t table = begin(m, "stsd");
    add(m, 0, 4);
    add(m, 1, 4);
    const size_t entry = begin(m, plan->format);
    add(m, 1, 8);
    add(m, plan->version, 2);
    add(m, 0, 6);
    add(m, plan->version == 2 ? 3 : 2, 2);
    add(m, 16, 2);
    add(m, 0, 4);
    add(m, plan->version == 2 ? 1 : 44100, 2);
    add(m, 0, 2);
    if (plan->version == 1) {
        add(m, 0, 16);
    }
    else if (plan->version == 2) {
        add(m, 72, 4);
        add(m, 0x40e5888000000000, 8); // 44100.0
        add(m, 2, 4);
        add(m, 0x7f000000, 4);
        add(m, 0, 16);
    }
    const size_t wave = plan->in_wave ? begin(m, "wave") : 0;
    if (strcmp(plan->format, "alac") == 0) {
        const size_t cookie = begin(m, "alac");
        add(m, 0, 4);
        add(m, 4096, 4);
        add(m, 0, 1);
        add(m, 24, 1);
        add(m, 0x280a0e, 3);
        add(m, 2, 1);
        add(m, 255, 2);
        add(m, 0, 8);
        add(m, 44100, 4);
        end(m, cookie);
    }
    else if (strcmp(plan->format, "mp4a") == 0) {
        const size_t cookie = begin(m, "esds");
        add(m, 0, 4);
        add(m, 3, 1);
        add(m, 0x808080, 3); // a size in four bytes
        add(m, 25, 1);
        add(m, 0, 2);
        add(m, 0, 1);
        add(m, 4, 1);
        add(m, 17, 1);
        add(m, plan->stream, 1);
        add(m, 0x15000000, 4);
        add(m, 0, 8);
        add(m, 5, 1);
        add(m, 2, 1);
        add(m, 0x1210, 2);
        add(m, 0x060102, 3);
        end(m, cookie);
    }
    if (wave != 0) {
        end(m, wave);
    }
    end(m, entry);
    end(m, table);
}

// The packets are in chunks of 2, 2, 1, 1 and 1, with a byte between the chunks that is in none.
static void add_sound(struct movie *m, const struct plan *plan, uint64_t places[5])
{
    const size_t data = begin(m, "mdat");
    for (uint32_t i = 0, chunk = 0; i < PACKETS; i++) {
        if (i == 0 || i == 2 || i >= 4) {
            add(m, 0xee, 1);
            places[chunk++] = m->at;
        }
        for (uint32_t k = 0; k < (plan->size_bits == 0 ? 4 : sizes[i]); k++) {
            add(m, i + 1, 1);
        }
    }
    end(m, data);
}

static void add_tag(struct movie *m, const char *name, uint32_t kind, const char *text)
{
    const size_t tag = begin(m, name), data = begin(m, "data");
    add(m, kind, 4);
    add(m, 0, 4);
    add_text(m, text);
    end(m, data);
    end(m, tag);
}

static void add_movie(struct movie *m, const struct plan *plan, const uint64_t places[5])
{
    const size_t movie = begin(m, "moov");
    size_t atom = begin(m, "mvhd");
    add(m, plan->wide ? 1 : 0, 1);
    add(m, 0, plan->wide ? 19 : 11);
    add(m, 44100, 4);
    add(m, 0, 80);
    end(m, atom);

    size_t track = begin(m, "trak"), media = begin(m, "mdia"); // a picture, which is passed over
    atom = begin(m, "hdlr");
    add(m, 0, 8);
    add_text(m, "vide");
    end(m, atom);
    end(m, media);
    end(m, track);

    track = begin(m, "trak");
    if (plan->edit) {
        const size_t edits = begin(m, "edts");
        atom = begin(m, "elst");
        add(m, plan->wide ? 1 : 0, 1);
        add(m, 0, 3);
        add(m, 1, 4);
        add(m, 4000, plan->wide ? 8 : 4);
        add(m, 2112, plan->wide ? 8 : 4);
        add(m, 0x10000, 4);
        end(m, atom);
        end(m, edits);
    }
    media = begin(m, "mdia");
    atom = begin(m, "mdhd");
    add(m, 0, 12);
    add(m, 44100, 4);
    add(m, 0, 8);
    end(m, atom);
    atom = begin(m, "hdlr");
    add(m, 0, 8);
    add_text(m, "soun");
    add(m, 0, 13);
    end(m, atom);
    const size_t information = begin(m, "minf"), table = begin(m, "stbl");
    add_description(m, plan);
    atom = begin(m, "stts"); // 6 packets of 1024 frames and one of 100
    add(m, 0, 4);
    add(m, 2, 4);
    add(m, 6, 4);
    add(m, 1024, 4);
    add(m, 1, 4);
    add(m, 100, 4);
    end(m, atom);
    atom = begin(m, "stsc");
    add(m, 0, 4);
    add(m, 2, 4);
    add(m, 1, 4);
    add(m, 2, 4);
    add(m, 1, 4);
    add(m, 3, 4);
    add(m, 1, 4);
    add(m, 1, 4);
    end(m, atom);
    atom = begin(m, plan->size_bits == 32 || plan->size_bits == 0 ? "stsz" : "stz2");
    add(m, 0, 4);
    add(m, plan->size_bits == 32 ? 0 : plan->size_bits == 0 ? 4 : plan->size_bits, 4);
    add(m, PACKETS, 4);
    for (uint32_t i = 0; i < PACKETS && plan->size_bits >= 8; i++) {
        add(m, sizes[i], plan->size_bits / 8);
    }
    for (uint32_t i = 0; i < PACKETS && plan->size_bits == 4; i += 2) {
        add(m, sizes[i] << 4 | (i + 1 < PACKETS ? sizes[i + 1] : 0), 1);
    }
    end(m, atom);
    atom = begin(m, plan->wide ? "co64" : "stco");
    add(m, 0, 4);
    add(m, 5, 4);
    for (uint32_t i = 0; i < 5; i++) {
        add(m, places[i], plan->wide ? 8 : 4);
    }
    end(m, atom);
    end(m, table);
    end(m, information);
    end(m, media);
    end(m, track);

    const size_t user = begin(m, "udta"), meta = begin(m, "meta");
    add(m, 0, 4);
    atom = begin(m, "ilst");
    add_tag(m, "\251nam", 1, "Song");
    add_tag(m, "trkn", 0, "1234");
    add_tag(m, "\251ART", 1, "J\303\274rg");
    if (plan->gapless) {
        const size_t own = begin(m, "----");
        size_t part = begin(m, "mean");
        add(m, 0, 4);
        add_text(m, "com.apple.iTunes");
        end(m, part);
        part = begin(m, "name");
        add(m, 0, 4);
        add_text(m, "iTunSMPB");
        end(m, part);
        part = begin(m, "data");
        add(m, 1, 4);
        add(m, 0, 4);
        add_text(m, " 00000000 00000840 000000E4 0000000000000F40 00000000 00000000");
        end(m, part);
        end(m, own);
    }
    end(m, atom);
    end(m, meta);
    end(m, user);
    end(m, movie);
}

static void make_movie(struct movie *m, const struct plan *plan)
{
    uint64_t places[5] = {0};
    m->at = 0;
    const size_t type = begin(m, "ftyp");
    add_text(m, plan->brand);
    add(m, 0, 4);
    add_text(m, "isom");
    end(m, type);
    if (plan->sound_first) {
        add_sound(m, plan, places);
        add_movie(m, plan, places);
        return;
    }
    // Made twice, as the places are known only once the size of the first part is.
    const size_t before = m->at;
    add_movie(m, plan, places);
    add_sound(m, plan, places);
    m->at = before;
    add_movie(m, plan, places);
    add_sound(m, plan, places);
}

#endif
