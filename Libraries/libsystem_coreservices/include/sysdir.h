/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * <sysdir.h>: the standard system directories, as sysdir(3) describes them.
 * The values are those of CoreFoundation's CFSearchPathDirectory and
 * CFSearchPathDomainMask, which CFSystemDirectories.c passes unchanged. See
 * Docs/spec/libsystem_coreservices.md.
 */

#ifndef __SYSDIR_H__
#define __SYSDIR_H__

#include <Availability.h>
#include <os/base.h>
#include <sys/cdefs.h>

__BEGIN_DECLS

OS_ENUM(sysdir_search_path_directory, unsigned int,
        SYSDIR_DIRECTORY_APPLICATION = 1,            /* Applications */
        SYSDIR_DIRECTORY_DEMO_APPLICATION = 2,       /* Applications/Demos */
        SYSDIR_DIRECTORY_DEVELOPER_APPLICATION = 3,  /* Developer/Applications */
        SYSDIR_DIRECTORY_ADMIN_APPLICATION = 4,      /* Applications/Utilities */
        SYSDIR_DIRECTORY_LIBRARY = 5,                /* Library */
        SYSDIR_DIRECTORY_DEVELOPER = 6,              /* Developer */
        SYSDIR_DIRECTORY_USER = 7,                   /* Users */
        SYSDIR_DIRECTORY_DOCUMENTATION = 8,          /* Library/Documentation */
        SYSDIR_DIRECTORY_DOCUMENT = 9,               /* Documents */
        SYSDIR_DIRECTORY_CORESERVICE = 10,           /* Library/CoreServices */
        SYSDIR_DIRECTORY_AUTOSAVED_INFORMATION = 11, /* Library/Autosave Information */
        SYSDIR_DIRECTORY_DESKTOP = 12,               /* Desktop */
        SYSDIR_DIRECTORY_CACHES = 13,                /* Library/Caches */
        SYSDIR_DIRECTORY_APPLICATION_SUPPORT = 14,   /* Library/Application Support */
        SYSDIR_DIRECTORY_DOWNLOADS = 15,             /* Downloads */
        SYSDIR_DIRECTORY_INPUT_METHODS = 16,         /* Library/Input Methods */
        SYSDIR_DIRECTORY_MOVIES = 17,                /* Movies */
        SYSDIR_DIRECTORY_MUSIC = 18,                 /* Music */
        SYSDIR_DIRECTORY_PICTURES = 19,              /* Pictures */
        SYSDIR_DIRECTORY_PRINTER_DESCRIPTION = 20,   /* Library/Printers/PPDs */
        SYSDIR_DIRECTORY_SHARED_PUBLIC = 21,         /* Public */
        SYSDIR_DIRECTORY_PREFERENCE_PANES = 22,      /* Library/PreferencePanes */
        SYSDIR_DIRECTORY_ALL_APPLICATIONS = 100,     /* every place for applications */
        SYSDIR_DIRECTORY_ALL_LIBRARIES = 101,        /* every place for resources */
);

OS_ENUM(sysdir_search_path_domain_mask, unsigned int,
        SYSDIR_DOMAIN_MASK_USER = (1UL << 0),    /* the user's home directory, "~" */
        SYSDIR_DOMAIN_MASK_LOCAL = (1UL << 1),   /* this machine */
        SYSDIR_DOMAIN_MASK_NETWORK = (1UL << 2), /* the local network */
        SYSDIR_DOMAIN_MASK_SYSTEM = (1UL << 3),  /* provided with the system */
        SYSDIR_DOMAIN_MASK_ALL = 0x0ffff,        /* all of them, and future ones */
);

typedef unsigned int sysdir_search_path_enumeration_state;

/* Begins an enumeration, in search order. Pass the result to
 * sysdir_get_next_search_path_enumeration. */
sysdir_search_path_enumeration_state
sysdir_start_search_path_enumeration(sysdir_search_path_directory_t dir,
                                     sysdir_search_path_domain_mask_t domainMask)
    __API_AVAILABLE(macos(10.12), ios(10.0), watchos(3.0), tvos(10.0));

/* Stores the next path in path, PATH_MAX bytes, and returns the state for the
 * call after it, or returns 0 when there is no further path. */
sysdir_search_path_enumeration_state
sysdir_get_next_search_path_enumeration(sysdir_search_path_enumeration_state state, char *path)
    __API_AVAILABLE(macos(10.12), ios(10.0), watchos(3.0), tvos(10.0));

__END_DECLS

#endif /* __SYSDIR_H__ */
