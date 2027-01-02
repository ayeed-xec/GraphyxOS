#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The public headers of CoreAudioTypes and CoreAudio, in C and in C++.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/coreaudio_headers.XXXXXX")}
mkdir -p "$dir"
flags=(-Wall -Wextra -Werror -Wshadow -I"$root/Tests/host/coreaudio/stand-in"
	-I"$root/Frameworks/CoreAudio/include" -I"$root/Frameworks/CoreAudioTypes/include"
	-I"$root/Libraries/libaudiocore/include")

printf '#include <CoreAudio/CoreAudio.h>\nint main() { return 0; }\n' >"$dir/plus.cpp"
clang++ -std=c++17 "${flags[@]}" -fsyntax-only "$dir/plus.cpp"
for header in "$root"/Frameworks/CoreAudio*/include/*/*.h; do # each of them alone
	clang -std=gnu11 -fblocks "${flags[@]}" -fsyntax-only -x c -include "$header" /dev/null
done

clang -std=gnu11 "${flags[@]}" -fsanitize=address,undefined -fno-sanitize-recover=all \
	"$root/Tests/host/coreaudio_headers/check.c" "$root"/Libraries/libaudiocore/src/{format,layout}.c \
	-lm -o "$dir/check"
"$dir/check"
