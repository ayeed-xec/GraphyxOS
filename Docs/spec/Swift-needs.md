<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# Swift: functions needed from the system

Every function and variable that Swift's own libraries import from the libraries below
them. The source is the import tables of the public swift-6.3.2-RELEASE macOS build
(`libswiftCore`, `SwiftOnoneSupport`, `_Concurrency`, `_RegexParser`, `_StringProcessing`,
`RegexBuilder`, `Synchronization`, `Observation`, `_Volatile`, `_Builtin_float`), read with
`dyld_info -imports` on arm64 and x86_64. "Provided by" is the `Docs/spec/*-exports.md` list
that names it; it says that the name exists, not that it behaves as Swift needs. What the
runtime looks up by name while it runs is in [Swift.md](Swift.md), "What the runtime needs".

A build against the GRAPHYX headers may need a slightly different set, above all from
libc++, because inline functions come from the headers. The link in CI is the final check.

## libSystem.B.dylib

179 names. None is missing.

| Name | Used by | Architectures | Import | Provided by |
|---|---|---|---|---|
| `__Block_copy` | Core | both | strong | libsystem_blocks |
| `__Block_release` | Core | both | strong | libsystem_blocks |
| `__DefaultRuneLocale` | Core | both | strong | libsystem_c |
| `__NSGetArgc` | Core | both | strong | libsystem_c |
| `__NSGetArgv` | Core | both | strong | libsystem_c |
| `__NSGetMachExecuteHeader` | Core, _Concurrency | both | strong | libsystem_c |
| `__Unwind_Resume` | Core | both | strong | libunwind |
| `___bzero` | Core, _Concurrency, _RegexParser, _StringProcessing, Synchronization, Observation | x86_64 | strong | libsystem_platform |
| `___cxa_atexit` | _Concurrency | both | strong | libsystem_c |
| `___divti3` | Core | both | strong | libcompiler_rt |
| `___error` | Core, _Concurrency | both | strong | libsystem_kernel |
| `___modti3` | Core | both | strong | libcompiler_rt |
| `___progname` | Core | both | strong | libdyld |
| `___stack_chk_fail` | Core, _Concurrency, _StringProcessing | both | strong | libsystem_c |
| `___stack_chk_guard` | Core, _Concurrency, _StringProcessing | both | strong | libsystem_c |
| `___stderrp` | Core, _Concurrency | both | strong | libsystem_c |
| `___stdinp` | Core | both | strong | libsystem_c |
| `___stdoutp` | Core | both | strong | libsystem_c |
| `___truncsfhf2` | Core | x86_64 | strong | libcompiler_rt |
| `___udivti3` | Core | both | strong | libcompiler_rt |
| `___umodti3` | Core | both | strong | libcompiler_rt |
| `__availability_version_check` | Core | both | weak | libdyld |
| `__dispatch_main_q` | _Concurrency | both | strong | libdispatch |
| `__dispatch_source_type_timer` | _Concurrency | both | strong | libdispatch |
| `__dyld_is_objc_constant` | Core | both | weak | libdyld |
| `__os_signpost_emit_with_name_impl` | Core, _Concurrency | both | strong | libsystem_trace |
| `_abort` | Core, _Concurrency | both | strong | libsystem_c |
| `_arc4random_buf` | Core | both | strong | libsystem_c |
| `_asl_log` | Core, _Concurrency | both | strong | libsystem_asl |
| `_asprintf` | Core | both | strong | libsystem_c |
| `_backtrace` | Core | both | strong | libsystem_c |
| `_bzero` | Core, _Concurrency, _RegexParser, _StringProcessing, Synchronization, Observation | arm64 | strong | libsystem_platform |
| `_calloc` | Core | both | strong | libsystem_malloc |
| `_ceill` | Core | x86_64 | strong | libsystem_m |
| `_clock_getres` | _Concurrency | both | strong | libsystem_c |
| `_clock_gettime` | _Concurrency | both | strong | libsystem_c |
| `_cos` | Core | both | strong | libsystem_m |
| `_cosf` | Core | both | strong | libsystem_m |
| `_cosl` | Core | x86_64 | strong | libsystem_m |
| `_csops` | Core | both | strong | libsystem_kernel |
| `_dispatch_activate` | _Concurrency | both | strong | libdispatch |
| `_dispatch_after_f` | _Concurrency | both | strong | libdispatch |
| `_dispatch_assert_queue$V2` | _Concurrency | both | strong | libdispatch |
| `_dispatch_async_f` | _Concurrency | both | strong | libdispatch |
| `_dispatch_get_global_queue` | _Concurrency | both | strong | libdispatch |
| `_dispatch_main` | _Concurrency | both | strong | libdispatch |
| `_dispatch_once_f` | Core, _Concurrency | both | strong | libdispatch |
| `_dispatch_release` | _Concurrency | both | strong | libdispatch |
| `_dispatch_set_context` | _Concurrency | both | strong | libdispatch |
| `_dispatch_source_create` | _Concurrency | both | strong | libdispatch |
| `_dispatch_source_set_event_handler_f` | _Concurrency | both | strong | libdispatch |
| `_dispatch_source_set_timer` | _Concurrency | both | strong | libdispatch |
| `_dispatch_walltime` | _Concurrency | both | strong | libdispatch |
| `_dladdr` | Core | both | strong | libdyld |
| `_dlerror` | Core | both | strong | libdyld |
| `_dlopen` | Core, _Concurrency | both | strong | libdyld |
| `_dlsym` | Core, _Concurrency | both | strong | libdyld |
| `_environ` | Core | both | strong | libdyld |
| `_exit` | _Concurrency | both | strong | libsystem_c |
| `_exp` | Core | both | strong | libsystem_m |
| `_exp2` | Core | both | strong | libsystem_m |
| `_exp2f` | Core | both | strong | libsystem_m |
| `_exp2l` | Core | x86_64 | strong | libsystem_m |
| `_expf` | Core | both | strong | libsystem_m |
| `_expl` | Core | x86_64 | strong | libsystem_m |
| `_fclose` | Core | both | strong | libsystem_c |
| `_fflush` | Core, _Concurrency | both | strong | libsystem_c |
| `_flockfile` | Core | both | strong | libsystem_c |
| `_floorl` | Core | x86_64 | strong | libsystem_m |
| `_fma` | Core | x86_64 | strong | libsystem_m |
| `_fmaf` | Core | x86_64 | strong | libsystem_m |
| `_fmal` | Core | x86_64 | strong | libsystem_m |
| `_fmod` | Core | both | strong | libsystem_m |
| `_fmodf` | Core | both | strong | libsystem_m |
| `_fmodl` | Core | x86_64 | strong | libsystem_m |
| `_fopen` | Core | both | strong | libsystem_c |
| `_fprintf` | Core | both | strong | libsystem_c |
| `_fputs` | Core, _Concurrency | both | strong | libsystem_c |
| `_fread` | Core | both | strong | libsystem_c |
| `_free` | Core, _Concurrency, _StringProcessing | both | strong | libsystem_malloc |
| `_fseek` | Core | both | strong | libsystem_c |
| `_ftell` | Core | both | strong | libsystem_c |
| `_funlockfile` | Core | both | strong | libsystem_c |
| `_fwrite` | Core | both | strong | libsystem_c |
| `_getenv` | Core, _Concurrency | both | strong | libsystem_c |
| `_getline` | Core | both | strong | libsystem_c |
| `_getpid` | Core | both | strong | libsystem_kernel |
| `_getsectiondata` | Core, _Concurrency | both | strong | libdyld, libmacho |
| `_isatty` | Core | both | strong | libsystem_c |
| `_issetugid` | Core | both | strong | libsystem_kernel |
| `_log` | Core | both | strong | libsystem_m |
| `_log10` | Core | both | strong | libsystem_m |
| `_log10f` | Core | both | strong | libsystem_m |
| `_log10l` | Core | x86_64 | strong | libsystem_m |
| `_log2` | Core | both | strong | libsystem_m |
| `_log2f` | Core | both | strong | libsystem_m |
| `_log2l` | Core | x86_64 | strong | libsystem_m |
| `_logf` | Core | both | strong | libsystem_m |
| `_logl` | Core | x86_64 | strong | libsystem_m |
| `_mach_port_deallocate` | Core | both | strong | libsystem_kernel |
| `_mach_task_self_` | Core | both | strong | libsystem_kernel |
| `_mach_thread_self` | Core | both | strong | libsystem_kernel |
| `_malloc` | Core, _Concurrency, _StringProcessing | both | strong | libsystem_malloc |
| `_malloc_default_zone` | Core | both | strong | libsystem_malloc |
| `_malloc_good_size` | Core | both | strong | libsystem_malloc |
| `_malloc_size` | Core, SwiftOnoneSupport, _Concurrency, _RegexParser, _StringProcessing, RegexBuilder, Observation | both | strong | libsystem_malloc |
| `_malloc_zone_from_ptr` | Core | both | strong | libsystem_malloc |
| `_memchr` | Core | both | strong | libsystem_platform |
| `_memcmp` | Core | both | strong | libsystem_platform |
| `_memcpy` | Core, SwiftOnoneSupport, _Concurrency, _RegexParser, _StringProcessing, RegexBuilder, Synchronization, Observation | both | strong | libsystem_platform |
| `_memmove` | Core, SwiftOnoneSupport, _Concurrency, _RegexParser, _StringProcessing, Observation | both | strong | libsystem_platform |
| `_memset` | Core, SwiftOnoneSupport | both | strong | libsystem_platform |
| `_memset_s` | _Concurrency | both | strong | libsystem_c |
| `_mmap` | Core | both | strong | libsystem_kernel |
| `_mprotect` | Core | both | strong | libsystem_kernel |
| `_nanosleep` | _Concurrency | both | strong | libsystem_c |
| `_nearbyintl` | Core | x86_64 | strong | libsystem_m |
| `_os_log_create` | Core, _Concurrency | both | strong | libsystem_trace |
| `_os_release` | _Concurrency | both | strong | libdispatch |
| `_os_signpost_enabled` | Core, _Concurrency | both | strong | libsystem_trace |
| `_os_signpost_id_generate` | Core, _Concurrency | both | strong | libsystem_trace |
| `_os_signpost_id_make_with_pointer` | _Concurrency | both | strong | libsystem_trace |
| `_os_system_version_get_current_version` | Core | both | weak | libsystem_darwin |
| `_os_unfair_lock_lock` | Core, _Concurrency, Observation | both | strong | libsystem_platform |
| `_os_unfair_lock_unlock` | Core, _Concurrency, Observation | both | strong | libsystem_platform |
| `_os_unfair_recursive_lock_lock_with_options` | _Concurrency | both | strong | libsystem_platform |
| `_os_unfair_recursive_lock_unlock` | _Concurrency | both | strong | libsystem_platform |
| `_posix_memalign` | Core | both | strong | libsystem_malloc |
| `_posix_spawn` | Core | both | strong | libsystem_kernel |
| `_pthread_get_stackaddr_np` | Core | both | strong | libsystem_pthread |
| `_pthread_get_stacksize_np` | Core | both | strong | libsystem_pthread |
| `_pthread_getspecific` | Core, _Concurrency, Observation | both | strong | libsystem_pthread |
| `_pthread_key_init_np` | Core | both | strong | libsystem_pthread |
| `_pthread_main_np` | _Concurrency | both | strong | libsystem_pthread |
| `_pthread_self` | Core | both | strong | libsystem_pthread |
| `_pthread_setspecific` | Core, _Concurrency, Observation | both | strong | libsystem_pthread |
| `_putc` | Core | both | strong | libsystem_c |
| `_qos_class_self` | _Concurrency | both | strong | libsystem_pthread |
| `_realloc` | Core | both | strong | libsystem_malloc |
| `_remainder` | Core | both | strong | libsystem_m |
| `_remainderf` | Core | both | strong | libsystem_m |
| `_remainderl` | Core | x86_64 | strong | libsystem_m |
| `_rewind` | Core | both | strong | libsystem_c |
| `_rintl` | Core | x86_64 | strong | libsystem_m |
| `_roundl` | Core | x86_64 | strong | libsystem_m |
| `_sigaction` | Core | both | strong | libsystem_c |
| `_sigaltstack` | Core | both | strong | libsystem_c |
| `_signal` | Core | both | strong | libsystem_c |
| `_sin` | Core | both | strong | libsystem_m |
| `_sinf` | Core | both | strong | libsystem_m |
| `_sinl` | Core | x86_64 | strong | libsystem_m |
| `_snprintf` | Core | both | strong | libsystem_c |
| `_sscanf` | Core | both | strong | libsystem_c |
| `_stat` | Core | arm64 | strong | libsystem_kernel |
| `_stat$INODE64` | Core | x86_64 | strong | libsystem_kernel |
| `_strchr` | Core | both | strong | libsystem_platform |
| `_strcmp` | Core, _Concurrency | both | strong | libsystem_platform |
| `_strdup` | Core | both | strong | libsystem_c |
| `_strlen` | Core, _Concurrency | both | strong | libsystem_platform |
| `_strncmp` | Core | both | strong | libsystem_platform |
| `_strncpy` | _Concurrency | both | strong | libsystem_platform |
| `_strrchr` | Core | both | strong | libsystem_c |
| `_strtod_l` | Core | both | strong | libsystem_c |
| `_strtof_l` | Core | both | strong | libsystem_c |
| `_strtol` | Core, _Concurrency | both | strong | libsystem_c |
| `_strtold_l` | Core | both | strong | libsystem_c |
| `_strtoll` | Core | both | strong | libsystem_c |
| `_task_threads` | Core | both | strong | libsystem_kernel |
| `_thread_info` | Core | both | strong | libsystem_kernel |
| `_thread_resume` | Core | both | strong | libsystem_kernel |
| `_thread_suspend` | Core | both | strong | libsystem_kernel |
| `_truncl` | Core | x86_64 | strong | libsystem_m |
| `_vfprintf` | Core, _Concurrency | both | strong | libsystem_c |
| `_vm_deallocate` | Core | both | strong | libsystem_kernel |
| `_voucher_adopt` | _Concurrency | both | strong | libdispatch |
| `_voucher_copy` | _Concurrency | both | strong | libdispatch |
| `_vsnprintf` | Core, _Concurrency | both | strong | libsystem_c |
| `_waitpid` | Core | both | strong | libsystem_c |
| `_write` | Core, _Concurrency | both | strong | libsystem_kernel |

