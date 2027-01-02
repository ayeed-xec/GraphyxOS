#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# WP0.5: a gate that cannot fail proves nothing, so each gate is planted with
# the defect it exists to catch, in a throwaway git tree of its own. Every gate
# resolves its root from its own path, which is what lets it run there.
set -uo pipefail

root=$(CDPATH="" cd -- "$(dirname -- "$0")/../.." && pwd)
# A fresh directory per run, under BUILD_DIR when it is set; it is kept, so
# a failed run can be read afterwards (AGENTS.md). Each plant goes into a copy
# of its fixture tree, so nothing is ever removed to undo one.
base=${BUILD_DIR:-$root/build}/planted
mkdir -p "$base" || exit 1
work=$(mktemp -d "$base/run.XXXXXX") || exit 1

# The layout gate's fixture is the declared layout itself, so it needs the gate,
# its table and the prose the table is checked against. Captured here because a
# licence check below assigns root inside a subshell, after which shellcheck
# cannot vouch for root in this script (SC2031).
layout_gate_src=$root/Tools/ci/check-layout.sh
layout_table_src=$root/Tools/ci/layout.txt
layout_doc_src=$root/Docs/DESIGN.md

passed=0
failed=0
out=""
notice=0

ok() {
	passed=$((passed + 1))
	echo "ok: $1"
}

bad() {
	failed=$((failed + 1))
	echo "FAIL: $1" >&2
}

note() {
	notice=$((notice + 1))
	echo "notice: $1"
}

# fresh <name> <gate>: a git tree holding a copy of one gate and of the
# licence policy and VENDORS reader it sources.
fresh() {
	local d=$work/$1
	mkdir -p "$d/Tools/ci" "$d/Manifests/mig/scanner" "$d/Boot"
	cp "$root/Tools/ci/$2" "$d/Tools/ci/$2"
	cp "$root/Tools/ci/licence-policy.sh" "$root/Tools/ci/licence-policy.txt" \
		"$root/Tools/ci/vendors.sh" "$root/Tools/ci/testspec.sh" "$d/Tools/ci/"
	# The gates that walk the tree read VENDORS to skip the vendored trees, so a
	# fixture without one fails on the read before it judges the plant.
	cp "$root/VENDORS" "$d/VENDORS"
	# The host-tool gate also fails when the hand-written lexer is gone, which
	# would make every other plant pass on the wrong error.
	printf '// SPDX-License-Identifier: BSD-2-Clause\n' >"$d/Manifests/mig/scanner/lexxer.c"
	git init -q "$d"
	git -C "$d" config user.email tests@example.invalid
	git -C "$d" config user.name tests
	printf '%s\n' "$d"
}

# run_out <command>...: run it with its output in a new file, named by $out.
run_out() {
	out=$(mktemp "$work/out.XXXXXX")
	"$@" >"$out" 2>&1
}

# testspec_in <function> <argument>...: a testspec.sh function, in a subshell
# because the reader exits on a spec it cannot read.
testspec_in() {
	(. "$root/Tools/ci/testspec.sh" && "$@")
}

# copy_of <tree> <name>: a copy of a fixture tree to plant one defect in.
copy_of() {
	cp -a "$1" "$work/$2"
	printf '%s\n' "$work/$2"
}

commit_all() {
	git -C "$1" add -A
	git -C "$1" commit -qm fixture
}

# expect_clean <gate> <name>: exit 0, so the plant below is the only difference.
expect_clean() {
	local gate=$1 name=$2
	shift 2
	if run_out "$gate" "$@"; then ok "$name"; else
		bad "$name: clean tree rejected"
		cat "$out" >&2
	fi
}

# expect_caught <gate> <name> <file that must be named> [<gate argument>...]:
# non-zero exit and the planted file named in the message.
expect_caught() {
	local gate=$1 name=$2 planted=$3
	shift 3
	if run_out "$gate" "$@"; then
		bad "$name: the planted defect was accepted"
	elif ! grep -qF "$planted" "$out"; then
		bad "$name: failed but never named $planted"
		cat "$out" >&2
	else
		ok "$name"
	fi
}

test_host_tool_gate() {
	local d p gate=Tools/ci/check-host-tools.sh
	d=$(fresh host check-host-tools.sh)
	cp "$root/Manifests/mig/scanner/lexxer.c" "$d/Manifests/mig/scanner/"
	printf '#!/bin/bash\necho building\n' >"$d/Boot/good.sh"
	commit_all "$d"
	expect_clean "$d/$gate" "host-tool gate passes a clean tree"

	p=$(copy_of "$d" host-gcc)
	printf '#!/bin/bash\ngcc -o out in.c\n' >"$p/Boot/planted.sh"
	commit_all "$p"
	expect_caught "$p/$gate" "host-tool gate catches gcc" Boot/planted.sh

	# The gate scans for command position, so the planted file is written with
	# the program name supplied rather than spelled out in this line.
	p=$(copy_of "$d" host-sed)
	# shellcheck disable=SC2016 # the planted file needs a literal $(...) body
	printf '#!/bin/bash\nout=$(%s -n 1p in.txt)\n' sed >"$p/Boot/planted.sh"
	commit_all "$p"
	expect_caught "$p/$gate" "host-tool gate catches sed" Boot/planted.sh

	# The build files were never scanned before: a literal pathspec matches only
	# the repository root, so the gate has to name them with glob magic.
	p=$(copy_of "$d" host-makefile)
	mkdir -p "$p/Tools/sub"
	printf 'all:\n\tgcc -o out in.c\n' >"$p/Tools/sub/Makefile"
	commit_all "$p"
	expect_caught "$p/$gate" "host-tool gate catches a Tools/ Makefile that runs gcc" Tools/sub/Makefile

	p=$(copy_of "$d" host-containerfile)
	mkdir -p "$p/Tools/sub"
	printf 'FROM ubuntu:24.04\nRUN apt-get update\n' >"$p/Tools/sub/Containerfile"
	commit_all "$p"
	expect_caught "$p/$gate" "host-tool gate catches apt-get in an unnamed Containerfile" Tools/sub/Containerfile

	# The GAP-63 exemption is gone with the sed: a stage-1 script that reaches
	# for it is caught like any other.
	p=$(copy_of "$d" host-stage1)
	mkdir -p "$p/Tools/toolchain/llvm"
	# shellcheck disable=SC2016 # the planted file needs a literal $(...) body
	printf '#!/bin/bash\npin=$(%s -n 1p in.txt)\n' sed >"$p/Tools/toolchain/llvm/key.sh"
	commit_all "$p"
	expect_caught "$p/$gate" "host-tool gate catches sed in a stage-1 script" Tools/toolchain/llvm/key.sh
	# shellcheck disable=SC2016 # the planted file needs a literal $(...) body
	printf '#!/bin/bash\nout=$(%s -n 1p in.txt)\n' sed >"$p/Tools/toolchain/planted.sh"
	commit_all "$p"
	expect_caught "$p/$gate" "host-tool gate still catches sed beside it" Tools/toolchain/planted.sh
}

# reported <path>: the line numbers of <path> the last gate run named.
reported() {
	grep -oE "^$1:[0-9]+:" "$out" | cut -d: -f2
}

# Tests/gates/host-tool-plants.txt holds the files. Each caught file goes into
# a copy of the clean tree alone and must have every line it lists (all of
# them when it lists none) reported, so a form the gate misses cannot hide
# behind another it catches on the same run.
test_host_tool_forms() {
	local d p held line verdict path lines n missed i=0
	local -a caught=() expected=()
	d=$(fresh forms check-host-tools.sh)
	held=$work/forms-held
	path=""
	while IFS= read -r line; do
		case $line in
		'== '*)
			read -r _ verdict path lines <<<"$line"
			if [ "$verdict" = caught ]; then
				caught+=("$path")
				expected+=("$lines")
				path=$held/$path
			else
				path=$d/$path
			fi
			mkdir -p "$(dirname "$path")"
			: >"$path"
			;;
		*) [ -z "$path" ] || printf '%s\n' "$line" >>"$path" ;;
		esac
	done <"$root/Tests/gates/host-tool-plants.txt"
	commit_all "$d"
	expect_clean "$d/Tools/ci/check-host-tools.sh" "host-tool gate passes messages, case patterns and name lists"

	for path in "${caught[@]}"; do
		lines=${expected[i]}
		i=$((i + 1))
		p=$(copy_of "$d" "forms-$i")
		mkdir -p "$(dirname "$p/$path")"
		cp "$held/$path" "$p/$path"
		commit_all "$p"
		run_out "$p/Tools/ci/check-host-tools.sh"
		[ -n "$lines" ] || lines=$(seq 1 "$(wc -l <"$p/$path")")
		missed=$(comm -23 <(tr ' ' '\n' <<<"$lines" | sort) <(reported "$path" | sort -u) | sort -n)
		if [ -n "$missed" ]; then
			for n in $missed; do
				bad "host-tool gate missed $path:$n: $(head -n "$n" "$p/$path" | tail -n 1)"
			done
		else
			ok "host-tool gate reports the planted lines of $path"
		fi
	done
}

