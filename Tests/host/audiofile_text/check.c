// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Titles, artists, markers and their names: written by us and read back from every type of file,
// then read from files that are made by hand from the specifications, whole and cut short.

#include "../audiofile_flac/encoder.h"
#include "audio_text.h"
#include "parts.h"

static const uint32_t types[] = {AUDIO_FILE_WAVE, AUDIO_FILE_RF64, AUDIO_FILE_AIFF, AUDIO_FILE_AIFC,
                                 AUDIO_FILE_CAF};

static bool is_caf(uint32_t type)
{
    return type == AUDIO_FILE_CAF;
}
static bool is_aiff(uint32_t type)
{
    return type == AUDIO_FILE_AIFF || type == AUDIO_FILE_AIFC;
}

static void begin_file(struct memory *memory, uint32_t type, struct audio_file *file)
{
    *memory = (struct memory){NULL, 0, -1};
    struct audio_description d = describe(AUDIO_SIGNED, 2, 16, 1, 44100);
    d.format_flags |= is_aiff(type) ? AUDIO_FLAG_BIG_ENDIAN : 0;
    CHECK(audio_file_create(file, memory_store(memory), type, &d, NULL) == AUDIO_FILE_OK, "create");
}

static bool is(const struct audio_file *file, uint64_t place, uint32_t bytes, const char *text)
{
    char found[300];
    return bytes == strlen(text) && bytes <= sizeof found &&
           audio_file_copy(file, place, found, bytes) && memcmp(found, text, bytes) == 0;
}

static void check_texts_are(const struct audio_file *file, const struct audio_text_item *items,
                            size_t count, int line)
{
    struct audio_text text = {0};
    for (size_t i = 0; i < count; i++) {
        CHECK(audio_file_next_text(file, &text), "line %d: text %zu is missing", line, i);
        CHECK(text.key != NULL ? strcmp(text.key, items[i].key) == 0
                               : is(file, text.name_place, text.name_bytes, items[i].key),
              "line %d: the key of text %zu", line, i);
        CHECK(is(file, text.place, text.bytes, items[i].text), "line %d: text %zu", line, i);
    }
    CHECK(!audio_file_next_text(file, &text), "line %d: a text too many", line);
}

static void check_markers_are(const struct audio_file *file, const struct audio_marker_item *items,
                              size_t count, int line)
{
    struct audio_marker marker = {0};
    for (size_t i = 0; i < count; i++) {
        CHECK(audio_file_next_marker(file, &marker), "line %d: marker %zu is missing", line, i);
        CHECK(marker.frame == items[i].frame && marker.id == items[i].id &&
                  marker.type == items[i].type && marker.label == items[i].id,
              "line %d: marker %zu", line, i);
    }
    CHECK(!audio_file_next_marker(file, &marker), "line %d: a marker too many", line);
    struct audio_label label = {0};
    for (size_t i = 0; i < count; i++) {
        const char *name = items[i].name != NULL ? items[i].name : "";
        if (name[0] == 0 && !is_aiff(file->type)) {
            continue;
        }
        CHECK(audio_file_next_label(file, &label) && label.id == items[i].id &&
                  is(file, label.place, label.bytes, name),
              "line %d: the name of marker %zu", line, i);
    }
    CHECK(!audio_file_next_label(file, &label), "line %d: a name too many", line);
}

