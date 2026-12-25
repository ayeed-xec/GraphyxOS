<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# keymgr: pointers under integer keys, process-wide and per thread

What `/usr/lib/system/libkeymgr.dylib` exports on macOS 26 and what each export does.
The library keeps one pointer per integer key for the whole process, with a lock the
caller holds between a get and the matching set or unlock, and one pointer per key for
each thread. Nothing in our tree calls it. Programs built for the oldest macOS targets
do: their start-up code calls `__keymgr_dwarf2_register_sections` before `main` (S4),
so they cannot start without the library. It is an optional member of libSystem (S8;
[SYSTEM-DESIGN](../design/archive/SYSTEM-DESIGN.md) S13).

GRAPHYX writes its own keymgr under BSD-2-Clause. Apple's keymgr source is GPL and was
not opened for this spec or for the code, in any copy. Neither were GCC's Darwin files,
Apple's SDK headers, or Apple's binary, apart from calling its exports from the probe
(ADR-13, ADR-48, ADR-117). Every claim cites a public source or a check line of the
probe [`Tests/probes/keymgr/api`](../../Tests/probes/keymgr/api/main.c), request R8 in
[REQUESTS.md](../../Tests/probes/REQUESTS.md).

The target is parity with macOS 26, in behaviour and in design. Behaviour: for every
check of the probe our library prints the line macOS 26 prints, and a difference is a
defect in our library. Design: we build it as macOS builds a member of libSystem,
wherever a source or a check shows how: the names, the install name, the
`os_alloc_once` slot reserved for keymgr (claim 25), and set-up on first use with no
initializer. What only Apple's source could show stays our own choice, and "Design"
says which parts those are.

The probe has not run yet. A claim about what macOS 26 does at run time is
`pending-probe` and names the check line that settles it; until then its text is what
we expect to see, not what was seen. Names are C names; the exported symbol has one
more leading underscore.

## Sources

| Id | Source |
|---|---|
| S1 | apple-oss-distributions/Libsystem, tag `Libsystem-125.2` (APSL-2.0). `Platforms/MacOSX/System.order:40,44,46,832,833,985,1100,1826,1828`: the names libSystem placed in its image (`Platforms/AppleTV/System.order` has the same nine lines). `Platforms/iPhone/System.order:175,176,178,807`: line 807 is `___keymgr_global`, between the data symbols `__ZL12sGlobalMutex` and `_pthread_atfork_lock`. `SystemInit.order:51`: `___keymgr_initializer` |
| S2 | the same repository, tag `Libsystem-71`, `System.order:134-3617`: the 22 entries of `keymgr.o`. An order file lists the functions of an object file whether or not they are exported |
| S3 | the same repository, `init.c`. Tag `Libsystem-1319.100.3`: line 73 (`extern void __keymgr_initializer(void); // from libkeymgr.dylib`), line 174 (`INIT_KEYMGR = 6`), lines 280-283 (called under `TARGET_OS_OSX`, after `__malloc_init` and before `_dyld_initializer`). Tag `Libsystem-1336`: line 174 (`/* INIT_KEYMGR = 6, */`) and no call. Our copy, `Libraries/libSystem/init.c:189`, has no call either |
| S4 | apple-oss-distributions/Csu, tag `Csu-88` (APSL-2.0), `crt.c:67` (`#if __DYNAMIC__ && OLD_LIBSYSTEM_SUPPORT`), `:158` (`extern void __keymgr_dwarf2_register_sections (void);`), `:198` (called in `_start` after `mach_init_routine` and `_cthread_init_routine`, before `main`) |
| S5 | LLVM, tag `llvmorg-3.0.0` (University of Illinois/NCSA licence), `llvm/lib/ExecutionEngine/JIT/JIT.cpp`. Lines 90-94: Darwin's libgcc finds its frame tables through a keymgr key. Lines 98-102: used only when `MAC_OS_X_VERSION_MAX_ALLOWED <= 1050`. Lines 141-143: `void _keymgr_set_and_unlock_processwide_ptr(int, void *)`, `void *_keymgr_get_and_lock_processwide_ptr(int)` and `KEYMGR_GCC3_DW2_OBJ_LIST` 302. Lines 165-166 and 194-195: get, change the object, set the same pointer back. Lines 297-306: "The key is created on demand", a NULL result is replaced and set |
| S6 | LLVM, tag `llvmorg-21.1.6` (Apache-2.0 WITH LLVM-exception), `libunwind/src/UnwindLevel1-gcc-ext.c:282-288`: "Mac OS X before 10.6 used keymgr to track known FDEs" |
| S7 | `Libraries/libSystem/alloc_once_private.h:50`: `OS_ALLOC_ONCE_KEY_LIBKEYMGR` is slot 9 |
| S8 | `Libraries/libSystem/optionallibs:1`: `keymgr` |
| S9 | `Libraries/libplatform/private/os/alloc_once_impl.h:48-76`: `_os_alloc_once_table[]` has one `{ once, ptr }` pair per slot; `os_alloc_once(slot, size, init)` returns the slot's block, zero-filled when first handed out, and `once` reads `~0l` from then on. `Libraries/libpthread/src/inline_internal.h:245-246` and `Libraries/Libc/stdlib/FreeBSD/atexit.c:102-103`: two members of libSystem keeping their globals in their slot |
| G1 | `GPL-observed` (ADR-117): what the author of this spec remembers of Apple's keymgr source. Nothing was read. No claim rests on G1; "GPL-observed recollections" below lists each one with the check that tests it |

