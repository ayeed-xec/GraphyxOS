// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "audio_text.h"

#include <math.h>
#include <string.h>

#include "id3.h"
#include "parts.h"

enum {
    // WAV: a LIST chunk begins with what it is a list of.
    ID_LIST = AUDIO_CODE('L', 'I', 'S', 'T'),
    ID_INFO = AUDIO_CODE('I', 'N', 'F', 'O'),
    ID_ADTL = AUDIO_CODE('a', 'd', 't', 'l'),
    ID_LABEL = AUDIO_CODE('l', 'a', 'b', 'l'),
    ID_CUE = AUDIO_CODE('c', 'u', 'e', ' '),
    ID_DATA = AUDIO_CODE('d', 'a', 't', 'a'),
    ID_JUNK = AUDIO_CODE('J', 'U', 'N', 'K'),
    // AIFF
    ID_MARK = AUDIO_CODE('M', 'A', 'R', 'K'),
    ID_FILLER = AUDIO_CODE('F', 'L', 'L', 'R'),
    // CAF
    ID_CAF_INFO = AUDIO_CODE('i', 'n', 'f', 'o'),
    ID_CAF_MARK = AUDIO_CODE('m', 'a', 'r', 'k'),
    ID_CAF_STRINGS = AUDIO_CODE('s', 't', 'r', 'g'),
    ID_CAF_REGION = AUDIO_CODE('r', 'e', 'g', 'n'),
    ID_CAF_INSTRUMENT = AUDIO_CODE('i', 'n', 's', 't'),
    ID_CAF_FREE = AUDIO_CODE('f', 'r', 'e', 'e'),
    // FLAC
    BLOCK_COMMENT = 4,

    CUE = 24,
    CAF_MARKER = 28,
    CAF_STRING = 12,
};

enum family { WAVE, AIFF, CAF, FLAC, MPEG4, TAGGED, NO_FAMILY };

static enum family family_of(uint32_t type)
{
    switch (type) {
    case AUDIO_FILE_WAVE:
    case AUDIO_FILE_RF64:
    case AUDIO_FILE_BW64:
        return WAVE;
    case AUDIO_FILE_AIFF:
    case AUDIO_FILE_AIFC:
        return AIFF;
    case AUDIO_FILE_CAF:
        return CAF;
    case AUDIO_FILE_FLAC:
        return FLAC;
    case AUDIO_FILE_MPEG4:
    case AUDIO_FILE_M4A:
    case AUDIO_FILE_M4B:
        return MPEG4;
    case AUDIO_FILE_MP1:
    case AUDIO_FILE_MP2:
    case AUDIO_FILE_MP3:
    case AUDIO_FILE_ADTS:
        return TAGGED;
    default:
        return NO_FAMILY;
    }
}

