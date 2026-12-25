/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * libmacho: architecture table and fat-archive selection (ADR-148).
 * Written from Docs/spec/libmacho.md; the API is the one Apple's open-source
 * cctools include/mach-o/arch.h declares.
 */
#include <mach-o/arch.h>

static int str_eq(const char *a, const char *b)
{
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}

#if defined(__x86_64__)
#define HOST_CPU CPU_TYPE_X86_64
#define HOST_SUB CPU_SUBTYPE_X86_64_ALL
#define HOST_NAME "x86_64"
#elif defined(__aarch64__)
#define HOST_CPU CPU_TYPE_ARM64
#define HOST_SUB CPU_SUBTYPE_ARM64_ALL
#define HOST_NAME "arm64"
#else
#define HOST_CPU CPU_TYPE_ANY
#define HOST_SUB CPU_SUBTYPE_MULTIPLE
#define HOST_NAME "unknown"
#endif

static const NXArchInfo all_archs[] = {
    {"any", CPU_TYPE_ANY, CPU_SUBTYPE_MULTIPLE, NX_LittleEndian, "any"},
    {"ppc", CPU_TYPE_POWERPC, CPU_SUBTYPE_POWERPC_ALL, NX_BigEndian, "PowerPC"},
    {"ppc64", CPU_TYPE_POWERPC64, CPU_SUBTYPE_POWERPC_ALL, NX_BigEndian, "PowerPC 64-bit"},
    {"i386", CPU_TYPE_I386, CPU_SUBTYPE_I386_ALL, NX_LittleEndian, "Intel 386"},
    {"x86_64", CPU_TYPE_X86_64, CPU_SUBTYPE_X86_64_ALL, NX_LittleEndian, "Intel x86-64"},
    {"x86_64h", CPU_TYPE_X86_64, CPU_SUBTYPE_X86_64_H, NX_LittleEndian, "Intel x86-64h Haswell"},
    {"arm", CPU_TYPE_ARM, CPU_SUBTYPE_ARM_ALL, NX_LittleEndian, "ARM"},
    {"armv6", CPU_TYPE_ARM, CPU_SUBTYPE_ARM_V6, NX_LittleEndian, "ARMv6"},
    {"armv7", CPU_TYPE_ARM, CPU_SUBTYPE_ARM_V7, NX_LittleEndian, "ARMv7"},
    {"armv7s", CPU_TYPE_ARM, CPU_SUBTYPE_ARM_V7S, NX_LittleEndian, "ARMv7s"},
    {"armv7k", CPU_TYPE_ARM, CPU_SUBTYPE_ARM_V7K, NX_LittleEndian, "ARMv7k"},
    {"arm64", CPU_TYPE_ARM64, CPU_SUBTYPE_ARM64_ALL, NX_LittleEndian, "ARM64"},
    {"arm64v8", CPU_TYPE_ARM64, CPU_SUBTYPE_ARM64_V8, NX_LittleEndian, "ARM64 v8"},
    {"arm64e", CPU_TYPE_ARM64, CPU_SUBTYPE_ARM64E, NX_LittleEndian, "ARM64e"},
    {"arm64_32", CPU_TYPE_ARM64_32, CPU_SUBTYPE_ARM64_32_V8, NX_LittleEndian, "ARM64 32-bit"},
    {NULL, 0, 0, NX_UnknownByteOrder, NULL}};

const NXArchInfo *NXGetAllArchInfos(void)
{
    return all_archs;
}

const NXArchInfo *NXGetLocalArchInfo(void)
{
    const NXArchInfo *ai = NXGetArchInfoFromCpuType(HOST_CPU, HOST_SUB);

    if (ai == NULL)
        ai = NXGetArchInfoFromName(HOST_NAME);
    return ai;
}

const NXArchInfo *NXGetArchInfoFromName(const char *name)
{
    const NXArchInfo *ai;

    if (name == NULL)
        return NULL;
    for (ai = all_archs; ai->name != NULL; ai++) {
        if (str_eq(ai->name, name))
            return ai;
    }
    return NULL;
}

