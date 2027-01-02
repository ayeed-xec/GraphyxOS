#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Channel layouts and the matrices between them.
set -euo pipefail

. "$(dirname "${BASH_SOURCE[0]}")/../audiocore_convert/suite.sh"
audiocore_suite audiocore_layout
