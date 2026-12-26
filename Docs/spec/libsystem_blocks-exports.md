<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libsystem_blocks exports

Expected symbol list for `libsystem_blocks.dylib` from the pinned tree `Libraries/libclosure`.
The list was recorded from the built dylib with `llvm-nm -gUj` and is the
contract the component test enforces; Mach-O names carry a leading
underscore. The built dylib has **19** exports on `x86_64-graphyx` and **19** on
`arm64-graphyx` (measured with `llvm-nm -gUj`). Both export every
symbol below except the documented per-target differences.

## Exports

Both targets: `_Block_size`, `__Block_copy`, `__Block_extended_layout`,
  `__Block_has_signature`, `__Block_isDeallocating`, `__Block_layout`,
  `__Block_object_assign`, `__Block_object_dispose`, `__Block_release`,
  `__Block_signature`, `__Block_tryRetain`, `__Block_use_RR2`,
  `__Block_use_stret`, `__NSConcreteAutoBlock`, `__NSConcreteFinalizingBlock`,
  `__NSConcreteGlobalBlock`, `__NSConcreteMallocBlock`,
  `__NSConcreteStackBlock`, `__NSConcreteWeakBlockVariable`

## Gap

The Objective-C classes `data.m` defines (`_OBJC_CLASS_$___NS*Block__`, their metaclasses and
`_OBJC_IVAR_$___NSBlockVariable__.*`, 18 names) need objc4 and are left out until it is
built (ADR-184). The `__NSConcrete*` names a compiler refers to are there.
