<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# IOKit.framework exports

Expected symbols of `IOKit.framework`, built by forge from Apple's `IOKitUser-100231.120.3`
(`Manifests/IOKit/sources.md`). The install name is
`/System/Library/Frameworks/IOKit.framework/Versions/A/IOKit`, current version `275.0.0`, compatibility
version `1.0.0`. The library exports **557** symbols on `x86_64-graphyx` and **558** on
`arm64-graphyx`. `Tests/userland/IOKit` compares both lists with the built library.

Apple's project has no list of exports, so every name that its files do not hide is one. Whether macOS 26.5
has the same names is not verified: the comparison needs a Mac (ADR-13).

## Exports

The core, from Apple's files:

`_IOBSDNameMatching`, `_IOCFSerialize`, `_IOCFURLWriteDataAndPropertiesToResource`,
`_IOCFUnserialize`, `_IOCFUnserializeBinary`, `_IOCFUnserializeWithSize`, `_IOCFUnserializeparse`,
`_IOCatalogueGetData`, `_IOCatalogueModuleLoaded`, `_IOCatalogueReset`, `_IOCatalogueSendData`,
`_IOCatalogueTerminate`, `_IOCatlogueGetGenCount`, `_IOCircularDataQueueCopyCurrent`,
`_IOCircularDataQueueCopyLatest`, `_IOCircularDataQueueCopyNext`,
`_IOCircularDataQueueCopyPrevious`, `_IOCircularDataQueueCreateWithConnection`,
`_IOCircularDataQueueDestroy`, `_IOCircularDataQueueEnqueue`, `_IOCircularDataQueueGetCurrent`,
`_IOCircularDataQueueGetLatest`, `_IOCircularDataQueueGetNext`, `_IOCircularDataQueueGetPrevious`,
`_IOCircularDataQueueIsCurrentDataValid`, `_IOCircularDataQueueSetCursorLatest`,
`_IOCloseConnection`, `_IOCompatibiltyNumber`, `_IOConnectAddClient`, `_IOConnectAddRef`,
`_IOConnectCallAsyncMethod`, `_IOConnectCallAsyncScalarMethod`, `_IOConnectCallAsyncStructMethod`,
`_IOConnectCallMethod`, `_IOConnectCallScalarMethod`, `_IOConnectCallStructMethod`,
`_IOConnectGetService`, `_IOConnectMapMemory`, `_IOConnectMapMemory64`, `_IOConnectRelease`,
`_IOConnectSetCFProperties`, `_IOConnectSetCFProperty`, `_IOConnectSetNotificationPort`,
`_IOConnectTrap0`, `_IOConnectTrap1`, `_IOConnectTrap2`, `_IOConnectTrap3`, `_IOConnectTrap4`,
`_IOConnectTrap5`, `_IOConnectTrap6`, `_IOConnectUnmapMemory`, `_IOConnectUnmapMemory64`,
`_IOCreateReceivePort`, `_IODataQueueAllocateNotificationPort`, `_IODataQueueDataAvailable`,
`_IODataQueueDequeue`, `_IODataQueueEnqueue`, `_IODataQueuePeek`, `_IODataQueueSetNotificationPort`,
`_IODataQueueWaitForAvailableData`, `_IODispatchCalloutFromCFMessage`,
`_IODispatchCalloutFromMessage`, `_IOInitContainerClasses`, `_IOIteratorIsValid`, `_IOIteratorNext`,
`_IOIteratorReset`, `_IOKitGetBusyState`, `_IOKitWaitQuiet`, `_IOKitWaitQuietWithOptions`,
`_IOMainPort`, `_IOMasterPort`, `_IONotificationPortCreate`, `_IONotificationPortDestroy`,
`_IONotificationPortGetMachPort`, `_IONotificationPortGetRunLoopSource`,
`_IONotificationPortSetDispatchQueue`, `_IONotificationPortSetImportanceReceiver`,
`_IOObjectConformsTo`, `_IOObjectCopyBundleIdentifierForClass`, `_IOObjectCopyClass`,
`_IOObjectCopySuperclassForClass`, `_IOObjectGetClass`, `_IOObjectGetKernelRetainCount`,
`_IOObjectGetRetainCount`, `_IOObjectGetUserRetainCount`, `_IOObjectIsEqualTo`, `_IOObjectRelease`,
`_IOObjectRetain`, `_IOOpenConnection`, `_IOOpenFirmwarePathMatching`, `_IORegisterClient`,
`_IORegistryCreateEnumerator`, `_IORegistryCreateIterator`, `_IORegistryDisposeEnumerator`,
`_IORegistryEntryCopyFromPath`, `_IORegistryEntryCopyPath`, `_IORegistryEntryCreateCFProperties`,
`_IORegistryEntryCreateCFProperty`, `_IORegistryEntryCreateIterator`, `_IORegistryEntryFromPath`,
`_IORegistryEntryGetChildEntry`, `_IORegistryEntryGetChildIterator`,
`_IORegistryEntryGetLocationInPlane`, `_IORegistryEntryGetName`, `_IORegistryEntryGetNameInPlane`,
`_IORegistryEntryGetParentEntry`, `_IORegistryEntryGetParentIterator`, `_IORegistryEntryGetPath`,
`_IORegistryEntryGetProperty`, `_IORegistryEntryGetRegistryEntryID`, `_IORegistryEntryIDMatching`,
`_IORegistryEntryInPlane`, `_IORegistryEntrySearchCFProperty`, `_IORegistryEntrySetCFProperties`,
`_IORegistryEntrySetCFProperty`, `_IORegistryEnumeratorNextConforming`,
`_IORegistryEnumeratorReset`, `_IORegistryGetRootEntry`, `_IORegistryIteratorEnterEntry`,
`_IORegistryIteratorExitEntry`, `_IOServiceAddInterestNotification`,
`_IOServiceAddMatchingNotification`, `_IOServiceAddNotification`, `_IOServiceAuthorize`,
`_IOServiceClose`, `_IOServiceCopySystemStateNotificationService`, `_IOServiceGetBusyState`,
`_IOServiceGetBusyStateAndTime`, `_IOServiceGetMatchingService`, `_IOServiceGetMatchingServices`,
`_IOServiceGetState`, `_IOServiceMatchPropertyTable`, `_IOServiceMatching`,
`_IOServiceNameMatching`, `_IOServiceOFPathToBSDName`, `_IOServiceOpen`, `_IOServiceRequestProbe`,
`_IOServiceStateNotificationItemCopy`, `_IOServiceStateNotificationItemCreate`,
`_IOServiceStateNotificationItemSet`, `_IOServiceWaitQuiet`, `_IOSetNotificationPort`,
`_IOURLCreateDataAndPropertiesFromResource`, `_IOURLCreatePropertyFromResource`,
`_OSGetNotificationFromMessage`, `__IODataQueueDequeue`, `__IODataQueueEnqueueWithReadCallback`,
`__IODataQueueEnqueueWithReadCallbackOptions`, `__IODataQueuePeek`,
`__IODataQueueSendDataAvailableNotification`, `__IODispatchCalloutWithDispatch`,
`__IOObjectConformsTo`, `__IOObjectCopyClass`, `__IOObjectGetClass`, `__IOReadBytesFromFile`,
`__IOServiceGetAuthorizationID`, `__IOServiceSetAuthorizationID`, `__IOWriteBytesToFile`,
`___IODataQueueDequeue`, `___IODataQueuePeek`, `_ev_try_lock`, `_ev_unlock`,
`_gIOKitLibSerializeOptions`, `_gIOKitLibServerVersion`, `_iokit_user_client_trap`,
`_kIOMainPortDefault`, `_kIOMasterPortDefault`, `_previouslySerialized`,
`_recordObjectInIDRefDictionary`

