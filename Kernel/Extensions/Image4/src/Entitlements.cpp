/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
//
// Reads the XML entitlements a signed Mach-O carries: the CSSLOT_ENTITLEMENTS
// blob (CSMAGIC_EMBEDDED_ENTITLEMENTS) hashed in special slot -5 of the code
// directory, as csblob_get_entitlements checks it (ubc_subr.c). Only the blob
// that check accepted is handed here; the XML is then parsed by the bounded
// reader in entitlements_xml.c, which refuses any length, count, nesting or
// syntax it does not expect. Nothing here holds an entitlement store: each
// query parses the process's own signed blob, so a process can only be
// granted what the trust cache accepted with its binary.

#include <libkern/c++/OSBoolean.h>
#include <libkern/c++/OSObject.h>
#include <libkern/c++/OSString.h>
#include <sys/codesign.h>
#include <sys/proc.h>

#include "../include/entitlements_xml.h"

extern "C" kern_return_t grap_entitlement_copy(struct proc *proc, const char *name, void **value);
extern "C" kern_return_t grap_entitlement_boolean(struct proc *proc, const char *name);

extern "C" kern_return_t grap_entitlement_boolean(struct proc *proc, const char *name)
{
    void *blob = NULL;
    size_t blob_length = 0;
    struct grap_entitlement_value found;

    if (proc == NULL || name == NULL) {
        return KERN_DENIED;
    }
    if (cs_entitlements_blob_get(proc, &blob, &blob_length) != 0 || blob == NULL) {
        return KERN_DENIED;
    }
    if (grap_entitlements_lookup(blob, blob_length, name, &found) != GRAP_ENTITLEMENTS_OK) {
        return KERN_DENIED;
    }
    return found.kind == GRAP_ENTITLEMENT_TRUE ? KERN_SUCCESS : KERN_DENIED;
}

/*
 * Returns KERN_SUCCESS and a retained object (kOSBooleanTrue, kOSBooleanFalse
 * or an OSString) for the named entitlement, or KERN_DENIED when the process
 * has no signed entitlements blob, no such key, or a value that is not a
 * boolean or string.
 */
extern "C" kern_return_t grap_entitlement_copy(struct proc *proc, const char *name, void **value)
{
    void *blob = NULL;
    size_t blob_length = 0;
    struct grap_entitlement_value found;
    OSObject *object = NULL;

    if (value != NULL) {
        *value = NULL;
    }
    if (proc == NULL || name == NULL || value == NULL) {
        return KERN_DENIED;
    }
    if (cs_entitlements_blob_get(proc, &blob, &blob_length) != 0 || blob == NULL) {
        return KERN_DENIED;
    }
    if (grap_entitlements_lookup(blob, blob_length, name, &found) != GRAP_ENTITLEMENTS_OK) {
        return KERN_DENIED;
    }
    switch (found.kind) {
    case GRAP_ENTITLEMENT_TRUE:
        object = (OSObject *)kOSBooleanTrue;
        object->retain();
        break;
    case GRAP_ENTITLEMENT_FALSE:
        object = (OSObject *)kOSBooleanFalse;
        object->retain();
        break;
    case GRAP_ENTITLEMENT_STRING: {
        OSPtr<OSString> string = OSString::withCString(found.string, found.length);

        if (!string) {
            return KERN_DENIED;
        }
        string->retain();
        object = static_cast<OSObject *>(string);
        break;
    }
    default:
        return KERN_DENIED;
    }
    if (object == NULL) {
        return KERN_DENIED;
    }
    *value = object;
    return KERN_SUCCESS;
}
