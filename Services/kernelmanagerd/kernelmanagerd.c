/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * kernelmanagerd tells the kernel that all driver personalities have arrived. Until
 * then the kernel holds back every driver whose personality says IOMatchDefer, so that
 * one that comes later can still win (IOService::startDeferredMatches). Keyboards and
 * mice are such drivers.
 *
 * All personalities of this system are in the boot collection, so the list it brings is
 * empty, and with nothing further to serve it ends (ADR-624).
 */

#include <System/libkern/kext_request_keys.h>
#include <mach/host_priv.h>
#include <mach/mach.h>
#include <mach/mach_error.h>
#include <stdint.h>
#include <stdio.h>

/* The kernel wants the zero at the end too. */
static const char request[] =
    "<dict>"
    "<key>" kKextRequestPredicateKey "</key>"
    "<string>" kKextRequestPredicateLoadFileSetKC "</string>"
    "<key>" kKextRequestArgumentsKey "</key>"
    "<dict><key>" kKextRequestArgumentCodelessPersonalities "</key><array/></dict>"
    "</dict>";

int main(void)
{
    vm_offset_t response = 0, log = 0;
    mach_msg_type_number_t response_size = 0, log_size = 0;
    kern_return_t result = KERN_FAILURE;
    const kern_return_t sent =
        kext_request(mach_host_self(), 0, (vm_offset_t)(uintptr_t)request, sizeof(request),
                     &response, &response_size, &log, &log_size, &result);

    if (sent != KERN_SUCCESS)
        result = sent;
    if (result != KERN_SUCCESS) {
        fprintf(stderr, "kernelmanagerd: the kernel refused the check-in: %s (0x%x)\n",
                mach_error_string(result), (unsigned)result);
        return 1;
    }
    return 0;
}
