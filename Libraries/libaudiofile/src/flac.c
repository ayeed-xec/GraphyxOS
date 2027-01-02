// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// FLAC files: the blocks of metadata, which are its chunks here, and the way through the blocks of
// samples, also where some of them are damaged.

#include "flac.h"

#include <string.h>

#include "audio_text.h"
#include "parts.h"

enum {
    MARK = 4,       // "fLaC"
    HEAD = 4,       // of a block of metadata: its type and its size
    READ = 1 << 16, // bytes, besides one whole block of samples
    SMALLEST = 10,  // bytes of a block: a header, one channel of one value, a checksum
    ALIGNMENT = 64,
};

static bool recognise(struct audio_file *file, const uint8_t *head, size_t count)
{
    file->type = AUDIO_FILE_FLAC;
    return count >= MARK && big32(head) == AUDIO_CODE('f', 'L', 'a', 'C');
}

// The name of a chunk is the number of its type. There are none behind the samples.
static bool chunk_at(const struct audio_file *file, uint64_t place, struct audio_chunk *chunk)
{
    uint8_t head[HEAD];
    if ((file->data.place != 0 && place >= file->data.place) ||
        !audio_get(file, place, head, sizeof head)) {
        return false;
    }
    *chunk = (struct audio_chunk){head[0] & 0x7f, place + HEAD, big32(head) & 0xffffff};
    return true;
}

static size_t chunk_head(const struct audio_file *file, uint32_t id, uint64_t bytes, uint8_t *head)
{
    (void)file;
    put_big(head, bytes, HEAD);
    head[0] = (uint8_t)id;
    return HEAD;
}

static bool read_info(const struct audio_file *file, struct audio_flac_info *info)
{
    uint8_t bytes[HEAD + AUDIO_FLAC_INFO];
    return audio_get(file, MARK, bytes, sizeof bytes) &&
           (big32(bytes) & 0x7fffffff) == AUDIO_FLAC_INFO &&
           audio_flac_read_info(bytes + HEAD, info);
}

// Another layout is in a comment: the mask of a WAV file, in hexadecimal (RFC 9639, 8.6.2).
static void read_mask(struct audio_file *file)
{
    static const char name[] = "WAVEFORMATEXTENSIBLE_CHANNEL_MASK=0x";
    enum { NAME = sizeof name - 1 };
    struct audio_text text = {0};
    while (audio_file_next_text(file, &text)) {
        char found[NAME + 8];
        const uint64_t digits = (uint64_t)text.name_bytes + text.bytes - (NAME - 1);
        if (text.name_bytes != NAME - 3 || digits == 0 || digits > 8 ||
            !audio_get(file, text.name_place, found, NAME + (size_t)digits) ||
            memcmp(found, name, NAME) != 0) {
            continue;
        }
        uint32_t mask = 0;
        bool good = true;
        for (size_t i = NAME; i < NAME + digits; i++) {
            const char c = found[i], low = (char)(c | 32);
            good = good && ((c >= '0' && c <= '9') || (low >= 'a' && low <= 'f'));
            mask = mask << 4 | (uint32_t)(c <= '9' ? c - '0' : low - 'a' + 10);
        }
        if (good && (uint32_t)__builtin_popcount(mask) == file->description.channels_per_frame) {
            audio_read_mask(file, mask);
        }
        return;
    }
}

static enum audio_file_error open(struct audio_file *file)
{
    struct audio_flac_info info;
    if (!read_info(file, &info)) {
        return AUDIO_FILE_INVALID;
    }
    file->first_chunk = MARK;
    uint64_t place = MARK;
    bool last = false;
    for (uint32_t count = 0; !last; count++) {
        uint8_t first;
        struct audio_chunk chunk;
        if (count == AUDIO_FILE_CHUNKS || !audio_get(file, place, &first, 1) ||
            !chunk_at(file, place, &chunk) || chunk.bytes > file->size - chunk.place) {
            return AUDIO_FILE_INVALID;
        }
        last = first >> 7;
        place = chunk.place + chunk.bytes;
    }
    file->holder = file->data = (struct audio_chunk){AUDIO_FILE_FLAC, place, file->size - place};
    file->end = file->size;

