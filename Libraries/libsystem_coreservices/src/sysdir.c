/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * sysdir(3): the standard system directories, one path at a time and in search
 * order. Docs/spec/libsystem_coreservices.md has the behaviour and its sources.
 *
 * The state names the next path to return, so an enumeration needs no memory
 * and can be copied. It has the directory in bits 24 to 31, the step within the
 * domain in bits 16 to 23, and the domains still to visit in bits 0 to 3.
 */

#include <NSSystemDirectories.h>
#include <sysdir.h>

#include <limits.h>
#include <pthread.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#define DIRECTORY_SHIFT 24
#define STEP_SHIFT 16
#define WITH_LOCAL (1u << 4) /* the enumeration includes the local domain */
#define FIELD_MASK 0xffu
#define COUNT(array) (sizeof(array) / sizeof((array)[0]))

#define USER SYSDIR_DOMAIN_MASK_USER
#define LOCAL SYSDIR_DOMAIN_MASK_LOCAL
#define NETWORK SYSDIR_DOMAIN_MASK_NETWORK
#define SYSTEM SYSDIR_DOMAIN_MASK_SYSTEM
#define EVERY (USER | LOCAL | NETWORK | SYSTEM)

struct directory {
    const char *path;     /* below the root of the domain */
    unsigned int domains; /* the domains that have it */
    const char *system;   /* the root of the system domain */
};

/* Indexed by sysdir_search_path_directory_t. The system's own applications
 * are in /System/Applications (macOS 10.15 and later); /Developer has always
 * been at the root. */
static const struct directory directories[] = {
    [SYSDIR_DIRECTORY_APPLICATION] = {"/Applications", EVERY, "/System"},
    [SYSDIR_DIRECTORY_DEMO_APPLICATION] = {"/Applications/Demos", EVERY, "/System"},
    [SYSDIR_DIRECTORY_DEVELOPER_APPLICATION] = {"/Developer/Applications", EVERY, ""},
    [SYSDIR_DIRECTORY_ADMIN_APPLICATION] = {"/Applications/Utilities", EVERY, "/System"},
    [SYSDIR_DIRECTORY_LIBRARY] = {"/Library", EVERY, "/System"},
    [SYSDIR_DIRECTORY_DEVELOPER] = {"/Developer", EVERY, ""},
    [SYSDIR_DIRECTORY_USER] = {"/Users", LOCAL | NETWORK, NULL},
    [SYSDIR_DIRECTORY_DOCUMENTATION] = {"/Library/Documentation", EVERY, "/System"},
    [SYSDIR_DIRECTORY_DOCUMENT] = {"/Documents", USER, NULL},
    [SYSDIR_DIRECTORY_CORESERVICE] = {"/Library/CoreServices", SYSTEM, "/System"},
    [SYSDIR_DIRECTORY_AUTOSAVED_INFORMATION] = {"/Library/Autosave Information", USER, NULL},
    [SYSDIR_DIRECTORY_DESKTOP] = {"/Desktop", USER, NULL},
    [SYSDIR_DIRECTORY_CACHES] = {"/Library/Caches", USER | LOCAL | SYSTEM, "/System"},
    [SYSDIR_DIRECTORY_APPLICATION_SUPPORT] = {"/Library/Application Support", EVERY, ""},
    [SYSDIR_DIRECTORY_DOWNLOADS] = {"/Downloads", USER, NULL},
    [SYSDIR_DIRECTORY_INPUT_METHODS] = {"/Library/Input Methods", EVERY, "/System"},
    [SYSDIR_DIRECTORY_MOVIES] = {"/Movies", USER, NULL},
    [SYSDIR_DIRECTORY_MUSIC] = {"/Music", USER, NULL},
    [SYSDIR_DIRECTORY_PICTURES] = {"/Pictures", USER, NULL},
    [SYSDIR_DIRECTORY_PRINTER_DESCRIPTION] = {"/Library/Printers/PPDs", SYSTEM, "/System"},
    [SYSDIR_DIRECTORY_SHARED_PUBLIC] = {"/Public", USER, NULL},
    [SYSDIR_DIRECTORY_PREFERENCE_PANES] = {"/Library/PreferencePanes", USER | LOCAL | SYSTEM,
                                           "/System"},
};

