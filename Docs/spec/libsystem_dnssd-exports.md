<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libsystem_dnssd exports

Expected symbol list for `libsystem_dnssd.dylib`, built by forge from the pinned
mDNSResponder-2881.120.11 tree (`Services/mDNSResponder/mDNSShared`,
Apache-2.0 with BSD-3-Clause parts; ADR-147). Measured with `llvm-nm -gUj`
on the built dylib for each target; both targets export the same **76**
names: the 61 `dns_sd.h`/SPI functions and data symbols the member table
counts, plus 15 non-static IPC TLV codec helpers from `dnssd_ipc.c`
(`_get_tlv*`, `_put_*`, `_ConvertHeaderBytes`, `_get_rdata`, `_put_rdata`)
that Apple's own export list hides.

## Exports

Both targets: `_ConvertHeaderBytes`, `_DNSServiceAddRecord`,
   `_DNSServiceAttributeCreate`, `_DNSServiceAttributeDeallocate`,
   `_DNSServiceAttributeSetAAAAPolicy`, `_DNSServiceAttributeSetHostKeyHash`,
   `_DNSServiceAttributeSetTimestamp`, `_DNSServiceBrowse`,
   `_DNSServiceBrowseInternal`, `_DNSServiceConstructFullName`,
   `_DNSServiceCreateConnection`, `_DNSServiceEnumerateDomains`,
   `_DNSServiceErrorCodeToString`, `_DNSServiceGetAddrInfo`,
   `_DNSServiceGetAddrInfoInternal`, `_DNSServiceGetPID`,
   `_DNSServiceGetProperty`, `_DNSServiceNATPortMappingCreate`,
   `_DNSServiceProcessResult`, `_DNSServiceQueryRecord`,
   `_DNSServiceQueryRecordInternal`, `_DNSServiceQueryRecordWithAttribute`,
   `_DNSServiceReconfirmRecord`, `_DNSServiceRefDeallocate`,
   `_DNSServiceRefSockFD`, `_DNSServiceRegister`,
   `_DNSServiceRegisterInternal`, `_DNSServiceRegisterRecord`,
   `_DNSServiceRegisterRecordInternal`,
   `_DNSServiceRegisterRecordWithAttribute`,
   `_DNSServiceRegisterWithAttribute`, `_DNSServiceRemoveRecord`,
   `_DNSServiceResolve`, `_DNSServiceResolveInternal`,
   `_DNSServiceSendQueuedRequests`, `_DNSServiceSendQueuedRequestsInternal`,
   `_DNSServiceSetDefaultDomainForUser`, `_DNSServiceSetDispatchQueue`,
   `_DNSServiceSleepKeepalive`, `_DNSServiceSleepKeepalive_sockaddr`,
   `_DNSServiceUpdateRecord`, `_DNSServiceUpdateRecordWithAttribute`,
   `_TXTRecordContainsKey`, `_TXTRecordCreate`, `_TXTRecordDeallocate`,
   `_TXTRecordGetBytesPtr`, `_TXTRecordGetCount`, `_TXTRecordGetItemAtIndex`,
   `_TXTRecordGetLength`, `_TXTRecordGetValuePtr`, `_TXTRecordRemoveValue`,
   `_TXTRecordSetValue`, `_VersionString_SCCS_libdnssd`, `_get_rdata`,
   `_get_required_tlv_length`, `_get_required_tlv_string_length`,
   `_get_required_tlv_uint32_length`, `_get_required_tlv_uint8_length`,
   `_get_string`, `_get_tlv`, `_get_tlv_string`, `_get_tlv_uint32`,
   `_get_tlv_uuid`, `_get_uint16`, `_get_uint32`,
   `_kDNSServiceAttributeAAAAFallback`, `_put_rdata`, `_put_string`,
   `_put_tlv`, `_put_tlv_string`, `_put_tlv_uint16`, `_put_tlv_uint32`,
   `_put_tlv_uint8`, `_put_tlv_uuid`, `_put_uint16`, `_put_uint32`

## Gaps

No gaps: `forge check-links` reports every undefined symbol resolved by the
linked libSystem libraries. `dnssd_clientstub.c` needs a running
mDNSResponder for any lookup; that daemon is not part of this library.