## libobjc.A.dylib

55 names. None is missing.

| Name | Used by | Architectures | Import | Provided by |
|---|---|---|---|---|
| `_OBJC_CLASS_$_NSObject` | Core | both | strong | libobjc |
| `_OBJC_METACLASS_$_NSObject` | Core | both | strong | libobjc |
| `__objc_empty_cache` | Core, _Concurrency, _StringProcessing, Observation | both | strong | libobjc |
| `__objc_realizeClassFromSwift` | Core | both | strong | libobjc |
| `__objc_rootAutorelease` | Core | both | strong | libobjc |
| `_class_conformsToProtocol` | Core | both | strong | libobjc |
| `_class_copyIvarList` | Core | both | strong | libobjc |
| `_class_createInstance` | Core | both | strong | libobjc |
| `_class_getClassMethod` | Core | both | strong | libobjc |
| `_class_getInstanceSize` | Core | both | strong | libobjc |
| `_class_getMethodImplementation` | Core | both | strong | libobjc |
| `_class_getName` | Core | both | strong | libobjc |
| `_class_getSuperclass` | Core | both | strong | libobjc |
| `_class_isMetaClass` | Core | both | strong | libobjc |
| `_class_respondsToSelector` | Core | both | strong | libobjc |
| `_class_setSuperclass` | Core | both | strong | libobjc |
| `_ivar_getOffset` | Core | both | strong | libobjc |
| `_method_getImplementation` | Core | both | strong | libobjc |
| `_objc_addLoadImageFunc` | Core | both | strong | libobjc |
| `_objc_alloc_init` | Core | both | strong | libobjc |
| `_objc_autorelease` | Core | both | strong | libobjc |
| `_objc_autoreleasePoolPop` | Core, _Concurrency | both | strong | libobjc |
| `_objc_autoreleasePoolPush` | Core, _Concurrency | both | strong | libobjc |
| `_objc_autoreleaseReturnValue` | Core | both | strong | libobjc |
| `_objc_constructInstance` | Core | both | strong | libobjc |
| `_objc_copyWeak` | Core | both | strong | libobjc |
| `_objc_destroyWeak` | Core | both | strong | libobjc |
| `_objc_destructInstance` | Core | both | strong | libobjc |
| `_objc_getAssociatedObject` | Core | both | strong | libobjc |
| `_objc_getClass` | Core | both | strong | libobjc |
| `_objc_getProtocol` | Core | both | strong | libobjc |
| `_objc_initWeak` | Core | both | strong | libobjc |
| `_objc_loadWeakRetained` | Core | both | strong | libobjc |
| `_objc_lookUpClass` | Core | both | strong | libobjc |
| `_objc_moveWeak` | Core | both | strong | libobjc |
| `_objc_msgSend` | Core | both | strong | libobjc |
| `_objc_msgSendSuper2` | Core | both | strong | libobjc |
| `_objc_opt_self` | Core, _Concurrency, _StringProcessing, Observation | both | strong | libobjc |
| `_objc_readClassPair` | Core | both | strong | libobjc |
| `_objc_release` | Core | both | strong | libobjc |
| `_objc_retain` | Core | both | strong | libobjc |
| `_objc_retainAutoreleasedReturnValue` | Core | both | strong | libobjc |
| `_objc_setAssociatedObject` | Core | both | strong | libobjc |
| `_objc_setHook_getClass` | Core | both | strong | libobjc |
| `_objc_setHook_getImageName` | Core | both | strong | libobjc |
| `_objc_setHook_lazyClassNamer` | Core | both | strong | libobjc |
| `_objc_storeWeak` | Core | both | strong | libobjc |
| `_objc_sync_enter` | Core | both | strong | libobjc |
| `_objc_sync_exit` | Core | both | strong | libobjc |
| `_object_dispose` | Core | both | strong | libobjc |
| `_object_getClass` | Core | both | strong | libobjc |
| `_object_setClass` | Core | both | strong | libobjc |
| `_protocol_conformsToProtocol` | Core | both | strong | libobjc |
| `_protocol_getName` | Core | both | strong | libobjc |
| `_sel_getName` | Core | both | strong | libobjc |

