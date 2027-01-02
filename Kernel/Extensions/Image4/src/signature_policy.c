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
     * Code that only its signer vouches for. A library and a program get the
     * same flags, since one file can be both and the kernel keeps one
     * signature for it.
     */
    if (!facts->local_entitlements) {
        return false;
    }
    result |= SIGNATURE_CS_VALID | SIGNATURE_CS_SIGNED | SIGNATURE_CS_KILL;
    if (facts->enforce_local || (result & SIGNATURE_CS_RUNTIME) != 0) {
        result |= SIGNATURE_CS_ENFORCEMENT | SIGNATURE_CS_HARD;
    }
    if ((result & SIGNATURE_CS_RUNTIME) != 0 && !facts->disable_library_validation) {
        result |= SIGNATURE_CS_REQUIRE_LV;
    }
    if (facts->get_task_allow) {
        result |= SIGNATURE_CS_GET_TASK_ALLOW;
    }
    *flags = result;
    return true;
}

exec_answer_t signature_policy_exec(const struct exec_facts *facts)
{
    if (facts == 0) {
        return EXEC_REFUSED;
    }
    if (!facts->has_signature) {
        if (facts->names_signature) {
            return EXEC_REFUSED;
        }
        return facts->run_unsigned ? EXEC_ALLOWED : EXEC_UNSIGNED;
    }
    if (!facts->own_slice) {
        return EXEC_OTHER;
    }
    if ((facts->blob_flags & SIGNATURE_CS_VALID) == 0 ||
        (facts->process_flags & facts->blob_flags & SIGNATURE_CS_HELD) !=
            (facts->blob_flags & SIGNATURE_CS_HELD) ||
        (facts->trust != SIGNATURE_TRUST_NONE &&
         (facts->process_flags & SIGNATURE_CS_ACCEPTED) != SIGNATURE_CS_ACCEPTED)) {
        return EXEC_NOT_LOADED;
    }
    return EXEC_ALLOWED;
}

const char *signature_policy_exec_message(exec_answer_t answer)
{
    switch (answer) {
    case EXEC_ALLOWED:
        return "allowed";
    case EXEC_UNSIGNED:
        return "it has no code signature";
    case EXEC_OTHER:
        return "the code signature is not the one of this slice";
    case EXEC_NOT_LOADED:
        return "the image was not loaded under its code signature";
    case EXEC_REFUSED:
    default:
        return "no accepted code signature";
    }
}

bool signature_policy_jit(uint32_t process_flags, signature_trust_t trust, bool entitled)
{
    if ((process_flags & SIGNATURE_CS_SIGNED) == 0 || entitled) {
        return true;
    }
    return trust == SIGNATURE_TRUST_NONE && (process_flags & SIGNATURE_CS_RUNTIME) == 0;
}

library_answer_t signature_policy_library(uint32_t process_flags, bool process_platform,
                                          bool has_signature, signature_trust_t trust)
{
    bool validates;

    /* Not a process under this policy: the kernel's own, before the first exec. */
    if ((process_flags & SIGNATURE_CS_SIGNED) == 0) {
        return LIBRARY_ALLOWED;
    }
    validates = process_platform ||
                (process_flags & (SIGNATURE_CS_REQUIRE_LV | SIGNATURE_CS_FORCED_LV)) != 0;
    /* A page without a hash ends a process under enforcement: refuse it here. */
    if (!has_signature) {
        return validates || (process_flags & SIGNATURE_CS_ENFORCEMENT) != 0 ? LIBRARY_UNSIGNED
                                                                            : LIBRARY_ALLOWED;
    }
    if (!validates) {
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

uint64_t signature_policy_exception_party(const uint8_t *program, uint64_t facts)
{
    uint64_t party = 0;

    if (program != NULL) {
        for (int i = 0; i < EXCEPTION_PARTY_PROGRAM_BYTES; i++) {
            party = (party << 8) | program[i];
        }
        party &= ~(uint64_t)EXCEPTION_PARTY_FACTS;
    }
    /* A debugger is part of the system. */
    if ((facts & EXCEPTION_PARTY_LOCAL) != 0) {
        facts &= ~(uint64_t)EXCEPTION_PARTY_DEBUGGER;
    }
    return party | (facts & EXCEPTION_PARTY_FACTS);
}

bool signature_policy_exception(uint64_t thrower, uint64_t receiver)
{
    const uint64_t program = ~(uint64_t)EXCEPTION_PARTY_FACTS;

    if ((thrower & EXCEPTION_PARTY_DEBUGGABLE) != 0 || (receiver & EXCEPTION_PARTY_DEBUGGER) != 0 ||
        (thrower & (EXCEPTION_PARTY_LOCAL | EXCEPTION_PARTY_RUNTIME)) == EXCEPTION_PARTY_LOCAL) {
        return true;
    }
    return (thrower & program) != 0 && (thrower & program) == (receiver & program);
}
