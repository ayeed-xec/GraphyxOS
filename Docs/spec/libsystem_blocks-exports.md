<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libsystem_blocks exports

Expected symbol list for `libsystem_blocks.dylib` from the pinned tree `Libraries/libclosure`.
The list was recorded from the built dylib with `llvm-nm -gUj` and is the
contract the component test enforces; Mach-O names carry a leading
underscore. The built dylib has **37** exports on
`x86_64-graphyx` and on `arm64-graphyx` (measured with `llvm-nm -gUj`).

The classes are the ones `data.m` defines, each a subclass of `NSObject`. The `isa` names a
compiler puts in a block are second names of the classes
(`Libraries/libclosure/Blocks.alias`), so every block is an object (ADR-270).

## Exports

Both targets:

  `_Block_size`, `_OBJC_CLASS_$___NSAutoBlock__`, `_OBJC_CLASS_$___NSBlockVariable__`,
  `_OBJC_CLASS_$___NSFinalizingBlock__`, `_OBJC_CLASS_$___NSGlobalBlock__`,
  `_OBJC_CLASS_$___NSMallocBlock__`, `_OBJC_CLASS_$___NSStackBlock__`,
  `_OBJC_IVAR_$___NSBlockVariable__.byref_destroy`,
  `_OBJC_IVAR_$___NSBlockVariable__.byref_keep`,
  `_OBJC_IVAR_$___NSBlockVariable__.containedObject`, `_OBJC_IVAR_$___NSBlockVariable__.flags`,
  `_OBJC_IVAR_$___NSBlockVariable__.forwarding`, `_OBJC_IVAR_$___NSBlockVariable__.size`,
  `_OBJC_METACLASS_$___NSAutoBlock__`, `_OBJC_METACLASS_$___NSBlockVariable__`,
  `_OBJC_METACLASS_$___NSFinalizingBlock__`, `_OBJC_METACLASS_$___NSGlobalBlock__`,
  `_OBJC_METACLASS_$___NSMallocBlock__`, `_OBJC_METACLASS_$___NSStackBlock__`, `__Block_copy`,
  `__Block_extended_layout`, `__Block_has_signature`, `__Block_isDeallocating`,
  `__Block_layout`, `__Block_object_assign`, `__Block_object_dispose`, `__Block_release`,
  `__Block_signature`, `__Block_tryRetain`, `__Block_use_RR2`, `__Block_use_stret`,
  `__NSConcreteAutoBlock`, `__NSConcreteFinalizingBlock`, `__NSConcreteGlobalBlock`,
  `__NSConcreteMallocBlock`, `__NSConcreteStackBlock`, `__NSConcreteWeakBlockVariable`

## Gap

Nothing that the published source defines is missing.