static const unsigned char all_applications[] = {
    SYSDIR_DIRECTORY_APPLICATION,
    SYSDIR_DIRECTORY_ADMIN_APPLICATION,
    SYSDIR_DIRECTORY_DEVELOPER_APPLICATION,
    SYSDIR_DIRECTORY_DEMO_APPLICATION,
};

static const unsigned char all_libraries[] = {
    SYSDIR_DIRECTORY_LIBRARY,
    SYSDIR_DIRECTORY_DEVELOPER,
};

/* The directory at a step of dir, or NULL after its last step. */
static const struct directory *directory_at(unsigned int dir, unsigned int step)
{
    if (dir == SYSDIR_DIRECTORY_ALL_APPLICATIONS)
        return step < COUNT(all_applications) ? &directories[all_applications[step]] : NULL;
    if (dir == SYSDIR_DIRECTORY_ALL_LIBRARIES)
        return step < COUNT(all_libraries) ? &directories[all_libraries[step]] : NULL;
    if (dir == 0 || dir >= COUNT(directories) || step != 0)
        return NULL;
    return &directories[dir];
}

static const char *root_of(const struct directory *directory, unsigned int domain)
{
    switch (domain) {
    case USER:
        return "~";
    case NETWORK:
        return "/Network";
    case SYSTEM:
        return directory->system;
    default:
        return "";
    }
}

static const char *next_root = "";

static void read_next_root(void)
{
    const char *value = issetugid() ? NULL : getenv("NEXT_ROOT");
    char *copy = value != NULL ? strdup(value) : NULL;

    if (copy != NULL)
        next_root = copy;
}

sysdir_search_path_enumeration_state
sysdir_start_search_path_enumeration(sysdir_search_path_directory_t dir,
                                     sysdir_search_path_domain_mask_t domainMask)
{
    unsigned int domains = domainMask & EVERY;

    if (directory_at(dir, 0) == NULL || domains == 0)
        return 0;
    return dir << DIRECTORY_SHIFT | domains | ((domains & LOCAL) != 0 ? WITH_LOCAL : 0);
}

sysdir_search_path_enumeration_state
sysdir_get_next_search_path_enumeration(sysdir_search_path_enumeration_state state, char *path)
{
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    unsigned int dir = state >> DIRECTORY_SHIFT & FIELD_MASK;
    unsigned int step = state >> STEP_SHIFT & FIELD_MASK;
    unsigned int domains = state & EVERY;

    for (; domains != 0; domains &= domains - 1, step = 0) {
        unsigned int domain = domains & -domains;
        const struct directory *directory;

        for (; (directory = directory_at(dir, step)) != NULL; step++) {
            const char *root;

            if ((directory->domains & domain) == 0)
                continue;
            root = root_of(directory, domain);
            /* Where the system has no place of its own, its path is the
             * local domain's, which has been returned already. */
            if (domain == SYSTEM && root[0] == '\0' && (state & WITH_LOCAL) != 0)
                continue;
            pthread_once(&once, read_next_root);
            strlcpy(path, root[0] == '~' ? "" : next_root, PATH_MAX);
            strlcat(path, root, PATH_MAX);
            strlcat(path, directory->path, PATH_MAX);
            return dir << DIRECTORY_SHIFT | (step + 1) << STEP_SHIFT | domains |
                   (state & WITH_LOCAL);
        }
    }
    return 0;
}

/* The names of the API before macOS 10.12, <NSSystemDirectories.h>. */

NSSearchPathEnumerationState NSStartSearchPathEnumeration(NSSearchPathDirectory dir,
                                                          NSSearchPathDomainMask domainMask)
{
    return sysdir_start_search_path_enumeration((sysdir_search_path_directory_t)dir,
                                                (sysdir_search_path_domain_mask_t)domainMask);
}

NSSearchPathEnumerationState NSGetNextSearchPathEnumeration(NSSearchPathEnumerationState state,
                                                            char *path)
{
    return sysdir_get_next_search_path_enumeration(state, path);
}
