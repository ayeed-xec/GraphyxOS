<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# System calls: the raw trap convention

How a program enters a BSD system call without `libsystem_kernel`, and how the kernel
reports success and failure. The freestanding T0 program makes every call this way
(SYSTEM-DESIGN 5.2), and `libsystem_kernel`'s stubs rely on the same convention (S13).
The kernel side is XNU's BSD layer (S05); the stubs are `Kernel/xnu/libsyscall` (S13).

Claims marked `pending-probe` come from the sources below and wait for the probe run
named next to them ([REQUESTS.md](../../../Tests/probes/REQUESTS.md), request R1). O1
settles the arm64 claims. The x86_64 claims stay `pending-probe` until a run with
`translated=0` on an Intel Mac; O2, the same probe under Rosetta, is cited where it
shows something but settles none of them.

## Sources

XNU paths are in `Kernel/xnu`, Apple's open-source XNU at tag `xnu-12377.121.6`
(APSL-2.0, `VENDORS`).

| Id | Source |
|---|---|
| S1 | `osfmk/mach/i386/syscall_sw.h:135-137,149,158-160` (call classes, number mask) |
| S2 | `bsd/dev/i386/systemcalls.c:309-310,412-439` (x86_64 dispatch and return) |
| S3 | `bsd/dev/arm/systemcalls.c:103,112,468-483,503-531` (arm64 dispatch and return) |
| S4 | `libsyscall/custom/SYS.h:130-132` (x86_64 stub: fourth argument in `r10`) |
| S5 | `bsd/kern/subr_xxx.c:181-186`, `bsd/sys/signalvar.h:179-185` (`nosys`) |
| S6 | `bsd/kern/syscalls.master` (numbers: `write` 4, line 49; `pipe` 42, line 96; `pread` 153, line 237) |
| O1 | probe [`Tests/probes/syscall/trap`](../../../Tests/probes/syscall/trap/main.c), macOS 26.3 (25D125), Mac15,6, arm64, output [`Tests/probes/results/20261130T085423Z-Mac15,6-25D125-disk.txt`](../../../Tests/probes/results/20261130T085423Z-Mac15,6-25D125-disk.txt), section `syscall/trap arch=arm64 translated=0` |
| O2 | probe [`Tests/probes/syscall/trap`](../../../Tests/probes/syscall/trap/main.c), macOS 26.3 (25D125), Mac15,6, x86_64 under Rosetta, output [`Tests/probes/results/20261130T085423Z-Mac15,6-25D125-disk.txt`](../../../Tests/probes/results/20261130T085423Z-Mac15,6-25D125-disk.txt), section `syscall/trap arch=x86_64 translated=1` |

## Behavior

1. On x86_64 a BSD call is the `syscall` instruction with `rax` holding
   `0x2000000 | n`: the call class sits in bits 24-31 and class 2 is BSD. (S1, S2;
   pending-probe `syscall/trap:write-ok`; under Rosetta O2 shows `write-ok carry=0
   value=2 second=0`)
2. On x86_64 the arguments are in `rdi`, `rsi`, `rdx`, `r10`, `r8`, `r9`; the stub
   moves the fourth argument from `rcx` to `r10` because `syscall` overwrites `rcx`.
   (S4; pending-probe `syscall/trap:pread-4-args`, `pread-4-args-bytes` for the first
   four; under Rosetta O2 shows `pread-4-args carry=0 value=2 second=0` and
   `pread-4-args-bytes match=1`)
3. On arm64 a BSD call is `svc #0x80` with `n` in `x16` and the arguments in `x0`
   upward. (S3; O1: `write-ok carry=0 value=2 second=0`, `pread-4-args carry=0 value=2
   second=0`, `pread-4-args-bytes match=1`)
4. On success the carry flag is clear and the result is in `rax` (`x0`); a second
   result, where a call has one, is in `rdx` (`x1`): `pipe` returns its read end in
   the first and its write end in the second. (S2, S3, S6; arm64: O1, `write-ok
   carry=0 value=2 second=0`, `write-ok-bytes match=1`, `pipe-two-results carry=0
   value=5 second=6`, `pipe-two-results-connected wrote=1 read=1 match=1`; x86_64:
   pending-probe
   [`syscall/trap:write-ok`](../../../Tests/probes/syscall/trap/main.c),
   `write-ok-bytes`, `pipe-two-results`, `pipe-two-results-connected`, where O2 shows
   the same four lines under Rosetta)
