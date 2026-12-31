#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Checks the step-4 design documents and ADR-460..465 against the tree:
# a file or suite named beside "built", "written", "proves" or "fuzzed" must
# exist; ADR-462 and ADR-463 are proposals that carry the family comparison
# and the IOKit entry points programs use; the unbuilt HID descriptor parser
# is named only as not written.
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
cd "$root"
docs=(Docs/design/WS20-MACH-TRANSPORT.md Docs/design/WS21-IOSURFACE.md
      Docs/design/WS22-DISPLAY.md Docs/design/WS23-INPUT.md
      Docs/design/WS24-SERVICES-WINDOWSERVER.md Docs/design/WS25-SKYLIGHT-EXPORTS.md)
adrs="$(mktemp)"
trap 'rm -f "$adrs"' EXIT
awk '/^### ADR-460/,0' Docs/DECISIONS.md > "$adrs"
checks=0
failed=0

check() {
    checks=$((checks + 1))
    if ! "$@"; then
        failed=$((failed + 1))
        echo "FAIL: $*" >&2
    fi
}

check_file() {
    [ -e "$1" ] || { echo "missing file: $1" >&2; return 1; }
}

# Files and suites the documents name as existing must exist.
for path in \
    Boot/include/boot_args.h Boot/run-xnu-arm64.sh Boot/run-xnu.sh \
    Services/launchd/src/jobwire.h Docs/spec/windowserver.md \
    PrivateFrameworks/SkyLight/src/shared/ws_wire.c \
    PrivateFrameworks/SkyLight/src/shared/ws_wire.h \
    PrivateFrameworks/SkyLight/src/server/ws_server.h \
    PrivateFrameworks/SkyLight/src/server/ws_composite.h \
    PrivateFrameworks/SkyLight/src/server/ws_router.h \
    PrivateFrameworks/SkyLight/src/server/ws_hid.h \
    PrivateFrameworks/SkyLight/src/server/ws_hid.c \
    PrivateFrameworks/SkyLight/src/shared/ws_transport.c \
    PrivateFrameworks/SkyLight/src/shared/ws_transport.h \
    PrivateFrameworks/SkyLight/src/shared/ws_surface.c \
    PrivateFrameworks/SkyLight/src/shared/ws_surface.h \
    PrivateFrameworks/SkyLight/src/shared/ws_display.c \
    PrivateFrameworks/SkyLight/src/shared/ws_display.h \
    Kernel/Extensions/IOUSBXHCI/src/ws_xhci_ring.c \
    Kernel/Extensions/IOUSBXHCI/src/ws_xhci_ring.h \
    Tests/host/skylight_transport/check.c \
    Tests/host/skylight_surface/check.c \
    Tests/host/skylight_display/check.c \
    Tests/host/skylight_xhci/check.c \
    Tests/host/skylight_hid/check.c; do
    check check_file "$path"
done

# The xHCI ring is driver code: it must not sit under SkyLight.
check test ! -e PrivateFrameworks/SkyLight/src/shared/ws_xhci_ring.c
check test ! -e PrivateFrameworks/SkyLight/src/shared/ws_xhci_ring.h

# Every suite named in the six documents and the six ADRs exists.
suites="$(grep -hoE 'Tests/host/[A-Za-z0-9_]+' "${docs[@]}" "$adrs" | sort -u)"
for suite in $suites; do
    if [ "$suite" = "Tests/host/skylight_hiddesc" ] && [ ! -e "$suite" ]; then
        continue # checked with the parser claim below
    fi
    check check_file "$suite/check.c"
done

# The unbuilt descriptor parser and its suite may appear only as not written.
if [ ! -e PrivateFrameworks/SkyLight/src/shared/ws_hid_desc.c ]; then
    for f in "${docs[@]}" "$adrs"; do
        while IFS= read -r line; do
            case "$line" in
                *ws_hid_desc*|*skylight_hiddesc*)
                    case "$line" in
                        *"not written"*|*"planned"*) ;;
                        *) echo "false claim about ws_hid_desc in $f: $line" >&2; failed=$((failed + 1)) ;;
                    esac
                    ;;
            esac
            checks=$((checks + 1))
        done < "$f"
    done
fi
if [ -e PrivateFrameworks/SkyLight/src/shared/ws_hid_desc.c ] && [ ! -e Tests/host/skylight_hiddesc/check.c ]; then
    echo "ws_hid_desc.c exists without its suite" >&2
    failed=$((failed + 1))
fi

# ADR-462 and ADR-463 are proposals with the comparison the owner asked for.
for adr in ADR-462 ADR-463; do
    body="$(awk -v a="### $adr " 'index($0, a) == 1 { p = 1; next } p && /^### ADR-/ { exit } p { print }' "$adrs")"
    checks=$((checks + 1))
    if ! printf '%s\n' "$body" | grep -q '\*\*Proposed\.\*\*'; then
        echo "$adr is not marked **Proposed.**" >&2
        failed=$((failed + 1))
    fi
done
adr462="$(awk '/^### ADR-462 /{p=1;next} p&&/^### ADR-/{exit} p' "$adrs")"
for word in IOGraphicsFamily IOFramebuffer IOPCIFamily APSL 'Missing parts' 'Size' 'IOKit calls' IONVMeFamily IO82574L; do
    check grep -qi -- "$word" <<<"$adr462"
done
adr463="$(awk '/^### ADR-463 /{p=1;next} p&&/^### ADR-/{exit} p' "$adrs")"
for word in IOHIDFamily IOHIDSystem IOHIDEventSystem IOPCIFamily IOUSBFamily APSL 'Missing parts' 'Size' 'IOKit calls' IONVMeFamily IO82574L; do
    check grep -qi -- "$word" <<<"$adr463"
done

# Every "built" or "proves" sentence names files that exist.
claim_lines="$(grep -hnE '\b(built|proves|proven|fuzzed)\b' "${docs[@]}" "$adrs" \
    | grep -vE 'not built|not written|after approval|is built from|built on IOKit|built against' || true)"
while IFS= read -r line; do
    [ -n "$line" ] || continue
    for token in $(grep -oE '`[A-Za-z0-9_./-]+\.(c|h|sh|md|toml)`' <<<"$line" | tr -d '`'); do
        checks=$((checks + 1))
        if [ -e "$token" ]; then
            continue
        fi
        if find . -path ./.git -prune -o -name "$(basename "$token")" -print | grep -q .; then
            continue
        fi
        echo "claim names a missing file: $token in: $line" >&2
        failed=$((failed + 1))
    done
done <<<"$claim_lines"

echo "skylight_docs: $checks checks, $failed failed"
[ "$failed" -eq 0 ]
