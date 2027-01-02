#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Titles, markers and their names in sound files (ADR-1242).
set -euo pipefail

. "$(dirname "${BASH_SOURCE[0]}")/../audiocore_convert/suite.sh"
audiocore_suite audiofile_text Libraries/libaudiofile
