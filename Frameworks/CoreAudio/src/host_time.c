// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
//
// The clock of the computer and nanoseconds. Products are of 128 bits, so no time is too late.

#include <CoreAudio/CoreAudio.h>
#include <mach/mach_time.h>

// The kernel answers from memory after the first time.
static mach_timebase_info_data_t base(void)
{
    mach_timebase_info_data_t info = {1, 1};
    mach_timebase_info(&info);
    return info;
}

UInt64 AudioGetCurrentHostTime(void)
{
    return mach_absolute_time();
}

Float64 AudioGetHostClockFrequency(void)
{
    const mach_timebase_info_data_t info = base();
    return 1e9 * info.denom / info.numer;
}

UInt32 AudioGetHostClockMinimumTimeDelta(void)
{
    return 1;
}

UInt64 AudioConvertHostTimeToNanos(UInt64 inHostTime)
{
    const mach_timebase_info_data_t info = base();
    return (UInt64)((__uint128_t)inHostTime * info.numer / info.denom);
}

UInt64 AudioConvertNanosToHostTime(UInt64 inNanos)
{
    const mach_timebase_info_data_t info = base();
    return (UInt64)((__uint128_t)inNanos * info.denom / info.numer);
}
