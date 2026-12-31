// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
#ifndef GMETRICTYPES_H
#define GMETRICTYPES_H

// Apple's GMetric records how long the parts of a mode change or a wake take,
// for a tool of its own. Its files are marked unpublished and are not in the
// tree (ADR-610). These are the names IOGraphicsFamily's published sources use;
// the values are ours, and nothing is recorded: the family's ktrace events
// already mark the same places.

enum {
    kGMETRICS_DOMAIN_NONE = 0,
    kGMETRICS_DOMAIN_BACKLIGHT = 1 << 0,
    kGMETRICS_DOMAIN_DISPLAYMODE = 1 << 1,
    kGMETRICS_DOMAIN_DISPLAYWRANGLER = 1 << 2,
    kGMETRICS_DOMAIN_DOZE = 1 << 3,
    kGMETRICS_DOMAIN_FRAMEBUFFER = 1 << 4,
    kGMETRICS_DOMAIN_IODISPLAY = 1 << 5,
    kGMETRICS_DOMAIN_POWER = 1 << 6,
    kGMETRICS_DOMAIN_SLEEP = 1 << 7,
    kGMETRICS_DOMAIN_TERMINATION = 1 << 8,
    kGMETRICS_DOMAIN_VENDOR = 1 << 9,
    kGMETRICS_DOMAIN_WAKE = 1 << 10,
};

enum {
    kGMETRICS_EVENT_START,
    kGMETRICS_EVENT_END,
    kGMETRICS_EVENT_SIGNAL,
};

enum {
    kGMETRICS_MARKER_ENTERING_SLEEP,
    kGMETRICS_MARKER_EXITING_SLEEP,
    kGMETRICS_MARKER_ENTERING_WAKE,
    kGMETRICS_MARKER_EXITING_WAKE,
};

#endif
