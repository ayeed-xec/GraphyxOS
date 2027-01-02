#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# serial-text.sh against logs whose lines are cut the way xnu cuts them.
set -euo pipefail
export LC_ALL=C

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
PARENT=${BOOT_BUILD_DIR:-$ROOT/build}
mkdir -p "$PARENT"
WORK=$(mktemp -d "$PARENT/serial-text.XXXXXX")

region='shared_region: 0xdb6b1ee69f807edd [239(xpcproxy)] check_np(0x16f66ed48) vm_shared_region_start_address() returned 0x1'
trust='Image4: cdhash fdb61a0eeb765ef90eb9824b11f4b40b43c3b447 is in the static trust cache: platform binary'
corpse='Failed to send exception EXC_CORPSE_NOTIFY. error code: 5 for pid 41'
wrong="[E] launchd: org.graphyx.bundle.wrong-id: setup failed at bundle: 22 (CFBundleIdentifier is not the service's name)"

checks=0
# is NAME LOG TEXT: the log, with \r and \n written out, gives the text.
is() {
	local name=$1
	printf '%b' "$2" >"$WORK/$name.log"
	printf '%b' "$3" >"$WORK/$name.want"
	bash "$ROOT/Tests/boot/serial-text.sh" "$WORK/$name.log" >"$WORK/$name.txt" 2>"$WORK/$name.err"
	cmp "$WORK/$name.want" "$WORK/$name.txt" || {
		echo "serial-text-test: $name" >&2
		exit 1
	}
	checks=$((checks + 1))
}

is plain "$region\r\n$wrong\r\r\nend\r\r\n" "$region\n$wrong\nend\n"
is cut "${wrong:0:80}$region\r\n${wrong:80}\r\r\n" "$region\n$wrong\n"
is two-messages "${wrong:0:80}$region\r\n$trust\r\n${wrong:80}\r\r\n" "$region\n$trust\n$wrong\n"
is two-cuts "${wrong:0:80}$region\r\n${wrong:80:20}$corpse\r\n${wrong:100}\r\r\n" \
	"$region\n$corpse\n$wrong\n"
is before-the-end "${wrong:0:80}$region\r\n\r\r\n" "$region\n${wrong:0:80}\n"
is inside-the-end "${wrong:0:79}\r$region\r\n\r\nnext\r\r\n" "$region\n${wrong:0:79}\nnext\n"
is no-newline-at-the-end "one\r\r\ntwo" "one\ntwo\n"
is cut-at-the-end "${wrong:0:80}$region\r\n" "$region\n${wrong:0:80}\n"
is empty '' ''
crashed='Process[41] crashed: launchd-service. Too many corpses being created.'
is too-many-corpses "${wrong:0:80}$crashed\r\n${wrong:80}\r\r\n" "$crashed\n$wrong\n"
ended='Process[41] has been terminated before it could be converted to a corpse.'
is ended-before-the-corpse "${wrong:0:80}$ended\r\n${wrong:80}\r\r\n" "$ended\n$wrong\n"
none='Process[41] was destined to be corpse. But corpse is disabled by config.'
is no-corpses "${wrong:0:80}$none\r\n${wrong:80}\r\r\n" "$none\n$wrong\n"
# Bytes of two boots of smoke-launchd on arm64 with 4 processors that failed.
is seen-1 \
	"xpc-hand: xpc_main without a name: aborted after [xpc_main: XPC_SERVICE_NAME is Failed to send exception EXC_CORPSE_NOTIFY. error code: 5 for pid 64\r\nnot set: launchd did not start this program]\r\r\nshared_region: 0xb07460ad4669872d [71(launchd-service)] check_np(0x16b4e38b0) vm_shared_region_start_address() returned 0x1\r\n" \
	"Failed to send exception EXC_CORPSE_NOTIFY. error code: 5 for pid 64\nxpc-hand: xpc_main without a name: aborted after [xpc_main: XPC_SERVICE_NAME is not set: launchd did not start this program]\nshared_region: 0xb07460ad4669872d [71(launchd-service)] check_np(0x16b4e38b0) vm_shared_region_start_address() returned 0x1\n"
is seen-2 \
	"xpc-hand: xpc_main with the name of others: aborted after [xpc_main: org.graphyxFailed to send exception EXC_CORPSE_NOTIFY. error code: 5 for pid 72\r\n.bundle.echo: launchd refused the check-in: Unknown service name]\r\r\n[N] launchd: org.graphyx.xpc-hand: exited with status 0\r\r\n" \
	"Failed to send exception EXC_CORPSE_NOTIFY. error code: 5 for pid 72\nxpc-hand: xpc_main with the name of others: aborted after [xpc_main: org.graphyx.bundle.echo: launchd refused the check-in: Unknown service name]\n[N] launchd: org.graphyx.xpc-hand: exited with status 0\n"
# What must stay as it is: a message that is not known or not whole, and a
# program that prints such a text itself.
is unknown "${wrong:0:80}something else\r\n${wrong:80}\r\r\n" \
	"${wrong:0:80}something else\n${wrong:80}\n"
is not-whole "${wrong:0:80}${region:0:60}\r\n${wrong:80}\r\r\n" \
	"${wrong:0:80}${region:0:60}\n${wrong:80}\n"
is of-a-program "log: $trust\r\r\nend\r\r\n" "log: $trust\nend\n"

# Many lines of all lengths, cut as ttwrite and kmoutput do it, with messages
# between any two pieces. Each writer's lines have to come out whole and in order.
RANDOM=26
printf -v filler '%0400d' 0
: >"$WORK/random.log"
messages=("$region" "$trust" "$corpse")
for ((i = 0; i < 1500; i++)); do
	text="job-$i: ${filler:0:RANDOM % 330}|"
	printf '%s\n' "$text" >>"$WORK/random.programs"
	rest=$text$'\r\r\n'
	while [[ -n "$rest" ]]; do
		hunk=${rest:0:100}
		rest=${rest:100}
		while [[ -n "$hunk" ]]; do
			printf '%s' "${hunk:0:80}" >>"$WORK/random.log"
			hunk=${hunk:80}
			while ((RANDOM % 3 == 0)); do
				message=${messages[RANDOM % 3]}
				printf '%s\r\n' "$message" >>"$WORK/random.log"
				printf '%s\n' "$message" >>"$WORK/random.kernel"
			done
		done
	done
done
bash "$ROOT/Tests/boot/serial-text.sh" "$WORK/random.log" >"$WORK/random.txt" 2>"$WORK/random.err"
grep -a '^job-' "$WORK/random.txt" | cmp - "$WORK/random.programs"
grep -av '^job-' "$WORK/random.txt" | cmp - "$WORK/random.kernel"
grep -q ' lines were cut by a message of the kernel$' "$WORK/random.err"
# The log as it was read before would have failed.
if tr -d '\r' <"$WORK/random.log" | grep -a '^job-' | cmp -s - "$WORK/random.programs"; then
	echo "serial-text-test: no line of the random log was cut" >&2
	exit 1
fi
echo "serial-text: $((checks + 4)) checks passed"