// The words of CAF files, and what the others have for them.
static const struct word {
    const char *key;
    uint32_t wave, aiff;
    const char *vorbis;
    uint32_t mpeg4;
} words[] = {
    {"title", AUDIO_CODE('I', 'N', 'A', 'M'), AUDIO_CODE('N', 'A', 'M', 'E'), "TITLE",
     AUDIO_CODE(0xa9, 'n', 'a', 'm')},
    {"artist", AUDIO_CODE('I', 'A', 'R', 'T'), AUDIO_CODE('A', 'U', 'T', 'H'), "ARTIST",
     AUDIO_CODE(0xa9, 'A', 'R', 'T')},
    {"album", AUDIO_CODE('I', 'P', 'R', 'D'), 0, "ALBUM", AUDIO_CODE(0xa9, 'a', 'l', 'b')},
    {"comments", AUDIO_CODE('I', 'C', 'M', 'T'), AUDIO_CODE('A', 'N', 'N', 'O'), "COMMENT",
     AUDIO_CODE(0xa9, 'c', 'm', 't')},
    {"copyright", AUDIO_CODE('I', 'C', 'O', 'P'), AUDIO_CODE('(', 'c', ')', ' '), "COPYRIGHT",
     AUDIO_CODE('c', 'p', 'r', 't')},
    {"recorded date", AUDIO_CODE('I', 'C', 'R', 'D'), 0, "DATE", AUDIO_CODE(0xa9, 'd', 'a', 'y')},
    {"genre", AUDIO_CODE('I', 'G', 'N', 'R'), 0, "GENRE", AUDIO_CODE(0xa9, 'g', 'e', 'n')},
    {"track number", AUDIO_CODE('I', 'T', 'R', 'K'), 0, "TRACKNUMBER", 0},
    {"encoding application", AUDIO_CODE('I', 'S', 'F', 'T'), 0, "ENCODER",
     AUDIO_CODE(0xa9, 't', 'o', 'o')},
    {"composer", 0, 0, "COMPOSER", AUDIO_CODE(0xa9, 'w', 'r', 't')},
    {"lyricist", 0, 0, "LYRICIST", 0},
    {"comments", 0, 0, "DESCRIPTION", 0},
    {"ISRC", 0, 0, "ISRC", 0},
    {"year", 0, 0, NULL, 0},
    {"tempo", 0, 0, NULL, 0},
    {"key signature", 0, 0, NULL, 0},
    {"time signature", 0, 0, NULL, 0},
    {"source encoder", 0, 0, NULL, 0},
    {"nominal bit rate", 0, 0, NULL, 0},
    {"channel layout", 0, 0, NULL, 0},
};
#define WORDS (sizeof words / sizeof *words)

static bool same_letters(const char *a, const char *b) // but for their case, as Vorbis has it
{
    for (; *a != 0 && *b != 0; a++, b++) {
        const char x = *a >= 'a' && *a <= 'z' ? (char)(*a - 32) : *a;
        const char y = *b >= 'a' && *b <= 'z' ? (char)(*b - 32) : *b;
        if (x != y) {
            return false;
        }
    }
    return *a == *b;
}

static uint32_t code_of(const struct word *word, enum family family)
{
    return family == WAVE    ? word->wave
           : family == AIFF  ? word->aiff
           : family == MPEG4 ? word->mpeg4
                             : 0;
}

static const char *key_of_code(uint32_t code, enum family family)
{
    for (size_t i = 0; i < WORDS; i++) {
        if (code != 0 && code_of(&words[i], family) == code) {
            return words[i].key;
        }
    }
    return NULL;
}

static const char *key_of_name(const struct audio_file *file, uint64_t place, uint32_t bytes)
{
    char name[32];
    if (bytes >= sizeof name || !audio_get(file, place, name, bytes)) {
        return NULL;
    }
    name[bytes] = 0;
    if (memchr(name, 0, bytes) != NULL) {
        return NULL;
    }
    for (size_t i = 0; i < WORDS; i++) {
        if (file->type == AUDIO_FILE_FLAC
                ? words[i].vorbis != NULL && same_letters(words[i].vorbis, name)
                : strcmp(words[i].key, name) == 0) {
            return words[i].key;
        }
    }
    return NULL;
}

// Goes on to the next chunk with this name, and for a LIST chunk of this list.
static bool next_chunk(const struct audio_file *file, struct audio_walk *walk, uint32_t id,
                       uint32_t list)
{
    while (audio_file_next_chunk(file, &walk->chunk)) {
        uint8_t kind[4];
        if (walk->chunk.id != id) {
            continue;
        }
        if (list == 0) {
            return true;
        }
        if (walk->chunk.bytes >= 4 && audio_get(file, walk->chunk.place, kind, 4) &&
            big32(kind) == list) {
            return true;
        }
    }
    return false;
}

static uint64_t rest_of(const struct audio_walk *walk)
{
    return walk->chunk.bytes - walk->at;
}

// Takes `count` bytes of the chunk.
static bool take(const struct audio_file *file, struct audio_walk *walk, void *bytes, size_t count)
{
    if (rest_of(walk) < count || !audio_get(file, walk->chunk.place + walk->at, bytes, count)) {
        return false;
    }
    walk->at += count;
    return true;
}