## Behavior

The seven questions this spec has to settle, and the claims that answer them:

| Question | Claims |
|---|---|
| 1. Which names exist on macOS 26, per architecture | 1-3 |
| 2. What each process-wide call returns and does to the lock; how `_2` differs | 4-9, 13, 14 |
| 3. Locking a key twice, unlocking or setting a key the caller does not hold | 10-12 |
| 4. Per-thread data: default, separation, thread exit | 15-20 |
| 5. The two start-up functions called early, twice, late or never | 21-23, 25 |
| 6. What a child sees after `fork` | 24 |
| 7. Our own design | 25 and "Design" below |

A check line prints the content of the return register after each call as `…-ret=`.
For a function that returns nothing that content is left over from the call and means
nothing; a value outside ±4096 prints as `wide`.

### Names

1. `libkeymgr.dylib` is loaded in every process that links libSystem, at
   `/usr/lib/system/libkeymgr.dylib`. (S8, S3:73; pending-probe `library`:
   `already-loaded=1`)
2. On macOS 26 the library exports nine names on arm64 and the same nine on x86_64:
   `_keymgr_get_and_lock_processwide_ptr`, `_keymgr_get_and_lock_processwide_ptr_2`,
   `_keymgr_set_and_unlock_processwide_ptr`, `_keymgr_unlock_processwide_ptr`,
   `_keymgr_get_per_thread_data`, `_keymgr_set_per_thread_data`,
   `__keymgr_dwarf2_register_sections`, `__keymgr_initializer` and `__keymgr_global`.
   The other sixteen names of S1 and S2 are not exported. (S1 and S3 for the nine;
   pending-probe `dlsym-<name>` for all 25 names, in the arm64 section and in the
   x86_64 section: `found=1 image=/usr/lib/system/libkeymgr.dylib` for an export,
   `found=0` otherwise.) We export exactly the names a section shows as found in that
   image; [libkeymgr-exports.md](libkeymgr-exports.md) is the list, and names the
   ones not built yet.
3. `__keymgr_global` is data, not a function. (S1: its place among data symbols;
   pending-probe `dlsym-__keymgr_global`: `prot=` without `x`.) Its size and content
   are not in any source; see "Open points".

### Process-wide pointers

4. `void *_keymgr_get_and_lock_processwide_ptr(int key)` returns the pointer stored
   under `key` and returns with the key locked by the calling thread: a call for the
   same key from another thread waits until the key is released. (S5:142,165-166 for
   Mac OS X up to 10.5; pending-probe `pw-key-4660`: `locks=1 reread-same=1`,
   `pw-excludes`: `other-blocked=1 other-got-after-unlock=1`; `pw-contended`, where
   eight threads each add 2000 times to counters they reach only through four keys:
   `total-exact=1`)
5. A key that was never set holds NULL: the first call returns NULL and still takes
   the lock. No key holds a pointer when a process starts. (S5:297-304; pending-probe
   `pw-key-4660`: `fresh-null=1 locks=1`, `pw-scan`: `pw-preset=none`)
