/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
#include <base/value.h>
#if __has_include(<other.h>)
#error "a component that fruit does not depend on is in its SDK"
#endif
int FRUIT(void);
int FRUIT(void)
{
    return BASE_VALUE;
}
