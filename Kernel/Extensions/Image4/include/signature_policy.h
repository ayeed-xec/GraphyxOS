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
#include <stddef.h>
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

/* What code that a trust cache names runs with, whatever its code directory says. */
#define SIGNATURE_CS_ACCEPTED                                                                      \
    (SIGNATURE_CS_VALID | SIGNATURE_CS_SIGNED | SIGNATURE_CS_ENFORCEMENT | SIGNATURE_CS_KILL |     \
     SIGNATURE_CS_HARD)

/* The flags that say how a process is held to its signature. */
#define SIGNATURE_CS_HELD                                                                          \
    (SIGNATURE_CS_VALID | SIGNATURE_CS_SIGNED | SIGNATURE_CS_ENFORCEMENT | SIGNATURE_CS_KILL |     \
     SIGNATURE_CS_HARD)

struct signature_facts {
    signature_trust_t trust;
    uint32_t signed_flags;           /* the code directory's flags */
    bool local_entitlements;         /* such a signature passed entitlements_gate */
    bool enforce_local;              /* this CPU enforces page hashes for all of it */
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

/* What of the above depends on the CPU the kernel runs on. */
#if defined(__x86_64__)
#define SIGNATURE_ENFORCE_LOCAL false
#define SIGNATURE_RUN_UNSIGNED true
#else
#define SIGNATURE_ENFORCE_LOCAL true
#define SIGNATURE_RUN_UNSIGNED false
#endif

typedef enum {
    EXEC_ALLOWED = 0,
    EXEC_UNSIGNED,   /* no signature, and this CPU needs one */
    EXEC_REFUSED,    /* it has a signature, which was not accepted */
    EXEC_OTHER,      /* the signature is not the one of the slice being run */
    EXEC_NOT_LOADED, /* the image is not held to its signature */
} exec_answer_t;

struct exec_facts {
    bool names_signature; /* the slice has LC_CODE_SIGNATURE, or could not be read */
    bool has_signature;   /* an accepted signature is attached at the offset */
    bool own_slice;       /* and belongs to this slice */
    signature_trust_t trust;
    bool run_unsigned;      /* this CPU runs code without a signature */
    uint32_t blob_flags;    /* the flags signature_policy_flags gave it */
    uint32_t process_flags; /* what exec is about to give the process */
};

/* Whether an exec goes on (ADR-800). */
exec_answer_t signature_policy_exec(const struct exec_facts *facts);

const char *signature_policy_exec_message(exec_answer_t answer);

/*
 * Whether a process may have MAP_JIT memory: with the entitlement, or as code
 * of no trust cache that is signed without the runtime flag.
 */
bool signature_policy_jit(uint32_t process_flags, signature_trust_t trust, bool entitled);

/*
 * Whether a file may be mapped as code into a process with these flags.
 * has_signature: a signature covers the offset; trust: what the trust caches
 * say about it.
 */
library_answer_t signature_policy_library(uint32_t process_flags, bool process_platform,
                                          bool has_signature, signature_trust_t trust);

const char *signature_policy_library_message(library_answer_t answer);

/*
 * What the policy keeps of a process for its exception messages (ADR-799):
 * the program it runs, as a keyed hash of its cdhash, and the facts below. One word, so that a
 * label holds it without memory of its own; 0 is a process about which nothing is known.
 */
#define EXCEPTION_PARTY_DEBUGGABLE 0x1u /* it may be debugged (CS_GET_TASK_ALLOW) */
#define EXCEPTION_PARTY_DEBUGGER 0x2u   /* it may debug any process */
#define EXCEPTION_PARTY_LOCAL 0x4u      /* no trust cache names it */
#define EXCEPTION_PARTY_RUNTIME 0x8u    /* signed with the runtime flag */
#define EXCEPTION_PARTY_FACTS 0xfu
#define EXCEPTION_PARTY_PROGRAM_BYTES 8

/* program is the start of the keyed hash of the cdhash, NULL without a cdhash. */
uint64_t signature_policy_exception_party(const uint8_t *program, uint64_t facts);

/*
 * Whether the exception messages of one process go to the port another set:
 * when both run the same program, when the first may be debugged or is local
 * code without the runtime flag, or when the second may debug any process.
 */
bool signature_policy_exception(uint64_t thrower, uint64_t receiver);

#ifdef __cplusplus
}
#endif

#endif /* SIGNATURE_POLICY_H */
