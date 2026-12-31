/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Every directory on the way is held open while the next one is looked up in
 * it, so what was checked is what is used: no path is resolved twice, also not
 * the part that the client's program and a bundle below its main bundle share.
 */

#include "bundle.h"
#include "launchd.h"

#include <errno.h>
#include <string.h>
#include <sys/stat.h>

#define COMPONENT_MAX 256 /* with the NUL */
#define CLIENT_PATH_MAX 4096
#define SERVICE_NAME_MAX 128
#define ENVIRONMENT_BYTES_MAX (512u * 1024u) /* half of what exec takes */
#define ROOT_DIRECTORY (-1)
#define PROGRAM_DIRECTORY "/Contents/MacOS"
#define NAME_VARIABLE "XPC_SERVICE_NAME"

/* Notes a failed allocation, which plist_parse reports like a bad file. */
struct watched_alloc {
    const struct alloc *mem;
    bool failed;
};

struct reader {
    const struct bundle_files *files;
    struct alloc mem;
    struct watched_alloc watch;
    const char *why;
};

#define ADMINISTRATORS 80 /* the group admin; its members can become root */

/* Who may own a file besides root. Without strict, only directories are asked for. */
struct rule {
    bool strict;
    uid_t owner;
};

/*
 * The directories that lead to a bundle. Whoever can rename an entry of one can
 * put another bundle in the place of the one that was checked, so only root,
 * the client, the owner of the bundle and the administrators may. The owner is
 * known only at the end of the way: until then `other` is who it has to be.
 */
struct way {
    uid_t client;
    bool has_other;
    uid_t other;
};

static void *watched_allocate(void *ctx, size_t size)
{
    struct watched_alloc *watch = ctx;
    void *p = watch->mem->alloc(watch->mem->ctx, size);

    watch->failed = watch->failed || p == NULL;
    return p;
}

static void *watched_reallocate(void *ctx, void *ptr, size_t size)
{
    struct watched_alloc *watch = ctx;
    void *p = watch->mem->realloc(watch->mem->ctx, ptr, size);

    watch->failed = watch->failed || p == NULL;
    return p;
}

static void watched_free(void *ctx, void *ptr)
{
    struct watched_alloc *watch = ctx;

    watch->mem->free(watch->mem->ctx, ptr);
}

static int refuse(struct reader *r, int error, const char *why)
{
    r->why = why;
    return error;
}

static bool is_shortage(int error)
{
    return error == ENOMEM || error == EMFILE || error == ENFILE || error == EAGAIN;
}

/* ---- paths ---- */

static bool has_suffix(const char *s, size_t length, const char *suffix)
{
    size_t n = strlen(suffix);

    return length > n && memcmp(s + length - n, suffix, n) == 0;
}

/* Copies the component *path starts with, after its slash, and moves past it. */
static bool take_component(const char **path, char name[COMPONENT_MAX])
{
    const char *start = *path + 1;
    size_t length;

    if (**path != '/') {
        return false;
    }
    length = strcspn(start, "/");
    if (length == 0 || length >= COMPONENT_MAX) {
        return false;
    }
    memcpy(name, start, length);
    name[length] = '\0';
    *path = start + length;
    return strcmp(name, ".") != 0 && strcmp(name, "..") != 0;
}

static bool path_is_plain(const char *path, size_t max)
{
    char name[COMPONENT_MAX];

    if (path == NULL || path[0] != '/' || strnlen(path, max) == max) {
        return false;
    }
    while (*path != '\0') {
        if (!take_component(&path, name)) {
            return false;
        }
    }
    return true;
}

/* The length of <X> in <X>/Contents/MacOS/<program>, or 0. */
static size_t main_bundle_length(const char *program)
{
    static const char *const kinds[] = {".app", ".xpc", ".bundle"};
    size_t length = (size_t)(strrchr(program, '/') - program);
    const char *name;
    size_t i;

    if (!has_suffix(program, length, PROGRAM_DIRECTORY)) {
        return 0;
    }
    length -= sizeof(PROGRAM_DIRECTORY) - 1;
    name = program + length;
    while (name[-1] != '/') {
        name--;
    }
    for (i = 0; i < sizeof(kinds) / sizeof(kinds[0]); i++) {
        if (has_suffix(name, (size_t)(program + length - name), kinds[i])) {
            return length;
        }
    }
    return 0;
}

/*
 * True for <F>.framework[/Versions/<v>]/XPCServices/<name>.xpc, and for the same
 * in a framework that is itself in the Frameworks directory of another one.
 */
