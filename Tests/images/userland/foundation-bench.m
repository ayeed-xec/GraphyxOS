/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* The hot paths a Mac is timed on (request R242), run here so that the same lines exist for
   GRAPHYX. They are printed, not judged: the boot tests run under an emulated processor, whose
   times say nothing beside a Mac's. On real hardware the two are compared by hand. */

#include "foundation.h"

#include "../../probes/foundation/hot-paths/paths.h"

void hot_path_times(void)
{
    hot_paths(20000);
}
