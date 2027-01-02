// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The texts of MP3 files: ID3v2.2 to 2.4 at the beginning (id3.org, "ID3 tag version 2.4.0"), and
// ID3v1 at the end when there are none.

#include "id3.h"

#include <string.h>

#include "parts.h"

enum {
    TAG_HEAD = 10,
    OLD_TAG = 128,

    // Of a tag
    TAG_STUFFED = 0x80, // a zero was put behind each byte of 255
    TAG_MORE = 0x40,    // another header follows; in version 2, the tag is compressed
};

static const struct word {
    const char *key;
    char code[5]; // since version 3
    char old[4];  // of version 2
} words[] = {
    {"title", "TIT2", "TT2"},         {"artist", "TPE1", "TP1"},
    {"album", "TALB", "TAL"},         {"comments", "COMM", "COM"},
    {"copyright", "TCOP", "TCR"},     {"recorded date", "TDRC", ""},
    {"year", "TYER", "TYE"},          {"genre", "TCON", "TCO"},
    {"track number", "TRCK", "TRK"},  {"encoding application", "TSSE", "TSS"},
    {"composer", "TCOM", "TCM"},      {"lyricist", "TEXT", "TXT"},
    {"ISRC", "TSRC", "TRC"},          {"tempo", "TBPM", "TBP"},
    {"key signature", "TKEY", "TKE"},
};

static uint32_t safe32(const uint8_t *p) // seven bits in each byte
{
    return (uint32_t)(p[0] & 127) << 21 | (uint32_t)(p[1] & 127) << 14 |
           (uint32_t)(p[2] & 127) << 7 | (p[3] & 127);
}

uint64_t audio_id3_size(const struct audio_file *file, uint64_t place)
{
    uint8_t h[TAG_HEAD];
    if (!audio_get(file, place, h, sizeof h) || memcmp(h, "ID3", 3) != 0 || h[3] == 0xff ||
        h[4] == 0xff || ((h[6] | h[7] | h[8] | h[9]) & 0x80) != 0) {
        return 0;
    }
    return (uint64_t)safe32(h + 6) + ((h[5] & 0x10) != 0 ? 2 * TAG_HEAD : TAG_HEAD);
}

// Reads byte by byte, and leaves out those that were put in.
struct reader {
    const struct audio_file *file;
    uint64_t place, end;
    bool stuffed, after255;
    uint64_t from;
    uint32_t filled;
    uint8_t bytes[256];
};

static bool fill(struct reader *r)
{
    const uint64_t left = r->end - r->place;
    r->from = r->place;
    r->filled = left < sizeof r->bytes ? (uint32_t)left : (uint32_t)sizeof r->bytes;
    return r->filled > 0 && audio_get(r->file, r->place, r->bytes, r->filled);
}

static bool next_byte(struct reader *r, uint8_t *byte)
{
    for (;;) {
        if (r->place >= r->end || (r->place >= r->from + r->filled && !fill(r))) {
            r->filled = 0;
            return false;
        }
        *byte = r->bytes[r->place++ - r->from];
        const bool put_in = r->stuffed && r->after255 && *byte == 0;
        r->after255 = *byte == 0xff;
        if (!put_in) {
            return true;
        }
    }
}

static bool next_bytes(struct reader *r, uint8_t *bytes, size_t count)
{
    for (size_t i = 0; i < count; i++) {
        if (!next_byte(r, &bytes[i])) {
            return false;
        }
    }
    return true;
}

static struct reader read_from(const struct audio_file *file, uint64_t place, uint64_t end,
                               bool stuffed)
{
    return (struct reader){
        .file = file, .place = place, .end = end, .stuffed = stuffed, .from = place};
}

// Goes on to the end of a text, or of the frame. `bytes` are those in the file.
static uint32_t read_text(struct reader *r, enum audio_coding coding, uint64_t *place)
{
    const size_t width = coding == AUDIO_UTF16 || coding == AUDIO_UTF16_BIG ? 2 : 1;
    uint8_t unit[2] = {0};
    *place = r->place;
    uint64_t end = r->place;
    while (next_bytes(r, unit, width) && (unit[0] | unit[1]) != 0) {
        end = r->place;
    }
    return (uint32_t)(end - *place);
}

// What the walk knows of a tag.
enum { VERSION = 7, STUFFED = 8 };