static void check_round(void)
{
    static const struct audio_text_item texts[] = {
        {"title", "Ode"}, {"artist", "J\xc3\xbcrg"}, {"copyright", ""}, {"comments", "one, two"}};
    static const struct audio_text_item others[] = {{"title", "Another"}, {"comments", "x"}};
    static const struct audio_text_item own[] = {
        {"My Key", "value"}, {"tempo", "120"}, {".hidden", "1"}};
    static const struct audio_marker_item markers[] = {
        {0, 1, 0, "begin"}, {7, 3, 0, NULL}, {4000000000.0, 2, 0, "even"}};
    static const struct audio_marker_item sole[] = {{5, 9, 0, NULL}};
    static const struct audio_marker_item fine[] = {
        {0.5, 70000, AUDIO_CODE('t', 'b', 'e', 'g'), "half"}, {1e15, 2, 0, "far"}};

    for (size_t t = 0; t < sizeof types / sizeof *types; t++) {
        struct audio_file file;
        struct memory memory;
        begin_file(&memory, types[t], &file);
        CHECK(audio_file_write(&file, 0, "samples.sample", 14) == AUDIO_FILE_OK, "write");
        CHECK(audio_file_set_texts(&file, texts, 4) == AUDIO_FILE_OK, "texts");
        CHECK(audio_file_set_markers(&file, markers, 3) == AUDIO_FILE_OK, "markers");
        CHECK(audio_file_finish(&file) == AUDIO_FILE_OK, "finish");
        for (int again = 0; again < 2; again++) {
            check_texts_are(&file, texts, 4, __LINE__);
            check_markers_are(&file, markers, 3, __LINE__);
            CHECK(memory_open(&memory, &file) == AUDIO_FILE_OK && file.data.bytes == 14, "open");
        }

        // Replaced in a file that is there already, and then taken away.
        CHECK(audio_file_set_texts(&file, others, 2) == AUDIO_FILE_OK, "other texts");
        CHECK(audio_file_set_markers(&file, sole, 1) == AUDIO_FILE_OK, "other markers");
        CHECK(audio_file_finish(&file) == AUDIO_FILE_OK, "finish");
        CHECK(memory_open(&memory, &file) == AUDIO_FILE_OK, "open");
        check_texts_are(&file, others, 2, __LINE__);
        check_markers_are(&file, sole, 1, __LINE__);
        CHECK(audio_file_set_texts(&file, NULL, 0) == AUDIO_FILE_OK, "no texts");
        CHECK(audio_file_set_markers(&file, NULL, 0) == AUDIO_FILE_OK, "no markers");
        check_texts_are(&file, NULL, 0, __LINE__);
        check_markers_are(&file, NULL, 0, __LINE__);

        // What only CAF files can say.
        const uint64_t before = file.end;
        const enum audio_file_error wanted =
            is_caf(types[t]) ? AUDIO_FILE_OK : AUDIO_FILE_BAD_FORMAT;
        CHECK(audio_file_set_texts(&file, own, 3) == wanted, "own keys");
        CHECK(audio_file_set_markers(&file, fine, 2) == wanted, "places between frames");
        CHECK(audio_file_holds_text(types[t], "My Key") == is_caf(types[t]), "holds its own");
        CHECK(audio_file_holds_text(types[t], "album") == !is_aiff(types[t]), "holds an album");
        CHECK(!audio_file_holds_text(types[t], ""), "holds nothing");
        if (is_caf(types[t])) {
            check_texts_are(&file, own, 3, __LINE__);
            check_markers_are(&file, fine, 2, __LINE__);
        }
        else {
            CHECK(file.end == before, "a refusal changes nothing");
        }
        free(memory.bytes);

        // A store that fails at any call is reported.
        long calls = 0;
        enum audio_file_error error;
        do {
            begin_file(&memory, types[t], &file);
            CHECK(audio_file_set_texts(&file, texts, 4) == AUDIO_FILE_OK, "texts");
            memory.left = calls++;
            error = audio_file_set_texts(&file, others, 2);
            error = error == AUDIO_FILE_OK ? audio_file_set_markers(&file, markers, 3) : error;
            const bool failed = memory.left == 0 || memory.left == -1;
            CHECK(error == AUDIO_FILE_OK || failed, "an error without a reason");
            free(memory.bytes);
        } while (error != AUDIO_FILE_OK && calls < 1000);
        CHECK(calls > 10 && calls < 1000, "%ld calls", calls);
    }
}

