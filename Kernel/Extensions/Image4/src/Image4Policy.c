// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
//
// The code signing policy (Docs/design/CODESIGN-ENFORCEMENT.md, ADR-790 to
// ADR-797). xnu leaves these decisions to a MAC policy:
//
//   which signatures are accepted and which flags their code runs with
//     (mpo_vnode_check_signature, called from ubc_cs_blob_add);
//   whether an exec proceeds (mpo_cred_label_update_execve);
//   which files a process may map executable (mpo_file_check_mmap,
//     mpo_file_check_library_validation, mpo_proc_check_map_anon,
//     mpo_proc_check_mprotect);
//   who may debug or read a process, and whether a process may go on with
//     pages that fail their hash (mpo_proc_check_debug and the task port
//     hooks, mpo_proc_check_run_cs_invalid, mpo_proc_check_dump_core,
//     mpo_proc_check_set_cs_info);
//   what dyld may do in a process (mpo_policy_syscall, dyld_policy.h).
//
// A trust cache says which code is part of the system and which the owner of
// the build trusts. Such code runs with CS_ENFORCEMENT, CS_KILL and CS_HARD
// whatever the signer wrote, so a page that its hashes do not cover, or that
// fails its hash, ends the process (osfmk/vm/vm_fault.c, bsd/kern/kern_cs.c
// cs_invalid_page). Any other signature runs as what it is, a statement of
// its signer alone (ADR-800): never part of the system, and only with
// entitlements that anyone may sign with (entitlements_gate.h).

#include <IOKit/IOLib.h>
#include <libkern/crypto/sha2.h>
#include <libkern/libkern.h>
#include <mach-o/loader.h>

/* mac_policy.h names these types without including their headers. */
#include <mach/mach_types.h>
#include <mach/vm_prot.h>
#include <sys/codesign.h>
#include <sys/errno.h>
#include <sys/event.h>
#include <sys/fcntl.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/param.h>
#include <sys/proc.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/vm.h>
#include <sys/vnode.h>

// After the headers above (a separate block, so include sorting keeps it last).
#include <security/mac_policy.h>

#include "../include/dyld_policy.h"
#include "../include/entitlements_gate.h"
#include "Image4Internal.h"

/* Entitlements.cpp. */
extern kern_return_t image4_entitlement_boolean(proc_t proc, const char *name);
extern bool image4_blob_entitlement_boolean(struct cs_blob *signature, const char *name);
extern bool image4_blob_has_entitlements(struct cs_blob *signature);
extern entitlements_gate_t image4_blob_gate(struct cs_blob *signature);

/* Leave to be debugged, under the name macOS signs with and the older one. */
#define ENTITLEMENT_GET_TASK_ALLOW "com.apple.security.get-task-allow"
#define ENTITLEMENT_GET_TASK_ALLOW_SHORT "get-task-allow"
#define ENTITLEMENT_DISABLE_LIBRARY_VALIDATION "com.apple.security.cs.disable-library-validation"
#define ENTITLEMENT_ALLOW_JIT "com.apple.security.cs.allow-jit"
#define ENTITLEMENT_ALLOW_DYLD_ENVIRONMENT "com.apple.security.cs.allow-dyld-environment-variables"
#define ENTITLEMENT_DEBUGGER "com.apple.private.cs.debugger"
#define ENTITLEMENT_TASK_FOR_PID "task_for_pid-allow"

static uint64_t process_flags(struct proc *p)
{
    uint64_t flags = 0;

    if (p == NULL || proc_csflags(p, &flags) != 0) {
        return 0;
    }
    return flags;
}

/*
 * The signature check. *cs_flags comes in as the code directory's flags and
 * CS_VALID; what is left in it becomes the flags of the blob
 * (bsd/kern/ubc_subr.c, ubc_cs_blob_add) and, for a main binary, of the
 * process (bsd/kern/kern_exec.c, exec_mach_imgact).
 *
 * exec and fcntl, which is how dyld adds a library's signature, both come
 * here, and nothing else attaches a signature to a file. So no process has
 * entitlements that did not pass the gate below, whichever way its file got
 * its signature.
 */