# test.toml is read by testspec.sh for the gates and the host-tool gate; it
# must read every string form forge reads and stop on what it cannot.
test_testspec() {
	local d spec n=0
	d=$work/specs
	mkdir -p "$d/a" "$d/b" "$d/c"
	cat >"$d/a/test.toml" <<-'EOF'
		name = 'quoted' # a literal string
		kind = 'script'
		run = "echo \"x\""
		arches = ["x86_64", 'arm64']
		timeout = 5
	EOF
	printf 'name = "smoke"\nkind = "qemu"\n' >"$d/b/test.toml"
	printf 'name = "fixture"\n' >"$d/c/test.toml"
	if run_out testspec_in testspec_names qemu "$d/a/test.toml" "$d/b/test.toml" "$d/c/test.toml" &&
		[ "$(cat "$out")" = quoted ]; then
		ok "test.toml reader keeps kind = 'script' and leaves out qemu and kindless specs"
	else
		bad "test.toml reader: expected only 'quoted', got: $(cat "$out")"
	fi
	for spec in 'kind = """script"""' 'run = "a\qb"' '[test]' 'name.x = "a"' 'nmae = "a"'; do
		n=$((n + 1))
		mkdir -p "$d/bad-$n"
		printf '%s\n' "$spec" >"$d/bad-$n/test.toml"
		if run_out testspec_in testspec_read "$d/bad-$n/test.toml"; then
			bad "test.toml reader: read '$spec' instead of refusing it"
		else
			ok "test.toml reader refuses '$spec'"
		fi
	done
}

test_spdx_gate() {
	local d p f gate=Tools/ci/check-spdx.sh
	d=$(fresh spdx check-spdx.sh)
	printf '# SPDX-License-Identifier: BSD-2-Clause\nLICENSE\nTests/fixtures/mig/golden/stubUser.c\n' \
		>"$d/Tools/ci/spdx-exempt.txt"
	printf 'BSD 2-Clause License\n' >"$d/LICENSE"
	mkdir -p "$d/Tests/fixtures/mig/golden"
	printf '/* stub generated by mig */\n' >"$d/Tests/fixtures/mig/golden/stubUser.c"
	printf '// SPDX-License-Identifier: BSD-2-Clause\nint main(void) { return 0; }\n' >"$d/main.c"
	# APSL 1.0 and 2.0 are allowed (ADR-22); Apple's own files carry them.
	printf '/*\n * SPDX-License-Identifier: APSL-2.0\n */\n' >"$d/apsl.h"
	commit_all "$d"
	expect_clean "$d/$gate" "SPDX gate passes licensed files, an APSL-2.0 header and the exempt ones"

	# spdx_plant <name> <path> <printf format> [<argument>...]: <path> written
	# into a copy of the clean tree; prints the copy.
	spdx_plant() {
		local p
		p=$(copy_of "$d" "spdx-$1")
		mkdir -p "$(dirname "$p/$2")"
		# shellcheck disable=SC2059 # the format is the caller's fixture
		printf "${@:3}" >"$p/$2"
		commit_all "$p"
		printf '%s\n' "$p"
	}

	p=$(spdx_plant main main.c 'int main(void) { return 0; }\n')
	expect_caught "$p/$gate" "SPDX gate catches a missing header" main.c
	p=$(spdx_plant helper Tests/fixtures/mig/golden/helper.c 'int helper(void) { return 0; }\n')
	expect_caught "$p/$gate" "SPDX gate catches a missing header beside mig's golden stubs" Tests/fixtures/mig/golden/helper.c

	# GAP-57: the gate used to look only at a list of extensions, so a
	# document, an assembly file or a linker script went unread.
	for f in Docs/notes.md Boot/start.S Boot/kernel.ld; do
		p=$(spdx_plant "${f##*.}" "$f" 'no licence here\n')
		expect_caught "$p/$gate" "SPDX gate catches a missing header in ${f##*.}" "$f"
	done

	p=$(spdx_plant svg Docs/diagram.svg '<!-- SPDX-License-Identifier: GPL-2.0-only -->\n<svg/>\n')
	expect_caught "$p/$gate" "SPDX gate refuses a copyleft header" Docs/diagram.svg

	# An exemption waives the header, not the licence: a header the file has
	# is judged, and without one a GPL text is refused.
	p=$(spdx_plant licence-header LICENSE '#!/bin/sh\n# SPDX-License-Identifier: GPL-2.0-only\n')
	expect_caught "$p/$gate" "SPDX gate judges the header of an exempt file" "LICENSE: SPDX licence"
	p=$(spdx_plant licence-gpl LICENSE 'Preamble\n\n    GNU General Public License\n')
	expect_caught "$p/$gate" "SPDX gate refuses a GPL text in an exempt file" "licence text names GPL"
	# The cases license.rs's unit test holds: the LGPL-2.0 and CC BY-SA 4.0
	# titles, and GPL-2.0's preamble, which names the Library GPL as well.
	p=$(spdx_plant licence-lgpl LICENSE '    GNU LIBRARY GENERAL PUBLIC LICENSE\n    Version 2, June 1991\n')
	expect_caught "$p/$gate" "SPDX gate refuses an LGPL-2.0 text" "licence text names LGPL"
	p=$(spdx_plant licence-ccbysa LICENSE 'Attribution-ShareAlike 4.0 International Public License\n')
	expect_caught "$p/$gate" "SPDX gate refuses a CC BY-SA 4.0 text" "licence text names CC-BY-SA"
	p=$(spdx_plant licence-gfdl LICENSE '                GNU Free Documentation License\n                 Version 1.3, 3 November 2008\n')
	expect_caught "$p/$gate" "SPDX gate refuses a GFDL text" "licence text names GFDL"
	p=$(spdx_plant licence-both LICENSE 'GNU GENERAL PUBLIC LICENSE\n\n(Some other Free Software Foundation software is covered by\nthe GNU Library General Public License instead.)\n')
	expect_caught "$p/$gate" "SPDX gate names every family a text holds" "licence text names LGPL, GPL"

	# forge reads the same bytes: a NUL in the window is refused, not dropped,
	# and the two header lines must end within the first 8192 bytes.
	p=$(spdx_plant nul nul.c '// SPDX-License-Identifier: BSD-2-Clause\n\0int x;\n')
	expect_caught "$p/$gate" "SPDX gate refuses a NUL in the header window" "nul.c: a NUL byte"
	p=$(spdx_plant long long.c '// %s\n// SPDX-License-Identifier: BSD-2-Clause\n' "$(printf 'x%.0s' {1..8192})")
	expect_caught "$p/$gate" "SPDX gate refuses a header past 8192 bytes" "long.c: the first 2 lines"

	# A git that cannot list the files must not read as a clean tree.
	if run_out env GIT_DIR=/nonexistent "$d/$gate"; then
		bad "SPDX gate passed with no file list from git"
	elif ! grep -qF 'git ls-files failed' "$out"; then
		bad "SPDX gate failed without git ls-files but never said so"
		cat "$out" >&2
	else
		ok "SPDX gate fails when git ls-files fails"
	fi

	# An exemption that outlives its file would cover whatever lands there next.
	p=$(fresh spdx-orphan check-spdx.sh)
	printf '# SPDX-License-Identifier: BSD-2-Clause\nLICENSE\n' >"$p/Tools/ci/spdx-exempt.txt"
	commit_all "$p"
	expect_caught "$p/$gate" "SPDX gate refuses an exemption with no file" LICENSE
}

