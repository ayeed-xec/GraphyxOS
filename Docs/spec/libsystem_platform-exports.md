<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libsystem_platform exports

Expected symbol list derived from `Libraries/libplatform/include/**`,
`Libraries/libplatform/private/**` and
`Libraries/libplatform/xcodeconfig/libplatform.aliases`, followed by the C
symbols those headers declare (Mach-O names carry a leading underscore).
Aliases in `libplatform.aliases`: `__platform_bzero` -> `___bzero`,
`__os_lock_type_spin` -> `__os_lock_type_eliding`,
`__os_lock_type_spin` -> `__os_lock_type_transactional`.

The built dylib has **225** exports on `x86_64-graphyx` and **219** on
`arm64-graphyx` (measured with `llvm-nm -gUj`; `_ffs`, `_ffsl`, `_fls` and
`_flsl` added by patch `0001-export-ffs-and-fls.patch`). Both export every symbol below except the
documented per-target differences.

## Core and locks (both targets)

`_os_unfair_lock_lock`, `_os_unfair_lock_trylock`, `_os_unfair_lock_unlock`,
`_os_unfair_lock_lock_with_flags`, `_os_unfair_lock_lock_with_options`,
`_os_unfair_lock_trylock_with_options`, `_os_unfair_lock_lock_no_tsd`,
`_os_unfair_lock_unlock_no_tsd`, `_os_unfair_lock_assert_owner`,
`_os_unfair_lock_assert_not_owner`, `__os_unfair_lock_corruption_abort`,
`__os_unfair_lock_recursive_abort`, `__os_unfair_lock_unowned_abort`,
`_os_unfair_recursive_lock_lock_with_options`,
`_os_unfair_recursive_lock_trylock`, `_os_unfair_recursive_lock_unlock`,
`_os_unfair_recursive_lock_owned`,
`_os_unfair_recursive_lock_tryunlock4objc`,
`_os_unfair_recursive_lock_unlock_forked_child`, `_os_lock_lock`,
`_os_lock_trylock`, `_os_lock_unlock`, `__os_lock_spin_lock`,
`__os_lock_spin_trylock`, `__os_lock_spin_unlock`,
`__os_lock_nospin_lock`, `__os_lock_nospin_trylock`,
`__os_lock_nospin_unlock`, `__os_lock_handoff_lock`,
`__os_lock_handoff_trylock`, `__os_lock_handoff_unlock`,
`__os_lock_unfair_lock`, `__os_lock_unfair_trylock`,
`__os_lock_unfair_unlock`, `__os_lock_type_spin`,
`__os_lock_type_eliding`, `__os_lock_type_transactional`,
`__os_lock_type_nospin`, `__os_lock_type_handoff`,
`__os_lock_type_unfair`, `__os_lock_corruption_abort`,
`_OSSpinLockLock`, `_OSSpinLockTry`, `_OSSpinLockUnlock`,
`__OSSpinLockLockSlow`, `__spin_lock`, `__spin_lock_try`, `__spin_unlock`,
`_spin_lock`, `_spin_lock_try`, `_spin_unlock`,
`__os_nospin_lock_lock`, `__os_nospin_lock_trylock`,
`__os_nospin_lock_unlock`, `__os_alloc_once`, `__os_once`, `___os_once_reset`,
`__os_once_gate_corruption_abort`, `__os_once_gate_recursive_abort`,
`__os_once_gate_unowned_abort`, `__os_semaphore_create`,
`__os_semaphore_dispose`, `__os_semaphore_signal`, `__os_semaphore_wait`,
`_os_sync_wait_on_address`, `_os_sync_wait_on_address_with_deadline`,
`_os_sync_wait_on_address_with_timeout`, `_os_sync_wake_by_address_any`,
`_os_sync_wake_by_address_all`.

## Atomics (both targets)

`_OSAtomicAdd32`, `_OSAtomicAdd32Barrier`, `_OSAtomicAdd64`,
`_OSAtomicAdd64Barrier`, `_OSAtomicAnd32`, `_OSAtomicAnd32Barrier`,
`_OSAtomicAnd32Orig`, `_OSAtomicAnd32OrigBarrier`,
`_OSAtomicCompareAndSwap32`, `_OSAtomicCompareAndSwap32Barrier`,
`_OSAtomicCompareAndSwap64`, `_OSAtomicCompareAndSwap64Barrier`,
`_OSAtomicCompareAndSwapInt`, `_OSAtomicCompareAndSwapIntBarrier`,
`_OSAtomicCompareAndSwapLong`, `_OSAtomicCompareAndSwapLongBarrier`,
`_OSAtomicCompareAndSwapPtr`, `_OSAtomicCompareAndSwapPtrBarrier`,
`_OSAtomicDecrement32`, `_OSAtomicDecrement32Barrier`,
`_OSAtomicDecrement64`, `_OSAtomicDecrement64Barrier`, `_OSAtomicIncrement32`,
`_OSAtomicIncrement32Barrier`, `_OSAtomicIncrement64`,
`_OSAtomicIncrement64Barrier`, `_OSAtomicOr32`, `_OSAtomicOr32Barrier`,
`_OSAtomicOr32Orig`, `_OSAtomicOr32OrigBarrier`, `_OSAtomicTestAndClear`,
`_OSAtomicTestAndClearBarrier`, `_OSAtomicTestAndSet`,
`_OSAtomicTestAndSetBarrier`, `_OSAtomicXor32`, `_OSAtomicXor32Barrier`,
`_OSAtomicXor32Orig`, `_OSAtomicXor32OrigBarrier`, `_OSMemoryBarrier`,
`_OSAtomicEnqueue`, `_OSAtomicDequeue`, `_OSAtomicFifoEnqueue`,
`_OSAtomicFifoDequeue`.