    // The flags say how many bits the samples had, as they do for Apple Lossless.
    file->description = (struct audio_description){
        .sample_rate = info.rate,
        .format_id = AUDIO_ID_FLAC,
        .format_flags = info.bits == 16   ? 1
                        : info.bits == 20 ? 2
                        : info.bits == 24 ? 3
                        : info.bits == 32 ? 4
                                          : 0,
        .frames_per_packet = info.least_block == info.most_block ? info.most_block : 0,
        .channels_per_frame = info.channels,
    };
    static const uint8_t labels[AUDIO_FLAC_CHANNELS][AUDIO_FLAC_CHANNELS] = {
        {AUDIO_LABEL_MONO},
        {1, 2},
        {1, 2, 3},
        {1, 2, 5, 6},
        {1, 2, 3, 5, 6},
        {1, 2, 3, 4, 5, 6},
        {1, 2, 3, 4, AUDIO_LABEL_CENTER_SURROUND, AUDIO_LABEL_LEFT_DIRECT,
         AUDIO_LABEL_RIGHT_DIRECT},
        {1, 2, 3, 4, 5, 6, AUDIO_LABEL_LEFT_DIRECT, AUDIO_LABEL_RIGHT_DIRECT},
    };
    uint32_t wide[AUDIO_FLAC_CHANNELS];
    for (uint32_t i = 0; i < info.channels; i++) {
        wide[i] = labels[info.channels - 1][i];
    }
    file->has_layout = audio_layout_from_labels(&file->layout, wide, info.channels);
    read_mask(file);
    return AUDIO_FILE_OK;
}

static enum audio_file_error refuse(struct audio_file *file)
{
    (void)file;
    return AUDIO_FILE_BAD_FORMAT;
}

const struct audio_kind audio_kind_flac = {
    .recognise = recognise,
    .open = open,
    .create = refuse,
    .finish = refuse,
    .chunk_at = chunk_at,
    .chunk_head = chunk_head,
    .align = 1,
    .most = 0, // nothing can be added
};

struct audio_flac {
    const struct audio_file *file;
    struct audio_flac_info info;
    size_t most; // bytes that a block can have
    size_t space;
    uint8_t *buffer;
    uint64_t place; // in the file, of the first byte in the buffer
    size_t filled;
    size_t at; // of the next block, in the buffer
    int32_t *work;
    int32_t *samples;
    int32_t *silence;

    bool counted;  // blocks say which frame is their first
    bool started;  // `base` is known
    uint64_t base; // the first frame of the file by that count; not 0 in a piece of a longer one
    uint64_t next; // the frame that comes next
    uint64_t want; // nothing before this frame is returned
    uint64_t gap;  // frames of silence before the block that is held
    bool held;     // `samples` has a block that was not returned yet
    uint32_t held_frames;
};

struct sizes {
    size_t most, space, work, samples, all;
};

static size_t round_up(size_t bytes)
{
    return (bytes + ALIGNMENT - 1) / ALIGNMENT * ALIGNMENT;
}

static struct sizes sizes_of(const struct audio_flac_info *info)
{
    struct sizes s;
    // Plain samples, and for each channel a byte and the number of bits that are zero. A block that
    // is longer than that is an error of its writer, unless the file says so.
    const size_t plain =
        18 + info->channels * (6 + ((size_t)info->most_block * (info->bits + 1) + 7) / 8);
    s.most = plain > info->most_bytes ? plain : info->most_bytes;
    s.space = s.most + READ;
    s.work = audio_flac_work(info) * sizeof(int32_t);
    s.samples = (size_t)info->most_block * info->channels * sizeof(int32_t);
    s.all = round_up(sizeof(struct audio_flac)) + round_up(s.space) + round_up(s.work) +
            2 * round_up(s.samples);
    return s;
}

