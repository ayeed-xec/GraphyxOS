// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
#ifndef IOGRAPHICSUNPUBLISHED_H
#define IOGRAPHICSUNPUBLISHED_H

// Names IOGraphicsFamily's published sources use and no published header has
// (ADR-610). Written from their uses in the sources; the numbers are ours.

#include <stddef.h>
#include <stdint.h>

#include <IOKit/graphics/IOGraphicsTypesPrivate.h>

#include "IOFramebufferModes.h"
#include "xxh64.h"

// A target of Apple's that no published header names, and that we are not.
#define TARGET_OS_ARROW 0

// Codes of kernel trace events, after the published ones of IOGraphicsKTrace.h.
enum {
    DBG_IOG_LOG_SYNCH = 200,
    DBG_IOG_SYSTEM_WORK,
    DBG_IOG_SET_ATTR_FOR_CONN_EXT,
    DBG_IOG_FB_EXT_CLOSE,
    DBG_IOG_EXT_PROCESS_CONNECT_CHANGE,
    DBG_IOG_CURSORLOCK,
    DBG_IOG_ASYNC_WORK,
    DBG_IOG_TIMELOCK,
    DBG_IOG_MUX_ACTIVITY_CHANGE,
    DBG_IOG_MSG_CONNECT_CHANGE,
    DBG_IOG_EXT_END_CONNECT_CHANGE,
    DBG_IOG_CONNECT_WORK_ASYNC,
    DBG_IOG_CONNECT_CHANGE_INTERRUPT_V2,
    DBG_IOG_CAPTURED_RETRAIN,
    DBG_IOG_BUILTIN_PANEL_POWER,
};

// The place in the family an event comes from.
enum {
    DBG_IOG_SOURCE_VENDOR = 200,
    DBG_IOG_SOURCE_SYSWORK_RESETCLAMSHELL_V2,
    DBG_IOG_SOURCE_SET_TRANSFORM,
    DBG_IOG_SOURCE_SET_ATTR_FOR_CONN_EXT,
    DBG_IOG_SOURCE_SERVER_ACK_TIMEOUT,
    DBG_IOG_SOURCE_OVERSCAN,
    DBG_IOG_SOURCE_INIT_FB,
    DBG_IOG_SOURCE_DO_SET_DISPLAY_MODE,
    DBG_IOG_SOURCE_DO_SETUP,
};

// A window server built against at least this IOGRAPHICSTYPES_REV names the
// message it acknowledges. IOGraphics-530.9, the first with the protocol, has
// revision 67.
enum { kServerAckProtocolGraphicsTypesRev = 67 };

// What the display wrangler tells its clients about the built-in panel.
enum { IODW_BUILTIN_PANEL_POWER_VERSION = 1 };
struct IODWBuiltinPanelPower_t {
    uint32_t version;
    uint32_t state;
    uint64_t mct;
};

static inline uint64_t XXH64(const void *data, size_t length)
{
    return xxh64(data, length, 0);
}

// The trace of the automatic backlight, which goes to a tool that is not
// published. Nothing is recorded.
enum {
    ABL_SOURCE_IOD_ADDPARAMETERHANDLER,
    ABL_SOURCE_IOD_SETPARAMETER,
    ABL_SOURCE_IOD_DOINTEGERSET,
    ABL_SOURCE_IOD_DOUPDATE,
};
enum {
    ABL_SET_BRIGHTNESS,
    ABL_SET_BRIGHTNESS_PROBE,
    ABL_SET_DISPLAY_POWER,
    ABL_COMMIT,
};
#define ABLTRACE_RAW(...)                                                                          \
    do {                                                                                           \
        (void)_t0_;                                                                                \
    } while (0)
#define ABL_GT_SET_DISPLAY(display, value, ...)                                                    \
    do {                                                                                           \
        (void)(value);                                                                             \
    } while (0)
#define ABL_GT_SET_BRIGHTNESS(...) ((void)0)
#define ABL_GT_SET_BRIGHTNESS_PROBE(...) ((void)0)
#define ABL_GT_COMMITTED(...) ((void)0)
#define ABL_GT_SET_DISPLAY_POWER(...) ((void)0)
#define ABL_GT_DO_UPDATE(...) ((void)0)

#endif
