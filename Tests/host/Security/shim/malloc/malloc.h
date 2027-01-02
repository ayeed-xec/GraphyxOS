/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
#pragma once

#include <malloc.h>

#define malloc_size(block) malloc_usable_size((void *)(uintptr_t)(block))
