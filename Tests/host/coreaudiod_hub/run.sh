#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The service's hub: messages, objects, properties, and who may change them.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
. "$root/Tests/host/audiocore_convert/suite.sh"
. "$root/Tests/host/coreaudiod_hub/suite.sh"
audiocore_suite coreaudiod_hub -std=gnu2x "${sound_flags[@]}" Services/coreaudiod/src/core/hub.c
