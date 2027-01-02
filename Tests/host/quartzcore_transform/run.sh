#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
name=quartzcore_transform
sources=(model/ca_transform.c)
# shellcheck source=Tests/host/quartzcore_common/build.sh
. "$here/../quartzcore_common/build.sh"
