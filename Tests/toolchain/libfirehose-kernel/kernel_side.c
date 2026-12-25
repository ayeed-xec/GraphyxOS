// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

/*
 * Stand-ins for what the kernel supplies to libfirehose_kernel: the hooks of
 * libkern/os/log.c and bsd/kern/subr_log.c, and the few kernel routines the
 * library calls. Only the names matter here: the test links, it does not
 * run. A name the library needs and this file lacks fails the link, which is
 * how a change of the contract shows.
 */

unsigned char __firehose_buffer_kernel_chunk_count;
unsigned char __firehose_num_kernel_io_pages;

void *__firehose_allocate(void)
{
    return 0;
}
void __firehose_critical_region_enter(void) {}
void __firehose_critical_region_leave(void) {}
void __firehose_buffer_push_to_logd(void) {}
void *current_thread(void)
{
    return 0;
}
unsigned long long mach_continuous_time(void)
{
    return 0;
}
unsigned long long thread_tid(void)
{
    return 0;
}
void panic(void)
{
    for (;;) {
    }
}
void bzero(void) {}
void __bzero(void) {}
extern void consumer_start(void);
void start(void)
{
    consumer_start();
}