// The length of a text that ends with a zero or after `most` bytes. False when the file could not
// be read or has more text than we look at.
static bool measure(const struct audio_file *file, struct audio_walk *walk, uint64_t place,
                    uint64_t most, uint32_t *bytes, bool *ended)
{
    uint8_t piece[256];
    *ended = false;
    for (uint64_t done = 0;;) {
        const uint64_t left = most - done;
        const size_t some = left < sizeof piece ? (size_t)left : sizeof piece;
        if (some > AUDIO_TEXT_MOST - walk->total ||
            (some > 0 && !audio_get(file, place + done, piece, some))) {
            return false;
        }
        const uint8_t *zero = some > 0 ? memchr(piece, 0, some) : NULL;
        const size_t used = zero != NULL ? (size_t)(zero - piece) : some;
        walk->total += (uint32_t)used;
        done += used;
        if (zero != NULL || done == most) {
            *ended = zero != NULL;
            *bytes = (uint32_t)done;
            return true;
        }
    }
}

// The next piece in a LIST chunk: a code, a size, and that many bytes, with one more if it is odd.
static bool next_piece(const struct audio_file *file, struct audio_walk *walk, uint32_t list,
                       struct audio_chunk *piece)
{
    for (;;) {
        uint8_t head[8];
        if (walk->at != 0 && rest_of(walk) >= sizeof head && take(file, walk, head, sizeof head)) {
            *piece =
                (struct audio_chunk){big32(head), walk->chunk.place + walk->at, little32(head + 4)};
            if (piece->bytes <= rest_of(walk)) {
                walk->at += piece->bytes;
                walk->at += (piece->bytes & 1) != 0 && rest_of(walk) > 0;
                return true;
            }
        }
        if (!next_chunk(file, walk, ID_LIST, list)) {
            return false;
        }
        walk->at = 4;
    }
}

static bool next_wave_text(const struct audio_file *file, struct audio_text *text)
{
    struct audio_chunk piece;
    bool ended;
    if (!next_piece(file, &text->walk, ID_INFO, &piece)) {
        return false;
    }
    text->code = piece.id;
    text->key = key_of_code(piece.id, WAVE);
    text->place = piece.place;
    return measure(file, &text->walk, piece.place, piece.bytes, &text->bytes, &ended);
}

static bool next_aiff_text(const struct audio_file *file, struct audio_text *text)
{
    while (audio_file_next_chunk(file, &text->walk.chunk)) {
        const struct audio_chunk *chunk = &text->walk.chunk;
        text->key = key_of_code(chunk->id, AIFF);
        if (text->key != NULL) {
            bool ended;
            text->code = chunk->id;
            text->place = chunk->place;
            return measure(file, &text->walk, chunk->place, chunk->bytes, &text->bytes, &ended);
        }
    }
    return false;
}

static bool next_caf_text(const struct audio_file *file, struct audio_text *text)
{
    struct audio_walk *walk = &text->walk;
    while (walk->left == 0) {
        uint8_t count[4];
        walk->at = 0;
        if (!next_chunk(file, walk, ID_CAF_INFO, 0)) {
            return false;
        }
        if (take(file, walk, count, sizeof count)) {
            walk->left = big32(count);
        }
    }
    walk->left--;
    bool ended;
    text->name_place = walk->chunk.place + walk->at;
    if (!measure(file, walk, text->name_place, rest_of(walk), &text->name_bytes, &ended) ||
        !ended) {
        return false;
    }
    walk->at += text->name_bytes + 1;
    text->key = key_of_name(file, text->name_place, text->name_bytes);
    text->place = walk->chunk.place + walk->at;
    if (!measure(file, walk, text->place, rest_of(walk), &text->bytes, &ended) || !ended) {
        return false;
    }
    walk->at += text->bytes + 1;
    return true;
}

