// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "bundles.h"

#include <errno.h>
#include <stdio.h>
#include <xpc/private.h>

#include "files.h"
#include "image.h"
#include "internal.h"

/*
 * Around each change of what is below. A fork copies the memory in the middle
 * of whatever other threads do; the child must see that a change had begun if it
 * sees any of it.
 */
static void change_begin(bool *changing)
{
    __atomic_store_n(changing, true, __ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_RELEASE);
}

static void change_end(bool *changing)
{
    __atomic_store_n(changing, false, __ATOMIC_RELEASE);
}

/* What a search reads at most: entries of one directory, bundles in it, bundles
 * in all, and bytes of an Info.plist, for which xpcproxy has the same limit. */
#define DIRECTORY_ENTRIES 4096
#define DIRECTORY_BUNDLES 256
#define BUNDLES 1024
#define INFO_BYTES (1u << 20)

#define BUCKETS 256

struct known {
    struct known *next;
    struct known *next_waiting;
    /* A bundle's path; NULL for a directory. */
    const char *path;
    char key[];
};

/*
 * The XPCServices directories a bundle or an image of the process can have,
 * whether they exist or not, each once. The lock is taken in calls from dyld,
 * which holds its own locks then, so nobody calls dyld with it held.
 */
static struct {
    pthread_mutex_t lock;
    /* True while the lock's holder changes something, for a fork's child. */
    bool changing;
    bool main_noted;
    bool watching;
    /* Counts the images that there was no memory for. */
    unsigned int missed;
    struct known *directories[BUCKETS];
    /* Those not yet looked at, the oldest first. */
    struct known *waiting;
    struct known *waiting_last;
} places = {.lock = PTHREAD_MUTEX_INITIALIZER};

/* The bundles found. The lock is held over a scan, so that threads with their
 * first connections at one time all wait for the one scan. */
static struct {
    pthread_mutex_t lock;
    bool changing;
    size_t count;
    struct known *bundles[BUCKETS];
} found = {.lock = PTHREAD_MUTEX_INITIALIZER};

static size_t bucket_of(const char *key)
{
    uint32_t hash = 2166136261u;

    for (; *key != '\0'; key++) {
        hash = (hash ^ (unsigned char)*key) * 16777619u;
    }
    return (hash ^ hash >> 16) % BUCKETS;
}

static struct known *known_find(struct known *const *table, const char *key)
{
    struct known *known = table[bucket_of(key)];

    while (known != NULL && strcmp(known->key, key) != 0) {
        known = known->next;
    }
    return known;
}

static struct known *known_add(struct known **table, const char *key, const char *path)
{
    size_t key_size = strlen(key) + 1;
    size_t path_size = path != NULL ? strlen(path) + 1 : 0;
    struct known *known = malloc(sizeof(*known) + key_size + path_size);
    struct known **bucket = &table[bucket_of(key)];

    if (known == NULL) {
        return NULL;
    }
    memcpy(known->key, key, key_size);
    known->path = NULL;
    if (path != NULL) {
        known->path = memcpy(known->key + key_size, path, path_size);
    }
    known->next_waiting = NULL;
    known->next = *bucket;
    *bucket = known;
    return known;
}

/* Called with places.lock held. */
static bool note_directory(const char *directory)
{
    struct known *known;

    if (known_find(places.directories, directory) != NULL) {
        return true;
    }
    change_begin(&places.changing);
    known = known_add(places.directories, directory, NULL);
    if (known != NULL) {
        if (places.waiting != NULL) {
            places.waiting_last->next_waiting = known;
        }
        else {
            places.waiting = known;
        }
        places.waiting_last = known;
    }
    change_end(&places.changing);
    return known != NULL;
}

/* Cuts the last component off; returns it, or NULL when there is none. */
static const char *cut_component(char *path)
{
    char *slash = strrchr(path, '/');

    if (slash == NULL) {
        return NULL;
    }
    *slash = '\0';
    return slash + 1;
}

/* Whether the directory is that of a framework's version, as in
 * F.framework/Versions/A, or a framework without versions. */
static bool is_framework_version(const char *directory)
{
    char path[PATH_MAX];
    const char *last;

    if (xpc_has_suffix(directory, ".framework")) {
        return true;
    }
    memcpy(path, directory, strlen(directory) + 1);
    if (cut_component(path) == NULL) {
        return false;
    }
    last = cut_component(path);
    return last != NULL && strcmp(last, "Versions") == 0 && xpc_has_suffix(path, ".framework");
}