6. `void _keymgr_set_and_unlock_processwide_ptr(int key, void *value)` stores `value`
   under `key` and releases the caller's lock; a waiting thread then gets the lock and
   the new pointer. NULL can be stored. (S5:141,194-195,306; pending-probe
   `pw-key-4660`: `set-releases=1 other-saw-value=1 clears=1`)
7. `void _keymgr_unlock_processwide_ptr(int key)` releases the caller's lock and
   leaves the stored pointer as it was. (Name in S1; behaviour inferred from the name
   and claim 6; pending-probe `pw-excludes`: `other-got-after-unlock=1`,
   `pw-key-4660`: `kept-after-unlock=1`. Whether it returns a value: the `unlock-ret`
   fields of every `pw-` line.)
8. Every `int` is a key, and each key has its own pointer and its own lock. Keys 0,
   302, -1, `INT_MIN` and `INT_MAX` behave as 4660 does, keys 0 to 400 each keep their
   own pointer, and a thread that holds or waits for one key does not delay a call for
   another. (No source; pending-probe `pw-key-0`, `pw-key-302`, `pw-key-minus-1`,
   `pw-key-int-min`, `pw-key-int-max`: the fields of `pw-key-4660`; `pw-scan`:
   `pw-stored=0-400`; `pw-excludes`: `other-key-free=1`)
9. `_keymgr_get_and_lock_processwide_ptr_2` locks as claim 4 does, writes the stored
   pointer through its second argument and returns 0 as an `int`. (S1 gives only the
   name; the rest is G1 and is an expectation, not a basis for code. pending-probe
   `pw-2-value`: `ret=0 out-written=1 out-is-value=1 ret-is-value=0`; `pw-2-key-4660`
   and the five other `pw-2-key-` lines: `ret=0 out-written=1 out-null=1 locks=1
   unlock-releases=1`; `pw-2-relock`; `pw-2-null-out` for a NULL second argument.)
10. A thread that locks a key it already holds gets it again without waiting, and the
    key is free for other threads only after as many releases as there were locks. A
    set counts as one release. (No source; we expect the behaviour that blocks the
    fewest callers. pending-probe `pw-relock`: `first-same=1 second-same=1
    other-blocked=1 other-got-after-one-release=0 other-got-after-two-releases=1`;
    `pw-relock-set`: the same fields and `other-saw=second`)
11. An unlock by a thread that does not hold the key changes nothing: for a key never
    used, for a key that is free, and for a key another thread holds, which stays
    locked. (No source; pending-probe `pw-unlock-unheld`: `never-used-excludes=1
    released-excludes=1`; `pw-unlock-others`: `lock-broken=0`)
12. A set by a thread that does not hold the key stores the pointer and leaves the key
    free. When another thread holds the key, the set waits for it. (No source;
    pending-probe `pw-set-unlocked`: `never-used-stored=1 released-stored=1
    never-used-excludes=1 released-excludes=1`; `pw-set-others`: `holder-got=1
    outcome=timeout`, because the holder in that check releases only after the set
    returns)
13. The process-wide calls report no error. `_keymgr_get_and_lock_processwide_ptr`
    returns only the pointer (S5:142), and no key or sequence of calls in claims 4 to
    12 ends in a signal. (pending-probe: `outcome=exit:0` on every `pw-` line except
    `pw-set-others`.) What `_2` returns on failure is whatever value other than 0 the
    `pw-2-` lines show.
14. `_keymgr_set_lockmode_processwide_ptr`, `_keymgr_get_lockmode_processwide_ptr` and
    `_keymgr_get_lock_count_processwide_ptr` are not exported on macOS 26. (S2 has
    them, S1 does not; pending-probe their `dlsym-` lines: `found=0`. If one is found,
    `pw-lock-count` and `pw-lockmode-0` to `pw-lockmode-3` record what it does, taking
    a key, or a key and a small integer.)

### Per-thread data

15. `_keymgr_set_per_thread_data(int key, void *value)` stores a pointer under `key`
    for the calling thread, and `void *_keymgr_get_per_thread_data(int key)` returns
    the calling thread's pointer. NULL can be stored. (Names in S1; arguments by
    analogy with S5:141-142; pending-probe `td-key-4660`: `reread-same=1 clears=1`,
    and `set-ret` for whether the set returns a value)
16. A thread that has stored nothing under a key reads NULL. (pending-probe
    `td-key-4660`: `default-null=1`; `td-scan`: `td-preset=none`; `td-separate`:
    `other-default-null=1`)