// RFC 9639, 8.6. The sizes in these blocks are little-endian, unlike all others of the format.
static bool next_flac_text(const struct audio_file *file, struct audio_text *text)
{
    struct audio_walk *walk = &text->walk;
    uint8_t size[4];
    while (walk->left == 0) {
        walk->at = 0;
        if (!next_chunk(file, walk, BLOCK_COMMENT, 0)) {
            return false;
        }
        if (take(file, walk, size, sizeof size) && little32(size) <= rest_of(walk)) { // the writer
            walk->at += little32(size);
            walk->left = take(file, walk, size, sizeof size) ? little32(size) : 0;
        }
    }
    walk->left--;
    if (!take(file, walk, size, sizeof size) || little32(size) > rest_of(walk) ||
        little32(size) > AUDIO_TEXT_MOST - walk->total) {
        return false;
    }
    const uint32_t bytes = little32(size);
    const uint64_t place = walk->chunk.place + walk->at;
    walk->at += bytes;
    walk->total += bytes;

    char name[AUDIO_NAME_MOST + 1];
    const size_t some = bytes < sizeof name ? bytes : sizeof name;
    if (some > 0 && !audio_get(file, place, name, some)) {
        return false;
    }
    const char *equals = some > 0 ? memchr(name, '=', some) : NULL;
    text->name_place = place;
    text->name_bytes = equals != NULL ? (uint32_t)(equals - name) : 0;
    text->key = key_of_name(file, place, text->name_bytes);
    text->place = place + text->name_bytes + (equals != NULL);
    text->bytes = bytes - text->name_bytes - (equals != NULL);
    return true;
}

// Every text is an atom, and its letters are in another one inside it, behind what kind of data
// they are and a language. Numbers and pictures are left out. A text of a program has the name
// ----, and its own name inside.
static bool next_mpeg4_text(const struct audio_file *file, struct audio_text *text)
{
    enum { HEAD = 8, IS_UTF8 = 1 };
    struct audio_walk *walk = &text->walk;
    const uint64_t end = file->tags.place + file->tags.bytes;
    struct audio_chunk atom, part;
    while (walk->left++ < AUDIO_FILE_CHUNKS &&
           audio_atom_at(file, file->tags.place + walk->at, end, &atom)) {
        uint8_t kind[4];
        walk->at = atom.place + atom.bytes - file->tags.place;
        if (!audio_atom_find(file, &atom, 0, AUDIO_CODE('d', 'a', 't', 'a'), &part) ||
            part.bytes < HEAD || !audio_get(file, part.place, kind, sizeof kind) ||
            big32(kind) != IS_UTF8) {
            continue;
        }
        if (part.bytes - HEAD > AUDIO_TEXT_MOST - walk->total) {
            return false;
        }
        text->code = atom.id;
        text->key = key_of_code(atom.id, MPEG4);
        text->place = part.place + HEAD;
        text->bytes = (uint32_t)(part.bytes - HEAD);
        walk->total += text->bytes;
        if (atom.id == AUDIO_CODE('-', '-', '-', '-') &&
            audio_atom_find(file, &atom, 0, AUDIO_CODE('n', 'a', 'm', 'e'), &part) &&
            part.bytes >= 4 && part.bytes - 4 <= AUDIO_NAME_MOST) {
            text->name_place = part.place + 4;
            text->name_bytes = (uint32_t)(part.bytes - 4);
        }
        return true;
    }
    return false;
}

bool audio_file_next_text(const struct audio_file *file, struct audio_text *text)
{
    *text = (struct audio_text){.walk = text->walk};
    switch (family_of(file->type)) {
    case WAVE:
        return next_wave_text(file, text);
    case AIFF:
        return next_aiff_text(file, text);
    case CAF:
        text->coding = AUDIO_UTF8;
        return next_caf_text(file, text);
    case FLAC:
        text->coding = AUDIO_UTF8;
        return next_flac_text(file, text);
    case MPEG4:
        text->coding = AUDIO_UTF8;
        return next_mpeg4_text(file, text);
    case TAGGED:
        return audio_id3_next(file, text);
    default:
        return false;
    }
}

// Enters the next chunk with markers once the last one is through.
static bool enter(const struct audio_file *file, struct audio_walk *walk, uint32_t id, size_t head,
                  enum family family)
{
    while (walk->left == 0) {
        uint8_t h[8];
        walk->at = 0;
        if (!next_chunk(file, walk, id, 0)) {
            return false;
        }
        if (take(file, walk, h, head)) { // the count comes last
            walk->left = family == WAVE   ? little32(h)
                         : family == AIFF ? (uint32_t)(h[0] << 8 | h[1])
                                          : big32(h + head - 4);
        }
    }
    walk->left--;
    return true;
}

