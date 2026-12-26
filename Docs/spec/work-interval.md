<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# Work interval instances

The `work_interval_instance_*()` functions of `libsystem_kernel`. Apple's published
libdispatch calls them for `os_workgroup_interval_*`; its published libsyscall has the interval
itself (`wrappers/work_interval.c`) and not these. The implementation is
`Manifests/libsyscall/work_interval_instance.c`.

## Sources

| Id | Source |
|---|---|
| S1 | Apple's published libdispatch, `src/workgroup.c`: the calls, their order, and what it does with their results |
| S2 | Apple's published xnu, `bsd/sys/work_interval.h`: `work_interval_instance_t`, `work_interval_data_t` and `work_interval_notify()` |
| S3 | Apple's published xnu, `osfmk/kern/work_interval.c` and `bsd/sys/resource_private.h`: what the kernel accepts, and `thread_selfcounts()` |

## Interface

An instance is one cycle of an interval: its start, deadline, finish and complexity, in
`mach_absolute_time()` units.

- `alloc(interval)` returns a cleared instance, or NULL with `errno` set. The interval stays the
  caller's. `clear` resets all but the interval; `free` takes NULL.
- `start` and `update` return 0, or -1 with `EINVAL` when there is no start or the deadline is
  before it.
- `finish` returns -1 with `EINVAL` when the finish is before the start; otherwise it reports the
  cycle by `work_interval_notify()` and returns what that does.
- `get_telemetry_data(instance, data, size)` fills in the calling thread's cycles, instructions,
  user and system time. `size` must be the structure's, else `EINVAL`.

## What the kernel does not have

The published kernel has one operation for a cycle, reported once it is over. It takes no
complexity and counts no wakeups for an interval, so the complexity stays in the instance and
the two wakeup counts are 0.

## Open points

The telemetry is the calling thread's, not that of every thread in the interval, which the
published kernel does not add up.
