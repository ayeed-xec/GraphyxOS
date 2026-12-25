/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * Storage and setters for the crash log message cells, after
 * Docs/spec/crash-reporter-client.md.
 */

#include <CrashReporterClient.h>

const char *__crashreporter_info__;
const char *__crashreporter_info2__;

void CRSetCrashLogMessage(const char *msg)
{
    __crashreporter_info__ = msg;
}

void CRSetCrashLogMessage2(const char *msg)
{
    __crashreporter_info2__ = msg;
}

const char *CRGetCrashLogMessage(void)
{
    return __crashreporter_info__;
}
