/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
//
// Reads the XML entitlements a signed Mach-O carries: the CSSLOT_ENTITLEMENTS
// blob, reached through the executable vnode's code-signing data. The blob is
// untrusted input and the XML reader (entitlements_xml.h) refuses it on any
// limit or syntax error; every error denies the query. The blob is only used
// while an iocount is held on the vnode that owns it.

#include <libkern/c++/OSBoolean.h>
#include <libkern/c++/OSObject.h>
#include <libkern/c++/OSPtr.h>
#include <libkern/c++/OSString.h>
#include <sys/codesign.h>
#include <sys/proc.h>
#include <sys/vnode.h>

#include "../include/entitlements_xml.h"

extern "C" void proc_lock(struct proc *);
extern "C" void proc_unlock(struct proc *);
extern "C" int cs_entitlements_blob_get_vnode(vnode_t vnode, off_t offset, void **out_start,
                                              size_t *out_length);

extern "C" kern_return_t image4_entitlement_copy(struct proc *proc, const char *name, void **value);
extern "C" kern_return_t image4_entitlement_boolean(struct proc *proc, const char *name);
extern "C" kern_return_t image4_entitlement_string(struct proc *proc, const char *name,
                                                   const char *value);

/* Takes an iocount on the executable vnode; the caller drops it with vnode_put().
 * Reading p_textvp and taking the iocount under proc_lock keeps an exec on another
 * thread from releasing the vnode (and the blob it owns) while it is parsed. */
static vnode_t entitlement_vnode_get(struct proc *proc, off_t *offset)
{
    vnode_t vnode;

    proc_lock(proc);
    vnode = proc->p_textvp;
    *offset = proc->p_textoff;
    if (vnode != NULL && vnode_get(vnode) != 0) {
        vnode = NULL;
    }
    proc_unlock(proc);
    return vnode;
}

/* On KERN_SUCCESS the caller holds *vnode and must call vnode_put() once it is
 * done with the blob, which lives in the vnode's code-signing data. */
static kern_return_t entitlement_blob_get(struct proc *proc, const void **blob, size_t *length,
                                          vnode_t *vnode)
{
    off_t offset = 0;
    vnode_t vp;
    void *start = NULL;
    size_t count = 0;

    vp = entitlement_vnode_get(proc, &offset);
    if (vp == NULL) {
        return KERN_DENIED;
    }
    if (cs_entitlements_blob_get_vnode(vp, offset, &start, &count) != 0 || start == NULL) {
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
        found.kind == ENTITLEMENT_KIND_TRUE) {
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
    if (entitlements_string_equals(blob, blob_length, name, value) == ENTITLEMENTS_OK) {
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
    *value = object;
    return KERN_SUCCESS;
}
