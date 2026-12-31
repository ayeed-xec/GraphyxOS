/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* The search for service bundles, on real directories (libxpc's bundles.c). */

#include "bundles.h"
#include "check.h"
#include "files.h"
#include "model.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <xpc/xpc.h>

void xpc_atfork_child(void);

static char root[512];

const char *tree(void)
{
    if (root[0] == '\0') {
        const char *directory = getenv("SCAN_DIR");
        char made[256];

        snprintf(made, sizeof(made), "%s/tree.XXXXXX", directory != NULL ? directory : "/tmp");
        if (mkdtemp(made) == NULL || realpath(made, root) == NULL) {
            abort();
        }
    }
    return root;
}

static const char *in_tree(const char *path)
{
    static _Thread_local char full[2][2048];
    static _Thread_local int turn;

    turn = !turn;
    snprintf(full[turn], sizeof(full[turn]), "%s/%s", tree(), path);
    return full[turn];
}

void make_directory(const char *directory)
{
    char path[2048];

    snprintf(path, sizeof(path), "%s/%s", tree(), directory);
    for (char *slash = path + strlen(tree()) + 1; slash != NULL;) {
        slash = strchr(slash, '/');
        if (slash != NULL) {
            *slash = '\0';
        }
        if (mkdir(path, 0755) != 0 && errno != EEXIST) {
            abort();
        }
        if (slash != NULL) {
            *slash++ = '/';
        }
    }
}

static void make_file(const char *path, const void *bytes, size_t length)
{
    int fd = open(in_tree(path), O_WRONLY | O_CREAT | O_TRUNC, 0644);

    if (fd < 0 || write(fd, bytes, length) != (ssize_t)length) {
        abort();
    }
    close(fd);
}

void make_bundle(const char *path, const char *identifier, const char *more)
{
    char file[1024];
    char text[2048];

    snprintf(file, sizeof(file), "%s/Contents", path);
    make_directory(file);
    snprintf(file, sizeof(file), "%s/Contents/Info.plist", path);
    snprintf(text, sizeof(text),
             "<?xml version=\"1.0\"?><plist version=\"1.0\"><dict>"
             "<key>CFBundlePackageType</key><string>XPC!</string>"
             "<key>CFBundleIdentifier</key><string>%s</string>%s</dict></plist>",
             identifier, more);
    make_file(file, text, strlen(text));
}

void set_program(const char *bundle)
{
    char path[1024];

    snprintf(path, sizeof(path), "%s/%s/Contents/MacOS/main", tree(), bundle);
    program_set(path);
}

static bool finds(const char *name, const char *path)
{
    bundle_path_t found;

    return xpc_bundle_find(name, found) == XPC_BUNDLE_FOUND && strcmp(found, in_tree(path)) == 0;
}

static bool finds_none(const char *name)
{
    bundle_path_t found;

    return xpc_bundle_find(name, found) == XPC_BUNDLE_NONE;
}

static double now(void)
{
    struct timespec time;

    clock_gettime(CLOCK_MONOTONIC, &time);
    return (double)time.tv_sec + (double)time.tv_nsec / 1e9;
}

static void not_a_bundle(void)
{
    program_set("/usr/bin/tool");
    check(finds_none("a"), "a program outside a bundle has no services");
}

static void no_program(void)
{
    program_set("");
    check(finds_none("a"), "nor has one whose path is not known");
}

static void folder(void)
{
    make_bundle("folder/Contents/XPCServices/a.xpc", "a", "");
    set_program("folder");
    check(finds_none("a"), "a directory is no bundle for its place alone");
}

static void nested(void)
{
    set_program("App.app/Contents/XPCServices/One.xpc");
    check(finds("inner", "App.app/Contents/XPCServices/One.xpc/Contents/XPCServices/i.xpc"),
          "a service has services of its own");
    check(finds_none("one"), "and not those beside it");
}

void test_scan(void)
{
    make_bundle("App.app/Contents/XPCServices/One.xpc", "one", "");
    make_bundle("App.app/Contents/XPCServices/other name.xpc", "org.example.two", "");
    make_bundle("App.app/Contents/XPCServices/plain", "plain", "");
    make_bundle("App.app/Contents/XPCServices/One.xpc/Contents/XPCServices/i.xpc", "inner", "");
    check(well_in_child(not_a_bundle) && well_in_child(no_program) && well_in_child(folder) &&
              well_in_child(nested),
          "programs of other kinds");
    set_program("App.app");
    check(finds("one", "App.app/Contents/XPCServices/One.xpc"), "a service of the program");
    check(finds("org.example.two", "App.app/Contents/XPCServices/other name.xpc"),
          "is found by its identifier, not by its file name");
    check(finds_none("One"), "case matters");
    check(finds_none("plain"), "a bundle's name ends in .xpc");
    check(finds_none("inner"), "the service of a service is not the program's");
    make_bundle("App.app/Contents/XPCServices/new.xpc", "new", "");
    check(finds_none("new"), "the directory is read once");
}

static void through_link(void)
{
    /* The kernel names a program without links, but a directory may be one. */
    if (symlink("App.app", in_tree("Link.app")) != 0) {
        abort();
    }
    set_program("Link.app");
    check(finds("same", "App.app/Contents/XPCServices/a.xpc"), "the path has no links");
}

void test_scan_order(void)
{
    /* Made in an order that is not that of their names. */
    make_bundle("App.app/Contents/XPCServices/c.xpc", "same", "");
    make_bundle("App.app/Contents/XPCServices/a.xpc", "same", "");
    make_bundle("App.app/Contents/XPCServices/b.xpc", "same", "");
    make_bundle("F.framework/Versions/A/XPCServices/F.xpc", "same", "");
    make_bundle("F.framework/Versions/A/XPCServices/G.xpc", "both", "");
    make_bundle("G.framework/Versions/A/XPCServices/G.xpc", "both", "");
    make_bundle("Real.xpc", "linked", "");
    if (symlink("../../../Real.xpc", in_tree("App.app/Contents/XPCServices/link.xpc")) != 0) {
        abort();
    }
    check(well_in_child(through_link), "a program in a linked directory");
    image_load(in_tree("F.framework/Versions/A/F"), NULL);
    image_load(strdup(in_tree("G.framework/Versions/A/G")), NULL);
    set_program("App.app");
    check(finds("same", "App.app/Contents/XPCServices/a.xpc"),
          "the program's come first, in the order of their names");
    check(finds("both", "F.framework/Versions/A/XPCServices/G.xpc"),
          "frameworks come in the order they were loaded");
    check(finds("linked", "Real.xpc"), "launchd gets the place a link leads to");
}

void test_scan_odd_files(void)
{
    static const char services[] = "App.app/Contents/XPCServices";
    static const char head[] = "<plist><dict><key>CFBundleIdentifier</key>";
    char path[1024];
    char text[512];
    char longest[129];
    unsigned char *large = calloc(1, (1 << 20) + 1);

#define ODD(name, bytes, length)                                                                   \
    do {                                                                                           \
        snprintf(path, sizeof(path), "%s/%s.xpc/Contents", services, name);                        \
        make_directory(path);                                                                      \
        snprintf(path, sizeof(path), "%s/%s.xpc/Contents/Info.plist", services, name);             \
        make_file(path, bytes, length);                                                            \
    } while (0)

    ODD("empty", "", 0);
    ODD("text", "hello", 5);
    ODD("array", "<plist><array/></plist>", 23);
    snprintf(text, sizeof(text), "%s<integer>5</integer></dict></plist>", head);
    ODD("number", text, strlen(text));
    snprintf(text, sizeof(text), "%s<string></string></dict></plist>", head);
    ODD("nameless", text, strlen(text));
    snprintf(text, sizeof(text), "%s<string>big</string></dict></plist>", head);
    memset(large, ' ', (1 << 20) + 1);
    memcpy(large, text, strlen(text));
    ODD("big", large, (1 << 20) + 1);
    snprintf(text, sizeof(text), "%s<string>full</string></dict></plist>", head);
    memcpy(large, text, strlen(text));
    ODD("full", large, 1 << 20);
    free(large);
#undef ODD
    memset(longest, 'n', sizeof(longest));
    longest[128] = '\0';
    make_bundle("App.app/Contents/XPCServices/long.xpc", longest, "");
    longest[127] = '\0';
    make_bundle("App.app/Contents/XPCServices/longest.xpc", longest, "");
    make_directory("App.app/Contents/XPCServices/none.xpc");
    make_directory("App.app/Contents/XPCServices/directory.xpc/Contents/Info.plist");
    make_directory("App.app/Contents/XPCServices/fifo.xpc/Contents");
    make_file("App.app/Contents/XPCServices/file.xpc", "", 0);
    if (mkfifo(in_tree("App.app/Contents/XPCServices/fifo.xpc/Contents/Info.plist"), 0644) != 0 ||
        symlink("loop.xpc", in_tree("App.app/Contents/XPCServices/loop.xpc")) != 0 ||
        symlink("nowhere", in_tree("App.app/Contents/XPCServices/gone.xpc")) != 0) {
        abort();
    }
    make_bundle("App.app/Contents/XPCServices/zz.xpc", "last", "");
    set_program("App.app");
    check(finds("last", "App.app/Contents/XPCServices/zz.xpc"),
          "bundles that make no sense do not hide the good one");
    check(finds("full", "App.app/Contents/XPCServices/full.xpc"), "a list of 1 MB is read");
    check(finds_none("big"), "a larger one is not");
    check(finds(longest, "App.app/Contents/XPCServices/longest.xpc"), "a name of 127 bytes");
    check(finds_none(""), "the empty name is nobody's");
}

void test_scan_large(void)
{
    double start;
    char path[256];

    make_directory("App.app/Contents/XPCServices");
    for (int i = 0; i < 6000; i++) {
        snprintf(path, sizeof(path), "App.app/Contents/XPCServices/%04d", i);
        make_file(path, "", 0);
    }
    for (int i = 0; i < 300; i++) {
        snprintf(path, sizeof(path), "F.framework/XPCServices/%03d.xpc", i);
        make_bundle(path, path + 24, "");
    }
    set_program("App.app");
    image_load(in_tree("F.framework/F"), NULL);
    start = now();
    check(finds_none("a"), "a directory with thousands of files is no trouble");
    check(now() - start < 5, "and takes no time to speak of");
    {
        int count = 0;

        for (int i = 0; i < 300; i++) {
            bundle_path_t found;

            snprintf(path, sizeof(path), "%03d.xpc", i);
            count += xpc_bundle_find(path, found) == XPC_BUNDLE_FOUND;
        }
        check(count == 256, "no more than 256 bundles of a directory are taken");
    }
}

static void load_h(void)
{
    static char path[1024];

    strcpy(path, in_tree("H.framework/Versions/A/H"));
    image_load(path, NULL);
}

void test_scan_frameworks(void)
{
    static char paths[300][1100];
    unsigned int watchers;

    make_bundle("F.framework/Versions/B/XPCServices/F.xpc", "f", "");
    make_bundle("F.framework/Versions/A/XPCServices/F.xpc", "old", "");
    make_bundle("Flat.framework/XPCServices/Flat.xpc", "flat", "");
    make_bundle("H.framework/Versions/A/XPCServices/H.xpc", "h", "");
    make_bundle("Late.framework/Versions/A/XPCServices/Late.xpc", "late", "");
    make_bundle("lib/XPCServices/lib.xpc", "lib", "");
    make_bundle("x/Versions/A/XPCServices/x.xpc", "x", "");
    program_set("/usr/bin/tool");
    for (int i = 0; i < 300; i++) {
        snprintf(paths[i], sizeof(paths[i]), "%s/N%d.framework/Versions/A/N%d", tree(), i, i);
        image_load(paths[i], NULL);
    }
    image_load(strdup(in_tree("F.framework/Versions/B/F")), NULL);
    image_load(strdup(in_tree("Flat.framework/Flat")), NULL);
    image_load(strdup(in_tree("lib/libx.dylib")), NULL);
    image_load(strdup(in_tree("x/Versions/A/x")), NULL);
    image_load("relative", NULL);
    image_load("/top", NULL);
    image_load_between(load_h);
    check(finds("f", "F.framework/Versions/B/XPCServices/F.xpc"), "a framework's service");
    check(finds_none("old"), "in the version that is loaded");
    check(finds("flat", "Flat.framework/XPCServices/Flat.xpc"), "a framework without versions");
    check(finds_none("lib") && finds_none("x"), "a library is no framework");
    check(finds("h", "H.framework/Versions/A/XPCServices/H.xpc"),
          "a framework loaded while dyld notes the function is not missed");
    check(finds_none("late"), "one that is not loaded is not looked at");
    image_load(strdup(in_tree("Late.framework/Versions/A/Late")), NULL);
    check(finds("late", "Late.framework/Versions/A/XPCServices/Late.xpc"), "one loaded later is");
    watchers = image_watchers();
    for (int i = 0; i < 1000; i++) {
        (void)finds_none("none");
    }
    check(image_watchers() == watchers, "dyld is asked once");
}

static long failing;
/* Shared with the children. */
static bool *failed;

static bool *shared_flag(void)
{
    bool *flag =
        mmap(NULL, sizeof(*flag), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);

    if (flag == MAP_FAILED) {
        abort();
    }
    *flag = true;
    return flag;
}

/* One allocation fails in the first search; the second makes up for it. */
static void one_failure(void)
{
    bundle_path_t found;
    enum xpc_bundle_search first;

    fail_allocation(failing);
    first = xpc_bundle_find("last", found);
    *failed = allocation_failed();
    check(first != XPC_BUNDLE_NONE, "a shortage is not taken for an absence");
    check(*failed || first == XPC_BUNDLE_FOUND, "without one the service is found");
    check(finds("last", "F.framework/Versions/A/XPCServices/last.xpc") &&
              finds("two", "App.app/Contents/XPCServices/two.xpc") &&
              finds("same", "App.app/Contents/XPCServices/same.xpc") && finds_none("none"),
          "the next search finds everything, in the same order");
}

void test_scan_allocations(void)
{
    static char image[1024];

    make_bundle("App.app/Contents/XPCServices/one.xpc", "one", "");
    make_bundle("App.app/Contents/XPCServices/two.xpc", "two",
                "<key>a</key><array><real>1e999"
                "</real><data>AAAA</data></array>");
    make_bundle("App.app/Contents/XPCServices/same.xpc", "same", "");
    make_bundle("F.framework/Versions/A/XPCServices/last.xpc", "last", "");
    make_bundle("F.framework/Versions/A/XPCServices/same.xpc", "same", "");
    strcpy(image, in_tree("F.framework/Versions/A/F"));
    image_load(image, NULL);
    set_program("App.app");
    failed = shared_flag();
    for (failing = 1; *failed && failing < 2000; failing++) {
        if (!well_in_child(one_failure)) {
            printf("  allocation %ld\n", failing);
            check(false, "a search with a failed allocation");
            break;
        }
    }
    check(failing > 40 && failing < 2000, "every allocation of the search failed once");
}

/* An image dyld reports later, for which there is no memory just then. */
void test_scan_images_unnoted(void)
{
    static char image[1024];

    make_bundle("F.framework/Versions/A/XPCServices/F.xpc", "f", "");
    strcpy(image, in_tree("F.framework/Versions/A/F"));
    program_set("/usr/bin/tool");
    check(finds_none("f"), "the framework is not loaded");
    fail_allocation(1);
    image_load(image, NULL);
    check(allocation_failed(), "there is no memory to note it");
    check(finds("f", "F.framework/Versions/A/XPCServices/F.xpc"), "the next search lists again");
}

void test_scan_descriptors(void)
{
    struct rlimit old;
    struct rlimit none;
    bundle_path_t found;

    make_bundle("App.app/Contents/XPCServices/one.xpc", "one", "");
    set_program("App.app");
    getrlimit(RLIMIT_NOFILE, &old);
    none = old;
    none.rlim_cur = 0;
    setrlimit(RLIMIT_NOFILE, &none);
    check(xpc_bundle_find("one", found) == XPC_BUNDLE_SHORTAGE, "no descriptor is no answer");
    setrlimit(RLIMIT_NOFILE, &old);
    check(finds("one", "App.app/Contents/XPCServices/one.xpc"), "with one it is found");
}

static pthread_barrier_t barrier;

static void *first_search(void *argument)
{
    (void)argument;
    pthread_barrier_wait(&barrier);
    check(finds("last", "F.framework/Versions/A/XPCServices/last.xpc") &&
              finds("one", "App.app/Contents/XPCServices/one.xpc"),
          "every thread finds what there is");
    return NULL;
}

static void *load_images(void *argument)
{
    static char paths[50][1100];

    pthread_barrier_wait(&barrier);
    for (int i = 0; i < 50; i++) {
        snprintf(paths[i], sizeof(paths[i]), "%s/L%d.framework/L%d", (const char *)argument, i, i);
        image_load(paths[i], NULL);
    }
    return NULL;
}

static void searching_threads(void)
{
    pthread_t threads[9];

    pthread_barrier_init(&barrier, NULL, 9);
    for (int i = 0; i < 8; i++) {
        pthread_create(&threads[i], NULL, first_search, NULL);
    }
    pthread_create(&threads[8], NULL, load_images, (void *)(uintptr_t)tree());
    for (int i = 0; i < 9; i++) {
        pthread_join(threads[i], NULL);
    }
}

void test_scan_threads(void)
{
    static char image[1024];

    make_bundle("App.app/Contents/XPCServices/one.xpc", "one", "");
    make_bundle("F.framework/Versions/A/XPCServices/last.xpc", "last", "");
    strcpy(image, in_tree("F.framework/Versions/A/F"));
    image_load(image, NULL);
    set_program("App.app");
    for (int i = 0; i < 20; i++) {
        check(well_in_child(searching_threads), "threads that search at one time");
    }
}

static void *search_beside(void *argument)
{
    (void)argument;
    check(finds("one", "App.app/Contents/XPCServices/one.xpc"), "the other thread finds it");
    return NULL;
}

static pthread_t beside;

static void initializer(void)
{
    pthread_create(&beside, NULL, search_beside, NULL);
    /* It is in its first search now, and waits for the lock dlopen() has. */
    usleep(50000);
    check(finds("one", "App.app/Contents/XPCServices/one.xpc"), "so does the initializer");
}

void test_scan_initializer(void)
{
    make_bundle("App.app/Contents/XPCServices/one.xpc", "one", "");
    set_program("App.app");
    image_load("/usr/lib/libx.dylib", initializer);
    pthread_join(beside, NULL);
}

static int forks;

static void search_after_fork(void)
{
    xpc_atfork_child();
    check(finds("one", "App.app/Contents/XPCServices/one.xpc") &&
              finds("last", "F.framework/Versions/A/XPCServices/last.xpc"),
          "the child finds what there is");
}

static void fork_now(void)
{
    forks++;
    check(well_in_child(search_after_fork), "a fork in the middle of a search");
}

static void fork_in_search(void)
{
    call_at_allocation(failing, fork_now);
    check(finds("last", "F.framework/Versions/A/XPCServices/last.xpc"), "the parent goes on");
    call_at_allocation(0, NULL);
    *failed = forks != 0;
}

/* The locks are held and the tables half made when the child gets them. */
void test_scan_fork(void)
{
    static char image[1024];

    make_bundle("App.app/Contents/XPCServices/one.xpc", "one", "");
    make_bundle("F.framework/Versions/A/XPCServices/last.xpc", "last", "");
    strcpy(image, in_tree("F.framework/Versions/A/F"));
    image_load(image, NULL);
    set_program("App.app");
    failed = shared_flag();
    for (failing = 1; *failed && failing < 2000; failing++) {
        if (!well_in_child(fork_in_search)) {
            check(false, "a search with a fork in it");
            break;
        }
    }
    check(failing > 20 && failing < 2000, "a fork at every allocation of the search");
}

static uint64_t next_random(uint64_t *state)
{
    *state ^= *state << 13;
    *state ^= *state >> 7;
    *state ^= *state << 17;
    return *state;
}

/* Info.plist with bytes changed, cut out and cut off: the sanitizers judge. */
void test_scan_mutated(void)
{
    const char *limit = getenv("FUZZ_SECONDS");
    const char *seed = getenv("FUZZ_SEED");
    double end = now() + (limit != NULL ? atof(limit) : 2);
    uint64_t state = (seed != NULL ? strtoull(seed, NULL, 10) : 1) * 0x9e3779b97f4a7c15ull | 1;
    unsigned char *original;
    size_t length;
    unsigned long runs = 0;
    unsigned long lists = 0;

    make_bundle("f.xpc", "one",
                "<key>XPCService</key><dict><key>RunLoopType</key><string>NSRunLoop</string>"
                "<key>EnvironmentVariables</key><dict><key>A</key><string>&#x41;</string></dict>"
                "<key>JoinExistingSession</key><true/></dict>");
    if (xpc_file_read(in_tree("f.xpc/Contents/Info.plist"), 1 << 20, &original, &length) != 0) {
        abort();
    }
    for (; now() < end; runs++) {
        unsigned char *bytes = malloc(length);
        size_t left = length;
        xpc_object_t info;

        memcpy(bytes, original, length);
        for (uint64_t changes = 1 + next_random(&state) % 4; changes != 0 && left > 8; changes--) {
            size_t at = next_random(&state) % left;

            switch (next_random(&state) % 8) {
            case 0:
                left = at + 1;
                break;
            case 1:
                memmove(bytes + at, bytes + at + 1, left - at - 1);
                left--;
                break;
            default:
                bytes[at] = (unsigned char)next_random(&state);
            }
        }
        make_file("f.xpc/Contents/Info.plist", bytes, left);
        free(bytes);
        if (xpc_bundle_copy_info(in_tree("f.xpc"), &info) == XPC_BUNDLE_FOUND) {
            const char *name = xpc_dictionary_get_string(info, "CFBundleIdentifier");

            lists++;
            check(name == NULL || strlen(name) < length, "a string ends");
        }
        xpc_release(info);
    }
    free(original);
    check(runs > 100 && lists != 0 && lists != runs, "some of the lists are still lists");
}
