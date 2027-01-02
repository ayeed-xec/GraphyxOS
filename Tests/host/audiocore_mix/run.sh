#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Mixing, volume, tails and dither (ADR-1233).
set -euo pipefail

. "$(dirname "${BASH_SOURCE[0]}")/../audiocore_convert/suite.sh"
audiocore_suite audiocore_mix
