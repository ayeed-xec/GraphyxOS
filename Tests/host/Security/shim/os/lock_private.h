/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
#pragma once

typedef int os_unfair_lock;
#define OS_UNFAIR_LOCK_INIT 0
#define OS_UNFAIR_LOCK_DATA_SYNCHRONIZATION 0
#define os_unfair_lock_lock_with_options(l, o) ((void)(l))
#define os_unfair_lock_lock(l) ((void)(l))
#define os_unfair_lock_unlock(l) ((void)(l))
