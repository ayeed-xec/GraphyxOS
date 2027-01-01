#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/cfnetwork_http1.XXXXXX")}
mkdir -p "$dir"
# shellcheck source=Tests/host/cfnetwork_http1/compiler.sh
. "$root/Tests/host/cfnetwork_http1/compiler.sh"

"${build[@]}" -o "$dir/check" "$root/Frameworks/CFNetwork/src/http1.c" \
	"$root/Tests/host/cfnetwork_http1/check.c"
"$dir/check"
