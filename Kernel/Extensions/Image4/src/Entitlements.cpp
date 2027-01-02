/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
//
// Reads the XML entitlements a signed Mach-O carries: the CSSLOT_ENTITLEMENTS
// blob of the signature a process runs under. A process is answered only
// while its signature is valid (CS_VALID and CS_SIGNED): the blob is the one
// exec attached to it (csproc_get_blob), it must be the blob of the
// executable vnode at the process's offset, and the validity is read again
// after the parse, so an answer is never given for code that is no longer
// what was signed (ADR-793). The blob is untrusted input and the XML reader
// (entitlements_xml.h) refuses it on any limit or syntax error; every error
// denies the query. The blob is only used while an iocount is held on the
// vnode that owns it.

#include <libkern/c++/OSBoolean.h>
#include <libkern/c++/OSObject.h>
#include <libkern/c++/OSPtr.h>
#include <libkern/c++/OSString.h>
#include <sys/codesign.h>
#include <sys/proc.h>
#include <sys/proc_private.h>
#include <sys/vnode.h>

#include "../include/entitlements_gate.h"
#include "../include/entitlements_xml.h"

extern "C" kern_return_t image4_entitlement_copy(struct proc *proc, const char *name, void **value);
extern "C" kern_return_t image4_entitlement_boolean(struct proc *proc, const char *name);
extern "C" kern_return_t image4_entitlement_string(struct proc *proc, const char *name,
                                                   const char *value);
extern "C" bool image4_blob_entitlement_boolean(struct cs_blob *signature, const char *name);
extern "C" bool image4_blob_has_entitlements(struct cs_blob *signature);
extern "C" entitlements_gate_t image4_blob_gate(struct cs_blob *signature);

/* Whether the process still runs what its signature covers. */
static bool entitlement_process_valid(struct proc *proc)
{
    uint64_t flags = 0;

    if (proc_csflags(proc, &flags) != 0) {
        return false;
    }
    return (flags & (CS_VALID | CS_SIGNED)) == (CS_VALID | CS_SIGNED);
}

/* The executable and where its program starts in it, with an iocount that the
 * caller drops with vnode_put(). An exec in between could pair one program's
 * vnode with another's offset, so the vnode has to be the same after it. */
static vnode_t entitlement_vnode_get(struct proc *proc, off_t *offset)
{
    vnode_t vnode = proc_getexecutablevnode(proc);
    vnode_t again;

    if (vnode == NULL) {
        return NULL;
    }
    *offset = proc_getexecutableoffset(proc);
    again = proc_getexecutablevnode(proc);
    if (again != NULL) {
        vnode_put(again);
    }
    if (again != vnode) {
        vnode_put(vnode);
        return NULL;
    }
    return vnode;
}

/* On KERN_SUCCESS the caller holds *vnode and must call vnode_put() once it is
 * done with the blob, which lives in the vnode's code-signing data. */
static kern_return_t entitlement_blob_get(struct proc *proc, const void **blob, size_t *length,
                                          vnode_t *vnode)
{
    off_t offset = 0;
    vnode_t vp;
    struct cs_blob *signature;
    void *start = NULL;
    size_t count = 0;

    if (!entitlement_process_valid(proc)) {
        return KERN_DENIED;
    }
    vp = entitlement_vnode_get(proc, &offset);
    if (vp == NULL) {
        return KERN_DENIED;
    }
    /* The blob exec attached to the process, which must still be the one the
     * executable vnode has at the process's offset. */
    signature = csproc_get_blob(proc);
    if (signature == NULL || signature != csvnode_get_blob(vp, offset) ||
        csblob_get_entitlements(signature, &start, &count) != 0 || start == NULL) {
        vnode_put(vp);
        return KERN_DENIED;
    }
    *blob = start;
    *length = count;
    *vnode = vp;
    return KERN_SUCCESS;
}

extern "C" kern_return_t image4_entitlement_boolean(struct proc *proc, const char *name)
{
    vnode_t vp = NULL;
    const void *blob = NULL;
    size_t blob_length = 0;
    struct entitlement_value found;
    kern_return_t result = KERN_DENIED;

    if (proc == NULL || name == NULL) {
        return KERN_DENIED;
    }
    if (entitlement_blob_get(proc, &blob, &blob_length, &vp) != KERN_SUCCESS) {
        return KERN_DENIED;
    }
    if (entitlements_lookup(blob, blob_length, name, &found) == ENTITLEMENTS_OK &&
        found.kind == ENTITLEMENT_KIND_TRUE && entitlement_process_valid(proc)) {
        result = KERN_SUCCESS;
    }
    vnode_put(vp);
    return result;
}

