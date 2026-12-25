#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# No GPL program is run by the build (ADR-17, SYSTEM-DESIGN.md 2.2, 5.6). The
# gate scans every script, workflow, image recipe, build file and Rust command
# we own and fails on an invocation in command position. Vendored trees are not
# ours and are skipped.
#
# A command position is the start of a line, of a Makefile recipe or a YAML
# `run:`, or what follows ; & | && || ( { $( or a backtick, and the command a
# wrapper runs: sudo, exec, env, xargs, time, command, nohup, nice, timeout,
# the shell keywords that take a command, find's -exec, and the string of
# `sh -c`. A program is matched by its basename, so /usr/bin/sed is sed.
#
# Three scopes keep the gate honest instead of noisy, and each exemption is a
# name in this file, not a pattern that grew:
#   - the legacy list is also matched after any blank, as it always was;
#   - apt-get provisions a machine rather than building the system, so it is
#     allowed in the gate image recipe and the stage-1 job that provisions a
#     bare runner; cmake and python3 belong to the LLVM and Swift components.
set -uo pipefail

root=$(CDPATH="" cd -- "$(dirname -- "$0")/../.." && pwd)
cd "$root" || exit 1

# Vendored trees are not ours and are skipped. The exclusions are read from
# VENDORS through the one shell reader, so no gate hardcodes a vendored path; a
# VENDORS the reader cannot read, or lists no tree in, is fatal.
. Tools/ci/vendors.sh
vendors_read "$root/VENDORS"
vendored_specs=()
while IFS= read -r spec; do
    [ -n "$spec" ] && vendored_specs+=("$spec")
done <<<"$(vendor_pathspecs)"

legacy_deny='gcc|g\+\+|cc|c\+\+|cpp|bison|yacc|make|m4|patch|objcopy|objdump|readelf|ranlib|nm|ld|ar|gdb|autoconf|automake|libtool|gperf'
# GNU binutils, make, sed, awk and patch under their GNU names, GRUB, the
# generators that run m4 or are GPL themselves, BusyBox (GPL-2.0), whose
# applets stand in for sed and awk, and the other names the gate and stage-0
# images install for awk and perl (mawk, nawk, perl5.38.2, perldoc).
strict_deny='busybox|flex|lex|perl|perl[0-9][[:alnum:]._-]*|perl(bug|doc|ivp|thanks)|sed|gsed|awk|gawk|mawk|nawk|original-awk|gmake|gpatch|as|strip|size|strings|addr2line|c\+\+filt|elfedit|gprof|gprofng|gp-[[:alnum:]-]+|dwp|ld\.bfd|ld\.gold|gold|grub2?-[[:alnum:]-]+'
component_deny='cmake|python3?'

# Makefile, Makefile.* and Containerfile are literal pathspecs and would only
# match at the repository root, so the build files are named with glob magic.
# That is what makes a recipe under Tools/ or Boot/ get scanned at all.
scripts=$(git ls-files -- '*.sh' '*.bash' '*.yml' '*.yaml' '*.mk' \
    ':(glob)**/Makefile' ':(glob)**/Makefile.*' ':(glob)**/CMakeLists.txt' '*.cmake' \
    ':(glob)**/Containerfile' \
    ':!Kernel/xnu/**' ':!Tools/mig/**' ':!build/**' \
    ${vendored_specs[@]+"${vendored_specs[@]}"} 2>/dev/null)
rs=$(git ls-files -- '*.rs' ':!Kernel/xnu/**' ':!Tools/mig/**' ':!build/**' \
    ${vendored_specs[@]+"${vendored_specs[@]}"} 2>/dev/null)
py=$(git ls-files -- '*.py' ':!Kernel/xnu/**' ':!Tools/mig/**' ':!build/**' \
    ${vendored_specs[@]+"${vendored_specs[@]}"} 2>/dev/null)
