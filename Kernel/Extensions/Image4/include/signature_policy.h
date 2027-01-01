/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
//
// The decisions of the code signing policy that do not need the kernel to be
// made: which flags a signature runs with, and whether a file may be code in
// a process (Docs/design/CODESIGN-ENFORCEMENT.md sections 2 and 3). They are
// pure functions so that the host suite covers every row (Tests/host/image4);
// Image4Policy.c gathers the facts and applies the answer.

#ifndef SIGNATURE_POLICY_H
#define SIGNATURE_POLICY_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* What the trust caches say about a cdhash. */
typedef enum {
    SIGNATURE_TRUST_NONE = 0, /* in no trust cache */
    SIGNATURE_TRUST_USER,     /* accepted, not part of the system */
    SIGNATURE_TRUST_PLATFORM, /* accepted, a platform binary */
} signature_trust_t;

/* The code signing flags the policy reads or gives (osfmk/kern/cs_blobs.h);
 * the host suite checks each against that header. */
#define SIGNATURE_CS_VALID 0x00000001u
#define SIGNATURE_CS_ADHOC 0x00000002u
#define SIGNATURE_CS_GET_TASK_ALLOW 0x00000004u
#define SIGNATURE_CS_FORCED_LV 0x00000010u
#define SIGNATURE_CS_HARD 0x00000100u
#define SIGNATURE_CS_KILL 0x00000200u
#define SIGNATURE_CS_CHECK_EXPIRATION 0x00000400u
#define SIGNATURE_CS_RESTRICT 0x00000800u
#define SIGNATURE_CS_ENFORCEMENT 0x00001000u
#define SIGNATURE_CS_REQUIRE_LV 0x00002000u
#define SIGNATURE_CS_RUNTIME 0x00010000u
#define SIGNATURE_CS_LINKER_SIGNED 0x00020000u
#define SIGNATURE_CS_PLATFORM_BINARY 0x04000000u
#define SIGNATURE_CS_SIGNED 0x20000000u

/* What every accepted signature runs with, whatever its code directory says. */
#define SIGNATURE_CS_ACCEPTED                                                                      \
    (SIGNATURE_CS_VALID | SIGNATURE_CS_SIGNED | SIGNATURE_CS_ENFORCEMENT | SIGNATURE_CS_KILL |     \
     SIGNATURE_CS_HARD)

struct signature_facts {
    signature_trust_t trust;
    uint32_t signed_flags;           /* the code directory's flags */
    bool for_library;                /* added with fcntl, not by exec */
    bool entitlements;               /* the signature carries entitlements */
    bool disable_library_validation; /* com.apple.security.cs.disable-library-validation */
    bool get_task_allow;             /* com.apple.security.get-task-allow */
};

/* False when the signature is refused; otherwise *flags is what its blob gets. */
bool signature_policy_flags(const struct signature_facts *facts, uint32_t *flags);

typedef enum {
    LIBRARY_ALLOWED = 0,
    LIBRARY_UNSIGNED,     /* the file has no signature at that offset */
    LIBRARY_UNTRUSTED,    /* library validation, and it is in no trust cache */
    LIBRARY_NOT_PLATFORM, /* a platform process, and it is not platform code */
} library_answer_t;

/*
 * Whether a file may be mapped as code into a process with these flags.
 * has_signature: a signature covers the offset; trust: what the trust caches
 * say about it.
 */
library_answer_t signature_policy_library(uint32_t process_flags, bool process_platform,
                                          bool has_signature, signature_trust_t trust);

const char *signature_policy_library_message(library_answer_t answer);

#ifdef __cplusplus
}
#endif

#endif /* SIGNATURE_POLICY_H */
