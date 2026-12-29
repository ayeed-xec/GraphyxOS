/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * Clean-room declaration of the dyld section lookup (ADR-102). mach-o/getsect.h
 * ships with cctools, which is not vendored; arm64 pthread.c includes it for
 * getsectiondata and libmalloc's has_section.c for struct section_64. The
 * remaining lookups are the ones libmacho implements (ADR-148).
 */
#ifndef GETSECT_H
#define GETSECT_H

#include <mach-o/loader.h>
#include <sys/cdefs.h>

__BEGIN_DECLS

const struct section *getsectbynamefromheader(const struct mach_header *mhp, const char *segname,
                                              const char *sectname);
const struct section_64 *getsectbynamefromheader_64(const struct mach_header_64 *mhp,
                                                    const char *segname, const char *sectname);
const struct section *getsectbynamefromheaderwithswap(struct mach_header *mhp, const char *segname,
                                                      const char *sectname, int fSwap);
const struct section_64 *getsectbynamefromheaderwithswap_64(struct mach_header_64 *mhp,
                                                            const char *segname,
                                                            const char *sectname, int fSwap);
const struct segment_command_64 *getsegbyname(const char *segname);
const struct section_64 *getsectbyname(const char *segname, const char *sectname);
uint8_t *getsectdata(const char *segname, const char *sectname, uint64_t *size);
uint8_t *getsectdatafromheader(const struct mach_header *mhp, const char *segname,
                               const char *sectname, uint32_t *size);
uint8_t *getsectdatafromheader_64(const struct mach_header_64 *mhp, const char *segname,
                                  const char *sectname, uint64_t *size);
#ifndef __LP64__
uint8_t *getsectiondata(const struct mach_header *mhp, const char *segname, const char *sectname,
                        unsigned long *size);
uint8_t *getsegmentdata(const struct mach_header *mhp, const char *segname, unsigned long *size);
#else
uint8_t *getsectiondata(const struct mach_header_64 *mhp, const char *segname, const char *sectname,
                        unsigned long *size);
uint8_t *getsegmentdata(const struct mach_header_64 *mhp, const char *segname, unsigned long *size);
#endif
unsigned long get_end(void);
unsigned long get_etext(void);
unsigned long get_edata(void);

__END_DECLS

#endif