void xpc_bundles_note_image(const char *image)
{
    static const char services[] = "/XPCServices";
    char path[PATH_MAX];
    size_t length = strlen(image);

    if (length >= sizeof(path) - sizeof(services)) {
        return;
    }
    memcpy(path, image, length + 1);
    if (cut_component(path) == NULL || !is_framework_version(path)) {
        return;
    }
    memcpy(path + strlen(path), services, sizeof(services));
    pthread_mutex_lock(&places.lock);
    if (!note_directory(path)) {
        /* The next search has dyld list the images again. */
        places.missed++;
        places.watching = false;
    }
    pthread_mutex_unlock(&places.lock);
}

bool xpc_bundle_main(bundle_path_t out)
{
    char path[PATH_MAX];
    const char *directory;

    if (!xpc_program_path(path) || cut_component(path) == NULL) {
        return false;
    }
    directory = cut_component(path);
    if (directory == NULL || strcmp(directory, "MacOS") != 0) {
        return false;
    }
    directory = cut_component(path);
    if (directory == NULL || strcmp(directory, "Contents") != 0 ||
        (!xpc_has_suffix(path, ".app") && !xpc_has_suffix(path, ".xpc") &&
         !xpc_has_suffix(path, ".bundle")) ||
        strlen(path) >= sizeof(bundle_path_t)) {
        return false;
    }
    memcpy(out, path, strlen(path) + 1);
    return true;
}

static bool note_main_bundle(void)
{
    bundle_path_t bundle;
    char path[sizeof(bundle_path_t) + sizeof("/Contents/XPCServices")];

    if (!xpc_bundle_main(bundle)) {
        return true;
    }
    (void)snprintf(path, sizeof(path), "%s/Contents/XPCServices", bundle);
    return note_directory(path);
}

/*
 * Fills `places` and keeps it filled. It cannot run just once under a lock: a
 * thread in dlopen() has dyld's locks while an initializer makes a connection,
 * and would wait for the thread that waits for dyld here. Two threads that
 * come at one time both do it, and the second changes nothing.
 */
static bool places_prepare(void)
{
    unsigned int missed;
    bool ready;

    pthread_mutex_lock(&places.lock);
    ready = places.watching;
    if (!ready && !places.main_noted) {
        places.main_noted = note_main_bundle();
        if (!places.main_noted) {
            pthread_mutex_unlock(&places.lock);
            return false;
        }
    }
    missed = places.missed;
    pthread_mutex_unlock(&places.lock);
    if (ready) {
        return true;
    }
    if (missed != 0) {
        /* dyld keeps every registration, so none is made in vain. */
        void *probe = malloc(1 << 16);

        if (probe == NULL) {
            return false;
        }
        free(probe);
    }
    xpc_images_watch();
    pthread_mutex_lock(&places.lock);
    ready = places.missed == missed;
    if (ready) {
        places.watching = true;
    }
    pthread_mutex_unlock(&places.lock);
    return ready;
}

enum xpc_bundle_search xpc_bundle_copy_info(const char *bundle, xpc_object_t *info)
{
    char path[sizeof(bundle_path_t) + sizeof("/Contents/Info.plist")];
    unsigned char *bytes;
    size_t length;
    int error;

    *info = NULL;
    if (snprintf(path, sizeof(path), "%s/Contents/Info.plist", bundle) >= (int)sizeof(path)) {
        return XPC_BUNDLE_NONE;
    }
    error = xpc_file_read(path, INFO_BYTES, &bytes, &length);
    if (error != 0) {
        return xpc_error_is_shortage(error) ? XPC_BUNDLE_SHORTAGE : XPC_BUNDLE_NONE;
    }
    /* The parser says only that it made no list; malloc() says why. */
    errno = 0;
    *info = xpc_create_from_plist(bytes, length);
    error = errno;
    free(bytes);
    if (error != ENOMEM && *info != NULL && xpc_get_type(*info) == XPC_TYPE_DICTIONARY) {
        return XPC_BUNDLE_FOUND;
    }
    xpc_release(*info);
    *info = NULL;
    return error == ENOMEM ? XPC_BUNDLE_SHORTAGE : XPC_BUNDLE_NONE;
}

