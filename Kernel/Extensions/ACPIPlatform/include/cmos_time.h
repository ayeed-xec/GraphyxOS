/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The CMOS real-time clock as ACPIRTC reads it (MC146818-compatible registers
 * 0x00..0x0D). The bytes are passed in, not read through I/O ports, so the
 * same conversion runs under a host test.
 *
 * Register 0x00 seconds, 0x02 minutes, 0x04 hours, 0x07 day of month,
 * 0x08 month, 0x09 year, 0x0B status B (bit 2 = binary, bit 1 = 24-hour
 * mode; ACPI 6.5 3.6.1 and PC AT RTC conventions). The hour register carries
 * the PM bit (0x80) in 12-hour mode. The century register is a separate byte
 * whose value 0 means the RTC has none and the year is 20xx.
 */
#ifndef CMOS_TIME_H
#define CMOS_TIME_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif
/* Decode the registers into seconds since 1970-01-01T00:00:00Z. The range is
 * 1970 through 2099. Returns 0 and writes *secs, or -1 when a field is out of
 * range or not valid BCD; *secs is untouched on error. */
int cmos_decode(const uint8_t regs[14], uint8_t century, int64_t *secs);

/* Encode seconds since the epoch into the time registers of regs (0x00, 0x02,
 * 0x04, 0x06, 0x07, 0x08, 0x09 and status B at 0x0B), and the century byte
 * when century is not null. status_b's binary and 24-hour bits choose the
 * format; the other bits are written through to status B unchanged. Returns 0,
 * or -1 when secs falls outside 1970..2099. */
int cmos_encode(int64_t secs, uint8_t status_b, uint8_t regs[14], uint8_t *century);
#ifdef __cplusplus
}
#endif

#endif
