<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# SystemConfiguration exports

Expected symbol list for `SystemConfiguration.framework/Versions/A/SystemConfiguration`, built by
forge (`Manifests/SystemConfiguration`; ADR-1143, ADR-1144). Measured with `llvm-nm -gU` on the built
library for each target on 2027-01-02; both targets export the same **9** names.

## Exports

Both targets, the nine functions of the public header `SCNetworkReachability.h` (ADR-1148):

`_SCNetworkReachabilityCreateWithAddress`, `_SCNetworkReachabilityCreateWithAddressPair`,
`_SCNetworkReachabilityCreateWithName`, `_SCNetworkReachabilityGetFlags`,
`_SCNetworkReachabilityGetTypeID`, `_SCNetworkReachabilityScheduleWithRunLoop`,
`_SCNetworkReachabilitySetCallback`, `_SCNetworkReachabilitySetDispatchQueue`,
`_SCNetworkReachabilityUnscheduleFromRunLoop`

## Gaps

Every other name of the framework: the dynamic store, the preferences and the schema keys are
Apple's files, which wait for Security's headers, and the network configuration objects wait for
IOKit.framework ([system-configuration.md](system-configuration.md)). The list of macOS 26.5 is
request R510; until it is answered, no count of Apple's exports is claimed here.