// One of an AIFF file, whose name comes right behind it: a byte with its length, and the letters,
// with one more byte if that makes an odd number.
static bool next_aiff_marker(const struct audio_file *file, struct audio_walk *walk,
                             struct audio_marker *marker, struct audio_label *label)
{
    uint8_t m[7];
    if (!enter(file, walk, ID_MARK, 2, AIFF) || !take(file, walk, m, sizeof m) ||
        m[6] > rest_of(walk) || m[6] > AUDIO_TEXT_MOST - walk->total) {
        return false;
    }
    marker->id = marker->label = label->id = (uint32_t)(m[0] << 8 | m[1]);
    marker->frame = big32(m + 2);
    label->place = walk->chunk.place + walk->at;
    label->bytes = m[6];
    walk->total += m[6];
    walk->at += m[6];
    walk->at += (m[6] & 1) == 0 && rest_of(walk) > 0;
    return true;
}

bool audio_file_next_marker(const struct audio_file *file, struct audio_marker *marker)
{
    *marker = (struct audio_marker){.walk = marker->walk};
    struct audio_walk *walk = &marker->walk;
    struct audio_label label;
    uint8_t m[CAF_MARKER];
    uint64_t bits;
    switch (family_of(file->type)) {
    case WAVE:
        if (!enter(file, walk, ID_CUE, 4, WAVE) || !take(file, walk, m, CUE)) {
            return false;
        }
        marker->id = marker->label = little32(m);
        marker->frame = little32(m + 20);
        return true;
    case AIFF:
        return next_aiff_marker(file, walk, marker, &label);
    case CAF:
        do {
            if (!enter(file, walk, ID_CAF_MARK, 8, CAF) || !take(file, walk, m, CAF_MARKER)) {
                return false;
            }
            bits = (uint64_t)big32(m + 4) << 32 | big32(m + 8);
            memcpy(&marker->frame, &bits, sizeof bits);
        } while (!(marker->frame >= 0) || isinf(marker->frame)); // these mark nothing
        marker->type = big32(m);
        marker->id = marker->label = big32(m + 12);
        marker->channel = big32(m + 24);
        return true;
    default:
        return false;
    }
}

bool audio_file_next_label(const struct audio_file *file, struct audio_label *label)
{
    *label = (struct audio_label){.walk = label->walk};
    struct audio_walk *walk = &label->walk;
    struct audio_marker marker;
    struct audio_chunk piece;
    uint8_t bytes[CAF_STRING];
    bool ended;
    switch (family_of(file->type)) {
    case WAVE:
        do {
            if (!next_piece(file, walk, ID_ADTL, &piece)) {
                return false;
            }
        } while (piece.id != ID_LABEL || piece.bytes < 4);
        if (!audio_get(file, piece.place, bytes, 4)) {
            return false;
        }
        label->id = little32(bytes);
        label->place = piece.place + 4;
        return measure(file, walk, label->place, piece.bytes - 4, &label->bytes, &ended);
    case AIFF:
        return next_aiff_marker(file, walk, &marker, label);
    case CAF: {
        label->coding = AUDIO_UTF8;
        if (!enter(file, walk, ID_CAF_STRINGS, 4, CAF) || !take(file, walk, bytes, CAF_STRING)) {
            return false;
        }
        label->id = big32(bytes);
        // The letters begin behind the last entry.
        const uint64_t letters = walk->at + (uint64_t)walk->left * CAF_STRING;
        const uint64_t at = (uint64_t)big32(bytes + 4) << 32 | big32(bytes + 8);
        if (letters > walk->chunk.bytes || at > walk->chunk.bytes - letters) {
            return false;
        }
        label->place = walk->chunk.place + letters + at;
        return measure(file, walk, label->place, walk->chunk.bytes - letters - at, &label->bytes,
                       &ended);
    }
    default:
        return false;
    }
}

