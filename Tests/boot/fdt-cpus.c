// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
//
// Writes a copy of a flattened device tree whose /cpus has the processors named
// here, in this order, each like the first one of the tree but for its reg:
//
//   fdt-cpus IN.dtb OUT.dtb MPIDR...
//
// Tests/boot/smoke-xnu-arm64-cpus.sh gives QEMU such a tree. The format is that of
// the Devicetree Specification v0.4, chapter 5.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { BEGIN_NODE = 1, END_NODE = 2, PROP = 3, NOP = 4, END = 9 };
enum {
    TOTAL = 4,
    OFF_STRUCT = 8,
    OFF_STRINGS = 12,
    OFF_RESERVED = 16,
    SIZE_STRINGS = 32,
    SIZE_STRUCT = 36
};
#define HEADER_SIZE 40u

static uint8_t *in, *out;
static uint32_t in_size, out_size, strings;

static void die(const char *what)
{
    fprintf(stderr, "fdt-cpus: %s\n", what);
    exit(1);
}

static uint32_t get(uint32_t at)
{
    if (at > in_size || in_size - at < 4)
        die("the tree ends too early");
    return (uint32_t)in[at] << 24 | (uint32_t)in[at + 1] << 16 | (uint32_t)in[at + 2] << 8 |
           in[at + 3];
}

static void set(uint32_t at, uint32_t value)
{
    for (int i = 0; i < 4; i++)
        out[at + (uint32_t)i] = (uint8_t)(value >> (24 - 8 * i));
}

static void put(uint32_t value)
{
    set(out_size, value);
    out_size += 4;
}

static void copy(uint32_t from, uint32_t to)
{
    memcpy(out + out_size, in + from, to - from);
    out_size += to - from;
}

static const char *string(uint32_t at)
{
    if (at >= in_size || memchr(in + at, 0, in_size - at) == NULL)
        die("a name does not end");
    return (const char *)in + at;
}

static uint32_t aligned(uint32_t n)
{
    return (n + 3) & ~3u;
}

// The offset after the token at `at`.
static uint32_t after(uint32_t at)
{
    switch (get(at)) {
    case BEGIN_NODE:
        return at + 4 + aligned((uint32_t)strlen(string(at + 4)) + 1);
    case PROP:
        if (get(at + 4) > in_size)
            die("a property does not end");
        return at + 12 + aligned(get(at + 4));
    case END_NODE:
    case NOP:
        return at + 4;
    default:
        die("a token is not one");
        return 0;
    }
}

// The offset after the node that begins at `at`.
static uint32_t after_node(uint32_t at)
{
    int depth = 0;
    do {
        uint32_t token = get(at);
        depth += token == BEGIN_NODE ? 1 : token == END_NODE ? -1 : 0;
        at = after(at);
    } while (depth != 0);
    return at;
}

// The processor node at `at` once more, as processor `mpidr`.
static void put_cpu(uint32_t at, uint32_t mpidr)
{
    char name[16];
    uint32_t end = after_node(at);

    put(BEGIN_NODE);
    snprintf(name, sizeof(name), "cpu@%x", mpidr);
    memcpy(out + out_size, name, strlen(name));
    out_size += aligned((uint32_t)strlen(name) + 1);
    for (at = after(at); at < end; at = after(at)) {
        const char *prop = get(at) == PROP ? string(strings + get(at + 8)) : "";
        // Only /cpus/cpu-map names a processor by its phandle.
        if (strcmp(prop, "phandle") == 0)
            continue;
        copy(at, after(at));
        if (strcmp(prop, "reg") == 0)
            set(out_size - 4, mpidr);
    }
}

static uint8_t *read_file(const char *path, uint32_t *size)
{
    FILE *file = fopen(path, "rb");
    uint8_t *data = calloc(1, 1u << 24);
    if (file == NULL || data == NULL)
        die("the tree cannot be opened");
    *size = (uint32_t)fread(data, 1, 1u << 24, file);
    fclose(file);
    return data;
}

int main(int argc, char **argv)
{
    if (argc < 4) {
        fprintf(stderr, "usage: fdt-cpus IN.dtb OUT.dtb MPIDR...\n");
        return 2;
    }
    in = read_file(argv[1], &in_size);
    if (get(0) != 0xd00dfeedu)
        die("not a device tree");
    strings = get(OFF_STRINGS);
    out = calloc(1, (size_t)in_size + (size_t)argc * 4096);
    if (out == NULL)
        die("no memory");

    // The header, the reserved memory, the structure and the strings.
    copy(0, HEADER_SIZE);
    set(OFF_RESERVED, out_size);
    uint32_t at = get(OFF_RESERVED);
    while (get(at) | get(at + 4) | get(at + 8) | get(at + 12)) {
        copy(at, at + 16);
        at += 16;
    }
    copy(at, at + 16);
    uint32_t structure = out_size;
    set(OFF_STRUCT, structure);
    int depth = 0, in_cpus = 0, done = 0;
    for (at = get(OFF_STRUCT); get(at) != END; at = after(at)) {
        uint32_t token = get(at);
        if (token == BEGIN_NODE && depth == 1)
            in_cpus = strcmp(string(at + 4), "cpus") == 0;
        // Everything below /cpus goes; the first processor is the pattern.
        while (in_cpus && depth == 2 && get(at) == BEGIN_NODE) {
            if (!done && strncmp(string(at + 4), "cpu@", 4) == 0) {
                for (int i = 3; i < argc; i++)
                    put_cpu(at, (uint32_t)strtoul(argv[i], NULL, 0));
                done = 1;
            }
            at = after_node(at);
        }
        token = get(at);
        depth += token == BEGIN_NODE ? 1 : token == END_NODE ? -1 : 0;
        copy(at, after(at));
    }
    if (!done)
        die("the tree has no processor");
    put(END);
    set(SIZE_STRUCT, out_size - structure);
    set(OFF_STRINGS, out_size);
    copy(strings, strings + get(SIZE_STRINGS));
    set(TOTAL, out_size);

    FILE *file = fopen(argv[2], "wbx");
    if (file == NULL || fwrite(out, 1, out_size, file) != out_size || fclose(file) != 0)
        die("the new tree cannot be written");
    return 0;
}