// Enters the next tag, whose frames are then the chunk.
static bool enter_tag(const struct audio_file *file, struct audio_walk *walk)
{
    for (;;) {
        // Its end is the beginning of the next one.
        const uint64_t place = walk->chunk.place + walk->chunk.bytes + walk->left;
        const uint64_t size = audio_id3_size(file, place);
        uint8_t h[TAG_HEAD], more[4];
        if (place >= file->tags.bytes || size == 0 || !audio_get(file, place, h, sizeof h)) {
            return false;
        }
        const bool footed = (h[5] & 0x10) != 0;
        const uint64_t end = place + size;
        walk->left = footed ? TAG_HEAD : 0;
        walk->chunk.place = place + TAG_HEAD;
        walk->chunk.bytes = end - walk->left - walk->chunk.place;
        walk->chunk.id = h[3] | ((h[5] & TAG_STUFFED) != 0 ? STUFFED : 0);
        walk->at = 0;
        if (end > file->tags.bytes) {
            return false;
        }
        if (h[3] < 2 || h[3] > 4 || (h[3] == 2 && (h[5] & TAG_MORE) != 0)) {
            continue;
        }
        if ((h[5] & TAG_MORE) != 0) {
            struct reader r = read_from(file, walk->chunk.place, end, walk->chunk.id > VERSION);
            if (!next_bytes(&r, more, sizeof more)) {
                continue;
            }
            const uint64_t bytes = h[3] == 4 ? safe32(more) : (uint64_t)big32(more) + 4;
            if (bytes < 4 || bytes > walk->chunk.bytes) {
                continue;
            }
            walk->at = bytes;
        }
        return true;
    }
}

struct frame {
    uint32_t code;
    uint64_t place, end;
    bool stuffed;
    bool readable;
};

static bool next_frame(const struct audio_file *file, struct audio_walk *walk, struct frame *frame)
{
    const uint32_t version = walk->chunk.id & VERSION;
    const bool stuffed = (walk->chunk.id & STUFFED) != 0;
    const uint64_t end = walk->chunk.place + walk->chunk.bytes;
    uint8_t h[10] = {0};
    // Before version 4 the headers are stuffed too, and sizes do not count what was put in.
    struct reader r = read_from(file, walk->chunk.place + walk->at, end, stuffed && version < 4);
    if (!next_bytes(&r, h, version == 2 ? 6 : 10) || h[0] == 0) { // the rest is empty
        return false;
    }
    uint64_t size;
    if (version == 2) {
        frame->code = AUDIO_CODE(0, h[0], h[1], h[2]);
        size = big32(h + 2) & 0xffffff;
    }
    else {
        frame->code = big32(h);
        size = big32(h + 4);
        // Some programs wrote plain numbers in version 4.
        size = version == 4 && (size & 0x80808080) == 0 ? safe32(h + 4) : size;
    }
    const uint8_t flags = version == 2 ? 0 : h[9];
    frame->stuffed = stuffed;
    frame->place = r.place;
    if (r.stuffed) {
        uint8_t byte;
        for (uint64_t i = 0; i < size; i++) {
            if (!next_byte(&r, &byte)) {
                return false;
            }
        }
        frame->end = r.place;
        // A zero behind the last byte is one that was put in.
        if (r.after255 && r.place < end && audio_get(file, r.place, &byte, 1) && byte == 0) {
            frame->end++;
        }
    }
    else {
        if (size > end - r.place) {
            return false;
        }
        frame->end = r.place + size;
    }
    walk->at = frame->end - walk->chunk.place;

    const uint32_t before = version == 3   ? (flags & 0x20) != 0
                            : version == 4 ? ((flags & 0x40) != 0) + ((flags & 1) != 0 ? 4u : 0)
                                           : 0;
    frame->stuffed = version == 4 ? stuffed || (flags & 2) != 0 : stuffed;
    frame->readable = version == 3   ? (flags & 0xc0) == 0
                      : version == 4 ? (flags & 0x0c) == 0
                                     : true;
    if (frame->end - frame->place < before) {
        frame->readable = false;
    }
    else {
        frame->place += before;
    }
    return true;
}

