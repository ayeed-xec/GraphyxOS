/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * src/bundle.c over a tree in memory. Every Info.plist is written as XML and is
 * tried a second time as a binary property list.
 */

#include "bundle.h"
#include "launchd.h"
#include "suite.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* ---- memory ---- */

struct memory {
    long live;
    long calls;
    long fail_at; /* 0: never */
    bool failed;
};

static bool memory_fails(struct memory *m)
{
    m->calls++;
    if (m->calls == m->fail_at) {
        m->failed = true;
        return true;
    }
    return false;
}

static void *memory_alloc(void *ctx, size_t size)
{
    struct memory *m = ctx;
    void *p = memory_fails(m) ? NULL : malloc(size);

    m->live += p != NULL;
    return p;
}

static void *memory_realloc(void *ctx, void *ptr, size_t size)
{
    struct memory *m = ctx;
    void *p = memory_fails(m) ? NULL : realloc(ptr, size);

    m->live += p != NULL && ptr == NULL;
    return p;
}

static void memory_free(void *ctx, void *ptr)
{
    struct memory *m = ctx;

    m->live -= ptr != NULL;
    free(ptr);
}

/* ---- tree ---- */

#define NODES_MAX 64
#define PATH_BYTES 1600
#define HANDLES_MAX 32
#define LINK_ERROR ELOOP

struct tree_node {
    char path[PATH_BYTES];
    enum bundle_node_type type;
    uid_t uid;
    gid_t gid;
    uint32_t mode;
    bool link;
    unsigned opened; /* in the current bundle_read */
};

struct tree {
    struct tree_node nodes[NODES_MAX];
    size_t count;
    int handles[HANDLES_MAX]; /* node, or -1 */
    size_t open_handles;
    uid_t client_uid;
    bool client_changed_ids;
    bool misuse; /* a handle that is not open, or no directory */
    const unsigned char *info;
    size_t info_length;
    uint64_t info_size; /* what the node says; 0: the length */
    struct memory memory;
    unsigned opens;
    unsigned fail_open_at; /* 0: never */
    int open_error;
    int read_error;
};

static struct tree_node *tree_find(struct tree *t, const char *path)
{
    size_t i;

    for (i = 0; i < t->count; i++) {
        if (strcmp(t->nodes[i].path, path) == 0) {
            return &t->nodes[i];
        }
    }
    return NULL;
}

/* Adds what is missing of path, directories owned by root, and returns the last node. */
static struct tree_node *tree_add(struct tree *t, const char *path, enum bundle_node_type type)
{
    struct tree_node *node = NULL;
    size_t length = strlen(path);
    size_t i;

    for (i = 1; i <= length; i++) {
        char part[PATH_BYTES];

        if (path[i] != '/' && path[i] != '\0') {
            continue;
        }
        memcpy(part, path, i);
        part[i] = '\0';
        node = tree_find(t, part);
        if (node == NULL) {
            if (t->count == NODES_MAX) {
                abort();
            }
            node = &t->nodes[t->count++];
            memset(node, 0, sizeof(*node));
            memcpy(node->path, part, i + 1);
            node->type = BUNDLE_NODE_DIRECTORY;
            node->mode = 0755;
        }
    }
    if (node != NULL) {
        node->type = type;
    }
    return node;
}

static struct tree_node *tree_handle(struct tree *t, int handle)
{
    if (handle < 0 || handle >= HANDLES_MAX || t->handles[handle] < 0) {
        t->misuse = true;
        return NULL;
    }
    return &t->nodes[t->handles[handle]];
}

static int tree_open(void *ctx, int directory, const char *component, int *handle,
                     struct bundle_node *out)
{
    struct tree *t = ctx;
    struct tree_node *parent = NULL;
    struct tree_node *node;
    char path[PATH_BYTES + 256];
    int i;

    if (directory != -1) {
        parent = tree_handle(t, directory);
        if (parent == NULL) {
            return EBADF;
        }
        if (parent->type != BUNDLE_NODE_DIRECTORY) {
            t->misuse = true;
            return ENOTDIR;
        }
    }
    if (component[0] == '\0' || strchr(component, '/') != NULL || strcmp(component, ".") == 0 ||
        strcmp(component, "..") == 0) {
        t->misuse = true;
        return EINVAL;
    }
    t->opens++;
    if (t->opens == t->fail_open_at) {
        return t->open_error;
    }
    if (strlen(component) > 255) {
        return ENAMETOOLONG;
    }
    snprintf(path, sizeof(path), "%s/%s", parent == NULL ? "" : parent->path, component);
    node = tree_find(t, path);
    if (node == NULL) {
        return ENOENT;
    }
    node->opened++;
    if (node->link) {
        return LINK_ERROR;
    }
    for (i = 0; i < HANDLES_MAX && t->handles[i] >= 0; i++) {
    }
    if (i == HANDLES_MAX) {
        return EMFILE;
    }
    t->handles[i] = (int)(node - t->nodes);
    t->open_handles++;
    *handle = i;
    out->type = node->type;
    out->uid = node->uid;
    out->gid = node->gid;
    out->mode = node->mode;
    out->size = t->info_size != 0 ? t->info_size : t->info_length;
    return 0;
}

static int tree_read(void *ctx, int handle, size_t cap, unsigned char **bytes, size_t *length)
{
    struct tree *t = ctx;
    struct tree_node *node = tree_handle(t, handle);

    if (node == NULL || node->type != BUNDLE_NODE_FILE) {
        t->misuse = true;
        return EBADF;
    }
    if (t->read_error != 0) {
        return t->read_error;
    }
    if (t->info_length > cap) {
        return EFBIG;
    }
    *bytes = memory_alloc(&t->memory, t->info_length + 1);
    if (*bytes == NULL) {
        return ENOMEM;
    }
    if (t->info_length > 0) {
        memcpy(*bytes, t->info, t->info_length);
    }
    *length = t->info_length;
    return 0;
}

static void tree_close(void *ctx, int handle)
{
    struct tree *t = ctx;

    if (tree_handle(t, handle) != NULL) {
        t->handles[handle] = -1;
        t->open_handles--;
    }
}

static struct alloc tree_memory(struct tree *t)
{
    struct alloc mem = {&t->memory, memory_alloc, memory_realloc, memory_free};

    return mem;
}

static int tree_bundle(struct tree *t, const char *path, const char *name, const char *client,
                       struct bundle *out, const char **why)
{
    struct bundle_files files = {t, tree_open, tree_read, tree_close};
    struct bundle_request request = {path, name, client, t->client_uid, t->client_changed_ids};
    struct alloc mem = tree_memory(t);
    static const struct bundle empty;
    size_t i;
    int error;

