<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libdispatch exports

Expected symbol list for `libdispatch.dylib` from the pinned tree
`Libraries/libdispatch` (apple-oss-distributions/libdispatch `1542.100.32`,
`Manifests/libdispatch/PROVENANCE`) built from the C sources and `src/block.cpp` of its
`libdispatch` Xcode target with the clean-room compatibility header described
in `Manifests/libdispatch/sources.md` (ADR-124, ADR-125). The list was recorded
from the built dylib with `llvm-nm -gUj` and is the contract the component test
enforces; Mach-O names carry a leading underscore. The built dylib has
**683** exports on `x86_64-graphyx` and **685** on `arm64-graphyx`
(measured with `llvm-nm -gUj`). Both targets export the **683** symbols
listed under Both targets; `__dispatch_queue_attr_concurrent` is the alias
xcodeconfig/libdispatch.aliases asks ld64 to make of `__dispatch_queue_attrs`
(ADR-178). `arm64-graphyx` additionally exports 2
arm64-only symbols (`__dispatch_host_time_mach2nano`,
`__dispatch_host_time_nano2mach`); `x86_64-graphyx` exports no x86_64-only
symbols.

The list includes the three `$ld$hide$os10.12$_dispatch_*` linker directives
the sources emit and the private `_dispatch_*` and `__OS_*` vtable symbols;
they are what this build exports and are not a stability promise for code
outside this tree. The Objective-C object model members of the
target are not built, so their symbols are absent; the missing Apple
symbols are recorded under Gap.

## Exports