extern "C" kern_return_t image4_entitlement_string(struct proc *proc, const char *name,
                                                   const char *value)
{
    vnode_t vp = NULL;
    const void *blob = NULL;
    size_t blob_length = 0;
    kern_return_t result = KERN_DENIED;

    if (proc == NULL || name == NULL || value == NULL) {
        return KERN_DENIED;
    }
    if (entitlement_blob_get(proc, &blob, &blob_length, &vp) != KERN_SUCCESS) {
        return KERN_DENIED;
    }
    if (entitlements_string_equals(blob, blob_length, name, value) == ENTITLEMENTS_OK &&
        entitlement_process_valid(proc)) {
        result = KERN_SUCCESS;
    }
    vnode_put(vp);
    return result;
}

/*
 * Returns KERN_SUCCESS and a retained object (kOSBooleanTrue, kOSBooleanFalse
 * or an OSString) for the named entitlement, or KERN_DENIED when the process
 * has no signed entitlements blob, no such key, or a value that is not a
 * boolean or string.
 */
extern "C" kern_return_t image4_entitlement_copy(struct proc *proc, const char *name, void **value)
{
    vnode_t vp = NULL;
    const void *blob = NULL;
    size_t blob_length = 0;
    struct entitlement_value found;
    OSObject *object = NULL;

    if (value != NULL) {
        *value = NULL;
    }
    if (proc == NULL || name == NULL || value == NULL) {
        return KERN_DENIED;
    }
    if (entitlement_blob_get(proc, &blob, &blob_length, &vp) != KERN_SUCCESS) {
        return KERN_DENIED;
    }
    if (entitlements_lookup(blob, blob_length, name, &found) != ENTITLEMENTS_OK) {
        vnode_put(vp);
        return KERN_DENIED;
    }
    switch (found.kind) {
    case ENTITLEMENT_KIND_TRUE:
        object = (OSObject *)kOSBooleanTrue;
        object->retain();
        break;
    case ENTITLEMENT_KIND_FALSE:
        object = (OSObject *)kOSBooleanFalse;
        object->retain();
        break;
    case ENTITLEMENT_KIND_STRING: {
        /* withCString returns the new string with reference count 1; that
         * reference is the caller's, so it is not retained again. */
        OSPtr<OSString> string = OSString::withCString(found.text, found.length);

        if (!string) {
            vnode_put(vp);
            return KERN_DENIED;
        }
        object = static_cast<OSObject *>(string);
        break;
    }
    default:
        vnode_put(vp);
        return KERN_DENIED;
    }
    vnode_put(vp);
    if (object == NULL) {
        return KERN_DENIED;
    }
    if (!entitlement_process_valid(proc)) {
        object->release();
        return KERN_DENIED;
    }
    *value = object;
    return KERN_SUCCESS;
}

/*
 * The same reader for a signature that is not yet, or not, a process's: the
 * policy asks it about the blob it is deciding on (Image4Policy.c). The
 * caller keeps the blob alive.
 */
extern "C" bool image4_blob_has_entitlements(struct cs_blob *signature)
{
    void *start = NULL;
    size_t count = 0;

    return signature != NULL && csblob_get_entitlements(signature, &start, &count) == 0 &&
           start != NULL && count != 0;
}

extern "C" bool image4_blob_entitlement_boolean(struct cs_blob *signature, const char *name)
{
    void *start = NULL;
    size_t count = 0;
    struct entitlement_value found;

    if (signature == NULL || name == NULL ||
        csblob_get_entitlements(signature, &start, &count) != 0 || start == NULL) {
        return false;
    }
    return entitlements_lookup(start, count, name, &found) == ENTITLEMENTS_OK &&
           found.kind == ENTITLEMENT_KIND_TRUE;
}

/*
 * Whether code that no trust cache names may carry these entitlements
 * (ADR-800). Both calls check the blob against its hash in the code
 * directory; they are what csops and the queries above read from later.
 */
extern "C" entitlements_gate_t image4_blob_gate(struct cs_blob *signature)
{
    void *xml = NULL;
    size_t xml_length = 0;
    const CS_GenericBlob *der = NULL;
    size_t der_length = 0;

    if (signature == NULL || csblob_get_entitlements(signature, &xml, &xml_length) != 0 ||
        csblob_get_der_entitlements(signature, &der, &der_length) != 0) {
        return ENTITLEMENTS_GATE_MALFORMED;
    }
    return entitlements_gate(xml, xml_length, der, der_length);
}