17. Every `int` is a per-thread key. (No source; pending-probe `td-scan`:
    `td-stored=0-400`; `td-key-0`, `td-key-302`, `td-key-minus-1`, `td-key-int-min`,
    `td-key-int-max`: the fields of `td-key-4660`)
18. Threads do not see each other's pointers. (pending-probe `td-separate`:
    `other-reread-same=1 main-kept=1`; `pw-contended`, whose eight threads each set
    and read back their own pointer under the same four keys: `td-own=1`)
19. When a thread exits, keymgr does not free or call through the pointers it stored,
    and a thread started afterwards reads NULL. (No source; pending-probe
    `td-exit-<key>` for up to ten keys: `joined=1 next-thread-default-null=1
    outcome=exit:0`. The stored pointer is not heap memory, so freeing it would end
    the check with a signal.)
20. Per-thread and process-wide calls share nothing: one number used both ways holds
    two unrelated pointers, and a per-thread call neither takes nor waits for the
    key's lock. (No source, and G1 remembers the opposite; pending-probe
    `cross-pw-first`: `td-sees=null td-reread=td pw-reread=pw`; `cross-td-first`:
    `pw-sees=null locks=1 td-reread=td other-saw=pw`; `td-while-pw-held`:
    `holder-got=1 td-get=null td-reread=td`)

### Start-up functions

21. `void __keymgr_dwarf2_register_sections(void)` (S4:158) is called once before
    `main` by the start-up code of executables built with `OLD_LIBSYSTEM_SUPPORT`
    (S4:67,198). On macOS 26 it has no observable effect: the unwinder stopped using
    keymgr with Mac OS X 10.6 (S6), so there is nothing to register. Called first,
    twice, or after keys are in use, it leaves every key as claims 4 to 20 describe,
    and so does loading another image after it. (pending-probe `dwarf2-first`:
    `extra-image=1` and the same `pw-preset`, `pw-stored`, `td-preset` and `td-stored`
    lists as `pw-scan` and `td-scan`; `dwarf2-late`: `td-kept=1 still-locked=1
    other-saw-value=1`)
22. `void __keymgr_initializer(void)` (S3:73) was called by libSystem's own
    initializer up to `Libsystem-1319.100.3` and is not called from `Libsystem-1336`
    on (S3). On macOS 26 the library therefore works without it, and calling it has no
    observable effect. (pending-probe: every `pw-` and `td-` line runs without it;
    `initializer-first` and `initializer-late`, read as in claim 21)
23. `_init_keymgr` is not exported. (S2 only; pending-probe `dlsym-_init_keymgr`:
    `found=0`. If it is found, `init-keymgr-first` and `init-keymgr-late` record what
    it does.)

### Fork

24. After `fork` the child has the keys as they were in the parent. A key the forking
    thread held is still held by the child's only thread, which can release it and
    lock it again; its per-thread pointers are kept. A key another thread held stays
    locked in the child, where no thread can release it: a call for that key never
    returns, and calls for other keys work. (No source; pending-probe
    `fork-held-by-self`: `child-td-kept=1 child-get-after-unlock=returned
    child=returned parent-still-holds=1`; `fork-held-by-other`:
    `child-other-key-kept=1 child-get=blocked`)

### First use

25. keymgr keeps its process state in the `os_alloc_once` slot reserved for it, slot 9,
    and fills the slot on the first call of either kind: in a process that has not
    called keymgr the slot is untouched, and after the first call it is set up and
    points at a block. (S7 for the slot, S9 for what a slot is, S3 for no initializer
    being called; pending-probe `dlsym-_os_alloc_once_table`: `found=1`;
    `once-slot-pw-first`: `start-once=0 start-ptr-null=1 after-pw-once=done
    after-pw-ptr-null=0`; `once-slot-td-first`: `start-once=0 start-ptr-null=1
    after-td-once=done after-td-ptr-null=0`. `start-once=done` would mean that the slot
    is filled while the process starts; `after-pw-once=0` that macOS 26 does not use
    the slot, and then neither do we.)

## State and formats

A process-wide key is free, or held by one thread a counted number of times. The table
is claims 4 to 7 and 10 to 12:

