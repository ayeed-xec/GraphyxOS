// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Stands in for libFuzzer where clang has none (fuzzer.sh). It takes libFuzzer's arguments, of
// which it knows -max_total_time, -max_len and -artifact_prefix, and folders of seeds. Each seed is
// tried as it is, and then changed copies of them until the time is over. An input that ends the
// program is left in the file "crash".

#include <dirent.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);
void __sanitizer_set_death_callback(void (*callback)(void));

#define MOST_SEEDS 4096u

static struct seed {
    uint8_t *bytes;
    size_t size;
} seeds[MOST_SEEDS];
static size_t seed_count;
static size_t most = 4096;
static char crash[4096] = "crash";
static const uint8_t *tried;
static size_t tried_size;

static void leave(void)
{
    FILE *file = fopen(crash, "wb");
    if (file != NULL) {
        fwrite(tried, 1, tried_size, file);
        fclose(file);
    }
    fprintf(stderr, "the input is in %s\n", crash);
}

static void aborted(int number)
{
    leave();
    signal(number, SIG_DFL);
    raise(number);
}

static uint64_t state = 88172645463325252u;
static size_t below(size_t limit) // 0 to limit - 1; 0 when there is none
{
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return limit == 0 ? 0 : (size_t)((state >> 11) % limit);
}

static void read_seeds(const char *folder)
{
    DIR *directory = opendir(folder);
    if (directory == NULL) {
        fprintf(stderr, "no folder %s\n", folder);
        exit(1);
    }
    for (const struct dirent *entry; (entry = readdir(directory)) != NULL;) {
        char path[4096];
        snprintf(path, sizeof path, "%s/%s", folder, entry->d_name);
        FILE *file = entry->d_name[0] == '.' ? NULL : fopen(path, "rb");
        if (file == NULL) {
            continue;
        }
        uint8_t *bytes = malloc(most);
        if (bytes == NULL || seed_count == MOST_SEEDS) {
            fprintf(stderr, "too many seeds\n");
            exit(1);
        }
        seeds[seed_count++] = (struct seed){bytes, fread(bytes, 1, most, file)};
        fclose(file);
    }
    closedir(directory);
}

// A copy that is as large as the input, so that the sanitizer sees one byte too many.
static void try(const uint8_t *bytes, size_t size)
{
    uint8_t *copy = malloc(size == 0 ? 1 : size);
    if (copy == NULL) {
        exit(1);
    }
    memcpy(copy, bytes, size);
    tried = bytes;
    tried_size = size;
    LLVMFuzzerTestOneInput(copy, size);
    free(copy);
}

static size_t change(uint8_t *bytes, size_t size)
{
    static const uint8_t edges[] = {0, 1, 2, 4, 8, 16, 32, 64, 0x7f, 0x80, 0xfe, 0xff};
    const size_t at = below(size), length = 1 + below(below(4) == 0 ? 256 : 8);
    switch (below(7)) {
    case 0:
        if (size > 0) {
            bytes[at] ^= (uint8_t)(1u << below(8));
        }
        return size;
    case 1:
        if (size > 0) {
            bytes[at] = (uint8_t)below(256);
        }
        return size;
    case 2: // a number at its edge
        for (size_t i = 0, edge = below(sizeof edges); i < 4 && at + i < size; i++) {
            bytes[at + i] = i == 0 || below(2) == 0 ? edges[edge] : bytes[at + i];
        }
        return size;
    case 3: // some bytes less
        if (at + length <= size) {
            memmove(bytes + at, bytes + at + length, size - at - length);
            return size - length;
        }
        return size;
    case 4: // some bytes more, as others of it
        if (size + length <= most && length <= size) {
            const size_t from = below(size - length + 1);
            uint8_t piece[256];
            memcpy(piece, bytes + from, length);
            memmove(bytes + at + length, bytes + at, size - at);
            memcpy(bytes + at, piece, length);
            return size + length;
        }
        return size;
    case 5: // the end of another one
        if (below(4) == 0) {
            const struct seed *other = &seeds[below(seed_count)];
            const size_t from = below(other->size);
            size_t count = other->size - from;
            count = count < most - at ? count : most - at;
            memcpy(bytes + at, other->bytes + from, count);
            return at + count;
        }
        return size;
    default:
        return below(8) == 0 ? at : size;
    }
}

int main(int count, char **arguments)
{
    double time_left = 10;
    const char *folders[16];
    size_t folder_count = 0;
    for (int i = 1; i < count; i++) {
        const char *value = strchr(arguments[i], '=');
        if (arguments[i][0] != '-') {
            folders[folder_count++ % 16] = arguments[i];
        }
        else if (value != NULL && strncmp(arguments[i], "-max_total_time=", 16) == 0) {
            time_left = atof(value + 1);
        }
        else if (value != NULL && strncmp(arguments[i], "-max_len=", 9) == 0) {
            most = (size_t)strtoul(value + 1, NULL, 10);
        }
        else if (value != NULL && strncmp(arguments[i], "-artifact_prefix=", 17) == 0) {
            snprintf(crash, sizeof crash, "%scrash", value + 1);
        }
    }
    for (size_t i = 0; i < folder_count && i < 16; i++) {
        read_seeds(folders[i]);
    }
    uint8_t *bytes = malloc(most);
    if (seed_count == 0 || bytes == NULL) {
        fprintf(stderr, "no seeds\n");
        return 1;
    }
    __sanitizer_set_death_callback(leave);
    signal(SIGABRT, aborted);

    unsigned long units = 0;
    for (; units < seed_count; units++) {
        try(seeds[units].bytes, seeds[units].size);
    }
    struct timespec begin, now;
    clock_gettime(CLOCK_MONOTONIC, &begin);
    do {
        const struct seed *seed = &seeds[below(seed_count)];
        size_t size = seed->size;
        memcpy(bytes, seed->bytes, size);
        for (size_t changes = 1 + below(8); changes > 0; changes--) {
            size = change(bytes, size);
        }
        try(bytes, size);
        units++;
        clock_gettime(CLOCK_MONOTONIC, &now);
    } while ((double)(now.tv_sec - begin.tv_sec) + (double)(now.tv_nsec - begin.tv_nsec) / 1e9 <
             time_left);
    fprintf(stderr, "stat::number_of_executed_units: %lu\n", units);
    return 0;
}
