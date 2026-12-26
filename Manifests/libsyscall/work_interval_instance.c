/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Work interval instances: one frame or cycle of a work interval, which
 * libdispatch fills in between start and finish. Apple's libsystem_kernel has
 * these calls and its published libsyscall does not; the interface is what the
 * published libdispatch declares and expects (Docs/spec/work-interval.md).
 *
 * The published kernel has one operation for an interval's timing, NOTIFY,
 * which reports a finished one. So starting and updating an instance only
 * check it, and finishing it tells the kernel.
 */

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource_private.h>
#include <sys/work_interval.h>

struct work_interval_instance {
    work_interval_t interval;
    uint64_t start;
    uint64_t deadline;
    uint64_t finish;
    uint64_t complexity;
};

/* The layout libdispatch reads (its struct work_interval_data). */
struct work_interval_data {
    uint64_t wid_external_wakeups;
    uint64_t wid_total_wakeups;
    uint64_t wid_cycles;
    uint64_t wid_instructions;
    uint64_t wid_user_time_mach;
    uint64_t wid_system_time_mach;
};

work_interval_instance_t work_interval_instance_alloc(work_interval_t interval);
void work_interval_instance_free(work_interval_instance_t instance);
void work_interval_instance_clear(work_interval_instance_t instance);
void work_interval_instance_set_start(work_interval_instance_t instance, uint64_t start);
void work_interval_instance_set_deadline(work_interval_instance_t instance, uint64_t deadline);
void work_interval_instance_set_finish(work_interval_instance_t instance, uint64_t finish);
void work_interval_instance_set_complexity(work_interval_instance_t instance, uint64_t complexity);
int work_interval_instance_start(work_interval_instance_t instance);
int work_interval_instance_update(work_interval_instance_t instance);
int work_interval_instance_finish(work_interval_instance_t instance);
int work_interval_instance_get_telemetry_data(work_interval_instance_t instance,
                                              work_interval_data_t data, size_t size);

work_interval_instance_t work_interval_instance_alloc(work_interval_t interval)
{
    work_interval_instance_t instance;

    if (interval == NULL) {
        errno = EINVAL;
        return NULL;
    }
    instance = malloc(sizeof(*instance));
    if (instance != NULL) {
        memset(instance, 0, sizeof(*instance));
        instance->interval = interval;
    }
    return instance;
}

/* The interval stays its creator's. */
void work_interval_instance_free(work_interval_instance_t instance)
{
    free(instance);
}

void work_interval_instance_clear(work_interval_instance_t instance)
{
    work_interval_t interval = instance->interval;

    memset(instance, 0, sizeof(*instance));
    instance->interval = interval;
}

void work_interval_instance_set_start(work_interval_instance_t instance, uint64_t start)
{
    instance->start = start;
}

void work_interval_instance_set_deadline(work_interval_instance_t instance, uint64_t deadline)
{
    instance->deadline = deadline;
}

void work_interval_instance_set_finish(work_interval_instance_t instance, uint64_t finish)
{
    instance->finish = finish;
}

/* The published kernel takes no complexity: it stays here. */
void work_interval_instance_set_complexity(work_interval_instance_t instance, uint64_t complexity)
{
    instance->complexity = complexity;
}

int work_interval_instance_start(work_interval_instance_t instance)
{
    if (instance == NULL || instance->start == 0 || instance->deadline < instance->start) {
        errno = EINVAL;
        return -1;
    }
    return 0;
}

int work_interval_instance_update(work_interval_instance_t instance)
{
    return work_interval_instance_start(instance);
}

int work_interval_instance_finish(work_interval_instance_t instance)
{
    if (instance == NULL || instance->start == 0 || instance->finish < instance->start) {
        errno = EINVAL;
        return -1;
    }
    return work_interval_notify(instance->interval, instance->start, instance->finish,
                                instance->deadline, 0, 0);
}

/*
 * What the calling thread, which leads the interval, has used so far. The
 * kernel gives no wakeups with it, so those are 0.
 */
int work_interval_instance_get_telemetry_data(work_interval_instance_t instance,
                                              work_interval_data_t data, size_t size)
{
    struct thsc_time_cpi counts = {0};

    if (instance == NULL || data == NULL || size != sizeof(*data)) {
        errno = EINVAL;
        return -1;
    }
    memset(data, 0, sizeof(*data));
    if (thread_selfcounts(THSC_TIME_CPI, &counts, sizeof(counts)) != 0) {
        return -1;
    }
    data->wid_cycles = counts.ttci_cycles;
    data->wid_instructions = counts.ttci_instructions;
    data->wid_user_time_mach = counts.ttci_user_time_mach;
    data->wid_system_time_mach = counts.ttci_system_time_mach;
    return 0;
}
