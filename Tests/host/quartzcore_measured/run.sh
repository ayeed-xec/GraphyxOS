#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
name=quartzcore_measured
sources=(model/ca_transform.c model/ca_timing.c model/ca_value.c model/ca_animation.c model/ca_layer.c model/ca_transaction.c)
# shellcheck source=Tests/host/quartzcore_common/build.sh
cd "$here"
. "$here/../quartzcore_common/build.sh"
