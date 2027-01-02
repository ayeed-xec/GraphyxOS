/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
#include <base/value.h>
#if __has_include(<other.h>)
#error "a component that fruit does not depend on is in its SDK"
#endif
int seed(void);
int absent(void);
int FRUIT(void);
int FRUIT(void)
{
#ifdef ABSENT
    return absent();
#endif
    return BASE_VALUE + seed();
}
