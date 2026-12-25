/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * Crash log message cell and setters used by dyld, libdyld, libc++ and
 * libplatform. Written from the pinned callers as described in
 * Docs/spec/crash-reporter-client.md.
 */

#ifndef _CRASHREPORTERCLIENT_H_
#define _CRASHREPORTERCLIENT_H_

#ifdef __cplusplus
extern "C" {
#endif

extern const char *__crashreporter_info__;
extern const char *__crashreporter_info2__;

void CRSetCrashLogMessage(const char *msg);
void CRSetCrashLogMessage2(const char *msg);
const char *CRGetCrashLogMessage(void);

#ifdef __cplusplus
}
#endif

#endif /* _CRASHREPORTERCLIENT_H_ */
