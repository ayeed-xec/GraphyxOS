// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
#include "dtree.h"
#include "util.h"

#include <stddef.h>

#define DT_NODE_HEADER_SIZE 8u
#define DT_PROP_HEADER_SIZE 36u

static int dt_fail(struct device_tree *dt)
{
    dt->error = 1;
    return -1;
}

static int dt_name_length(const char *name, uint32_t limit)
{
    uint32_t length = 0;
    if (name == NULL)
        return -1;
    while (length < limit && name[length] != '\0')
        length++;
    if (length == limit)
        return -1;
    return (int)length;
}

static uint32_t dt_align4(uint32_t value)
{
    return (value + 3u) & ~3u;
}

static struct dt_prop *dt_prop_at(const struct device_tree *dt, uint32_t index)
{
    return (struct dt_prop *)(void *)(dt->pool + (uint64_t)index * sizeof(struct dt_prop));
}

void dt_init(struct device_tree *dt, void *storage, uint64_t size, uint32_t max_nodes)
{
    fill_bytes(dt, 0, sizeof(*dt));
    uint64_t table = (uint64_t)max_nodes * sizeof(struct dt_node);
    if (storage == NULL || ((uintptr_t)storage & 7u) != 0 || max_nodes == 0 || table >= size ||
        size - table > UINT32_MAX) {
        dt->error = 1;
        return;
    }
    dt->nodes = storage;
    dt->node_capacity = max_nodes;
    dt->pool = (uint8_t *)storage + table;
    dt->pool_size = (uint32_t)(size - table);
}

int dt_root(struct device_tree *dt, const char *name)
{
    if (dt->error || dt->node_count != 0)
        return dt_fail(dt);
    return dt_node(dt, -1, name);
}

int dt_node(struct device_tree *dt, int parent, const char *name)
{
    if (dt->error)
        return -1;
    if (dt_name_length(name, DT_NODE_NAME_LENGTH) < 0)
        return dt_fail(dt);
    if (dt->node_count >= dt->node_capacity)
        return dt_fail(dt);
    if (parent < -1 || parent >= (int)dt->node_count)
        return dt_fail(dt);
    if (parent == -1 && dt->node_count != 0)
        return dt_fail(dt);

    uint32_t index = dt->node_count;
    struct dt_node *node = &dt->nodes[index];
    fill_bytes(node, 0, sizeof(*node));
    node->parent = parent;
    node->first_prop = DT_NONE;
    node->last_prop = DT_NONE;
    node->first_child = DT_NONE;
    node->last_child = DT_NONE;
    node->next_sibling = DT_NONE;
    dt->node_count++;

    if (parent >= 0) {
        struct dt_node *owner = &dt->nodes[parent];
        if (owner->last_child == DT_NONE)
            owner->first_child = index;
        else
            dt->nodes[owner->last_child].next_sibling = index;
        owner->last_child = index;
        owner->child_count++;
    }
    // XNU reaches a child by its "name" property, not by any header field
    // (Kernel/xnu/pexpert/gen/device_tree.c, DTGetChildEntry), so every node
    // carries its own name as its first property.
    if (dt_string(dt, (int)index, "name", name) != 0)
        return -1;
    return (int)index;
}

static struct dt_prop *dt_find(const struct device_tree *dt, int node, const char *name)
{
    if (node < 0 || node >= (int)dt->node_count)
        return NULL;
    for (uint32_t i = dt->nodes[node].first_prop; i != DT_NONE; i = dt_prop_at(dt, i)->next) {
        if (streq(dt_prop_at(dt, i)->name, name))
            return dt_prop_at(dt, i);
    }
    return NULL;
}

int dt_prop(struct device_tree *dt, int node, const char *name, const void *value, uint32_t length)
{
    if (dt->error)
        return -1;
    int name_length = dt_name_length(name, DT_PROP_NAME_LENGTH);
    if (name_length < 0)
        return dt_fail(dt);
    if (node < 0 || node >= (int)dt->node_count)
        return dt_fail(dt);
    if (length > 0 && value == NULL)
        return dt_fail(dt);
    // XNU looks a property up by name and takes the first match, so a second
    // one of the same name would be dead weight the kernel never sees.
    if (dt_find(dt, node, name) != NULL)
        return dt_fail(dt);
    uint64_t need = (uint64_t)dt->props_used + sizeof(struct dt_prop) + dt->values_used + length;
    if (need > dt->pool_size)
        return dt_fail(dt);

    uint32_t index = dt->prop_count;
    struct dt_prop *prop = dt_prop_at(dt, index);
    fill_bytes(prop, 0, sizeof(*prop));
    copy_bytes(prop->name, name, (uint64_t)name_length);
    prop->length = length;
    prop->next = DT_NONE;
    dt->values_used += length;
    prop->value_offset = dt->pool_size - dt->values_used;
    if (length > 0)
        copy_bytes(dt->pool + prop->value_offset, value, length);
    dt->props_used += (uint32_t)sizeof(struct dt_prop);
    dt->prop_count++;

    struct dt_node *owner = &dt->nodes[node];
    if (owner->last_prop == DT_NONE)
        owner->first_prop = index;
    else
        dt_prop_at(dt, owner->last_prop)->next = index;
    owner->last_prop = index;
    owner->prop_count++;
    return 0;
}