## libc++.1.dylib

21 names. None is missing: each is in LLVM's list of libc++'s names for both architectures
(`Libraries/libcxx/lib/abi/*.abilist`), and `Tools/ci/libcxx-exports.sh` compares our libc++
with that list.

| Name | Used by | Architectures | Import | Provided by |
|---|---|---|---|---|
| `__ZNSt3__112__next_primeEm` | Core, _Concurrency | both | strong | libc++ |
| `__ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE6appendEPKc` | Core, _Concurrency | both | strong | libc++ |
| `__ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE6appendEPKcm` | Core, _Concurrency | both | strong | libc++ |
| `__ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE6appendEmc` | Core | both | strong | libc++ |
| `__ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE6assignEPKc` | Core | both | strong | libc++ |
| `__ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE6insertEmPKc` | Core, _Concurrency | both | strong | libc++ |
| `__ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE6insertEmPKcm` | Core | both | strong | libc++ |
| `__ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE7reserveEm` | Core | both | strong | libc++ |
| `__ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE9push_backEc` | Core | both | strong | libc++ |
| `__ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEEaSERKS5_` | Core | both | strong | libc++ |
| `__ZNSt3__16thread20hardware_concurrencyEv` | Core | both | strong | libc++ |
| `__ZNSt3__19to_stringEi` | Core | both | strong | libc++ |
| `__ZNSt3__19to_stringEj` | Core, _Concurrency | both | strong | libc++ |
| `__ZNSt3__19to_stringEm` | Core | both | strong | libc++ |
| `__ZNSt3__19to_stringEy` | Core, _Concurrency | both | strong | libc++ |
| `__ZNSt3__1plIcNS_11char_traitsIcEENS_9allocatorIcEEEENS_12basic_stringIT_T0_T1_EEPKS6_RKS9_` | Core | both | strong | libc++ |
| `___cxa_demangle` | Core | both | strong | libc++ |
| `___cxa_guard_acquire` | Core, _Concurrency | both | strong | libc++ |
| `___cxa_guard_release` | Core, _Concurrency | both | strong | libc++ |
| `___cxa_pure_virtual` | _Concurrency | both | strong | libdyld |
| `___gxx_personality_v0` | Core | both | strong | libc++ |