Power and the platform, from Apple's files:

`_IOAllowPowerChange`, `_IOAuthenticatedRestartSupported`, `_IOCancelPowerChange`, `_IOCopyModel`,
`_IOCopySystemLoadAdvisoryDetailed`, `_IODeregisterApp`, `_IODeregisterForRemoteSystemPower`,
`_IODeregisterForSystemPower`, `_IOGetSystemLoadAdvisory`, `_IONoteToSelfSupported`,
`_IOPMActivateSystemPowerSettings`, `_IOPMAllowRemotePowerChange`, `_IOPMAllowsBackgroundTask`,
`_IOPMAllowsPushServiceTask`, `_IOPMAssertionCopyProperties`, `_IOPMAssertionCreate`,
`_IOPMAssertionCreateWithAutoTimeout`, `_IOPMAssertionCreateWithDescription`,
`_IOPMAssertionCreateWithName`, `_IOPMAssertionCreateWithProperties`,
`_IOPMAssertionCreateWithResourceList`, `_IOPMAssertionDeclareNotificationEvent`,
`_IOPMAssertionDeclareSystemActivity`, `_IOPMAssertionDeclareSystemActivityWithProperties`,
`_IOPMAssertionDeclareUserActivity`, `_IOPMAssertionNotify`, `_IOPMAssertionRelease`,
`_IOPMAssertionRetain`, `_IOPMAssertionSetBTCollection`, `_IOPMAssertionSetProcessState`,
`_IOPMAssertionSetProperty`, `_IOPMAssertionSetTimeout`, `_IOPMCancelAllRepeatingPowerEvents`,
`_IOPMCancelAllScheduledPowerEvents`, `_IOPMCancelScheduledPowerEvent`,
`_IOPMChangeSystemActivityAssertionBehavior`, `_IOPMClaimSystemWakeEvent`,
`_IOPMConnectionAcknowledgeEvent`, `_IOPMConnectionAcknowledgeEventWithOptions`,
`_IOPMConnectionCreate`, `_IOPMConnectionGetSystemCapabilities`, `_IOPMConnectionRelease`,
`_IOPMConnectionScheduleWithRunLoop`, `_IOPMConnectionSetDispatchQueue`,
`_IOPMConnectionSetNotification`, `_IOPMConnectionUnscheduleFromRunLoop`,
`_IOPMCopyActiveAsyncAssertionsByProcess`, `_IOPMCopyActivePMPreferences`,
`_IOPMCopyAssertionActivityAggregate`, `_IOPMCopyAssertionActivityAggregateWithAllocator`,
`_IOPMCopyAssertionActivityLog`, `_IOPMCopyAssertionActivityLogWithAllocator`,
`_IOPMCopyAssertionActivityUpdate`, `_IOPMCopyAssertionActivityUpdateWithAllocator`,
`_IOPMCopyAssertionActivityUpdateWithCallback`, `_IOPMCopyAssertionsByProcess`,
`_IOPMCopyAssertionsByProcessWithAllocator`, `_IOPMCopyAssertionsByType`,
`_IOPMCopyAssertionsStatus`, `_IOPMCopyBatteryInfo`, `_IOPMCopyCPUPowerStatus`,
`_IOPMCopyConnectionStatus`, `_IOPMCopyDefaultPreferences`, `_IOPMCopyDeviceRestartPreventers`,
`_IOPMCopyFromPrefs`, `_IOPMCopyHIDPostEventHistory`, `_IOPMCopyInactiveAssertionsByProcess`,
`_IOPMCopyPMPreferences`, `_IOPMCopyPMSetting`, `_IOPMCopyPowerHistory`,
`_IOPMCopyPowerHistoryDetailed`, `_IOPMCopyPowerStateInfo`, `_IOPMCopyPreferencesOnFile`,
`_IOPMCopyRepeatingPowerEvents`, `_IOPMCopyScheduledPowerEvents`, `_IOPMCopySleepPreventersList`,
`_IOPMCopySleepPreventersListWithID`, `_IOPMCopySleepWakeFailure`, `_IOPMCopySystemPowerSettings`,
`_IOPMCopyUPSShutdownLevels`, `_IOPMCopyUserActivityLevelDescription`, `_IOPMCtlAssertionType`,
`_IOPMDeclareNetworkClientActivity`, `_IOPMDisableAsyncAssertions`, `_IOPMEnableAsyncAssertions`,
`_IOPMFeatureIsAvailable`, `_IOPMFeatureIsAvailableWithSupportedTable`, `_IOPMFindPowerManagement`,
`_IOPMGetActivePushConnectionState`, `_IOPMGetAggressiveness`, `_IOPMGetCapabilitiesDescription`,
`_IOPMGetCurrentAsycnRemoteAssertion`, `_IOPMGetCurrentAsyncActiveAssertions`,
`_IOPMGetCurrentAsyncInactiveAssertions`, `_IOPMGetCurrentAsyncReleasedAssertions`,
`_IOPMGetCurrentAsyncTimedAssertions`, `_IOPMGetDarkWakeThermalEmergencyCount`,
`_IOPMGetLastWakeTime`, `_IOPMGetPerformanceWarningLevel`, `_IOPMGetSleepServicesActive`,
`_IOPMGetThermalWarningLevel`, `_IOPMGetUUID`, `_IOPMGetUserActivityLevel`, `_IOPMGetValueInt`,
`_IOPMIsADarkWake`, `_IOPMIsASilentWake`, `_IOPMIsASleep`, `_IOPMIsAUserWake`,
`_IOPMLogWakeProgress`, `_IOPMPerformBlockWithAssertion`, `_IOPMRegisterForRemoteSystemPower`,
`_IOPMRegisterPrefsChangeNotification`, `_IOPMRemoveIrrelevantProperties`, `_IOPMRequestSysWake`,
`_IOPMRevertPMPreferences`, `_IOPMScheduleAssertionExceptionNotification`,
`_IOPMSchedulePowerEvent`, `_IOPMScheduleRepeatingPowerEvent`,
`_IOPMScheduleUserActiveChangedNotification`, `_IOPMScheduleUserActivityLevelNotification`,
`_IOPMScheduleUserActivityLevelNotificationWithTimeout`, `_IOPMSetActivePushConnectionState`,
`_IOPMSetAggressiveness`, `_IOPMSetAssertionActivityAggregate`, `_IOPMSetAssertionActivityLog`,
`_IOPMSetAssertionExceptionLimits`, `_IOPMSetBTWakeInterval`, `_IOPMSetDWLingerInterval`,
`_IOPMSetDebugFlags`, `_IOPMSetPMPreference`, `_IOPMSetPMPreferences`, `_IOPMSetReservePowerMode`,
`_IOPMSetSleepServicesWakeTimeCap`, `_IOPMSetSystemPowerSetting`, `_IOPMSetUPSShutdownLevels`,
`_IOPMSetUserActivityIdleTimeout`, `_IOPMSetValueInt`, `_IOPMSleepEnabled`, `_IOPMSleepSystem`,
`_IOPMSleepSystemWithOptions`, `_IOPMSleepWakeCopyUUID`, `_IOPMSleepWakeSetUUID`,
`_IOPMUnregisterExceptionNotification`, `_IOPMUnregisterNotification`,
`_IOPMUnregisterPrefsChangeNotification`, `_IOPMUserIsActive`, `_IOPMUsingDefaultPreferences`,
`_IOPMWriteToPrefs`, `_IOPSAccCreateAttachNotification`, `_IOPSAccCreateLimitedPowerNotification`,
`_IOPSAccNotificationCreateRunLoopSource`, `_IOPSCopyExternalPowerAdapterDetails`,
`_IOPSCopyInternalBatteriesArray`, `_IOPSCopyPowerSourcesByType`, `_IOPSCopyPowerSourcesInfo`,
`_IOPSCopyPowerSourcesList`, `_IOPSCopyUPSArray`, `_IOPSCreateLimitedPowerNotification`,
`_IOPSCreatePowerSource`, `_IOPSDrawingUnlimitedPower`, `_IOPSGetActiveBattery`,
`_IOPSGetActiveUPS`, `_IOPSGetBatteryWarningLevel`, `_IOPSGetPowerSourceDescription`,
`_IOPSGetProvidingPowerSourceType`, `_IOPSGetSupportedPowerSources`,
`_IOPSGetTimeRemainingEstimate`, `_IOPSNotificationCreateRunLoopSource`,
`_IOPSPowerSourceSupported`, `_IOPSReleasePowerSource`, `_IOPSRequestBatteryUpdate`,
`_IOPSSetPowerSourceDetails`, `_IOPlatformCopyFeatureActive`, `_IOPlatformCopyFeatureDefault`,
`_IOPlatformGetDeviceColor`, `_IORegisterApp`, `_IORegisterForSystemPower`, `_IOSMCKeyProxyPresent`,
`__copySleepPreventersList`, `__getPSDispatchQueue`, `__io_kSCCompAnyRegex`,
`__io_kSCDynamicStoreDomainState`, `__pm_connect`, `__pm_disconnect`, `__releaseAsycnAssertion`,
`__systemPowerCallback`, `_activateAsyncAssertion`, `_activeAssertions`,
`_assertion_timer_suspended`, `_checkFeatureEnabled`, `_clearAssertionLogBuffer`,
`_comparePrefsToDefaults`, `_convertCFNumberToCFStringRef`, `_copyPreferencesForSrc`,
`_createAsyncAssertion`, `_decodeIOPMUserIsActive`, `_defaultSettings`,
`_evaluateAssertionCategoryPolicies`, `_fetchAssertionCategoryPolicies`, `_gAssertionPolicyActive`,
`_gAsyncMode`, `_gAsyncModeDisableOverride`, `_gAsyncModeSetupDone`,
`_gCurrentRemoteAssertionIsCoalesced`, `_gIOPMUserIsActive`, `_getGenericPrefsPath`,
`_getHostPrefsPath`, `_getMonotonicTime`, `_getPMQueue`, `_getPolicyTimeout`,
`_getTimeoutForAssertionCategory`, `_getUserActiveValidDict`, `_handleAssertionLevel`,
`_handleAssertionTimeout`, `_handleAsyncAssertionDisableOverride`, `_initialSetup`,
`_insertIntoTimedList`, `_isA_GenericPref`, `_logAsyncAssertionActivity`,
`_multipleActiveAssertionsExist`, `_offloadAssertions`, `_processAssertionTimeout`,
`_processAssertionUpdateActivity`, `_processCheckAssertionsMsg`, `_processCurrentActiveAssertions`,
`_processRemoteMsg`, `_processUserActivityMsg`, `_registerForAssertionPolicy`,
`_releaseAsyncAssertion`, `_removeFromTimedList`, `_sendAsyncAssertionMsg`, `_sendAsyncReleaseMsg`,
`_sendUserActivityMsg`, `_setAsyncAssertionProperties`, `_setDispatchQueue`,
`_setPreferencesForSrc`, `_setupLogging`, `_undoCategoryPolicyTimers`

