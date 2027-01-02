/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * What a font file may ask for at most (ADR-932). A file chooses every count it
 * holds; these are the only ones that decide how much memory or time it gets.
 * Tests/host/fontparser has a case at each and one past it.
 */

#ifndef FONTPARSER_LIMITS_H
#define FONTPARSER_LIMITS_H

enum {
    MAX_FILE_BYTES = 512 * 1024 * 1024,
    MAX_FACES = 4096,
    MAX_TABLES = 512,
    MAX_AXES = 64,
    MAX_NAMES = 4096,
    MAX_POINTS = 65536, /* of one glyph, its components together */
    MAX_COMPONENT_DEPTH = 8,
    MAX_COMPONENTS = 4096,      /* of one glyph, on all levels together */
    MAX_TUPLE_POINTS = 1 << 24, /* deltas read for one glyph */
    MAX_REGIONS = 4096,         /* of one item variation store */
    MAX_DICT_BYTES = 16 * 1024, /* of CFF: real ones have 200, CFF2 blends need a few thousand */
    MAX_GLYPH_NAME_BYTES = 255, /* what `post` can hold; CFF strings have no limit of their own */
    MAX_SUBROUTINE_DEPTH = 10,  /* Technical Note 5177, appendix B */
    MAX_CFF_STACK = 48,         /* the same */
    MAX_CFF2_STACK = 513,       /* OpenType, CFF2 */
    MAX_CFF_HINTS = 96 * 2,     /* twice what Note 5177 allows: stems of real fonts pass 96 */
    MAX_OPERATORS = 1000000     /* of one charstring with its subroutines */
};

#endif
