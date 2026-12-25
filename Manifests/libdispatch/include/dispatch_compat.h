/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * Declarations the newer libdispatch (1542.100.32) expects from headers
 * that are newer than the pinned xnu (12377.121.6) / libpthread:
 *
 *  - _pthread_priority_has_qos() and _pthread_priority_relpri(): inline
 *    helpers of newer bsd/pthread/priority_private.h, used by queue.c and
 *    mach.c. They follow the encoding documented in that header: a priority
 *    carries a QoS class unless it is a sched-priority or event-manager
 *    priority, and the relative priority is stored in the low byte, biased
 *    by one.
 *
 *  - work_interval_instance_*() and struct work_interval_data: the
 *    instance-based work interval API added after the pin. Only the
 *    types and prototypes are given here; the functions belong to
 *    libpthread and stay undefined until it is re-pinned, recorded as
 *    link gaps in Manifests/known-gaps.toml (ADR-125).
 *
 * This header is force-included (-include dispatch_compat.h) and staged
 * into gen/ by the manifest's [[generate]] step (ADR-125).
 */
#ifndef __DISPATCH_COMPAT_OVERLAY__
#define __DISPATCH_COMPAT_OVERLAY__

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#if defined(__APPLE__) && !TARGET_OS_SIMULATOR

#ifndef _PTHREAD_PRIORITY_SCHED_PRI_FLAG
#define _PTHREAD_PRIORITY_SCHED_PRI_FLAG 0x20000000u
#endif
#ifndef _PTHREAD_PRIORITY_EVENT_MANAGER_FLAG
#define _PTHREAD_PRIORITY_EVENT_MANAGER_FLAG 0x02000000u
#endif
#ifndef _PTHREAD_PRIORITY_VALID_QOS_CLASS_MASK
#define _PTHREAD_PRIORITY_VALID_QOS_CLASS_MASK 0x00003f00u
#endif
#ifndef _PTHREAD_PRIORITY_PRIORITY_MASK
#define _PTHREAD_PRIORITY_PRIORITY_MASK 0x000000ffu
#endif
#ifndef _PTHREAD_PRIORITY_PRIORITY_SHIFT
#define _PTHREAD_PRIORITY_PRIORITY_SHIFT 0
#endif

__attribute__((always_inline, const)) static inline bool _pthread_priority_has_qos(unsigned long pp)
{
    return (pp & (_PTHREAD_PRIORITY_SCHED_PRI_FLAG | _PTHREAD_PRIORITY_EVENT_MANAGER_FLAG)) == 0 &&
           (pp & _PTHREAD_PRIORITY_VALID_QOS_CLASS_MASK) != 0;
}

__attribute__((always_inline, const)) static inline int _pthread_priority_relpri(unsigned long pp)
{
    if (_pthread_priority_has_qos(pp)) {
        pp &= _PTHREAD_PRIORITY_PRIORITY_MASK;
        pp >>= _PTHREAD_PRIORITY_PRIORITY_SHIFT;
        return (int8_t)pp + 1;
    }
    return 0;
}

struct work_interval_instance;

struct work_interval_data {
    uint64_t wid_external_wakeups;
    uint64_t wid_total_wakeups;
    uint64_t wid_cycles;
    uint64_t wid_instructions;
    uint64_t wid_user_time_mach;
    uint64_t wid_system_time_mach;
};

struct work_interval_instance *work_interval_instance_alloc(struct work_interval *wi);
void work_interval_instance_free(struct work_interval_instance *wii);
void work_interval_instance_clear(struct work_interval_instance *wii);
void work_interval_instance_set_start(struct work_interval_instance *wii, uint64_t start);
void work_interval_instance_set_deadline(struct work_interval_instance *wii, uint64_t deadline);
void work_interval_instance_set_complexity(struct work_interval_instance *wii, uint64_t complexity);
void work_interval_instance_set_finish(struct work_interval_instance *wii, uint64_t finish);
int work_interval_instance_start(struct work_interval_instance *wii);
int work_interval_instance_update(struct work_interval_instance *wii);
int work_interval_instance_finish(struct work_interval_instance *wii);
int work_interval_instance_get_telemetry_data(struct work_interval_instance *wii,
                                              struct work_interval_data *data, size_t size);

#endif /* __APPLE__ && !TARGET_OS_SIMULATOR */

#endif /* __DISPATCH_COMPAT_OVERLAY__ */