The calls into the kernel, made by `mig`:

`_io_catalog_get_data`, `_io_catalog_get_gen_count`, `_io_catalog_module_loaded`,
`_io_catalog_reset`, `_io_catalog_send_data`, `_io_catalog_terminate`, `_io_connect_add_client`,
`_io_connect_async_method`, `_io_connect_get_notification_semaphore`, `_io_connect_get_service`,
`_io_connect_map_memory_into_task`, `_io_connect_map_shared_memory`, `_io_connect_method`,
`_io_connect_method_var_output`, `_io_connect_set_notification_port`, `_io_connect_set_properties`,
`_io_connect_unmap_memory_from_task`, `_io_device_tree_entry_exists_with_name`,
`_io_iterator_is_valid`, `_io_iterator_next`, `_io_iterator_reset`, `_io_object_conforms_to`,
`_io_object_get_bundle_identifier`, `_io_object_get_class`, `_io_object_get_retain_count`,
`_io_object_get_superclass`, `_io_registry_create_iterator`, `_io_registry_entry_create_iterator`,
`_io_registry_entry_from_path`, `_io_registry_entry_from_path_ool`,
`_io_registry_entry_get_child_iterator`, `_io_registry_entry_get_location_in_plane`,
`_io_registry_entry_get_name`, `_io_registry_entry_get_name_in_plane`,
`_io_registry_entry_get_parent_iterator`, `_io_registry_entry_get_path`,
`_io_registry_entry_get_path_ool`, `_io_registry_entry_get_properties`,
`_io_registry_entry_get_properties_bin`, `_io_registry_entry_get_properties_bin_buf`,
`_io_registry_entry_get_property`, `_io_registry_entry_get_property_bin`,
`_io_registry_entry_get_property_bin_buf`, `_io_registry_entry_get_property_bytes`,
`_io_registry_entry_get_property_recursively`, `_io_registry_entry_get_registry_entry_id`,
`_io_registry_entry_in_plane`, `_io_registry_entry_set_properties`, `_io_registry_get_root_entry`,
`_io_registry_iterator_enter_entry`, `_io_registry_iterator_exit_entry`, `_io_server_version`,
`_io_service_add_interest_notification`, `_io_service_add_notification`,
`_io_service_add_notification_bin`, `_io_service_add_notification_ool`, `_io_service_close`,
`_io_service_get_authorization_id`, `_io_service_get_busy_state`,
`_io_service_get_matching_service`, `_io_service_get_matching_service_bin`,
`_io_service_get_matching_service_ool`, `_io_service_get_matching_services`,
`_io_service_get_matching_services_bin`, `_io_service_get_matching_services_ool`,
`_io_service_get_state`, `_io_service_match_property_table`, `_io_service_match_property_table_bin`,
`_io_service_match_property_table_ool`, `_io_service_open_extended`, `_io_service_request_probe`,
`_io_service_set_authorization_id`, `_io_service_wait_quiet`, `_io_service_wait_quiet_with_options`