    for (i = 0; i < t->count; i++) {
        t->nodes[i].opened = 0;
    }
    t->opens = 0;
    memset(out, 0xa5, sizeof(*out));
    *why = "untouched";
    error = bundle_read(&mem, &files, &request, out, why);
    CHECK(!t->misuse);
    CHECK_INT(t->open_handles, 0);
    /* No path is looked up twice: a second look-up may find another file. */
    for (i = 0; i < t->count; i++) {
        if (t->nodes[i].opened > 1) {
            CHECK_INT(t->nodes[i].opened, 1);
        }
    }
    if (error == 0) {
        CHECK(*why == NULL);
        CHECK(out->program != NULL);
    }
    else {
        CHECK(*why != NULL && strcmp(*why, "untouched") != 0);
        CHECK(memcmp(out, &empty, sizeof(empty)) == 0);
        CHECK_INT(t->memory.live, 0);
    }
    return error;
}

/* Runs one request and returns its result, leaving nothing behind. */
static int tree_try(struct tree *t, const char *path, const char *name, const char *client)
{
    struct alloc mem = tree_memory(t);
    struct bundle out;
    const char *why;
    int error = tree_bundle(t, path, name, client, &out, &why);

    if (error == 0) {
        bundle_free(&mem, &out);
        CHECK_INT(t->memory.live, 0);
    }
    return error;
}

/* ---- Info.plist ---- */

struct bytes {
    unsigned char *data;
    size_t length;
    size_t offsets[MAX_PLIST_NODES];
    size_t objects;
};

static void put(struct bytes *b, uint64_t value, unsigned size)
{
    unsigned i;

    b->data = realloc(b->data, b->length + size);
    if (b->data == NULL) {
        abort();
    }
    for (i = 0; i < size; i++) {
        b->data[b->length++] = (unsigned char)(value >> (8 * (size - 1 - i)));
    }
}

static void put_marker(struct bytes *b, unsigned char type, size_t count)
{
    if (count < 15) {
        put(b, type | count, 1);
        return;
    }
    put(b, type | 15u, 1);
    put(b, 0x12, 1);
    put(b, count, 4);
}

static size_t put_string(struct bytes *b, const char *s, size_t length)
{
    size_t i;

    b->offsets[b->objects] = b->length;
    put_marker(b, 0x50, length);
    for (i = 0; i < length; i++) {
        put(b, (unsigned char)s[i], 1);
    }
    return b->objects++;
}

static size_t put_object(struct bytes *b, const struct plist *p)
{
    size_t refs[2 * 400];
    size_t count = 0;
    size_t i;

    switch (p->type) {
    case PLIST_DICT:
        count = p->u.dict.count;
        for (i = 0; i < count; i++) {
            refs[i] = put_string(b, p->u.dict.keys[i], strlen(p->u.dict.keys[i]));
        }
        for (i = 0; i < count; i++) {
            refs[count + i] = put_object(b, p->u.dict.values[i]);
        }
        b->offsets[b->objects] = b->length;
        put_marker(b, 0xd0, count);
        count *= 2;
        break;
    case PLIST_ARRAY:
        count = p->u.array.count;
        for (i = 0; i < count; i++) {
            refs[i] = put_object(b, p->u.array.items[i]);
        }
        b->offsets[b->objects] = b->length;
        put_marker(b, 0xa0, count);
        break;
    case PLIST_STRING:
        return put_string(b, p->u.string.bytes, p->u.string.len);
    case PLIST_INTEGER:
        b->offsets[b->objects] = b->length;
        put(b, 0x13, 1);
        put(b, (uint64_t)p->u.integer, 8);
        break;
    case PLIST_BOOL:
        b->offsets[b->objects] = b->length;
        put(b, p->u.boolean ? 9 : 8, 1);
        break;
    default:
        abort();
    }
    for (i = 0; i < count; i++) {
        put(b, refs[i], 2);
    }
    return b->objects++;
}

static void put_trailer(struct bytes *b, size_t top)
{
    size_t table = b->length;
    size_t i;

    for (i = 0; i < b->objects; i++) {
        put(b, b->offsets[i], 4);
    }
    put(b, 0, 6);
    put(b, 4, 1);
    put(b, 2, 1);
    put(b, b->objects, 8);
    put(b, top, 8);
    put(b, table, 8);
}

/* The binary form of an XML property list that parses, or NULL. */
static struct bytes *to_binary(const char *xml)
{
    struct memory memory = {0};
    struct alloc mem = {&memory, memory_alloc, memory_realloc, memory_free};
    struct plist *plist = plist_parse(&mem, (const unsigned char *)xml, strlen(xml), NULL);
    struct bytes *b;

    if (plist == NULL) {
        return NULL;
    }
    b = calloc(1, sizeof(*b));
    if (b == NULL) {
        abort();
    }
    put(b, 0x62706c6973743030, 8); /* bplist00 */
    put_trailer(b, put_object(b, plist));
    plist_free(&mem, plist);
    return b;
}

static void bytes_free(struct bytes *b)
{
    if (b != NULL) {
        free(b->data);
        free(b);
    }
}

#define S(key, value) "<key>" key "</key><string>" value "</string>"
#define ID S("CFBundleIdentifier", "com.example.worker")
#define KIND S("CFBundlePackageType", "XPC!")
#define RUNS S("CFBundleExecutable", "worker")
#define INFO(more) "<?xml version=\"1.0\"?><plist><dict>" ID KIND RUNS more "</dict></plist>"
#define XPC(more) INFO("<key>XPCService</key><dict>" more "</dict>")
#define VARIABLES(more) XPC("<key>EnvironmentVariables</key><dict>" more "</dict>")

#define NAME "com.example.worker"
#define APP "/Applications/Foo.app"
#define CLIENT APP "/Contents/MacOS/foo"
#define SERVICE APP "/Contents/XPCServices/worker.xpc"
#define USER 501

static const char good_info[] = XPC(S("ServiceType", "Application") S(
    "RunLoopType",
    "NSRunLoop") "<key>JoinExistingSession</key><true/>"
                 "<key>EnvironmentVariables</key><dict>" S("A", "1") S("EMPTY", "") S("E", "x=y") S(
                     "XPC_SERVICE_NAME", "com.example.other") "</dict>" S("Unknown", "is fine"));

static void set_info(struct tree *t, const char *xml)
{
    t->info = (const unsigned char *)xml;
    t->info_length = strlen(xml);
}

