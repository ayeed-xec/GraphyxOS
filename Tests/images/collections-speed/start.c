/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* A small program that uses CoreFoundation alone. cf.c starts it to measure what a start costs. */

#include <CoreFoundation/CoreFoundation.h>
#include <mach-o/dyld.h>
#include <mach/mach.h>
#include <stdio.h>

int main(int count, char **arguments)
{
    CFStringRef const string =
        CFStringCreateWithCString(NULL, "a string of a small program", kCFStringEncodingASCII);
    task_vm_info_data_t memory;
    mach_msg_type_number_t size = TASK_VM_INFO_COUNT;

    (void)arguments;
    if (string == NULL)
        return 1;
    CFRelease(string);
    if (count < 2)
        return 0;
    if (task_info(mach_task_self(), TASK_VM_INFO, (task_info_t)&memory, &size) != KERN_SUCCESS)
        return 1;
    printf("speed: cf launch images: %u\n", _dyld_image_count());
    printf("speed: cf launch bytes: %llu\n", memory.phys_footprint);
    printf("speed: cf launch resident bytes: %llu\n", memory.resident_size);
    return 0;
}