static bool in_framework(const char *path)
{
    char name[COMPONENT_MAX];

    for (;;) {
        if (!take_component(&path, name) || !has_suffix(name, strlen(name), ".framework") ||
            !take_component(&path, name)) {
            return false;
        }
        if (strcmp(name, "Versions") == 0 &&
            (!take_component(&path, name) || !take_component(&path, name))) {
            return false;
        }
        if (strcmp(name, "XPCServices") == 0) {
            return take_component(&path, name) && *path == '\0';
        }
        if (strcmp(name, "Frameworks") != 0) {
            return false;
        }
    }
}

/* The length of the directory of frameworks the bundle belongs to, or 0. */
static size_t frameworks_length(const char *path)
{
    static const char *const directories[] = {
        "/System/Library/Frameworks",
        "/System/Library/PrivateFrameworks",
        "/Library/Frameworks",
    };
    size_t i;

    for (i = 0; i < sizeof(directories) / sizeof(directories[0]); i++) {
        size_t n = strlen(directories[i]);

        if (strncmp(path, directories[i], n) == 0 && path[n] == '/') {
            return in_framework(path + n) ? n : 0;
        }
    }
    return 0;
}

/* ---- files ---- */

static int check_node(struct reader *r, const struct bundle_node *node, enum bundle_node_type type,
                      const struct rule *rule)
{
    if (node->type != type) {
        return type == BUNDLE_NODE_DIRECTORY ? refuse(r, ENOTDIR, "not a directory")
                                             : refuse(r, EINVAL, "not a regular file");
    }
    if (!rule->strict) {
        return 0;
    }
    if (node->uid != 0 && node->uid != rule->owner) {
        return refuse(r, EACCES, "belongs to another user");
    }
    if ((node->mode & 022) != 0) {
        return refuse(r, EACCES, "writable by group or others");
    }
    return 0;
}

static int open_node(struct reader *r, int directory, const char *name, enum bundle_node_type type,
                     const struct rule *rule, int *handle, struct bundle_node *node)
{
    int error = r->files->open(r->files->ctx, directory, name, handle, node);

    if (error != 0) {
        return refuse(r, error,
                      error == ELOOP       ? "a symbolic link"
                      : is_shortage(error) ? "out of resources"
                                           : "a file cannot be opened");
    }
    error = check_node(r, node, type, rule);
    if (error != 0) {
        r->files->close(r->files->ctx, *handle);
    }
    return error;
}

static void leave(struct reader *r, int *directory)
{
    if (*directory != ROOT_DIRECTORY) {
        r->files->close(r->files->ctx, *directory);
        *directory = ROOT_DIRECTORY;
    }
}

/* Replaces *directory with the one called name in it; closes both on failure. */
static int enter(struct reader *r, int *directory, const char *name, const struct rule *rule,
                 struct bundle_node *node)
{
    int next;
    int error = open_node(r, *directory, name, BUNDLE_NODE_DIRECTORY, rule, &next, node);

    leave(r, directory);
    if (error == 0) {
        *directory = next;
    }
    return error;
}

/* node leads to the bundle. */
static int check_way(struct reader *r, struct way *way, const struct bundle_node *node)
{
    uint32_t writers = node->mode & 022;

    if (node->uid != 0 && node->uid != way->client) {
        if (way->has_other && way->other != node->uid) {
            return refuse(r, EACCES, "below a directory of another user");
        }
        way->has_other = true;
        way->other = node->uid;
    }
    /* In a sticky directory only an entry's owner can rename it. */
    if (writers == 0 || (node->mode & S_ISVTX) != 0 ||
        (writers == 020 && node->gid == ADMINISTRATORS)) {
        return 0;
    }
    return refuse(r, EACCES, "below a directory that others can write");
}

static int check_way_end(struct reader *r, const struct way *way, const struct rule *rule)
{
    if (way->has_other && way->other != rule->owner) {
        return refuse(r, EACCES, "below a directory of another user");
    }
    return 0;
}

/* Enters the directories above the last component of a plain path that ends at end. */
static int enter_way(struct reader *r, int *directory, const char **path, const char *end,
                     struct way *way)
{
    static const struct rule any = {false, 0};
    struct bundle_node node;
    char name[COMPONENT_MAX];

    for (;;) {
        const char *next = *path;
        int error;

        (void)take_component(&next, name);
        if (next >= end) {
            return 0;
        }
        *path = next;
        error = enter(r, directory, name, &any, &node);
        if (error == 0) {
            error = check_way(r, way, &node);
        }
        if (error != 0) {
            leave(r, directory);
            return error;
        }
    }
}

