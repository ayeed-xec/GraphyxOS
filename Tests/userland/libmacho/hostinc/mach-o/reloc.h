/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/* Host-test subset of mach-o/reloc.h. */
#ifndef HOST_MACH_O_RELOC_H
#define HOST_MACH_O_RELOC_H

#include <stdint.h>

struct relocation_info {
    int32_t r_address;
    uint32_t r_symbolnum : 24, r_pcrel : 1, r_length : 2, r_extern : 1, r_type : 4;
};

#endif