size_t audio_flac_size(const struct audio_file *file)
{
    struct audio_flac_info info;
    return file->type == AUDIO_FILE_FLAC && read_info(file, &info) ? sizes_of(&info).all : 0;
}

struct audio_flac *audio_flac_init(void *memory, const struct audio_file *file)
{
    struct audio_flac *f = memory;
    *f = (struct audio_flac){.file = file, .place = file->data.place};
    if (!read_info(file, &f->info)) {
        return NULL;
    }
    const struct sizes s = sizes_of(&f->info);
    f->most = s.most;
    f->space = s.space;
    f->counted = f->info.least_block == f->info.most_block;
    uint8_t *next = (uint8_t *)memory + round_up(sizeof *f);
    f->buffer = next;
    next += round_up(s.space);
    f->work = (int32_t *)(void *)next;
    next += round_up(s.work);
    f->samples = (int32_t *)(void *)next;
    next += round_up(s.samples);
    f->silence = (int32_t *)(void *)next;
    memset(f->silence, 0, s.samples);
    return f;
}

static uint64_t end_of(const struct audio_flac *f)
{
    return f->file->data.place + f->file->data.bytes;
}

static void go_to(struct audio_flac *f, uint64_t place)
{
    f->place = place;
    f->filled = f->at = 0;
    f->held = false;
    f->gap = 0;
}

// Reads on until a whole block is there, or the end of the file.
static bool fill(struct audio_flac *f)
{
    const uint64_t left = end_of(f) - f->place - f->filled;
    if (f->filled - f->at >= f->most || left == 0) {
        return true;
    }
    memmove(f->buffer, f->buffer + f->at, f->filled - f->at);
    f->place += f->at;
    f->filled -= f->at;
    f->at = 0;
    const size_t room = f->space - f->filled;
    const size_t count = left < room ? (size_t)left : room;
    if (!audio_get(f->file, f->place + f->filled, f->buffer + f->filled, count)) {
        return false;
    }
    f->filled += count;
    return true;
}

static enum audio_flac_result decode(struct audio_flac *f, struct audio_flac_block *block)
{
    return audio_flac_decode(&f->info, f->buffer + f->at, f->filled - f->at, f->work, f->samples,
                             block);
}

// The first frame of a block by its own count. False when it does not tell: files of varying
// blocks from before there was a mark for them.
static bool first_of(const struct audio_flac *f, const struct audio_flac_block *block,
                     uint64_t *first)
{
    if (!block->counts_frames && !f->counted) {
        return false;
    }
    *first = block->counts_frames ? block->number : block->number * f->info.most_block;
    return true;
}

// Goes to the next block that is whole, which may be here, and begins before `stop`. `found` is
// false when there is none.
static enum audio_file_error find(struct audio_flac *f, uint64_t stop,
                                  struct audio_flac_block *block, bool *found)
{
    *found = false;
    for (;;) {
        if (!fill(f)) {
            return AUDIO_FILE_READ_FAILED;
        }
        if (f->at == f->filled || f->place + f->at >= stop) {
            return AUDIO_FILE_OK;
        }
        const uint8_t *here = f->buffer + f->at;
        const uint8_t *mark = memchr(here, 0xff, f->filled - f->at);
        if (mark != here) {
            f->at = mark != NULL ? (size_t)(mark - f->buffer) : f->filled;
            continue;
        }
        if (decode(f, block) == AUDIO_FLAC_OK) {
            *found = true;
            return AUDIO_FILE_OK;
        }
        f->at++;
    }
}

// Decodes the first block of the file, to know from where it counts.
static enum audio_file_error start(struct audio_flac *f)
{
    struct audio_flac_block block;
    if (f->started) {
        return AUDIO_FILE_OK;
    }
    if (!fill(f)) {
        return AUDIO_FILE_READ_FAILED;
    }
    uint64_t first;
    if (decode(f, &block) == AUDIO_FLAC_OK && first_of(f, &block, &first)) {
        f->base = first;
    }
    f->started = true;
    return AUDIO_FILE_OK;
}

