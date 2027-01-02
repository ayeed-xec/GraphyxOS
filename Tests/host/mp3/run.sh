#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The decoder of MP3 (ADR-1255).
set -euo pipefail

. "$(dirname "${BASH_SOURCE[0]}")/../audiocore_convert/suite.sh"
audiocore_suite mp3 Libraries/libmp3
