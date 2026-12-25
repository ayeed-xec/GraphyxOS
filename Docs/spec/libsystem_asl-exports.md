<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libsystem_asl exports

Expected symbol list for `libsystem_asl.dylib` from the pinned Apple
`syslog-406` tree (`Libraries/libsystem_asl`, APSL-2.0; ADR-141). Measured
with `llvm-nm -gUj` on the built dylib for each target; both targets export
the same **256** names. The two local patches (`0001-drop-os-activity`,
`0002-return-match-list`) remove no exported symbol, and `private_headers =
true` keeps the internal helpers the tree itself declares exported, as on
macOS.

## Exports

Both targets: `_ASL_LEVEL_TO_STRING`, `__asl_evaluate_send`, `__asl_fork_child`,
  `__asl_lib_log`, `__asl_log_args_to_xpc`, `__asl_msg_dump`,
  `__asl_mt_shim_fork_child`, `__asl_mt_shim_send_message`,
  `__asl_server_cancel_direct_watch`, `__asl_server_control_query`,
  `__asl_server_create_aux_link`, `__asl_server_match`,
  `__asl_server_message`, `__asl_server_query_2`,
  `__asl_server_register_direct_watch`, `__check_file_name`,
  `__parse_stamp_style`, `_asl_add_log_file`, `_asl_add_output`,
  `_asl_add_output_file`, `_asl_append`, `_asl_base_msg`,
  `_asl_check_option`, `_asl_client_add_output_file`,
  `_asl_client_get_control`, `_asl_client_kvdict`, `_asl_client_match`,
  `_asl_client_open`, `_asl_client_open_from_file`, `_asl_client_release`,
  `_asl_client_remove_output_file`, `_asl_client_retain`,
  `_asl_client_search`, `_asl_client_send`, `_asl_client_set_control`,
  `_asl_client_set_filter`, `_asl_client_set_output_file_filter`,
  `_asl_close`, `_asl_close_auxiliary_file`, `_asl_core_check_access`,
  `_asl_core_decode_buffer`, `_asl_core_encode_buffer`, `_asl_core_error`,
  `_asl_core_get_service_port`, `_asl_core_htonq`,
  `_asl_core_level_to_string`, `_asl_core_new_msg_id`, `_asl_core_ntohq`,
  `_asl_core_parse_time`, `_asl_core_str_match`,
  `_asl_core_str_match_c_time`, `_asl_core_str_match_char`,
  `_asl_core_str_to_size`, `_asl_core_str_to_time`,
  `_asl_core_str_to_uint32`, `_asl_core_string_hash`,
  `_asl_core_time_to_str`, `_asl_count`, `_asl_create_auxiliary_file`,
  `_asl_dst_make_current_name`, `_asl_fetch_key_val_op`, `_asl_file_close`,
  `_asl_file_compact`, `_asl_file_ctime`, `_asl_file_fetch`,
  `_asl_file_fetch_next`, `_asl_file_fetch_previous`, `_asl_file_filter`,
  `_asl_file_filter_level`, `_asl_file_list_add`, `_asl_file_list_close`,
  `_asl_file_list_match`, `_asl_file_list_match_end`,
  `_asl_file_list_match_next`, `_asl_file_list_match_start`,
  `_asl_file_match`, `_asl_file_open_read`, `_asl_file_open_write`,
  `_asl_file_read_set_position`, `_asl_file_release`, `_asl_file_retain`,
  `_asl_file_save`, `_asl_file_size`, `_asl_filesystem_path`, `_asl_format`,
  `_asl_format_message`, `_asl_free`, `_asl_get`, `_asl_get_filter`,
  `_asl_get_index`, `_asl_get_local_control`, `_asl_get_type`,
  `_asl_get_value_for_key`, `_asl_key`, `_asl_legacy1_close`,
  `_asl_legacy1_fetch`, `_asl_legacy1_match`, `_asl_legacy1_open`,
  `_asl_list_dst_files`, `_asl_list_from_string`, `_asl_list_log_files`,
  `_asl_list_src_files`, `_asl_log`, `_asl_log_auxiliary_location`,
  `_asl_log_descriptor`, `_asl_log_message`, `_asl_make_database_dir`,
  `_asl_make_timestamp`, `_asl_match`, `_asl_memory_close`,
  `_asl_memory_fetch`, `_asl_memory_match`,
  `_asl_memory_match_restricted_uuid`, `_asl_memory_open`,
  `_asl_memory_save`, `_asl_memory_statistics`, `_asl_msg_cmp`,
  `_asl_msg_cmp_list`, `_asl_msg_copy`, `_asl_msg_count`, `_asl_msg_fetch`,
  `_asl_msg_from_string`, `_asl_msg_get_val_for_key`, `_asl_msg_key`,
  `_asl_msg_list_append`, `_asl_msg_list_count`, `_asl_msg_list_from_string`,
  `_asl_msg_list_get_index`, `_asl_msg_list_insert`, `_asl_msg_list_match`,
  `_asl_msg_list_new`, `_asl_msg_list_new_count`, `_asl_msg_list_next`,
  `_asl_msg_list_prepend`, `_asl_msg_list_prev`, `_asl_msg_list_release`,
  `_asl_msg_list_remove_index`, `_asl_msg_list_reset_iteration`,
  `_asl_msg_list_retain`, `_asl_msg_list_search`,
  `_asl_msg_list_to_asl_string`, `_asl_msg_list_to_string`,
  `_asl_msg_lookup`, `_asl_msg_merge`, `_asl_msg_new`, `_asl_msg_release`,
  `_asl_msg_retain`, `_asl_msg_set_key_val`, `_asl_msg_set_key_val_op`,
  `_asl_msg_to_string`, `_asl_msg_type`, `_asl_msg_unset`,
  `_asl_msg_unset_index`, `_asl_new`, `_asl_next`, `_asl_object_append`,
  `_asl_object_count`, `_asl_object_get_key_val_op_at_index`,
  `_asl_object_get_object_at_index`, `_asl_object_get_val_op_for_key`,
  `_asl_object_match`, `_asl_object_next`, `_asl_object_prepend`,
  `_asl_object_prev`, `_asl_object_remove_object_at_index`,
  `_asl_object_search`, `_asl_object_set_iteration_index`,
  `_asl_object_set_key_val_op`, `_asl_object_unset_key`, `_asl_open`,
  `_asl_open_from_file`, `_asl_open_path`, `_asl_out_dest_for_path`,
  `_asl_out_dst_data_release`, `_asl_out_dst_data_retain`,
  `_asl_out_dst_file_create_open`, `_asl_out_dst_set_access`,
  `_asl_out_file_list_free`, `_asl_out_mkpath`, `_asl_out_module_free`,
  `_asl_out_module_init`, `_asl_out_module_init_from_file`,
  `_asl_out_module_new`, `_asl_out_module_parse_line`,
  `_asl_out_module_print`, `_asl_out_module_rule_to_string`,
  `_asl_parse_time`, `_asl_prepend`, `_asl_prev`, `_asl_release`,
  `_asl_remote_notify_name`, `_asl_remove_log_file`, `_asl_remove_output`,
  `_asl_remove_output_file`, `_asl_reset_iteration`, `_asl_retain`,
  `_asl_search`, `_asl_secure_chown_chmod_dir`, `_asl_send`, `_asl_set`,
  `_asl_set_filter`, `_asl_set_key_val_op`, `_asl_set_local_control`,
  `_asl_set_output_file_filter`, `_asl_set_query`, `_asl_store_close`,
  `_asl_store_location`, `_asl_store_match`, `_asl_store_match_next`,
  `_asl_store_match_start`, `_asl_store_match_timeout`,
  `_asl_store_max_file_size`, `_asl_store_open_aux`, `_asl_store_open_read`,
  `_asl_store_open_write`, `_asl_store_release`, `_asl_store_retain`,
  `_asl_store_save`, `_asl_store_set_flags`, `_asl_store_statistics`,
  `_asl_store_sweep_file_cache`, `_asl_string_allocated_size`,
  `_asl_string_append`, `_asl_string_append_asl_key`,
  `_asl_string_append_asl_msg`, `_asl_string_append_char_no_encoding`,
  `_asl_string_append_no_encoding`, `_asl_string_append_no_encoding_len`,
  `_asl_string_append_op`, `_asl_string_append_xml_tag`, `_asl_string_bytes`,
  `_asl_string_length`, `_asl_string_new`, `_asl_string_release`,
  `_asl_string_release_return_bytes`, `_asl_string_retain`,
  `_asl_syslog_faciliy_name_to_num`, `_asl_syslog_faciliy_num_to_name`,
  `_asl_trigger_aslmanager`, `_asl_unset`, `_asl_unset_key`, `_asl_vlog`,
  `_aslresponse_free`, `_aslresponse_next`, `_closelog`,
  `_configuration_profile_to_asl_msg`, `_explode`, `_free_string_list`,
  `_get_line_from_file`, `_next_word_from_string`, `_openlog`, `_setlogmask`,
  `_syslog`, `_syslog$DARWIN_EXTSN`, `_vsyslog`, `_xpc_object_to_asl_msg`

## Gaps

`libsystem_asl.dylib` leaves 9 symbols undefined per target
(`Manifests/known-gaps.toml`, `forge check-links`): the Mach-service creation and
privileged pipe entries the messagetracer shim needs (`_xpc_connection_create_mach_service`,
`_xpc_pipe_create`, `_xpc_pipe_invalidate`, `_xpc_pipe_routine`; libxpc),
the configuration-profile reader (`_configuration_profile_copy_property_list`;
libsystem_info), the internal-security check (`_os_variant_is_basesystem`;
libsystem_darwin), Libc's bootstrap lookup and bit-scan helper
(`_bootstrap_look_up2`, `_fls`) and the unwind resume path (`__Unwind_Resume`;
libunwind).
