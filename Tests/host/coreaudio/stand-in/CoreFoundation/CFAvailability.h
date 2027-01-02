// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
//
// Enumerations with a type, which C has since C23 and both compilers before.

#ifndef STAND_IN_CFAVAILABILITY_H
#define STAND_IN_CFAVAILABILITY_H

#define STAND_IN_PICK(_1, _2, NAME, ...) NAME
#define STAND_IN_NAMED(type, name)                                                                 \
    type name;                                                                                     \
    enum : type
#define STAND_IN_PLAIN(type) enum : type
#define CF_ENUM(...) STAND_IN_PICK(__VA_ARGS__, STAND_IN_NAMED, STAND_IN_PLAIN, )(__VA_ARGS__)
#define CF_OPTIONS(type, name) STAND_IN_NAMED(type, name)

#endif