The requests to `powerd`, made by `mig`:

`_io_pm_assertion_activity_aggregate`, `_io_pm_assertion_activity_log`,
`_io_pm_assertion_copy_details`, `_io_pm_assertion_create`, `_io_pm_assertion_notify`,
`_io_pm_assertion_retain_release`, `_io_pm_assertion_set_properties`, `_io_pm_cancel_repeat_events`,
`_io_pm_change_sa_assertion_behavior`, `_io_pm_connection_acknowledge_event`,
`_io_pm_connection_create`, `_io_pm_connection_release`, `_io_pm_connection_schedule_notification`,
`_io_pm_ctl_assertion_type`, `_io_pm_declare_network_client_active`, `_io_pm_declare_system_active`,
`_io_pm_declare_user_active`, `_io_pm_force_active_settings`, `_io_pm_get_capability_bits`,
`_io_pm_get_uuid`, `_io_pm_get_value_int`, `_io_pm_hid_event_copy_history`,
`_io_pm_hid_event_report_activity`, `_io_pm_last_wake_time`, `_io_pm_schedule_power_event`,
`_io_pm_schedule_repeat_event`, `_io_pm_set_bt_wake_interval`, `_io_pm_set_debug_flags`,
`_io_pm_set_dw_linger_interval`, `_io_pm_set_exception_limits`,
`_io_pm_set_sleepservice_wake_time_cap`, `_io_pm_set_value_int`, `_io_ps_copy_powersources_info`,
`_io_ps_new_pspowersource`, `_io_ps_release_pspowersource`, `_io_ps_update_pspowersource`

