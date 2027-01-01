# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
"""A library's versions in its manifest are versions a Mac recorded for its install name.

The probe results hold the identity of every library a probe saw: `current=` and
`compatibility=` beside an `install-name=` or a `kind=id name=`. A manifest whose install
name has such records must carry one of the recorded pairs; a program that compares the
version it runs with to the one it was linked against sees the difference otherwise.
"""
import glob
import os
import re
import sys

root = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "..", ".."))
recorded = {}
pattern = re.compile(
    r"(?:install-name=|kind=id name=)(\S+) current=([0-9.]+) compatibility=([0-9.]+)")
for path in glob.glob(os.path.join(root, "Tests", "probes", "results", "*.txt")):
    with open(path, errors="replace") as lines:
        for line in lines:
            found = pattern.search(line)
            if found:
                recorded.setdefault(found.group(1), set()).add((found.group(2), found.group(3)))

checked = failed = 0
for path in sorted(glob.glob(os.path.join(root, "Manifests", "*", "manifest.toml"))):
    fields = {}
    with open(path) as lines:
        for line in lines:
            found = re.match(r'\s*(install_name|current_version|compatibility_version)\s*=\s*"([^"]*)"',
                             line)
            if found:
                fields.setdefault(found.group(1), found.group(2))
    name = fields.get("install_name")
    if name not in recorded or "current_version" not in fields:
        continue
    checked += 1
    ours = (fields["current_version"], fields.get("compatibility_version", ""))
    if ours not in recorded[name]:
        failed += 1
        print("FAIL: %s has %s/%s; recorded for %s: %s" % (
            os.path.relpath(path, root), ours[0], ours[1], name,
            ", ".join("%s/%s" % pair for pair in sorted(recorded[name]))))
print("manifest_versions: %d manifests with records, %d failed" % (checked, failed))
if failed == 0 and checked > 0:
    print("manifest_versions: every recorded version matches")
sys.exit(1 if failed or not checked else 0)
