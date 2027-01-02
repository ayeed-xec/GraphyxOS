#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Tools/ci/run-mode.sh decides that a run may leave out nine of the ten gates
# parts and every boot test (ADR-877), so a wrong "documents" loses tests. In a
# made-up repository with scripts that read documents in every way the search
# knows, each difference from main must get the answer it should: documents
# only when every file is markdown in the documents folder that nothing reads,
# and full for everything else and for everything unsure. The gate that holds
# the list of exempt files, and the script that tells a light run from a full
# one, are tried the same way.
#
#   bash Tests/gates/run-mode-test.sh
# The made-up scripts are written with their variables unexpanded.
# shellcheck disable=SC2016
set -uo pipefail

root=$(CDPATH="" cd -- "$(dirname -- "$0")/../.." && pwd)
base=${BUILD_DIR:-$root/build}/run-mode-test
mkdir -p "$base" || exit 1
work=$(mktemp -d "$base/run.XXXXXX") || exit 1

passed=0
failed=0
ok() {
	passed=$((passed + 1))
	echo "ok: $*"
}
bad() {
	failed=$((failed + 1))
	echo "FAIL: $*" >&2
}

# A repository with readers of every kind.
repo=$work/repo
mkdir -p "$repo/Docs/spec/parity" "$repo/Docs/design/archive/headers" "$repo/Tools/ci" \
	"$repo/Tests/suite" "$repo/.github/workflows" "$repo/Source"
for f in DECISIONS STATUS DESIGN spec/libone-exports spec/libtwo-exports spec/plain spec/parity/One \
	spec/wire spec/named-in-comment spec/formatted-7 design/archive/headers/note; do
	echo "# $f" >"$repo/Docs/$f.md"
done
cat >"$repo/Tests/suite/run.sh" <<'SUITE'
#!/usr/bin/env bash
# This comment names Docs/spec/named-in-comment.md and reads nothing.
for lib in libone libtwo; do
	cmp "$root/Docs/spec/$lib-exports.md" "$out/$lib.txt"
done
snapshots=$root/Docs/spec/parity
printf 'see Docs/spec/formatted-%d.md\n' 7
clang -I"$root/Docs/design/archive/headers" x.c
SUITE
mkdir -p "$repo/Tests/probes/screen" "$repo/Tests/probes/crypto/modes" "$repo/Tests/probes/results" "$repo/Tests/host"
echo 'int main(void) { return 0; }' >"$repo/Tests/probes/screen/main.c"
echo 'int main(void) { return 0; }' >"$repo/Tests/probes/crypto/modes/main.c"
echo 'result' >"$repo/Tests/probes/results/run-1.txt"
printf '#!/usr/bin/env bash\nclang -o "$dir/modes" "$root/Tests/probes/crypto/modes/main.c"\nresults=$root/Tests/probes/results\n' \
	>"$repo/Tests/host/run.sh"
printf 'static int offset = 8; /* Docs/spec/wire.md, the format */\n' >"$repo/Source/wire.c"
printf 'spec = "${ROOT}/Docs/DESIGN.md"\n' >"$repo/Tests/suite/test.toml"
printf 'About the project, see Docs/STATUS.md.\n' >"$repo/NOTICE"
printf '#!/usr/bin/env bash\ngrep -q x "$root/Docs/DECISIONS.md"\n' >"$repo/Tools/ci/check-only.sh"
printf 'NOTICE\nTools/ci/check-only.sh\n' >"$repo/Tools/ci/doc-exempt.txt"
cat >"$repo/Tools/ci/gates.sh" <<'GATES'
#!/usr/bin/env bash
if part checks; then
Tools/ci/check-only.sh
fi # part
if part tests; then
Tests/suite/run.sh
fi # part
GATES
printf "jobs:\n  gates:\n    strategy:\n      matrix:\n        part: [checks, tree, 'tests:0/2', 'tests:1/2']\n" \
	>"$repo/.github/workflows/ci.yml"
git -C "$repo" init -q && git -C "$repo" add -A &&
	git -C "$repo" -c user.name=t -c user.email=t@example.invalid commit -q -m first || exit 1