/* Enters the components of a plain path, which all obey rule, below *directory. */
static int enter_path(struct reader *r, int *directory, const char *path, const struct rule *rule)
{
    struct bundle_node node;
    char name[COMPONENT_MAX];
    int error = 0;

    while (error == 0 && *path != '\0') {
        (void)take_component(&path, name);
        error = enter(r, directory, name, rule, &node);
    }
    return error;
}

/*
 * Below the client's main bundle, which path names up to below. The directories
 * of the client's program tell who owns it, and stay open for the bundle. They
 * tell nothing about a client that changed its ids: its program can be a link that a user
 * made to a set-user-ID or set-group-ID program, in a bundle of their own. With the second
 * kind that user is even the client, and has a group that is not theirs. Only what root
 * made is good enough then.
 */
static int open_in_main_bundle(struct reader *r, const char *path, const char *below,
                               const struct bundle_request *request, int *directory,
                               struct rule *rule)
{
    static const struct rule any = {false, 0};
    static const char *const names[] = {"Contents", "MacOS"};
    enum { LEVELS = 3 };
    int handles[LEVELS] = {ROOT_DIRECTORY, ROOT_DIRECTORY, ROOT_DIRECTORY};
    struct bundle_node nodes[LEVELS];
    struct bundle_node node;
    const char *program = strrchr(request->client_program, '/') + 1;
    struct way way = {request->client_changed_ids ? 0 : request->client_uid, false, 0};
    int shared = 0;
    int file;
    int error;
    int i;

    error = enter_way(r, &handles[0], &path, below, &way);
    if (error == 0) {
        char name[COMPONENT_MAX];

        (void)take_component(&path, name);
        error = enter(r, &handles[0], name, &any, &nodes[0]);
    }
    for (i = 1; error == 0 && i < LEVELS; i++) {
        error = open_node(r, handles[i - 1], names[i - 1], BUNDLE_NODE_DIRECTORY, &any, &handles[i],
                          &nodes[i]);
        if (error != 0) {
            handles[i] = ROOT_DIRECTORY;
        }
    }
    if (error == 0) {
        error = open_node(r, handles[LEVELS - 1], program, BUNDLE_NODE_FILE, &any, &file, &node);
    }
    if (error == 0) {
        rule->owner = request->client_changed_ids ? 0 : node.uid;
        r->files->close(r->files->ctx, file);
        error = check_node(r, &nodes[0], BUNDLE_NODE_DIRECTORY, rule);
    }
    if (error == 0) {
        error = check_way_end(r, &way, rule);
    }
    while (error == 0 && shared < LEVELS - 1) {
        const char *next = below;
        char name[COMPONENT_MAX];

        if (!take_component(&next, name) || strcmp(name, names[shared]) != 0) {
            break;
        }
        below = next;
        shared++;
        error = check_node(r, &nodes[shared], BUNDLE_NODE_DIRECTORY, rule);
    }
    if (error == 0) {
        *directory = handles[shared];
        handles[shared] = ROOT_DIRECTORY;
    }
    for (i = 0; i < LEVELS; i++) {
        leave(r, &handles[i]);
    }
    return error != 0 ? error : enter_path(r, directory, below, rule);
}

/* Checks 1 to 3: opens the bundle's directory and says who may own its files. */
static int open_bundle(struct reader *r, const struct bundle_request *request, int *directory,
                       struct rule *rule)
{
    const char *path = request->path;
    size_t length = main_bundle_length(request->client_program);
    struct way way = {0, false, 0};
    int error;

    *directory = ROOT_DIRECTORY;
    rule->strict = true;
    rule->owner = 0;
    if (length > 0 && strncmp(path, request->client_program, length) == 0 && path[length] == '/') {
        return open_in_main_bundle(r, path, path + length, request, directory, rule);
    }
    length = frameworks_length(path);
    if (length == 0) {
        return refuse(r, EPERM, "not in the client's bundle nor in a system framework");
    }
    error = enter_way(r, directory, &path, path + length, &way);
    if (error == 0) {
        error = check_way_end(r, &way, rule);
    }
    if (error != 0) {
        leave(r, directory);
        return error;
    }
    return enter_path(r, directory, path, rule);
}

/* ---- Info.plist ---- */

