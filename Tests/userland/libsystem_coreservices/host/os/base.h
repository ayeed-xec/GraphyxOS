/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/* What <sysdir.h> needs of <os/base.h> on the build host. */
#pragma once
#define OS_ENUM(name, type, ...)                                                                   \
    typedef type name##_t;                                                                         \
    enum { __VA_ARGS__ }
