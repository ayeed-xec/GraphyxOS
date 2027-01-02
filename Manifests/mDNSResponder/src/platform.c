/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The small calls of the core: memory, strings, time, chance, log, and what a machine like
 * this does not have.
 */

#include "platform.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#include "system.h"
#include "uDNS.h"

mDNSs32 mDNSPlatformOneSecond = 1000;

/* ---- start and end ---- */

static char given_name[256]; /* the last one that name_machine() gave to the core */

/* The first label of the name of the machine. A machine without a name is known by what it is
   and its first hardware address, as "Mac-0A1B2C3D4E5F". */
static void choose_name(char name[256], const struct system_address *list, size_t count)
{
    static const uint8_t none[6];
    const uint8_t *hardware = none;
    size_t size;

    if (!system_name(name, 256))
        name[0] = 0;
    name[strcspn(name, ".")] = 0;
    if (name[0] != 0 && strcasecmp(name, "localhost") != 0)
        return;
    if (!system_model(name, 256))
        name[0] = 0;
    for (size = 0; size < 40 && isalpha((unsigned char)name[size]);)
        size++;
    if (size == 0)
        size = strlen(strcpy(name, "Device"));
    for (size_t i = 0; i < count && hardware == none; i++)
        if (memcmp(list[i].hardware, none, sizeof(none)) != 0)
            hardware = list[i].hardware;
    snprintf(name + size, 256 - size, "-%02X%02X%02X%02X%02X%02X", hardware[0], hardware[1],
             hardware[2], hardware[3], hardware[4], hardware[5]);
}

void name_machine(mDNS *m, const struct system_address *list, size_t count)
{
    char name[256];

    choose_name(name, list, count);
    /* The core may have changed the last one, because another machine has it too. */
    if (strcmp(name, given_name) == 0)
        return;
    memcpy(given_name, name, sizeof(given_name));
    MakeDomainLabelFromLiteralString(&m->hostlabel, name);
    MakeDomainLabelFromLiteralString(&m->nicelabel, name);
    mDNS_SetFQDN(m);
}

mStatus mDNSPlatformInit(mDNS *m)
{
    m->CanReceiveUnicastOn5353 = mDNStrue;
    given_name[0] = 0;
    if (!udp_open())
        return mStatus_UnknownErr;
    if (!interfaces_open(m)) {
        udp_close();
        return mStatus_UnknownErr;
    }
    mDNSCoreInitComplete(m, mStatus_NoError);
    return mStatus_NoError;
}

void mDNSPlatformClose(mDNS *m)
{
    interfaces_close(m);
    udp_close();
}

/* Everything happens on one thread (ADR-1173). */
void mDNSPlatformLock(const mDNS *m)
{
    (void)m;
}

void mDNSPlatformUnlock(const mDNS *m)
{
    (void)m;
}

/* ---- memory and strings ---- */

void *mDNSPlatformMemAllocate(mDNSu32 size)
{
    return malloc(size);
}

void *mDNSPlatformMemAllocateClear(mDNSu32 size)
{
    return calloc(1, size);
}

void mDNSPlatformMemFree(void *block)
{
    free(block);
}

void mDNSPlatformMemCopy(void *to, const void *from, mDNSu32 size)
{
    memcpy(to, from, size);
}

mDNSBool mDNSPlatformMemSame(const void *a, const void *b, mDNSu32 size)
{
    return memcmp(a, b, size) == 0;
}

int mDNSPlatformMemCmp(const void *a, const void *b, mDNSu32 size)
{
    return memcmp(a, b, size);
}

void mDNSPlatformMemZero(void *block, mDNSu32 size)
{
    memset(block, 0, size);
}

void mDNSPlatformStrLCopy(void *to, const void *from, mDNSu32 room)
{
    size_t size;

    if (room == 0)
        return;
    size = strnlen(from, room - 1);
    memcpy(to, from, size);
    ((char *)to)[size] = 0;
}

mDNSu32 mDNSPlatformStrLen(const void *string)
{
    return (mDNSu32)strlen(string);
}

void mDNSPlatformQsort(void *base, int count, int width, int (*order)(const void *, const void *))
{
    qsort(base, (size_t)count, (size_t)width, order);
}

/* ---- time and chance ---- */

mStatus mDNSPlatformTimeInit(void)
{
    return mStatus_NoError;
}

/* The core compares times by their difference, so they may go around. */
mDNSs32 mDNSPlatformRawTime(void)
{
    return (mDNSs32)(mDNSu32)system_running();
}

mDNSs32 mDNSPlatformContinuousTimeSeconds(void)
{
    return (mDNSs32)(mDNSu32)(system_elapsed() / 1000);
}

mDNSs32 mDNSPlatformUTC(void)
{
    return (mDNSs32)(mDNSu32)time(NULL);
}

static void write_time(time_t time, const char *form, char *text, size_t room)
{
    struct tm parts;

    if (localtime_r(&time, &parts) == NULL || strftime(text, room, form, &parts) == 0)
        text[0] = 0;
}