static int read_info(struct reader *r, int contents, const struct rule *rule, struct plist **info)
{
    struct bundle_node node;
    unsigned char *bytes = NULL;
    size_t length = 0;
    int file;
    int error = open_node(r, contents, "Info.plist", BUNDLE_NODE_FILE, rule, &file, &node);

    if (error != 0) {
        return error;
    }
    if (node.size > MAX_PLIST_BYTES) {
        error = refuse(r, EFBIG, "Info.plist is larger than 1 MB");
    }
    else {
        error = r->files->read(r->files->ctx, file, MAX_PLIST_BYTES, &bytes, &length);
        if (error != 0) {
            error = refuse(r, error, "Info.plist cannot be read");
        }
    }
    r->files->close(r->files->ctx, file);
    if (error != 0) {
        return error;
    }
    *info = plist_parse(&r->mem, bytes, length, &r->why);
    r->mem.free(r->mem.ctx, bytes);
    if (*info == NULL) {
        return r->watch.failed ? ENOMEM : EINVAL;
    }
    return 0;
}

static bool is_string(const struct plist *value, const char *text)
{
    return value != NULL && value->type == PLIST_STRING && strcmp(value->u.string.bytes, text) == 0;
}

/* Copies EnvironmentVariables, which may not change the service's name. */
static int read_environment(struct reader *r, const struct plist *variables, struct bundle *out)
{
    size_t total = 0;
    size_t i;

    if (variables == NULL) {
        return 0;
    }
    if (variables->type != PLIST_DICT) {
        return refuse(r, EINVAL, "EnvironmentVariables is not a dictionary");
    }
    if (variables->u.dict.count > MAX_ENV) {
        return refuse(r, E2BIG, "too many EnvironmentVariables");
    }
    out->envp = r->mem.alloc(r->mem.ctx, (variables->u.dict.count + 1) * sizeof(*out->envp));
    if (out->envp == NULL) {
        return refuse(r, ENOMEM, "out of memory");
    }
    out->envp[0] = NULL;
    for (i = 0; i < variables->u.dict.count; i++) {
        const char *name = variables->u.dict.keys[i];
        const struct plist *value = variables->u.dict.values[i];
        size_t length = strlen(name);
        char *entry;

        if (length == 0 || strchr(name, '=') != NULL || value->type != PLIST_STRING) {
            return refuse(r, EINVAL, "EnvironmentVariables has an entry that is no variable");
        }
        total += length + value->u.string.len + 2;
        if (total > ENVIRONMENT_BYTES_MAX) {
            return refuse(r, E2BIG, "EnvironmentVariables is too long");
        }
        if (strcmp(name, NAME_VARIABLE) == 0) {
            continue;
        }
        entry = r->mem.alloc(r->mem.ctx, length + value->u.string.len + 2);
        if (entry == NULL) {
            return refuse(r, ENOMEM, "out of memory");
        }
        memcpy(entry, name, length);
        entry[length] = '=';
        memcpy(entry + length + 1, value->u.string.bytes, value->u.string.len);
        entry[length + 1 + value->u.string.len] = '\0';
        out->envp[out->nenvp++] = entry;
        out->envp[out->nenvp] = NULL;
    }
    return 0;
}

static int read_service_keys(struct reader *r, const struct plist *info, struct bundle *out)
{
    const struct plist *service = plist_dict_get(info, "XPCService");
    const struct plist *value;

    if (service == NULL) {
        return 0;
    }
    if (service->type != PLIST_DICT) {
        return refuse(r, EINVAL, "XPCService is not a dictionary");
    }
    value = plist_dict_get(service, "ServiceType");
    if (is_string(value, "User") || is_string(value, "System")) {
        return refuse(r, ENOTSUP, "ServiceType User and System are not supported yet");
    }
    if (value != NULL && !is_string(value, "Application")) {
        return refuse(r, EINVAL, "ServiceType is unknown");
    }
    value = plist_dict_get(service, "RunLoopType");
    if (is_string(value, "NSRunLoop")) {
        out->run_loop = BUNDLE_RUN_LOOP_NS;
    }
    else if (value != NULL && !is_string(value, "dispatch_main")) {
        return refuse(r, EINVAL, "RunLoopType is unknown");
    }
    value = plist_dict_get(service, "JoinExistingSession");
    if (value != NULL) {
        if (value->type != PLIST_BOOL) {
            return refuse(r, EINVAL, "JoinExistingSession is not a boolean");
        }
        out->join_existing_session = value->u.boolean;
    }
    return read_environment(r, plist_dict_get(service, "EnvironmentVariables"), out);
}

