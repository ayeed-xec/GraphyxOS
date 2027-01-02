/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Fuzzer for the font parser (ADR-932, ADR-539). One program holds a target for each
 * entry: the whole file, and each part of a font that has a reader of its own, which is
 * put into an otherwise sound font, so that the input reaches the reader at once.
 * FONTPARSER_ENTRY names the entry to fuzz; without it the first byte chooses.
 * exercise.h calls everything and aborts when a promise of FontParser.h is broken.
 *
 * With FUZZ_STANDALONE the program has a main of its own, for compilers without
 * libFuzzer and for writing the seeds:
 *   fuzz seeds <directory> <entry>     one file for each seed of the entry
 *   fuzz run <seconds> [<entry>]       mutates the seeds, the same way each time
 *   fuzz file <path> [<entry>]         runs one input
 */

#include <time.h>

#include "exercise.h"
#include "fonts.h"

enum kind { WHOLE_FILE, TABLE, GLYPH, CHARSTRING };

static const struct entry {
    const char *name;
    enum kind kind;
    int font;        /* the sample the part goes into */
    const char *tag; /* of the table that is replaced */
} entries[] = {{"file", WHOLE_FILE, 0, NULL},       {"cmap", TABLE, 0, "cmap"},
               {"name", TABLE, 0, "name"},          {"post", TABLE, 0, "post"},
               {"hmtx", TABLE, 0, "hmtx"},          {"vmtx", TABLE, 0, "vmtx"},
               {"vorg", TABLE, 5, "VORG"},          {"glyph", GLYPH, 2, NULL},
               {"fvar", TABLE, 2, "fvar"},          {"avar", TABLE, 2, "avar"},
               {"gvar", TABLE, 2, "gvar"},          {"hvar", TABLE, 2, "HVAR"},
               {"mvar", TABLE, 2, "MVAR"},          {"vvar", TABLE, 5, "VVAR"},
               {"cff", TABLE, 3, "CFF "},           {"cff2", TABLE, 4, "CFF2"},
               {"charstring", CHARSTRING, 3, NULL}, {"charstring2", CHARSTRING, 4, NULL}};

enum { ENTRIES = sizeof(entries) / sizeof(entries[0]) };

static struct buffer samples[SAMPLES];

static void samples_make(void)
{
    for (int i = 0; samples[0].at == NULL && i < SAMPLES; i++)
        samples[SAMPLES - 1 - i] = sample(SAMPLES - 1 - i);
}

static const struct entry *entry_named(const char *name)
{
    for (size_t i = 0; i < ENTRIES; i++) {
        if (strcmp(entries[i].name, name) == 0)
            return &entries[i];
    }
    fprintf(stderr, "there is no entry %s\n", name);
    exit(2);
}

/* Runs one input for an entry; returns whether a face came of it. */
static bool feed(const struct entry *entry, const uint8_t *data, size_t size)
{
    struct buffer part = {0}, file;
    bool any;

    if (entry->kind == WHOLE_FILE) {
        void *const exact = malloc(size != 0 ? size : 1);
        if (exact == NULL)
            return false;
        if (size != 0)
            memcpy(exact, data, size);
        any = exercise(exact, size, 4, 64) != 0;
        free(exact);
        return any;
    }
    put(&part, data, size);
    if (entry->kind == TABLE) {
        struct table table = {entry->tag, part};
        const uint32_t version = entry->font >= 3 ? VERSION_OTTO : 0x00010000;
        file = font_with(&samples[entry->font], version, &table, 1);
    }
    else if (entry->kind == GLYPH) {
        /* The input is glyph 1; glyph 2 is a sound one that it may use. */
        struct glyphs g = {{0}, {0}};
        glyph_empty(&g);
        put_buffer(&g.glyf, &part);
        glyph_end(&g);
        glyph_contour(&g, square, 4);
        file = glyf_font(&samples[entry->font], &g, 50, NULL, 0);
    }
    else {
        static const uint16_t charset[] = {34, 125, 391};
        static const int rows[1][2] = {{0, 0}};
        const bool two = entry->font == 4;
        struct compact c = {.glyph_count = 4, .charset = charset, .local_count = 1, .two = two};
        c.glyphs[0] = charstring(two ? "" : "endchar");
        c.glyphs[1] = part;
        c.glyphs[2] = charstring(two ? "5 hlineto" : "5 hlineto endchar");
        c.glyphs[3] = charstring(two ? "5 hlineto" : "5 hlineto endchar");
        c.local[0] = charstring(two ? "9 hlineto" : "9 hlineto return");
        if (two)
            c.store = store_table(rows, 1);
        file = compact_font(&samples[entry->font], &c);
    }
    any = exercise(file.at, file.size, 1, 64) != 0;
    free(file.at);
    return any;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    static const struct entry *chosen;
    static bool looked;

    samples_make();
    if (!looked) {
        const char *const name = getenv("FONTPARSER_ENTRY");
        chosen = name != NULL ? entry_named(name) : NULL;
        looked = true;
    }
    if (chosen != NULL)
        (void)feed(chosen, data, size);
    else if (size != 0)
        (void)feed(&entries[data[0] % ENTRIES], data + 1, size - 1);
    return 0;
}

