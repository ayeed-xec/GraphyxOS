/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef HOST_AVAILABILITY_H
#define HOST_AVAILABILITY_H
#define API_AVAILABLE(...)
#define API_UNAVAILABLE(...)
#define API_DEPRECATED(...)
#define API_DEPRECATED_WITH_REPLACEMENT(...)
#define SPI_AVAILABLE(...)
#define SPI_DEPRECATED(...)
#define SPI_DEPRECATED_WITH_REPLACEMENT(...)
#define __API_AVAILABLE(...)
#define __API_DEPRECATED(...)
#define __OSX_AVAILABLE(...)
#define __OSX_AVAILABLE_STARTING(...)
#define __OSX_AVAILABLE_BUT_DEPRECATED(...)
#define __OSX_AVAILABLE_BUT_DEPRECATED_MSG(...)
#define __OSX_DEPRECATED(...)
#define __IOS_AVAILABLE(...)
#define __TVOS_AVAILABLE(...)
#define __WATCHOS_AVAILABLE(...)
#define __BEGIN_DECLS
#define __END_DECLS
#ifdef __cplusplus
#undef __BEGIN_DECLS
#undef __END_DECLS
#define __BEGIN_DECLS extern "C" {
#define __END_DECLS }
#endif
#define __unused __attribute__((unused))
#define __STRING(x) #x
#endif
#ifndef __IOS_PROHIBITED
#define __IOS_PROHIBITED
#define __TVOS_PROHIBITED
#define __WATCHOS_PROHIBITED
#define __OSX_PROHIBITED
#define __IOS_UNAVAILABLE
#define __OSX_UNAVAILABLE
#define __TVOS_UNAVAILABLE
#define __WATCHOS_UNAVAILABLE
#define __OS_AVAILABILITY(...)
#endif
#define __API_DEPRECATED_WITH_REPLACEMENT(...)
