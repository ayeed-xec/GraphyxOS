<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# FSEvents exports

Parity target for the FSEvents part of `CoreServices.framework` on x86_64 and arm64. The names are
those that Apple's public documentation ("File System Events") gives for macOS, and the same 22 that the library of
macOS 26.6.2 exports (probe R480). Enumerators, types and macros are not exports and are left out.

Total: 22; built 19; gap-icu 0; gap-objc4 0; gap-daemon 0; gap-other 3

## built

`_FSEventStreamCopyDescription`,
`_FSEventStreamCopyPathsBeingWatched`,
`_FSEventStreamCreate`,
`_FSEventStreamFlushAsync`,
`_FSEventStreamFlushSync`,
`_FSEventStreamGetDeviceBeingWatched`,
`_FSEventStreamGetLatestEventId`,
`_FSEventStreamInvalidate`,
`_FSEventStreamRelease`,
`_FSEventStreamRetain`,
`_FSEventStreamScheduleWithRunLoop`,
`_FSEventStreamSetDispatchQueue`,
`_FSEventStreamSetExclusionPaths`,
`_FSEventStreamShow`,
`_FSEventStreamStart`,
`_FSEventStreamStop`,
`_FSEventStreamUnscheduleFromRunLoop`,
`_FSEventsCopyUUIDForDevice`,
`_FSEventsGetCurrentEventId`.

## gap-other

History (phase C2 of `coreservices.md`):

`_FSEventStreamCreateRelativeToDevice`,
`_FSEventsGetLastEventIdForDeviceBeforeTime`,
`_FSEventsPurgeEventsForDeviceUpToEventId`.
