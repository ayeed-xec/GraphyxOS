/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * What powerd asks Security.framework: whether a client is signed with an
 * entitlement. The framework is opened when that is first asked. Without it no
 * client has any, so what needs one is refused (ADR-1288).
 */

#ifndef OPTIONAL_SECURITY_H
#define OPTIONAL_SECURITY_H

#include <CoreFoundation/CoreFoundation.h>
#include <mach/message.h>

typedef struct CF_BRIDGED_TYPE(id) __SecTask *SecTaskRef;

SecTaskRef SecTaskCreateWithAuditToken(CFAllocatorRef allocator, audit_token_t token);
CFTypeRef SecTaskCopyValueForEntitlement(SecTaskRef task, CFStringRef entitlement,
                                         CFErrorRef *error);

#endif