static int check_signature(struct vnode *vp, struct label *label, cpu_type_t cpu_type,
                           struct cs_blob *cs_blob, unsigned int *cs_flags,
                           unsigned int *signer_type, int flags, unsigned int platform,
                           char **fatal_failure_desc, size_t *fatal_failure_desc_len)
{
    const uint8_t *cdhash;
    char hex[2 * TC_HASH_SIZE + 1];
    struct signature_facts facts;
    entitlements_gate_t gate;
    uint32_t result = 0;

    (void)vp;
    (void)label;
    (void)signer_type;
    (void)cpu_type;
    (void)flags;
    (void)platform;
    (void)fatal_failure_desc;
    (void)fatal_failure_desc_len;

    cdhash = cs_blob != NULL ? csblob_get_cdhash(cs_blob) : NULL;
    if (cdhash == NULL || cs_flags == NULL) {
        printf("Image4: a code signature without a cdhash: refused\n");
        return EPERM;
    }
    image4_hex(hex, cdhash, TC_HASH_SIZE);
    facts.trust = image4_trust(cdhash);
    facts.signed_flags = *cs_flags;
    facts.local_entitlements = false;
    facts.enforce_local = SIGNATURE_ENFORCE_LOCAL;
    facts.entitlements = false;
    facts.disable_library_validation = false;
    facts.get_task_allow = false;
    if (facts.trust == SIGNATURE_TRUST_NONE) {
        gate = image4_blob_gate(cs_blob);
        facts.local_entitlements = gate == ENTITLEMENTS_GATE_PASSED;
        if (!facts.local_entitlements) {
            printf("Image4: cdhash %s refused: %s\n", hex, entitlements_gate_message(gate));
            return EPERM;
        }
    }
    if (facts.trust != SIGNATURE_TRUST_PLATFORM) {
        facts.entitlements = image4_blob_has_entitlements(cs_blob);
        facts.disable_library_validation =
            image4_blob_entitlement_boolean(cs_blob, ENTITLEMENT_DISABLE_LIBRARY_VALIDATION);
        facts.get_task_allow =
            image4_blob_entitlement_boolean(cs_blob, ENTITLEMENT_GET_TASK_ALLOW) ||
            image4_blob_entitlement_boolean(cs_blob, ENTITLEMENT_GET_TASK_ALLOW_SHORT);
    }
    if (!signature_policy_flags(&facts, &result)) {
        printf("Image4: cdhash %s is in no trust cache: refused\n", hex);
        return EPERM;
    }
    *cs_flags = result;
    if (facts.trust == SIGNATURE_TRUST_PLATFORM) {
        printf("Image4: cdhash %s is in the static trust cache: platform binary\n", hex);
    }
    else if (facts.trust == SIGNATURE_TRUST_USER) {
        printf("Image4: cdhash %s is in a trust cache\n", hex);
    }
    else {
        printf("Image4: cdhash %s is in no trust cache: local code\n", hex);
    }
    return 0;
}

/*
 * The exec-time check. Without process-wide code signing enforcement (off on
 * macOS, bsd/kern/kern_cs.c) load_machfile ignores a refused or missing
 * signature (bsd/kern/mach_loader.c, "load code signature error"), so the
 * refusal above alone does not stop the exec. Asking for a label update
 * makes xnu call check_exec after the image is loaded
 * (bsd/kern/kern_exec.c, exec_handle_sugid); an error there fails the exec
 * (imgp->ip_mac_return).
 */
static int wants_exec_check(kauth_cred_t old, struct vnode *vp, off_t offset,
                            struct vnode *scriptvp, struct label *vnodelabel,
                            struct label *scriptvnodelabel, struct label *execlabel, struct proc *p,
                            void *macpolicyattr, size_t macpolicyattrlen)
{
    (void)old;
    (void)vp;
    (void)offset;
    (void)scriptvp;
    (void)vnodelabel;
    (void)scriptvnodelabel;
    (void)execlabel;
    (void)p;
    (void)macpolicyattr;
    (void)macpolicyattrlen;
    return 1;
}

