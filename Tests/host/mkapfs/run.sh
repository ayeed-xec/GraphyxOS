#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Boot/mkapfs: images of several directories and sizes, each read back by
# check.c, which also accounts for every block; what must be refused; and the
# same bytes for the same directory. On macOS, fsck_apfs judges them too, and
# the kernel mounts them.
set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
root=$(cd "$here/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/mkapfs.XXXXXX")}
mkdir -p "$dir"
flags=(-std=gnu17 -g -O1 -Wall -Wextra -Werror -Wshadow
	"-fsanitize=address,undefined" -fno-sanitize-recover=undefined -I"$root/Kernel/libapfs/include")
core=$root/Kernel/libapfs/src
clang "${flags[@]}" -Wconversion -o "$dir/mkapfs" "$root/Boot/mkapfs"/*.c \
	"$core/fletcher.c" "$core/hash.c" "$core/unicode_tables.c"
clang "${flags[@]}" -o "$dir/check" "$here/check.c" "$core"/*.c

passed=0
failed=0
export SOURCE_DATE_EPOCH=1700000000

# A check whose source this machine's file system cannot hold.
other=0
elsewhere() { # elsewhere <checks> <why>
	other=$((other + $1))
	echo "mkapfs: $1 not possible here: $2"
}
result() { # result <name> <status>
	if [ "$2" -eq 0 ]; then
		passed=$((passed + 1))
	else
		failed=$((failed + 1))
		echo "mkapfs: $1: FAILED"
	fi
}

# The image's own device is the first that hdiutil lists; the container's follow.
fsck() { # fsck <image>
	local disk status=0
	[ "$(uname -s)" = Darwin ] || return 0
	hdiutil attach -nomount -readonly -imagekey diskimage-class=CRawDiskImage "$1" >"$1.devices"
	read -r disk _ <"$1.devices"
	/sbin/fsck_apfs -n "$disk" >"$1.fsck" 2>&1 || status=1
	if grep -iE 'warning|error|invalid' "$1.fsck"; then
		status=1
		cat "$1.devices"
	fi
	hdiutil detach "$disk" >/dev/null
	return "$status"
}

# fsck_apfs passes containers that the kernel of macOS does not mount, so it has to
# do that too, and show the names, the contents and the links of the directory.
contents() { # contents <directory>
	(cd "$1" && find . | LC_ALL=C sort &&
		find . -type f -exec cksum {} + | LC_ALL=C sort &&
		find . -type l -exec readlink {} \; | LC_ALL=C sort)
}
mounted() { # mounted <image> <directory>
	local at=$1.mounted status=0
	[ "$(uname -s)" = Darwin ] || return 0
	mkdir "$at"
	hdiutil attach -readonly -nobrowse -mountpoint "$at" \
		-imagekey diskimage-class=CRawDiskImage "$1" >"$1.volumes" || return 1
	contents "$at" >"$1.shown"
	contents "$2" >"$1.wanted"
	cmp "$1.shown" "$1.wanted" || status=1
	hdiutil detach "$at" >/dev/null
	return "$status"
}

number() { # number <image> <offset> <bytes>
	od -An -v -tu"$3" -j"$2" -N"$3" "$1" | tr -d ' '
}
# The space manager is the first block after the checkpoint descriptors.
used() { # used <image>: its blocks less the free ones
	local space=$((4096 * (1 + $(number "$1" 104 4))))
	echo $(($(number "$1" $((space + 48)) 8) - $(number "$1" $((space + 72)) 8)))
}

good() { # good <name> <directory> [option]...
	local name=$1 from=$2 status=0
	shift 2
	"$dir/mkapfs" "$@" "$from" "$dir/$name.img" &&
		"$dir/check" "$dir/$name.img" "$from" >"$dir/$name.log" &&
		fsck "$dir/$name.img" && mounted "$dir/$name.img" "$from" || status=1
	[ "$status" -eq 0 ] || head -30 "$dir/$name.log" "$dir/$name.img.fsck" 2>/dev/null || true
	result "$name" "$status"
}

refused() { # refused <name> <words> <directory> [option]...
	local name=$1 words=$2 from=$3 status=0
	shift 3
	if "$dir/mkapfs" "$@" "$from" "$dir/$name.img" 2>"$dir/$name.err"; then status=1; fi
	grep -q -- "$words" "$dir/$name.err" || status=1
	result "$name" "$status"
}

# Enough entries for trees of three levels, and one of each kind of thing.
t=$dir/tree
mkdir -p "$t/bin" "$t/usr/lib/deep/er" "$t/dev" "$t/many"
cp "$root/Boot/mkapfs/mkapfs.c" "$t/usr/lib/program"
chmod 4755 "$t/usr/lib/program"
ln "$t/usr/lib/program" "$t/bin/program"
ln "$t/usr/lib/program" "$t/bin/another"
ln -s ../usr/lib/program "$t/bin/link"
ln -s / "$t/usr/lib/deep/er/slash"
: >"$t/empty"
chmod 1777 "$t/dev"
printf x >"$t/é漢😀.txt"
printf c >"$t/$(printf '\315\205\315\213')"
printf d >"$t/new-$(printf '\340\242\227')"
printf '%4096s' '' >"$t/one block"
printf '%4097s' '' >"$t/one block and a byte"
long=$(printf '%0255d' 0)
echo long >"$t/many/$long"
for i in $(seq 1 6000); do echo "$i" >"$t/many/${long:0:60}-$i"; done
good tree "$t"
good sensitive "$t" -c -n "Another Name"

# Compressed: what fits in an attribute, chunks of every kind, sizes around a
# chunk's, runs, distances far and near, and what does not become smaller.
z=$dir/packed
mkdir -p "$z"
cp "$root/Kernel/libapfs/src"/*.c "$z"
cp "$dir/check" "$z/program"
gzip -9 <"$dir/check" >"$z/no smaller"
for size in 1 4 15 16 17 300 4096 65535 65536 65537 131072 200000; do
	head -c "$size" "$dir/check" >"$z/program-$size"
	head -c "$size" "$root/Boot/mkapfs/mkapfs.c" >"$z/text-$size"
	truncate -s "$size" "$z/zeros-$size" 2>/dev/null || mkfile -n "$size" "$z/zeros-$size"
	head -c "$size" "$z/no smaller" >"$z/dense-$size"
done
cat "$z/dense-65536" "$z/text-65536" "$z/dense-65536" >"$z/mixed"
good packed "$z" -z
good plain "$z"
status=0
[ "$(used "$dir/packed.img")" -lt "$(used "$dir/plain.img")" ] || status=1
grep -q '^check: compressed files: [1-9]' "$dir/packed.log" || status=1
result smaller "$status"
good packed-tree "$t" -z

mkdir -p "$dir/none" "$dir/large"
good empty "$dir/none"
# Across a chunk's end, with chunks after it that nothing uses.
truncate -s 140M "$dir/large/zeros" 2>/dev/null || mkfile -n 140m "$dir/large/zeros"
good chunks "$dir/large" -s 700
# More chunks than one block of chunk information holds.
if [ "$(uname -s)" = Linux ]; then
	good disk "$dir/none" -s 20000
else
	elsewhere 1 "an image of 20000 MiB takes its whole size"
fi

# The sizes that newfs_apfs of macOS gives a container: descriptor and data blocks, volumes,
# nodes for each of them, nodes of the pool's queue and of the main one, pool blocks.
sizes() { # sizes <image> <first block of the space manager>
	local space=$(($2 * 4096))
	echo "$(number "$1" 104 4) $(number "$1" 108 4) $(number "$1" 180 4) $(number "$1" 1316 4)" \
		"$(number "$1" $((space + 224)) 2) $(number "$1" $((space + 264)) 2)" \
		"$(number "$1" $((space + 152)) 8)"
}
while read -r mebibytes want; do
	if [ "$(uname -s)" != Linux ] && [ "$mebibytes" -gt 1024 ]; then
		elsewhere 1 "an image of $mebibytes MiB takes its whole size"
		continue
	fi
	status=0
	"$dir/mkapfs" -s "$mebibytes" "$dir/none" "$dir/size-$mebibytes.img"
	have=$(sizes "$dir/size-$mebibytes.img" $((1 + ${want%% *})))
	if [ "$have" != "$want" ]; then
		echo "mkapfs: $mebibytes MiB: $have, and macOS writes $want"
		status=1
	fi
	result "size-$mebibytes" "$status"
done <<-SIZES
	4 8 52 1 1 1 1 6
	17 8 52 1 1 1 1 6
	18 8 124 1 3 1 3 6
	64 8 160 1 4 1 4 6
	96 8 232 1 6 1 6 6
	128 8 304 1 8 1 8 6
	129 8 304 1 8 1 8 9
	256 8 332 1 8 1 15 9
	512 8 388 1 8 1 29 15
	576 12 660 2 8 1 33 18
	1024 16 992 2 8 1 116 27
	2048 24 1964 4 8 1 231 51
	4096 48 4112 8 8 1 512 99
	8192 68 6160 16 8 1 512 195
	16384 108 10256 32 8 1 512 390
	32768 188 18448 64 8 1 512 777
	51200 280 27672 100 8 3 512 1212
	131072 280 27672 100 8 3 512 3099
SIZES
# At the edges of those, macOS takes the container.
good smallest "$dir/none" -s 4
good below "$dir/none" -s 17
good above "$dir/none" -s 18

# The same directory at another path, copied at another time.
cp -R "$dir/tree/usr" "$dir/usr-1"
sleep 1
cp -R "$dir/tree/usr" "$dir/usr-2"
"$dir/mkapfs" "$dir/usr-1" "$dir/usr-1.img"
"$dir/mkapfs" "$dir/usr-2" "$dir/usr-2.img"
status=0
cmp "$dir/usr-1.img" "$dir/usr-2.img" || status=1
result reproducible "$status"
# Other contents, another container: bytes 72 to 88 are its UUID.
echo >>"$dir/usr-2/lib/program"
"$dir/mkapfs" "$dir/usr-2" "$dir/usr-3.img"
status=0
if cmp -s <(head -c 88 "$dir/usr-1.img" | tail -c 16) <(head -c 88 "$dir/usr-3.img" | tail -c 16); then
	status=1
fi
result uuid "$status"

mkdir -p "$dir/case" "$dir/marks" "$dir/pipe"
echo a >"$dir/case/Name"
echo b >"$dir/case/name"
if [ "$(cat "$dir/case/Name")" = a ]; then
	refused case "the same name" "$dir/case"
	good case-sensitive "$dir/case" -c
else
	elsewhere 2 "names that differ in case are one"
fi
# One letter, composed and as a letter with a mark: one name on either volume.
printf a >"$dir/marks/$(printf 'e\314\201')"
printf b >"$dir/marks/$(printf '\303\251')"
if [ "$(cat "$dir/marks"/*)" = ab ] || [ "$(cat "$dir/marks"/*)" = ba ]; then
	refused marks "the same name" "$dir/marks"
	refused marks-sensitive "the same name" "$dir/marks" -c
else
	elsewhere 2 "names that differ in composition are one"
fi
if [ "$(uname -s)" = Linux ]; then
	mkdir -p "$dir/bytes" "$dir/outside17" "$dir/plane15"
	: >"$dir/bytes/$(printf 'a\377')"
	: >"$dir/outside17/$(printf '\340\242\217')"
	: >"$dir/plane15/$(printf '\363\260\200\200')"
	refused bytes "not UTF-8" "$dir/bytes"
	refused outside17 "Unicode 16.0" "$dir/outside17"
	refused plane15 "Unicode 16.0" "$dir/plane15"
else
	elsewhere 3 "every name is UTF-8 and inside Unicode 16.0"
fi
mkfifo "$dir/pipe/fifo"
refused fifo "not a file" "$dir/pipe"
refused small "does not fit" "$dir/large" -s 100
refused tiny "at least 4 MiB" "$dir/none" -s 3
refused huge "too large" "$dir/none" -s 4000000
refused size "not a size" "$dir/none" -s 1x
refused missing "No such file" "$dir/not-there"

# The checker sees damage: one bit of a bitmap, one byte of a file.
damaged() { # damaged <name> <block> <byte>
	local status=0
	cp "$dir/usr-1.img" "$dir/$1.img"
	printf '%b' "$3" | dd of="$dir/$1.img" bs=4096 seek="$2" conv=notrunc 2>/dev/null
	if "$dir/check" "$dir/$1.img" "$dir/usr-1" >"$dir/$1.log"; then status=1; fi
	result "$1" "$status"
}
# After the checkpoint area and the pool's 16 bitmaps: a block of chunks, the chunk's
# bitmap, room for two more of each, and the first file.
pool=$((1 + $(number "$dir/usr-1.img" 104 4) + $(number "$dir/usr-1.img" 108 4) + 16))
damaged bitmap $((pool + 1)) '\0376'
damaged contents $((pool + 6)) X

echo "mkapfs: $passed passed, $failed failed, $other not possible here"
[ "$failed" -eq 0 ]
if [ "$other" -ne 0 ] && [ "$(uname -s)" = Linux ]; then
	echo "mkapfs: Linux has to run every check" >&2
	exit 1
fi
echo "mkapfs: $((passed + other)) checks, 0 failed"