#ifdef FUZZ_STANDALONE

enum { SEEDS = 12 };

/* The sound inputs of an entry; returns how many. */
static uint32_t seeds_of(const struct entry *entry, struct buffer seeds[SEEDS])
{
    static const char *const codes[2][4] = {
        {"1 2 hstemhm 3 4 hintmask #1 50 hmoveto 1 2 3 4 5 6 rrcurveto -107 callsubr endchar",
         "0 hmoveto 1 2 3 4 5 6 7 8 9 10 11 flex1 1 2 3 4 5 6 7 8 9 vhcurveto endchar",
         "3 4 add 5 mul dup 2 1 roll 1 index drop rmoveto 7 3 div hlineto endchar",
         "1 2 65 194 endchar"},
        {"50 7 100 33 0 10 2 blend rmoveto -107 callsubr", "1 2 3 4 5 6 7 8 9 hvcurveto",
         "0 vsindex 1 2 3 1 blend hmoveto 5 vlineto", "1 2 3 4 hhcurveto 1 2 3 4 vvcurveto"}};
    uint32_t count = 0;

    memset(seeds, 0, SEEDS * sizeof(seeds[0]));
    switch (entry->kind) {
    case WHOLE_FILE:
        for (; count < SAMPLES; count++)
            put(&seeds[count], samples[count].at, samples[count].size);
        break;
    case TABLE:
        for (int i = 0; i < SAMPLES; i++) {
            const struct buffer *const file = &samples[i];
            const uint32_t tables = (uint32_t)file->at[4] << 8 | file->at[5];
            for (uint32_t t = 0; i != 1 && t < tables; t++) {
                const uint8_t *const record = file->at + 12 + t * 16;
                if (memcmp(record, entry->tag, 4) == 0 && count < SEEDS)
                    put(&seeds[count++], file->at + get32(record + 8), get32(record + 12));
            }
        }
        if (strcmp(entry->tag, "VORG") == 0) {
            static const uint16_t origins[] = {1, 0, 880, 2, 3, 700, 9, 650};
            for (size_t i = 0; i < 8; i++)
                put16(&seeds[count], origins[i]);
            count++;
        }
        else if (strcmp(entry->tag, "MVAR") == 0) {
            static const int rows[2][2] = {{50, 7}, {-9, 3}};
            struct buffer store = store_table(rows, 2);
            static const uint16_t head[] = {1, 0, 0, 8, 2, 28};
            for (size_t i = 0; i < 6; i++)
                put16(&seeds[count], head[i]);
            put(&seeds[count], "hasc\0\0\0\0xhgt\0\0\0\1", 16);
            put_buffer(&seeds[count++], &store);
        }
        break;
    case GLYPH: {
        struct glyphs g = {{0}, {0}};
        glyph_contour(&g, square, 4);
        seeds[count++] = g.glyf;
        free(g.loca.at);
        g = (struct glyphs){{0}, {0}};
        glyph_start(&g, -1, 50, 700);
        put16(&g.glyf, 1 | 2 | 0x20 | 0x80);
        put16(&g.glyf, 2);
        static const uint16_t rest[] = {9, 8, 0x4000, 0, 0, 0xC000, 8, 2, 0x0104, 0x2000};
        for (size_t i = 0; i < 10; i++)
            put16(&g.glyf, rest[i]);
        glyph_end(&g);
        seeds[count++] = g.glyf;
        free(g.loca.at);
        g = (struct glyphs){{0}, {0}};
        glyph_many_points(&g, 300);
        seeds[count++] = g.glyf;
        free(g.loca.at);
        break;
    }
    case CHARSTRING:
        for (; count < 4; count++)
            seeds[count] = charstring(codes[entry->font == 4][count]);
        break;
    }
    return count;
}

static uint64_t random_state = 0x9E3779B97F4A7C15U;

static uint32_t random_below(size_t limit)
{
    random_state ^= random_state << 13;
    random_state ^= random_state >> 7;
    random_state ^= random_state << 17;
    return limit == 0 ? 0 : (uint32_t)((random_state >> 16) % limit);
}

