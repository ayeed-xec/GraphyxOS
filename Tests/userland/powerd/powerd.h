// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The functions that powerd's Mach service calls for a message, as powermanagement.defs declares
// them. Memory goes to powerd with a message and comes back with the answer.
#pragma once
#include <stdint.h>

typedef struct {
    uint32_t value[8]; // the third is the group, the sixth the process
} caller;

enum { NAME_SIZE = 1024 };

int _io_pm_get_value_int(uint32_t, caller, int, int *);
int _io_pm_set_value_int(uint32_t, caller, int, int, int *);
int _io_pm_force_active_settings(uint32_t, caller, uintptr_t, uint32_t, int *);
int _io_pm_schedule_power_event(uint32_t, caller, uintptr_t, uint32_t, int, int *);
int _io_pm_schedule_repeat_event(uint32_t, caller, uintptr_t, uint32_t, int, int *);
int _io_pm_cancel_repeat_events(uint32_t, caller, int *);
int _io_pm_last_wake_time(uint32_t, uintptr_t *, uint32_t *, uintptr_t *, uint32_t *, int *);
int _io_pm_assertion_create(uint32_t, caller, uintptr_t, uint32_t, int *, int *, int *, int *);
int _io_pm_assertion_set_properties(uint32_t, caller, int, uintptr_t, uint32_t, int *, int *, int *,
                                    int *);
int _io_pm_assertion_retain_release(uint32_t, caller, int, int, int *, int *, int *, int *);
int _io_pm_assertion_copy_details(uint32_t, caller, int, int, uintptr_t, uint32_t, uintptr_t *,
                                  uint32_t *, int *);
int _io_pm_declare_system_active(uint32_t, caller, int *, uintptr_t, uint32_t, int *, int *);
int _io_pm_declare_user_active(uint32_t, caller, int, uintptr_t, uint32_t, int *, int *, int *);
int _io_pm_declare_network_client_active(uint32_t, caller, uintptr_t, uint32_t, int *, int *,
                                         int *);
int _io_pm_get_uuid(uint32_t, int, char *, int *);
int _io_pm_connection_create(uint32_t, caller, char *, int, uint32_t *, int *);
int _io_pm_connection_schedule_notification(uint32_t, caller, uint32_t, uint32_t, int, int *);
int _io_pm_connection_release(uint32_t, uint32_t, int *, caller);
int _io_pm_connection_acknowledge_event(uint32_t, caller, uint32_t, int, uintptr_t, uint32_t,
                                        int *);
int _io_ps_new_pspowersource(uint32_t, caller, int *, int *);
int _io_ps_update_pspowersource(uint32_t, caller, int, uintptr_t, uint32_t, int *);
int _io_ps_release_pspowersource(uint32_t, caller, int);
int _io_ps_copy_powersources_info(uint32_t, caller, int, uintptr_t *, uint32_t *, int *);
int _io_pm_hid_event_report_activity(uint32_t, caller, int, int *);
int _io_pm_hid_event_copy_history(uint32_t, uintptr_t *, uint32_t *, int *);
int _io_pm_set_debug_flags(uint32_t, caller, uint32_t, uint32_t, uint32_t *, int *);
int _io_pm_set_bt_wake_interval(uint32_t, caller, uint32_t, uint32_t *, int *);
int _io_pm_set_dw_linger_interval(uint32_t, caller, uint32_t, int *);
int _io_pm_change_sa_assertion_behavior(uint32_t, caller, uint32_t, uint32_t *, int *);
int _io_pm_set_sleepservice_wake_time_cap(uint32_t, caller, int, int *);
int _io_pm_get_capability_bits(uint32_t, caller, uint32_t *, int *);
int _io_pm_ctl_assertion_type(uint32_t, caller, char *, int, int *);
int _io_pm_assertion_notify(uint32_t, caller, char *, int, int *);
int _io_pm_assertion_activity_log(uint32_t, caller, uintptr_t *, uint32_t *, uint32_t *, uint32_t *,
                                  int *);
int _io_pm_assertion_activity_aggregate(uint32_t, caller, uintptr_t *, uint32_t *, int *);
int _io_pm_set_exception_limits(uint32_t, caller, uintptr_t, uint32_t, int *);