| Call | Key free or never used | Held n times by the caller | Held by another thread |
|---|---|---|---|
| get and lock | returns the pointer; held once | returns the pointer; held n+1 times | waits, then as "free" |
| set and unlock | stores; stays free | stores; held n-1 times | waits, then as "free" |
| unlock | nothing | held n-1 times | nothing |

A per-thread pointer has no lock: only its own thread reaches it.

No source gives the layout of `__keymgr_global`, and no key number other than 302 (S5)
is used here: to keymgr a key is an opaque `int`.

## Design

Point 3 is macOS's own way, taken from S7, S9 and claim 25. The other points are
GRAPHYX's choices, because only Apple's source could show how it does them; what they
have to produce is fixed by claims 1 to 24, line for line (point 9). Nothing here comes
from Apple's keymgr source.

1. **Where keys are kept.** A process-wide key is a record: the key, its pointer, the
   thread that holds it and how many times. Records hang off a fixed array of 64 list
   heads in the library's globals (point 3), picked by the key modulo 64. A record is
   added the first time a key is locked or set, is published with one atomic
   compare-and-swap on its list head, and is never moved or freed. Looking a key up is
   a walk along one list without taking any lock. Known callers use a handful of keys
   (S5 uses one), so the lists stay short; 64 heads keep a program with hundreds of
   keys from walking them all.
2. **The lock.** Each record has its own pthread mutex and condition variable. The
   mutex is held only while the holder and count are read or changed, never between
   two keymgr calls; a thread that has to wait for a key sleeps on that key's
   condition variable. A thread waiting for one key therefore holds nothing that a
   call for another key needs. We track the holder ourselves instead of using a
   recursive pthread mutex because unlocking a mutex the caller does not own, and
   using a locked one in a `fork` child, are left to the pthread implementation;
   with our own holder and count every row of the table above has one answer, the
   same on Darwin and on the Linux test host.
3. **Globals and first use.** The library has no static data. Its globals, the 64 list
   heads and the pthread key of point 4, are the block of `os_alloc_once` slot 9
   (`OS_ALLOC_ONCE_KEY_LIBKEYMGR`, S7), which every call asks `os_alloc_once` for, the
   way libpthread and Libc keep theirs (S9). There is no initializer and no constructor
   (S3): the first call from any thread, before `main` or after, has the block
   allocated zero-filled and the pthread key created, once, under the slot's own
   `_os_once`. Zero-filled list heads are already the valid empty state. Two threads
   that add the same key at once both build a record; the one that loses the
   compare-and-swap of point 1 discards its own and uses the winner's.
4. **Per-thread data.** One pthread key, created in the one-time set-up of point 3,
   holds each thread's table of (key, pointer) pairs. The table grows by one pair the
   first time its thread sets a key. When the thread exits, the pthread key's
   destructor frees the table and nothing else (claim 19).
5. **Out of memory.** A record or table that cannot be allocated ends the process with
   `abort`. Returning without the lock would break the exclusion callers rely on, and
   claim 13 knows of no error result to return instead.
6. **Fork.** No `pthread_atfork` handler. The holder is a `pthread_t`, which is the
   same value in the child for the thread that called `fork`, so that thread keeps the
   keys it held; a key another thread held stays locked (claim 24).
7. **No installed header.** Callers declare the functions themselves: libSystem
   (S3:73), the start-up code (S4:158) and LLVM (S5:141-142) all do, and nothing in
   our tree calls keymgr. The library's one header, `globals.h`, is private: it
   declares the one function of the Darwin layer.
8. **Source layout.** `keymgr.c` is the whole library except point 3's one call. It
   uses only pthreads, C11 atomics and the C library, and asks for its globals through
   `keymgr_globals(size, init)`. `globals_darwin.c` is the Darwin layer: that one
   function, which returns the block of slot 9. `os_alloc_once` does not exist on the
   Linux test host, so the host test builds `keymgr.c` unchanged with its own
   `keymgr_globals`, a block allocated once under a mutex.
9. **Parity.** The probe's checks are in
   [`checks.h`](../../Tests/probes/keymgr/api/checks.h), apart from the look-ups by
   name and the reads of slot 9, which only macOS can answer. The host test compiles
   that file against our code, so our library answers the questions macOS 26 was
   asked, and it compares each line with the expected one. Until the results file is
   in the tree the expected lines are the ones claims 4 to 24 predict; afterwards they
   are the results file's own. A check on which our line differs from macOS 26's is a
   defect in the library.

## GPL-observed recollections