/* An application of the user USER with one service, and its plain Info.plist. */
static void tree_init(struct tree *t)
{
    size_t i;

    memset(t, 0, sizeof(*t));
    for (i = 0; i < HANDLES_MAX; i++) {
        t->handles[i] = -1;
    }
    tree_add(t, CLIENT, BUNDLE_NODE_FILE);
    tree_add(t, SERVICE "/Contents/Info.plist", BUNDLE_NODE_FILE)->mode = 0644;
    tree_add(t, SERVICE "/Contents/MacOS/worker", BUNDLE_NODE_FILE);
    for (i = 0; i < t->count; i++) {
        if (strncmp(t->nodes[i].path, APP, strlen(APP)) == 0) {
            t->nodes[i].uid = USER;
        }
    }
    /* as macOS has it: root's, and the administrators may write */
    tree_find(t, "/Applications")->mode = 0775;
    tree_find(t, "/Applications")->gid = 80;
    t->client_uid = USER;
    set_info(t, INFO(""));
}

static bool has_entry(const struct bundle *b, const char *entry)
{
    size_t i;

    for (i = 0; i < b->nenvp; i++) {
        if (strcmp(b->envp[i], entry) == 0) {
            return true;
        }
    }
    return false;
}

static void check_good_bundle(struct tree *t)
{
    struct alloc mem = tree_memory(t);
    struct bundle out;
    const char *why;
    int error = tree_bundle(t, SERVICE, NAME, CLIENT, &out, &why);

    CHECK_INT(error, 0);
    if (error != 0) {
        return;
    }
    CHECK(strcmp(out.program, SERVICE "/Contents/MacOS/worker") == 0);
    CHECK(out.run_loop == BUNDLE_RUN_LOOP_NS);
    CHECK(out.join_existing_session);
    CHECK_INT(out.nenvp, 3);
    CHECK(has_entry(&out, "A=1") && has_entry(&out, "EMPTY=") && has_entry(&out, "E=x=y"));
    CHECK(out.envp[out.nenvp] == NULL);
    bundle_free(&mem, &out);
    CHECK(out.program == NULL && out.envp == NULL);
    CHECK_INT(t->memory.live, 0);
}

static void test_good_bundle(void)
{
    struct tree t;
    struct bytes *binary = to_binary(good_info);
    struct alloc mem;
    struct bundle out;
    const char *why;

    tree_init(&t);
    set_info(&t, good_info);
    check_good_bundle(&t);
    CHECK(binary != NULL);
    t.info = binary->data;
    t.info_length = binary->length;
    check_good_bundle(&t);
    bytes_free(binary);

    set_info(&t, INFO(""));
    mem = tree_memory(&t);
    CHECK_INT(tree_bundle(&t, SERVICE, NAME, CLIENT, &out, &why), 0);
    CHECK(out.run_loop == BUNDLE_RUN_LOOP_DISPATCH);
    CHECK(!out.join_existing_session);
    CHECK_INT(out.nenvp, 0);
    bundle_free(&mem, &out);
}

/* ---- where a bundle may be ---- */

static void test_places(void)
{
#define FRAMEWORKS "/System/Library/Frameworks"
#define PRIVATE_FRAMEWORKS "/System/Library/PrivateFrameworks"
    static const struct {
        const char *path;
        const char *client;
        int error;
    } cases[] = {
        {SERVICE, CLIENT, 0},
        /* anywhere below the main bundle */
        {APP "/w.xpc", CLIENT, 0},
        {APP "/Contents/w.xpc", CLIENT, 0},
        {APP "/Contents/MacOS/w.xpc", CLIENT, 0},
        {APP "/Contents/MacOS2/w.xpc", CLIENT, 0},
        {APP "/Contents/Frameworks/K.framework/Versions/A/XPCServices/w.xpc", CLIENT, 0},
        {APP "/Contents/Library/Other.app/Contents/XPCServices/w.xpc", CLIENT, 0},
        {"/a/P.bundle/w.xpc", "/a/P.bundle/Contents/MacOS/p", 0},
        {"/Foo.app/w.xpc", "/Foo.app/Contents/MacOS/p", 0},
        /* a service is a client of the services in its own bundle, not of its neighbours */
        {SERVICE "/Contents/XPCServices/w.xpc", SERVICE "/Contents/MacOS/worker", 0},
        {APP "/Contents/XPCServices/w.xpc", SERVICE "/Contents/MacOS/worker", EPERM},
        {SERVICE, SERVICE "/Contents/MacOS/worker", EPERM},
        /* the program is in a bundle that is not its main bundle */
        {SERVICE, APP "/Contents/Helpers/foo", EPERM},
        {SERVICE, APP "/Contents/MacOS/more/foo", EPERM},
        {SERVICE, APP "/foo", EPERM},
        {"/Applications/Foo/w.xpc", "/Applications/Foo/Contents/MacOS/foo", EPERM},
        {"/Applications/.app/w.xpc", "/Applications/.app/Contents/MacOS/foo", EPERM},
        {"/Contents/MacOS/w.xpc", "/Contents/MacOS/foo", EPERM},
        /* names that only begin like the main bundle */
        {"/Applications/Foo.app2/w.xpc", CLIENT, EPERM},
        {"/Applications/Foo.ap/w.xpc", CLIENT, EPERM},
        {"/Applications/foo.app/w.xpc", CLIENT, EPERM},
        {"/Applications/Bar.app/w.xpc", CLIENT, EPERM},
        {"/Applications/w.xpc", CLIENT, EPERM},
        {"/w.xpc", CLIENT, EPERM},
        /* frameworks, for any client */
        {FRAMEWORKS "/K.framework/XPCServices/w.xpc", "/bin/ls", 0},
        {FRAMEWORKS "/K.framework/Versions/A/XPCServices/w.xpc", CLIENT, 0},
        {PRIVATE_FRAMEWORKS "/K.framework/Versions/A/XPCServices/w.xpc", "/bin/ls", 0},
        {"/Library/Frameworks/K.framework/Versions/A/XPCServices/w.xpc", "/bin/ls", 0},
        {FRAMEWORKS "/K.framework/Versions/A/Frameworks/L.framework/Versions/B/XPCServices/w.xpc",
         "/bin/ls", 0},
        {FRAMEWORKS "/w.xpc", "/bin/ls", EPERM},
        {FRAMEWORKS "/XPCServices/w.xpc", "/bin/ls", EPERM},
        {FRAMEWORKS "/K.framework/w.xpc", "/bin/ls", EPERM},
        {FRAMEWORKS "/K.framework/Versions/w.xpc", "/bin/ls", EPERM},
        {FRAMEWORKS "/K.framework/Versions/A/w.xpc", "/bin/ls", EPERM},
        {FRAMEWORKS "/K.framework/Versions/A/Resources/w.xpc", "/bin/ls", EPERM},
        {FRAMEWORKS "/K.framework/XPCServices/more/w.xpc", "/bin/ls", EPERM},
        {FRAMEWORKS "/K.framework/XPCServices/v.xpc/w.xpc", "/bin/ls", EPERM},
        {FRAMEWORKS "/.framework/XPCServices/w.xpc", "/bin/ls", EPERM},
        {FRAMEWORKS "/K.app/XPCServices/w.xpc", "/bin/ls", EPERM},
        {FRAMEWORKS "2/K.framework/XPCServices/w.xpc", "/bin/ls", EPERM},
        {"/Users/u/Library/Frameworks/K.framework/XPCServices/w.xpc", "/bin/ls", EPERM},
        {"/System/Library/K.framework/XPCServices/w.xpc", "/bin/ls", EPERM},
    };
    size_t i;

    for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        char path[PATH_BYTES + 64];
        struct tree t;
        int before = failures;

        tree_init(&t);
        tree_add(&t, cases[i].client, BUNDLE_NODE_FILE);
        snprintf(path, sizeof(path), "%s/Contents/Info.plist", cases[i].path);
        tree_add(&t, path, BUNDLE_NODE_FILE);
        snprintf(path, sizeof(path), "%s/Contents/MacOS/worker", cases[i].path);
        tree_add(&t, path, BUNDLE_NODE_FILE);
        CHECK_INT(tree_try(&t, cases[i].path, NAME, cases[i].client), cases[i].error);
        if (cases[i].error == EPERM) {
            CHECK_INT(t.opens, 0);
        }
        if (failures != before) {
            printf("  place %s for %s\n", cases[i].path, cases[i].client);
        }
    }
}

