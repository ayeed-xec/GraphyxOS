// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
#ifndef GMETRIC_HPP
#define GMETRIC_HPP

#include <stdint.h>

#include "GMetricTypes.h"

class GMetricsRecorder;

// The arguments are evaluated, as the callers compute them for nothing else.
#define GMETRIC(data, event, domain)                                                               \
    do {                                                                                           \
        (void)(data);                                                                              \
        (void)(event);                                                                             \
        (void)(domain);                                                                            \
    } while (0)
#define GMETRICFUNC(function, event, domain) GMETRIC(function, event, domain)

#define GMETRIC_DATA_FROM_FUNC(function) (static_cast<uint64_t>(function))
#define GMETRIC_DATA_FROM_MARKER(marker) (static_cast<uint64_t>(marker))
#define GMETRIC_DOMAIN_FROM_POWER_STATE(state, old)                                                \
    ((state) > (old) ? kGMETRICS_DOMAIN_WAKE : kGMETRICS_DOMAIN_SLEEP)
#define GMETRIC_MARKER_FROM_POWER_STATE(state, old)                                                \
    ((state) > (old) ? kGMETRICS_MARKER_ENTERING_WAKE : kGMETRICS_MARKER_ENTERING_SLEEP)

#endif