static bool read_frame(const struct audio_file *file, const struct frame *frame, bool old,
                       struct audio_text *text)
{
    static const enum audio_coding codings[4] = {AUDIO_LATIN1, AUDIO_UTF16, AUDIO_UTF16_BIG,
                                                 AUDIO_UTF8};
    const bool comment =
        frame->code == (old ? AUDIO_CODE(0, 'C', 'O', 'M') : AUDIO_CODE('C', 'O', 'M', 'M'));
    const bool own =
        frame->code == (old ? AUDIO_CODE(0, 'T', 'X', 'X') : AUDIO_CODE('T', 'X', 'X', 'X'));
    const uint32_t first = frame->code >> (old ? 16 : 24);
    struct reader r = read_from(file, frame->place, frame->end, frame->stuffed);
    uint8_t coding, language[3];
    if (!frame->readable || (first != 'T' && !comment) || !next_byte(&r, &coding) || coding > 3 ||
        (comment && !next_bytes(&r, language, sizeof language))) {
        return false;
    }
    text->code = frame->code;
    text->coding = codings[coding];
    text->stuffed = frame->stuffed;
    if (comment || own) {
        text->name_bytes = read_text(&r, text->coding, &text->name_place);
        if (comment && text->name_bytes == 2 && text->coding == AUDIO_UTF16) {
            text->name_bytes = 0; // only the mark that says which byte is first
        }
        if (text->name_bytes > AUDIO_NAME_MOST) {
            return false;
        }
    }
    text->bytes = read_text(&r, text->coding, &text->place);
    for (size_t i = 0; i < sizeof words / sizeof *words && !own && text->name_bytes == 0; i++) {
        const uint8_t *code = (const uint8_t *)words[i].code;
        const uint8_t *short_code = (const uint8_t *)words[i].old;
        if (frame->code ==
            (old ? AUDIO_CODE(0, short_code[0], short_code[1], short_code[2]) : big32(code))) {
            text->key = words[i].key;
        }
    }
    return true;
}

// Fields of one size, filled up with zeros or spaces.
static bool next_old(const struct audio_file *file, struct audio_text *text)
{
    static const struct {
        const char *key;
        uint8_t at, bytes;
    } fields[] = {{"title", 3, 30},
                  {"artist", 33, 30},
                  {"album", 63, 30},
                  {"year", 93, 4},
                  {"comments", 97, 30}};
    struct audio_walk *walk = &text->walk;
    uint8_t tag[OLD_TAG];
    if (file->size < OLD_TAG || !audio_get(file, file->size - OLD_TAG, tag, sizeof tag) ||
        memcmp(tag, "TAG", 3) != 0) {
        return false;
    }
    while (walk->at < sizeof fields / sizeof *fields) {
        const size_t i = (size_t)walk->at++;
        const uint8_t *zero = memchr(tag + fields[i].at, 0, fields[i].bytes);
        uint32_t bytes =
            zero != NULL ? (uint32_t)(zero - tag) - fields[i].at : (uint32_t)fields[i].bytes;
        while (bytes > 0 && tag[fields[i].at + bytes - 1] == ' ') {
            bytes--;
        }
        if (bytes > 0) {
            text->key = fields[i].key;
            text->place = file->size - OLD_TAG + fields[i].at;
            text->bytes = bytes;
            text->coding = AUDIO_LATIN1;
            return true;
        }
    }
    return false;
}

bool audio_id3_next(const struct audio_file *file, struct audio_text *text)
{
    enum { NOTHING_YET, FOUND, OLD };
    struct audio_walk *walk = &text->walk;
    if (walk->state == OLD) {
        return next_old(file, text);
    }
    for (;;) {
        struct frame frame;
        if (walk->chunk.place == 0 || !next_frame(file, walk, &frame)) {
            if (!enter_tag(file, walk)) {
                break;
            }
            continue;
        }
        if (frame.end - frame.place > AUDIO_TEXT_MOST - walk->total) {
            continue; // a picture, or no text that anybody reads
        }
        *text = (struct audio_text){.walk = *walk};
        if (read_frame(file, &frame, (walk->chunk.id & VERSION) == 2, text)) {
            walk->total += (uint32_t)(frame.end - frame.place);
            walk->state = FOUND;
            return true;
        }
    }
    *text = (struct audio_text){.walk = {.state = OLD, .at = walk->state == FOUND ? OLD_TAG : 0}};
    return next_old(file, text);
}