# mode NAME WANT WHY-PART BEHIND EVENT REF FILES...: each file is `status path`.
mode() {
	local name=$1 want=$2 why=$3 behind=$4 event=$5 ref=$6 out got
	shift 6
	printf '%s\n' "$@" >"$work/files"
	: >"$work/output"
	out=$(env GITHUB_EVENT_NAME="$event" GITHUB_REF="$ref" GITHUB_SHA=0123abc GITHUB_OUTPUT="$work/output" \
		MODE_FILES_FILE="$work/files" MODE_BEHIND="$behind" MODE_ROOT="$repo" \
		bash "$root/Tools/ci/run-mode.sh" 2>&1)
	got=$(grep '^mode=' "$work/output" | cut -d= -f2)
	if [ "$got" != "$want" ]; then
		bad "$name: mode=$got, not $want ($out)"
	elif [[ $out != *"$why"* ]]; then
		bad "$name: the reason lacks '$why' ($out)"
	else
		ok "$name"
	fi
}
push=(0 push refs/heads/wp/branch)

mode "a changed record of decisions is a document" documents "all 1 files" "${push[@]}" \
	"modified Docs/DECISIONS.md"
mode "a new file beside read ones is a document" documents "all 2 files" "${push[@]}" \
	"added Docs/spec/new.md" "modified Docs/spec/plain.md"
mode "a file only a comment line names is a document" documents "all 1 files" "${push[@]}" \
	"modified Docs/spec/named-in-comment.md"
mode "a file only an exempt text names is a document" documents "all 1 files" "${push[@]}" \
	"modified Docs/STATUS.md"
mode "a name a loop variable fills is read" full "libtwo-exports.md is read" "${push[@]}" \
	"modified Docs/spec/libtwo-exports.md"
mode "a new file that fits such a name is read" full "libnew-exports.md is read" "${push[@]}" \
	"added Docs/spec/libnew-exports.md"
mode "a file in a folder a variable holds is read" full "parity/Two.md is read" "${push[@]}" \
	"added Docs/spec/parity/Two.md"
mode "a name a format fills is read" full "formatted-9.md is read" "${push[@]}" \
	"added Docs/spec/formatted-9.md"
mode "a file a comment behind code names is read" full "wire.md is read" "${push[@]}" \
	"modified Docs/spec/wire.md"
mode "a file a manifest names is read" full "DESIGN.md is read" "${push[@]}" \
	"modified Docs/DESIGN.md"
mode "markdown in a folder of headers is read" full "note.md is read" "${push[@]}" \
	"modified Docs/design/archive/headers/note.md"
mode "one code file among documents is full" full "run.sh is neither a markdown file" "${push[@]}" \
	"modified Docs/DECISIONS.md" "modified Tests/suite/run.sh"
mode "markdown outside the folder is full" full "README.md is neither a markdown file" "${push[@]}" \
	"modified README.md"
mode "a file of another kind in the folder is full" full "tools.c is neither a markdown file" "${push[@]}" \
	"added Docs/tools.c"
mode "the list of exempt files is no document" full "doc-exempt.txt is neither a markdown file" "${push[@]}" \
	"modified Docs/DECISIONS.md" "modified Tools/ci/doc-exempt.txt"
mode "a removed document is full" full "is removed" "${push[@]}" "removed Docs/spec/plain.md"
mode "a renamed document is full" full "is renamed" "${push[@]}" "renamed Docs/spec/plain2.md"
mode "a branch that lacks commits of main is full" full "lacks 2 commits of main" 2 push refs/heads/wp/branch \
	"modified Docs/DECISIONS.md"
mode "no answer on what main has is full" full "did not say whether" x push refs/heads/wp/branch \
	"modified Docs/DECISIONS.md"
mode "no difference is full" full "does not differ" "${push[@]}"
mode "a pull request is full" full "a run by pull_request" 0 pull_request refs/pull/7/merge \
	"modified Docs/DECISIONS.md"
mode "a push to main is full" full "refs/heads/main" 0 push refs/heads/main "modified Docs/DECISIONS.md"
mode "a run that stage1-llvm started is full" full "a run by workflow_run" 0 workflow_run refs/heads/main \
	"modified Docs/DECISIONS.md"
mode "a probe nothing reads is a probes run" probes "all 1 files" "${push[@]}" \
	"modified Tests/probes/screen/main.c"
mode "a probe and a document are a probes run" probes "all 2 files" "${push[@]}" \
	"added Tests/probes/new/main.m" "modified Docs/DECISIONS.md"
