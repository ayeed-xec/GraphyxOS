// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
#include "keys.h"

/*
 * The keys this loader accepts boot manifests from (ADR-812). The build gives
 * each one as a header: boot_production_key.h for key id 1, and
 * boot_build_key.h, written by `mkmanifest keygen` for this one build, for
 * key id 2. The tree holds no key. A loader built with neither accepts no
 * manifest and so starts no kernel.
 */
#if defined(BOOT_HAVE_PRODUCTION_KEY)
#include "boot_production_key.h"
static const uint8_t production_key[MANIFEST_PUBLIC_KEY_BYTES] = BOOT_PRODUCTION_PUBLIC_KEY;
#endif
#if defined(BOOT_HAVE_BUILD_KEY)
#include "boot_build_key.h"
static const uint8_t build_key[MANIFEST_PUBLIC_KEY_BYTES] = BOOT_BUILD_PUBLIC_KEY;
#endif

const struct manifest_key boot_keys[BOOT_KEY_SLOTS] = {
#if defined(BOOT_HAVE_PRODUCTION_KEY)
    {1, production_key},
#else
    {1, 0},
#endif
#if defined(BOOT_HAVE_BUILD_KEY)
    {2, build_key},
#else
    {2, 0},
#endif
};

int boot_key_is_test(uint32_t key_id)
{
#if defined(BOOT_PRODUCTION_KEY_IS_REAL)
    return key_id != 1;
#else
    (void)key_id;
    return 1;
#endif
}
