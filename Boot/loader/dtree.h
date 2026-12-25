// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
#ifndef LOADER_DTREE_H
#define LOADER_DTREE_H

#include <stdint.h>

/*
 * A builder for XNU's flattened device tree (pexpert/pexpert/device_tree.h,
 * walked by Kernel/xnu/pexpert/gen/device_tree.c).
 *
 * Every node gets a "name" property automatically: XNU finds children by
 * comparing that property (device_tree.c, DTGetChildEntry) and
 * skipProperties() reports "no children" for a node with zero properties, so
 * a node without at least one property is unreachable.
 *
 * The builder works in memory the caller gives it and holds no pointer into
 * the caller's strings, so the tree's size comes from its content: the loader
 * builds the tree, asks for its size, and only then sizes the arena the
 * flattened tree is written to. Nodes, properties and values share the one
 * buffer; the builder fails (and stays failed) when it is full.
 */

#define DT_PROP_NAME_LENGTH 32
#define DT_NODE_NAME_LENGTH 64
#define DT_NONE 0xffffffffu

struct dt_prop {
    char name[DT_PROP_NAME_LENGTH];
    uint32_t length;
    uint32_t value_offset;
    uint32_t next;
};

struct dt_node {
    int32_t parent;
    uint32_t prop_count;
    uint32_t first_prop;
    uint32_t last_prop;
    uint32_t child_count;
    uint32_t first_child;
    uint32_t last_child;
    uint32_t next_sibling;
};

struct device_tree {
    // Nodes grow up from the start of the buffer, properties and values come
    // from the two ends of what is left.
    struct dt_node *nodes;
    uint32_t node_capacity;
    uint32_t node_count;
    uint8_t *pool;
    uint32_t pool_size;
    uint32_t props_used;  // bytes of struct dt_prop, from the pool's start
    uint32_t values_used; // bytes of values, from the pool's end
    uint32_t prop_count;
    int error;
};

/*
 * Starts an empty tree in [storage, storage + size); storage must be aligned
 * for a uint64_t. max_nodes bounds the node table carved from the front.
 */
void dt_init(struct device_tree *dt, void *storage, uint64_t size, uint32_t max_nodes);

/* Root is node 0 and must be added before any other node. Returns its index or -1. */
int dt_root(struct device_tree *dt, const char *name);

/* Adds a child of an existing node. Returns the new node's index or -1. */
int dt_node(struct device_tree *dt, int parent, const char *name);

/* Adds a property whose name and value are copied into the builder. Returns 0 or -1. */
int dt_prop(struct device_tree *dt, int node, const char *name, const void *value, uint32_t length);

/* String values include the terminating NUL, as XNU's strings do. */
int dt_string(struct device_tree *dt, int node, const char *name, const char *value);
int dt_u32(struct device_tree *dt, int node, const char *name, uint32_t value);
int dt_u64(struct device_tree *dt, int node, const char *name, uint64_t value);

/*
 * Replaces the value of a property that exists, keeping its length: the
 * tree's size is fixed before ExitBootServices, and values only the last
 * moments before the hand-off can supply (where the tree itself ended up, a
 * frequency measured after boot services stopped) are filled in afterwards.
 * Returns 0, or -1 when the node has no such property of that length.
 */
int dt_set(struct device_tree *dt, int node, const char *name, const void *value, uint32_t length);
int dt_set_u64(struct device_tree *dt, int node, const char *name, uint64_t value);

/* Size of the flattened blob, or 0 if the tree is invalid. */
uint32_t dt_size(const struct device_tree *dt);

/*
 * Flattens the tree into buf, which must be 4-byte aligned because XNU aligns
 * property values with an absolute-address mask
 * (Kernel/xnu/pexpert/gen/device_tree.c, next_prop). Returns the number of
 * bytes written, or 0 if the tree is invalid or does not fit.
 */
uint32_t dt_build(const struct device_tree *dt, void *buf, uint32_t capacity);

#endif