specs=$(git ls-files -- ':(glob)Tests/**/test.toml' 2>/dev/null)
if [ -z "$scripts" ] && [ -z "$rs" ]; then
    echo "error: git ls-files found no scripts to scan" >&2
    exit 1
fi

status=0
hits=""
scanned=0

# append_hits <file> <extended-regex> [<text>]: file:line for every
# non-comment match in <file>, or in <text> read as <file>'s lines.
append_hits() {
    local file=$1 pattern=$2 out line text list head tail
    if [ "$#" -gt 2 ]; then
        out=$(grep -nE "$pattern" <<<"$3" 2>/dev/null) || true
    else
        out=$(grep -nE "$pattern" "$file" 2>/dev/null) || true
    fi
    [ -n "$out" ] || return 0
    while IFS= read -r line; do
        [ -n "$line" ] || continue
        line=$file:$line
        text=${line#*:*:}
        # A match in a comment explains the rule; it runs nothing. A #! line
        # names the interpreter that runs the file, so it is not a comment.
        [[ $text =~ ^[[:space:]]*# && ! $line =~ ^[^:]*:1:#! ]] && continue
        # `for x in a b c`: the words after `in` are data the loop tests for,
        # not commands it runs (the Containerfile's guard does exactly this).
        # Blank the list and judge whatever follows its `;` as usual.
        if [[ $text =~ $for_list ]]; then
            list=${BASH_REMATCH[0]}
            head=${text%%"$list"*}
            tail=${text#*"$list"}
            text="$head${list%%in*}in $tail"
        fi
        [[ $text =~ $pattern ]] && hits+=$line$'\n'
    done <<< "$out"
}

q="[\"']"
assign='[A-Za-z_][A-Za-z0-9_]*=[^[:space:]]*'
# `which sed` and `command -v sed` name the program to run it by path, so a
# lookup counts as the program.
wrapper='sudo|doas|setsid|watch|parallel|coproc|exec|eval|env|xargs|time|command|which|builtin|nohup|nice|ionice|stdbuf|timeout|shell|if|then|elif|else|while|until|do|!|RUN'
# The words a wrapper takes before its command: options with or without a
# value, counts, `{}` and assignments, as in `sudo -u nobody perl`,
# `xargs -n 1 sed` or `env LC_ALL=C awk`.
wrapper_arg="(-[^[:space:]]+([[:space:]]+[^-[:space:]][^[:space:]]*)?|[0-9][^[:space:]]*|\\{\\}|$assign)"
sh_c="([^[:space:]]*/)?(ba|da|k|z)?sh[[:space:]]+(-[[:alnum:]]+[[:space:]]+)*-[[:alpha:]]*c[[:space:]]+"
# A subshell or group opens a command only where a command could start, so a
# parenthesis inside a message is not one.
wrapped="(([^[:space:]]*/)?($wrapper)[[:space:]]+(${wrapper_arg}[[:space:]]+)*|${assign}[[:space:]]+|$sh_c|[({][[:space:]]*)*"
# A command also starts inside a process substitution, after a case pattern's
# `)`, in a function body, at a YAML `run:` or `shell:`, and after find's
# -exec, wherever on the line it stands.
lead="(^|[;&|\`]|\\\$\\(|[<>]\\(|(^|[[:space:]])[^()[:space:]]+\\)|\\(\\)|run:|shell:|[[:space:]]-(exec|execdir|ok|okdir)[[:space:]])[[:space:]]*$wrapped"
path="[^[:space:]\"'\`;|&()]*/"
# A cross tool's target triple, as in x86_64-linux-gnu-ld or arm-none-eabi-gcc.
triple='[[:alnum:]_]+-([[:alnum:]_]+-)*(gnu[[:alnum:]_]*|elf|eabi[[:alnum:]_]*)-'
prog="($path)?($triple)?"
# command_at <names> [<recipe prefix>]: one of <names>, by basename, in command
# position. A quoted name must close its quote, which keeps an alternation
# such as 'make|gperf' in a string from reading as a pipe into gperf.
command_at() {
    printf '%s' "$lead${2:-}($q?$prog($1)([[:space:];&)\`]|\$)|$q$prog($1)$q)"
}
# A `for` header up to its `;`: held in a variable because bash cannot parse a
# bare `;` inside [[ =~ ]].
for_list='(^|[^[:alnum:]_])for[[:space:]]+[A-Za-z_][A-Za-z0-9_]*[[:space:]]+in[[:space:]]+[^;]*'

while IFS= read -r f; do
    [ -n "$f" ] || continue
    scanned=$((scanned + 1))
    # These harnesses name gcc as one of the compilers they accept: the corecrypto
    # matrix has it. The gate image has none, and there they use the stage-1 clang.
    case "$f" in
        Tests/host/libcc_kext_coverage/run.sh|Tests/host/libcc_kext_sanitize/run.sh|Tests/host/libcc_kext_arch/run.sh) continue ;;
        # The corecrypto matrix checks a library, not the OS, and its point is
        # that the same units build and pass under more than one toolchain, so
        # it runs the host GCC, binutils and QEMU on public runners. The link
        # gate next to it does the same to prove the archive links with no libc.
        # Neither is part of the GRAPHYX build, which stays in the gate image.
        .github/workflows/corecrypto.yml|Tools/ci/check-freestanding-link.sh) continue ;;
        Tools/ci/check-libcorecrypto-link.sh) continue ;;
    esac
    deny=$legacy_deny
    loose=$legacy_deny
    case "$f" in
        Kernel/make.sh) deny=${legacy_deny/|make|/|} loose=$deny ;;
        Tools/ci/Containerfile) loose=${legacy_deny/|make|/|} ;;
    esac
    append_hits "$f" "(^|[|&;(]|\\\$\\(|[;[:space:]])(sudo[[:space:]]+)?(${loose})([[:space:]]|$)"
    # A Makefile recipe line may start with @, + or -.
    case "$f" in
        *Makefile|*Makefile.*|*.mk) recipe='[-@+]*' ;;
        *) recipe='' ;;
    esac
    append_hits "$f" "$(command_at "${deny}|${strict_deny}" "$recipe")"
    # `#!/usr/bin/env perl` names a program as much as a command line does.
    append_hits "$f" "^#!.*[/[:space:]](${legacy_deny}|${strict_deny})([[:space:]]|$)"

    case "$f" in
        Tools/ci/Containerfile|.github/workflows/stage1-llvm.yml) ;;
        *) append_hits "$f" "$(command_at apt-get)" ;;
    esac

    case "$f" in
        Tools/toolchain/llvm/*|Tools/toolchain/swift/*|.github/workflows/stage1-llvm.yml) ;;
        *) append_hits "$f" "$(command_at "${component_deny}")" ;;
    esac
done <<< "$scripts"

# forge test runs a spec's `run` through sh -c, so each is a command line. The
# value is judged as forge reads it, on the line that sets it.
. Tools/ci/testspec.sh
while IFS= read -r f; do
    [ -n "$f" ] || continue
    scanned=$((scanned + 1))
    testspec_read "$f"
    [ "$spec_run_line" -gt 0 ] || continue
    run_text=$(printf '%*s' "$((spec_run_line - 1))" '' | tr ' ' '\n')${spec_run//$'\n'/ ; }
    append_hits "$f" "$(command_at "${legacy_deny}|${strict_deny}|apt-get|${component_deny}")" "$run_text"
done <<< "$specs"

# joined <file> <call>: line by line, each line with the lines it runs on
# into: those after a <call>( or <call>([ that ends it, and those that start
# with `.`, a method call chained to it. A program named on a later line is
# judged against the line that starts the call.
joined() {
    local -a lines
    local i j text next open="($2)\\([[:space:]]*(\\[[[:space:]]*)?$"
    while IFS= read -r line; do lines+=("$line"); done <"$1"
    for ((i = 0; i < ${#lines[@]}; i++)); do
        text=${lines[i]}
        for ((j = i + 1; j < ${#lines[@]}; j++)); do
            next=${lines[j]#"${lines[j]%%[![:space:]]*}"}
            [[ $text =~ $open || $next == .* ]] || break
            text+=$next
        done
        printf '%s\n' "$text"
    done
}

# Rust runs a program through Command::new and writes ninja rules whose
# `command =` is a shell command line. A shell or wrapper given to
# Command::new runs its first argument that is not an option: `sh -c "sed …"`
# and `env sed` are judged through the .arg and .args that follow.
# Command::new(<variable>) names no program here; what the variable holds is
# not followed (GAP-10).
rs_deny="${legacy_deny}|${strict_deny}"
rs_runner="Command::new\\([[:space:]]*\"([^\"]*/)?((ba|da|k|z)?sh|$wrapper)\"[[:space:]]*\\)"
# An argument before the program: an option or, for env, an assignment.
before="(-[^\"']*|[A-Za-z_][A-Za-z0-9_]*=[^\"']*)"
rs_option="[[:space:]]*\\.arg\\([[:space:]]*\"$before\"[[:space:]]*\\)"
rs_first="[[:space:]]*\\.args?\\([[:space:]]*&?\\[?[[:space:]]*(\"$before\"[[:space:]]*,[[:space:]]*)*\""
while IFS= read -r f; do
    [ -n "$f" ] || continue
    scanned=$((scanned + 1))
    chained=$(joined "$f" 'Command::new')
    append_hits "$f" "Command::new\\([[:space:]]*\"$prog(${rs_deny})\"" "$chained"
    append_hits "$f" "$rs_runner($rs_option)*$rs_first([^\"]*([;&|]|\\\$\\()[[:space:]]*)?$wrapped$prog(${rs_deny})(\"|[[:space:];&])" "$chained"
    append_hits "$f" "command[[:space:]]*=[[:space:]]*$wrapped([^\"\\\\]*([;&|]|\\\$\\()[[:space:]]*$wrapped)?$q?$prog(${rs_deny})([[:space:]\"'\`;|&)\\\\]|\$)"