mode "a probe a host suite compiles is full" full "crypto/modes/main.c is read" "${push[@]}" \
	"modified Tests/probes/crypto/modes/main.c"
mode "a stored result a suite compares with is full" full "is read" "${push[@]}" \
	"added Tests/probes/results/run-2.txt"
mode "a removed probe is full" full "is removed" "${push[@]}" "removed Tests/probes/screen/main.c"
mode "a folder that only starts like the probes is full" full "neither a markdown file" "${push[@]}" \
	"modified Tests/probes-old/main.c"
many=()
for ((i = 0; i < 300; i++)); do many+=("added Docs/spec/many-$i.md"); done
mode "as many files as one answer holds is full" full "300 files differ" "${push[@]}" "${many[@]}"

# What the answer leaves out is every part but checks, from the workflow's own line.
printf 'modified Docs/DECISIONS.md\n' >"$work/files"
: >"$work/output"
env GITHUB_EVENT_NAME=push GITHUB_REF=refs/heads/wp/b GITHUB_SHA=0123abc GITHUB_OUTPUT="$work/output" \
	MODE_FILES_FILE="$work/files" MODE_ROOT="$repo" bash "$root/Tools/ci/run-mode.sh" >/dev/null 2>&1
want='skip=[{"part":"tree"},{"part":"tests:0/2"},{"part":"tests:1/2"}]'
if grep -qxF "$want" "$work/output"; then ok "a documents run leaves out every part but checks"; else
	bad "skip is $(grep '^skip=' "$work/output"), not $want"
fi
printf 'modified README.md\n' >"$work/files"
: >"$work/output"
env GITHUB_EVENT_NAME=push GITHUB_REF=refs/heads/wp/b GITHUB_SHA=0123abc GITHUB_OUTPUT="$work/output" \
	MODE_FILES_FILE="$work/files" MODE_ROOT="$repo" bash "$root/Tools/ci/run-mode.sh" >/dev/null 2>&1
if grep -qxF 'skip=[]' "$work/output"; then ok "a full run leaves out nothing"; else
	bad "skip is $(grep '^skip=' "$work/output") in a full run"
fi
printf 'modified Docs/DECISIONS.md\n' >"$work/files"
: >"$work/output"
printf 'jobs: {}\n' >"$work/empty.yml"
env GITHUB_EVENT_NAME=push GITHUB_REF=refs/heads/wp/b GITHUB_SHA=0123abc GITHUB_OUTPUT="$work/output" \
	MODE_FILES_FILE="$work/files" MODE_ROOT="$repo" MODE_WORKFLOW="$work/empty.yml" \
	bash "$root/Tools/ci/run-mode.sh" >/dev/null 2>&1
if grep -qxF 'mode=full' "$work/output"; then ok "a workflow without the list of parts is full"; else
	bad "mode is $(grep '^mode=' "$work/output") without a list of parts"
fi
# Without gh and without the test's file the difference is unknown.
: >"$work/output"
mkdir "$work/nogh"
for tool in bash git sort cut dirname; do ln -s "$(command -v "$tool")" "$work/nogh/$tool"; done
env -i PATH="$work/nogh" GITHUB_EVENT_NAME=push GITHUB_REF=refs/heads/wp/b GITHUB_SHA=0123abc \
	GITHUB_REPOSITORY=o/r GITHUB_OUTPUT="$work/output" MODE_ROOT="$repo" \
	bash "$root/Tools/ci/run-mode.sh" >/dev/null 2>&1
if grep -qxF 'mode=full' "$work/output"; then ok "no answer from GitHub is full"; else
	bad "mode is $(grep '^mode=' "$work/output") without gh"
fi

# The gate on the list of exempt files.
gate() { # gate NAME WANT-STATUS TEXT: after the change made just before.
	local out status=0
	git -C "$repo" add -A
	out=$(DOC_ROOT="$repo" bash "$root/Tools/ci/check-doc-readers.sh" 2>&1) || status=$?
	if [ "$status" -ne "$2" ]; then
		bad "$1: exit $status, not $2 ($out)"
	elif [[ $out != *"$3"* ]]; then
		bad "$1: the output lacks '$3' ($out)"
	else
		ok "$1"
	fi
}
restore() { git -C "$repo" reset -q --hard && git -C "$repo" clean -qfd; }

