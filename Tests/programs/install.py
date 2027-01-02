# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors

"""Installs programs that Homebrew built, as `brew install` leaves them, for the volume of
Tests/boot/smoke-programs.sh.

    python3 Tests/programs/install.py <directory with the bottles> <new directory>

It is run by hand: no build step runs Python. Each bottle is found in the first directory by
the digest that packages.toml has for it, under any name. A missing directory ends with status
77, a missing bottle with 1. <new directory>/<architecture> gets `root`, with the packages below
Homebrew's prefix and the cases of Tests/images/programs/cases.py that can run, and `files`,
which names each Mach-O file in it, "signed" or "unsigned" first.

As an installation does, this replaces the placeholders in a program's load commands by the
prefix and brings its ad hoc signature up to date. Nothing else of a program changes, and none
is run.
"""

import hashlib
import os
import stat
import struct
import subprocess
import sys
import tarfile
import tomllib

HERE = os.path.dirname(os.path.abspath(__file__))
CASES = os.path.join(HERE, '../images/programs/cases.py')
PREFIX = {'x86_64': '/usr/local', 'arm64': '/opt/homebrew'}
CPU = {'x86_64': 0x01000007, 'arm64': 0x0100000C}
MAGIC, FAT_MAGICS = b'\xcf\xfa\xed\xfe', (b'\xca\xfe\xba\xbe', b'\xca\xfe\xba\xbf')
# LC_LOAD_DYLIB, LC_ID_DYLIB, LC_LOAD_WEAK_DYLIB, LC_RPATH, LC_REEXPORT_DYLIB, LC_LAZY_LOAD_DYLIB
# and LC_LOAD_UPWARD_DYLIB, without LC_REQ_DYLD
PATH_COMMANDS = (0x0C, 0x0D, 0x18, 0x1C, 0x1F, 0x20, 0x23)
LC_SEGMENT_64, LC_CODE_SIGNATURE = 0x19, 0x1D
CODE_DIRECTORY, SHA256 = 0xFADE0C02, 2


def fail(message, status=1):
    print(f'install.py: {message}', file=sys.stderr)
    sys.exit(status)


def commands(image):
    offset = 32
    for _ in range(struct.unpack_from('<I', image, 16)[0]):
        command, size = struct.unpack_from('<II', image, offset)
        if size < 8 or offset + size > len(image):
            raise ValueError('a load command leaves the file')
        yield command & 0x7FFFFFFF, offset, size
        offset += size


def first_content(image):
    """Where the first section begins: the load commands have the room before it."""
    lowest = len(image)
    for command, offset, _ in commands(image):
        if command != LC_SEGMENT_64:
            continue
        for index in range(struct.unpack_from('<I', image, offset + 64)[0]):
            section = offset + 72 + 80 * index
            size, start = struct.unpack_from('<QI', image, section + 40)
            if size != 0 and start != 0:
                lowest = min(lowest, start)
    return lowest


def relocate(image, prefix):
    """Replaces the placeholders; returns whether there were any. A longer path makes its load
    command longer, as in Homebrew, and the ones after it move into the room behind them."""
    written, changed = bytearray(), False
    for command, offset, size in commands(image):
        body = bytes(image[offset : offset + size])
        if command in PATH_COMMANDS:
            start = struct.unpack_from('<I', body, 8)[0]
            old = body[start:].split(b'\0')[0]
            new = old.replace(b'@@HOMEBREW_PREFIX@@', prefix.encode())
            new = new.replace(b'@@HOMEBREW_CELLAR@@', prefix.encode() + b'/Cellar')
            if new != old:
                size = (start + len(new) + 1 + 7) & ~7
                body = (body[:4] + struct.pack('<I', size) + body[8:start] + new).ljust(size, b'\0')
                changed = True
        written += body
    if changed:
        before = struct.unpack_from('<I', image, 20)[0]
        if 32 + len(written) > first_content(image):
            raise ValueError('no room for the longer paths')
        struct.pack_into('<I', image, 20, len(written))
        image[32 : 32 + max(before, len(written))] = written.ljust(before, b'\0')
    return changed


def rehash(image):
    """Writes the page hashes of each code directory again; returns whether there is a signature."""
    place = next((o for c, o, _ in commands(image) if c == LC_CODE_SIGNATURE), None)
    if place is None:
        return False
    base = struct.unpack_from('<I', image, place + 8)[0]
    for index in range(struct.unpack_from('>I', image, base + 8)[0]):
        blob = base + struct.unpack_from('>I', image, base + 16 + 8 * index)[0]
        magic = struct.unpack_from('>I', image, blob)[0]
        if magic != CODE_DIRECTORY:
            continue
        hashes, _, _, slots, limit = struct.unpack_from('>5I', image, blob + 16)
        size, kind, _, page = struct.unpack_from('>4B', image, blob + 36)
        if kind != SHA256 or size != 32:
            raise ValueError(f'a code directory with hash type {kind}')
        for slot in range(slots):
            piece = image[slot << page : min((slot + 1) << page, limit)]
            at = blob + hashes + 32 * slot
            image[at : at + 32] = hashlib.sha256(piece).digest()
    return True


