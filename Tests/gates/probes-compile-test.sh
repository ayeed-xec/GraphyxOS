#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Tests/probes/run.sh --compile-only is what CI builds the Mac probes with
# (ADR-875), and it needs a Mac. Its own rules do not: which probes it builds,
# which it skips for the SDK, when it fails, and that the run for results does
# not read `probe-sdk`. They are held here with stand-ins for the Mac's tools
# that record what they are asked, in a copy of the script beside fixture probes.
#
#   bash Tests/gates/probes-compile-test.sh
set -uo pipefail

root=$(CDPATH="" cd -- "$(dirname -- "$0")/../.." && pwd)
base=${BUILD_DIR:-$root/build}/probes-compile-test
mkdir -p "$base" || exit 1
work=$(mktemp -d "$base/run.XXXXXX") || exit 1

mkdir -p "$work/bin" "$work/tree/Tests/probes" || exit 1
cp "$root/Tests/probes/run.sh" "$work/tree/Tests/probes/run.sh" || exit 1
# probe GROUP/NAME FILE TEXT...
probe() {
	local dir=$work/tree/Tests/probes/$1 file=$2
	shift 2
	mkdir -p "$dir" || exit 1
	printf '%s\n' "$@" >"$dir/$file"
}
probe a/plain main.c '// a probe' 'int main(void) { return 0; }'
probe a/objc main.m '// a probe' 'int main(void) { return 0; }'
probe a/swift main.swift '// a probe' 'print(0)'
probe b/newer main.c '// probe-sdk: 26.4' 'int main(void) { return 0; }'
probe b/older main.c '/* probe-sdk: 15.0 */' 'int main(void) { return 0; }'
probe b/same main.c '// probe-sdk: 26.2' 'int main(void) { return 0; }'