/*
 * Whether the slice at offset says that it has a signature. One that cannot
 * be read counts as having one: a program runs as unsigned only when it is.
 */
static bool names_signature(struct vnode *vp, off_t offset)
{
    enum { LIMIT = 0x40000 }; /* the kernel's loader takes no more commands */
    struct mach_header_64 header;
    vfs_context_t context = vfs_context_current();
    uint8_t *commands;
    size_t at = 0;
    bool found = true;

    if (vn_rdwr(UIO_READ, vp, (caddr_t)&header, (int)sizeof(header), offset, UIO_SYSSPACE,
                IO_NODELOCKED, vfs_context_ucred(context), NULL, vfs_context_proc(context)) != 0 ||
        header.magic != MH_MAGIC_64 || header.sizeofcmds > LIMIT || header.sizeofcmds == 0) {
        return true;
    }
    commands = IOMallocData(header.sizeofcmds);
    if (commands == NULL) {
        return true;
    }
    if (vn_rdwr(UIO_READ, vp, (caddr_t)commands, (int)header.sizeofcmds,
                offset + (off_t)sizeof(header), UIO_SYSSPACE, IO_NODELOCKED,
                vfs_context_ucred(context), NULL, vfs_context_proc(context)) == 0) {
        for (uint32_t i = 0;; i++) {
            struct load_command command;

            if (i == header.ncmds) {
                found = false;
                break;
            }
            if (header.sizeofcmds - at < sizeof(command)) {
                break;
            }
            memcpy(&command, commands + at, sizeof(command));
            if (command.cmd == LC_CODE_SIGNATURE || command.cmdsize < sizeof(command) ||
                command.cmdsize > header.sizeofcmds - at) {
                break;
            }
            at += command.cmdsize;
        }
    }
    IOFreeData(commands, header.sizeofcmds);
    return found;
}

/*
 * The image runs when the slice being run (offset) starts an accepted
 * signature and the process is about to get the flags of that signature, or,
 * on a CPU where macOS runs such code, when it has no signature at all
 * (signature_policy_exec). For a script, vp is the interpreter.
 */
static int check_exec(kauth_cred_t old_cred, kauth_cred_t new_cred, struct proc *p,
                      struct vnode *vp, off_t offset, struct vnode *scriptvp,
                      struct label *vnodelabel, struct label *scriptvnodelabel,
                      struct label *execlabel, u_int *csflags, void *macpolicyattr,
                      size_t macpolicyattrlen, int *disjointp)
{
    struct exec_facts facts;
    struct cs_blob *blob;
    const uint8_t *cdhash;
    const char *name;
    exec_answer_t answer;

    (void)old_cred;
    (void)new_cred;
    (void)p;
    (void)scriptvp;
    (void)vnodelabel;
    (void)scriptvnodelabel;
    (void)execlabel;
    (void)macpolicyattr;
    (void)macpolicyattrlen;
    (void)disjointp;

    blob = vp != NULL ? csvnode_get_blob(vp, offset) : NULL;
    cdhash = blob != NULL ? csblob_get_cdhash(blob) : NULL;
    facts.has_signature = cdhash != NULL;
    facts.names_signature = cdhash != NULL || vp == NULL || names_signature(vp, offset);
    facts.own_slice = cdhash != NULL && csblob_get_base_offset(blob) == offset;
    facts.trust = cdhash != NULL ? image4_trust(cdhash) : SIGNATURE_TRUST_NONE;
    facts.run_unsigned = SIGNATURE_RUN_UNSIGNED;
    facts.blob_flags = blob != NULL ? csblob_get_flags(blob) : 0;
    facts.process_flags = csflags != NULL ? *csflags : 0;
    answer = signature_policy_exec(&facts);
    if (answer != EXEC_ALLOWED) {
        name = vp != NULL ? vnode_getname(vp) : NULL;
        printf("Image4: exec of %s refused: %s\n", name != NULL ? name : "(unnamed)",
               signature_policy_exec_message(answer));
        if (name != NULL) {
            vnode_putname(name);
        }
        return EPERM;
    }
    return 0;
}