/* Check 4. *executable points into info. */
static int read_keys(struct reader *r, const struct plist *info, const char *name,
                     const char **executable, struct bundle *out)
{
    const struct plist *value;

    if (info->type != PLIST_DICT) {
        return refuse(r, EINVAL, "Info.plist is not a dictionary");
    }
    if (!is_string(plist_dict_get(info, "CFBundleIdentifier"), name)) {
        return refuse(r, EINVAL, "CFBundleIdentifier is not the service's name");
    }
    if (!is_string(plist_dict_get(info, "CFBundlePackageType"), "XPC!")) {
        return refuse(r, EINVAL, "CFBundlePackageType is not XPC!");
    }
    value = plist_dict_get(info, "CFBundleExecutable");
    if (value == NULL || value->type != PLIST_STRING || value->u.string.len == 0 ||
        value->u.string.len >= COMPONENT_MAX || strchr(value->u.string.bytes, '/') != NULL ||
        is_string(value, ".") || is_string(value, "..")) {
        return refuse(r, EINVAL, "CFBundleExecutable is not a file name");
    }
    *executable = value->u.string.bytes;
    return read_service_keys(r, info, out);
}

/* Check 5. */
static int check_program(struct reader *r, int programs, const char *path, const char *executable,
                         const struct rule *rule, struct bundle *out)
{
    size_t path_length = strlen(path);
    size_t directory_length = sizeof(PROGRAM_DIRECTORY) - 1;
    size_t name_length = strlen(executable);
    size_t size = path_length + directory_length + 1 + name_length + 1;
    struct bundle_node node;
    int file;
    int error = open_node(r, programs, executable, BUNDLE_NODE_FILE, rule, &file, &node);

    if (error != 0) {
        return error;
    }
    r->files->close(r->files->ctx, file);
    if ((node.mode & 0111) == 0) {
        return refuse(r, EACCES, "the program is not executable");
    }
    if (size > BUNDLE_PATH_MAX) {
        return refuse(r, ENAMETOOLONG, "the program's path is too long");
    }
    out->program = r->mem.alloc(r->mem.ctx, size);
    if (out->program == NULL) {
        return refuse(r, ENOMEM, "out of memory");
    }
    memcpy(out->program, path, path_length);
    memcpy(out->program + path_length, PROGRAM_DIRECTORY "/", directory_length + 1);
    memcpy(out->program + path_length + directory_length + 1, executable, name_length + 1);
    return 0;
}

static int check_request(struct reader *r, const struct bundle_request *request)
{
    if (!path_is_plain(request->path, BUNDLE_PATH_MAX) ||
        !has_suffix(strrchr(request->path, '/') + 1, strlen(strrchr(request->path, '/') + 1),
                    ".xpc")) {
        return refuse(r, EINVAL, "not the path of an XPC service bundle");
    }
    if (request->name == NULL || request->name[0] == '\0' ||
        strnlen(request->name, SERVICE_NAME_MAX) == SERVICE_NAME_MAX) {
        return refuse(r, EINVAL, "not the name of a service");
    }
    if (!path_is_plain(request->client_program, CLIENT_PATH_MAX)) {
        return refuse(r, EINVAL, "the client's program has no usable path");
    }
    return 0;
}

int bundle_read(const struct alloc *mem, const struct bundle_files *files,
                const struct bundle_request *request, struct bundle *out, const char **why)
{
    struct reader r;
    struct bundle_node node;
    struct rule rule;
    struct plist *info = NULL;
    const char *executable = NULL;
    int directory = ROOT_DIRECTORY;
    int error;

    memset(out, 0, sizeof(*out));
    memset(&r, 0, sizeof(r));
    r.files = files;
    r.watch.mem = mem;
    r.mem.ctx = &r.watch;
    r.mem.alloc = watched_allocate;
    r.mem.realloc = watched_reallocate;
    r.mem.free = watched_free;

    error = check_request(&r, request);
    if (error == 0) {
        error = open_bundle(&r, request, &directory, &rule);
    }
    if (error == 0) {
        error = enter(&r, &directory, "Contents", &rule, &node);
    }
    if (error == 0) {
        error = read_info(&r, directory, &rule, &info);
    }
    if (error == 0) {
        error = read_keys(&r, info, request->name, &executable, out);
    }
    if (error == 0) {
        error = enter(&r, &directory, "MacOS", &rule, &node);
    }
    if (error == 0) {
        error = check_program(&r, directory, request->path, executable, &rule, out);
    }
    leave(&r, &directory);
    plist_free(&r.mem, info);
    if (error != 0) {
        bundle_free(mem, out);
    }
    if (why != NULL) {
        *why = error != 0 ? r.why : NULL;
    }
    return error;
}

void bundle_free(const struct alloc *mem, struct bundle *bundle)
{
    size_t i;

    for (i = 0; i < bundle->nenvp; i++) {
        mem->free(mem->ctx, bundle->envp[i]);
    }
    mem->free(mem->ctx, bundle->envp);
    mem->free(mem->ctx, bundle->program);
    memset(bundle, 0, sizeof(*bundle));
}
