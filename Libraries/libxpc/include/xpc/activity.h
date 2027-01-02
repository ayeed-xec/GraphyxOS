// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

/*
 * XPC activities: work that the system starts when its time has come. The names and
 * their meaning are those of Apple's public documentation (Docs/spec/launchd.md, "XPC
 * activities").
 */

#ifndef XPC_ACTIVITY_H
#define XPC_ACTIVITY_H

#include <xpc/base.h>
#include <xpc/xpc.h>

XPC_BEGIN_DECLS

typedef xpc_object_t xpc_activity_t;
typedef void (^xpc_activity_handler_t)(xpc_activity_t activity);

enum {
    XPC_ACTIVITY_STATE_CHECK_IN,
    XPC_ACTIVITY_STATE_WAIT,
    XPC_ACTIVITY_STATE_RUN,
    XPC_ACTIVITY_STATE_DEFER,
    XPC_ACTIVITY_STATE_CONTINUE,
    XPC_ACTIVITY_STATE_DONE,
};
typedef long xpc_activity_state_t;

/* As criteria: finds what was registered before, and changes nothing. */
XPC_EXPORT extern const xpc_object_t XPC_ACTIVITY_CHECK_IN;

/* Keys of the criteria. Times are integers, in seconds. */
XPC_EXPORT extern const char *const XPC_ACTIVITY_INTERVAL;
XPC_EXPORT extern const char *const XPC_ACTIVITY_REPEATING;
XPC_EXPORT extern const char *const XPC_ACTIVITY_DELAY;
XPC_EXPORT extern const char *const XPC_ACTIVITY_GRACE_PERIOD;
XPC_EXPORT extern const char *const XPC_ACTIVITY_PRIORITY;
XPC_EXPORT extern const char *const XPC_ACTIVITY_ALLOW_BATTERY;
XPC_EXPORT extern const char *const XPC_ACTIVITY_REQUIRE_SCREEN_SLEEP;
XPC_EXPORT extern const char *const XPC_ACTIVITY_PREVENT_DEVICE_SLEEP;
XPC_EXPORT extern const char *const XPC_ACTIVITY_REQUIRE_BATTERY_LEVEL;
XPC_EXPORT extern const char *const XPC_ACTIVITY_REQUIRE_HDD_SPINNING;

/* Values of XPC_ACTIVITY_PRIORITY. */
XPC_EXPORT extern const char *const XPC_ACTIVITY_PRIORITY_MAINTENANCE;
XPC_EXPORT extern const char *const XPC_ACTIVITY_PRIORITY_UTILITY;

/* Values of the times. */
XPC_EXPORT extern const int64_t XPC_ACTIVITY_INTERVAL_1_MIN;
XPC_EXPORT extern const int64_t XPC_ACTIVITY_INTERVAL_5_MIN;
XPC_EXPORT extern const int64_t XPC_ACTIVITY_INTERVAL_15_MIN;
XPC_EXPORT extern const int64_t XPC_ACTIVITY_INTERVAL_30_MIN;
XPC_EXPORT extern const int64_t XPC_ACTIVITY_INTERVAL_1_HOUR;
XPC_EXPORT extern const int64_t XPC_ACTIVITY_INTERVAL_4_HOURS;
XPC_EXPORT extern const int64_t XPC_ACTIVITY_INTERVAL_8_HOURS;
XPC_EXPORT extern const int64_t XPC_ACTIVITY_INTERVAL_1_DAY;
XPC_EXPORT extern const int64_t XPC_ACTIVITY_INTERVAL_7_DAYS;

XPC_EXPORT void xpc_activity_register(const char *identifier, xpc_object_t criteria,
                                      xpc_activity_handler_t handler);
XPC_EXPORT void xpc_activity_unregister(const char *identifier);
/* The caller releases it. NULL when the activity is done or has none. */
XPC_EXPORT xpc_object_t xpc_activity_copy_criteria(xpc_activity_t activity);
XPC_EXPORT void xpc_activity_set_criteria(xpc_activity_t activity, xpc_object_t criteria);
XPC_EXPORT xpc_activity_state_t xpc_activity_get_state(xpc_activity_t activity);
XPC_EXPORT bool xpc_activity_set_state(xpc_activity_t activity, xpc_activity_state_t state);
XPC_EXPORT bool xpc_activity_should_defer(xpc_activity_t activity);

XPC_END_DECLS

#endif