// Decodes the next block and puts it behind the gap, if there is one. `held` stays false at the end
// of the file, and `damaged` tells whether something was passed over.
static enum audio_file_error hold(struct audio_flac *f, bool *damaged)
{
    struct audio_flac_block block;
    uint64_t skipped = 0;
    *damaged = false;
    for (;;) {
        const uint64_t from = f->place + f->at;
        bool found;
        const enum audio_file_error error = find(f, UINT64_MAX, &block, &found);
        if (error != AUDIO_FILE_OK) {
            return error;
        }
        const uint64_t passed = f->place + f->at - from;
        skipped += passed;
        *damaged = *damaged || passed > 0;
        if (!found) {
            return AUDIO_FILE_OK;
        }
        uint64_t first;
        const bool told = first_of(f, &block, &first) && first >= f->base;
        const uint64_t place = told ? first - f->base : 0;
        // A block of an earlier time behind damage is a piece of something else.
        if (*damaged && told && place < f->next) {
            f->at += block.bytes;
            skipped += block.bytes;
            continue;
        }
        f->at += block.bytes;
        f->held = true;
        f->held_frames = block.frames;
        if (told && place > f->next) {
            const uint64_t gap = place - f->next;
            const uint64_t most = f->info.frames != 0
                                      ? f->info.frames
                                      : f->next + (skipped / SMALLEST + 1) * f->info.most_block;
            if (place <= most) {
                f->gap = gap;
                *damaged = true;
            }
        }
        return AUDIO_FILE_OK;
    }
}

enum audio_file_error audio_flac_next(struct audio_flac *f, struct audio_flac_part *part)
{
    *part = (struct audio_flac_part){.first = f->next};
    enum audio_file_error error = start(f);
    bool damaged = false;
    while (error == AUDIO_FILE_OK) {
        if (!f->held) {
            error = hold(f, &damaged);
            if (error != AUDIO_FILE_OK || !f->held) {
                part->damaged = damaged;
                break;
            }
        }
        const bool silent = f->gap > 0;
        const int32_t *samples = silent ? f->silence : f->samples;
        uint64_t frames = silent ? f->gap : f->held_frames;
        uint64_t pass = f->want > f->next ? f->want - f->next : 0;
        pass = pass < frames ? pass : frames;
        f->next += pass;
        frames -= pass;
        if (silent) {
            frames = frames < f->info.most_block ? frames : f->info.most_block;
            f->gap -= pass + frames;
        }
        else {
            samples += pass * f->info.channels;
            f->held = false;
        }
        if (frames > 0) {
            *part = (struct audio_flac_part){samples, (uint32_t)frames, f->next, silent};
            f->next += frames;
            break;
        }
    }
    return error;
}

enum audio_file_error audio_flac_seek(struct audio_flac *f, uint64_t frame)
{
    go_to(f, f->file->data.place);
    f->next = 0;
    f->want = frame;
    const enum audio_file_error error = start(f);
    if (error != AUDIO_FILE_OK) {
        return error;
    }
    // Blocks that begin in the later half of what is left say on which side the frame is.
    uint64_t low = f->file->data.place, high = end_of(f);
    while (high - low > f->space) {
        const uint64_t middle = low + (high - low) / 2;
        struct audio_flac_block block;
        bool found;
        uint64_t first;
        go_to(f, middle);
        const enum audio_file_error failed = find(f, high, &block, &found);
        if (failed != AUDIO_FILE_OK) {
            return failed;
        }
        if (found && !first_of(f, &block, &first)) {
            break; // it has to be looked for from the beginning
        }
        if (found && first >= f->base && first - f->base <= frame) {
            low = f->place + f->at;
            f->next = first - f->base;
        }
        else {
            high = middle;
        }
    }
    go_to(f, low);
    return AUDIO_FILE_OK;
}