/* Adds the bundle at `path` unless it is none, or has the name of another. */
static enum xpc_bundle_search scan_bundle(const char *path)
{
    char canonical[PATH_MAX];
    enum xpc_bundle_search result;
    const char *name;
    xpc_object_t info;
    int error = xpc_file_canonical(path, canonical);

    if (error != 0) {
        return xpc_error_is_shortage(error) ? XPC_BUNDLE_SHORTAGE : XPC_BUNDLE_NONE;
    }
    if (strlen(canonical) >= sizeof(bundle_path_t) || !xpc_has_suffix(canonical, ".xpc")) {
        return XPC_BUNDLE_NONE;
    }
    result = xpc_bundle_copy_info(canonical, &info);
    if (result != XPC_BUNDLE_FOUND) {
        return result;
    }
    name = xpc_dictionary_get_string(info, "CFBundleIdentifier");
    if (name == NULL || name[0] == '\0' || strlen(name) >= sizeof(service_name_t)) {
        result = XPC_BUNDLE_NONE;
    }
    else if (known_find(found.bundles, name) == NULL) {
        if (known_add(found.bundles, name, canonical) != NULL) {
            found.count++;
        }
        else {
            result = XPC_BUNDLE_SHORTAGE;
        }
    }
    xpc_release(info);
    return result;
}

/* False after a shortage. What was found stays, and finding it again changes
 * nothing. */
static bool scan_directory(const char *directory)
{
    char canonical[PATH_MAX];
    struct xpc_names names;
    bool complete = true;
    int error = xpc_file_canonical(directory, canonical);

    if (error == 0) {
        error =
            xpc_directory_names(canonical, ".xpc", DIRECTORY_ENTRIES, DIRECTORY_BUNDLES, &names);
    }
    if (error != 0) {
        return !xpc_error_is_shortage(error);
    }
    for (size_t i = 0; complete && i < names.count && found.count < BUNDLES; i++) {
        char path[PATH_MAX];

        if (snprintf(path, sizeof(path), "%s/%s", canonical, names.names[i]) < (int)sizeof(path)) {
            complete = scan_bundle(path) != XPC_BUNDLE_SHORTAGE;
        }
    }
    xpc_names_free(&names);
    return complete;
}

/* Called with found.lock held, so that nobody else takes a directory off. */
static bool scan_waiting(void)
{
    for (;;) {
        struct known *directory;
        bool complete;

        pthread_mutex_lock(&places.lock);
        directory = places.waiting;
        pthread_mutex_unlock(&places.lock);
        if (directory == NULL) {
            return true;
        }
        change_begin(&found.changing);
        complete = scan_directory(directory->key);
        change_end(&found.changing);
        if (!complete) {
            return false;
        }
        pthread_mutex_lock(&places.lock);
        /* One store: a fork's child finds the directory there or gone. */
        places.waiting = directory->next_waiting;
        pthread_mutex_unlock(&places.lock);
    }
}

enum xpc_bundle_search xpc_bundle_find(const char *name, bundle_path_t path)
{
    enum xpc_bundle_search result = XPC_BUNDLE_NONE;
    const struct known *bundle;

    if (!places_prepare()) {
        return XPC_BUNDLE_SHORTAGE;
    }
    pthread_mutex_lock(&found.lock);
    if (!scan_waiting()) {
        result = XPC_BUNDLE_SHORTAGE;
    }
    bundle = known_find(found.bundles, name);
    if (bundle != NULL) {
        /* Whatever a shortage kept back comes later in the order. */
        memset(path, 0, sizeof(bundle_path_t));
        memcpy(path, bundle->path, strlen(bundle->path));
        result = XPC_BUNDLE_FOUND;
    }
    pthread_mutex_unlock(&found.lock);
    return result;
}

/*
 * The child has one thread, and the locks may belong to others. If one of them
 * was in the middle of a change, what it left cannot be used or freed.
 */
void xpc_bundles_fork_child(void)
{
    static const pthread_mutex_t fresh = PTHREAD_MUTEX_INITIALIZER;

    if (__atomic_load_n(&places.changing, __ATOMIC_ACQUIRE) ||
        __atomic_load_n(&found.changing, __ATOMIC_ACQUIRE)) {
        memset(&places, 0, sizeof(places));
        memset(&found, 0, sizeof(found));
    }
    places.lock = fresh;
    found.lock = fresh;
}