Both targets:
  `$ld$hide$os10.12$_dispatch_assert_queue`
  `$ld$hide$os10.12$_dispatch_assert_queue_not`
  `$ld$hide$os10.12$_dispatch_queue_create_with_target`
  `__OS_dispatch_channel_vtable`, `__OS_dispatch_data_vtable`
  `__OS_dispatch_disk_vtable`, `__OS_dispatch_group_vtable`
  `__OS_dispatch_io_vtable`, `__OS_dispatch_mach_msg_vtable`
  `__OS_dispatch_mach_vtable`, `__OS_dispatch_operation_vtable`
  `__OS_dispatch_queue_attr_vtable`, `__OS_dispatch_queue_concurrent_vtable`
  `__OS_dispatch_queue_cooperative_vtable`
  `__OS_dispatch_queue_global_vtable`, `__OS_dispatch_queue_main_vtable`
  `__OS_dispatch_queue_mgr_vtable`, `__OS_dispatch_queue_pthread_root_vtable`
  `__OS_dispatch_queue_runloop_vtable`
  `__OS_dispatch_queue_serial_executor_vtable`
  `__OS_dispatch_queue_serial_vtable`, `__OS_dispatch_queue_vtable`
  `__OS_dispatch_semaphore_vtable`, `__OS_dispatch_source_vtable`
  `__OS_dispatch_workloop_vtable`, `__OS_os_eventlink_vtable`
  `__OS_os_workgroup_interval_vtable`, `__OS_os_workgroup_parallel_vtable`
  `__OS_os_workgroup_vtable`, `__OS_voucher_vtable`, `__dispatch_Block_copy`
  `__dispatch_abort`, `__dispatch_allocator_enumerate`
  `__dispatch_apply_invoke`, `__dispatch_apply_redirect_invoke`
  `__dispatch_autorelease_pool_pop`, `__dispatch_autorelease_pool_push`
  `__dispatch_barrier_async_detached_f`
  `__dispatch_barrier_trysync_or_async_f`
  `__dispatch_begin_NSAutoReleasePool`, `__dispatch_block_create`
  `__dispatch_block_invoke_direct`, `__dispatch_block_special_invoke`
  `__dispatch_block_sync_invoke`, `__dispatch_bug`
  `__dispatch_bug_deprecated`, `__dispatch_bug_kevent_client`
  `__dispatch_bug_kevent_vanished`, `__dispatch_bug_mach_client`
  `__dispatch_call_block_and_release`, `__dispatch_calloc`
  `__dispatch_channel_debug`, `__dispatch_channel_dispose`
  `__dispatch_channel_invoke`, `__dispatch_channel_wakeup`
  `__dispatch_channel_xref_dispose`, `__dispatch_child_of_unsafe_fork`
  `__dispatch_client_callout`, `__dispatch_client_callout2`
  `__dispatch_client_callout3`, `__dispatch_client_callout3_a`
  `__dispatch_client_callout4`, `__dispatch_consume_send_once_right`
  `__dispatch_continuation_alloc_from_heap`
  `__dispatch_continuation_cache_limit`
  `__dispatch_continuation_free_to_cache_limit`
  `__dispatch_continuation_free_to_heap`
  `__dispatch_continuation_get_function_symbol`
  `__dispatch_continuation_init_slow`, `__dispatch_continuation_pop`
  `__dispatch_continuation_vtables`
  `__dispatch_custom_workloop_overcommit_root_queue`
  `__dispatch_custom_workloop_root_queue`, `__dispatch_data_debug`
  `__dispatch_data_destructor_free`, `__dispatch_data_destructor_inline`
  `__dispatch_data_destructor_none`
  `__dispatch_data_destructor_vm_deallocate`, `__dispatch_data_dispose`
  `__dispatch_data_empty`, `__dispatch_data_format_type_base32`
  `__dispatch_data_format_type_base32hex`
  `__dispatch_data_format_type_base64`, `__dispatch_data_format_type_none`
  `__dispatch_data_format_type_utf16be`, `__dispatch_data_format_type_utf16le`
  `__dispatch_data_format_type_utf8`, `__dispatch_data_format_type_utf_any`
  `__dispatch_data_init_with_bytes`, `__dispatch_disk_dispose`
  `__dispatch_dispose`, `__dispatch_end_NSAutoReleasePool`
  `__dispatch_event_loop_atfork_child`, `__dispatch_event_loop_cancel_waiter`
  `__dispatch_event_loop_drain`, `__dispatch_event_loop_drain_timers`
  `__dispatch_event_loop_end_ownership`
  `__dispatch_event_loop_ensure_ownership`
  `__dispatch_event_loop_leave_deferred`
  `__dispatch_event_loop_leave_immediate`, `__dispatch_event_loop_merge`
  `__dispatch_event_loop_poke`, `__dispatch_event_loop_timer_arm`
  `__dispatch_event_loop_timer_delete`
  `__dispatch_event_loop_wait_for_ownership`
  `__dispatch_event_loop_wake_owner`, `__dispatch_firehose_gate_wait`
  `__dispatch_fork_becomes_unsafe_slow`, `__dispatch_free_deferred_items`
  `__dispatch_gate_broadcast_slow`, `__dispatch_get_build`
  `__dispatch_get_mach_host_port`, `__dispatch_get_main_queue_handle_4CF`
  `__dispatch_get_main_queue_port_4CF`, `__dispatch_getenv_bool`
  `__dispatch_group_create_and_enter`, `__dispatch_group_debug`
  `__dispatch_group_dispose`, `__dispatch_io_debug`, `__dispatch_io_dispose`
  `__dispatch_io_set_target_queue`, `__dispatch_iocntl`
  `__dispatch_is_fork_of_multithreaded_parent`, `__dispatch_is_multithreaded`
  `__dispatch_kevent_workqueue_init`, `__dispatch_lane_activate`
  `__dispatch_lane_class_dispose`, `__dispatch_lane_concurrent_push`
  `__dispatch_lane_dispose`, `__dispatch_lane_invoke`, `__dispatch_lane_push`
  `__dispatch_lane_resume`, `__dispatch_lane_serial_drain`
  `__dispatch_lane_set_target_queue`, `__dispatch_lane_suspend`
  `__dispatch_lane_wakeup`, `__dispatch_last_resort_autorelease_pool_pop`
  `__dispatch_last_resort_autorelease_pool_push`
  `__dispatch_libdispatch_internal_protocol_subsystem`, `__dispatch_log`
  `__dispatch_mach_activate`, `__dispatch_mach_barrier_invoke`
  `__dispatch_mach_dealloc`, `__dispatch_mach_debug`
  `__dispatch_mach_dispose`, `__dispatch_mach_hooks_install_default`
  `__dispatch_mach_invoke`, `__dispatch_mach_ipc_handoff_invoke`
  `__dispatch_mach_merge_msg`, `__dispatch_mach_msg_async_reply_invoke`
  `__dispatch_mach_msg_debug`, `__dispatch_mach_msg_dispose`
  `__dispatch_mach_msg_invoke`, `__dispatch_mach_msg_sender_is_kernel`
  `__dispatch_mach_notification_merge_evt`
  `__dispatch_mach_notification_set_armed`, `__dispatch_mach_notify_dead_name`
  `__dispatch_mach_notify_no_senders`, `__dispatch_mach_notify_port_deleted`
  `__dispatch_mach_notify_port_destroyed`, `__dispatch_mach_notify_send_once`
  `__dispatch_mach_notify_send_possible`, `__dispatch_mach_reply_merge_msg`
  `__dispatch_mach_send_barrier_drain_invoke`
  `__dispatch_mach_type_notification`, `__dispatch_mach_type_recv`
  `__dispatch_mach_type_reply`, `__dispatch_mach_type_send`
  `__dispatch_mach_wakeup`, `__dispatch_mach_xpc_hooks`
  `__dispatch_mach_xpc_hooks_default`, `__dispatch_main_heap`
  `__dispatch_main_q`, `__dispatch_main_queue_callback_4CF`
  `__dispatch_main_queue_push`, `__dispatch_main_queue_wakeup`
  `__dispatch_memory_warn`, `__dispatch_mgr_q`, `__dispatch_mgr_queue_push`
  `__dispatch_mgr_queue_wakeup`, `__dispatch_mode`, `__dispatch_object_alloc`
  `__dispatch_object_alloc_bridged`, `__dispatch_object_dealloc`
  `__dispatch_object_debug_attr`, `__dispatch_object_finalize`
  `__dispatch_once_wait`, `__dispatch_operation_debug`
  `__dispatch_operation_dispose`, `__dispatch_parse_bool`
  `__dispatch_poll_for_events_4launchd`
  `__dispatch_prohibit_transition_to_multithreaded`
  `__dispatch_pthread_root_queue_create_with_observer_hooks_4IOHID`
  `__dispatch_pthread_root_queue_dispose`, `__dispatch_queue_atfork_child`
  `__dispatch_queue_attr_concurrent`
  `__dispatch_queue_attr_to_info`, `__dispatch_queue_attrs`
  `__dispatch_queue_compute_priority_and_wlh`, `__dispatch_queue_debug`
  `__dispatch_queue_debug_attr`, `__dispatch_queue_invoke_finish`
  `__dispatch_queue_is_exclusively_owned_by_current_thread_4IOHID`
  `__dispatch_queue_serial_numbers`, `__dispatch_queue_wakeup`
  `__dispatch_queue_xref_dispose`, `__dispatch_root_queue_poke`
  `__dispatch_root_queue_poke_and_wakeup`, `__dispatch_root_queue_push`
  `__dispatch_root_queue_wakeup`, `__dispatch_root_queues`
  `__dispatch_runloop_queue_dispose`, `__dispatch_runloop_queue_wakeup`
  `__dispatch_runloop_queue_xref_dispose`
  `__dispatch_runloop_root_queue_create_4CF`
  `__dispatch_runloop_root_queue_get_port_4CF`
  `__dispatch_runloop_root_queue_perform_4CF`
  `__dispatch_runloop_root_queue_wakeup_4CF`, `__dispatch_sema4_create_slow`
  `__dispatch_sema4_dispose_slow`, `__dispatch_sema4_signal`
  `__dispatch_sema4_timedwait`, `__dispatch_sema4_wait`
  `__dispatch_semaphore_debug`, `__dispatch_semaphore_dispose`
  `__dispatch_semaphore_signal_slow`
  `__dispatch_send_consume_send_once_right`
  `__dispatch_send_mach_notify_dead_name`
  `__dispatch_send_mach_notify_no_senders`
  `__dispatch_send_mach_notify_port_deleted`
  `__dispatch_send_mach_notify_port_destroyed`
  `__dispatch_send_mach_notify_send_once`
  `__dispatch_send_mach_notify_send_possible`
  `__dispatch_send_wakeup_runloop_thread`
  `__dispatch_set_priority_and_mach_voucher_slow`
  `__dispatch_set_priority_and_voucher_slow`, `__dispatch_sigmask`
  `__dispatch_source_activate`, `__dispatch_source_dealloc`
  `__dispatch_source_debug`, `__dispatch_source_dispose`
  `__dispatch_source_invoke`, `__dispatch_source_is_timer`
  `__dispatch_source_merge_evt`, `__dispatch_source_type_after`
  `__dispatch_source_type_data_add`, `__dispatch_source_type_data_or`
  `__dispatch_source_type_data_replace`
  `__dispatch_source_type_exclaves_notification`
  `__dispatch_source_type_interval`, `__dispatch_source_type_mach_recv`
  `__dispatch_source_type_mach_send`, `__dispatch_source_type_memorypressure`
  `__dispatch_source_type_nw_channel`, `__dispatch_source_type_proc`
  `__dispatch_source_type_read`, `__dispatch_source_type_signal`
  `__dispatch_source_type_sock`, `__dispatch_source_type_timer`
  `__dispatch_source_type_timer_with_clock`, `__dispatch_source_type_vfs`
  `__dispatch_source_type_vm`, `__dispatch_source_type_vnode`
  `__dispatch_source_type_write`, `__dispatch_source_wakeup`
  `__dispatch_source_will_reenable_kevent_4NW`
  `__dispatch_source_xref_dispose`, `__dispatch_strdup_if_mutable`
  `__dispatch_sync_ipc_handoff_begin`, `__dispatch_sync_ipc_handoff_end`
  `__dispatch_temporary_resource_shortage`
  `__dispatch_thread_bound_kqwl_count`, `__dispatch_thread_event_signal_slow`
  `__dispatch_thread_event_wait_slow`
  `__dispatch_thread_main_event_signal_slow`
  `__dispatch_thread_main_event_wait_slow`, `__dispatch_time_init`
  `__dispatch_time_nanoseconds_since_epoch`, `__dispatch_timeout`
  `__dispatch_timer_unote_configure`, `__dispatch_timers_heap`
  `__dispatch_unfair_lock_lock_slow`, `__dispatch_unfair_lock_unlock_slow`
  `__dispatch_unote_create_with_fd`, `__dispatch_unote_create_with_handle`
  `__dispatch_unote_create_without_handle`, `__dispatch_unote_dealloc`
  `__dispatch_unote_register`, `__dispatch_unote_register_direct`
  `__dispatch_unote_register_muxed`, `__dispatch_unote_resume`
  `__dispatch_unote_resume_direct`, `__dispatch_unote_resume_muxed`
  `__dispatch_unote_unregister`, `__dispatch_unote_unregister_direct`
  `__dispatch_unote_unregister_muxed`, `__dispatch_unsafe_fork`
  `__dispatch_vtable_init`, `__dispatch_wait_for_enqueuer`
  `__dispatch_wait_on_address`, `__dispatch_wake_by_address`
  `__dispatch_wakeup_runloop_thread`, `__dispatch_workloop_activate`
  `__dispatch_workloop_dispose`, `__dispatch_workloop_invoke`
  `__dispatch_workloop_push`, `__dispatch_workloop_set_observer_hooks_4IOHID`
  `__dispatch_workloop_should_yield_4NW`
  `__dispatch_workloop_uses_bound_thread`, `__dispatch_workloop_wakeup`
  `__dispatch_xpc_sigterm_merge_evt`, `__dispatch_xpc_type_sigterm`
  `__dispatch_xref_dispose`, `__firehose_spi_version`
  `__firehose_task_buffer`, `__firehose_task_buffer_pred`
  `__os_eventlink_dispose`, `__os_eventlink_explicit_dispose`
  `__os_eventlink_xref_dispose`, `__os_object_alloc`
  `__os_object_alloc_bridged`, `__os_object_alloc_realized`
  `__os_object_allows_weak_reference`, `__os_object_atfork_child`
  `__os_object_atfork_parent`, `__os_object_atfork_prepare`
  `__os_object_dealloc`, `__os_object_dispose`, `__os_object_init`
  `__os_object_release`, `__os_object_release_internal`
  `__os_object_release_internal_n`, `__os_object_release_without_xref_dispose`
  `__os_object_retain`, `__os_object_retain_count`
  `__os_object_retain_internal`, `__os_object_retain_internal_n`
  `__os_object_retain_weak`, `__os_object_retain_with_resurrect`
  `__os_object_xref_dispose`, `__os_workgroup_debug`, `__os_workgroup_dispose`
  `__os_workgroup_explicit_dispose`, `__os_workgroup_explicit_xref_dispose`
  `__os_workgroup_get_backing_workinterval`, `__os_workgroup_interval_dispose`
  `__os_workgroup_interval_explicit_dispose`
  `__os_workgroup_interval_explicit_xref_dispose`
  `__os_workgroup_interval_xref_dispose`
  `__os_workgroup_join_token_tsd_cleanup`, `__os_workgroup_join_update_wg`
  `__os_workgroup_leave_update_wg`, `__os_workgroup_tsd_cleanup`
  `__os_workgroup_xref_dispose`, `__voucher_activity_debug_channel`
  `__voucher_activity_debug_channel_init`, `__voucher_atfork_child`
  `__voucher_atfork_parent`, `__voucher_atfork_prepare`
  `__voucher_create_accounting_voucher`, `__voucher_create_with_mach_msgv`
  `__voucher_create_without_importance`, `__voucher_dealloc_mach_voucher`
  `__voucher_debug`, `__voucher_default_task_mach_voucher`
  `__voucher_dispose`, `__voucher_get_mach_voucher`, `__voucher_hash`
  `__voucher_init`, `__voucher_libtrace_hooks`
  `__voucher_process_can_use_arbitrary_personas`
  `__voucher_process_can_use_arbitrary_personas_pred`
  `__voucher_task_mach_voucher`, `__voucher_task_mach_voucher_init`
  `__voucher_task_mach_voucher_pred`, `__voucher_thread_cleanup`
  `__voucher_unique_pid`, `__voucher_xref_dispose`, `__workgroup_init`
  `_dispatch_activate`, `_dispatch_after`, `_dispatch_after_f`
  `_dispatch_allocator_layout`, `_dispatch_allow_send_signals`
  `_dispatch_apply`, `_dispatch_apply_attr_destroy`
  `_dispatch_apply_attr_init`, `_dispatch_apply_attr_query`
  `_dispatch_apply_attr_set_parallelism`, `_dispatch_apply_f`
  `_dispatch_apply_with_attr`, `_dispatch_apply_with_attr_f`
  `_dispatch_assert_queue$V2`, `_dispatch_assert_queue_barrier`
  `_dispatch_assert_queue_not$V2`, `_dispatch_async`
  `_dispatch_async_and_wait`, `_dispatch_async_and_wait_f`
  `_dispatch_async_enforce_qos_class_f`, `_dispatch_async_f`
  `_dispatch_async_swift_job`, `_dispatch_atfork_child`
  `_dispatch_atfork_parent`, `_dispatch_atfork_prepare`
  `_dispatch_barrier_async`, `_dispatch_barrier_async_and_wait`
  `_dispatch_barrier_async_and_wait_f`, `_dispatch_barrier_async_f`
  `_dispatch_barrier_sync`, `_dispatch_barrier_sync_f`, `_dispatch_benchmark`
  `_dispatch_benchmark_f`, `_dispatch_block_cancel`, `_dispatch_block_create`
  `_dispatch_block_create_with_qos_class`
  `_dispatch_block_create_with_voucher`
  `_dispatch_block_create_with_voucher_and_qos_class`
  `_dispatch_block_notify`, `_dispatch_block_perform`
  `_dispatch_block_testcancel`, `_dispatch_block_wait`
  `_dispatch_channel_create`, `_dispatch_channel_drain`
  `_dispatch_channel_drain_f`, `_dispatch_channel_enqueue`
  `_dispatch_channel_foreach_work_item_peek`
  `_dispatch_channel_foreach_work_item_peek_f`, `_dispatch_channel_wakeup`
  `_dispatch_data_apply`, `_dispatch_data_apply_f`
  `_dispatch_data_copy_region`, `_dispatch_data_create`
  `_dispatch_data_create_alloc`, `_dispatch_data_create_concat`
  `_dispatch_data_create_f`, `_dispatch_data_create_map`
  `_dispatch_data_create_subrange`, `_dispatch_data_create_with_transform`
  `_dispatch_data_get_flattened_bytes_4libxpc`, `_dispatch_data_get_size`
  `_dispatch_data_make_memory_entry`, `_dispatch_debug`, `_dispatch_debugv`
  `_dispatch_get_context`, `_dispatch_get_current_queue`
  `_dispatch_get_global_queue`, `_dispatch_get_specific`
  `_dispatch_group_async`, `_dispatch_group_async_f`, `_dispatch_group_create`
  `_dispatch_group_enter`, `_dispatch_group_leave`, `_dispatch_group_notify`
  `_dispatch_group_notify_f`, `_dispatch_group_wait`, `_dispatch_io_barrier`
  `_dispatch_io_barrier_f`, `_dispatch_io_close`, `_dispatch_io_create`
  `_dispatch_io_create_f`, `_dispatch_io_create_with_io`
  `_dispatch_io_create_with_io_f`, `_dispatch_io_create_with_path`
  `_dispatch_io_create_with_path_f`, `_dispatch_io_defaults`
  `_dispatch_io_get_descriptor`, `_dispatch_io_read`, `_dispatch_io_read_f`
  `_dispatch_io_set_high_water`, `_dispatch_io_set_interval`
  `_dispatch_io_set_low_water`, `_dispatch_io_write`, `_dispatch_io_write_f`
  `_dispatch_lock_override_end`, `_dispatch_lock_override_start_with_debounce`
  `_dispatch_mach_can_handoff_4libxpc`, `_dispatch_mach_cancel`
  `_dispatch_mach_connect`, `_dispatch_mach_create`
  `_dispatch_mach_create_4libxpc`, `_dispatch_mach_create_f`
  `_dispatch_mach_get_checkin_port`, `_dispatch_mach_handoff_reply`
  `_dispatch_mach_handoff_reply_f`, `_dispatch_mach_hooks_install_4libxpc`
  `_dispatch_mach_mig_demux`, `_dispatch_mach_mig_demux_get_context`
  `_dispatch_mach_msg_create`, `_dispatch_mach_msg_get_context`
  `_dispatch_mach_msg_get_filter_policy_id`, `_dispatch_mach_msg_get_msg`
  `_dispatch_mach_notify_no_senders`, `_dispatch_mach_receive_barrier`
  `_dispatch_mach_receive_barrier_f`, `_dispatch_mach_reconnect`
  `_dispatch_mach_request_no_senders`, `_dispatch_mach_send`
  `_dispatch_mach_send_and_wait_for_reply`, `_dispatch_mach_send_barrier`
  `_dispatch_mach_send_barrier_f`, `_dispatch_mach_send_with_result`
  `_dispatch_mach_send_with_result_and_async_reply_4libxpc`
  `_dispatch_mach_send_with_result_and_wait_for_reply`
  `_dispatch_mach_set_flags`, `_dispatch_main`, `_dispatch_mig_server`
  `_dispatch_once`, `_dispatch_once_f`
  `_dispatch_pthread_root_queue_copy_current`
  `_dispatch_pthread_root_queue_create`
  `_dispatch_queue_attr_make_initially_inactive`
  `_dispatch_queue_attr_make_with_autorelease_frequency`
  `_dispatch_queue_attr_make_with_overcommit`
  `_dispatch_queue_attr_make_with_qos_class`, `_dispatch_queue_create`
  `_dispatch_queue_create_with_accounting_override_voucher`
  `_dispatch_queue_create_with_target$V2`, `_dispatch_queue_get_label`
  `_dispatch_queue_get_qos_class`, `_dispatch_queue_get_specific`
  `_dispatch_queue_offsets`, `_dispatch_queue_set_label_nocopy`
  `_dispatch_queue_set_specific`, `_dispatch_queue_set_width`
  `_dispatch_read`, `_dispatch_read_f`, `_dispatch_release`
  `_dispatch_resume`, `_dispatch_retain`, `_dispatch_semaphore_create`
  `_dispatch_semaphore_signal`, `_dispatch_semaphore_wait`
  `_dispatch_set_context`, `_dispatch_set_finalizer_f`
  `_dispatch_set_qos_class`, `_dispatch_set_qos_class_fallback`
  `_dispatch_set_qos_class_floor`, `_dispatch_set_target_queue`
  `_dispatch_source_cancel`, `_dispatch_source_cancel_and_wait`
  `_dispatch_source_create`, `_dispatch_source_get_data`
  `_dispatch_source_get_extended_data`, `_dispatch_source_get_handle`
  `_dispatch_source_get_mask`, `_dispatch_source_merge_data`
  `_dispatch_source_set_cancel_handler`
  `_dispatch_source_set_cancel_handler_f`
  `_dispatch_source_set_event_handler`, `_dispatch_source_set_event_handler_f`
  `_dispatch_source_set_mandatory_cancel_handler`
  `_dispatch_source_set_mandatory_cancel_handler_f`
  `_dispatch_source_set_registration_handler`
  `_dispatch_source_set_registration_handler_f`, `_dispatch_source_set_timer`
  `_dispatch_source_testcancel`, `_dispatch_suspend`
  `_dispatch_swift_job_should_yield`, `_dispatch_sync`, `_dispatch_sync_f`
  `_dispatch_thread_get_current_override_qos_floor`
  `_dispatch_thread_override_self`, `_dispatch_time`
  `_dispatch_time_from_nsec`, `_dispatch_time_to_nsec`
  `_dispatch_tsd_indexes`, `_dispatch_verify_current_queue_4swiftonly`
  `_dispatch_walltime`, `_dispatch_workloop_copy_current`
  `_dispatch_workloop_create`, `_dispatch_workloop_create_inactive`
  `_dispatch_workloop_is_current`
  `_dispatch_workloop_set_autorelease_frequency`
  `_dispatch_workloop_set_cpupercent`, `_dispatch_workloop_set_os_workgroup`
  `_dispatch_workloop_set_qos_class`, `_dispatch_workloop_set_qos_class_floor`
  `_dispatch_workloop_set_scheduler_priority`
  `_dispatch_workloop_set_uses_bound_thread`, `_dispatch_write`
  `_dispatch_write_f`, `_firehoseReply_server`
  `_firehoseReply_server_routine`, `_firehose_buffer_create`
  `_firehose_buffer_force_connect`, `_firehose_buffer_get_logging_prefs`
  `_firehose_buffer_ring_enqueue`, `_firehose_buffer_should_send_strings`
  `_firehose_buffer_tracepoint_reserve_slow`, `_firehose_buffer_update_limits`
  `_firehose_client_firehoseReply_subsystem`
  `_firehose_client_push_notify_async`, `_firehose_client_push_reply`
  `_firehose_send_get_logging_prefs`, `_firehose_send_push_and_wait`
  `_firehose_send_push_async`, `_firehose_send_push_notify_async`
  `_firehose_send_push_reply`, `_firehose_send_register`
  `_firehose_send_should_send_strings`, `_libdispatch_init`
  `_libdispatch_internal_protocol_server`
  `_libdispatch_internal_protocol_server_routine`
  `_mach_voucher_persona_for_originator`, `_mach_voucher_persona_self`
  `_os_eventlink_activate`, `_os_eventlink_associate`, `_os_eventlink_cancel`
  `_os_eventlink_create`, `_os_eventlink_create_remote_with_eventlink`
  `_os_eventlink_create_with_port`, `_os_eventlink_disassociate`
  `_os_eventlink_extract_remote_port`, `_os_eventlink_signal`
  `_os_eventlink_signal_and_wait`, `_os_eventlink_signal_and_wait_until`
  `_os_eventlink_wait`, `_os_eventlink_wait_until`, `_os_release`
  `_os_retain`, `_os_workgroup_attr_set_flags`
  `_os_workgroup_attr_set_interval_type`
  `_os_workgroup_attr_set_telemetry_flavor`, `_os_workgroup_cancel`
  `_os_workgroup_copy_port`, `_os_workgroup_create`
  `_os_workgroup_create_with_port`, `_os_workgroup_create_with_workgroup`
  `_os_workgroup_create_with_workload_id`
  `_os_workgroup_create_with_workload_id_and_port`
  `_os_workgroup_create_with_workload_id_and_workgroup`
  `_os_workgroup_get_working_arena`
  `_os_workgroup_interval_copy_current_4AudioToolbox`
  `_os_workgroup_interval_create`
  `_os_workgroup_interval_create_with_workload_id`
  `_os_workgroup_interval_data_set_complexity`
  `_os_workgroup_interval_data_set_flags`
  `_os_workgroup_interval_data_set_telemetry`, `_os_workgroup_interval_finish`
  `_os_workgroup_interval_start`, `_os_workgroup_interval_update`
  `_os_workgroup_join`, `_os_workgroup_join_self`, `_os_workgroup_leave`
  `_os_workgroup_leave_self`, `_os_workgroup_max_parallel_threads`
  `_os_workgroup_parallel_create`, `_os_workgroup_set_working_arena`
  `_os_workgroup_testcancel`, `_voucher_activity_create_with_data`
  `_voucher_activity_create_with_data_2`
  `_voucher_activity_create_with_location`, `_voucher_activity_flush`
  `_voucher_activity_get_logging_preferences`
  `_voucher_activity_get_logging_preferences_with_port`
  `_voucher_activity_get_metadata_buffer`, `_voucher_activity_id_allocate`
  `_voucher_activity_initialize_4libtrace`
  `_voucher_activity_should_send_strings`, `_voucher_activity_trace`
  `_voucher_activity_trace_v`, `_voucher_activity_trace_v_2`, `_voucher_adopt`
  `_voucher_copy`, `_voucher_copy_with_persona_mach_voucher`
  `_voucher_copy_with_persona_mach_voucher_and_error`
  `_voucher_copy_without_importance`, `_voucher_create_with_mach_msg`
  `_voucher_decrement_importance_count4CF`, `_voucher_get_activity_id`
  `_voucher_get_activity_id_and_creator`, `_voucher_get_current_persona`
  `_voucher_get_current_persona_originator_info`
  `_voucher_get_current_persona_proximate_info`, `_voucher_kvoucher_debug`
  `_voucher_mach_msg_adopt`, `_voucher_mach_msg_clear`
  `_voucher_mach_msg_revert`, `_voucher_mach_msg_set`
  `_voucher_process_can_use_arbitrary_personas`, `_voucher_release`
  `_voucher_replace_default_voucher`, `_voucher_retain`

