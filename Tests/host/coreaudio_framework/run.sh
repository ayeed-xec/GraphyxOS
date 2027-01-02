#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# CoreAudio.framework with the service's core in the same process, on a clock that the suite turns.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
. "$root/Tests/host/audiocore_convert/suite.sh"
. "$root/Tests/host/coreaudiod_hub/suite.sh"
. "$root/Tests/host/coreaudio/suite.sh"
audiocore_suite coreaudio_framework "${framework_parts[@]}"