5. On failure the carry flag is set and `rax` (`x0`) holds the errno value as a
   positive number, not negated; on arm64 `x1` is set to 0, where it held the second
   argument before the call. For `write` on fd -1 the value is `EBADF` (9); for a
   buffer at an unmapped address it is `EFAULT` (14). (S2, S3, S6; arm64: O1,
   `write-ebadf carry=1 value=9 second=0`, `write-efault carry=1 value=14 second=0`;
   x86_64: pending-probe `syscall/trap:write-ebadf`, `syscall/trap:write-efault`,
   where O2 shows the same two lines under Rosetta)
6. A number past the end of the call table runs `nosys`, which posts `SIGSYS` to the
   calling thread and fails with `ENOSYS` (78). Release kernels always post the signal;
   only DEVELOPMENT and DEBUG kernels can turn it off with the `-no_sigsys` boot-arg.
   (S5; arm64: O1, `absent carry=1 value=78 second=0` and `absent-sigsys count=1`, on
   the release kernel `RELEASE_ARM64_T6030` that O1's `uname` names; x86_64:
   pending-probe `syscall/trap:absent`, `syscall/trap:absent-sigsys`)

   Under Rosetta the failure differs from S2 and S5: O2 shows `absent carry=1
   value=33558432 second=0`, that is `rax` still holding `0x2000fa0`, the number the
   probe passed (`0x2000000 | 4000`), not `ENOSYS`; `absent-sigsys count=1` shows the
   signal was posted. That is Rosetta's handling of an unknown number; what the
   x86_64 kernel returns needs a run with `translated=0`, so the claim stands from S2
   and S5 and stays `pending-probe` for x86_64.
7. A process may make these traps from its own code, not only from
   `libsystem_kernel`. (arm64: O1, `write-ok carry=0 value=2 second=0`; x86_64:
   pending-probe `syscall/trap:write-ok`)

## State and formats

None beyond the registers above.

## Tests

`Tests/probes/syscall/trap` runs on GRAPHYX as a test once the early-tier harness can
run a dynamic program (S13 stage a). It asserts the lines the macOS run shows. On arm64
those are O1's: `write-ok carry=0 value=2 second=0`, `write-ok-bytes match=1`,
`pipe-two-results carry=0` with `pipe-two-results-connected … match=1`, `write-ebadf carry=1
value=9 second=0`, `write-efault carry=1 value=14 second=0`, `pread-4-args carry=0
value=2 second=0` with `match=1`, and `absent carry=1 value=78 second=0` with
`absent-sigsys count=1`. The descriptor numbers (O1 printed `value=5 second=6`) are the
lowest free ones in that run, not part of the convention, so the test does not assert them. On x86_64 the test waits for a run
with `translated=0`: O2's `absent` line is Rosetta's and is not the expectation. T0
exercises claims 1, 3 and 5 and the first half of claim 4 on every boot.

## Open points

- x86_64 claims need a run with `translated=0` (an Intel Mac); a run under Rosetta
  shows what Rosetta emulates, which is recorded (O2) but does not settle them. O2
  agrees with claims 1, 2, 4 and 5 and differs on the `absent` result (claim 6).
- Mach traps (negative numbers on arm64, class 1 on x86_64) are not covered; T0 makes
  none.
- Two arm64 details in S3 are not probed because neither T0 nor `libsystem_kernel`'s
  ordinary stubs use them: when `x16` is 0 the kernel takes the number from `x0` (the
  indirect `syscall(2)` form), and it truncates the number to 16 bits. How the x86_64
  kernel treats bits outside the class and number fields (S1, S2) is likewise not
  probed.
- Arguments past the fourth (`r8`, `r9`; `x4` upward) are not probed; T0 makes no
  call with more than three.
- What `rdx` holds after a failed call on x86_64 is not claimed: S2 leaves it as it
  was, and no caller reads it.