static void test_requests(void)
{
    static const char *const paths[] = {
        "",
        "/",
        "Applications/Foo.app/w.xpc",
        APP,
        APP "/",
        SERVICE "/",
        APP "//w.xpc",
        "/" SERVICE,
        APP "/./w.xpc",
        APP "/../Foo.app/w.xpc",
        APP "/Contents/..",
        APP "/.xpc",
        APP "/w.xpc2",
        APP "/w.XPC",
        APP "/w",
    };
    struct tree t;
    char text[PATH_BYTES];
    size_t i;

    tree_init(&t);
    for (i = 0; i < sizeof(paths) / sizeof(paths[0]); i++) {
        CHECK_INT(tree_try(&t, paths[i], NAME, CLIENT), EINVAL);
        CHECK_INT(t.opens, 0);
    }
    CHECK_INT(tree_try(&t, NULL, NAME, CLIENT), EINVAL);

    /* A component of 256 bytes, and a path of 1024. */
    memset(text, 'a', sizeof(text));
    memcpy(text, APP "/", strlen(APP) + 1);
    memcpy(text + strlen(APP) + 1 + 252, ".xpc", 5);
    CHECK_INT(tree_try(&t, text, NAME, CLIENT), EINVAL);
    memcpy(text + strlen(APP) + 1 + 251, ".xpc", 5);
    CHECK_INT(tree_try(&t, text, NAME, CLIENT), ENOENT);
    for (i = strlen(APP); i < 1024; i++) {
        text[i] = i % 2 == 0 ? 'a' : '/';
    }
    memcpy(text + 1024 - 5, "/.xpc", 6);
    text[1024 - 5] = 'b';
    text[1024 - 6] = '/';
    CHECK_INT(strlen(text), 1024);
    CHECK_INT(tree_try(&t, text, NAME, CLIENT), EINVAL);

    CHECK_INT(tree_try(&t, SERVICE, NULL, CLIENT), EINVAL);
    CHECK_INT(tree_try(&t, SERVICE, "", CLIENT), EINVAL);
    memset(text, 'n', 128);
    text[128] = '\0';
    CHECK_INT(tree_try(&t, SERVICE, text, CLIENT), EINVAL);
    CHECK_INT(t.opens, 0);
    text[127] = '\0';
    CHECK_INT(tree_try(&t, SERVICE, text, CLIENT), EINVAL);
    CHECK(t.opens > 0);

    CHECK_INT(tree_try(&t, SERVICE, NAME, NULL), EINVAL);
    CHECK_INT(tree_try(&t, SERVICE, NAME, ""), EINVAL);
    CHECK_INT(tree_try(&t, SERVICE, NAME, "/"), EINVAL);
    CHECK_INT(tree_try(&t, SERVICE, NAME, "foo"), EINVAL);
    CHECK_INT(tree_try(&t, SERVICE, NAME, APP "/Contents/../Contents/MacOS/foo"), EINVAL);
    CHECK_INT(tree_try(&t, SERVICE, NAME, APP "/Contents/MacOS/gone"), ENOENT);
}

/* The longest program path that exec takes is 1023 bytes. */
static void test_long_program_path(void)
{
    char path[BUNDLE_PATH_MAX];
    char name[PATH_BYTES + 64];
    size_t room;

    for (room = 1; room <= 2; room++) {
        /* 1024 - "/Contents/MacOS/" - "worker" - NUL */
        size_t length = 1024 - 16 - 6 - 1 + room - 1;
        struct tree t;
        size_t i;

        for (i = 0; i < length; i++) {
            path[i] = i % 200 == 0 && i + 10 < length ? '/' : 'd';
        }
        memcpy(path, APP "/", strlen(APP) + 1);
        memcpy(path + length - 4, ".xpc", 5);
        tree_init(&t);
        snprintf(name, sizeof(name), "%s/Contents/Info.plist", path);
        tree_add(&t, name, BUNDLE_NODE_FILE);
        snprintf(name, sizeof(name), "%s/Contents/MacOS/worker", path);
        tree_add(&t, name, BUNDLE_NODE_FILE);
        CHECK_INT(strlen(name), 1023 + room - 1);
        CHECK_INT(tree_try(&t, path, NAME, CLIENT), room == 1 ? 0 : ENAMETOOLONG);
    }
}

/* ---- owners, modes and types ---- */

static bool is_below(const char *path, const char *directory)
{
    size_t n = strlen(directory);

    return strncmp(path, directory, n) == 0 && (path[n] == '/' || path[n] == '\0');
}