arm64 only:
  `__dispatch_host_time_mach2nano`, `__dispatch_host_time_nano2mach`

## Gap

This dylib is built from the C members and `src/block.cpp` of the
`libdispatch` target (ADR-125). What is not built:

- `src/object.m`, `src/client_callout.mm`, `src/data.m`: the Objective-C
  implementation of the os_object classes and the ObjC `dispatch_data`
  support. `USE_OBJC=0` selects the C object path (`src/object.c`); the class
  symbols (`_OBJC_CLASS_$_OS_dispatch_*` and friends) and the
  `_dispatch_objc_*` helpers are absent until objc4 is built.
- Newer work-interval telemetry instance API: `_work_interval_instance_alloc`,
  `_work_interval_instance_clear`, `_work_interval_instance_finish`,
  `_work_interval_instance_free`, `_work_interval_instance_get_telemetry_data`,
  `_work_interval_instance_set_complexity`,
  `_work_interval_instance_set_deadline`, `_work_interval_instance_set_finish`,
  `_work_interval_instance_set_start`, `_work_interval_instance_start` and
  `_work_interval_instance_update` are declared by the clean-room
  `dispatch_compat.h` but supplied by libpthread only after it is re-pinned
  (gaps under provider `libpthread`).
- `src/provider.d`: the DTrace provider is compiled out
  (`DISPATCH_USE_DTRACE=0`), so no `___dtrace_*` probe symbols exist.

`forge check-links` passes on both targets: the dylib's undefined symbols are
either exported by its eight declared siblings (`libsystem_platform.dylib`,
`libsystem_pthread.dylib`, `libsystem_malloc.dylib`, `libsystem_c.dylib`,
`libsystem_kernel.dylib`, `libsystem_blocks.dylib`, `libcompiler_rt.dylib`,
`libdyld.dylib`) or are the 11 known gaps listed above.
