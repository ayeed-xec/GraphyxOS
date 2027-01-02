#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The service's mixer, between programs and a card on a clock that the test turns.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
. "$root/Tests/host/audiocore_convert/suite.sh"
. "$root/Tests/host/coreaudiod_hub/suite.sh"
audiocore_suite coreaudiod_mixer -std=gnu2x "${sound_flags[@]}" Services/coreaudiod/src/core/mixer.c