# The Mac's tools. xcrun's compiler fails on a source that holds BROKEN, and
# writes every line it is given into XCRUN_LOG.
cat >"$work/bin/uname" <<'EOF'
#!/bin/sh
echo Darwin
EOF
cat >"$work/bin/id" <<'EOF'
#!/bin/sh
echo 501
EOF
cat >"$work/bin/sw_vers" <<'EOF'
#!/bin/sh
case $1 in -productVersion) echo 26.5 ;; -buildVersion) echo 25F1 ;; *) echo macOS ;; esac
EOF
cat >"$work/bin/sysctl" <<'EOF'
#!/bin/sh
case $2 in hw.ncpu) echo 3 ;; hw.optional.arm64) echo 1 ;; *) echo 0 ;; esac
EOF
cat >"$work/bin/xcodebuild" <<'EOF'
#!/bin/sh
echo "Xcode 26.2"
EOF
cat >"$work/bin/plutil" <<'EOF'
#!/bin/sh
# It reads what it is given first: the runner stops on a pipe whose writer was cut off.
cat >/dev/null
echo arm64-vendor-system
EOF
cat >"$work/bin/arch" <<'EOF'
#!/bin/sh
shift
exec "$@"
EOF
cat >"$work/bin/xcrun" <<'EOF'
#!/bin/bash
case $1 in
--find) echo /usr/bin/clang; exit 0 ;;
--show-sdk-version) echo "${STUB_SDK-26.2}"; exit 0 ;;
--show-sdk-build-version) echo 25C57; exit 0 ;;
esac
case $2 in --version) echo "stub $1 version 1"; exit 0 ;; -print-target-info) echo '{}'; exit 0 ;; esac
echo "$*" >>"$XCRUN_LOG"
src=${!#}
out=''
while [ "$#" -gt 0 ]; do
	if [ "$1" = -o ]; then out=$2; fi
	shift
done
if grep -q BROKEN "$src"; then
	echo "$src:2:1: error: a nullability error the stand-in made up" >&2
	exit 1
fi
printf '#!/bin/sh\necho ran\n' >"$out"
chmod +x "$out"
EOF
chmod +x "$work"/bin/* || exit 1

passed=0
failed=0
runs=0
# run <want exit> <label> <args...>: leaves the output in $text and the compiler lines in $asked.
run() {
	local want=$1 label=$2 rc=0
	shift 2
	runs=$((runs + 1))
	export XCRUN_LOG=$work/xcrun.$runs.log
	: >"$XCRUN_LOG"
	text=$(PATH="$work/bin:$PATH" GITHUB_STEP_SUMMARY="$work/summary.$runs" \
		/bin/bash "$work/tree/Tests/probes/run.sh" --out "$work/out.$runs" "$@" 2>&1) || rc=$?
	asked=$(<"$XCRUN_LOG")
	if [ "$rc" -eq "$want" ]; then
		passed=$((passed + 1))
		echo "ok: $label"
	else
		failed=$((failed + 1))
		echo "FAIL: $label (exit $rc, wanted $want)" >&2
		printf '%s\n' "$text" >&2
	fi
}
# holds <label> <text> <pattern>, lacks <label> <text> <pattern>
holds() {
	if [[ $2 == *"$3"* ]]; then
		passed=$((passed + 1))
		echo "ok: $1"
	else
		failed=$((failed + 1))
		echo "FAIL: $1: no '$3' in:" >&2
		printf '%s\n' "$2" >&2
	fi
}
lacks() {
	if [[ $2 != *"$3"* ]]; then
		passed=$((passed + 1))
		echo "ok: $1"
	else
		failed=$((failed + 1))
		echo "FAIL: $1: '$3' in:" >&2
		printf '%s\n' "$2" >&2
	fi
}

run 0 "compile-only passes when every probe builds or is skipped for the SDK" --compile-only
holds "it says which SDK the machine has" "$text" "compile-only: SDK 26.2 (25C57)"
holds "it counts what it did" "$text" "compile-only: 10 compiled, 2 skipped for the SDK, 0 failed"
holds "a probe that needs a newer SDK is skipped with the reason" "$text" \
	"skipped b/newer (arm64): needs SDK 26.4, this machine has 26.2"
holds "a probe that needs this SDK is built" "$text" "ok      b/same (x86_64)"
holds "a probe that needs an older SDK is built" "$text" "ok      b/older (arm64)"
holds "both architectures are built without being asked" "$asked" "-arch x86_64 -std=gnu11 -O1 -Wall -Wextra -Werror"
holds "an Objective-C probe gets its own line" "$asked" \
	"clang -arch arm64 -fobjc-arc -framework Foundation -O1 -Wall -Wextra -Werror"
holds "a Swift probe gets the machine's platform behind the architecture asked for" "$asked" \
	"swiftc -target x86_64-vendor-system26.0 -swift-version 5 -O -warnings-as-errors"
holds "and so for the other architecture" "$asked" "swiftc -target arm64-vendor-system26.0 "
lacks "the skipped probe was not given to the compiler" "$asked" "b/newer"
# shellcheck disable=SC2016
holds "the skipped probe is in the job summary" "$(<"$work/summary.$runs")" '`b/newer` (x86_64): needs SDK 26.4'
if [ -z "$(find "$work/out.$runs" -name '*.txt')" ] && [ ! -e "$work/out.$runs/work" ]; then
	passed=$((passed + 1))
	echo "ok: compile-only writes no results file and runs nothing"
else
	failed=$((failed + 1))
	echo "FAIL: compile-only left a results file or a work directory" >&2
fi
order=$(grep -E '^(ok|skipped|FAILED)' <<<"$text")
sorted=$(sort -s -k3,3 <<<"$order")
run 0 "a second run to compare the order" --compile-only
if [ "$order" = "$(grep -E '^(ok|skipped|FAILED)' <<<"$text")" ] && [ -n "$sorted" ]; then
	passed=$((passed + 1))
	echo "ok: the report has the same order every run"
else
	failed=$((failed + 1))
	echo "FAIL: the report changes its order between runs" >&2
fi

probe a/broken main.c '// a probe' 'BROKEN'
run 1 "compile-only fails when a probe does not build" --compile-only
holds "and shows the compiler's words" "$text" "a nullability error the stand-in made up"
holds "and names the probe" "$text" "FAILED  a/broken (arm64)"
holds "and still reports the others" "$text" "ok      a/plain (x86_64)"
probe a/broken main.c '// probe-sdk: 99.0' 'BROKEN'
run 0 "a probe that cannot build on this SDK and says so is skipped" --compile-only
probe a/broken main.c '// a probe' 'int main(void) { return 0; }'

STUB_SDK=14.0 run 1 "a machine whose SDK is older than some probes fails no build" --compile-only b/newer
holds "but fails when it could compile nothing" "$text" "no probe was compiled"
probe c/bad main.c '// probe-sdk: latest' 'int main(void) { return 0; }'
run 2 "a probe-sdk line that names no version stops the run" --compile-only c/bad
probe c/bad main.c '// probe-sdk: 1.0' 'int main(void) { return 0; }'
run 2 "compile-only takes no work directory" --compile-only --workdir "$work"

run 0 "the run for results builds and runs every probe" --arch arm64
holds "the run for results ignores probe-sdk and builds the newer probe" "$asked" "Tests/probes/b/newer/main.c"
holds "and says where the results are" "$text" "results: "
lacks "and is not the compile-only mode" "$text" "compile-only"

echo "probes-compile-test: $passed passed, $failed failed"
[ "$failed" -eq 0 ]