done <<< "$rs"

# Python runs a program through subprocess, os.system and their kin; a
# string there is a command line, the first item of a list the program. The
# subprocess calls count without their module too, as `from subprocess
# import run` leaves them, and a list that starts with a shell or wrapper,
# ["env", "sed"], is judged at the program it runs.
py_runner="${q}([^\"']*/)?((ba|da|k|z)?sh|$wrapper)${q}[[:space:]]*,[[:space:]]*(${q}${before}${q}[[:space:]]*,[[:space:]]*)*"
py_call='(subprocess\.)?(run|call|check_call|check_output|Popen|getoutput|getstatusoutput)|os\.(system|popen|exec[a-z]*|spawn[a-z]*)'
while IFS= read -r f; do
    [ -n "$f" ] || continue
    scanned=$((scanned + 1))
    append_hits "$f" "(^|[^[:alnum:]_.])($py_call)\\([[:space:]]*\\[?[[:space:]]*($py_runner)*[rbuf]?$q([^\"']*([;&|]|\\\$\\()[[:space:]]*)?$wrapped$prog(${rs_deny})($q|[[:space:];&])" "$(joined "$f" "$py_call")"
done <<< "$py"

if [ -n "$hits" ]; then
    # A line can match more than one rule; it is reported once.
    printf '%s' "$hits" | sort -t: -k1,1 -k2,2n -u >&2
    echo "error: a GPL or restricted program is invoked from a build script (see lines above)" >&2
    status=1
fi

if [ ! -s Manifests/mig/scanner/lexxer.c ]; then
    echo "error: Manifests/mig/scanner/lexxer.c is missing; the mig build would need flex and m4, which are not allowed" >&2
    status=1
fi

if [ "$status" -eq 0 ]; then
    echo "host tool gate OK: $scanned files scanned, no GPL program is invoked by the build"
fi
exit "$status"