static void check_each_node(const struct tree *fresh, const char *path, const char *client,
                            const char *strict_from, bool user_may_own)
{
    size_t i;

    for (i = 0; i < fresh->count; i++) {
        const char *at = fresh->nodes[i].path;
        /* The way from the bundle to the client's own program is only walked. */
        bool above = is_below(strict_from, at) && strcmp(strict_from, at) != 0;
        bool checked =
            above || (is_below(at, strict_from) && (is_below(path, at) || is_below(at, path)));
        bool on_the_way =
            is_below(path, at) || is_below(at, path) || (user_may_own && is_below(client, at));
        struct tree t = *fresh;
        struct tree_node *node = &t.nodes[i];
        uid_t uid = node->uid;
        int before = failures;

        node->mode |= 020;
        CHECK_INT(tree_try(&t, path, NAME, client),
                  checked && !(above && node->gid == 80) ? EACCES : 0);
        node->mode = (node->mode & ~020u) | 002;
        CHECK_INT(tree_try(&t, path, NAME, client), checked ? EACCES : 0);
        node->mode &= ~002u;
        node->uid = 0;
        if (strcmp(at, client) != 0) {
            CHECK_INT(tree_try(&t, path, NAME, client), 0);
        }
        node->uid = 777;
        if (strcmp(at, client) != 0) {
            CHECK_INT(tree_try(&t, path, NAME, client), checked ? EACCES : 0);
        }
        node->uid = USER;
        if (checked) {
            CHECK_INT(tree_try(&t, path, NAME, client), user_may_own ? 0 : EACCES);
        }
        node->uid = uid;
        node->link = true;
        CHECK_INT(tree_try(&t, path, NAME, client), on_the_way ? ELOOP : 0);
        node->link = false;
        if (on_the_way) {
            enum bundle_node_type type = node->type;

            node->type = BUNDLE_NODE_OTHER;
            CHECK_INT(tree_try(&t, path, NAME, client),
                      type == BUNDLE_NODE_DIRECTORY ? ENOTDIR : EINVAL);
            node->type = type == BUNDLE_NODE_DIRECTORY ? BUNDLE_NODE_FILE : BUNDLE_NODE_DIRECTORY;
            CHECK_INT(tree_try(&t, path, NAME, client),
                      type == BUNDLE_NODE_DIRECTORY ? ENOTDIR : EINVAL);
        }
        if (failures != before) {
            printf("  node %s\n", at);
        }
    }
}

static void test_owners_and_modes(void)
{
#define SYSTEM_SERVICE FRAMEWORKS "/K.framework/Versions/A/XPCServices/w.xpc"
    struct tree t;
    struct tree s;

    tree_init(&t);
    check_each_node(&t, SERVICE, CLIENT, APP, true);

    /* The program of root: its services are root's. */
    tree_find(&t, CLIENT)->uid = 0;
    CHECK_INT(tree_try(&t, SERVICE, NAME, CLIENT), EACCES);
    tree_find(&t, CLIENT)->uid = 777;
    CHECK_INT(tree_try(&t, SERVICE, NAME, CLIENT), EACCES);

    tree_init(&s);
    tree_find(&s, SERVICE "/Contents/MacOS/worker")->mode = 0644;
    CHECK_INT(tree_try(&s, SERVICE, NAME, CLIENT), EACCES);

    memset(&s, 0, sizeof(s));
    memset(s.handles, 0xff, sizeof(s.handles));
    tree_add(&s, SYSTEM_SERVICE "/Contents/Info.plist", BUNDLE_NODE_FILE);
    tree_add(&s, SYSTEM_SERVICE "/Contents/MacOS/worker", BUNDLE_NODE_FILE);
    tree_add(&s, CLIENT, BUNDLE_NODE_FILE)->uid = USER;
    set_info(&s, INFO(""));
    /* A framework belongs to root, whoever owns the client's program. */
    check_each_node(&s, SYSTEM_SERVICE, CLIENT, FRAMEWORKS, false);
}

/* Whoever can rename a directory above the bundle can replace the bundle. */
static void test_way(void)
{
    static const struct {
        uid_t uid;
        gid_t gid;
        uint32_t mode;
        int error;
    } cases[] = {
        {0, 0, 0755, 0},         {USER, 0, 0755, 0},    {777, 0, 0755, EACCES},
        {0, 80, 0775, 0},        {USER, 80, 0775, 0},   {777, 80, 0775, EACCES},
        {0, 0, 0775, EACCES},    {0, 20, 0775, EACCES}, {0, 80, 0757, EACCES},
        {0, 80, 0777, EACCES},   {0, 0, 01777, 0},      {USER, 20, 01775, 0},
        {777, 0, 01777, EACCES},
    };
    size_t i;

    for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        struct tree t;
        struct tree_node *node;

        tree_init(&t);
        node = tree_find(&t, "/Applications");
        node->uid = cases[i].uid;
        node->gid = cases[i].gid;
        node->mode = cases[i].mode;
        CHECK_INT(tree_try(&t, SERVICE, NAME, CLIENT), cases[i].error);
    }
}

/* The user runs a program of somebody else, from that one's own directory. */
static void test_way_of_owner(void)
{
#define HOME_APP "/Users/ann/Foo.app"
#define HOME_SERVICE HOME_APP "/Contents/XPCServices/w.xpc"
    enum { ANN = 600, EVE = 777 };
    const char *client = HOME_APP "/Contents/MacOS/foo";
    struct tree t;
    size_t i;

    tree_init(&t);
    tree_add(&t, client, BUNDLE_NODE_FILE);
    tree_add(&t, HOME_SERVICE "/Contents/Info.plist", BUNDLE_NODE_FILE);
    tree_add(&t, HOME_SERVICE "/Contents/MacOS/worker", BUNDLE_NODE_FILE);
    for (i = 0; i < t.count; i++) {
        if (strncmp(t.nodes[i].path, "/Users/ann", strlen("/Users/ann")) == 0) {
            t.nodes[i].uid = ANN;
        }
    }
    CHECK_INT(tree_try(&t, HOME_SERVICE, NAME, client), 0);
    tree_find(&t, "/Users")->uid = EVE;
    CHECK_INT(tree_try(&t, HOME_SERVICE, NAME, client), EACCES);
    tree_find(&t, "/Users")->uid = 0;
    tree_find(&t, "/Users/ann")->uid = EVE;
    CHECK_INT(tree_try(&t, HOME_SERVICE, NAME, client), EACCES);
    tree_find(&t, "/Users/ann")->uid = USER;
    CHECK_INT(tree_try(&t, HOME_SERVICE, NAME, client), 0);

    /* A set-user-ID program that ann linked there: she is not the client. */
    t.client_changed_ids = true;
    CHECK_INT(tree_try(&t, HOME_SERVICE, NAME, client), EACCES);
    t.client_uid = 0;
    CHECK_INT(tree_try(&t, HOME_SERVICE, NAME, client), EACCES);
    /* A set-group-ID program of root there: she is the client, with a group that is not hers. */
    t.client_uid = ANN;
    tree_find(&t, "/Users/ann")->uid = ANN;
    tree_find(&t, client)->uid = 0;
    CHECK_INT(tree_try(&t, HOME_SERVICE, NAME, client), EACCES);
    /* A bundle of root is good, but not below a directory that she can rename. */
    for (i = 0; i < t.count; i++) {
        t.nodes[i].uid = 0;
    }
    CHECK_INT(tree_try(&t, HOME_SERVICE, NAME, client), 0);
    tree_find(&t, "/Users/ann")->uid = ANN;
    CHECK_INT(tree_try(&t, HOME_SERVICE, NAME, client), EACCES);
    /* Without the change of ids she may use her own. */
    t.client_changed_ids = false;
    CHECK_INT(tree_try(&t, HOME_SERVICE, NAME, client), 0);
}

