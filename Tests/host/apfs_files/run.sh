#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The operations that change files on an APFS volume (files.c), and the cache below them (cache.c).
# On macOS Apple's fsck_apfs and a mount also judge what they leave; elsewhere that part is a skip
# (exit 77).
#
# FILES_ROUNDS repeats all with other operations (the nightly job), from FILES_SEED on.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/apfs_files.XXXXXX")}
mkdir -p "$dir"
dir=$(cd "$dir" && pwd)
suite=apfs_files
. "$root/Tests/host/apfs_core/suite.sh"

here="$root/Tests/host/apfs_files"
sources=("$here/files.c" "$here/listing.c" "$here/model.c" "$root/Tests/host/apfs_crash/inspect.c"
	-I"$root/Commands/apfs_cmds/check" "$root/Commands/apfs_cmds/check"/*.c)
build_files() { compile files -O2 "${sources[@]}"; }
build_sanitized() { compile files_sanitized "${sanitize[@]}" "${sources[@]}"; }
build_cache() { compile cache "${sanitize[@]}" "$here/cache.c"; }
together build_files build_sanitized build_cache build_mkapfs

# plain and compressed were made by macOS. small is full now and then, exact is case-sensitive.
mkdir -p "$dir/source" "$dir/images"
printf 'hello files\n' >"$dir/source/hello.txt"
for name in plain compressed; do
	gzip -dc "$root/Tests/fixtures/apfs/$name.raw.gz" >"$dir/$name.raw"
done
"$dir/mkapfs" -s 64 "$dir/source" "$dir/made.raw"
"$dir/mkapfs" -s 8 "$dir/source" "$dir/small.raw"
"$dir/mkapfs" -c -s 32 "$dir/source" "$dir/exact.raw"
"$dir/mkapfs" -s 512 "$dir/source" "$dir/large.raw"

run_cache() { "$dir/cache"; }
expand() { "$dir/files_sanitized" expand "$dir/compressed.raw"; }
model_plain() { "$dir/files" model "$dir/plain.raw" 8000; }
model_exact() { "$dir/files" model "$dir/exact.raw" 8000; }
model_small() { "$dir/files_sanitized" model "$dir/small.raw" 4000; }
cuts() { "$dir/files" cuts "$dir/small.raw" 120; }
storm() { "$dir/files_sanitized" storm "$dir/small.raw" 100; }
faults() { "$dir/files_sanitized" faults "$dir/small.raw" 150; }
promises() { "$dir/files" promises "$dir/made.raw"; }
speed() { "$dir/files" speed "$dir/large.raw" 24000; }
first=${FILES_SEED:-0}
for ((round = 0; round < ${FILES_ROUNDS:-1}; round++)); do
	export FILES_SEED=$((first + round))
	if ! together run_cache expand model_plain model_exact model_small cuts storm faults \
		promises; then
		echo "apfs_files: failed with FILES_SEED=$FILES_SEED" >&2
		exit 1
	fi
done
# By itself: it measures time.
together speed

save() { FILES_SEED=$1 "$dir/files" save "$dir/$2.raw" "$3" "$dir/images/$2-$1.raw"; }
save_plain() { save 1 plain 1500; }
save_made() { save 2 made 3000; }
save_small() { save 3 small 3000; }
save_exact() { save 4 exact 3000; }
together save_plain save_made save_small save_exact

if [ "$(uname -s)" != Darwin ] || [ ! -x /sbin/fsck_apfs ]; then
	echo "apfs_files: PARTIAL SKIP: Apple's fsck_apfs and mount are on macOS only"
	exit 77
fi

# hidden: how the invisible bit of the Finder information and UF_HIDDEN go together on macOS
# (probes H.4), on the volume that this runs on.
finder_info() { xattr -px com.apple.FinderInfo "$1" 2>/dev/null | tr -d ' \n' || true; }
hidden() {
	local d=$dir/hidden zeros=0000000000000000
	local invisible=${zeros}4000000000000000$zeros$zeros visible=${zeros}0001000000000000$zeros$zeros
	mkdir "$d"
	touch "$d/info" "$d/flag" "$d/both" "$d/kept"
	xattr -wx com.apple.FinderInfo "$invisible" "$d/info"
	chflags hidden "$d/flag"
	xattr -wx com.apple.FinderInfo "$invisible" "$d/both"
	chflags nohidden "$d/both"
	chflags hidden "$d/kept"
	xattr -wx com.apple.FinderInfo "$visible" "$d/kept"
	for name in info flag both kept; do
		echo "hidden: $name: flags $(stat -f %Xf "$d/$name") finder info $(finder_info "$d/$name")"
	done
	xattr -d com.apple.FinderInfo "$d/info"
	echo "hidden: info without it: flags $(stat -f %Xf "$d/info")"
	touch "$d/info"
	xattr -wx com.apple.FinderInfo "$invisible" "$d/info"
	[ "$(stat -f %Xf "$d/info")" = 8000 ]
}

# has_tree <mount point> <listing>: every file, as the library says it wrote it.
has_tree() { "$dir/files" compare "$2" "$1"; }

bad=0
hidden || bad=1
for img in "$dir"/images/*.raw; do
	judge "$img" || bad=1
	"$dir/files" list "$img" "${img%.raw}.list"
	mounted "$img" has_tree "${img%.raw}.list" || bad=1
done
if [ "$bad" -ne 0 ]; then
	echo "apfs_files: Apple's tools rejected an image" >&2
	exit 1
fi
echo "apfs_files: all checks passed"