bool audio_file_copy(const struct audio_file *file, uint64_t place, void *bytes, size_t count)
{
    return count == 0 || audio_get(file, place, bytes, count);
}

// A chunk of `bytes` bytes that is written piece by piece.
struct pen {
    struct audio_file *file;
    uint64_t at;
    bool good;
};

static void put(struct pen *pen, const void *bytes, size_t count)
{
    pen->good = pen->good && (count == 0 || audio_put(pen->file, pen->at, bytes, count));
    pen->at += count;
}
static void put_little32(struct pen *pen, uint32_t value)
{
    uint8_t bytes[4];
    put_little(bytes, value, 4);
    put(pen, bytes, 4);
}
static void put_big32(struct pen *pen, uint32_t value)
{
    uint8_t bytes[4];
    put_big(bytes, value, 4);
    put(pen, bytes, 4);
}

static enum audio_file_error begin(struct pen *pen, struct audio_file *file, uint32_t id,
                                   uint64_t bytes)
{
    *pen = (struct pen){.file = file, .good = true};
    return audio_chunk_begin(file, id, bytes, &pen->at);
}

static enum audio_file_error end(struct pen *pen)
{
    if (!pen->good) {
        return AUDIO_FILE_WRITE_FAILED;
    }
    audio_chunk_end(pen->file, pen->at);
    return AUDIO_FILE_OK;
}

static uint64_t even(uint64_t bytes)
{
    return bytes + (bytes & 1);
}

// Whether a chunk is one of the texts, or else one of the markers.
static bool is_old(const struct audio_file *file, const struct audio_chunk *chunk, bool texts)
{
    uint8_t list[4];
    switch (family_of(file->type)) {
    case WAVE:
        if (chunk->id == ID_CUE) {
            return !texts;
        }
        return chunk->id == ID_LIST && chunk->bytes >= 4 &&
               audio_get(file, chunk->place, list, 4) && big32(list) == (texts ? ID_INFO : ID_ADTL);
    case AIFF:
        return texts ? key_of_code(chunk->id, AIFF) != NULL : chunk->id == ID_MARK;
    default:
        return texts ? chunk->id == ID_CAF_INFO
                     : chunk->id == ID_CAF_MARK || chunk->id == ID_CAF_STRINGS;
    }
}

// The old ones become room that is not used, after the new ones are there.
static enum audio_file_error retire(struct audio_file *file, uint64_t stop, bool texts)
{
    const enum family family = family_of(file->type);
    const uint32_t free_id = family == WAVE ? ID_JUNK : family == AIFF ? ID_FILLER : ID_CAF_FREE;
    struct audio_chunk chunk = {0};
    while (audio_file_next_chunk(file, &chunk) && chunk.place < stop) {
        uint8_t id[4];
        put_big(id, free_id, 4);
        if (is_old(file, &chunk, texts) &&
            !audio_put(file, chunk.place - (family == CAF ? 12 : 8), id, 4)) {
            return AUDIO_FILE_WRITE_FAILED;
        }
    }
    return AUDIO_FILE_OK;
}

static const struct word *word_of(const char *key, enum family family)
{
    for (size_t i = 0; i < WORDS; i++) {
        if (strcmp(words[i].key, key) == 0 && code_of(&words[i], family) != 0) {
            return &words[i];
        }
    }
    return NULL;
}

bool audio_file_holds_text(uint32_t type, const char *key)
{
    const enum family family = family_of(type);
    const size_t length = strlen(key);
    return length > 0 && length <= AUDIO_NAME_MOST &&
           (family == CAF || word_of(key, family) != NULL);
}

