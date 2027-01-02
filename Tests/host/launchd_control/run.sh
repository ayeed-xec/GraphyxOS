#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# control.c and control_wire.c of Services/launchd. `check` runs the requests
# against fakes.c, which stands in for manage.c and what is beneath it. `agree`
# exchanges messages with the serializer of Libraries/libxpc. Each is built twice
# into a fresh directory under .scratch/launchd_control/, once with
# AddressSanitizer and UndefinedBehaviorSanitizer and once optimised without them.
#
# LAUNCHD_SRC names another source directory for the two files. BLOCKS_CC names the
# compiler of `agree`: libxpc's interface is made of Blocks, which GCC has not.
# FUZZ_SECONDS above 0 also runs fuzz.c and fuzz_plist.c with libFuzzer, each for that long.
# With FUZZ_OUT set it only builds the fuzzer into that folder, for Tools/ci/fuzz-run.sh.
set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
root=$(cd "$here/../../.." && pwd)
dir=${BUILD_DIR:-}
if [ -z "$dir" ]; then
	mkdir -p "$root/.scratch/launchd_control"
	dir=$(mktemp -d "$root/.scratch/launchd_control/run.XXXXXX")
fi
mkdir -p "$dir"
cc=${CC:-clang}
blocks_cc=${BLOCKS_CC:-clang}

src="$root/Services/launchd/src"
tested=${LAUNCHD_SRC:-$src}
launchd="$root/Tests/host/launchd"
model="$root/Tests/host/libxpc_behaviour"
xpc="$root/Libraries/libxpc"

warnings=(-std=gnu11 -Wall -Wextra -Werror -Wshadow)
sanitize=(-O1 -g -fno-omit-frame-pointer "-fsanitize=address,undefined"
	-fno-sanitize-recover=undefined)
core=("$tested/control.c" "$tested/control_wire.c" "$src/endpoint.c" "$src/map.c" "$src/hash.c"
	"$src/log.c" "$src/exits.c" "$launchd/fake_platform.c" "$here/fakes.c" "$here/samples.c"
	"$here/message.c")
check=("${core[@]}" "$here/check.c" "$here/wire_check.c" "$here/request_check.c"
	"$here/waiting_check.c")
agree=("$tested/control_wire.c" "$here/agree.c" "$here/unused.c" "$xpc/src/serialize.c"
	"$xpc/src/object.c" "$xpc/src/primitives.c" "$xpc/src/container.c")
export ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=print_stacktrace=1

# build <name> <flags...>
build() {
	local name=$1
	shift
	"$cc" "${warnings[@]}" "$@" -I"$src" -I"$here" -I"$launchd" -o "$dir/check-$name" "${check[@]}"
	if [ "$(uname -s)" = Linux ]; then
		"$blocks_cc" "${warnings[@]}" "$@" -fblocks -D_GNU_SOURCE -I"$model/include" \
			-I"$xpc/src" -I"$xpc/include" -I"$src" -o "$dir/agree-$name" "${agree[@]}" -lpthread
	fi
	"$dir/check-$name"
	if [ "$(uname -s)" = Linux ]; then
		"$dir/agree-$name"
	else
		echo "launchd_control: PARTIAL SKIP agree: libxpc's Mach model builds on Linux only"
	fi
}

# build_fuzz: both fuzzers and what they start from.
build_fuzz() {
	mkdir "$dir/corpus" "$dir/corpus-plist"
	"$blocks_cc" "${warnings[@]}" -O1 -g -fsanitize=fuzzer,address,undefined \
		-fno-sanitize-recover=undefined -I"$src" -I"$here" -I"$launchd" -o "$dir/fuzz" \
		"${core[@]}" "$here/fuzz.c"
	"$dir/check-opt" --seeds "$dir/corpus"
	for file in "$root"/Tests/images/launchd/plists/*.plist; do
		{ printf ' ' && cat "$file"; } >"$dir/corpus-plist/${file##*/}"
	done
	"$blocks_cc" "${warnings[@]}" -O1 -g -fsanitize=fuzzer,address,undefined \
		-fno-sanitize-recover=undefined -I"$src" -o "$dir/fuzz-plist" \
		"$tested/control_wire.c" "$src/plist.c" "$src/hash.c" "$here/fuzz_plist.c"
}

if [ -n "${FUZZ_OUT:-}" ]; then
	"$blocks_cc" "${warnings[@]}" -O2 -I"$src" -I"$here" -I"$launchd" -o "$dir/check-opt" "${check[@]}"
	build_fuzz
	mv "$dir/fuzz" "$FUZZ_OUT/requests"
	mv "$dir/corpus" "$FUZZ_OUT/requests.seeds"
	mv "$dir/fuzz-plist" "$FUZZ_OUT/plist"
	mv "$dir/corpus-plist" "$FUZZ_OUT/plist.seeds"
	echo "-max_len=4096" >"$FUZZ_OUT/requests.flags"
	echo "-max_len=4096" >"$FUZZ_OUT/plist.flags"
	exit 0
fi

build asan "${sanitize[@]}"
build opt -O2

if [ "${FUZZ_SECONDS:-0}" -gt 0 ]; then
	build_fuzz
	(cd "$dir" && ./fuzz -max_total_time="$FUZZ_SECONDS" -max_len=4096 -print_final_stats=1 corpus)
	(cd "$dir" && ./fuzz-plist -max_total_time="$FUZZ_SECONDS" -max_len=4096 -print_final_stats=1 \
		corpus-plist)
fi
echo "launchd_control: both builds passed"