The calls into SystemConfiguration, which `IOSystemConfiguration.c` loads when the first one is made. They
have the names of the real functions, and the linker hides them from a program for macOS 10.7 or later:

`_SCDynamicStoreAddWatchedKey`, `_SCDynamicStoreCopyMultiple`, `_SCDynamicStoreCopyValue`,
`_SCDynamicStoreCreate`, `_SCDynamicStoreCreateRunLoopSource`, `_SCDynamicStoreKeyCreate`,
`_SCDynamicStoreKeyCreatePreferences`, `_SCDynamicStoreNotifyValue`,
`_SCDynamicStoreSetNotificationKeys`, `_SCDynamicStoreSetValue`, `_SCError`,
`_SCPreferencesApplyChanges`, `_SCPreferencesCommitChanges`, `_SCPreferencesCreate`,
`_SCPreferencesCreateWithAuthorization`, `_SCPreferencesGetValue`, `_SCPreferencesLock`,
`_SCPreferencesRemoveValue`, `_SCPreferencesSetValue`, `_SCPreferencesUnlock`

`$ld$hide$os10.7$_SCDynamicStoreAddWatchedKey`, `$ld$hide$os10.7$_SCDynamicStoreCopyMultiple`,
`$ld$hide$os10.7$_SCDynamicStoreCopyValue`, `$ld$hide$os10.7$_SCDynamicStoreCreate`,
`$ld$hide$os10.7$_SCDynamicStoreCreateRunLoopSource`, `$ld$hide$os10.7$_SCDynamicStoreKeyCreate`,
`$ld$hide$os10.7$_SCDynamicStoreKeyCreatePreferences`, `$ld$hide$os10.7$_SCDynamicStoreNotifyValue`,
`$ld$hide$os10.7$_SCDynamicStoreSetNotificationKeys`, `$ld$hide$os10.7$_SCDynamicStoreSetValue`,
`$ld$hide$os10.7$_SCError`, `$ld$hide$os10.7$_SCPreferencesApplyChanges`,
`$ld$hide$os10.7$_SCPreferencesCommitChanges`, `$ld$hide$os10.7$_SCPreferencesCreate`,
`$ld$hide$os10.7$_SCPreferencesCreateWithAuthorization`, `$ld$hide$os10.7$_SCPreferencesGetValue`,
`$ld$hide$os10.7$_SCPreferencesLock`, `$ld$hide$os10.7$_SCPreferencesRemoveValue`,
`$ld$hide$os10.7$_SCPreferencesSetValue`, `$ld$hide$os10.7$_SCPreferencesUnlock`

## Exports of arm64 alone

`_platformDefaults`: a table that Apple's source has for a Mac with Apple silicon.

## Not exported

A function that we cannot build yet has no symbol (ADR-1271).

| Names | Until |
|---|---|
| `IOServiceOpenAsFileDescriptor` | libxpc can take a file descriptor out of a message |
| `IOCircularDataQueueGetLatestWithBlock`, `…GetNextWithBlock`, `…GetPreviousWithBlock` | Apple declares them and publishes no code |
| `IOCreatePlugInInterfaceForService`, `IODestroyPlugInInterface` | step 4 |
| `IOPMSetEnergyModePreference`, `IOPMSetGamingEnergyModePreference` | Apple publishes neither the messages nor the part of `powerd` that reads them |
| `IOHID…` | step 4 |
| `IONetwork…`, `IODisplay…`, `IOUSB…` and the other families | step 5 |
| `KextManager…`, `OSKext…` | step 6 |

Apple's source defines `IOCFURLWriteDataAndPropertiesToResource`, while `IOCFURLAccess.h` declares it as
`IOURLWriteDataAndPropertiesToResource`. We keep the source's name, as a Mac is expected to have it.