/*
 * Library validation (ADR-792): whether the current process may have the
 * file at this offset as code. A process under enforcement needs a signature
 * there, since a page without a hash ends it; a process with library
 * validation needs one that a trust cache names, and a platform binary a
 * platform one (signature_policy.h).
 */
static library_answer_t library_answer(struct proc *p, struct fileglob *fg, off_t offset)
{
    uint64_t flags = process_flags(p);
    struct vnode *vp;
    struct cs_blob *blob;
    const uint8_t *cdhash = NULL;
    signature_trust_t trust = SIGNATURE_TRUST_NONE;

    if ((flags & CS_SIGNED) == 0) {
        return LIBRARY_ALLOWED;
    }
    vp = fg != NULL ? fg_get_vnode(fg) : NULL;
    if (vp != NULL && vnode_getwithref(vp) == 0) {
        blob = csvnode_get_blob(vp, offset);
        cdhash = blob != NULL ? csblob_get_cdhash(blob) : NULL;
        if (cdhash != NULL) {
            trust = image4_trust(cdhash);
        }
        vnode_put(vp);
    }
    return signature_policy_library((uint32_t)flags, csproc_get_platform_binary(p) != 0,
                                    cdhash != NULL, trust);
}

/*
 * Every file mapping passes here (bsd/kern/kern_mman.c, bsd/vm/vm_unix.c). A
 * mapping that asks for execution is refused when the file may not be code
 * in this process; one that does not ask loses the right to be made
 * executable later, so mprotect cannot turn it into code.
 */
static int check_mmap(kauth_cred_t cred, struct fileglob *fg, struct label *label, int prot,
                      int flags, uint64_t file_pos, int *maxprot)
{
    (void)cred;
    (void)label;
    (void)flags;

    if ((prot & PROT_EXEC) == 0 && (maxprot == NULL || (*maxprot & VM_PROT_EXECUTE) == 0)) {
        return 0;
    }
    if (library_answer(current_proc(), fg, (off_t)file_pos) == LIBRARY_ALLOWED) {
        return 0;
    }
    if ((prot & PROT_EXEC) != 0) {
        return EPERM;
    }
    *maxprot &= ~VM_PROT_EXECUTE;
    return 0;
}

/* fcntl(F_CHECK_LV): dyld asks before it maps an image, and prints the answer. */
static int check_library_validation(struct proc *p, struct fileglob *fg, off_t slice_offset,
                                    user_long_t error_message, size_t error_message_size)
{
    library_answer_t answer = library_answer(p, fg, slice_offset);
    const char *why;
    size_t length;

    if (answer == LIBRARY_ALLOWED) {
        return 0;
    }
    why = signature_policy_library_message(answer);
    length = strlen(why) + 1;
    if (error_message != 0 && error_message_size != 0) {
        if (length > error_message_size) {
            length = error_message_size;
        }
        /* The message is a courtesy; the refusal does not depend on it. */
        (void)copyout(why, (user_addr_t)error_message, length);
    }
    return EPERM;
}

/*
 * MAP_JIT memory is exempt from page checks (osfmk/vm/vm_fault.c,
 * cs_bypass): who gets it is signature_policy_jit's answer.
 */
static int check_map_anon(struct proc *proc, kauth_cred_t cred, user_addr_t u_addr,
                          user_size_t u_size, int prot, int flags, int *maxprot)
{
    const uint8_t *cdhash;

    (void)cred;
    (void)u_addr;
    (void)u_size;
    (void)prot;
    (void)maxprot;

    if ((flags & MAP_JIT) == 0) {
        return 0;
    }
    cdhash = cs_get_cdhash(proc);
    return signature_policy_jit((uint32_t)process_flags(proc),
                                cdhash != NULL ? image4_trust(cdhash) : SIGNATURE_TRUST_NONE,
                                image4_entitlement_boolean(proc, ENTITLEMENT_ALLOW_JIT) ==
                                    KERN_SUCCESS)
               ? 0
               : EPERM;
}