/* ---- keys ---- */

static void test_keys(void)
{
#define PLAIN(keys) "<plist><dict>" keys "</dict></plist>"
#define X50 "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx"
    static const struct {
        const char *info;
        int error;
    } cases[] = {
        {INFO(""), 0},
        {XPC(""), 0},
        {XPC(S("ServiceType", "Application")), 0},
        {XPC(S("RunLoopType", "dispatch_main")), 0},
        {XPC("<key>JoinExistingSession</key><false/>"), 0},
        {XPC("<key>Other</key><integer>1</integer>"), 0},
        {VARIABLES(""), 0},
        /* one of the three keys missing, of another type or another value */
        {PLAIN(KIND RUNS), EINVAL},
        {PLAIN(ID RUNS), EINVAL},
        {PLAIN(ID KIND), EINVAL},
        {PLAIN(KIND RUNS S("CFBundleIdentifier", "com.example.Worker")), EINVAL},
        {PLAIN(KIND RUNS S("CFBundleIdentifier", "com.example.worker2")), EINVAL},
        {PLAIN(KIND RUNS S("CFBundleIdentifier", "com.example.worke")), EINVAL},
        {PLAIN(KIND RUNS S("CFBundleIdentifier", "")), EINVAL},
        {PLAIN(KIND RUNS "<key>CFBundleIdentifier</key><array>"
                         "<string>com.example.worker</string></array>"),
         EINVAL},
        {PLAIN(ID RUNS S("CFBundlePackageType", "APPL")), EINVAL},
        {PLAIN(ID RUNS S("CFBundlePackageType", "xpc!")), EINVAL},
        {PLAIN(ID RUNS "<key>CFBundlePackageType</key><true/>"), EINVAL},
        {PLAIN(ID KIND "<key>CFBundleExecutable</key><integer>7</integer>"), EINVAL},
        {PLAIN(ID KIND S("CFBundleExecutable", "")), EINVAL},
        {PLAIN(ID KIND S("CFBundleExecutable", ".")), EINVAL},
        {PLAIN(ID KIND S("CFBundleExecutable", "..")), EINVAL},
        {PLAIN(ID KIND S("CFBundleExecutable", "/")), EINVAL},
        {PLAIN(ID KIND S("CFBundleExecutable", "/bin/sh")), EINVAL},
        {PLAIN(ID KIND S("CFBundleExecutable", "../MacOS/worker")), EINVAL},
        {PLAIN(ID KIND S("CFBundleExecutable", "worker/")), EINVAL},
        {PLAIN(ID KIND S("CFBundleExecutable", "gone")), ENOENT},
        {PLAIN(ID KIND S("CFBundleExecutable", X50 X50 X50 X50 X50 X50)), EINVAL},
        {PLAIN(ID KIND S("CFBundleExecutable", X50 X50 X50 X50 X50 "xxxxxx")), EINVAL},
        {PLAIN(ID KIND S("CFBundleExecutable", X50 X50 X50 X50 X50 "xxxxx")), ENOENT},
        /* no dictionary, no property list */
        {"<plist><array><string>XPC!</string></array></plist>", EINVAL},
        {"<plist><string>XPC!</string></plist>", EINVAL},
        {"", EINVAL},
        {"bplist00", EINVAL},
        {"not a property list", EINVAL},
        {PLAIN(ID ID KIND RUNS), EINVAL},
        {PLAIN(ID KIND S("CFBundleExecutable", "wor&#0;ker")), EINVAL},
        /* the XPCService dictionary */
        {INFO("<key>XPCService</key><array></array>"), EINVAL},
        {INFO(S("XPCService", "Application")), EINVAL},
        {XPC(S("ServiceType", "User")), ENOTSUP},
        {XPC(S("ServiceType", "System")), ENOTSUP},
        {XPC(S("ServiceType", "application")), EINVAL},
        {XPC(S("ServiceType", "")), EINVAL},
        {XPC("<key>ServiceType</key><true/>"), EINVAL},
        {XPC(S("RunLoopType", "NSApplicationMain")), EINVAL},
        {XPC("<key>RunLoopType</key><integer>1</integer>"), EINVAL},
        {XPC(S("JoinExistingSession", "true")), EINVAL},
        {XPC("<key>JoinExistingSession</key><integer>1</integer>"), EINVAL},
        {XPC(S("EnvironmentVariables", "A=1")), EINVAL},
        {XPC("<key>EnvironmentVariables</key><array></array>"), EINVAL},
        {VARIABLES("<key>A</key><integer>1</integer>"), EINVAL},
        {VARIABLES(S("A", "1") "<key>B</key><dict></dict>"), EINVAL},
        {VARIABLES(S("", "1")), EINVAL},
        {VARIABLES(S("A=B", "1")), EINVAL},
        {VARIABLES(S("=", "1")), EINVAL},
        {VARIABLES("<key>XPC_SERVICE_NAME</key><true/>"), EINVAL},
        {VARIABLES(S("A", "1") S("A", "2")), EINVAL},
    };
    size_t i;

    for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        struct tree t;
        struct bytes *binary = to_binary(cases[i].info);
        int before = failures;

        tree_init(&t);
        set_info(&t, cases[i].info);
        CHECK_INT(tree_try(&t, SERVICE, NAME, CLIENT), cases[i].error);
        if (binary != NULL) {
            t.info = binary->data;
            t.info_length = binary->length;
            CHECK_INT(tree_try(&t, SERVICE, NAME, CLIENT), cases[i].error);
        }
        bytes_free(binary);
        if (failures != before) {
            printf("  Info.plist %s\n", cases[i].info);
        }
    }
}

