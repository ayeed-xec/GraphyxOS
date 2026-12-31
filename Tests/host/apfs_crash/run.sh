#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Power cuts at every barrier of the APFS writer (crash.c). On macOS Apple's fsck_apfs and a mount
# also judge a sample of the disks that were cut, and what the writer made of them afterwards;
# elsewhere that part is a skip (exit 77).
#
# CRASH_ROUNDS repeats the cuts with other workloads (the nightly job), from CRASH_SEED on.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/apfs_crash.XXXXXX")}
mkdir -p "$dir"
dir=$(cd "$dir" && pwd)
suite=apfs_crash
. "$root/Tests/host/apfs_core/suite.sh"

sources=("$root/Tests/host/apfs_crash/crash.c" "$root/Tests/host/apfs_crash/inspect.c"
	-I"$root/Commands/apfs_cmds/check" "$root/Commands/apfs_cmds/check"/*.c)
build_crash() { compile crash -O2 "${sources[@]}"; }
build_sanitized() { compile crash_sanitized "${sanitize[@]}" "${sources[@]}"; }
together build_crash build_sanitized build_mkapfs

# plain was made by macOS. The other two are ours: one like it, and one of the least size, which
# is full now and then.
mkdir -p "$dir/source" "$dir/images"
printf 'hello crash\n' >"$dir/source/hello.txt"
gzip -dc "$root/Tests/fixtures/apfs/plain.raw.gz" >"$dir/plain.raw"
"$dir/mkapfs" -s 64 "$dir/source" "$dir/made.raw"
"$dir/mkapfs" -s 4 "$dir/source" "$dir/small.raw"

cuts_plain() { "$dir/crash" cuts "$dir/plain.raw" readme.txt 16; }
cuts_small() { "$dir/crash" cuts "$dir/small.raw" hello.txt 32; }
storm_plain() { "$dir/crash" storm "$dir/plain.raw" readme.txt 200; }
storm_small() { "$dir/crash_sanitized" storm "$dir/small.raw" hello.txt 400; }
images() { "$dir/crash" images "$dir/$1.raw" "$2" "$dir/images/$1-"; }
images_plain() { images plain readme.txt; }
images_made() { images made hello.txt; }
first=${CRASH_SEED:-0}
for ((round = 0; round < ${CRASH_ROUNDS:-1}; round++)); do
	export CRASH_SEED=$((first + round))
	if ! together cuts_plain cuts_small storm_plain storm_small; then
		echo "apfs_crash: failed with CRASH_SEED=$CRASH_SEED" >&2
		exit 1
	fi
done
export CRASH_SEED=0
together images_plain images_made

if [ "$(uname -s)" != Darwin ] || [ ! -x /sbin/fsck_apfs ]; then
	echo "apfs_crash: PARTIAL SKIP: Apple's fsck_apfs and mount are on macOS only"
	exit 77
fi

# has_attributes <mount point> <file> <expected>
has_attributes() { "$dir/crash" compare "$1/$2" "$3"; }

bad=0
for img in "$dir"/images/*.raw; do
	file=hello.txt
	torn=""
	case $(basename "$img" .raw) in plain-*) file=readme.txt ;; esac
	case $(basename "$img" .raw) in
	*-again-*) ;; # the writer has to leave nothing behind
	*-torn) torn=torn ;;
	esac
	judge "$img" "$torn" || bad=1
	mounted "$img" has_attributes "$file" "${img%.raw}.expected" || bad=1
done
if [ "$bad" -ne 0 ]; then
	echo "apfs_crash: Apple's tools rejected an image" >&2
	exit 1
fi
echo "apfs_crash: all checks passed"
