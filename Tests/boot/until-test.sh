#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# run-xnu.sh --until and run-xnu-arm64.sh --until stop the machine at the end of
# the line with the text, not in the middle of it: the kernel writes a line in
# pieces, and a test reads what comes behind the text. A stand-in for QEMU
# writes half of the line, waits, and writes the rest.
#
# With --restarts 1 the text has to come twice, once for each start of the
# machine, and the second line has to be whole too.
#
# No loader runs here, so the boot manifest is a file like the others, not a
# signed one.
#
# usage: until-test.sh
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
mkdir -p "$ROOT/build"
BUILD=$(mktemp -d "$ROOT/build/boot-until-test.XXXXXX")
mkdir "$BUILD/bin"
cat >"$BUILD/bin/qemu-system-x86_64" <<'EOF'
#!/usr/bin/env bash
for argument in "$@"; do
	case "$argument" in
	--version | -version)
		echo "QEMU emulator version 99.0.0"
		exit 0
		;;
	file:*) log=${argument#file:} ;;
	esac
done
printf 'a line before\r\npanic(cpu 0): the end' >"$log"
sleep 3
printf ', exit status 42\r\n' >>"$log"
sleep 3
printf 'second start\r\npanic(cpu 0): the end' >>"$log"
sleep 3
printf ', exit status 43\r\n' >>"$log"
exec sleep 60
EOF
chmod +x "$BUILD/bin/qemu-system-x86_64"
cp "$BUILD/bin/qemu-system-x86_64" "$BUILD/bin/qemu-system-aarch64"
echo "not a program" >"$BUILD/file"

for run in run-xnu.sh run-xnu-arm64.sh; do
	out=$BUILD/${run%.sh}
	PATH="$BUILD/bin:$PATH" bash "$ROOT/Boot/$run" --kernel "$BUILD/file" \
		--loader "$BUILD/file" --manifest "$BUILD/file" --out "$out" --timeout 30 --until 'the end' >"$out.txt" 2>&1 || {
		tail -n 20 "$out.txt" >&2
		echo "until-test: $run did not run" >&2
		exit 1
	}
	grep -aq 'the end, exit status 42' "$out/serial.log" || {
		echo "until-test: $run stopped the machine in the middle of the line ($out)" >&2
		exit 1
	}
	if grep -aq 'second start' "$out/serial.log"; then
		echo "until-test: $run went on after the text ($out)" >&2
		exit 1
	fi
	out=$BUILD/${run%.sh}-restarts
	PATH="$BUILD/bin:$PATH" bash "$ROOT/Boot/$run" --kernel "$BUILD/file" \
		--loader "$BUILD/file" --manifest "$BUILD/file" --out "$out" --timeout 30 --until 'the end' \
		--restarts 1 >"$out.txt" 2>&1 || {
		tail -n 20 "$out.txt" >&2
		echo "until-test: $run --restarts 1 did not run" >&2
		exit 1
	}
	grep -aq 'the end, exit status 43' "$out/serial.log" || {
		echo "until-test: $run --restarts 1 did not wait for the whole second line ($out)" >&2
		exit 1
	}
done
echo "until-test: 6 checks passed"