static void check_refusals(void)
{
    static const struct {
        struct audio_marker_item item;
        uint32_t types; // bits of `types` that refuse it
    } wrong[] = {
        {{-1, 1, 0, NULL}, 31}, {{NAN, 1, 0, NULL}, 31},    {{INFINITY, 1, 0, NULL}, 31},
        {{1, 0, 0, NULL}, 31},  {{0x1p32, 1, 0, NULL}, 15}, {{1.5, 1, 0, NULL}, 15},
        {{1, 1, 5, NULL}, 15},  {{1, 0x8000, 0, NULL}, 12},
    };
    for (size_t t = 0; t < sizeof types / sizeof *types; t++) {
        struct audio_file file;
        struct memory memory;
        begin_file(&memory, types[t], &file);
        for (size_t i = 0; i < sizeof wrong / sizeof *wrong; i++) {
            CHECK((audio_file_set_markers(&file, &wrong[i].item, 1) == AUDIO_FILE_BAD_FORMAT) ==
                      ((wrong[i].types >> t & 1) != 0),
                  "type %zu, marker %zu", t, i);
        }
        char name[257];
        memset(name, 'n', 256);
        name[256] = 0;
        const struct audio_marker_item item = {1, 1, 0, name};
        CHECK((audio_file_set_markers(&file, &item, 1) == AUDIO_FILE_OK) == !is_aiff(types[t]),
              "a name of 256 letters");
        char *large = malloc(AUDIO_TEXT_MOST + 2);
        if (large == NULL) {
            abort();
        }
        memset(large, 'x', AUDIO_TEXT_MOST + 1);
        large[AUDIO_TEXT_MOST + 1] = 0;
        const struct audio_text_item text = {"title", large};
        CHECK(audio_file_set_texts(&file, &text, 1) == AUDIO_FILE_FULL, "too much text");
        free(large);
        free(memory.bytes);
    }

    // Names that regions of a CAF file may use are left alone.
    struct audio_file file;
    struct memory memory;
    begin_file(&memory, AUDIO_FILE_CAF, &file);
    CHECK(audio_file_add_chunk(&file, AUDIO_CODE('r', 'e', 'g', 'n'), "\0\0\0\0\0\0\0", 8) ==
              AUDIO_FILE_OK,
          "a region");
    CHECK(audio_file_set_markers(&file, NULL, 0) == AUDIO_FILE_BAD_FORMAT, "regions stay");
    free(memory.bytes);

    struct made made = make(1, 16, 1, false, 0);
    memory = memory_copy(made.w.bytes, made.w.bits / 8);
    CHECK(memory_open(&memory, &file) == AUDIO_FILE_OK &&
              audio_file_set_texts(&file, NULL, 0) == AUDIO_FILE_BAD_FORMAT &&
              audio_file_set_markers(&file, NULL, 0) == AUDIO_FILE_BAD_FORMAT &&
              !audio_file_holds_text(AUDIO_FILE_FLAC, "title"),
          "FLAC files are not written");
    free(memory.bytes);
    drop_made(&made);
}

// Counts everything there is, which has to end and to lie in the file.
static uint32_t count_all(const struct audio_file *file)
{
    uint32_t count = 0;
    struct audio_text text = {0};
    while (audio_file_next_text(file, &text)) {
        count++;
        CHECK(text.place + text.bytes <= file->size &&
                  text.name_place + text.name_bytes <= file->size,
              "a text outside the file");
    }
    struct audio_marker marker = {0};
    while (audio_file_next_marker(file, &marker)) {
        count++;
    }
    struct audio_label label = {0};
    while (audio_file_next_label(file, &label)) {
        count++;
        CHECK(label.place + label.bytes <= file->size, "a name outside the file");
    }
    return count;
}

// A chunk behind an empty file of this type. Every shorter one gives no more than the whole one.
static void check_hand(uint32_t type, const char *id, const char *bytes, size_t size,
                       const struct audio_text_item *texts, size_t text_count,
                       const struct audio_marker_item *markers, size_t marker_count, int line)
{
    uint32_t last = 0;
    for (size_t some = 0; some <= size; some++) {
        struct audio_file file;
        struct memory memory;
        begin_file(&memory, type, &file);
        CHECK(audio_file_add_chunk(&file, big32((const uint8_t *)id), bytes, some) == AUDIO_FILE_OK,
              "line %d: add", line);
        const uint32_t found = count_all(&file);
        CHECK(found >= last, "line %d: %zu bytes", line, some);
        last = found;
        if (some == size) {
            check_texts_are(&file, texts, text_count, line);
            if (marker_count > 0) {
                check_markers_are(&file, markers, marker_count, line);
            }
        }
        free(memory.bytes);
    }
}
#define HAND(type, id, text, texts, text_count, markers, marker_count)                             \
    check_hand(type, id, text, sizeof(text) - 1, texts, text_count, markers, marker_count, __LINE__)