/* Changes a few places, mostly by values that are at the edge of something. */
static void mutate(struct buffer *b)
{
    static const uint32_t edges[] = {0,          1,          2,         0x7F,   0x80,
                                     0xFF,       0x100,      0x7FFF,    0x8000, 0xFFFF,
                                     0x7FFFFFFF, 0x80000000, 0xFFFFFFFF};
    uint8_t few[64];

    for (uint32_t n = 1 + random_below(6); n != 0; n--) {
        const size_t at = random_below(b->size);
        const uint32_t edge = edges[random_below(sizeof(edges) / sizeof(edges[0]))];
        const size_t count = 1 + random_below(sizeof(few));
        switch (random_below(8)) {
        case 0:
        case 1:
            if (b->size > at)
                b->at[at] = (uint8_t)random_below(256);
            break;
        case 2:
            if (b->size > at)
                b->at[at] ^= (uint8_t)(1U << random_below(8));
            break;
        case 3:
            if (b->size >= at + 2)
                set16(b->at + at, edge);
            break;
        case 4:
            if (b->size >= at + 4)
                set32(b->at + at, edge);
            break;
        case 5: /* a piece a second time, elsewhere */
            if (b->size >= at + count) {
                memcpy(few, b->at + at, count);
                memcpy(b->at + random_below(b->size - count + 1), few, count);
            }
            break;
        case 6: /* longer */
            if (b->size >= at + count) {
                memcpy(few, b->at + at, count);
                put(b, few, count);
            }
            break;
        default: /* shorter */
            if (random_below(4) == 0)
                b->size = at;
            break;
        }
    }
}

static void run(const struct entry *only, double seconds)
{
    unsigned long inputs = 0, faces = 0;
    const time_t start = time(NULL);
    struct buffer seeds[ENTRIES][SEEDS];
    uint32_t counts[ENTRIES];

    for (size_t e = 0; e < ENTRIES; e++) {
        counts[e] = seeds_of(&entries[e], seeds[e]);
        for (uint32_t i = 0; i < counts[e]; i++)
            PROMISE(feed(&entries[e], seeds[e][i].at, seeds[e][i].size));
    }
    while (difftime(time(NULL), start) < seconds) {
        for (size_t e = 0; e < ENTRIES; e++) {
            if (only != NULL && only != &entries[e])
                continue;
            for (int i = 0; i < 20; i++) {
                const struct buffer *const seed = &seeds[e][random_below(counts[e])];
                struct buffer input = {0};
                put(&input, seed->at, seed->size);
                mutate(&input);
                faces += feed(&entries[e], input.at, input.size);
                inputs++;
                free(input.at);
            }
        }
    }
    for (size_t e = 0; e < ENTRIES; e++) {
        for (uint32_t i = 0; i < counts[e]; i++)
            free(seeds[e][i].at);
    }
    printf("fontparser fuzz: %lu inputs, %lu gave a face\n", inputs, faces);
}

int main(int argc, char **argv)
{
    const struct entry *const entry = argc >= 4 ? entry_named(argv[3]) : NULL;

    samples_make();
    if (argc == 4 && strcmp(argv[1], "seeds") == 0) {
        struct buffer seeds[SEEDS];
        const uint32_t count = seeds_of(entry, seeds);
        for (uint32_t i = 0; i < count; i++) {
            char path[4096];
            snprintf(path, sizeof(path), "%s/%s-%u", argv[2], entry->name, i);
            FILE *const file = fopen(path, "wb");
            if (file == NULL || fwrite(seeds[i].at, 1, seeds[i].size, file) != seeds[i].size ||
                fclose(file) != 0) {
                perror(path);
                return 1;
            }
            free(seeds[i].at);
        }
    }
    else if (argc >= 3 && strcmp(argv[1], "run") == 0) {
        run(entry, atof(argv[2]));
    }
    else if (argc >= 3 && strcmp(argv[1], "file") == 0) {
        struct buffer input = {0};
        uint8_t block[4096];
        size_t got;
        FILE *const file = fopen(argv[2], "rb");
        if (file == NULL) {
            perror(argv[2]);
            return 1;
        }
        while ((got = fread(block, 1, sizeof(block), file)) != 0)
            put(&input, block, got);
        fclose(file);
        if (entry != NULL)
            (void)feed(entry, input.at, input.size);
        else
            (void)LLVMFuzzerTestOneInput(input.at, input.size);
        free(input.at);
    }
    else {
        fprintf(stderr, "usage: fuzz seeds <directory> <entry> | run <seconds> [<entry>] | "
                        "file <path> [<entry>]\n");
        return 2;
    }
    for (int i = 0; i < SAMPLES; i++)
        free(samples[i].at);
    return 0;
}

#endif
