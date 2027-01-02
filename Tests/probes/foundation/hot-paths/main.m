// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// R242: what the hot paths of notifications, key-value coding, invocations and forwarding
// cost on macOS, to compare GRAPHYX's Foundation with (paths.h is the work that is timed).

#include "paths.h"

#include "../../probe.h"

int main(int argc, char **argv)
{
    probe_enter(argc, argv);
    hot_paths(1000000);
    return 0;
}
