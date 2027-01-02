<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libxpc exports

Expected symbol list for `libxpc.dylib` from the clean-room library in
`Libraries/libxpc` (Docs/spec/libxpc.md, ADR-160). The list was recorded from
the built dylib with `llvm-nm -gUj` and is the contract the component test
enforces; Mach-O names carry a leading underscore. The built dylib has
**191** exports on `x86_64-graphyx` (measured with `llvm-nm -gUj`); both
targets export the same symbols. The library
installs at `/usr/lib/system/libxpc.dylib` under umbrella `System`; its
install name and current/compatibility versions are `pending-probe`
(libxpc has no published source; the values come from the probe in
`Tests/probes/libsystem/members`). Apple's `libxpc.tbd` (macOS 26.5)
records **798** symbols for each of its targets. The first 143 here are among
them. `_xpc_pipe_create_from_port`, `_launch_activate_socket`, `_reboot3`, the 29 names
of XPC activities and the 5 of transactions came later and are still to be compared (pending-probe).
Those name and count facts come from the symbol-name comparison
ADR-13 allows as amended (2026-12-22) and are to be rerun on the owner's
Mac; the behaviour specified in `Docs/spec/libxpc.md` comes only from its
listed Sources.

The dylib's imports are all supplied by declared
sibling libraries: the nine `LC_LOAD_DYLIB` entries are
`libsystem_platform.dylib`, `libsystem_pthread.dylib`,
`libsystem_malloc.dylib`, `libsystem_c.dylib`, `libsystem_kernel.dylib`,
`libsystem_blocks.dylib`, `libdispatch.dylib`, `libcompiler_rt.dylib` and `libdyld.dylib`
(the same list on both targets). The internal helpers the sources share
(`xpc_alloc`, `xpc_object_alloc`, `xpc_serialize` and so on) are compiled with
hidden visibility and are not exported.

## Exports

Both targets: `__libxpc_initializer`, `__vprocmgr_detach_from_console`,
  `__xpc_error_connection_interrupted`,
  `__xpc_error_connection_invalid`, `__xpc_error_key_description`,
  `__xpc_error_termination_imminent`, `__xpc_runtime_is_app_sandboxed`,
  `__xpc_type_array`, `__xpc_type_bool`, `__xpc_type_connection`,
  `__xpc_type_data`, `__xpc_type_date`, `__xpc_type_dictionary`,
  `__xpc_type_double`, `__xpc_type_endpoint`, `__xpc_type_error`,
  `__xpc_type_fd`, `__xpc_type_int64`, `__xpc_type_null`, `__xpc_type_shmem`,
  `__xpc_type_string`, `__xpc_type_uint64`, `__xpc_type_uuid`,
  `_bootstrap_check_in`, `_bootstrap_look_up`, `_bootstrap_look_up2`,
  `_bootstrap_parent`, `_bootstrap_register`, `_bootstrap_register2`,
  `_bootstrap_strerror`, `_launch_activate_socket`, `_reboot3`,
  `_vproc_swap_integer`,
  `_xpc_array_append_value`,
  `_xpc_array_apply`, `_xpc_array_create`, `_xpc_array_create_empty`,
  `_xpc_array_get_array`, `_xpc_array_get_bool`, `_xpc_array_get_count`,
  `_xpc_array_get_data`, `_xpc_array_get_date`, `_xpc_array_get_dictionary`,
  `_xpc_array_get_double`, `_xpc_array_get_int64`, `_xpc_array_get_string`,
  `_xpc_array_get_uint64`, `_xpc_array_get_uuid`, `_xpc_array_get_value`,
  `_xpc_array_set_bool`, `_xpc_array_set_data`, `_xpc_array_set_date`,
  `_xpc_array_set_double`, `_xpc_array_set_int64`, `_xpc_array_set_string`,
  `_xpc_array_set_uint64`, `_xpc_array_set_uuid`, `_xpc_array_set_value`,
  `_xpc_atfork_child`, `_xpc_atfork_parent`, `_xpc_atfork_prepare`,
  `_xpc_bool_create`, `_xpc_bool_get_value`, `_xpc_connection_activate`,
  `_xpc_connection_cancel`, `_xpc_connection_copy_invalidation_reason`,
  `_xpc_connection_create`, `_xpc_connection_create_from_endpoint`,
  `_xpc_connection_create_mach_service`, `_xpc_connection_get_context`,
  `_xpc_connection_get_egid`, `_xpc_connection_get_euid`,
  `_xpc_connection_get_name`, `_xpc_connection_get_pid`,
  `_xpc_connection_resume`, `_xpc_connection_send_barrier`,
  `_xpc_connection_send_message`, `_xpc_connection_send_message_with_reply`,
  `_xpc_connection_send_message_with_reply_sync`,
  `_xpc_connection_set_context`, `_xpc_connection_set_event_handler`,
  `_xpc_connection_set_finalizer_f`, `_xpc_connection_set_target_queue`,
  `_xpc_connection_suspend`, `_xpc_copy`, `_xpc_copy_description`,
  `_xpc_create_from_plist`, `_xpc_data_create`, `_xpc_data_get_bytes`,
  `_xpc_data_get_bytes_ptr`, `_xpc_data_get_length`, `_xpc_date_create`,
  `_xpc_date_create_from_current`, `_xpc_date_get_value`,
  `_xpc_dictionary_apply`, `_xpc_dictionary_create`,
  `_xpc_dictionary_create_reply`, `_xpc_dictionary_get_array`,
  `_xpc_dictionary_get_bool`, `_xpc_dictionary_get_count`,
  `_xpc_dictionary_get_data`, `_xpc_dictionary_get_date`,
  `_xpc_dictionary_get_dictionary`, `_xpc_dictionary_get_double`,
  `_xpc_dictionary_get_int64`, `_xpc_dictionary_get_remote_connection`,
  `_xpc_dictionary_get_string`, `_xpc_dictionary_get_uint64`,
  `_xpc_dictionary_get_uuid`, `_xpc_dictionary_get_value`,
  `_xpc_dictionary_set_bool`, `_xpc_dictionary_set_connection`,
  `_xpc_dictionary_set_data`, `_xpc_dictionary_set_date`,
  `_xpc_dictionary_set_double`, `_xpc_dictionary_set_int64`,
  `_xpc_dictionary_set_string`, `_xpc_dictionary_set_uint64`,
  `_xpc_dictionary_set_uuid`, `_xpc_dictionary_set_value`,
  `_xpc_double_create`, `_xpc_double_get_value`, `_xpc_endpoint_create`,
  `_xpc_equal`, `_xpc_get_type`, `_xpc_hash`, `_xpc_int64_create`,
  `_xpc_int64_get_value`, `_xpc_main`, `_xpc_null_create`, `_xpc_pipe_create`,
  `_xpc_pipe_create_from_port`,
  `_xpc_pipe_invalidate`, `_xpc_pipe_routine`, `_xpc_release`, `_xpc_retain`,
  `_xpc_string_create`, `_xpc_string_create_with_format`,
  `_xpc_string_create_with_format_and_arguments`, `_xpc_string_get_length`,
  `_xpc_string_get_string_ptr`, `_xpc_type_get_name`, `_xpc_uint64_create`,
  `_xpc_uint64_get_value`, `_xpc_uuid_create`, `_xpc_uuid_get_bytes`

