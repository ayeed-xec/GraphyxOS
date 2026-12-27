<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# ncurses on macOS 26.5

What macOS 26.5 exposes for ncurses, from the public SDK and `apple-oss-distributions/ncurses`.

## Library

| Field | Value |
| --- | --- |
| Vendored source | `apple-oss-distributions/ncurses`, tag `ncurses-79`, commit `1d2f7b26157890a542d967be0d1236e7a97f8f5b` |
| Install name | `/usr/lib/libncurses.5.4.dylib` |
| Compatibility version | 5.4.0 |
| Current version | 5.4.0 (ABI pinned to 5.4 by `--with-abi-version=5.4`; code is ncurses 6.0) |
| Build | One wide-character library: `--enable-widec --enable-ext-colors --with-abi-version=5.4` |
| Aliases | `libncurses.dylib` (link alias), `libcurses.dylib` |
| Private symbols | Not hidden yet; an `unexports` list is still to be added |

The wide-character entry points (`wadd_wch`, `wget_wch`, `el_wgets`, ...) live in the
same `libncurses.5.4.dylib`; macOS does not ship a separate `libncursesw`.

## Headers

`/usr/include/curses.h`, `term.h`, `termcap.h`, `unctrl.h`, `ncurses_dll.h`, generated
by Apple's `curses.head` + `MKkey_defs.sh` + `curses.wide` + `curses.tail` and
`generate-syms.py` (ABI 5.4/6.0 symbol-versioned declarations under `__APPLE__`).
They are committed under `Libraries/ncurses/ncurses/gen/`.

## Terminal database

`/usr/share/terminfo` and `/etc/terminfo`, compiled from `ncurses/misc/terminfo.src`
by host `tic` at image build time. The directory of an entry is the first
character's code in hexadecimal, `78/xterm`, because macOS's `ncurses_cfg.h` leaves
`MIXEDCASE_FILENAMES` out (`LEAF_FMT` in `curses.priv.h`, ADR-195).