Listed so that none of them slips into the code unverified (ADR-117). Each stays out of
the code until its check lines are in a results file.

| G1 remembers | Tested by | Used so far |
|---|---|---|
| `_keymgr_get_and_lock_processwide_ptr_2` takes the key and the address to write the stored pointer to, and returns 0 or an error number | `pw-2-value`, `pw-2-key-*`, `pw-2-relock`, `pw-2-null-out` | No. Claim 9 states it as an expectation; the function is not built before those lines exist |
| A process-wide key had a lock mode that decided whether its holder may lock it again; the `lockmode` and `lock_count` names of S2 set and read it | `pw-relock`, `pw-lock-count`, `pw-lockmode-*`, their `dlsym-` lines | No. Claim 10 is our own choice |
| A key was either process-wide or per-thread from its first use, and the other kind of call on it failed | `cross-pw-first`, `cross-td-first`, `td-while-pw-held` | No. Claim 20 expects the opposite |
| Later versions of `__keymgr_dwarf2_register_sections` did nothing | `dwarf2-first`, `dwarf2-late` | No. Claim 21 argues from S6 |
| `__keymgr_global` was a small table of words describing the library's version | Nothing: the probe does not read it | No. Open point |
| The names and numbers of well-known keys other than 302 | Not needed | No. A key is an opaque `int` (claim 8) |

## Tests

The library and its two tests were added after this spec and its probe (ADR-136):

- `Tests/host/libkeymgr_behaviour` builds `Libraries/libkeymgr/keymgr.c` with the host
  compiler and runs the probe's checks against it (design point 9), each in its own
  process with its own threads, once plainly and once under ThreadSanitizer. Its
  `expected.txt` gives, for each check line, the claims the line tests and the line
  itself.
- `Tests/userland/libkeymgr` checks claim 2 and design point 3 on both targets: the
  built dylib's identity, the libraries it links, `forge check-links`, its imports of
  `_os_alloc_once` and `_os_alloc_once_table`, and an exact match of its exports
  against [libkeymgr-exports.md](libkeymgr-exports.md).
- The probe becomes a GRAPHYX test that compares each line with the results file once
  GRAPHYX can run a dylib; today nothing can, because there is no dyld.

## Open points

- The probe has not run. Every claim marked `pending-probe` waits for the results
  file, and `libkeymgr.dylib` stays `experimental` until they are settled. The five
  functions that are built follow claims 4 to 8, 10 to 13, 15 to 20 and 24 as
  expectations; the four names that are not built wait for claims 3, 9, 21 and 22.
- x86_64. On Apple silicon `run.sh` runs the x86_64 probe under Rosetta, and a Rosetta
  line does not settle an x86_64 claim (REQUESTS.md). The x86_64 halves of claims 1 to
  24 need a run with `translated=0` on an Intel Mac with macOS 26.
- `__keymgr_global`. The probe records only that the symbol exists, the image it is in
  and the protection of its page; it does not read or call it. If it exists, its size
  and content need a further probe that reads it, with the owner's agreement, before
  we can export more than the name.
- Names we did not think to ask for. `dlsym` answers for the 25 names of S1, S2 and
  S3; an export under any other name stays unseen. The brief for this work rules out
  listing the library's exports. The names-only check against a Mac's SDK that ADR-13
  allows since 2026-12-22 could close this point, if the owner runs it.
- Out of memory. What macOS does when keymgr cannot allocate is not observable from a
  probe; design point 5 is our choice.
- The return registers. Whether `_keymgr_unlock_processwide_ptr` and
  `_keymgr_set_per_thread_data` return a value is read from the `…-ret=` fields: a
  result shows as the same small number on every line, leftover content as varying or
  `wide` values. The host test calls our functions that return nothing through
  wrappers that return 0, so its lines read `…-ret=0`. If macOS 26 shows leftover
  content in such a field, that field is the one thing the comparison of design point 9
  leaves out, and this spec will name each one.
- Slot 9 off Darwin. `once-slot-pw-first` and `once-slot-td-first` read
  `_os_alloc_once_table`, which exists only where our dylib runs. Until GRAPHYX can run
  a dylib, claim 25 is checked for our library only by its imports of `_os_alloc_once`
  and `_os_alloc_once_table` (`Tests/userland/libkeymgr`); `globals_darwin.c` is
  linked but run by no test.