XPC activities (`<xpc/activity.h>`), both targets:
  `_XPC_ACTIVITY_ALLOW_BATTERY`, `_XPC_ACTIVITY_CHECK_IN`,
  `_XPC_ACTIVITY_DELAY`, `_XPC_ACTIVITY_GRACE_PERIOD`,
  `_XPC_ACTIVITY_INTERVAL`, `_XPC_ACTIVITY_INTERVAL_15_MIN`,
  `_XPC_ACTIVITY_INTERVAL_1_DAY`, `_XPC_ACTIVITY_INTERVAL_1_HOUR`,
  `_XPC_ACTIVITY_INTERVAL_1_MIN`, `_XPC_ACTIVITY_INTERVAL_30_MIN`,
  `_XPC_ACTIVITY_INTERVAL_4_HOURS`, `_XPC_ACTIVITY_INTERVAL_5_MIN`,
  `_XPC_ACTIVITY_INTERVAL_7_DAYS`, `_XPC_ACTIVITY_INTERVAL_8_HOURS`,
  `_XPC_ACTIVITY_PREVENT_DEVICE_SLEEP`, `_XPC_ACTIVITY_PRIORITY`,
  `_XPC_ACTIVITY_PRIORITY_MAINTENANCE`, `_XPC_ACTIVITY_PRIORITY_UTILITY`,
  `_XPC_ACTIVITY_REPEATING`, `_XPC_ACTIVITY_REQUIRE_BATTERY_LEVEL`,
  `_XPC_ACTIVITY_REQUIRE_HDD_SPINNING`, `_XPC_ACTIVITY_REQUIRE_SCREEN_SLEEP`,
  `_xpc_activity_copy_criteria`, `_xpc_activity_get_state`,
  `_xpc_activity_register`, `_xpc_activity_set_criteria`,
  `_xpc_activity_set_state`, `_xpc_activity_should_defer`,
  `_xpc_activity_unregister`

