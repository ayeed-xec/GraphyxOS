// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
#ifndef LOADER_FDT_H
#define LOADER_FDT_H

#include <stdint.h>

/*
 * A read-only flattened device tree (Devicetree Specification v0.4, chapter
 * 5), as the firmware publishes it in the UEFI configuration table. Every
 * walk is bounded by the blob's own sizes; a malformed blob is refused, never
 * followed. Nodes are named by their offset into the structure block.
 */

#define FDT_MAGIC 0xd00dfeedu
#define FDT_ERR -1

struct fdt {
    const uint8_t *blob;
    uint32_t size;
    uint32_t off_struct;
    uint32_t size_struct;
    uint32_t off_strings;
    uint32_t size_strings;
};

// 0 when blob holds a version >= 17 tree inside [blob, blob + limit).
int fdt_open(struct fdt *fdt, const void *blob, uint64_t limit);

// The node at path ("/", "/cpus", "/cpus/cpu@0"), matched on whole names or on
// the part before '@'; FDT_ERR when absent.
int fdt_path(const struct fdt *fdt, const char *path);

// The first node after `after` (-1: from the start) whose "compatible" list
// contains `compatible`.
int fdt_compatible(const struct fdt *fdt, int after, const char *compatible);

// The first child of `node` whose name starts with `prefix`.
int fdt_child(const struct fdt *fdt, int node, const char *prefix);

// How many children of `node` have a name that starts with `prefix`.
uint32_t fdt_child_count(const struct fdt *fdt, int node, const char *prefix);

// A property of `node`: its value and length, or 0.
const uint8_t *fdt_prop(const struct fdt *fdt, int node, const char *name, uint32_t *length);

// The parent of `node`, or FDT_ERR for the root.
int fdt_parent(const struct fdt *fdt, int node);

// The cell counts that apply to `node`'s reg (its parent's #address-cells and
// #size-cells; the defaults 2 and 1 when the parent has none).
void fdt_cells(const struct fdt *fdt, int node, uint32_t *address_cells, uint32_t *size_cells);

// Entry `index` of `node`'s reg; 0 on success.
int fdt_reg(const struct fdt *fdt, int node, uint32_t index, uint64_t *base, uint64_t *size);

// A big-endian 32-bit cell.
uint32_t fdt_be32(const uint8_t *p);

#endif