static void check_hands(void)
{
    // Without zeros at the end, with many, with an odd size, and with a code that has no word.
    static const struct audio_text_item info[] = {
        {"title", "Song"}, {"artist", "Me"}, {"genre", "Odd"}, {"album", ""}};
    HAND(AUDIO_FILE_WAVE, "LIST",
         "INFOINAM\4\0\0\0SongIART\6\0\0\0Me\0\0\0\0IGNR\3\0\0\0Odd\0IPRD\0\0\0\0", info, 4, NULL,
         0);
    HAND(AUDIO_FILE_WAVE, "LIST", "INFOIGNR\3\0\0\0Odd", info + 2, 1, NULL, 0); // no byte behind it
    HAND(AUDIO_FILE_WAVE, "LIST", "INFOINAM\5\0\0\0Song", NULL, 0, NULL, 0);    // longer than that
    HAND(AUDIO_FILE_WAVE, "LIST", "adtlINAM\4\0\0\0Song", NULL, 0, NULL, 0);
    static const struct audio_marker_item cues[] = {{6, 1, 0, NULL}, {0x01020304, 2, 0, NULL}};
    HAND(AUDIO_FILE_WAVE, "cue ",
         "\2\0\0\0\1\0\0\0\0\0\0\0data\0\0\0\0\0\0\0\0\6\0\0\0"
         "\2\0\0\0\0\0\0\0data\0\0\0\0\0\0\0\0\4\3\2\1",
         NULL, 0, cues, 2);
    HAND(AUDIO_FILE_WAVE, "cue ", "\xff\xff\xff\xff\1\0\0\0\0\0\0\0data\0\0\0\0\0\0\0\0\6\0\0\0",
         NULL, 0, cues, 1);

    static const struct audio_marker_item marks[] = {{5, 1, 0, "ab"}, {258, 2, 0, "c"}};
    HAND(AUDIO_FILE_AIFF, "MARK", "\0\2\0\1\0\0\0\5\2ab\0\0\2\0\0\1\2\1c", NULL, 0, marks, 2);
    HAND(AUDIO_FILE_AIFF, "MARK", "\0\3\0\1\0\0\0\5\2ab\0\0\2\0\0\1\2\1c\0\3\0\0\0\0\2x", NULL, 0,
         marks, 2);

    static const struct audio_text_item entries[] = {{"title", "a"}, {"Mine", ""}};
    HAND(AUDIO_FILE_CAF, "info", "\0\0\0\2title\0a\0Mine\0\0", entries, 2, NULL, 0);
    HAND(AUDIO_FILE_CAF, "info", "\0\0\0\5title\0a\0Mine\0\0rest", entries, 2, NULL, 0);
    static const struct audio_marker_item places[] = {{2, 7, 0, NULL}};
    // The first two are at no place: not a number, and before the beginning.
    HAND(AUDIO_FILE_CAF, "mark",
         "\0\0\0\0\0\0\0\3"
         "\0\0\0\0\x7f\xf8\0\0\0\0\0\0\0\0\0\5\xff\xff\xff\xff\0\0\0\0\0\0\0\0"
         "\0\0\0\0\xbf\xf0\0\0\0\0\0\0\0\0\0\6\xff\xff\xff\xff\0\0\0\0\0\0\0\0"
         "\0\0\0\0\x40\0\0\0\0\0\0\0\0\0\0\7\xff\xff\xff\xff\0\0\0\0\0\0\0\0",
         NULL, 0, places, 1);

    // Names of a CAF file in another order, one inside another, and one behind the end.
    struct audio_file file;
    struct memory memory;
    begin_file(&memory, AUDIO_FILE_CAF, &file);
    static const char strings[] = "\0\0\0\3"
                                  "\0\0\0\1\0\0\0\0\0\0\0\2"
                                  "\0\0\0\2\0\0\0\0\0\0\0\0"
                                  "\0\0\0\3\0\0\0\0\0\0\0\x7"
                                  "abcde";
    CHECK(audio_file_add_chunk(&file, AUDIO_CODE('s', 't', 'r', 'g'), strings, sizeof strings) ==
              AUDIO_FILE_OK,
          "names");
    struct audio_label label = {0};
    CHECK(audio_file_next_label(&file, &label) && label.id == 1 && label.coding == AUDIO_UTF8 &&
              is(&file, label.place, label.bytes, "cde"),
          "the first name");
    CHECK(audio_file_next_label(&file, &label) && is(&file, label.place, label.bytes, "abcde"),
          "the second name");
    CHECK(!audio_file_next_label(&file, &label), "the third one is not in the chunk");
    free(memory.bytes);

    // Many names that are all the same long one: no more than the limit is looked at.
    enum { NAMES = 1000, LETTERS = 100000 };
    uint8_t *many = calloc(1, 4 + NAMES * 12 + LETTERS);
    if (many == NULL) {
        abort();
    }
    put_big(many, NAMES, 4);
    memset(many + 4 + NAMES * 12, 'l', LETTERS);
    begin_file(&memory, AUDIO_FILE_CAF, &file);
    CHECK(audio_file_add_chunk(&file, AUDIO_CODE('s', 't', 'r', 'g'), many,
                               4 + NAMES * 12 + LETTERS) == AUDIO_FILE_OK,
          "many names");
    CHECK(count_all(&file) == AUDIO_TEXT_MOST / LETTERS, "%u names", count_all(&file));
    free(many);
    free(memory.bytes);
}

