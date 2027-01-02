<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# IOKit.framework

The user-space half of IOKit: the library a program links to find, open and talk to
devices, over the objects that the drivers in
[Kernel/Extensions/](../../Kernel/Extensions/) publish. It is Apple's IOKitUser from
`Frameworks/IOKitUser`, built a part at a time.

- [Docs/spec/IOKit.md](../../Docs/spec/IOKit.md): the design and the order of the parts.
- [sources.md](sources.md): which of Apple's files are in, and the patches.
- [Docs/spec/IOKit-exports.md](../../Docs/spec/IOKit-exports.md): what it exports.
- `Manifests/IOKitUser`: where the source comes from, and the patches themselves.