def install_file(path, arch, prefix):
    """Returns "signed" or "unsigned", and None for a file that is not loaded."""
    with open(path, 'rb') as file:
        image = bytearray(file.read())
    if image[:4] in FAT_MAGICS:
        raise ValueError('a universal file')
    if image[:4] != MAGIC:
        return None
    if struct.unpack_from('<I', image, 4)[0] != CPU[arch]:
        raise ValueError('a program of the other architecture')
    if struct.unpack_from('<I', image, 12)[0] == 1:  # MH_OBJECT is never loaded
        return None
    changed = relocate(image, prefix)
    signed = rehash(image) if changed else any(c == LC_CODE_SIGNATURE for c, _, _ in commands(image))
    mode = stat.S_IMODE(os.stat(path).st_mode)
    os.chmod(path, mode | stat.S_IWUSR)
    if changed:
        with open(path, 'r+b') as file:
            file.write(image)
    return 'signed' if signed else 'unsigned'


def install(arch, packages, bottles, out):
    root = os.path.join(out, 'root')
    os.makedirs(root)
    prefix = PREFIX[arch]
    cases = os.path.join(root, 'cases')
    subprocess.run([sys.executable, '-I', CASES, cases, prefix], check=True)
    programs = {}
    for name in sorted(os.listdir(cases)):
        if name.endswith('.run'):
            with open(os.path.join(cases, name)) as file:
                programs[name] = file.readline().removeprefix(f'{prefix}/opt/').split('/')[0]

    wanted = set()
    for program in sorted(set(programs.values())):
        closure, queue = set(), [program]
        while queue:
            name = queue.pop()
            closure.add(name)
            queue += [n for n in packages[name].get('needs', []) if n not in closure]
        absent = sorted(name for name in closure if arch not in packages[name])
        if absent:
            print(f'install.py: {program} is left out: no {arch} bottle is pinned for '
                  f'{", ".join(absent)}', file=sys.stderr)
            for case in (c for c, p in programs.items() if p == program):
                os.remove(os.path.join(cases, case))
        else:
            wanted |= closure

    missing = [n for n in sorted(wanted) if packages[n][arch]['sha256'] not in bottles]
    for name in missing:
        pin = packages[name][arch]
        print(f'install.py: no file with the SHA-256 of {name}: {pin["url"]}', file=sys.stderr)
    if missing:
        fail(f'{len(missing)} of {len(wanted)} {arch} bottles are missing')

    top = root + prefix
    os.makedirs(os.path.join(top, 'Cellar'))
    os.makedirs(os.path.join(top, 'opt'))
    listed = []
    for name in sorted(wanted):
        keg = os.path.join(top, 'Cellar', name)
        with tarfile.open(bottles[packages[name][arch]['sha256']]) as bottle:
            bottle.extractall(os.path.join(top, 'Cellar'), filter='data')
        versions = os.listdir(keg)
        if len(versions) != 1:
            fail(f'{name}: {len(versions)} versions in one bottle')
        os.symlink(f'../Cellar/{name}/{versions[0]}', os.path.join(top, 'opt', name))
        for directory, _, files in sorted(os.walk(keg)):
            for file in sorted(files):
                path = os.path.join(directory, file)
                if os.path.islink(path):
                    continue
                try:
                    state = install_file(path, arch, prefix)
                except (ValueError, struct.error) as error:
                    fail(f'{path}: {error}')
                if state:
                    listed.append(f'{state} {os.path.relpath(path, root)}\n')
    with open(os.path.join(out, 'files'), 'x') as file:
        file.writelines(listed)
    count = sum(name.endswith('.run') for name in os.listdir(cases))
    print(f'{arch}: {len(wanted)} packages, {len(listed)} Mach-O files, {count} cases')


def main():
    if len(sys.argv) != 3:
        fail('usage: install.py <directory with the bottles> <new directory>', 2)
    folder, out = sys.argv[1:]
    if not os.path.isdir(folder):
        fail(f'SKIP: no directory {folder}', 77)
    with open(os.path.join(HERE, 'packages.toml'), 'rb') as file:
        packages = {p['name']: p for p in tomllib.load(file)['package']}
    bottles = {}
    for name in sorted(os.listdir(folder)):
        path = os.path.join(folder, name)
        if os.path.isfile(path):
            with open(path, 'rb') as file:
                bottles[hashlib.file_digest(file, 'sha256').hexdigest()] = path
    os.mkdir(out)
    for arch in PREFIX:
        install(arch, packages, bottles, os.path.join(out, arch))


main()
