#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# newfs_apfs and fsck_apfs of Commands/apfs_cmds. The containers of the first go through the
# second and through the inspector of the crash tests. fsck_apfs has to say of the images that
# macOS made what Apple's tool said of them, and find what damage.c spoils. On macOS Apple's
# fsck_apfs judges the same images, and the kernel mounts the new containers; elsewhere that part
# is a skip (exit 77).
#
# FUZZ_ROUNDS and FUZZ_SEED change the run of the fuzzer (fuzz.c).
set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
root=$(cd "$here/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/apfs_tools.XXXXXX")}
mkdir -p "$dir"
dir=$(cd "$dir" && pwd)
suite=apfs_tools
. "$root/Tests/host/apfs_core/suite.sh"

tools=$root/Commands/apfs_cmds
fixtures=$root/Tests/fixtures/apfs
common=("${sanitize[@]}" -D_GNU_SOURCE -I"$tools/common" -I"$tools/check")
build_newfs() { compile newfs_apfs "${common[@]}" "$tools"/{newfs_apfs,common}/*.c; }
build_fsck() { compile fsck_apfs "${common[@]}" "$tools"/{fsck_apfs,check,common}/*.c; }
build_fuzz() { compile fuzz "${common[@]}" "$here/fuzz.c" "$tools"/check/*.c; }
build_damage() { compile damage -Wno-conversion "$here/damage.c"; }
build_inspected() { compile inspected -O2 "$here/inspected.c" "$root/Tests/host/apfs_crash/inspect.c"; }
together build_newfs build_fsck build_fuzz build_damage build_inspected
# An error ends a tool without giving its memory back.
export ASAN_OPTIONS=detect_leaks=0

passed=0
failed=0
result() { # result <name> <status>
	if [ "$2" -eq 0 ]; then
		passed=$((passed + 1))
	else
		failed=$((failed + 1))
		echo "$suite: $1: FAILED"
	fi
}

# exits <status> <words> <program> <argument>...: how it ends, and what is in its last output.
exits() {
	local want=$1 words=$2 got=0
	shift 2
	"$@" >"$dir/said" 2>&1 || got=$?
	if [ "$got" -ne "$want" ] || { [ -n "$words" ] && ! grep -qF -- "$words" "$dir/said"; }; then
		echo "$suite: $(basename "$1") ${*:2}: exit $got, not $want, or without '$words':"
		head -20 "$dir/said"
		return 1
	fi
}
expect() { # expect <name> <status> <words> <program> <argument>...
	local name=$1 status=0
	shift
	exits "$@" || status=1
	result "$name" "$status"
}
newfs=$dir/newfs_apfs
fsck=$dir/fsck_apfs

# The names of the devices are the only difference between two runs.
plain_text() { # plain_text <text>
	local line volume='^(.*volume )[^ ]*s([0-9]+)(\.| with.*)$' disk='^(.*container )[^ ]+( (appears|could) .*)$'
	while IFS= read -r line; do
		case $line in "fsck_apfs exit "*) continue ;; esac
		if [[ $line =~ $volume ]]; then
			line="${BASH_REMATCH[1]}VOLUME${BASH_REMATCH[2]}${BASH_REMATCH[3]}"
		elif [[ $line =~ $disk ]]; then
			line="${BASH_REMATCH[1]}DISK${BASH_REMATCH[2]}"
		fi
		printf '%s\n' "$line"
	done <"$1"
}

# --- the images that macOS made ---
fixture() { # fixture <name>
	local name=$1 want=0 got=0
	gzip -dc "$fixtures/$name.raw.gz" >"$dir/$name.raw"
	# It was unlocked when Apple's tool saw it.
	[ "$name" != encrypted ] || want=66
	"$fsck" -n "$dir/$name.raw" >"$dir/$name.ours" 2>&1 || got=$?
	[ "$got" -eq "$want" ] || return 1
	[ "$name" != encrypted ] || return 0
	diff <(plain_text "$fixtures/$name.fsck.txt") <(plain_text "$dir/$name.ours")
}
names=()
for file in "$fixtures"/*.raw.gz; do names+=("$(basename "$file" .raw.gz)"); done
for name in "${names[@]}"; do
	status=0
	fixture "$name" || status=1
	result "fixture $name" "$status"
done

# --- wrong uses: the words and the exit codes of Apple's tools ---
truncate_to() { # truncate_to <file> <MiB>
	dd if=/dev/zero of="$1" bs=1048576 count=0 seek="$2" 2>/dev/null
}
truncate_to "$dir/empty.raw" 64
expect "newfs without a device" 64 "newfs_apfs: missing argument" "$newfs"
expect "newfs unknown option" 64 "newfs_apfs: unknown option '-Z'" "$newfs" -Z "$dir/empty.raw"
expect "newfs block size" 64 "newfs_apfs: invalid value for '-b'" "$newfs" -b 5000 "$dir/empty.raw"
expect "newfs role" 64 "newfs_apfs: invalid value for '-R'" "$newfs" -R Z "$dir/empty.raw"
expect "newfs role in capitals" 64 "newfs_apfs: invalid value for '-R'" "$newfs" -R B "$dir/empty.raw"
expect "newfs role we do not know" 69 "not supported" "$newfs" -R n "$dir/empty.raw"
expect "newfs option" 64 "newfs_apfs: unrecognized option 'bogus'" "$newfs" -o bogus "$dir/empty.raw"
expect "newfs quota" 64 "newfs_apfs: quota must be larger than reserve" \
	"$newfs" -q 1048576 -r 4194304 "$dir/empty.raw"
expect "newfs missing device" 66 "newfs_apfs: unable to open /missing: No such file or directory" \
	"$newfs" /missing
expect "newfs directory" 66 "Is a directory" "$newfs" "$dir"
expect "newfs name" 64 "newfs_apfs: invalid value for '-v'" "$newfs" -v $'\xff' "$dir/empty.raw"
expect "newfs encryption" 69 "not supported" "$newfs" -E -S secret "$dir/empty.raw"
expect "newfs no container" 66 "is not an APFS container" "$newfs" -A "$dir/empty.raw"
expect "fsck without a device" 64 "usage: fsck_apfs" "$fsck"
expect "fsck unknown option" 64 "usage: fsck_apfs" "$fsck" -Z "$dir/empty.raw"
expect "fsck -y -n" 64 "Conflicting options: [ -y ]" "$fsck" -y -n "$dir/empty.raw"
expect "fsck -o -n" 64 "Conflicting options: [ -o ]" "$fsck" -o -n "$dir/empty.raw"
expect "fsck -l" 64 "Missing required option: [ -l ]" "$fsck" -l "$dir/empty.raw"
expect "fsck missing device" 66 "error: unable to access /missing: No such file or directory" \
	"$fsck" -n /missing
expect "fsck empty device" 8 "Device does not contain a valid APFS container." \
	"$fsck" -n "$dir/empty.raw"
expect "fsck -q empty device" 3 "** QUICKCHECK ONLY; FILESYSTEM DIRTY" "$fsck" -q "$dir/empty.raw"
status=0
cmp "$dir/empty.raw" <(head -c 67108864 /dev/zero) || status=1
result "nothing of that wrote" "$status"

# --- new containers ---
made=()
sound() { # sound <image> [-]: with - it is not for the inspector
	"$fsck" -W -n "$1" >"${1%.raw}.ours" 2>&1 || {
		cat "${1%.raw}.ours"
		return 1
	}
	[ $# -eq 2 ] || "$dir/inspected" "$1"
}
fresh() { # fresh <name> <MiB> [option]...
	local image=$dir/$1.raw size=$2 status=0 inspector=()
	case $1 in blocks*) inspector=(-) ;; esac # it knows blocks of 4096 bytes only
	shift 2
	truncate_to "$image" "$size"
	"$newfs" "$@" "$image" && sound "$image" "${inspector[@]+"${inspector[@]}"}" || status=1
	result "$(basename "$image" .raw)" "$status"
	made+=("$image")
}
number() { # number <image> <offset> <bytes>
	od -An -v -tu"$3" -j"$2" -N"$3" "$1" | tr -d ' '
}
for size in 1 2 3 4 5 8 127 128 129; do fresh "size$size" "$size"; done
fresh named 64 -v "Næme 漢😀" -U 501 -G 20
fresh sensitive 64 -e -v Exact
fresh limits 64 -r 4194304 -q 8388608 -v Limits
fresh sized 64 -s 16777216
fresh data 64 -R d -v Data
role_of() { # role_of <image>: of its volume superblock
	local at
	while IFS=: read -r at _; do
		at=$((at - 32))
		echo "role $(number "$1" $((at + 964)) 2), features $(number "$1" $((at + 40)) 8)"
	done < <(LC_ALL=C grep -abo APSB "$1")
}
# What each letter means on a Mac (probes Q.4).
while read -r letter role features; do
	status=0
	truncate_to "$dir/role-$role.raw" 64
	"$newfs" -R "$letter" "$dir/role-$role.raw" && sound "$dir/role-$role.raw" || status=1
	grep -q "role $role, features $features" <(role_of "$dir/role-$role.raw") || status=1
	result "role $letter" "$status"
done <<'ROLES'
s 1 18
r 4 2
v 8 2
b 16 2
i 32 2
d 64 2
p 192 2
h 320 2
k 384 2
S 448 2
D 640 2
ROLES
fresh bare 64 -C
for size in 8192 16384 65536; do fresh "blocks$size" 64 -b "$size"; done
# The structures change with the size: CIBs of many, and then CABs above them. The files have holes.
for size in 5000 70000 9000000; do
	status=0
	truncate_to "$dir/large$size.raw" "$size"
	"$newfs" "$dir/large$size.raw" && sound "$dir/large$size.raw" - || status=1
	result "large$size" "$status"
done

# The layout of the checkpoints that macOS chose (probes 1, B.7, Q.1 and Q.4).
geometry() { # geometry <MiB> <descriptor blocks> <data blocks> <volumes> <block size>
	local image=$dir/geometry$1-$5.raw got
	truncate_to "$image" "$1"
	"$newfs" -b "$5" "$image" || return 1
	got="$(number "$image" 104 4) $(number "$image" 108 4) $(number "$image" 180 4)"
	[ "$got" = "$2 $3 $4" ] || {
		echo "$suite: $1 MiB: $got, not $2 $3 $4"
		return 1
	}
}
while read -r size desc data volumes block; do
	status=0
	geometry "$size" "$desc" "$data" "$volumes" "$block" || status=1
	result "geometry of $size MiB, blocks of $block" "$status"
done <<'TABLE'
64 8 160 1 4096
128 8 304 1 4096
256 8 332 1 4096
1024 16 992 2 4096
10240 76 7184 20 4096
64 8 52 1 8192
64 8 52 1 16384
64 8 52 1 65536
128 8 124 1 8192
512 8 304 1 8192
2048 12 1268 4 8192
5120 20 3148 10 8192
256 8 52 1 16384
2048 8 1072 4 16384
5120 12 2720 10 16384
512 8 52 1 65536
2048 8 148 4 65536
5120 8 988 10 65536
20480 12 10292 40 65536
TABLE

# More volumes, until there is no place for one (one for each 512 MiB).
truncate_to "$dir/many.raw" 1100
"$newfs" -v One "$dir/many.raw"
expect "second volume" 0 "" "$newfs" -A -e -v Two "$dir/many.raw"
expect "third volume" 0 "" "$newfs" -A -v Three -r 104857600 "$dir/many.raw"
expect "fourth volume" 73 "no place for another volume" "$newfs" -A -v Four "$dir/many.raw"
status=0
sound "$dir/many.raw" || status=1
for name in One Two Three; do grep -q "The volume $name was formatted" "$dir/many.ours" || status=1; done
result "three volumes" "$status"
made+=("$dir/many.raw")
cp "$dir/many.raw" "$dir/disk0"
expect "one volume only" 0 "The volume Two was" "$fsck" -n "$dir/disk0s2"
! grep -q "The volume One was" "$dir/said" || status=1
result "and no other" "$status"

# A volume that does not fit leaves no container, and one that is added nothing changed.
truncate_to "$dir/toolarge.raw" 64
expect "reserve too large" 73 "No space left on device" "$newfs" -s 1g "$dir/toolarge.raw"
expect "no container of it" 8 "Container superblock is invalid." "$fsck" -n "$dir/toolarge.raw"
cksum <"$dir/many.raw" >"$dir/many.before"
expect "added reserve too large" 73 "" "$newfs" -A -s 2g "$dir/many.raw"
status=0
cksum <"$dir/many.raw" | cmp - "$dir/many.before" || status=1
result "nothing changed" "$status"

# A container over an old one: nothing of the old one may come back.
gzip -dc "$fixtures/aged.raw.gz" >"$dir/over.raw"
expect "over an old one" 0 "" "$newfs" -v Over "$dir/over.raw"
status=0
sound "$dir/over.raw" || status=1
! grep -q apfs-aged "$dir/over.ours" || status=1
result "over an old one, checked" "$status"
made+=("$dir/over.raw")

# --- the forms of the output ---
expect "summary" 0 "Total blocks marked by fsck:" "$fsck" -n -s "$dir/named.raw"
expect "for programs" 0 '(S,"Checking volume %1$@.",1)' "$fsck" -n -g "$dir/named.raw"
expect "quick" 0 "** QUICKCHECK ONLY; FILESYSTEM CLEAN" "$fsck" -q "$dir/named.raw"
expect "XML" 0 "<key>fsck_msg_number</key> <integer>201</integer>" "$fsck" -n -x "$dir/named.raw"

# --- damage ---
damaged=()
spoil() { # spoil <image> <what> <expected exit>
	local tag got=0
	tag=damaged-$(basename "$1" .raw)-$2
	"$dir/damage" "$1" "$2" "$dir/$tag.raw" || return 1
	"$fsck" -n "$dir/$tag.raw" >"$dir/$tag.ours" 2>&1 || got=$?
	if [ "$got" -ne "$3" ]; then
		echo "$suite: $tag: exit $got, not $3"
		cat "$dir/$tag.ours"
		return 1
	fi
	case $2 in # what does not change the exit code is said
	field-queue-count) grep -q "^warning: sm: main free queue" "$dir/$tag.ours" ;;
	field-entry-hash | field-stream-count | field-reference-count)
		grep -q "found to be corrupt and needs to be repaired" "$dir/$tag.ours"
		;;
	esac || {
		echo "$suite: $tag: not a word about the damage"
		return 1
	}
	case $2 in # a lost checkpoint is never passed over in silence
	superblock | superblock-[mtz]* | map | map-* | spaceman | reaper | omap | omap-tree | volume)
		[ "$3" -ne 0 ] || grep -q "What it added to transaction ID" "$dir/$tag.ours" || {
			echo "$suite: $tag: not a word about the checkpoint that was lost"
			return 1
		}
		;;
	esac
}
while read -r what code; do
	for base in aged hardlinks; do
		status=0
		spoil "$dir/$base.raw" "$what" "$code" || status=1
		result "damage $base $what" "$status"
	done
	damaged+=("$what")
done < <("$dir/damage")
# What no sound image has, and a check must not trip over: it says so, and ends as after damage.
status=0
spoil "$dir/aged.raw" field-pool-offset 8 &&
	grep -q "sm: invalid internal pool" "$dir/damaged-aged-field-pool-offset.ours" || status=1
result "an offset in the space manager that wraps" "$status"
status=0
spoil "$dir/blocks16384.raw" long-keys 8 &&
	grep -q "btn: invalid key of entry" "$dir/damaged-blocks16384-long-keys.ours" || status=1
result "keys longer than any key" "$status"

fuzz() { "$dir/fuzz" "$dir/$1.raw" "${FUZZ_ROUNDS:-1500}" "${FUZZ_SEED:-1}"; }
fuzz_aged() { fuzz aged; }
fuzz_hardlinks() { fuzz hardlinks; }
fuzz_sparse() { fuzz sparse; }
fuzz_compressed() { fuzz compressed; }
status=0
together fuzz_aged fuzz_hardlinks fuzz_sparse fuzz_compressed || status=1
result "fuzz" "$status"

finish() {
	echo "$suite: $passed checks, $failed failed"
	[ "$failed" -eq 0 ] || exit 1
}
if [ "$(uname -s)" != Darwin ] || [ ! -x /sbin/fsck_apfs ]; then
	finish
	echo "$suite: PARTIAL SKIP: Apple's fsck_apfs and mount are on macOS only"
	exit 77
fi

# --- Apple's tools on the same images ---
# has_volume <mount point>: a file system that answers.
has_volume() { ls -la "$1" && df "$1"; }
for image in "${made[@]}"; do
	tag=$(basename "$image" .raw)
	status=0
	# Apple's fsck_apfs does not open containers below 4 MiB, its own neither (probes Q.2). The
	# kernel mounts them.
	case $tag in size[123]) ;; *) judge "$image" || status=1 ;; esac
	[ "$tag" = bare ] || mounted "$image" has_volume || status=1
	result "Apple's tools on $tag" "$status"
done

# Exit codes that differ, and why: Docs/design/apfs/probes.md, section Q.3.
differs() { # differs <what>
	case $1 in
	field-link-count | field-mode | field-entry-type) ;;
	*) return 1 ;;
	esac
}
for what in "${damaged[@]}"; do
	image=$dir/damaged-aged-$what
	ours=0
	theirs=0
	"$fsck" -n "$image.raw" >/dev/null 2>&1 || ours=$?
	if ! hdiutil attach -nomount -readonly -nobrowse \
		-imagekey diskimage-class=CRawDiskImage "$image.raw" >"$image.devices" 2>&1; then
		result "Apple's fsck_apfs on $what: not attached" 1
		continue
	fi
	read -r dev _ <"$image.devices"
	/sbin/fsck_apfs -n "$dev" >"$image.theirs" 2>&1 || theirs=$?
	hdiutil detach "$dev" >/dev/null 2>&1 || true
	echo "$suite: damage $what: ours $ours, Apple's $theirs"
	# Without the line on what -n leaves out: in a log that word is for checks that did not run.
	diff <(plain_text "$image.theirs") <(plain_text "$image.ours") | grep '^[<>]' |
		grep -v 'Deferred repairs' | head -12 || true
	status=0
	[ "$ours" -eq "$theirs" ] || differs "$what" || status=1
	result "exit code after damage to $what" "$status"
done
finish
echo "$suite: all checks passed"