/* VM_PROT_TRUSTED would mark pages as validated without a hash. */
static int check_mprotect(kauth_cred_t cred, struct proc *proc, user_addr_t addr, user_size_t size,
                          int prot)
{
    (void)cred;
    (void)proc;
    (void)addr;
    (void)size;
    return (prot & VM_PROT_TRUSTED) != 0 ? EPERM : 0;
}

/*
 * Whether the current process may control, read or debug target (ADR-795):
 * itself always; another only when that one is signed for it
 * (CS_GET_TASK_ALLOW), or when the caller is a platform binary signed as a
 * debugger. The kernel's own requests are not a process's.
 */
static int check_control(struct proc *target)
{
    struct proc *caller = current_proc();

    if (target == NULL || caller == NULL) {
        return EPERM;
    }
    if (caller == target || caller == kernproc) {
        return 0;
    }
    if ((process_flags(target) & CS_GET_TASK_ALLOW) != 0) {
        return 0;
    }
    if (csproc_get_platform_binary(caller) &&
        (image4_entitlement_boolean(caller, ENTITLEMENT_DEBUGGER) == KERN_SUCCESS ||
         image4_entitlement_boolean(caller, ENTITLEMENT_TASK_FOR_PID) == KERN_SUCCESS)) {
        return 0;
    }
    return EPERM;
}

static int check_control_ident(struct proc_ident *pident)
{
    struct proc *target;
    int error;

    if (pident == NULL) {
        return EPERM;
    }
    target = proc_find_ident(pident);
    if (target == NULL) {
        return ESRCH;
    }
    error = check_control(target);
    proc_rele(target);
    return error;
}

static int check_debug(kauth_cred_t cred, struct proc_ident *pident)
{
    (void)cred;
    return check_control_ident(pident);
}

/* The name and inspect flavors give no access to the task's memory or threads. */
static int check_task_flavor(kauth_cred_t cred, struct proc_ident *pident,
                             mach_task_flavor_t flavor)
{
    (void)cred;
    if (flavor == TASK_FLAVOR_NAME || flavor == TASK_FLAVOR_INSPECT) {
        return 0;
    }
    return check_control_ident(pident);
}

/* A token without a process names a corpse; that has no code to protect. */
static int check_task_id_token(kauth_cred_t cred, struct proc_ident *pident,
                               mach_task_flavor_t flavor)
{
    if (pident == NULL) {
        return 0;
    }
    return check_task_flavor(cred, pident, flavor);
}

static int check_remote_thread(kauth_cred_t cred, struct proc *proc, int flavor,
                               thread_state_t new_state, mach_msg_type_number_t new_state_count)
{
    (void)cred;
    (void)flavor;
    (void)new_state;
    (void)new_state_count;
    return check_control(proc);
}

/*
 * ptrace asks whether the process may lose CS_KILL and CS_HARD and run with
 * invalid pages (bsd/kern/kern_cs.c, cs_allow_invalid). Only one signed to
 * be debugged may; it is then no longer valid for entitlement queries once
 * a page fails (Entitlements.cpp).
 */
static int check_run_cs_invalid(struct proc *p)
{
    return (process_flags(p) & CS_GET_TASK_ALLOW) != 0 ? 0 : EPERM;
}

/* A core holds the memory of the process: as for reading its task. */
static int check_dump_core(struct proc *proc)
{
    uint64_t flags = process_flags(proc);
    struct cs_blob *blob;

    if ((flags & CS_GET_TASK_ALLOW) != 0) {
        return 0;
    }
    if ((flags & CS_SIGNED) == 0) {
        return 0;
    }
    if (csproc_get_platform_binary(proc)) {
        return EPERM;
    }
    blob = csproc_get_blob(proc);
    return blob == NULL || image4_blob_has_entitlements(blob) ? EPERM : 0;
}

/*
 * csops operations that change flags (bsd/kern/kern_proc.c). Those that only
 * restrict the process are its own business; xnu asks for an entitlement
 * before CS_OPS_CLEAR_LV, and a platform binary does not lose library
 * validation even then. Nothing takes platform status away.
 */
