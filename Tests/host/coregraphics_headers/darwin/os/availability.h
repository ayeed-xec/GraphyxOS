/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* The availability macros as attributes that the compiler checks. Only the first platform is used:
 * these headers name no other than macos, and CoreFoundation's name it first. */
#pragma once

#define AVAILABILITY_macos(...) macos, __VA_ARGS__
#define AVAILABILITY_macosx(...) macos, __VA_ARGS__
#define AVAILABILITY_ios(...) ios, __VA_ARGS__
#define AVAILABILITY_SINCE(platform, since)                                                        \
    __attribute__((availability(platform, introduced = since)))
#define AVAILABILITY_UNTIL(text, platform, since, until)                                           \
    __attribute__((availability(platform, introduced = since, deprecated = until, message = text)))
#define AVAILABILITY_APPLY(macro, ...) macro(__VA_ARGS__)

#define API_AVAILABLE(version, ...) AVAILABILITY_APPLY(AVAILABILITY_SINCE, AVAILABILITY_##version)
#define API_DEPRECATED(text, versions, ...)                                                        \
    AVAILABILITY_APPLY(AVAILABILITY_UNTIL, text, AVAILABILITY_##versions)
#define API_UNAVAILABLE(...)