test_format_gate() {
	local d pin have
	d=$(fresh format check-format.sh)
	cp "$root/Tools/ci/Containerfile" "$d/Tools/ci/"
	cp "$root/.clang-format" "$d/"
	printf 'int f(int x){return x*2;}\n' >"$d/main.c"
	clang-format -i "$d/main.c"
	commit_all "$d"

	pin=$(grep -oE 'clang-format-[0-9]+' "$root/Tools/ci/Containerfile" | head -n1)
	pin=${pin##*-}
	have=$(clang-format --version)
	have=${have##*version }
	have=${have%%.*}
	if [ "$pin" != "$have" ]; then
		# The gate refuses a formatter the image does not pin, and that refusal
		# is itself worth proving here; the formatting plant runs in the image.
		expect_caught "$d/Tools/ci/check-format.sh" "format gate refuses clang-format $have (image pins $pin)" Containerfile
		note "formatting plant runs in the gate image, where clang-format $pin is installed"
		return 0
	fi

	expect_clean "$d/Tools/ci/check-format.sh" "format gate passes a formatted file"

	printf 'int g(int x) {\n        return x;\n}\n' >"$d/main.c"
	commit_all "$d"
	expect_caught "$d/Tools/ci/check-format.sh" "format gate catches an unformatted file" main.c
	clang-format -i "$d/main.c"

	mkdir -p "$d/Tools/forge/src"
	printf 'fn main() {\n    println!("{}", 1);\n}\n' >"$d/Tools/forge/src/main.rs"
	commit_all "$d"
	expect_clean "$d/Tools/ci/check-format.sh" "format gate passes a formatted Rust file"
	printf 'fn main(){println!("{}",1);}\n' >"$d/Tools/forge/src/main.rs"
	commit_all "$d"
	expect_caught "$d/Tools/ci/check-format.sh" "format gate catches a rustfmt diff" Tools/forge/src/main.rs
}

# commit <dir> <author> <message>: one empty commit; prints its hash.
commit() {
	local email=${2##*<}
	git -C "$1" -c user.name="${2% <*}" -c user.email="${email%>}" commit -q --allow-empty -m "$3"
	git -C "$1" rev-parse HEAD
}

test_commit_gate() {
	local d p gate=Tools/ci/check-commit-subjects.sh base sha me message n=0
	d=$(fresh commits check-commit-subjects.sh)
	cp "$root/Tools/ci/commit-owner" "$d/Tools/ci/"
	read -r me <"$root/Tools/ci/commit-owner"
	commit "$d" "$me" 'ci: the fixture' >/dev/null
	base=$(git -C "$d" rev-parse HEAD)

	if run_out "$d/$gate" "$base..HEAD" && grep -qF 'holds no commit' "$out"; then
		ok "commit gate says when the range is empty"
	else
		bad "commit gate: an empty range was not reported as empty"
		cat "$out" >&2
	fi
	if run_out "$d/$gate" "nosuchref..HEAD"; then
		bad "commit gate: a range git cannot read passed"
	else
		ok "commit gate fails on a range git cannot read"
	fi

	p=$(copy_of "$d" commit-good)
	commit "$p" "$me" $'ci: check the planted commits\n\nThe parser is generated by byacc.\nGenerated by byacc from grammar.y' >/dev/null
	expect_clean "$p/$gate" "commit gate passes a scoped subject and parsers generated by byacc" "$base..HEAD"

	# SYSTEM-DESIGN.md 2.7, commit identity: each message below credits a
	# co-author or says how the change was produced, or breaks a subject rule.
	for message in \
		$'ci: fix\n\nCo-authored-by: Someone <x@example.com>' \
		$'ci: fix\n\n  Co-Authored-By: Someone <x@example.com>' \
		$'ci: fix\n\nCo-developed-by: Someone <x@example.com>' \
		$'ci: fix\n\nAssisted-by: Some Tool' \
		$'ci: fix\n\nGenerated with [Some Tool](https://example.com)' \
		$'ci: fix\n\nGenerated with Cursor' \
		$'ci: fix\n\nMade with Aider' \
		$'ci: fix\n\nGenerated by Cursor' \
		$'ci: fix\n\nHelped-by: Cursor' \
		$'ci: fix\n\nProduced via Cursor agent' \
		$'ci: fix\n\nGenerated-by: Cursor' \
		$'ci: fix\n\nCodex wrote this patch.' \
		$'ci: fix\n\nPrompted DeepSeek for the regex.' \
		$'ci: fix\n\nWith help from Grok.' \
		$'ci: fix\n\nDrafted with claude-code.' \
		$'ci: fix\n\nWritten with an AI assistant.' \
		$'ci: fix\n\nDrafted by Claude.' \
		$'Fix the thing' \
		"ci: $(printf 'x%.0s' {1..70})"; do
		n=$((n + 1))
		p=$(copy_of "$d" "commit-bad-$n")
		sha=$(commit "$p" "$me" "$message")
		expect_caught "$p/$gate" "commit gate refuses '${message##*$'\n'}'" "${sha:0:10}" "$base..HEAD"
	done
	p=$(copy_of "$d" commit-author)
	sha=$(commit "$p" 'Copilot <copilot@users.noreply.github.com>' 'ci: fix')
	expect_caught "$p/$gate" "commit gate refuses an author who is not the owner" "${sha:0:10}" "$base..HEAD"
	p=$(copy_of "$d" commit-committer)
	git -C "$p" -c user.name=other -c user.email=other@example.invalid commit -q --allow-empty -m 'ci: fix'
	expect_caught "$p/$gate" "commit gate refuses a committer who is not the owner" committer "$base..HEAD"
}

# WP1.3: Kernel/xnu is pristine and every local change is a patch. `forge vendors
# check` compares HEAD's tree id with VENDORS, so an uncommitted edit passes
# there; this gate reads the working tree as well, and holds the manifest and
# provenance to the same pin.
test_pristine_gate() {
	local d gate=Tools/ci/check-xnu-pristine.sh tree src
	d=$work/pristine
	src=$root/Tools/ci
	mkdir -p "$d/Tools/ci" "$d/Kernel/xnu" "$d/Manifests/xnu"
	cp "$src/check-xnu-pristine.sh" "$src/vendors.sh" "$d/Tools/ci/"
	printf 'int x;\n' >"$d/Kernel/xnu/bsd.c"
	git init -q "$d"
	git -C "$d" config user.email tests@example.invalid
	git -C "$d" config user.name tests
	commit_all "$d"
	# The fixture pins the tree it actually has, so the clean case is clean for
	# the same reason the real tree is: VENDORS names that tree.
	tree=$(git -C "$d" rev-parse HEAD:Kernel/xnu)
	cat >"$d/VENDORS" <<-EOF
		[[vendor]]
		name = "xnu"
		path = "Kernel/xnu"
		upstream = "https://github.com/apple-oss-distributions/xnu"
		tag = "xnu-test"
		commit = "0123456789abcdef0123456789abcdef01234567"
		tree = "$tree"
		license = "Apache-2.0"
	EOF
	printf '[vendored]\ntag = "xnu-test"\n' >"$d/Manifests/xnu/manifest.toml"
	printf '* Tag: xnu-test\n* Commit: 0123456789abcdef0123456789abcdef01234567\n' \
		>"$d/Manifests/xnu/PROVENANCE"
	commit_all "$d"

	expect_clean "$d/$gate" "pristine gate passes a clean vendored tree"

	# An edit that is not committed leaves HEAD's tree id alone, which is the
	# whole reason this gate exists next to `forge vendors check`.
	local p
	p=$(copy_of "$d" pristine-edit)
	printf 'int x; /* local change */\n' >"$p/Kernel/xnu/bsd.c"
	expect_caught "$p/$gate" "pristine gate catches an uncommitted edit" \
		Kernel/xnu/bsd.c

	p=$(copy_of "$d" pristine-untracked)
	printf 'int y;\n' >"$p/Kernel/xnu/extra.c"
	expect_caught "$p/$gate" "pristine gate catches an untracked file" \
		Kernel/xnu/extra.c

	# Finder writes .DS_Store into any folder it shows. An ignored one is OS
	# metadata rather than a change to the pinned tree (ADR-53), so it must not
	# fail the gate, and one that is not ignored must still be caught.
	p=$(copy_of "$d" pristine-ds-store)
	printf '.DS_Store\n' >"$p/.gitignore"
	printf 'Bud1\0\0\0\0' >"$p/Kernel/xnu/.DS_Store"
	commit_all "$p"
	expect_clean "$p/$gate" "pristine gate ignores ignored Finder metadata"
	mkdir -p "$p/Kernel/xnu/docs"
	printf 'Bud1\0\0\0\0' >"$p/Kernel/xnu/docs/.DS_Store"
	expect_clean "$p/$gate" "pristine gate ignores Finder metadata in a subdirectory"

	# An untracked .DS_Store is not ignored metadata any more: it would ship.
	p=$(copy_of "$d" pristine-ds-store-plain)
	printf 'Bud1\0\0\0\0' >"$p/Kernel/xnu/.DS_Store"
	expect_caught "$p/$gate" "pristine gate still catches an untracked .DS_Store" \
		Kernel/xnu/.DS_Store

	p=$(copy_of "$d" pristine-committed)
	printf 'int x; /* committed change */\n' >"$p/Kernel/xnu/bsd.c"
	commit_all "$p"
	expect_caught "$p/$gate" "pristine gate catches a committed edit" Kernel/xnu

	p=$(copy_of "$d" pristine-manifest)
	printf '[vendored]\ntag = "xnu-other"\n' >"$p/Manifests/xnu/manifest.toml"
	commit_all "$p"
	expect_caught "$p/$gate" "pristine gate catches a manifest tag drift" \
		Manifests/xnu/manifest.toml

	p=$(copy_of "$d" pristine-provenance)
	printf '* Tag: xnu-test\n* Commit: fedcba9876543210fedcba9876543210fedcba98\n' \
		>"$p/Manifests/xnu/PROVENANCE"
	commit_all "$p"
	expect_caught "$p/$gate" "pristine gate catches a provenance commit drift" \
		Manifests/xnu/PROVENANCE

	# The gate polices the vendored tree, not the repository: work elsewhere is
	# what the rest of the build does all day.
	p=$(copy_of "$d" pristine-elsewhere)
	printf 'int z;\n' >"$p/Kernel/README"
	expect_clean "$p/$gate" "pristine gate ignores changes beside the vendored tree"
}

# shellcheck disable=SC2031 # the licence subshell below taints $out for shellcheck
test_crate_licence_gate() {
	local d p
	d=$(fresh crates check-crate-licenses.sh)

	# A replay shaped like the real thing: cargo's progress on stderr would be
	# mixed in by a `2>&1` capture, and a crate listed twice carries " (*)".
	listing() {
		cat <<-EOF
			    Updating crates.io index
			proc-macro2 v1.0.101 (*)|MIT OR Apache-2.0
			quote v1.0.40|MIT OR Apache-2.0
			nested v1.0.0|(MIT OR Apache-2.0) AND BSD-3-Clause
			exc v1.0.0|Apache-2.0 WITH LLVM-exception
		EOF
	}
	crates=$(mktemp "$work/crates.XXXXXX")
	listing >"$crates"
	if run_out env CRATE_LICENSES_FILE="$crates" "$d/Tools/ci/check-crate-licenses.sh"; then
		ok "crate licence gate passes progress lines, (*) marks, OR, AND and WITH"
	else
		bad "crate licence gate: rejected an accepted listing"
		cat "$out" >&2
	fi

	# GAP-56: a copyleft term refuses the crate whatever the operator, so a
	# dual licence with a GPL branch fails like a GPL-only one. This line used
	# to sit in the passing listing above.
	crates=$(mktemp "$work/crates.XXXXXX")
	printf 'serde v1.0.229|MIT OR GPL-2.0\n' >"$crates"
	if run_out env CRATE_LICENSES_FILE="$crates" "$d/Tools/ci/check-crate-licenses.sh"; then
		bad "crate licence gate: an OR with GPL was accepted"
	elif ! grep -qF 'serde v1.0.229' "$out"; then
		bad "crate licence gate: failed but never named the crate"
	else
		ok "crate licence gate catches GPL inside an OR"
	fi

	crates=$(mktemp "$work/crates.XXXXXX")
	printf 'gpl v1.0.0|GPL-2.0-only\n' >"$crates"
	if CRATE_LICENSES_FILE="$crates" "$d/Tools/ci/check-crate-licenses.sh" >/dev/null 2>&1; then
		bad "crate licence gate: a GPL crate was accepted"
	else
		ok "crate licence gate catches a GPL crate"
	fi

	# A trailing operator leaves a branch that names no licence; it must not be
	# read as an empty id matching the allow list.
	crates=$(mktemp "$work/crates.XXXXXX")
	printf 'dangle v1.0.0|MIT AND\n' >"$crates"
	if CRATE_LICENSES_FILE="$crates" "$d/Tools/ci/check-crate-licenses.sh" >/dev/null 2>&1; then
		bad "crate licence gate: a dangling AND was accepted"
	else
		ok "crate licence gate rejects a dangling operator"
	fi

	# The same cases as license.rs's unit test, so the two readers agree: an
	# expression must parse to its last token, a legacy copyleft spelling is
	# still copyleft, WITH takes only a listed exception, and case folds in
	# ASCII only (LC_ALL is set here to prove the gate does not inherit it).
	for expr in 'MIT SSPL-1.0' 'MIT or SSPL-1.0' 'MIT OR' '(MIT' 'MIT WITH' \
		'MIT OR GPLv2' 'MIT OR LicenseRef-GPL-2.0' 'MIT OR GNU-GPL-2.0' 'MIT OR GPL_2.0' \
		'MIT WITH SSPL-1.0' 'MİT'; do
		crates=$(mktemp "$work/crates.XXXXXX")
		printf 'tail v1.0.0|%s\n' "$expr" >"$crates"
		if LC_ALL=C.UTF-8 CRATE_LICENSES_FILE="$crates" \
			"$d/Tools/ci/check-crate-licenses.sh" >/dev/null 2>&1; then
			bad "crate licence gate: accepted '$expr'"
		else
			ok "crate licence gate refuses '$expr'"
		fi
	done

	# A family followed or preceded by letters is another id, so these pass on
	# their MIT branch, as they do in license.rs.
	crates=$(mktemp "$work/crates.XXXXXX")
	printf 'other v1.0.0|%s\n' 'MIT OR GPLish' 'GPLvanity OR MIT' 'MIT OR xGPL-2.0' \
		'MIT OR GPLGPL-2.0' >"$crates"
	if run_out env CRATE_LICENSES_FILE="$crates" "$d/Tools/ci/check-crate-licenses.sh"; then
		ok "crate licence gate judges GPLish, GPLvanity, xGPL and GPLGPL as other ids"
	else
		bad "crate licence gate: took an id with letters around a family for the family"
		cat "$out" >&2
	fi

	# The policy file has one reading: a line forge would skip must not count here.
	p=$(copy_of "$d" crates-indented)
	printf '  allow SSPL-1.0\n' >>"$p/Tools/ci/licence-policy.txt"
	crates=$(mktemp "$work/crates.XXXXXX")
	printf 'tail v1.0.0|SSPL-1.0\n' >"$crates"
	if CRATE_LICENSES_FILE="$crates" "$p/Tools/ci/check-crate-licenses.sh" >/dev/null 2>&1; then
		bad "crate licence gate: read an indented policy line"
	else
		ok "crate licence gate refuses a policy line forge cannot read"
	fi

	# A CRLF listing leaves `\r` on the licence, which separates tokens on both
	# sides; and called directly, the rule judges every line of an expression.
	crates=$(mktemp "$work/crates.XXXXXX")
	printf 'crlf v1.0.0|MIT\r\n' >"$crates"
	if run_out env CRATE_LICENSES_FILE="$crates" "$d/Tools/ci/check-crate-licenses.sh"; then
		ok "crate licence gate reads a CRLF listing"
	else
		bad "crate licence gate: refused 'MIT' with a carriage return"
		cat "$out" >&2
	fi
	if (root=$d && . "$d/Tools/ci/licence-policy.sh" && licence_verdict x $'MIT\nGPL-2.0') 2>/dev/null; then
		bad "licence rule: judged only the first line of 'MIT<newline>GPL-2.0'"
	else
		ok "licence rule judges every line of an expression"
	fi

	# No licence field on a registry crate is the hole ADR-24 closed: it used
	# to be skipped, which let an unjudged dependency through.
	crates=$(mktemp "$work/crates.XXXXXX")
	printf 'serde v1.0.229|MIT\nnolic v1.0.0|\n' >"$crates"
	if run_out env CRATE_LICENSES_FILE="$crates" "$d/Tools/ci/check-crate-licenses.sh"; then
		bad "crate licence gate: a crate with no licence field was accepted"
	elif ! grep -qF 'nolic v1.0.0' "$out"; then
		bad "crate licence gate: failed on the empty licence but never named the crate"
	else
		ok "crate licence gate catches a registry crate with no licence"
	fi

	# A path crate is the workspace's own code and carries no licence field;
	# it must not be reported as an unjudged dependency.
	crates=$(mktemp "$work/crates.XXXXXX")
	printf 'forge v0.1.0 (/src/Tools/forge)|\nserde v1.0.229|MIT\n' >"$crates"
	if run_out env CRATE_LICENSES_FILE="$crates" "$d/Tools/ci/check-crate-licenses.sh"; then
		ok "crate licence gate lets a path crate through"
	else
		bad "crate licence gate: a path crate was reported as unlicensed"
		cat "$out" >&2
	fi

	# A listing that names no crate proves nothing, and saying OK would be a
	# vacuous pass.
	crates=$(mktemp "$work/crates.XXXXXX")
	printf '    Updating crates.io index\n' >"$crates"
	if CRATE_LICENSES_FILE="$crates" "$d/Tools/ci/check-crate-licenses.sh" >/dev/null 2>&1; then
		bad "crate licence gate: reported OK over an empty listing"
	else
		ok "crate licence gate refuses a listing with no crate"
	fi
}

# shellcheck disable=SC2031 # the licence subshell taints $out for shellcheck
test_host_tool_matrix() {
	local d tool n missed
	local -a deny
	d=$(fresh matrix check-host-tools.sh)
	# The names SYSTEM-DESIGN.md 2.2 and ADR-17 keep out of the build, kept here
	# apart from the gate's own lists, so a name dropped from the gate fails
	# this test. Commas, not blanks, keep the gate from reading the list as
	# commands.
	IFS=, read -r -a deny <<<'gcc,g++,cc,c++,cpp,bison,yacc,make,gmake,m4,patch,gpatch,objcopy,objdump,readelf,ranlib,nm,ld,ld.bfd,ld.gold,gold,ar,as,strip,size,strings,addr2line,c++filt,elfedit,gprof,gdb,autoconf,automake,libtool,gperf,flex,lex,perl,sed,gsed,awk,gawk,grub-mkrescue,grub2-mkimage,busybox,mawk,nawk,perl5.38.2,x86_64-linux-gnu-ld,x86_64-linux-gnu-gcc,cmake,python,python3,apt-get'
	for tool in "${deny[@]}"; do
		printf '%s --version\n' "$tool"
	done >"$d/Boot/planted.sh"
	commit_all "$d"
	if run_out "$d/Tools/ci/check-host-tools.sh"; then
		bad "host-tool gate: accepted a file that invokes every restricted tool"
		return
	fi
	missed=""
	for n in "${!deny[@]}"; do
		grep -qF -- "Boot/planted.sh:$((n + 1)):" "$out" || missed+=" ${deny[n]}"
	done
	if [ -n "$missed" ]; then
		bad "host-tool gate: never named$missed"
	else
		ok "host-tool gate names every restricted tool"
	fi
}

# A kext of a test in a collection that is not for that test.
test_test_kext_gate() {
	local d gate=Tools/ci/check-test-kexts.sh
	d=$(fresh testkext check-test-kexts.sh)
	mkdir -p "$d/Tests/kexts/stop" "$d/Tests/kexts/none"
	printf '<dict>\n\t<key>CFBundleIdentifier</key>\n\t<string>org.example.stop</string>\n</dict>\n' \
		>"$d/Tests/kexts/stop/Info.plist"
	printf '\0<string>com.apple.kpi.libkern</string><string>org.example.stopper</string>\0' >"$d/good.kc"
	printf '\0<string>com.apple.kpi.libkern</string><string>org.example.stop</string>\0' >"$d/bad.kc"
	printf 'packed' >"$d/packed.kc"
	expect_clean "$d/$gate" "test kext gate passes a collection without one" "$d/good.kc"
	expect_caught "$d/$gate" "test kext gate finds one in the second collection" \
		"bad.kc has org.example.stop," "$d/good.kc" "$d/bad.kc"
	expect_caught "$d/$gate" "test kext gate refuses what it cannot read" \
		"no kernel collection that can be read" "$d/packed.kc"
	expect_caught "$d/$gate" "test kext gate refuses a file that is not there" \
		"no kernel collection that can be read" "$d/missing.kc"
	printf '<dict/>\n' >"$d/Tests/kexts/none/Info.plist"
	expect_caught "$d/$gate" "test kext gate refuses a kext without a name" \
		"names no bundle" "$d/good.kc"
}

# shellcheck disable=SC2031 # the licence subshell taints $out for shellcheck
test_licence_notice_gate() {
	local d p sha wording n=0 gate=Tools/ci/check-licence-notices.sh
	local apsl='/* This file is subject to the Apple Public\n * Source License Version 2.0. */\n'
	d=$(fresh notice check-licence-notices.sh)
	mkdir -p "$d/Vendored/whole/src" "$d/Vendored/bare/src" "$d/Vendored/bare/part" "$d/Vendored/bare/kept"
	cat >"$d/VENDORS" <<-'EOF'
		[[vendor]]
		name     = "whole"
		path     = "Vendored/whole"
		license  = "APSL-2.0"

		[[vendor]]
		name     = "bare"
		path     = "Vendored/bare"
		license  = "APSL-2.0"
		prune    = ["src/gone.c"]

		[[vendor]]
		name     = "fetched"
		path     = "build/vendor/fetched"
		license  = "MIT"
		fetch    = true
	EOF
	printf 'copyright and other proprietary notices and\ndisclaimers of Apple as they appear\n' \
		>"$d/Vendored/whole/APPLE_LICENSE"
	printf 'int a;\n' >"$d/Vendored/whole/src/a.c"
	printf '%b' "${apsl}int b;\n" >"$d/Vendored/bare/src/b.c"
	printf 'int c;\n' >"$d/Vendored/bare/part/c.c"
	printf 'MIT text\n' >"$d/Vendored/bare/part/LICENSE"
	printf 'int e;\n' >"$d/Vendored/bare/src/e.c"
	printf 'not source\n' >"$d/Vendored/bare/README"
	printf '/* a proprietary plug */\n' >"$d/Vendored/whole/src/plug.h"
	sha=$(sha256sum "$d/Vendored/whole/src/plug.h")
	# The files of a notice entry are pinned by the sum of their sums.
	pin() { (cd "$d" && sha256sum -- "$@" | sha256sum | cut -d' ' -f1); }
	{
		printf '# reviewed\n'
		printf 'licence\tVendored/bare/part/\tLICENSE:%s\ta part with its own licence\n' \
			"$(sha256sum <"$d/Vendored/bare/part/LICENSE" | cut -d' ' -f1)"
		printf 'notice\tVendored/bare/src/e.c\t1:%s\tone line that declares a number\n' \
			"$(pin Vendored/bare/src/e.c)"
		printf 'wording\tVendored/whole/src/plug.h\t%s\ta plug is called proprietary\n' "${sha%% *}"
	} >"$d/Tools/ci/licence-notices.txt"
	printf 'int k;\n' >"$d/Vendored/bare/kept/k.c"
	(cd "$d" && printf '# kept\n' && sha256sum Vendored/bare/kept/k.c) >"$d/Tools/ci/licence-baseline.txt"
	expect_clean "$d/$gate" "licence notice gate passes covered and reviewed files"

	p=$(copy_of "$d" notice-bare)
	printf '/* Copyright (c) 2020 Apple Inc. All rights reserved. */\nint x;\n' \
		>"$p/Vendored/bare/src/bad.c"
	expect_caught "$p/$gate" "licence notice gate catches a file without a notice" \
		"Vendored/bare/src/bad.c: no licence notice"

	# The baseline names files, not directories, and a line of it that no longer
	# accepts a file has to go. It does not excuse wording.
	p=$(copy_of "$d" notice-baseline-new)
	printf 'int k;\n' >"$p/Vendored/bare/kept/k2.c"
	expect_caught "$p/$gate" "licence notice gate catches a new file beside the baseline" \
		"Vendored/bare/kept/k2.c: no licence notice"
	p=$(copy_of "$d" notice-baseline-stale)
	printf '%b' "${apsl}int k;\n" >"$p/Vendored/bare/kept/k.c"
	expect_caught "$p/$gate" "licence notice gate catches a baseline line that accepts nothing" \
		"licence-baseline.txt:2: Vendored/bare/kept/k.c is gone"
	p=$(copy_of "$d" notice-baseline-changed)
	printf 'int other;\n' >"$p/Vendored/bare/kept/k.c"
	expect_caught "$p/$gate" "licence notice gate pins the content of a baseline file" \
		"Vendored/bare/kept/k.c is not the file that was accepted"
	p=$(copy_of "$d" notice-baseline-wording)
	printf '/* CONFIDENTIAL */\nint k;\n' >"$p/Vendored/bare/kept/k.c"
	expect_caught "$p/$gate" "licence notice gate reads the wording of a baseline file" \
		"Vendored/bare/kept/k.c: says it is confidential"

	# The licence file is what covers a tree: without it, or with an empty one,
	# its files are on their own.
	p=$(copy_of "$d" notice-empty-licence)
	: >"$p/Vendored/whole/APPLE_LICENSE"
	expect_caught "$p/$gate" "licence notice gate does not count an empty licence file" \
		"Vendored/whole/src/a.c: no licence notice"

	# A nested licence file covers nothing until an entry says that it does.
	p=$(copy_of "$d" notice-nested)
	mkdir -p "$p/Vendored/bare/other"
	printf 'MIT text\n' >"$p/Vendored/bare/other/LICENSE"
	printf 'int o;\n' >"$p/Vendored/bare/other/o.c"
	expect_caught "$p/$gate" "licence notice gate wants a review of a nested licence file" \
		"Vendored/bare/other/o.c: no licence notice"

	# A licence file does not excuse wording that contradicts it, whatever the
	# comment markers and lines between the words, and a notice does not either.
	for wording in ' * Apple Confidential' ' * CONFIDENTIAL\n' \
		' * this is an unpublished\n * work of Somebody' ' * PROPRIETARY information' \
		' * SUBJECT\n * TO THE TERMS OF THE SIGNED "X' ' * should not be used\n   for commercial purposes' \
		' * only in accordance with\n * the terms of the agreement with Arm' \
		' * Apple Internal Use Only. Do not redistribute.' ' * It may not be redistributed.' \
		' * Provided under a non-disclosure agreement.' ' * for non-commercial purposes only' \
		' * for evaluation purposes only' ' * for academic, research and internal\n * business purposes only' \
		' * contains trade secrets and may not be copied' 'APPLE_CONFIDENTIAL' \
		' * The CMU software License Agreement specifies\n * the terms and conditions for use and redistribution.' \
		' * The NEXTSTEP Software License Agreement specifies the terms\n * and conditions for redistribution.'; do
		n=$((n + 1))
		p=$(copy_of "$d" "notice-wording-$n")
		printf '%b' "/*\n$wording\n */\nint w;\n" >"$p/Vendored/whole/src/w.c"
		expect_caught "$p/$gate" "licence notice gate catches wording $n under a licence file" \
			"Vendored/whole/src/w.c: says it is confidential"
	done
	p=$(copy_of "$d" notice-wording-notice)
	printf '%b' "$apsl/* CONFIDENTIAL */\n" >"$p/Vendored/bare/src/w.c"
	expect_caught "$p/$gate" "licence notice gate catches wording beside a notice" \
		"Vendored/bare/src/w.c: says it is confidential"
	p=$(copy_of "$d" notice-wording-data)
	printf 'Apple Confidential Profile\0\001\n' >"$p/Vendored/whole/profile.der"
	expect_caught "$p/$gate" "licence notice gate reads files that are not text" \
		"Vendored/whole/profile.der: says it is confidential"
	p=$(copy_of "$d" notice-wording-wide)
	printf 'C\0o\0n\0f\0i\0d\0e\0n\0t\0i\0a\0l\0' >"$p/Vendored/whole/wide.strings"
	expect_caught "$p/$gate" "licence notice gate reads UTF-16" \
		"Vendored/whole/wide.strings: says it is confidential"

	# What looks like a notice and grants nothing, and sources under other names.
	n=0
	for wording in 'SPDX-License-Identifier: NONE' 'SPDX-License-Identifier: CC-BY-NC-4.0' \
		'needs the OpenSSL license' 'written at the University of Illinois'; do
		n=$((n + 1))
		p=$(copy_of "$d" "notice-false-$n")
		printf '/* %s */\nint x;\n' "$wording" >"$p/Vendored/bare/src/bad.c"
		expect_caught "$p/$gate" "licence notice gate refuses false notice $n" \
			"Vendored/bare/src/bad.c: no licence notice"
	done
	for wording in BAD.C bad.proto bad.bash bad; do
		p=$(copy_of "$d" "notice-name-$wording")
		printf '#!/bin/sh\n' >"$p/Vendored/bare/src/$wording"
		expect_caught "$p/$gate" "licence notice gate reads a source called $wording" \
			"Vendored/bare/src/$wording: no licence notice"
	done
	p=$(copy_of "$d" notice-link)
	ln -s a.c "$p/Vendored/whole/src/link.c"
	expect_caught "$p/$gate" "licence notice gate refuses a symbolic link" \
		"Vendored/whole/src/link.c: a symbolic link"
	n=0

	# The sentence of NeXT is superseded by an APSL notice in the same file, and
	# neither `confidentiality` nor a pruned file is a finding.
	p=$(copy_of "$d" notice-fine)
	printf '%b' "$apsl/* The NEXTSTEP Software License Agreement specifies the terms\n * and conditions for redistribution. */\n" \
		>"$p/Vendored/bare/src/next.c"
	printf '/* keeps confidentiality */\n' >"$p/Vendored/whole/src/f.c"
	printf 'int gone;\n' >"$p/Vendored/bare/src/gone.c"
	expect_clean "$p/$gate" "licence notice gate passes superseded, unrelated and pruned text"

	# An entry holds for what was read, and for nothing that came later.
	p=$(copy_of "$d" notice-changed)
	printf '/* a proprietary plug, and more */\n' >"$p/Vendored/whole/src/plug.h"
	expect_caught "$p/$gate" "licence notice gate catches a change after the review" \
		"Vendored/whole/src/plug.h has changed since it was reviewed"
	p=$(copy_of "$d" notice-stale)
	printf '%b' "${apsl}int e;\n" >"$p/Vendored/bare/src/e.c"
	expect_caught "$p/$gate" "licence notice gate catches an entry that accepts nothing" \
		"Vendored/bare/src/e.c: the entry accepts nothing"
	p=$(copy_of "$d" notice-count)
	printf 'notice\tVendored/bare/src/\t1:%064d\tone file of the old version\n' 0 \
		>>"$p/Tools/ci/licence-notices.txt"
	printf 'int y;\n' >"$p/Vendored/bare/src/y.c"
	printf 'int z;\n' >"$p/Vendored/bare/src/z.c"
	expect_caught "$p/$gate" "licence notice gate counts the files of a directory entry" \
		"1 files were reviewed, 2 have no notice"
	p=$(copy_of "$d" notice-replaced)
	printf 'int other;\n' >"$p/Vendored/bare/src/e.c"
	expect_caught "$p/$gate" "licence notice gate pins the files of a notice entry" \
		"Vendored/bare/src/e.c: the files have changed"
	p=$(copy_of "$d" notice-licence-replaced)
	printf 'No rights are granted.\n' >"$p/Vendored/bare/part/LICENSE"
	expect_caught "$p/$gate" "licence notice gate pins the licence file of an entry" \
		"Vendored/bare/part/LICENSE has changed"
	n=0
	for wording in 'notice\tVendored/bare/src/b.c\t1:0000000000000000000000000000000000000000000000000000000000000000\t' 'notice\tVendored/bare/src/b.c\t1:0000000000000000000000000000000000000000000000000000000000000000\tfine' \
		'notice\tTools/ci/vendors.sh\t1:0000000000000000000000000000000000000000000000000000000000000000\tnot a vendored file' 'notice\tVendored/bare/../x\t1:0000000000000000000000000000000000000000000000000000000000000000\tan odd path' \
		'accept\tVendored/bare/src/b.c\t1:0000000000000000000000000000000000000000000000000000000000000000\tan unknown kind' 'licence\tVendored/bare/src/\tNONE:0000000000000000000000000000000000000000000000000000000000000000\tno such licence file' \
		'notice\tVendored/bare/src/b.c\t1\tan entry without a sum'; do
		n=$((n + 1))
		p=$(copy_of "$d" "notice-entry-$n")
		printf '%b\n' "$wording" >>"$p/Tools/ci/licence-notices.txt"
		expect_caught "$p/$gate" "licence notice gate refuses malformed entry $n" \
			"licence-notices.txt:5:"
	done
}

# shellcheck disable=SC2031 # the licence subshell taints $out for shellcheck
test_vendored_licence_gate() {
	local d p line fetched gate=Tools/ci/check-vendored-licenses.sh
	d=$(fresh vlic check-vendored-licenses.sh)
	mkdir -p "$d/Vendored/thing/src" "$d/Vendored/thing/gen"
	cat >"$d/VENDORS" <<-'EOF'
		[[vendor]]
		name     = "thing"
		path     = "Vendored/thing"
		tag      = "v1"
		commit   = "ac9718fb1af618d5ce8678d0dc6e8a58f252216f"
		tree     = "c35cb043fc736ee3b03605433566b0008fb4d067"
		license  = "BSD-2-Clause"
		prune    = ["gen/lexer.c"]
	EOF
	printf 'Apple licence text\n' >"$d/Vendored/thing/APPLE_LICENSE"
	printf '/* SPDX-License-Identifier: BSD-2-Clause */\nint a(void) { return 0; }\n' \
		>"$d/Vendored/thing/src/a.c"
	commit_all "$d"
	if ! run_out "$d/$gate" --write; then
		bad "vendored licence gate: could not write an expectation for a clean tree"
		cat "$out" >&2
		return
	fi
	commit_all "$d"
	vlic_clean() {
		if run_out "$1/$gate"; then ok "$2"; else
			bad "$2: clean tree rejected"
			cat "$out" >&2
		fi
	}
	vlic_clean "$d" "vendored licence gate passes a fingerprinted tree"

	# VENDORS is TOML: a quoted `fetch` is a string, which forge refuses, and a
	# comma inside a quoted prune path is part of the path.
	p=$(copy_of "$d" vlic-fetch-string)
	printf '\n[[vendor]]\nname     = "fetched"\npath     = "build/vendor/fetched"\nlicense  = "MIT"\nfetch    = "true"\n' \
		>>"$p/VENDORS"
	commit_all "$p"
	expect_caught "$p/$gate" "vendored licence gate refuses a quoted fetch" "fetch is true or false"
	p=$(copy_of "$d" vlic-comma)
	printf '/* SPDX-License-Identifier: GPL-2.0-only */\n' >"$p/Vendored/thing/gen/x,y.c"
	while IFS= read -r line; do
		[ "$line" != 'prune    = ["gen/lexer.c"]' ] || line='prune    = ["gen/lexer.c", "gen/x,y.c"]'
		printf '%s\n' "$line"
	done <"$d/VENDORS" >"$p/VENDORS"
	commit_all "$p"
	vlic_clean "$p" "vendored licence gate reads a comma inside a quoted prune path"

	# A fetched tree is not in the checkout, but its VENDORS licence is
	# judged all the same, as forge vendors check judges it.
	p=$(copy_of "$d" vlic-fetched)
	printf '\n[[vendor]]\nname     = "fetched"\npath     = "build/vendor/fetched"\nlicense  = "GPL-2.0-only"\nfetch    = true\n' \
		>>"$p/VENDORS"
	commit_all "$p"
	expect_caught "$p/$gate" "vendored licence gate judges a fetched tree's licence" "fetched: VENDORS"

	# A fetched tree that is present in the checkout is scanned whole, since
	# no fingerprint of it is committed: GNU-family text or an SPDX id in any
	# of its files fails the gate (ADR-17), as llvm-project's config.guess did.
	fetched=$(copy_of "$d" vlic-fetched-tree)
	printf '\n[[vendor]]\nname     = "fetched"\npath     = "build/vendor/fetched"\nlicense  = "MIT"\nfetch    = true\n' \
		>>"$fetched/VENDORS"
	commit_all "$fetched"
	mkdir -p "$fetched/build/vendor/fetched"
	printf 'int x;\n' >"$fetched/build/vendor/fetched/x.c"
	vlic_clean "$fetched" "vendored licence gate passes a clean fetched tree"
	# An autoconf config.guess its prune list does not name.
	p=$(copy_of "$fetched" vlic-fetched-guess)
	printf '# under the terms of the GNU General Public License as published by\n' \
		>"$p/build/vendor/fetched/config.guess"
	expect_caught "$p/$gate" "vendored licence gate catches an unlisted config.guess in a fetched tree" config.guess
	p=$(copy_of "$fetched" vlic-fetched-header)
	printf '// SPDX-License-Identifier: MIT OR GPL-2.0-or-later\nint y;\n' >"$p/build/vendor/fetched/y.c"
	expect_caught "$p/$gate" "vendored licence gate catches a GPL header in a fetched tree" y.c

	# Copyleft inside a vendored tree is the defect GAP-65 names: no other gate
	# looks there, so the header has to be caught by name.
	p=$(copy_of "$d" vlic-gpl)
	printf '/* SPDX-License-Identifier: GPL-2.0-only */\nint b(void) { return 1; }\n' \
		>"$p/Vendored/thing/src/bad.c"
	commit_all "$p"
	expect_caught "$p/$gate" "vendored licence gate catches a GPL header in a vendored tree" \
		Vendored/thing/src/bad.c
	# --write must not launder it into the expectation.
	if run_out "$p/$gate" --write; then
		bad "vendored licence gate: --write blessed a GPL header"
	else
		ok "vendored licence gate refuses to write an expectation holding GPL"
	fi

	# A third-party tree under Libraries, Frameworks or Services must be pinned
	# in VENDORS, even when its own licence is accepted; GNU text in one fails
	# too.
	p=$(copy_of "$d" vlic-unpinned-library)
	mkdir -p "$p/Libraries/third/src"
	printf '/* SPDX-License-Identifier: MIT */\n/* Copyright 2020 Someone Else */\nint t(void);\n' \
		>"$p/Libraries/third/src/t.c"
	commit_all "$p"
	expect_caught "$p/$gate" \
		"vendored licence gate catches an unpinned tree under Libraries" \
		"Libraries/third/src/t.c: third-party tree Libraries/third is not pinned in VENDORS"
	p=$(copy_of "$d" vlic-unpinned-gnu)
	mkdir -p "$p/Frameworks/third" "$p/Services/third"
	printf 'GNU GENERAL PUBLIC LICENSE\nVersion 2, June 1991\n' \
		>"$p/Frameworks/third/COPYING"
	printf '/* SPDX-License-Identifier: BSD-2-Clause */\n/* Copyright (c) 2026 The GRAPHYX Authors */\nint s;\n' \
		>"$p/Services/third/s.c"
	commit_all "$p"
	expect_caught "$p/$gate" \
		"vendored licence gate catches GNU text in an unpinned tree" \
		Frameworks/third/COPYING
	p=$(copy_of "$d" vlic-unpinned-service)
	mkdir -p "$p/Services/third"
	printf '/* SPDX-License-Identifier: MIT */\n/* Copyright 2020 Someone Else */\nint s;\n' \
		>"$p/Services/third/s.c"
	commit_all "$p"
	expect_caught "$p/$gate" \
		"vendored licence gate catches an unpinned tree under Services" \
		"Services/third/s.c: third-party tree Services/third is not pinned in VENDORS"

	# The header is read to the end of the line and the tag in any case, as forge
	# reads it; a narrower reader recorded these as MIT or never saw the file.
	local hdr n=0
	for hdr in 'SPDX-License-Identifier: MIT, GPL-2.0-only' \
		'SPDX-License-Identifier: MIT/GPL-2.0' \
		'spdx-license-identifier: GPL-2.0-only'; do
		n=$((n + 1))
		p=$(copy_of "$d" "vlic-header-$n")
		printf '/* %s */\nint c(void) { return 2; }\n' "$hdr" >"$p/Vendored/thing/src/odd.c"
		commit_all "$p"
		# A new file fails the fingerprint whatever it says, so the copyleft
		# verdict is what has to show.
		expect_caught "$p/$gate" "vendored licence gate reads '$hdr'" "is prohibited"
	done

	# A rewritten licence text keeps its id but changes what was agreed to.
	p=$(copy_of "$d" vlic-relicensed)
	printf 'Apple licence text, silently relicensed\n' >"$p/Vendored/thing/APPLE_LICENSE"
	commit_all "$p"
	expect_caught "$p/$gate" "vendored licence gate catches a rewritten licence text" \
		Vendored/thing/APPLE_LICENSE

	# A pruned path is generator output that is deliberately absent, so a copy
	# left behind must not be reported as a new licence source.
	p=$(copy_of "$d" vlic-pruned)
	printf '/* SPDX-License-Identifier: BSD-2-Clause */\nint l(void) { return 0; }\n' \
		>"$p/Vendored/thing/gen/lexer.c"
	commit_all "$p"
	vlic_clean "$p" "vendored licence gate ignores a pruned path"

	# Comment markers are dropped from both ends until none is left, so an HTML
	# header and a doubled closer read as the licence they name.
	p=$(copy_of "$d" vlic-closers)
	printf '<!-- SPDX-License-Identifier: BSD-2-Clause -->-->\n' >"$p/Vendored/thing/src/b.html"
	printf '/* SPDX-License-Identifier: BSD-2-Clause */*/\nint e(void);\n' >"$p/Vendored/thing/src/e.c"
	commit_all "$p"
	if run_out "$p/$gate" --write; then
		ok "vendored licence gate reads headers behind comment closers"
	else
		bad "vendored licence gate: refused a BSD-2-Clause header behind closers"
		cat "$out" >&2
	fi
}
test_host_tool_gate
test_host_tool_forms
test_testspec
test_host_tool_matrix
test_spdx_gate
test_format_gate
# The layout gate reads a table of directories and the prose of SYSTEM-DESIGN
# 3.2, so its fixture is that layout materialised: every dir and group as a
# placeholder file, every comp and tool with its manifest.
test_layout_gate() {
	local d p gate=Tools/ci/check-layout.sh kind path meta
	d=$(mktemp -d "$work/layout.XXXXXX") || {
		bad "layout gate: no fixture tree"
		return
	}
	mkdir -p "$d/Tools/ci" "$d/Docs"
	cp "$layout_gate_src" "$layout_table_src" "$d/Tools/ci/"
	cp "$layout_doc_src" "$d/Docs/"
	while IFS= read -r line; do
		case $line in
		'' | '#'*) continue ;;
		esac
		kind='' path=''
		read -r kind path _ <<<"$line"
		[ "$kind" = new ] && continue
		mkdir -p "$d/$path"
		printf 'fixture\n' >"$d/$path/.keep"
		case $kind in
		comp) meta=Manifests/${path##*/} ;;
		tool) meta=$path ;;
		*) continue ;;
		esac
		mkdir -p "$d/$meta"
		printf 'name    = "%s"\n' "${path##*/}" >"$d/$meta/manifest.toml"
	done <"$d/Tools/ci/layout.txt"
	git init -q "$d"
	git -C "$d" config user.email tests@example.invalid
	git -C "$d" config user.name tests
	commit_all "$d"
	expect_clean "$d/$gate" "layout gate passes the declared tree"

	# A directory nobody declared: this is the drift ADR-30 exists to stop.
	p=$(copy_of "$d" layout-top)
	mkdir -p "$p/Extra"
	printf 'int x;\n' >"$p/Extra/thing.c"
	commit_all "$p"
	expect_caught "$p/$gate" "layout gate catches an undeclared top-level directory" "Extra/"

	p=$(copy_of "$d" layout-child)
	mkdir -p "$p/Libraries/libnew"
	printf 'int x;\n' >"$p/Libraries/libnew/x.c"
	commit_all "$p"
	expect_caught "$p/$gate" "layout gate catches an undeclared child of a group" \
		"Libraries/libnew/"

	# A declared component with no manifest is a directory that is not built
	# and does not say so.
	p=$(copy_of "$d" layout-nomanifest)
	printf 'comp  Libraries/libnomanifest\n' >>"$p/Tools/ci/layout.txt"
	mkdir -p "$p/Libraries/libnomanifest"
	printf 'int x;\n' >"$p/Libraries/libnomanifest/x.c"
	commit_all "$p"
	expect_caught "$p/$gate" "layout gate catches a component without a manifest" \
		"Libraries/libnomanifest/ is declared a component but has no Manifests/libnomanifest/manifest.toml"

	# The folder of a component is its project's root, and nothing of ours is
	# in it (ADR-71).
	p=$(copy_of "$d" layout-metadata)
	printf 'name    = "objc4"\n' >"$p/Libraries/objc4/manifest.toml"
	commit_all "$p"
	expect_caught "$p/$gate" "layout gate catches metadata inside a component" \
		"Libraries/objc4/manifest.toml: a component folder is the project root"

	p=$(copy_of "$d" layout-upstream)
	mkdir -p "$p/Commands/file_cmds/upstream"
	printf 'int x;\n' >"$p/Commands/file_cmds/upstream/ls.c"
	commit_all "$p"
	expect_caught "$p/$gate" "layout gate catches an upstream/ level" \
		"Commands/file_cmds/upstream: a component folder is the project root"

	p=$(copy_of "$d" layout-orphan)
	mkdir -p "$p/Manifests/libgone"
	printf 'name    = "libgone"\n' >"$p/Manifests/libgone/manifest.toml"
	commit_all "$p"
	expect_caught "$p/$gate" "layout gate catches metadata without a component" \
		"Manifests/libgone/ is metadata for no component"

	p=$(copy_of "$d" layout-notool)
	printf 'tool  Tools/toolchain/nomanifest\n' >>"$p/Tools/ci/layout.txt"
	mkdir -p "$p/Tools/toolchain/nomanifest"
	printf 'int x;\n' >"$p/Tools/toolchain/nomanifest/x.c"
	commit_all "$p"
	expect_caught "$p/$gate" "layout gate catches a tool without a manifest" \
		"Tools/toolchain/nomanifest/ is declared a tool but has no manifest.toml"

	# A manifest in a test subtree would make forge build a test as a component.
	p=$(copy_of "$d" layout-partmanifest)
	printf 'name    = "host"\n' >"$p/Tests/host/manifest.toml"
	commit_all "$p"
	expect_caught "$p/$gate" "layout gate catches a manifest in a part subtree" \
		"Tests/host/ is declared a non-component subtree but holds manifest.toml"

	# A directory declared new is created by its first component, not before.
	p=$(copy_of "$d" layout-new)
	mkdir -p "$p/Images/base"
	printf 'name = "base"\n' >"$p/Images/base/image.toml"
	commit_all "$p"
	expect_caught "$p/$gate" "layout gate catches a new directory that exists" \
		"Images/ is declared new but exists"

	# There is no Legacy/ directory: the old tree is read from history.
	p=$(copy_of "$d" layout-legacy)
	mkdir -p "$p/Docs/spec/Legacy"
	printf '# old\n' >"$p/Docs/spec/Legacy/old.md"
	commit_all "$p"
	expect_caught "$p/$gate" "layout gate refuses a Legacy path" \
		"Docs/spec/Legacy/old.md: a Legacy path"

	# The prose and the table are one layout in two places, and the gate is
	# what stops one of them being edited alone.
	p=$(copy_of "$d" layout-drift)
	printf 'dir   Docs/extra\n' >>"$p/Tools/ci/layout.txt"
	mkdir -p "$p/Docs/extra"
	printf '# extra\n' >"$p/Docs/extra/a.md"
	commit_all "$p"
	expect_caught "$p/$gate" "layout gate catches a table entry the prose never names" \
		"3.2 never names 'extra'"
}
# ADR-840: a kext that stands in for one of macOS has Apple's identifier and
# our origin text; one macOS does not have keeps ours.
test_kext_id_gate() {
	local d p gate=Tools/ci/check-kext-ids.sh
	d=$(fresh kext-ids check-kext-ids.sh)
	mkdir -p "$d/Kernel/Extensions/stand-in" "$d/Kernel/Extensions/own"
	printf 'stand-in\tcom.apple.example\tapple\ta source\nown\torg.graphyx.own\tours\tno counterpart\n' \
		>"$d/Tools/ci/mac-kext-ids.txt"
	printf '%s\n' '<!-- SPDX-License-Identifier: BSD-2-Clause -->' '<key>CFBundleIdentifier</key>' \
		'<string>com.apple.example</string>' '<key>CFBundleGetInfoString</key>' \
		'<string>GRAPHYX implementation of an example</string>' \
		>"$d/Kernel/Extensions/stand-in/Info.plist"
	printf '%s\n' '<!-- SPDX-License-Identifier: BSD-2-Clause -->' '<key>CFBundleIdentifier</key>' \
		'<string>org.graphyx.own</string>' >"$d/Kernel/Extensions/own/Info.plist"
	commit_all "$d"
	expect_clean "$d/$gate" "kext-id gate passes a tree that agrees with its list"

	p=$(copy_of "$d" kext-ids-project-id)
	printf '%s\n' '<!-- SPDX-License-Identifier: BSD-2-Clause -->' '<key>CFBundleIdentifier</key>' \
		'<string>org.graphyx.example</string>' '<key>CFBundleGetInfoString</key>' \
		'<string>GRAPHYX implementation of an example</string>' \
		>"$p/Kernel/Extensions/stand-in/Info.plist"
	expect_caught "$p/$gate" "kext-id gate catches a stand-in under our own identifier" \
		"CFBundleIdentifier org.graphyx.example"

	p=$(copy_of "$d" kext-ids-no-origin)
	printf '%s\n' '<!-- SPDX-License-Identifier: BSD-2-Clause -->' '<key>CFBundleIdentifier</key>' \
		'<string>com.apple.example</string>' >"$p/Kernel/Extensions/stand-in/Info.plist"
	expect_caught "$p/$gate" "kext-id gate catches Apple's identifier without our origin text" \
		"CFBundleGetInfoString must say that GRAPHYX"

	p=$(copy_of "$d" kext-ids-taken)
	printf 'stand-in\tcom.apple.example\tapple\ta source\nown\tcom.apple.own\tours\tno counterpart\n' \
		>"$p/Tools/ci/mac-kext-ids.txt"
	expect_caught "$p/$gate" "kext-id gate refuses com.apple for a kext macOS does not have" \
		"own is ours, and com.apple.own is under com.apple"

	p=$(copy_of "$d" kext-ids-unlisted)
	mkdir -p "$p/Kernel/Extensions/new"
	printf '%s\n' '<!-- SPDX-License-Identifier: BSD-2-Clause -->' '<key>CFBundleIdentifier</key>' \
		'<string>org.graphyx.new</string>' >"$p/Kernel/Extensions/new/Info.plist"
	expect_caught "$p/$gate" "kext-id gate catches a kext that is not in the list" \
		"new is not in"
}
test_crate_licence_gate
test_vendored_licence_gate
test_licence_notice_gate
test_commit_gate
test_pristine_gate
test_layout_gate
test_test_kext_gate
test_kext_id_gate

echo "planted gate tests: $passed passed, $failed failed, $notice notice"
[[ $failed -eq 0 ]]