Event streams (`<xpc/events.h>`, and the publisher in `<xpc/private.h>`), both targets:
  `_xpc_event_publisher_activate`,
  `_xpc_event_publisher_create`,
  `_xpc_event_publisher_fire`,
  `_xpc_event_publisher_fire_noboost`,
  `_xpc_event_publisher_get_subscriber_asid`,
  `_xpc_event_publisher_get_subscriber_uid`,
  `_xpc_event_publisher_set_error_handler`,
  `_xpc_event_publisher_set_handler`,
  `_xpc_event_publisher_set_throttling`,
  `_xpc_set_event`,
  `_xpc_set_event_stream_handler`

Transactions (`<xpc/transaction.h>`, `<os/transaction_private.h>`), both targets:
  `_os_transaction_copy_description`, `_os_transaction_create`,
  `_xpc_transaction_begin`, `_xpc_transaction_end`,
  `_xpc_transaction_exit_clean`

## Gap

Apple's `libxpc.tbd` (macOS 26.5) lists 798 symbols on every target; this
dylib does not export 642 of them, in these families (the survey counts
below total 675: `_xpc_type_fd`, `_xpc_type_shmem` and the 17 names of ADR-184 are exported
since, as are `__vprocmgr_detach_from_console`, `_launch_activate_socket` and `_reboot3`,
and the 11 names of event streams):

- `xpc_endpoint_compare` and 15 further names with no allowed source for
  their behaviour, removed from the export list in ADR-158:
  `_xpc_type_pointer`, `xpc_array_apply_f`, `xpc_array_get_pointer`,
  `xpc_array_set_pointer`, `xpc_copy_clean_description`,
  `xpc_copy_short_description`, `xpc_data_get_inline_max`,
  `xpc_dictionary_apply_f`, `xpc_dictionary_get_connection`,
  `xpc_dictionary_get_pointer`, `xpc_dictionary_send_reply`,
  `xpc_dictionary_set_pointer`, `xpc_pointer_create`, `xpc_pointer_get_value`
  and `xpc_string_create_no_copy`. The type and error tokens
  (`_xpc_type_*`, `_xpc_error_*`) that remain exported, including
  `_xpc_type_fd` and `_xpc_type_shmem` (added for libsystem_asl), are
  sourced from Apple's public XPC documentation pages for the matching
  `XPC_TYPE_*` (`XPC_TYPE_FD`, `XPC_TYPE_SHMEM`) and `XPC_ERROR_*` macros
  (`Docs/spec/libxpc.md`, D5).
- launchd and bootstrap protocol helpers carried in Apple's libxpc (136
  `launch_*`, `launchd_*`, `bootstrap_*`, `os_transaction_*`, `vproc_*` and
  `reboot*` entries, plus 49 `_vproc*`/`_launch*`/`_spawn*`/`amfi*` private
  entries): launchd's own ABI, not the XPC API. The bootstrap calls,
  `launch_activate_socket` (`Docs/spec/launchd.md`, Sockets), `reboot3` (the same, Shutdown), `vproc_swap_integer` and `_vprocmgr_detach_from_console` are provided
  (`Docs/spec/libxpc.md`, Bootstrap).
- 73 `XPC_ACTIVITY_*` keys and 20 `xpc_activity_*` functions, of which the 22
  constants and 7 functions that Apple documents are exported since ADR-426.
  The other 64 have no allowed source.
- 84 extensions of the implemented object and connection types that need
  launchd, entitlements or Mach rights the clean-room wire format does not
  carry: named listeners (`xpc_connection_create_listener`, 9 more), audit tokens and entitlements on
  connections, file descriptors and send rights in arrays and dictionaries,
  transactions and bundle identifiers.
- 57 private `_xpc_*` / `__xpc_*` exports: Apple-internal helpers.
- 63 other subsystems: `xpc_binprefs_*`, `xpc_atfork_*`, `xpc_coalition_*`
  and `XPC_COALITION_INFO_KEY_*`, `xpc_event_publisher_*`, shared memory,
  bundle domains and `xpc_get_*` service lookups.
- 73 other `xpc_*` functions: plist/CE/format-based creation (`xpc_create_*`),
  NSXPC bridges, impersonation, service and pointer/description helpers.
- 28 `xpc_service_*` and 18 `xpc_bundle_*` / `xpc_add_bundle*`: the launchd
  service and bundle classes.
- 19 session (`xpc_session_*`), 17 pipe (`xpc_pipe_*`), 12 file transfer
  (`xpc_file_transfer_*`) and 7 rich-error / code-signing entries.
- 9 miscellaneous version helpers and constants.

The family counts above total 666 of the 675 gaps; the remaining 9 names were
not classified in this survey and are to be listed when the name record is
rerun under ADR-13. Every other symbol in the tbd is exported. The complete
behaviour of the implemented subset is in `Docs/spec/libxpc.md`.