static int check_set_cs_info(kauth_cred_t cred, struct proc *target, unsigned int op)
{
    (void)cred;

    switch (op) {
    case CS_OPS_MARKINVALID:
    case CS_OPS_MARKHARD:
    case CS_OPS_MARKKILL:
    case CS_OPS_MARKRESTRICT:
    case CS_OPS_SET_STATUS:
    case CS_OPS_CLEARINSTALLER:
        return 0;
    case CS_OPS_CLEAR_LV:
        return target != NULL && csproc_get_platform_binary(target) ? EPERM : 0;
    default:
        return EPERM;
    }
}

/*
 * Exception messages (ADR-799). xnu keeps a label with every exception port
 * a task, thread or host has, filled from the process that set it, and asks
 * before it sends the message of a process there (osfmk/kern/exception.c,
 * security/mac_mach.c). Receiving them is a way of debugging, so they follow
 * the rule of check_control, with the process that set the port as the
 * caller. Local code without the runtime flag is heard by any (ADR-800).
 */
static int label_slot;

/* The key of exception_program, drawn at every boot. */
static uint8_t exception_key[SHA256_BLOCK_LENGTH];

/* HMAC-SHA-256 of a cdhash (RFC 2104); the key is one block long. */
static void exception_program(const uint8_t cdhash[CS_CDHASH_LEN],
                              uint8_t digest[SHA256_DIGEST_LENGTH])
{
    uint8_t pad[SHA256_BLOCK_LENGTH];
    SHA256_CTX hash;

    for (size_t i = 0; i < sizeof(pad); i++) {
        pad[i] = exception_key[i] ^ 0x36;
    }
    SHA256_Init(&hash);
    SHA256_Update(&hash, pad, sizeof(pad));
    SHA256_Update(&hash, cdhash, CS_CDHASH_LEN);
    SHA256_Final(digest, &hash);
    for (size_t i = 0; i < sizeof(pad); i++) {
        pad[i] = exception_key[i] ^ 0x5c;
    }
    SHA256_Init(&hash);
    SHA256_Update(&hash, pad, sizeof(pad));
    SHA256_Update(&hash, digest, SHA256_DIGEST_LENGTH);
    SHA256_Final(digest, &hash);
}

static uint64_t exception_party(struct proc *p)
{
    uint8_t program[SHA256_DIGEST_LENGTH];
    const uint8_t *cdhash;
    uint64_t flags;
    uint64_t facts = 0;

    if (p == NULL) {
        return 0;
    }
    if (p == kernproc) {
        return signature_policy_exception_party(NULL, EXCEPTION_PARTY_DEBUGGER);
    }
    flags = process_flags(p);
    /* A signature its file got later is not the one of an unsigned process. */
    cdhash = (flags & CS_SIGNED) != 0 ? cs_get_cdhash(p) : NULL;
    if (cdhash == NULL || image4_trust(cdhash) == SIGNATURE_TRUST_NONE) {
        facts |= EXCEPTION_PARTY_LOCAL;
    }
    if ((flags & CS_RUNTIME) != 0) {
        facts |= EXCEPTION_PARTY_RUNTIME;
    }
    if ((flags & CS_GET_TASK_ALLOW) != 0) {
        facts |= EXCEPTION_PARTY_DEBUGGABLE;
    }
    if (csproc_get_platform_binary(p) &&
        (image4_entitlement_boolean(p, ENTITLEMENT_DEBUGGER) == KERN_SUCCESS ||
         image4_entitlement_boolean(p, ENTITLEMENT_TASK_FOR_PID) == KERN_SUCCESS)) {
        facts |= EXCEPTION_PARTY_DEBUGGER;
    }
    if (cdhash != NULL) {
        exception_program(cdhash, program);
    }
    return signature_policy_exception_party(cdhash != NULL ? program : NULL, facts);
}

static int exception_label_init(struct label *label)
{
    mac_label_set(label, label_slot, 0);
    return 0;
}

static void exception_label_populate(struct label *label, struct proc *p)
{
    mac_label_set(label, label_slot, (intptr_t)exception_party(p));
}

