/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/* Host-test copy of the clean-room mach-o/getsect.h declarations. */
#ifndef GETSECT_H
#define GETSECT_H

#include <mach-o/loader.h>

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
#ifdef __LP64__
uint8_t *getsectiondata(const struct mach_header_64 *mhp, const char *segname, const char *sectname,
                        unsigned long *size);
uint8_t *getsegmentdata(const struct mach_header_64 *mhp, const char *segname, unsigned long *size);
#else
uint8_t *getsectiondata(const struct mach_header *mhp, const char *segname, const char *sectname,
                        unsigned long *size);
uint8_t *getsegmentdata(const struct mach_header *mhp, const char *segname, unsigned long *size);
#endif
unsigned long get_end(void);
unsigned long get_etext(void);
unsigned long get_edata(void);

#endif
