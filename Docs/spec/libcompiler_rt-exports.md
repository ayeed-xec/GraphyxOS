<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libcompiler_rt exports

Expected symbol list for `libcompiler_rt.dylib` from the pinned tree `Libraries/compiler-rt`.
The list was recorded from the built dylib with `llvm-nm -gUj` and is the
contract the component test enforces; Mach-O names carry a leading
underscore. The built dylib has **159** exports on `x86_64-graphyx` and **146** on
`arm64-graphyx` (measured with `llvm-nm -gUj`). Both export every
symbol below except the documented per-target differences.

`___chkstk_darwin` has no code here: it is a re-export of `____chkstk_darwin` from
`libsystem_pthread` (`Manifests/compiler-rt/libcompiler_rt.aliases`, and
`Docs/spec/real-binaries.md`, "The stack probe").

## Exports

Both targets: `___absvdi2`, `___absvsi2`, `___absvti2`, `___adddf3`, `___addsf3`,
  `___addvdi3`, `___addvsi3`, `___addvti3`, `___ashldi3`, `___ashlti3`,
  `___ashrdi3`, `___ashrti3`, `___bswapdi2`, `___bswapsi2`, `___chkstk_darwin`,
  `___clear_cache`,
  `___clzdi2`, `___clzsi2`, `___clzti2`, `___cmpdi2`, `___cmpti2`,
  `___ctzdi2`, `___ctzsi2`, `___ctzti2`, `___divdc3`, `___divdf3`,
  `___divdi3`, `___divmoddi4`, `___divmodsi4`, `___divmodti4`, `___divsc3`,
  `___divsf3`, `___divsi3`, `___divti3`, `___emutls_get_address`,
  `___enable_execute_stack`, `___eqdf2`, `___eqsf2`, `___extendhfdf2`,
  `___extendhfsf2`, `___extendsfdf2`, `___fe_getround`, `___fe_raise_inexact`,
  `___ffsdi2`, `___ffssi2`, `___ffsti2`, `___fixdfdi`, `___fixdfsi`,
  `___fixdfti`, `___fixsfdi`, `___fixsfsi`, `___fixsfti`, `___fixunsdfdi`,
  `___fixunsdfsi`, `___fixunsdfti`, `___fixunssfdi`, `___fixunssfsi`,
  `___fixunssfti`, `___floatdidf`, `___floatdisf`, `___floatsidf`,
  `___floatsisf`, `___floattidf`, `___floattisf`, `___floatundidf`,
  `___floatundisf`, `___floatunsidf`, `___floatunsisf`, `___floatuntidf`,
  `___floatuntisf`, `___gcc_personality_v0`, `___gedf2`, `___gesf2`,
  `___gnu_f2h_ieee`, `___gnu_h2f_ieee`, `___gtdf2`, `___gtsf2`,
  `___isOSVersionAtLeast`, `___isPlatformOrVariantPlatformVersionAtLeast`,
  `___isPlatformVersionAtLeast`, `___ledf2`, `___lesf2`, `___lshrdi3`,
  `___lshrti3`, `___ltdf2`, `___ltsf2`, `___moddi3`, `___modsi3`, `___modti3`,
  `___muldc3`, `___muldf3`, `___muldi3`, `___mulodi4`, `___mulosi4`,
  `___muloti4`, `___mulsc3`, `___mulsf3`, `___multi3`, `___mulvdi3`,
  `___mulvsi3`, `___mulvti3`, `___nedf2`, `___negdf2`, `___negdi2`,
  `___negsf2`, `___negti2`, `___negvdi2`, `___negvsi2`, `___negvti2`,
  `___nesf2`, `___paritydi2`, `___paritysi2`, `___parityti2`,
  `___popcountdi2`, `___popcountsi2`, `___popcountti2`, `___powidf2`,
  `___powisf2`, `___subdf3`, `___subsf3`, `___subvdi3`, `___subvsi3`,
  `___subvti3`, `___truncdfhf2`, `___truncdfsf2`, `___truncsfhf2`,
  `___ucmpdi2`, `___ucmpti2`, `___udivdi3`, `___udivmoddi4`, `___udivmodsi4`,
  `___udivmodti4`, `___udivsi3`, `___udivti3`, `___umoddi3`, `___umodsi3`,
  `___umodti3`, `___unorddf2`, `___unordsf2`, `_atomic_flag_clear`,
  `_atomic_flag_clear_explicit`, `_atomic_flag_test_and_set`,
  `_atomic_flag_test_and_set_explicit`, `_atomic_signal_fence`,
  `_atomic_thread_fence`

x86_64 only: `___divxc3`, `___extendhfxf2`, `___fixunsxfdi`, `___fixunsxfsi`,
  `___fixunsxfti`, `___fixxfdi`, `___fixxfti`, `___floatdixf`, `___floattixf`,
  `___floatundixf`, `___floatuntixf`, `___mulxc3`, `___powixf2`,
  `___truncxfhf2`

arm64 only: `___init_cpu_features_resolver`

## Gap

No additional gap: the per-target differences above are recorded
explicitly (x86_64 only 14, arm64 only 1), and the built dylib
exports exactly the symbols listed for its target.
