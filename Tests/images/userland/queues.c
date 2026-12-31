/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* libdispatch, on the work queue threads the kernel makes for it. */

#include <dispatch/dispatch.h>
#include <machine/cpu_capabilities.h>
#include <stdatomic.h>
#include <sys/sysctl.h>

#include "check.h"

#define BLOCKS 1000

int main(void)
{
    const dispatch_queue_t serial = dispatch_queue_create("serial", DISPATCH_QUEUE_SERIAL);
    const dispatch_queue_t global = dispatch_get_global_queue(QOS_CLASS_DEFAULT, 0);
    const dispatch_group_t group = dispatch_group_create();
    const dispatch_semaphore_t fired = dispatch_semaphore_create(0);
    const dispatch_time_t limit = dispatch_time(DISPATCH_TIME_NOW, 30 * NSEC_PER_SEC);
    dispatch_source_t timer;
    static atomic_int done;
    __block int last = -1;
    __block int disorder = 0;
    __block int ticks = 0;
    int processors = 0;
    size_t size = sizeof(processors);

    /* libdispatch has a heap for each processor that the kernel's page of constants counts, and
       finds its own by the number of the processor it runs on. */
    CHECK(sysctlbyname("hw.logicalcpu_max", &processors, &size, NULL, 0) == 0);
    CHECK(*(volatile const uint8_t *)_COMM_PAGE_LOGICAL_CPUS == processors);
    CHECK(*(volatile const uint8_t *)_COMM_PAGE_NCPUS == processors);

    for (int i = 0; i < BLOCKS; i++) {
        dispatch_async(serial, ^{
          disorder += last != i - 1;
          last = i;
        });
        dispatch_group_async(group, global, ^{
          atomic_fetch_add(&done, 1);
        });
    }
    CHECK(dispatch_group_wait(group, limit) == 0);
    CHECK(done == BLOCKS);
    dispatch_sync(serial, ^{
      CHECK(last == BLOCKS - 1);
    });
    CHECK(disorder == 0);

    dispatch_apply(BLOCKS, global, ^(size_t i) {
      (void)i;
      atomic_fetch_add(&done, 1);
    });
    CHECK(done == 2 * BLOCKS);

    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 10 * NSEC_PER_MSEC), global, ^{
      dispatch_semaphore_signal(fired);
    });
    CHECK(dispatch_semaphore_wait(fired, limit) == 0);

    timer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, serial);
    dispatch_source_set_timer(timer, dispatch_time(DISPATCH_TIME_NOW, 0), 5 * NSEC_PER_MSEC, 0);
    dispatch_source_set_event_handler(timer, ^{
      if (++ticks == 3) {
          dispatch_source_cancel(timer);
          dispatch_semaphore_signal(fired);
      }
    });
    dispatch_resume(timer);
    CHECK(dispatch_semaphore_wait(fired, limit) == 0);
    return finish("queues");
}