int dt_string(struct device_tree *dt, int node, const char *name, const char *value)
{
    int length = dt_name_length(value, 0x7fffffffu);
    if (length < 0)
        return dt_fail(dt);
    return dt_prop(dt, node, name, value, (uint32_t)length + 1u);
}

int dt_u32(struct device_tree *dt, int node, const char *name, uint32_t value)
{
    uint8_t cells[4];
    cells[0] = (uint8_t)value;
    cells[1] = (uint8_t)(value >> 8);
    cells[2] = (uint8_t)(value >> 16);
    cells[3] = (uint8_t)(value >> 24);
    return dt_prop(dt, node, name, cells, sizeof(cells));
}

static void dt_cells64(uint8_t cells[8], uint64_t value)
{
    for (uint32_t i = 0; i < 8; i++)
        cells[i] = (uint8_t)(value >> (8u * i));
}

int dt_u64(struct device_tree *dt, int node, const char *name, uint64_t value)
{
    uint8_t cells[8];
    dt_cells64(cells, value);
    return dt_prop(dt, node, name, cells, sizeof(cells));
}

int dt_set(struct device_tree *dt, int node, const char *name, const void *value, uint32_t length)
{
    if (dt->error)
        return -1;
    struct dt_prop *prop = dt_find(dt, node, name);
    if (prop == NULL || prop->length != length || (length > 0 && value == NULL))
        return -1;
    if (length > 0)
        copy_bytes(dt->pool + prop->value_offset, value, length);
    return 0;
}

int dt_set_u64(struct device_tree *dt, int node, const char *name, uint64_t value)
{
    uint8_t cells[8];
    dt_cells64(cells, value);
    return dt_set(dt, node, name, cells, sizeof(cells));
}

// A node's subtree is laid out depth first; the walk keeps no stack because a
// node records its parent and its next sibling.
static uint32_t dt_next(const struct device_tree *dt, uint32_t index)
{
    const struct dt_node *node = &dt->nodes[index];
    if (node->first_child != DT_NONE)
        return node->first_child;
    for (;;) {
        if (node->next_sibling != DT_NONE)
            return node->next_sibling;
        if (node->parent < 0)
            return DT_NONE;
        node = &dt->nodes[node->parent];
    }
}

uint32_t dt_size(const struct device_tree *dt)
{
    if (dt->error || dt->node_count == 0)
        return 0;
    uint64_t size = (uint64_t)dt->node_count * DT_NODE_HEADER_SIZE;
    for (uint32_t i = 0; i < dt->prop_count; i++)
        size += DT_PROP_HEADER_SIZE + dt_align4(dt_prop_at(dt, i)->length);
    if (size > UINT32_MAX)
        return 0;
    return (uint32_t)size;
}

static void dt_put_u32(uint8_t *place, uint32_t value)
{
    place[0] = (uint8_t)value;
    place[1] = (uint8_t)(value >> 8);
    place[2] = (uint8_t)(value >> 16);
    place[3] = (uint8_t)(value >> 24);
}

uint32_t dt_build(const struct device_tree *dt, void *buf, uint32_t capacity)
{
    uint8_t *out = buf;
    uint32_t size = dt_size(dt);
    uint32_t at = 0;

    if (size == 0 || out == NULL)
        return 0;
    if (((uintptr_t)out & 3u) != 0 || capacity < size)
        return 0;
    // Node 0 is the root and every node was added after its parent, so the
    // depth-first order below is the order XNU's walker expects: a node's
    // properties, then each child's whole subtree.
    for (uint32_t index = 0; index != DT_NONE; index = dt_next(dt, index)) {
        const struct dt_node *node = &dt->nodes[index];
        dt_put_u32(out + at, node->prop_count);
        dt_put_u32(out + at + 4, node->child_count);
        at += DT_NODE_HEADER_SIZE;
        for (uint32_t i = node->first_prop; i != DT_NONE; i = dt_prop_at(dt, i)->next) {
            const struct dt_prop *prop = dt_prop_at(dt, i);
            uint32_t padded = dt_align4(prop->length);
            copy_bytes(out + at, prop->name, DT_PROP_NAME_LENGTH);
            dt_put_u32(out + at + 32, prop->length);
            fill_bytes(out + at + DT_PROP_HEADER_SIZE, 0, padded);
            if (prop->length > 0)
                copy_bytes(out + at + DT_PROP_HEADER_SIZE, dt->pool + prop->value_offset,
                           prop->length);
            at += DT_PROP_HEADER_SIZE + padded;
        }
    }
    if (at != size)
        return 0;
    return at;
}