static char *repeat_variables(size_t count, size_t value_length)
{
    static const char head[] = "<plist><dict>" ID KIND RUNS
                               "<key>XPCService</key><dict><key>EnvironmentVariables</key><dict>";
    static const char tail[] = "</dict></dict></dict></plist>";
    char *text = malloc(sizeof(head) + sizeof(tail) + count * (value_length + 64));
    size_t n = sizeof(head) - 1;
    size_t i;

    if (text == NULL) {
        abort();
    }
    memcpy(text, head, n);
    for (i = 0; i < count; i++) {
        n += (size_t)sprintf(text + n, "<key>V%zu</key><string>", i);
        memset(text + n, 'v', value_length);
        n += value_length;
        n += (size_t)sprintf(text + n, "</string>");
    }
    memcpy(text + n, tail, sizeof(tail));
    return text;
}

static void test_environment_limits(void)
{
    static const struct {
        size_t count;
        size_t length;
        int error;
    } cases[] = {
        {256, 1, 0},   {257, 1, E2BIG},
        {1, 65536, 0}, {1, 65537, EINVAL}, /* a limit of plist.c */
        {8, 65000, 0}, {9, 65000, E2BIG},
    };
    size_t i;

    for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        char *text = repeat_variables(cases[i].count, cases[i].length);
        struct tree t;

        tree_init(&t);
        set_info(&t, text);
        CHECK_INT(tree_try(&t, SERVICE, NAME, CLIENT), cases[i].error);
        free(text);
    }
}

static void test_info_size(void)
{
    struct tree t;
    char *text = malloc(MAX_PLIST_BYTES + 2);

    if (text == NULL) {
        abort();
    }
    memset(text, ' ', MAX_PLIST_BYTES + 1);
    text[MAX_PLIST_BYTES + 1] = '\0';
    memcpy(text, INFO(""), strlen(INFO("")));
    tree_init(&t);
    set_info(&t, text);
    CHECK_INT(tree_try(&t, SERVICE, NAME, CLIENT), EFBIG);
    t.info_length = MAX_PLIST_BYTES;
    CHECK_INT(tree_try(&t, SERVICE, NAME, CLIENT), 0);
    /* It grew after it was opened. */
    t.info_length = MAX_PLIST_BYTES + 1;
    t.info_size = 10;
    CHECK_INT(tree_try(&t, SERVICE, NAME, CLIENT), EFBIG);
    free(text);
}

/*
 * One long string that thousands of entries name, and as many long keys that
 * overlap in the file: little to read, and neither gigabytes nor minutes.
 */
static void test_shared_strings(void)
{
    struct memory memory = {0};
    struct alloc mem = {&memory, memory_alloc, memory_realloc, memory_free};
    struct bytes *b = calloc(1, sizeof(*b));
    const char *why = NULL;
    clock_t start;
    size_t i;

    if (b == NULL) {
        abort();
    }
    put(b, 0x62706c6973743030, 8);
    b->offsets[b->objects++] = b->length;
    put_marker(b, 0x50, 60000);
    for (i = 0; i < 60000; i++) {
        put(b, 'a', 1);
    }
    b->offsets[b->objects] = b->length;
    put_marker(b, 0xa0, 4000);
    for (i = 0; i < 4000; i++) {
        put(b, 0, 2);
    }
    put_trailer(b, b->objects++);
    CHECK(plist_parse(&mem, b->data, b->length, &why) == NULL);
    CHECK(why != NULL && strcmp(why, "too much text") == 0);
    CHECK_INT(memory.live, 0);
    bytes_free(b);

    {
        /* 4000 keys of 250 bytes, all different: hashed once each. */
        char *text = malloc(4000 * 300 + 100);
        size_t n = (size_t)sprintf(text, "<plist><dict>");
        struct plist *plist;

        for (i = 0; i < 4000; i++) {
            n += (size_t)sprintf(text + n, "<key>%0230zu</key><true/>", i);
        }
        sprintf(text + n, "</dict></plist>");
        start = clock();
        plist = plist_parse(&mem, (const unsigned char *)text, strlen(text), &why);
        CHECK(plist != NULL);
        CHECK((clock() - start) / (CLOCKS_PER_SEC / 1000) < 1000);
        plist_free(&mem, plist);
        CHECK_INT(memory.live, 0);
        free(text);
    }
}

/* ---- failures at every step ---- */

static void test_failures(void)
{
    static const int errors[] = {ENOMEM, EMFILE, ENFILE, EAGAIN, EIO, ENOENT, EACCES, ETIMEDOUT};
    struct bytes *binary = to_binary(good_info);
    struct tree t;
    unsigned steps;
    unsigned form;
    size_t i;

    tree_init(&t);
    set_info(&t, good_info);
    CHECK_INT(tree_try(&t, SERVICE, NAME, CLIENT), 0);
    steps = t.opens;
    CHECK_INT(steps, 2 + 3 + 2 + 4); /* Foo.app, the client, worker.xpc, its files */
    for (i = 0; i < sizeof(errors) / sizeof(errors[0]); i++) {
        t.open_error = errors[i];
        for (t.fail_open_at = 1; t.fail_open_at <= steps; t.fail_open_at++) {
            CHECK_INT(tree_try(&t, SERVICE, NAME, CLIENT), errors[i]);
        }
        t.fail_open_at = 0;
        t.read_error = errors[i];
        CHECK_INT(tree_try(&t, SERVICE, NAME, CLIENT), errors[i]);
        t.read_error = 0;
    }
    for (form = 0; form < 2; form++) {
        long at;

        if (form == 1) {
            t.info = binary->data;
            t.info_length = binary->length;
        }
        for (at = 1; at < 1000; at++) {
            int error;

            t.memory.calls = 0;
            t.memory.fail_at = at;
            t.memory.failed = false;
            error = tree_try(&t, SERVICE, NAME, CLIENT);
            CHECK_INT(error, t.memory.failed ? ENOMEM : 0);
            if (!t.memory.failed) {
                break;
            }
        }
        CHECK(at > 20 && at < 1000);
        t.memory.fail_at = 0;
    }
    bytes_free(binary);
}

