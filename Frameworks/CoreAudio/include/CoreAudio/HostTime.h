// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
//
// The clock of the computer, mach_absolute_time, and nanoseconds.

#ifndef COREAUDIO_HOSTTIME_H
#define COREAUDIO_HOSTTIME_H

#include <CoreFoundation/CFBase.h>
#include <MacTypes.h>

CF_EXTERN_C_BEGIN

UInt64 AudioGetCurrentHostTime(void);
Float64 AudioGetHostClockFrequency(void); // ticks in a second
UInt32 AudioGetHostClockMinimumTimeDelta(void);
UInt64 AudioConvertHostTimeToNanos(UInt64 inHostTime);
UInt64 AudioConvertNanosToHostTime(UInt64 inNanos);

CF_EXTERN_C_END

#endif