static cpu_subtype_t subtype_key(cpu_subtype_t s)
{
    return s & ~((cpu_subtype_t)CPU_SUBTYPE_MASK);
}

const NXArchInfo *NXGetArchInfoFromCpuType(cpu_type_t cputype, cpu_subtype_t cpusubtype)
{
    const NXArchInfo *ai, *fallback = NULL;
    cpu_subtype_t want = subtype_key(cpusubtype);

    for (ai = all_archs; ai->name != NULL; ai++) {
        if (ai->cputype != cputype)
            continue;
        if (cpusubtype == CPU_SUBTYPE_MULTIPLE)
            return ai;
        if (subtype_key(ai->cpusubtype) == want)
            return ai;
        if (fallback == NULL)
            fallback = ai;
    }
    return fallback;
}

void NXFreeArchInfo(const NXArchInfo *x)
{
    (void)x; /* the table is static */
}

struct fat_arch *NXFindBestFatArch(cpu_type_t cputype, cpu_subtype_t cpusubtype,
                                   struct fat_arch *fat_archs, uint32_t nfat_archs)
{
    struct fat_arch *best = NULL;
    int best_score = 0;
    uint32_t i;
    cpu_subtype_t want = subtype_key(cpusubtype);

    if (fat_archs == NULL)
        return NULL;
    for (i = 0; i < nfat_archs; i++) {
        struct fat_arch *fa = &fat_archs[i];
        int score;

        if (fa->cputype != cputype)
            continue;
        if (cpusubtype == CPU_SUBTYPE_MULTIPLE) {
            score = 1;
        }
        else if (subtype_key(fa->cpusubtype) == want) {
            score = (want == subtype_key(CPU_SUBTYPE_MULTIPLE)) ? 2 : 4;
        }
        else if (subtype_key(fa->cpusubtype) == subtype_key(CPU_SUBTYPE_MULTIPLE)) {
            score = 1;
        }
        else {
            continue;
        }
        if (score > best_score) {
            best_score = score;
            best = fa;
        }
    }
    return best;
}

cpu_subtype_t NXCombineCpuSubtypes(cpu_type_t cputype, cpu_subtype_t cpusubtype1,
                                   cpu_subtype_t cpusubtype2)
{
    cpu_subtype_t s1 = subtype_key(cpusubtype1), s2 = subtype_key(cpusubtype2);
    cpu_subtype_t all = subtype_key(CPU_SUBTYPE_MULTIPLE);

    if (cputype == CPU_TYPE_X86_64) {
        if (s1 == subtype_key(CPU_SUBTYPE_X86_64_ALL))
            all = s1;
        if (s2 == subtype_key(CPU_SUBTYPE_X86_64_ALL))
            all = s2;
        if (s1 == subtype_key(CPU_SUBTYPE_X86_64_H) || s2 == subtype_key(CPU_SUBTYPE_X86_64_H))
            return CPU_SUBTYPE_X86_64_H;
        return (cpu_subtype_t)all;
    }
    if (cputype == CPU_TYPE_ARM64) {
        if (s1 == subtype_key(CPU_SUBTYPE_ARM64_ALL))
            all = s1;
        if (s2 == subtype_key(CPU_SUBTYPE_ARM64_ALL))
            all = s2;
        if (s1 == subtype_key(CPU_SUBTYPE_ARM64E) || s2 == subtype_key(CPU_SUBTYPE_ARM64E))
            return CPU_SUBTYPE_ARM64E;
        if (s1 == subtype_key(CPU_SUBTYPE_ARM64_V8) || s2 == subtype_key(CPU_SUBTYPE_ARM64_V8))
            return CPU_SUBTYPE_ARM64_V8;
        return (cpu_subtype_t)all;
    }
    if (s1 == s2)
        return cpusubtype1;
    if (s1 == subtype_key(CPU_SUBTYPE_MULTIPLE))
        return cpusubtype2;
    if (s2 == subtype_key(CPU_SUBTYPE_MULTIPLE))
        return cpusubtype1;
    return cpusubtype1;
}
