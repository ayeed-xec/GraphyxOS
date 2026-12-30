/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef MODEL_H
#define MODEL_H

/*
 * What a volume should hold after a row of operations, in plain memory: files, directories, names
 * and attributes. It says what each operation has to answer, from Docs/design/apfs/probes.md and
 * POSIX, not from the library.
 */

#include <apfs/edit.h>

#include <stdint.h>

#define MODEL_NODES 512u
#define MODEL_NAMES 1024u
#define MODEL_ATTRIBUTES 6u
#define MODEL_NAME_BYTES 300u

struct model_attribute {
    int exists;
    uint32_t len;
    uint8_t *value;
};

struct model_node {
    uint64_t ino; /* 0: this place is free */
    uint32_t kind;
    uint32_t links; /* names; a directory has one */
    uint16_t mode;
    uint32_t owner;
    uint32_t group;
    uint32_t flags;
    uint64_t create_time;
    uint64_t mod_time;
    uint64_t change_time;
    uint64_t access_time;
    uint64_t size;
    uint8_t *data;
    char target[1024];
    struct model_attribute attribute[MODEL_ATTRIBUTES];
};

struct model_name {
    int node; /* -1: this place is free */
    int dir;
    uint32_t len;
    uint8_t name[MODEL_NAME_BYTES];
};

struct model {
    int folds; /* case */
    uint32_t names;
    struct model_node node[MODEL_NODES]; /* the first is the root */
    struct model_name name[MODEL_NAMES];
};

extern const char *const model_attribute_names[MODEL_ATTRIBUTES];

void model_init(struct model *m, int folds, const struct apfs_file_info *root);
/* The model of a volume that such a workload has changed. Hidden inodes are not in it. */
int model_load(struct model *m, const struct apfs_volume *vol);
void model_free(struct model *m);
int model_find(const struct model *m, int dir, const uint8_t *name, uint32_t len);
uint32_t model_entries(const struct model *m, int dir);

/* These say what the library has to answer, and change nothing unless that is APFS_ERR_OK. A
   removal can leave a node without a name: *gone is its place, else -1. */
int model_make(struct model *m, int dir, const uint8_t *name, uint32_t len,
               const struct apfs_new_file *file, uint64_t ino);
int model_link(struct model *m, int node, int dir, const uint8_t *name, uint32_t len,
               uint64_t time);
int model_remove(struct model *m, int dir, const uint8_t *name, uint32_t len, int directory,
                 uint64_t time, int *gone);
int model_rename(struct model *m, int from_dir, const uint8_t *from, uint32_t from_len, int to_dir,
                 const uint8_t *to, uint32_t to_len, uint32_t flags, uint64_t time, int *gone);
void model_forget(struct model *m, int node);
void model_resize(struct model *m, int node, uint64_t size);
int model_set_attribute(struct model *m, int node, uint32_t which, const uint8_t *value,
                        uint32_t len, uint32_t flags, uint64_t time);
void model_set_flags(struct model *m, int node, uint32_t flags);

/* A number for all that is below the root: equal for a model and a volume that holds the same. */
uint64_t model_digest(const struct model *m);
/* Of a volume; 0 when it cannot be read. */
uint64_t volume_digest(const struct apfs_volume *vol);
/* The first difference as a line of text, empty when there is none. */
void model_compare(const struct model *m, const struct apfs_volume *vol, char *text, size_t cap);

#endif
