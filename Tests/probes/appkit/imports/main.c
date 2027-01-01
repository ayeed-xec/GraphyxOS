// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// appkit/imports: which names the programs installed on this Mac import from AppKit, and
// how many programs import each. It asks the Mac's own `nm` for the undefined symbols of
// each program's executables and keeps the lines bound to AppKit. Only a program's own
// list of imports is read: no code, and nothing of AppKit itself. The result names no
// program and no path: symbols and counts only.

#include "../../probe.h"

#include <dirent.h>
#include <fcntl.h>
#include <spawn.h>
#include <stdbool.h>
#include <stdint.h>
#include <sys/stat.h>

extern char **environ;

struct symbol {
    char *name;
    unsigned programs; // programs that import it
    unsigned seen_in;  // the last program counted, so that one program counts once
};

static struct symbol *symbols;
static size_t symbol_count, symbol_room;
static size_t *slots; // open addressing over `symbols`, index + 1; 0 is empty
static size_t slot_count;

static size_t hash(const char *s)
{
    size_t h = 1469598103934665603u; // FNV-1a
    for (; *s != '\0'; s++)
        h = (h ^ (unsigned char)*s) * 1099511628211u;
    return h;
}

static void grow_slots(void)
{
    size_t count = slot_count == 0 ? 4096 : slot_count * 2;
    size_t *fresh = calloc(count, sizeof(*fresh));
    must(fresh != NULL, "calloc slots");
    for (size_t i = 0; i < symbol_count; i++) {
        size_t at = hash(symbols[i].name) & (count - 1);
        while (fresh[at] != 0)
            at = (at + 1) & (count - 1);
        fresh[at] = i + 1;
    }
    free(slots);
    slots = fresh;
    slot_count = count;
}

static void count_symbol(const char *name, unsigned program)
{
    if (symbol_count * 2 >= slot_count)
        grow_slots();
    size_t at = hash(name) & (slot_count - 1);
    while (slots[at] != 0 && strcmp(symbols[slots[at] - 1].name, name) != 0)
        at = (at + 1) & (slot_count - 1);
    if (slots[at] == 0) {
        if (symbol_count == symbol_room) {
            symbol_room = symbol_room == 0 ? 1024 : symbol_room * 2;
            symbols = realloc(symbols, symbol_room * sizeof(*symbols));
            must(symbols != NULL, "realloc symbols");
        }
        symbols[symbol_count].name = strdup(name);
        must(symbols[symbol_count].name != NULL, "strdup");
        symbols[symbol_count].programs = 0;
        symbols[symbol_count].seen_in = 0;
        slots[at] = ++symbol_count;
    }
    struct symbol *s = &symbols[slots[at] - 1];
    if (s->seen_in != program) {
        s->seen_in = program;
        s->programs++;
    }
}

// Runs `nm -m -u <file>` and counts the symbols bound to AppKit. Returns how many lines
// were bound to it, or -1 when nm could not be run.
static long imports_of(const char *file, unsigned program)
{
    static const char suffix[] = " (from AppKit)";
    int fds[2];
    if (pipe(fds) != 0)
        return -1;
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, fds[1], STDOUT_FILENO);
    posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
    posix_spawn_file_actions_addclose(&actions, fds[0]);
    posix_spawn_file_actions_addclose(&actions, fds[1]);
    char *const arguments[] = {"nm", "-m", "-u", (char *)(uintptr_t)file, NULL};
    pid_t child;
    int spawned = posix_spawn(&child, "/usr/bin/nm", &actions, NULL, arguments, environ);
    posix_spawn_file_actions_destroy(&actions);
    close(fds[1]);
    if (spawned != 0) {
        close(fds[0]);
        return -1;
    }

    long bound = 0;
    FILE *in = fdopen(fds[0], "r");
    char *line = NULL;
    size_t room = 0;
    ssize_t length;
    while (in != NULL && (length = getline(&line, &room, in)) > 0) {
        while (length > 0 && (line[length - 1] == '\n' || line[length - 1] == '\r'))
            line[--length] = '\0';
        size_t tail = sizeof(suffix) - 1;
        if ((size_t)length <= tail || strcmp(line + length - tail, suffix) != 0)
            continue;
        line[(size_t)length - tail] = '\0';
        const char *name = strrchr(line, ' ');
        name = name != NULL ? name + 1 : line;
        if (*name == '\0')
            continue;
        count_symbol(name, program);
        bound++;
    }
    free(line);
    if (in != NULL)
        fclose(in);
    else
        close(fds[0]);
    int status;
    while (waitpid(child, &status, 0) < 0 && errno == EINTR) {
    }
    return bound;
}

static unsigned programs, with_appkit, unreadable;

// One application bundle: every regular file in Contents/MacOS.
static void bundle(const char *path)
{
    char folder[4096];
    if (snprintf(folder, sizeof(folder), "%s/Contents/MacOS", path) >= (int)sizeof(folder))
        return;
    DIR *dir = opendir(folder);
    if (dir == NULL)
        return;
    unsigned program = ++programs;
    long bound = 0;
    bool ran = false;
    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL) {
        char file[4096];
        struct stat info;
        if (entry->d_name[0] == '.' ||
            snprintf(file, sizeof(file), "%s/%s", folder, entry->d_name) >= (int)sizeof(file) ||
            stat(file, &info) != 0 || !S_ISREG(info.st_mode))
            continue;
        long found = imports_of(file, program);
        if (found >= 0) {
            ran = true;
            bound += found;
        }
    }
    closedir(dir);
    if (!ran)
        unreadable++;
    else if (bound > 0)
        with_appkit++;
}

// The bundles directly in a folder, and those one folder further down (Utilities).
static void folder_of_bundles(const char *path, int depth)
{
    DIR *dir = opendir(path);
    if (dir == NULL)
        return;
    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL) {
        char child[4096];
        size_t length = strlen(entry->d_name);
        if (entry->d_name[0] == '.' ||
            snprintf(child, sizeof(child), "%s/%s", path, entry->d_name) >= (int)sizeof(child))
            continue;
        if (length > 4 && strcmp(entry->d_name + length - 4, ".app") == 0)
            bundle(child);
        else if (depth > 0)
            folder_of_bundles(child, depth - 1);
    }
    closedir(dir);
}

static int by_count(const void *a, const void *b)
{
    const struct symbol *x = a, *y = b;
    if (x->programs != y->programs)
        return x->programs > y->programs ? -1 : 1;
    return strcmp(x->name, y->name);
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);
    alarm(900); // hundreds of programs, each read by nm

    struct stat info;
    probe_note("tool", "nm=%s", stat("/usr/bin/nm", &info) == 0 ? "present" : "absent");
    folder_of_bundles("/Applications", 1);
    folder_of_bundles("/System/Applications", 1);
    probe_note("scanned", "programs=%u with-appkit=%u unreadable=%u distinct-symbols=%zu", programs,
               with_appkit, unreadable, symbol_count);

    qsort(symbols, symbol_count, sizeof(*symbols), by_count);
    unsigned classes = 0;
    for (size_t i = 0; i < symbol_count; i++) {
        static const char class_prefix[] = "_OBJC_CLASS_$_";
        bool is_class = strncmp(symbols[i].name, class_prefix, sizeof(class_prefix) - 1) == 0;
        classes += is_class;
        probe_note(is_class ? "class" : "symbol", "name=%s programs=%u", symbols[i].name,
                   symbols[i].programs);
    }
    probe_note("total", "classes=%u other-symbols=%zu", classes, symbol_count - classes);
    return 0;
}