// Bytes behind the last chunk that look like one do not count, and are gone once the file is
// finished: old ones, and a second chunk of samples that claims more than there is.
static void check_behind(void)
{
    static const struct {
        const char *bytes;
        size_t size;
    } behind[] = {{"LIST\x10\0\0\x01INFOINAM\4\0\0\0Gone", 24},
                  {"data\0\0\0\x73LIST\x10\0\0\0INFOINAM\4\0\0\0Gone", 32}};
    static const struct audio_text_item title = {"title", "New"};
    for (size_t i = 0; i < sizeof behind / sizeof *behind; i++) {
        struct audio_file file;
        struct memory memory;
        begin_file(&memory, AUDIO_FILE_WAVE, &file);
        CHECK(audio_file_write(&file, 0, "1234", 4) == AUDIO_FILE_OK &&
                  audio_file_finish(&file) == AUDIO_FILE_OK &&
                  memory_write(&memory, memory.size, behind[i].bytes, behind[i].size) &&
                  memory_open(&memory, &file) == AUDIO_FILE_OK && file.data.bytes == 4,
              "%zu: open", i);
        check_texts_are(&file, NULL, 0, __LINE__);
        CHECK(audio_file_set_texts(&file, &title, 1) == AUDIO_FILE_OK, "%zu: a title", i);
        check_texts_are(&file, &title, 1, __LINE__);
        CHECK(audio_file_finish(&file) == AUDIO_FILE_OK &&
                  memory_open(&memory, &file) == AUDIO_FILE_OK && file.data.bytes == 4,
              "%zu: open again", i);
        check_texts_are(&file, &title, 1, __LINE__);
        free(memory.bytes);
    }
}

// A FLAC file with a comment block between the first block and the padding.
static struct memory commented(const struct made *made, const char *block, size_t size)
{
    const size_t head = 42;
    struct memory memory = {malloc(made->w.bits / 8 + 4 + size), made->w.bits / 8 + 4 + size, -1};
    if (memory.bytes == NULL) {
        abort();
    }
    memcpy(memory.bytes, made->w.bytes, head);
    put_big(memory.bytes + head, 4u << 24 | (uint32_t)size, 4);
    memcpy(memory.bytes + head + 4, block, size);
    memcpy(memory.bytes + head + 4 + size, made->w.bytes + head, made->w.bits / 8 - head);
    return memory;
}

static void check_flac(void)
{
    static const struct audio_text_item items[] = {
        {"title", "Song"}, {"OWN", "a=b"}, {"comments", "c"}, {"", "nothing"}};
    static const char block[] = "\2\0\0\0us\4\0\0\0\12\0\0\0Title=Song\7\0\0\0OWN=a=b"
                                "\15\0\0\0DESCRIPTION=c\7\0\0\0nothing";
    struct made made = make(4, 16, 2, false, 0);
    struct audio_file file;
    struct memory memory = commented(&made, block, sizeof block - 1);
    CHECK(memory_open(&memory, &file) == AUDIO_FILE_OK, "open");
    check_texts_are(&file, items, 4, __LINE__);
    check_markers_are(&file, NULL, 0, __LINE__);
    CHECK(file.layout.labels[2] == 5 && file.layout.labels[3] == 6, "the usual four channels");
    free(memory.bytes);
    for (size_t size = 0; size < sizeof block - 1; size++) {
        memory = commented(&made, block, size);
        CHECK(memory_open(&memory, &file) == AUDIO_FILE_OK, "%zu bytes", size);
        count_all(&file);
        free(memory.bytes);
    }

    static const struct {
        const char *mask;
        bool used;
    } masks[] = {{"0x0107", true}, {"0x107", true},   {"0x00000107", true}, {"0x7", false},
                 {"0x", false},    {"0x10g7", false}, {"263", false},       {"0x000000107", false}};
    for (size_t i = 0; i < sizeof masks / sizeof *masks; i++) {
        char text[80] = {0};
        const int size = snprintf(text + 12, sizeof text - 12,
                                  "WAVEFORMATEXTENSIBLE_CHANNEL_MASK=%s", masks[i].mask);
        put_little((uint8_t *)text + 4, 1, 4);
        put_little((uint8_t *)text + 8, (uint64_t)size, 4);
        memory = commented(&made, text, 12 + (size_t)size);
        CHECK(memory_open(&memory, &file) == AUDIO_FILE_OK && file.has_layout &&
                  (file.layout.labels[2] == 3 && file.layout.labels[3] == 9) == masks[i].used,
              "mask %s", masks[i].mask);
        free(memory.bytes);
    }
    drop_made(&made);
}

int main(void)
{
    check_round();
    check_refusals();
    check_hands();
    check_behind();
    check_flac();
    printf("audiofile_text: %lu checks, %lu failed\n", checks, failures);
    return failures != 0;
}