x86_64 only: `_OSAtomicFifoEnqueue$VARIANT$PFZ`,
`_OSAtomicFifoEnqueue$VARIANT$UnfairLock`,
`_OSAtomicFifoDequeue$VARIANT$PFZ`,
`_OSAtomicFifoDequeue$VARIANT$UnfairLock` (the x86_64 commpage resolver
variants; arm64 has a single FIFO implementation).

## setjmp/longjmp

Both targets: `_setjmp`, `_longjmp`, `_sigsetjmp`, `_siglongjmp`, `__setjmp`,
`__longjmp`.

x86_64 only: `__sigtramp`, `_sigtramp.eh`, `_longjmperror`. arm64 only:
`__ctx_done`.

## ucontext

Both targets: `_getcontext`, `_setcontext`, `_makecontext`, `_swapcontext`.

## Cache control

Both targets: `_sys_icache_invalidate`, `_sys_dcache_flush`,
`_sys_cache_control`.

## String primitives and public string wrappers

Both targets: `__platform_bzero`, `__platform_memccpy`, `__platform_memchr`,
`__platform_memcmp`, `__platform_memcmp_zero_aligned8`,
`__platform_memmove`, `__platform_memset`, `__platform_memset_pattern4`,
`__platform_memset_pattern8`, `__platform_memset_pattern16`,
`__platform_strchr`, `__platform_strcmp`, `__platform_strcpy`,
`__platform_strlcat`, `__platform_strlcpy`, `__platform_strlen`,
`__platform_strncmp`, `__platform_strncpy`, `__platform_strnlen`,
`__platform_strstr`, `___bzero`, `_bcmp`, `_bzero`, `_ffsll`, `_flsll`, `_ffs`,
`_ffsl`, `_fls`, `_flsl`,
`_memccpy`, `_memchr`, `_memcmp`, `_memcpy`, `_memmove`, `_memset`,
`_memset_pattern4`, `_memset_pattern8`, `_memset_pattern16`, `_strchr`,
`_strcmp`, `_strcpy`, `_strlcat`, `_strlcpy`, `_strlen`, `_strncmp`,
`_strncpy`, `_strnlen`, `_strstr`.

## timingsafe

Both targets: `_timingsafe_enable_if_supported`,
`_timingsafe_restore_if_supported`.

## _simple, logging and config

Both targets: `__simple_asl_log`, `__simple_asl_log_prog`,
`__simple_asl_msg_new`, `__simple_asl_msg_set`, `__simple_asl_send`,
`__simple_dprintf`, `__simple_esappend`, `__simple_esprintf`,
`__simple_getenv`, `__simple_put`, `__simple_putline`, `__simple_salloc`,
`__simple_sappend`, `__simple_sfree`, `__simple_snprintf`,
`__simple_sprintf`, `__simple_sresize`, `__simple_string`,
`__simple_vdprintf`, `__simple_vesprintf`, `__simple_vsnprintf`,
`__simple_vsprintf`, `__simple_asl_get_fd`, `___os_log_simple_offset`,
`__os_log_simple`, `__os_log_simple_parse`,
`__os_log_simple_parse_identifiers`, `__os_log_simple_parse_message`,
`__os_log_simple_parse_subsystem`, `__os_log_simple_parse_timestamp`,
`__os_log_simple_parse_type`, `__os_log_simple_reinit_4launchd`,
`__os_log_simple_send`, `__os_log_simple_shim`, `_os_log_simple_now`,
`_os_log_simple_type_from_asl`, `_os_script_config_storage`,
`_os_security_config_get`, `_os_security_config_get_for_proc`,
`_os_security_config_get_for_task`.

## Initialiser

Both targets: `___libplatform_init`, `___platform_sigaction`,
`___restrictions_config`.

## Gap

No header-declared symbol is missing from either built dylib except
`_longjmperror`: `include/setjmp.h` declares it for both targets, but
`src/setjmp/generic/setjmperr.c` builds it only on i386/x86_64, so arm64 does
not export it. The 44 implementation symbols not named verbatim in `include/`
or `private/` headers (lock helper and abort routines, static-string helpers,
`__sigtramp`, `__simple_asl_get_fd`, `___libplatform_init`,
`___platform_sigaction`, `___restrictions_config`) are exported by the built
dylibs and are listed above as expected too; they are declared in Apple's
build only through internal headers/assembly and are part of the measured
export list. The arm64-only `__ctx_done` and x86_64-only resolver-variant
symbols are recorded explicitly rather than counted as gaps. No other known
gaps.
