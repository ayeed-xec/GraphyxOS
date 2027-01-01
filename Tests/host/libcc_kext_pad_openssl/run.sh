#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The RSA paddings of Kernel/libcc_kext against OpenSSL: see test.toml, and
# ../libcc_kext_openssl.sh for the lanes and TEST_SEED.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
suite=libcc_kext_pad_openssl
folders=(rsa)
. "$root/Tests/host/libcc_kext_openssl.sh"