gate "the made-up repository passes the gate" 0 "2 files exempt"
printf 'Tests/suite/run.sh\n' >>"$repo/Tools/ci/doc-exempt.txt"
gate "a script of the tests part may not be exempt without patterns" 1 "does not run it in the checks part alone"
restore
printf 'Tests/suite/run.sh Docs/spec/parity\n' >>"$repo/Tools/ci/doc-exempt.txt"
gate "with what it reads it may" 0 "3 files exempt"
mode "and what it is said to read stays read" full "parity/Two.md is read" "${push[@]}" \
	"added Docs/spec/parity/Two.md"
restore
printf 'Tools/ci/gone.sh\n' >>"$repo/Tools/ci/doc-exempt.txt"
gate "an exempt file that is not there is a fault" 1 "is not a tracked file"
restore
printf 'Tests/suite/run.sh Source/wire.c\n' >>"$repo/Tools/ci/doc-exempt.txt"
gate "a pattern outside the folder is a fault" 1 "is not a path into"
restore
printf '#!/usr/bin/env bash\ncat Docs/STATUS.md\n' >"$repo/NOTICE"
gate "an exempt text that is a program is a fault" 1 "is a program"
restore
printf 'Tests/suite/run.sh\n' >>"$repo/Tools/ci/gates.sh"
printf 'Tools/ci/check-only.sh\n' >>"$repo/Tools/ci/gates.sh"
gate "an exempt script also run outside the checks part is a fault" 1 "check-only.sh has no patterns"
restore
printf 'd="Docs"\ncat "$root/$d/spec/plain.md"\n' >>"$repo/Tests/suite/run.sh"
gate "the folder named alone is a fault" 1 "names Docs alone"
restore
printf 'cp -R "$root/Docs/" "$out"\n' >>"$repo/Tests/suite/run.sh"
gate "a reader of the whole folder is a fault and is named" 1 "Tests/suite/run.sh:"
mode "and until it is mended every change is full" full "is read" "${push[@]}" "modified Docs/DECISIONS.md"
restore

# The real tree: the gate passes, and the files that suites compare with are read.
if out=$(bash "$root/Tools/ci/check-doc-readers.sh" 2>&1); then
	ok "the gate passes on this repository"
else
	bad "the gate fails on this repository: $out"
fi
DOC_PATTERNS=$(bash "$root/Tools/ci/doc-readers.sh")
# shellcheck source=Tools/ci/doc-readers.sh
. "$root/Tools/ci/doc-readers.sh"
for path in Docs/spec/CoreFoundation-exports.md Docs/spec/Foundation-exports.md Docs/spec/libxpc-exports.md \
	Docs/spec/parity/Anything.md Docs/DESIGN.md Docs/design/archive/c-prototype/Foundation-include/NSString.h; do
	if doc_read "$path"; then ok "here $path is read"; else bad "here $path counts as a document"; fi
done

# Which kind of run a commit had.
kind() { # kind NAME WANT LINES...
	local name=$1 want=$2 got
	shift 2
	printf '%s\n' "$@" >"$work/checks"
	got=$(KIND_CHECKS_FILE="$work/checks" bash "$root/Tools/ci/run-kind.sh" 0123abc)
	if [ "$got" = "$want" ]; then ok "$name"; else bad "$name: $got, not $want"; fi
}
tab=$'\t'
kind "the marker passed and only the checks part ran: light" light \
	"success${tab}light run: the checks part alone" \
	"success${tab}gates in the pinned image (checks)" \
	"skipped${tab}boot smokes in the pinned image (QEMU TCG, \${{ matrix.group }})"
kind "the marker skipped and the parts ran: full" full \
	"skipped${tab}light run: the checks part alone" \
	"success${tab}gates in the pinned image (checks)" "success${tab}gates in the pinned image (tree)"
kind "both a light and a later full run: full" full \
	"success${tab}light run: the checks part alone" \
	"success${tab}gates in the pinned image (tests:0/6)"
kind "no ci check at all: none" none "success${tab}linux-x86_64-clang"
kind "the marker failed: none" none "failure${tab}light run: the checks part alone"

echo "run-mode-test: $passed passed, $failed failed"
[ "$failed" -eq 0 ]
