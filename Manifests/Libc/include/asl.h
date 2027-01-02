/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * Clean-room <asl.h>: the Apple System Log client interface as documented on
 * macOS. The functions are exported by libsystem_asl, not built yet
 * (Docs/spec/libsystem_c-headers.md).
 */

#ifndef _ASL_H_
#define _ASL_H_

#include <stdarg.h>
#include <sys/cdefs.h>
#include <sys/types.h>

__BEGIN_DECLS

typedef struct asl_object_s *asl_object_t;
typedef asl_object_t aslmsg;
typedef asl_object_t aslclient;
typedef asl_object_t aslresponse;

#define ASL_TYPE_MSG 0
#define ASL_TYPE_QUERY 1
#define ASL_TYPE_LIST 2
#define ASL_TYPE_CLIENT 3

#define ASL_LEVEL_EMERG 0
#define ASL_LEVEL_ALERT 1
#define ASL_LEVEL_CRIT 2
#define ASL_LEVEL_ERR 3
#define ASL_LEVEL_WARNING 4
#define ASL_LEVEL_NOTICE 5
#define ASL_LEVEL_INFO 6
#define ASL_LEVEL_DEBUG 7

#define ASL_STRING_EMERG "Emergency"
#define ASL_STRING_ALERT "Alert"
#define ASL_STRING_CRIT "Critical"
#define ASL_STRING_ERR "Error"
#define ASL_STRING_WARNING "Warning"
#define ASL_STRING_NOTICE "Notice"
#define ASL_STRING_INFO "Info"
#define ASL_STRING_DEBUG "Debug"

#define ASL_OPT_STDERR 0x00000001
#define ASL_OPT_NO_REMOTE 0x00000002
#define ASL_OPT_NO_DELAY 0x00000004
#define ASL_OPT_LAUNCHD 0x00000008

#define ASL_QUERY_OP_CASEFOLD 0x0010
#define ASL_QUERY_OP_PREFIX 0x0020
#define ASL_QUERY_OP_SUFFIX 0x0040
#define ASL_QUERY_OP_SUBSTRING 0x0060
#define ASL_QUERY_OP_NUMERIC 0x0080
#define ASL_QUERY_OP_REGEX 0x0100
#define ASL_QUERY_OP_EQUAL 0x0200
#define ASL_QUERY_OP_GREATER 0x0400
#define ASL_QUERY_OP_GREATER_EQUAL 0x0800
#define ASL_QUERY_OP_LESS 0x1000
#define ASL_QUERY_OP_LESS_EQUAL 0x2000
#define ASL_QUERY_OP_NOT_EQUAL 0x4000
#define ASL_QUERY_OP_TRUE 0x8000

#define ASL_MATCH_DIRECTION_FORWARD 1
#define ASL_MATCH_DIRECTION_REVERSE (-1)

#define ASL_KEY_TIME "Time"
#define ASL_KEY_TIME_NSEC "TimeNanoSec"
#define ASL_KEY_HOST "Host"
#define ASL_KEY_SENDER "Sender"
#define ASL_KEY_PID "PID"
#define ASL_KEY_UID "UID"
#define ASL_KEY_GID "GID"
#define ASL_KEY_LEVEL "Level"
#define ASL_KEY_MSG "Message"
#define ASL_KEY_MSG_ID "ASLMessageID"
#define ASL_KEY_FACILITY "Facility"

asl_object_t asl_new(uint32_t);
int asl_set(asl_object_t, const char *, const char *);
int asl_set_query(asl_object_t, const char *, const char *, uint32_t);
int asl_append(asl_object_t, asl_object_t);
int asl_send(asl_object_t, asl_object_t);
int asl_close(asl_object_t);
void asl_free(asl_object_t);
void asl_release(asl_object_t);
const char *asl_get(asl_object_t, const char *);
asl_object_t asl_next(asl_object_t);
asl_object_t asl_match(asl_object_t, asl_object_t, size_t *, uint32_t, uint32_t, uint32_t, int);
asl_object_t asl_open(const char *, const char *, uint32_t);
int asl_vlog(asl_object_t, asl_object_t, int, const char *, va_list);
int asl_log(asl_object_t, asl_object_t, int, const char *, ...);

__END_DECLS

#endif /* _ASL_H_ */
