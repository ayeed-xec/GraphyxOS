/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Reads and checks the bundle of an XPC service for one client, before xpcproxy
 * runs it (Docs/spec/launchd.md, "Checks of xpcproxy", ADR-258). Kernel-free:
 * files come through struct bundle_files, so the host suite and the fuzzer
 * give it any tree. Nothing here is trusted: not the path, not the name, not a
 * byte of the Info.plist.
 */

#ifndef LAUNCHD_BUNDLE_H
#define LAUNCHD_BUNDLE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

struct alloc;

enum bundle_node_type {
    BUNDLE_NODE_FILE,
    BUNDLE_NODE_DIRECTORY,
    BUNDLE_NODE_OTHER,
};

struct bundle_node {
    enum bundle_node_type type;
    uid_t uid;
    gid_t gid;
    uint32_t mode;
    uint64_t size;
};

/* Every call returns 0 or an errno value. A handle is 0 or more. */
struct bundle_files {
    void *ctx;
    /*
     * Opens one component below a directory (-1: the root directory "/") and
     * describes it. A symbolic link is ELOOP. Must not block on a special file.
     */
    int (*open)(void *ctx, int directory, const char *component, int *handle,
                struct bundle_node *node);
    /* Reads a whole file of at most cap bytes; *bytes is freed with mem. */
    int (*read)(void *ctx, int handle, size_t cap, unsigned char **bytes, size_t *length);
    void (*close)(void *ctx, int handle);
};

struct bundle_request {
    const char *path;           /* of the bundle, as the client named it */
    const char *name;           /* the service's name */
    const char *client_program; /* the client's program, as the kernel names it */
    uid_t client_uid;
    bool client_changed_ids; /* its ids are not those it was executed with */
};

enum bundle_run_loop {
    BUNDLE_RUN_LOOP_DISPATCH,
    BUNDLE_RUN_LOOP_NS,
};

struct bundle {
    char *program; /* absolute path */
    char **envp;   /* "NAME=value" of EnvironmentVariables, then NULL */
    size_t nenvp;
    enum bundle_run_loop run_loop;
    bool join_existing_session;
};

/*
 * Returns 0 and fills *out, or an errno value with *out empty and *why a static
 * reason. ENOMEM, EMFILE, ENFILE and EAGAIN are shortages; every other value
 * refuses the bundle.
 */
int bundle_read(const struct alloc *mem, const struct bundle_files *files,
                const struct bundle_request *request, struct bundle *out, const char **why);
void bundle_free(const struct alloc *mem, struct bundle *bundle);

#endif