## Operators that a program may replace

4 names. They bind to whichever loaded library defines them, normally libc++abi through libc++.

| Name | Used by | Architectures | Import | Provided by |
|---|---|---|---|---|
| `__ZdlPvm` | Core, _Concurrency | both | weak | libdyld |
| `__ZdlPvmSt11align_val_t` | Core | both | weak | libdyld |
| `__Znwm` | Core, _Concurrency | both | weak | libdyld |
| `__ZnwmSt11align_val_t` | Core | both | weak | libdyld |

## More, when built with the GRAPHYX headers

Apple's private headers are in our tree and not in the public SDK, and the runtime uses more
of the system when it finds them. The 84 runtime files that the GRAPHYX headers accept on
arm64 (Swift.md, "Headers") were compiled to LLVM text and the names they declare were
compared with the tables above. These are added. All of them are in our export lists.

| Name | Provided by |
|---|---|
| `___isPlatformVersionAtLeast` | libcompiler_rt |
| `__dyld_find_pointer_hash_table_entry` | libdyld |
| `__dyld_get_shared_cache_range` | libdyld |
| `__dyld_get_swift_prespecialized_data` | libdyld |
| `__dyld_is_preoptimized_objc_image_loaded` | libdyld |
| `__objc_supportsLazyRealization` | libobjc |
| `_dispatch_async_swift_job` | libdispatch |
| `_dispatch_lock_override_end` | libdispatch |
| `_dispatch_thread_get_current_override_qos_floor` | libdispatch |
| `_dispatch_thread_override_self` | libdispatch |
| `_dyld_image_path_containing_address` | libdyld |
| `_dyld_program_sdk_at_least` | libdyld |
| `_dyld_shared_cache_some_image_overridden` | libdyld |
| `_objc_isUniquelyReferenced` | libobjc |
| `_printf` | libsystem_c |
| `_putchar` | libsystem_c |

Two more come from libc++, and both are in the same list: `__ZNSt3__113__hash_memoryEPKvm` and
`__ZNSt3__122__libcpp_verbose_abortEPKcz`. The crash record `_gCRAnnotations` comes from the
project's `libCrashReporterClient`. The 9 files that do not compile yet, all Swift files and
x86_64 are not in this comparison.

## ICU

None. Swift carries its own Unicode tables, and no library above imports a name from
`libicucore.A.dylib`.
