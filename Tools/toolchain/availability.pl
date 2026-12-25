#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The release table bsd/sys/make_symbol_aliasing.sh reads. It asks
# `availability.pl --macosx` and `availability.pl --ios` for one release per
# line, oldest first, and turns each into a __MAC_x_y / __IPHONE_x_y define
# and the value cdefs.h compares against. Anything not listed here simply has
# no symbol-aliasing aliases, so the table covers every release whose headers
# this tree carries.
#
# A macOS release before 10.10 is numbered 10.x, from 11 on a single number,
# and the same releases are Darwin 20 onwards; the iOS column is the other
# platform the same headers serve.

usage() {
    echo "usage: availability.pl --macosx|--ios" >&2
    exit 1
}

[ $# -eq 1 ] || usage

case "$1" in
--macosx)
    cat <<'EOF'
10.0
10.1
10.2
10.3
10.4
10.5
10.6
10.7
10.8
10.9
10.10
10.11
10.12
10.13
10.14
10.15
11.0
12.0
13.0
14.0
15.0
26.0
EOF
    ;;
--ios)
    cat <<'EOF'
2.0
3.0
4.0
5.0
6.0
7.0
8.0
9.0
10.0
11.0
12.0
13.0
14.0
15.0
16.0
17.0
18.0
26.0
EOF
    ;;
*)
    usage
    ;;
esac
