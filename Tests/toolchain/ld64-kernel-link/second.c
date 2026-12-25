// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

/* A second unit, so that the -r link and the static archive each join two. */

int second_value = 11;

int second_function(void)
{
    return second_value;
}