void mDNSPlatformFormatTime(unsigned long time, mDNSu8 *text, int room)
{
    write_time((time_t)time, "%F %T", (char *)text, (size_t)room);
}

void getLocalTimestampNow(char *text, mDNSu32 room)
{
    write_time(time(NULL), "%F %T%z", text, room);
}

void getLocalTimestampFromPlatformTime(mDNSs32 present, mDNSs32 then, char *text, mDNSu32 room)
{
    const mDNSs32 ago = (mDNSs32)((mDNSu32)present - (mDNSu32)then) / mDNSPlatformOneSecond;

    write_time(time(NULL) - ago, "%F %T%z", text, room);
}

mDNSu32 mDNSPlatformRandomNumber(void)
{
    return arc4random();
}

mDNSs32 mDNSPlatformGetPID(void)
{
    return getpid();
}

/* ---- the log ---- */

void mDNSPlatformWriteLogMsg(const char *name, const char *text, mDNSLogLevel_t level)
{
    enum system_level to = SYSTEM_DEBUG;

    (void)name;
    if (level <= MDNS_LOG_ERROR)
        to = SYSTEM_ERROR;
    else if (level <= MDNS_LOG_DEFAULT)
        to = SYSTEM_DEFAULT;
    else if (level == MDNS_LOG_INFO)
        to = SYSTEM_INFO;
    system_log(to, text);
}

#if MDNS_DEBUGMSGS
void mDNSPlatformWriteDebugMsg(const char *text)
{
    system_log(SYSTEM_DEBUG, text);
}
#endif

/*
 * ---- what this machine does not have ----
 *
 * Sleep proxies, wake packets and offloaded connections need hardware and a helper, which
 * are left out with their reasons in Docs/spec/name-lookup.md.
 */

void mDNSPlatformSendRawPacket(const void *message, const mDNSu8 *end, mDNSInterfaceID interface)
{
    (void)message, (void)end, (void)interface;
}

void mDNSPlatformSetLocalAddressCacheEntry(const mDNSAddr *address, const mDNSEthAddr *hardware,
                                           mDNSInterfaceID interface)
{
    (void)address, (void)hardware, (void)interface;
}

void mDNSPlatformUpdateProxyList(mDNSInterfaceID interface)
{
    (void)interface;
}

void mDNSPlatformSendKeepalive(mDNSAddr *from, mDNSAddr *to, mDNSIPPort *from_port,
                               mDNSIPPort *to_port, mDNSu32 sequence, mDNSu32 acknowledged,
                               mDNSu16 window)
{
    (void)from, (void)to, (void)from_port, (void)to_port;
    (void)sequence, (void)acknowledged, (void)window;
}

mStatus mDNSPlatformRetrieveTCPInfo(mDNSAddr *from, mDNSIPPort *from_port, mDNSAddr *to,
                                    mDNSIPPort *to_port, mDNSTCPInfo *info)
{
    (void)from, (void)from_port, (void)to, (void)to_port, (void)info;
    return mStatus_UnsupportedErr;
}

mStatus mDNSPlatformGetRemoteMacAddr(mDNSAddr *address)
{
    (void)address;
    return mStatus_UnsupportedErr;
}

mStatus mDNSPlatformStoreSPSMACAddr(mDNSAddr *address, char *interface)
{
    (void)address, (void)interface;
    return mStatus_UnsupportedErr;
}

mStatus mDNSPlatformClearSPSData(void)
{
    return mStatus_UnsupportedErr;
}

mStatus mDNSPlatformStoreOwnerOptRecord(char *interface, DNSMessage *message, int size)
{
    (void)interface, (void)message, (void)size;
    return mStatus_UnsupportedErr;
}

void mDNSPlatformSetAllowSleep(mDNSBool allowed, const char *reason)
{
    (void)allowed, (void)reason;
}

void mDNSPlatformPreventSleep(mDNSu32 seconds, const char *reason)
{
    (void)seconds, (void)reason;
}

void mDNSPlatformSendWakeupPacket(mDNSInterfaceID interface, char *hardware, char *address,
                                  int iteration)
{
    (void)interface, (void)hardware, (void)address, (void)iteration;
}

mDNSBool mDNSPlatformInterfaceIsD2D(mDNSInterfaceID interface)
{
    (void)interface;
    return mDNSfalse;
}

/* There is no interface whose records or questions are kept from others. */
mDNSBool mDNSPlatformValidRecordForQuestion(const ResourceRecord *record,
                                            const DNSQuestion *question)
{
    (void)record, (void)question;
    return mDNStrue;
}

mDNSBool mDNSPlatformValidRecordForInterface(const AuthRecord *record, mDNSInterfaceID interface)
{
    (void)record, (void)interface;
    return mDNStrue;
}

mDNSBool mDNSPlatformValidQuestionForInterface(const DNSQuestion *question,
                                               const NetworkInterfaceInfo *interface)
{
    (void)question, (void)interface;
    return mDNStrue;
}

void mDNSPlatformDynDNSHostNameStatusChanged(const domainname *name, mStatus status)
{
    (void)name, (void)status;
}
