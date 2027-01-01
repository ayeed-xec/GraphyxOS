/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
//
// The signature and library decisions (signature_policy.h). No kernel header
// is used here: the host suite compiles this file as it is.

#include "../include/signature_policy.h"

/* What a code directory may add to the flags of an accepted signature. */
#define SIGNATURE_CS_FROM_SIGNER                                                                   \
    (SIGNATURE_CS_ADHOC | SIGNATURE_CS_RESTRICT | SIGNATURE_CS_REQUIRE_LV | SIGNATURE_CS_RUNTIME | \
     SIGNATURE_CS_LINKER_SIGNED | SIGNATURE_CS_CHECK_EXPIRATION)

bool signature_policy_flags(const struct signature_facts *facts, uint32_t *flags)
{
    uint32_t result;

    if (facts == 0 || flags == 0) {
        return false;
    }
    result = facts->signed_flags & SIGNATURE_CS_FROM_SIGNER;
    switch (facts->trust) {
    case SIGNATURE_TRUST_PLATFORM:
        /* System code loads system code only, and is not signed for debugging. */
        *flags =
            result | SIGNATURE_CS_ACCEPTED | SIGNATURE_CS_REQUIRE_LV | SIGNATURE_CS_PLATFORM_BINARY;
        return true;
    case SIGNATURE_TRUST_USER:
        result |= SIGNATURE_CS_ACCEPTED;
        if (((result & SIGNATURE_CS_RUNTIME) != 0 || facts->entitlements) &&
            !facts->disable_library_validation) {
            result |= SIGNATURE_CS_REQUIRE_LV;
        }
        if (facts->get_task_allow) {
            result |= SIGNATURE_CS_GET_TASK_ALLOW;
        }
        *flags = result;
        return true;
    case SIGNATURE_TRUST_NONE:
    default:
        break;
    }
    /*
     * An ad hoc signature in no trust cache is attached to a library so that
     * its pages are checked like any other. It gets none of the accepted
     * flags, and exec asks the trust caches again, so it is never the
     * signature of a process.
     */
    if (facts->for_library && (facts->signed_flags & SIGNATURE_CS_ADHOC) != 0) {
        *flags = SIGNATURE_CS_VALID | SIGNATURE_CS_SIGNED | SIGNATURE_CS_ADHOC;
        return true;
    }
    return false;
}

library_answer_t signature_policy_library(uint32_t process_flags, bool process_platform,
                                          bool has_signature, signature_trust_t trust)
{
    /* Not a process under this policy: the kernel's own, before the first exec. */
    if ((process_flags & SIGNATURE_CS_SIGNED) == 0) {
        return LIBRARY_ALLOWED;
    }
    /* A page without a hash ends a process under enforcement: refuse it here. */
    if (!has_signature) {
        return LIBRARY_UNSIGNED;
    }
    if ((process_flags & (SIGNATURE_CS_REQUIRE_LV | SIGNATURE_CS_FORCED_LV)) == 0 &&
        !process_platform) {
        return LIBRARY_ALLOWED;
    }
    if (trust == SIGNATURE_TRUST_NONE) {
        return LIBRARY_UNTRUSTED;
    }
    if (process_platform && trust != SIGNATURE_TRUST_PLATFORM) {
        return LIBRARY_NOT_PLATFORM;
    }
    return LIBRARY_ALLOWED;
}

const char *signature_policy_library_message(library_answer_t answer)
{
    switch (answer) {
    case LIBRARY_ALLOWED:
        return "allowed";
    case LIBRARY_UNSIGNED:
        return "the file has no code signature";
    case LIBRARY_UNTRUSTED:
        return "library load disallowed by system policy: not in a trust cache";
    case LIBRARY_NOT_PLATFORM:
    default:
        return "library load disallowed by system policy: not a platform binary";
    }
}

uint64_t signature_policy_exception_party(const uint8_t *cdhash, bool debuggable, bool debugger)
{
    uint64_t party = 0;

    if (cdhash != NULL) {
        for (int i = 0; i < EXCEPTION_PARTY_CDHASH_BYTES; i++) {
            party = (party << 8) | cdhash[i];
        }
        party &= ~(uint64_t)EXCEPTION_PARTY_FACTS;
    }
    if (debuggable) {
        party |= EXCEPTION_PARTY_DEBUGGABLE;
    }
    if (debugger) {
        party |= EXCEPTION_PARTY_DEBUGGER;
    }
    return party;
}

bool signature_policy_exception(uint64_t thrower, uint64_t receiver)
{
    const uint64_t program = ~(uint64_t)EXCEPTION_PARTY_FACTS;

    if ((thrower & EXCEPTION_PARTY_DEBUGGABLE) != 0 || (receiver & EXCEPTION_PARTY_DEBUGGER) != 0) {
        return true;
    }
    return (thrower & program) != 0 && (thrower & program) == (receiver & program);
}
