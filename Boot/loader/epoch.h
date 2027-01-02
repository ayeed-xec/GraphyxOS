// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
//
// Anti-replay (Docs/design/BOOT-TRUST.md section 6): a manifest is accepted
// when its epoch is not below the floor built into the loader and not below
// the epoch stored on the machine. This unit is the rule alone; reading and
// writing the firmware variable is the loader's.
#ifndef EPOCH_H
#define EPOCH_H

#include <stdint.h>

#define EPOCH_PRODUCTION_KEY 1u

// What the machine's store answered.
enum epoch_store {
    EPOCH_STORE_ABSENT = 0,     // no variable: nothing was ever stored
    EPOCH_STORE_VALUE = 1,      // a well-formed stored epoch
    EPOCH_STORE_UNREADABLE = 2, // an error, or a variable of another shape
};

enum epoch_verdict {
    EPOCH_ACCEPT = 0,           // boot; the store stays as it is
    EPOCH_ACCEPT_AND_STORE = 1, // boot only after the store holds this epoch
    EPOCH_OLD = 2,              // below the floor: refuse
    EPOCH_NO_STORE = 3,         // the production chain cannot read its store: refuse
};

// The floor the manifest was measured against is written to *floor for every
// verdict but EPOCH_NO_STORE. Only the production key raises the store, so an
// image signed by any other key can never lock a machine against a production
// one; for those keys a store that cannot be read is left out, and the
// loader's own floor still holds.
enum epoch_verdict epoch_decide(uint32_t key_id, uint64_t epoch, uint64_t loader_floor,
                                enum epoch_store state, uint64_t stored, uint64_t *floor);

#endif
