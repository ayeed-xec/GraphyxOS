/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * A library that says it was loaded: the image has it with a platform
 * signature, a trusted one, an ad hoc one that no trust cache lists, and
 * none at all (Tests/images/codesign/image.toml).
 */

#include <stdlib.h>

__attribute__((constructor)) static void loaded(void)
{
    setenv("CS_INJECTED", "1", 1);
}
