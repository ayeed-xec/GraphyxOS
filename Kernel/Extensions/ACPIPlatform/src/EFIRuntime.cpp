/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include <IOKit/IOLib.h>
#include <mach/kern_return.h>

#include "EFINVRAM.h"

/*
 * The firmware's runtime services as the kernel has them on x86_64. The loader
 * told the firmware where its runtime regions would be mapped
 * (SetVirtualAddressMap, Boot/loader/runtime.c), xnu's efi_init mapped them
 * there and checked the tables, and gPEEFIRuntimeServices is the table's
 * address in the kernel's map, or null. A service is called with the Microsoft
 * x64 convention of UEFI 2.10, 2.3.4: four arguments in rcx, rdx, r8 and r9, 32
 * bytes of home space on the stack and the fifth argument above it; xnu's
 * pal_efi_call_in_64bit_mode sets that up from the registers and the stack
 * contents it is given.
 */
extern "C" {
struct pal_efi_registers {
    uint64_t rcx;
    uint64_t rdx;
    uint64_t r8;
    uint64_t r9;
    uint64_t rax;
};
kern_return_t pal_efi_call_in_64bit_mode(uint64_t func, struct pal_efi_registers *efi_reg,
                                         void *stack_contents, size_t stack_contents_size,
                                         uint64_t *efi_status);
extern void *gPEEFIRuntimeServices;
}

static uint64_t gGetVariable;
static uint64_t gGetNextVariableName;
static uint64_t gSetVariable;
static uint64_t gQueryVariableInfo;

static uint64_t call(uint64_t entry, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4,
                     uint64_t a5)
{
    struct pal_efi_registers registers = {a1, a2, a3, a4, 0};
    /* Home space for the four register arguments, the fifth, and padding to 16 bytes. */
    uint64_t stack[6] = {0, 0, 0, 0, a5, 0};
    uint64_t status = EFI_VAR_DEVICE_ERROR;

    if (pal_efi_call_in_64bit_mode(entry, &registers, stack, sizeof(stack), &status) !=
        KERN_SUCCESS)
        return EFI_VAR_UNSUPPORTED;
    return status;
}

static uint64_t getVariable(void *context, const uint16_t *name, const struct efi_guid *guid,
                            uint32_t *attributes, uint64_t *size, void *data)
{
    (void)context;
    return call(gGetVariable, (uint64_t)(uintptr_t)name, (uint64_t)(uintptr_t)guid,
                (uint64_t)(uintptr_t)attributes, (uint64_t)(uintptr_t)size,
                (uint64_t)(uintptr_t)data);
}

static uint64_t getNextVariableName(void *context, uint64_t *name_size, uint16_t *name,
                                    struct efi_guid *guid)
{
    (void)context;
    return call(gGetNextVariableName, (uint64_t)(uintptr_t)name_size, (uint64_t)(uintptr_t)name,
                (uint64_t)(uintptr_t)guid, 0, 0);
}

static uint64_t setVariable(void *context, const uint16_t *name, const struct efi_guid *guid,
                            uint32_t attributes, uint64_t size, const void *data)
{
    (void)context;
    return call(gSetVariable, (uint64_t)(uintptr_t)name, (uint64_t)(uintptr_t)guid, attributes,
                size, (uint64_t)(uintptr_t)data);
}

static uint64_t queryVariableInfo(void *context, uint32_t attributes, uint64_t *store,
                                  uint64_t *remaining, uint64_t *largest)
{
    (void)context;
    return call(gQueryVariableInfo, attributes, (uint64_t)(uintptr_t)store,
                (uint64_t)(uintptr_t)remaining, (uint64_t)(uintptr_t)largest, 0);
}

bool EFIRuntimeVariableServices(struct efi_variable_services *services)
{
    if (!gPEEFIRuntimeServices)
        return false;
    if (efi_runtime_variable_entries(gPEEFIRuntimeServices, &gGetVariable, &gGetNextVariableName,
                                     &gSetVariable, &gQueryVariableInfo) != 0) {
        IOLog("EFINVRAM: the runtime services table does not read\n");
        return false;
    }
    services->context = NULL;
    services->get = getVariable;
    services->next = getNextVariableName;
    services->set = setVariable;
    services->query = gQueryVariableInfo != 0 ? queryVariableInfo : NULL;
    return true;
}
