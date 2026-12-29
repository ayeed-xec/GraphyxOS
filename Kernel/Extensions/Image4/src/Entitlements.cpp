/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
//
// Reads the XML entitlements a signed Mach-O carries: the CSSLOT_ENTITLEMENTS
// blob (CSMAGIC_EMBEDDED_ENTITLEMENTS) hashed in special slot -5 of the code
// directory, as csblob_get_entitlements checks it. Nothing here holds an
// entitlement store: each query parses the process's own signed blob, so a
// process can only be granted what the trust cache accepted with its binary.

#include <libkern/c++/OSBoolean.h>
#include <libkern/c++/OSDictionary.h>
#include <libkern/c++/OSObject.h>
#include <libkern/c++/OSString.h>
#include <libkern/c++/OSUnserialize.h>
#include <kern/cs_blobs.h>
#include <sys/codesign.h>
#include <sys/proc.h>

extern "C" kern_return_t grap_entitlement_copy(struct proc *proc, const char *name, void **value);
extern "C" kern_return_t grap_entitlement_boolean(struct proc *proc, const char *name);

extern "C" kern_return_t grap_entitlement_boolean(struct proc *proc, const char *name)
{
    void *value = NULL;
    kern_return_t kr = grap_entitlement_copy(proc, name, &value);

    if (kr != KERN_SUCCESS) {
        return KERN_DENIED;
    }
    kr = (const OSObject *)value == (const OSObject *)kOSBooleanTrue ? KERN_SUCCESS : KERN_DENIED;
    ((OSObject *)value)->release();
    return kr;
}

/*
 * Returns KERN_SUCCESS and a retained object for the named entitlement, or
 * KERN_DENIED when the process has no signed entitlements blob or no such key.
 */
extern "C" kern_return_t grap_entitlement_copy(struct proc *proc, const char *name, void **value)
{
    void *start = NULL;
    size_t length = 0;

    if (value != NULL) {
        *value = NULL;
    }
    if (proc == NULL || name == NULL || value == NULL) {
        return KERN_DENIED;
    }
    if (cs_entitlements_blob_get(proc, &start, &length) != 0 || start == NULL ||
        length < sizeof(CS_GenericBlob)) {
        return KERN_DENIED;
    }
    const CS_GenericBlob *blob = (const CS_GenericBlob *)start;
    if (blob->magic != htonl(CSMAGIC_EMBEDDED_ENTITLEMENTS) ||
        ntohl(blob->length) < sizeof(CS_GenericBlob) || ntohl(blob->length) > length) {
        return KERN_DENIED;
    }
    size_t xml_size = ntohl(blob->length) - sizeof(CS_GenericBlob);
    const char *xml = (const char *)blob + sizeof(CS_GenericBlob);
    OSObject *parsed = OSUnserializeXML(xml, xml_size);
    OSDictionary *dict = OSDynamicCast(OSDictionary, parsed);
    if (dict == NULL) {
        if (parsed != NULL) {
            parsed->release();
        }
        return KERN_DENIED;
    }
    OSObject *found = dict->getObject(name);
    if (found != NULL) {
        found->retain();
        *value = found;
    }
    dict->release();
    return found != NULL ? KERN_SUCCESS : KERN_DENIED;
}