/* Under the locks of the task or thread: it only copies the word. */
static int exception_label_update(struct exception_action *action, struct label *label,
                                  struct label *newlabel)
{
    (void)action;
    mac_label_set(label, label_slot, mac_label_get(newlabel, label_slot));
    return 0;
}

static int check_exception_send(struct label *crashlabel, struct exception_action *action,
                                struct label *exclabel)
{
    (void)action;
    if (crashlabel == NULL || exclabel == NULL) {
        return EPERM;
    }
    return signature_policy_exception((uint64_t)mac_label_get(crashlabel, label_slot),
                                      (uint64_t)mac_label_get(exclabel, label_slot))
               ? 0
               : EPERM;
}

/*
 * __mac_syscall("Image4", DYLD_POLICY_CALL, &call): what dyld may do in the
 * calling process (libamfi, amfi_check_dyld_policy_self).
 */
static int policy_syscall(struct proc *p, int call, user_addr_t arg)
{
    struct dyld_policy_call request;
    struct dyld_policy_process process;
    uint64_t flags;
    int error;

    if (call != DYLD_POLICY_CALL) {
        return ENOSYS;
    }
    error = copyin(arg, &request, sizeof(request));
    if (error != 0) {
        return error;
    }
    flags = process_flags(p);
    process.cs_flags = (uint32_t)flags;
    process.valid = (flags & (CS_VALID | CS_SIGNED)) == (CS_VALID | CS_SIGNED);
    process.setugid = proc_issetugid(p) != 0;
    process.platform = csproc_get_platform_binary(p) != 0;
    process.allow_environment =
        image4_entitlement_boolean(p, ENTITLEMENT_ALLOW_DYLD_ENVIRONMENT) == KERN_SUCCESS;
    request.output_flags = dyld_policy_flags(&process, request.input_flags);
    return copyout(&request, arg, sizeof(request));
}

static const struct mac_policy_ops policy_ops = {
    .mpo_cred_check_label_update_execve = wants_exec_check,
    .mpo_exc_action_check_exception_send = check_exception_send,
    .mpo_exc_action_label_init = exception_label_init,
    .mpo_exc_action_label_populate = exception_label_populate,
    .mpo_exc_action_label_update = exception_label_update,
    .mpo_cred_label_update_execve = check_exec,
    .mpo_file_check_library_validation = check_library_validation,
    .mpo_file_check_mmap = check_mmap,
    .mpo_policy_syscall = policy_syscall,
    .mpo_proc_check_debug = check_debug,
    .mpo_proc_check_dump_core = check_dump_core,
    .mpo_proc_check_expose_task_with_flavor = check_task_flavor,
    .mpo_proc_check_get_task_with_flavor = check_task_flavor,
    .mpo_proc_check_map_anon = check_map_anon,
    .mpo_proc_check_mprotect = check_mprotect,
    .mpo_proc_check_remote_thread_create = check_remote_thread,
    .mpo_proc_check_run_cs_invalid = check_run_cs_invalid,
    .mpo_proc_check_set_cs_info = check_set_cs_info,
    .mpo_proc_check_task_id_token_get_task = check_task_id_token,
    .mpo_vnode_check_signature = check_signature,
};

static struct mac_policy_conf policy_conf = {
    .mpc_name = DYLD_POLICY_NAME,
    .mpc_fullname = "GRAPHYX trust cache code signature policy",
    .mpc_labelnames = NULL,
    .mpc_labelname_count = 0,
    .mpc_ops = &policy_ops,
    /* Registered before mac_policy_initmach, and never unloaded. */
    .mpc_loadtime_flags = 0,
    .mpc_field_off = &label_slot,
    .mpc_runtime_flags = 0,
};

static mac_policy_handle_t policy_handle;

int image4_policy_register(void)
{
    int error;

    read_random(exception_key, sizeof(exception_key));
    error = mac_policy_register(&policy_conf, &policy_handle, NULL);
    if (error != 0) {
        printf("Image4: the code signature policy did not register: %d\n", error);
    }
    return error;
}
