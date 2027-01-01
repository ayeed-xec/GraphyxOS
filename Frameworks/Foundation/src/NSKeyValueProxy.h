/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef FOUNDATION_NSKEYVALUEPROXY_H
#define FOUNDATION_NSKEYVALUEPROXY_H

#include <Foundation/NSKeyValueCoding.h>
#include <objc/runtime.h>

/* Accessor-name helpers of NSKeyValueCoding.m, shared with the proxies. */
#pragma GCC visibility push(hidden)

char *kv_c_name(const char *prefix, const char *key, BOOL capitalize, const char *suffix);
SEL kv_c_selector(const char *prefix, const char *key, BOOL capitalize, const char *suffix);
Method kv_getter_method(id object, const char *key, SEL *outSelector);
Method kv_setter_method(id object, const char *key, SEL *outSelector);
Ivar kv_instance_variable(id object, const char *key);

/* The proxies that valueForKey: and the mutable...ValueForKey: methods return. Each is cached on
   the object it serves, and the cache retains it. */
id kv_collection_get_proxy(id object, NSString *key);
id kv_mutable_array_proxy(id object, NSString *key);
id kv_mutable_set_proxy(id object, NSString *key);
id kv_mutable_ordered_set_proxy(id object, NSString *key);

#pragma GCC visibility pop

#endif
