/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "OptionalSecurity.h"

#include <dispatch/dispatch.h>
#include <dlfcn.h>

typedef SecTaskRef (*create_function)(CFAllocatorRef, audit_token_t);
typedef CFTypeRef (*copy_function)(SecTaskRef, CFStringRef, CFErrorRef *);

static create_function create;
static copy_function copy;

/* True if the framework is there with both functions. */
static bool security(void)
{
    static dispatch_once_t once;

    dispatch_once(&once, ^{
      void *framework = dlopen("/System/Library/Frameworks/Security.framework/Versions/A/Security",
                               RTLD_LAZY | RTLD_LOCAL);

      if (framework != NULL) {
          create = (create_function)dlsym(framework, "SecTaskCreateWithAuditToken");
          copy = (copy_function)dlsym(framework, "SecTaskCopyValueForEntitlement");
      }
    });
    return create != NULL && copy != NULL;
}

SecTaskRef SecTaskCreateWithAuditToken(CFAllocatorRef allocator, audit_token_t token)
{
    return security() ? create(allocator, token) : NULL;
}

CFTypeRef SecTaskCopyValueForEntitlement(SecTaskRef task, CFStringRef entitlement,
                                         CFErrorRef *error)
{
    return task != NULL && security() ? copy(task, entitlement, error) : NULL;
}