enum audio_file_error audio_file_set_texts(struct audio_file *file,
                                           const struct audio_text_item *items, size_t count)
{
    const enum family family = family_of(file->type);
    if (family >= FLAC) {
        return AUDIO_FILE_BAD_FORMAT;
    }
    uint64_t bytes = 4, total = 0; // the count, or what the list is one of
    for (size_t i = 0; i < count; i++) {
        if (!audio_file_holds_text(file->type, items[i].key)) {
            return AUDIO_FILE_BAD_FORMAT;
        }
        const size_t key = strlen(items[i].key), text = strlen(items[i].text);
        total += family == CAF ? (uint64_t)key + text : text;
        bytes += family == CAF ? (uint64_t)key + text + 2 : 8 + even((uint64_t)text + 1);
        if (total > AUDIO_TEXT_MOST) {
            return AUDIO_FILE_FULL;
        }
    }

    const uint64_t stop = file->end;
    struct pen pen;
    enum audio_file_error error = AUDIO_FILE_OK;
    if (family == AIFF) { // a chunk for each
        for (size_t i = 0; i < count && error == AUDIO_FILE_OK; i++) {
            error = audio_file_add_chunk(file, word_of(items[i].key, AIFF)->aiff, items[i].text,
                                         strlen(items[i].text));
        }
    }
    else if (count > 0) {
        error = begin(&pen, file, family == WAVE ? ID_LIST : ID_CAF_INFO, bytes);
        if (error != AUDIO_FILE_OK) {
            return error;
        }
        put_big32(&pen, family == WAVE ? ID_INFO : (uint32_t)count);
        for (size_t i = 0; i < count; i++) {
            const size_t size = strlen(items[i].text) + 1;
            if (family == WAVE) {
                put_big32(&pen, word_of(items[i].key, WAVE)->wave);
                put_little32(&pen, (uint32_t)size);
                put(&pen, items[i].text, size);
                put(&pen, "", size & 1);
            }
            else {
                put(&pen, items[i].key, strlen(items[i].key) + 1);
                put(&pen, items[i].text, size);
            }
        }
        error = end(&pen);
    }
    return error == AUDIO_FILE_OK ? retire(file, stop, true) : error;
}

static size_t name_length(const struct audio_marker_item *item)
{
    return item->name != NULL ? strlen(item->name) : 0;
}

static enum audio_file_error write_wave_markers(struct audio_file *file,
                                                const struct audio_marker_item *items, size_t count,
                                                uint64_t labels)
{
    struct pen pen;
    enum audio_file_error error = begin(&pen, file, ID_CUE, 4 + (uint64_t)count * CUE);
    if (error != AUDIO_FILE_OK) {
        return error;
    }
    put_little32(&pen, (uint32_t)count);
    for (size_t i = 0; i < count; i++) {
        put_little32(&pen, items[i].id);
        put_little32(&pen, (uint32_t)items[i].frame);
        put_big32(&pen, ID_DATA);
        put_little32(&pen, 0);
        put_little32(&pen, 0);
        put_little32(&pen, (uint32_t)items[i].frame);
    }
    error = end(&pen);
    if (error != AUDIO_FILE_OK || labels == 0) {
        return error;
    }
    error = begin(&pen, file, ID_LIST, 4 + labels);
    if (error != AUDIO_FILE_OK) {
        return error;
    }
    put_big32(&pen, ID_ADTL);
    for (size_t i = 0; i < count; i++) {
        const size_t size = name_length(&items[i]) + 1;
        if (size > 1) {
            put_big32(&pen, ID_LABEL);
            put_little32(&pen, (uint32_t)(4 + size));
            put_little32(&pen, items[i].id);
            put(&pen, items[i].name, size);
            put(&pen, "", size & 1);
        }
    }
    return end(&pen);
}

static enum audio_file_error write_aiff_markers(struct audio_file *file,
                                                const struct audio_marker_item *items, size_t count,
                                                uint64_t bytes)
{
    struct pen pen;
    const enum audio_file_error error = begin(&pen, file, ID_MARK, 2 + bytes);
    if (error != AUDIO_FILE_OK) {
        return error;
    }
    uint8_t m[7];
    put_big(m, count, 2);
    put(&pen, m, 2);
    for (size_t i = 0; i < count; i++) {
        const size_t size = name_length(&items[i]);
        put_big(m, items[i].id, 2);
        put_big(m + 2, (uint32_t)items[i].frame, 4);
        m[6] = (uint8_t)size;
        put(&pen, m, 7);
        put(&pen, items[i].name, size);
        put(&pen, "", (size & 1) == 0);
    }
    return end(&pen);
}

