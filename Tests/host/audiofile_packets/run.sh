#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The packets in MPEG-4 and CAF files (ADR-1242).
set -euo pipefail

. "$(dirname "${BASH_SOURCE[0]}")/../audiocore_convert/suite.sh"
audiocore_suite audiofile_packets Libraries/libaudiofile