/* ---- fuzzer ---- */

static unsigned next_random(unsigned *state)
{
    unsigned x = *state;

    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *state = x;
    return x;
}

static void mutate(unsigned *state, unsigned char *bytes, size_t *length, size_t capacity)
{
    static const char *const pieces[] = {
        "/",    "..", ".",    ".xpc",    ".app",     "//",    "/Contents/MacOS/",
        "<",    "</", "&",    "<dict>",  "</dict>",  "<key>", "<true/>",
        "XPC!", "=",  "\xff", "Foo.app", "Versions",
    };
    unsigned rounds = 1 + next_random(state) % 4;

    while (rounds-- > 0) {
        size_t at = *length == 0 ? 0 : next_random(state) % *length;
        const char *piece = pieces[next_random(state) % (sizeof(pieces) / sizeof(pieces[0]))];
        size_t n = strlen(piece);

        switch (next_random(state) % 5) {
        case 0:
            if (*length > 0) {
                bytes[at] ^= (unsigned char)(1u << next_random(state) % 8);
            }
            break;
        case 1:
            if (*length > 0) {
                bytes[at] = (unsigned char)next_random(state);
            }
            break;
        case 2: /* cut out */
            n = next_random(state) % 16;
            if (n > *length - at) {
                n = *length - at;
            }
            memmove(bytes + at, bytes + at + n, *length - at - n);
            *length -= n;
            break;
        case 3: /* put in */
            if (*length + n <= capacity) {
                memmove(bytes + at + n, bytes + at, *length - at);
                memcpy(bytes + at, piece, n);
                *length += n;
            }
            break;
        default:
            if (next_random(state) % 4 == 0) {
                *length = at;
            }
            break;
        }
    }
}

/* The rules again, from the finished path: what bundle_read accepted must obey them. */
static void check_accepted(struct tree *t, const char *path, const char *client,
                           const struct bundle *out)
{
    size_t n = strlen(path);
    struct tree_node *program = tree_find(t, out->program);
    struct tree_node *owner = tree_find(t, client);
    size_t i;

    CHECK(strncmp(out->program, path, n) == 0 &&
          strncmp(out->program + n, "/Contents/MacOS/", 16) == 0 &&
          strchr(out->program + n + 16, '/') == NULL);
    CHECK(program != NULL && program->type == BUNDLE_NODE_FILE);
    CHECK(strstr(path, "/../") == NULL && is_below(path, APP) && strcmp(path, APP) != 0);
    for (i = 0; i < t->count; i++) {
        const struct tree_node *node = &t->nodes[i];

        if (!is_below(out->program, node->path)) {
            continue;
        }
        CHECK(!node->link);
        if (is_below(node->path, APP)) {
            CHECK((node->mode & 022) == 0);
            CHECK(node->uid == 0 || (owner != NULL && node->uid == owner->uid));
        }
    }
    for (i = 0; i < out->nenvp; i++) {
        CHECK(strchr(out->envp[i], '=') != NULL && out->envp[i][0] != '=');
        CHECK(strncmp(out->envp[i], "XPC_SERVICE_NAME=", 17) != 0);
    }
}

static uint64_t now_ms(void)
{
    struct timespec ts;

    (void)clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000 + (uint64_t)ts.tv_nsec / 1000000;
}

void run_bundle_fuzzer(unsigned milliseconds, unsigned seed)
{
    struct bytes *binary = to_binary(good_info);
    uint64_t end = now_ms() + milliseconds;
    unsigned state = seed != 0 ? seed : 1;
    unsigned long rounds = 0;
    unsigned long accepted = 0;
    static struct tree fresh;
    static struct tree t;

    tree_init(&fresh);
    while (rounds % 64 != 0 || now_ms() < end) {
        unsigned char info[2048];
        unsigned char text[2][512];
        size_t length;
        struct alloc mem;
        struct bundle out;
        const char *why;
        int before = failures;
        unsigned what = next_random(&state) % 8;
        int i;

        t = fresh;
        if (next_random(&state) % 2 == 0) {
            length = binary->length;
            memcpy(info, binary->data, length);
        }
        else {
            length = strlen(good_info);
            memcpy(info, good_info, length);
        }
        if (what < 5) {
            mutate(&state, info, &length, sizeof(info));
        }
        t.info = info;
        t.info_length = length;
        for (i = 0; i < 2; i++) {
            size_t n;

            strcpy((char *)text[i], i == 0 ? SERVICE : CLIENT);
            n = strlen((char *)text[i]);
            if (what == 5 || (what == 6 && i == 0)) {
                mutate(&state, text[i], &n, sizeof(text[i]) - 1);
            }
            text[i][n] = '\0';
        }
        if (what == 7) {
            struct tree_node *node = &t.nodes[next_random(&state) % t.count];

            switch (next_random(&state) % 5) {
            case 0:
                node->uid = next_random(&state) % 2 == 0 ? 0 : 777;
                break;
            case 1:
                node->mode ^= 1u << next_random(&state) % 9;
                break;
            case 2:
                node->link = true;
                break;
            case 3:
                node->type = (enum bundle_node_type)(next_random(&state) % 3);
                break;
            default:
                node->path[strlen(node->path) - 1] ^= 1;
                break;
            }
        }
        if (next_random(&state) % 8 == 0) {
            t.memory.fail_at = 1 + next_random(&state) % 60;
        }
        if (next_random(&state) % 16 == 0) {
            t.fail_open_at = 1 + next_random(&state) % 12;
            t.open_error = EMFILE;
        }
        mem = tree_memory(&t);
        if (tree_bundle(&t, (char *)text[0], NAME, (char *)text[1], &out, &why) == 0) {
            accepted++;
            check_accepted(&t, (char *)text[0], (char *)text[1], &out);
            bundle_free(&mem, &out);
            CHECK_INT(t.memory.live, 0);
        }
        if (failures != before) {
            printf("  fuzzer: seed %u, round %lu\n", seed, rounds);
            break;
        }
        rounds++;
    }
    CHECK(milliseconds == 0 || accepted > 0);
    printf("fuzzer: seed %u, %lu rounds, %lu accepted\n", seed, rounds, accepted);
    bytes_free(binary);
}

void run_bundle_tests(void)
{
    test_good_bundle();
    test_places();
    test_requests();
    test_long_program_path();
    test_owners_and_modes();
    test_way();
    test_way_of_owner();
    test_keys();
    test_environment_limits();
    test_info_size();
    test_shared_strings();
    test_failures();
}