static enum audio_file_error write_caf_markers(struct audio_file *file,
                                               const struct audio_marker_item *items, size_t count,
                                               size_t named, uint64_t letters)
{
    struct pen pen;
    enum audio_file_error error;
    if (named > 0) {
        error = begin(&pen, file, ID_CAF_STRINGS, 4 + (uint64_t)named * CAF_STRING + letters);
        if (error != AUDIO_FILE_OK) {
            return error;
        }
        put_big32(&pen, (uint32_t)named);
        uint32_t at = 0;
        for (size_t i = 0; i < count; i++) {
            if (name_length(&items[i]) > 0) {
                put_big32(&pen, items[i].id);
                put_big32(&pen, 0);
                put_big32(&pen, at);
                at += (uint32_t)name_length(&items[i]) + 1;
            }
        }
        for (size_t i = 0; i < count; i++) {
            if (name_length(&items[i]) > 0) {
                put(&pen, items[i].name, name_length(&items[i]) + 1);
            }
        }
        error = end(&pen);
        if (error != AUDIO_FILE_OK) {
            return error;
        }
    }
    error = begin(&pen, file, ID_CAF_MARK, 8 + (uint64_t)count * CAF_MARKER);
    if (error != AUDIO_FILE_OK) {
        return error;
    }
    put_big32(&pen, 0); // no times of a film
    put_big32(&pen, (uint32_t)count);
    for (size_t i = 0; i < count; i++) {
        static const uint8_t no_time[8] = {0xff, 0xff, 0xff, 0xff, 0, 0, 0, 0};
        uint8_t frame[8];
        uint64_t bits;
        memcpy(&bits, &items[i].frame, sizeof bits);
        put_big(frame, bits, 8);
        put_big32(&pen, items[i].type);
        put(&pen, frame, 8);
        put_big32(&pen, items[i].id);
        put(&pen, no_time, 8);
        put_big32(&pen, 0); // all channels
    }
    return end(&pen);
}

enum audio_file_error audio_file_set_markers(struct audio_file *file,
                                             const struct audio_marker_item *items, size_t count)
{
    const enum family family = family_of(file->type);
    if (family >= FLAC) {
        return AUDIO_FILE_BAD_FORMAT;
    }
    if (count > (family == AIFF ? UINT16_MAX : AUDIO_TEXT_MOST / CAF_MARKER)) {
        return AUDIO_FILE_FULL;
    }
    uint64_t labels = 0, pascal = 0, letters = 0;
    size_t named = 0;
    for (size_t i = 0; i < count; i++) {
        const size_t size = name_length(&items[i]);
        const double frame = items[i].frame;
        const bool fits =
            family == CAF ? !isinf(frame) : frame <= UINT32_MAX && floor(frame) == frame;
        if (!(frame >= 0) || !fits || items[i].id == 0 ||
            (family == AIFF && (items[i].id > INT16_MAX || size > UINT8_MAX)) ||
            (family != CAF && items[i].type != 0)) {
            return AUDIO_FILE_BAD_FORMAT;
        }
        pascal += 6 + even((uint64_t)size + 1);
        if (size > 0) {
            named++;
            letters += (uint64_t)size + 1;
            labels += 12 + even((uint64_t)size + 1);
        }
        if (letters > AUDIO_TEXT_MOST) {
            return AUDIO_FILE_FULL;
        }
    }
    if (family == CAF) { // others may use the same names
        struct audio_chunk chunk = {0};
        while (audio_file_next_chunk(file, &chunk)) {
            if (chunk.id == ID_CAF_REGION || chunk.id == ID_CAF_INSTRUMENT) {
                return AUDIO_FILE_BAD_FORMAT;
            }
        }
    }
    const uint64_t stop = file->end;
    enum audio_file_error error = AUDIO_FILE_OK;
    if (count > 0) {
        error = family == WAVE   ? write_wave_markers(file, items, count, labels)
                : family == AIFF ? write_aiff_markers(file, items, count, pascal)
                                 : write_caf_markers(file, items, count, named, letters);
    }
    return error == AUDIO_FILE_OK ? retire(file, stop, false) : error;
}
