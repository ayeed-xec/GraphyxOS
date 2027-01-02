#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The service's control, engines and settings, on a clock that the test turns.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
. "$root/Tests/host/audiocore_convert/suite.sh"
. "$root/Tests/host/coreaudiod_hub/suite.sh"
audiocore_suite coreaudiod_control -std=gnu2x "${sound_flags[@]}" \
	Services/coreaudiod/src/core/{control,engine,hub,mixer,settings}.c
