#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Boot/mkapfs: images of several directories and sizes, each read back by
# check.c, which also accounts for every block; what must be refused; and the
# same bytes for the same directory. On macOS, fsck_apfs judges them too.
set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
root=$(cd "$here/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/mkapfs.XXXXXX")}
mkdir -p "$dir"
flags=(-std=gnu17 -g -O1 -Wall -Wextra -Werror -Wshadow
	"-fsanitize=address,undefined" -fno-sanitize-recover=undefined -I"$root/Kernel/libapfs/include")
core=$root/Kernel/libapfs/src
clang "${flags[@]}" -Wconversion -o "$dir/mkapfs" "$root/Boot/mkapfs/mkapfs.c" \
	"$core/fletcher.c" "$core/hash.c" "$core/unicode_tables.c"
clang "${flags[@]}" -o "$dir/check" "$here/check.c" "$core"/*.c

passed=0
failed=0
export SOURCE_DATE_EPOCH=1700000000

result() { # result <name> <status>
	if [ "$2" -eq 0 ]; then
		passed=$((passed + 1))
	else
		failed=$((failed + 1))
		echo "mkapfs: $1: FAILED"
	fi
}

fsck() { # fsck <image>
	local disk status=0
	[ "$(uname -s)" = Darwin ] || return 0
	disk=$(hdiutil attach -nomount -readonly -imagekey diskimage-class=CRawDiskImage "$1")
	disk=${disk%%[[:space:]]*}
	/sbin/fsck_apfs -n "$disk" >"$1.fsck" 2>&1 || status=1
	if grep -iE 'warning|error|invalid' "$1.fsck"; then status=1; fi
	hdiutil detach "$disk" >/dev/null
	return "$status"
}

good() { # good <name> <directory> [option]...
	local name=$1 from=$2 status=0
	shift 2
	"$dir/mkapfs" "$@" "$from" "$dir/$name.img" &&
		"$dir/check" "$dir/$name.img" "$from" >"$dir/$name.log" &&
		fsck "$dir/$name.img" || status=1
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
printf '%4096s' '' >"$t/one block"
printf '%4097s' '' >"$t/one block and a byte"
long=$(printf '%0255d' 0)
echo long >"$t/many/$long"
for i in $(seq 1 6000); do echo "$i" >"$t/many/${long:0:60}-$i"; done
good tree "$t"
good sensitive "$t" -c -n "Another Name"

mkdir -p "$dir/none" "$dir/large"
good empty "$dir/none"
# Across a chunk's end, with chunks after it that nothing uses.
truncate -s 140M "$dir/large/zeros" 2>/dev/null || mkfile -n 140m "$dir/large/zeros"
good chunks "$dir/large" -s 700
# More chunks than one block of chunk information holds.
[ "$(uname -s)" = Darwin ] || good disk "$dir/none" -s 20000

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
fi
# One letter, composed and as a letter with a mark: one name on either volume.
printf a >"$dir/marks/$(printf 'e\314\201')"
printf b >"$dir/marks/$(printf '\303\251')"
if [ "$(cat "$dir/marks"/*)" = ab ] || [ "$(cat "$dir/marks"/*)" = ba ]; then
	refused marks "the same name" "$dir/marks"
	refused marks-sensitive "the same name" "$dir/marks" -c
fi
if [ "$(uname -s)" = Linux ]; then
	mkdir -p "$dir/bytes"
	: >"$dir/bytes/$(printf 'a\377')"
	refused bytes "not UTF-8" "$dir/bytes"
fi
mkfifo "$dir/pipe/fifo"
refused fifo "not a file" "$dir/pipe"
refused small "does not fit" "$dir/large" -s 100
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
damaged bitmap 150 '\0376'
damaged contents 155 X

echo "mkapfs: $passed passed, $failed failed"
[ "$failed" -eq 0 ]
