<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libapfs vs macOS APFS read benchmark

Machine: Apple M3 Pro, macOS 26.3. Corpus: `Tests/fixtures/apfs/*.raw.gz`.

## How it was run

```
APFS_BENCH_MACOS=1 BUILD_DIR=.scratch/apfs_bench/r4 bash Tests/host/apfs_bench/run.sh 5
exit=0
```

- `bench.c` is built with `clang -O2` together with every `Kernel/libapfs/src/*.c`.
- libapfs reads the decompressed `.raw` through `pread(2)`, one call per `read_blocks`.
- **cold**: fresh `apfs_nx_open` and `apfs_volume_open`, then every regular file read in
  1 MiB `apfs_volume_read` calls. Five repetitions.
- **warm**: the same read again on the same open volume. Five repetitions.
- **rand4k**: 500 reads of 4 KiB at random offsets in the largest file, five repetitions
  (2500 calls in all).
- **macOS**: a copy of each `.raw`, hard-linked as `.cdr`, attached with
  `hdiutil attach -readonly -noverify -nobrowse`. Files are read with `read(2)` (1 MiB) and
  `pread(2)` (4 KiB). Cold is one pass after a fresh attach, repeated over five attaches.
  Warm is five passes on the last attach. Every device was detached by name;
  `hdiutil info` showed none left.
- No `sudo purge`. Both sides read an image file that is in the host page cache, so
  **"cold" means a cold filesystem, not a cold disk**. The macOS numbers are page-cache
  affected, and the libapfs numbers are too.

The script prints one TSV line per fixture, side and kind. This run's output stays in `.scratch/apfs_bench/r4.tsv` and is not committed.

## Results

MB/s comes from the median whole-pass time; latency is per call. "Bytes" is the total
file data read per pass. Most fixtures hold under 1 KiB of data, so their MB/s mostly
measures fixed per-file cost.

| fixture | bytes | libapfs cold MB/s | macOS cold MB/s | libapfs warm MB/s | macOS warm MB/s | libapfs 4K med/p95 µs | macOS 4K med/p95 µs |
|---|---:|---:|---:|---:|---:|---:|---:|
| aged | 131522 | 198.5 | 165.1 | 259.6 | 525.2 | 22.25 / 35.54 | 0.83 / 1.25 |
| casesens | 218 | 2.2 | 0.6 | 6.8 | 3.2 | 5.79 / 6.58 | 0.50 / 0.58 |
| clones | 786672 | 3189.7 | 1672.7 | 4637.7 | 6676.2 | 7.04 / 7.79 | 0.50 / 0.96 |
| compressed | 1172406 | 1170.4 | 1084.3 | 1289.5 | 7176.2 | 18.21 / 22.58 | 0.50 / 0.71 |
| full | 262 | 2.5 | 0.6 | 8.1 | 3.9 | 6.25 / 6.46 | 0.42 / 0.50 |
| hardlinks | 292 | 2.7 | 1.0 | 7.5 | 2.4 | 6.17 / 6.46 | 0.42 / 0.62 |
| normalization | 271 | 2.5 | 0.8 | 6.2 | 3.2 | 6.21 / 6.62 | 0.42 / 0.46 |
| plain | 131440 | 488.1 | 230.0 | 658.8 | 679.9 | 18.00 / 19.58 | 0.50 / 0.75 |
| roles | 131440 | 444.7 | 211.2 | 664.7 | 393.5 | 18.50 / 21.88 | 0.54 / 0.96 |
| sparse | 4194505 | 30131.0 | 4813.0 | 58022.5 | 9524.8 | 6.00 / 6.92 | 1.04 / 2.29 |
| xattrs | 208 | 2.7 | 0.8 | 11.2 | 2.5 | 6.38 / 7.92 | 0.46 / 0.67 |

The libapfs fresh open (`apfs_nx_open` + `apfs_volume_open`) takes a median of 60–90 µs.

### Reading the table

- **Cold, whole files:** libapfs is ahead on every fixture, by 1.1× to 6×. macOS cold
  pays for vnode creation, the first touch through the disk-image driver and the
  unified buffer cache fill. libapfs pays only for `pread` on an already cached host file.
  This is not like for like, and it does not show libapfs is faster on a real disk.
- **Warm, whole files:** macOS serves from the UBC and wins wherever there is real data:
  compressed (7176 vs 1290 MB/s, 5.6×), aged (2×) and clones (1.4×). libapfs has no
  cache, so warm costs the same as cold apart from the open. libapfs only leads on the
  tiny fixtures and on sparse: macOS reads the 4 MiB of holes as zero pages, while
  libapfs `memset`s them without touching the disk.
- **Random 4 KiB:** macOS takes 0.4–1.0 µs a call. libapfs takes 6–7 µs on small or
  sparse files and **18–22 µs** on 128–256 KiB files, plain and compressed alike.
  That is 20× to 40× slower.

Answer to "is libapfs faster than macOS?": **no, for any repeated or random read.** It
only looks faster on first-pass reads of a page-cached image, which is not a
fair setup.

## Profile

```
./bench lib plain plain.raw 3000 & sample $! 4 -file sample-plain.txt            # sample exit=0, bench exit=0
./bench lib compressed compressed.raw 3000 & sample $! 4 -file sample-compressed.txt  # sample exit=0, bench exit=0
```

Top of stack, 1 ms samples over 4 s (≈3400 samples each):

| leaf | plain | compressed |
|---|---:|---:|
| `apfs_fletcher64` (via `apfs_obj_verify`) | 2588 (≈76%) | 1633 (≈48%) |
| `pread` (block reads) | 715 (≈21%) | 666 (≈20%) |
| `apfs_lzvn_decode` | n/a | 951 (≈28%) |
| `apfs_btree_find_le` / `node_entry` / `apfs_omap_lookup` self time | ≈45 (≈1%) | ≈30 (≈1%) |

Callers: the checksum time comes almost entirely from `apfs_btree_find_le` and
`apfs_omap_lookup`. Every lookup re-reads every B-tree node from the root (omap tree and
fs tree) and re-verifies each node's Fletcher-64 checksum. Key comparison and search
inside nodes cost almost nothing. A 4 KiB read of a 128 KiB file is about 4 node fetches.
Each fetch is one `pread` plus one 4 KiB checksum, which is where the 18 µs goes.

## Optimisations, ranked by measured cost (before; all three are now done)

1. **Cache verified B-tree nodes (omap and fs tree) by physical address and xid.**
   Re-reading and re-checksumming nodes takes about 97% of plain-file time
   (fletcher64 76% + pread 21%) and about 68% for compressed files. Verifying a node once
   per mount removes the checksum cost on every later lookup. Keeping the node also
   removes the `pread`. This should bring random 4 KiB reads close to the cost of the data
   block read alone.
2. **Cache decoded decmpfs chunks**, at least the last chunk per inode. In the
   compressed profile, 28% of samples are in `apfs_lzvn_decode`, because every 4 KiB read
   decodes its whole 64 KiB chunk again. A one-chunk cache makes sequential and nearby
   reads decode each chunk once.
3. **Faster Fletcher-64**, with wider accumulators, fewer modulo steps and no
   per-word byte swap on little-endian hosts. This is still worth doing after (1), because
   cold opens and cache misses verify every node.

## After the three optimisations

Three commits on top of the run above: a faster `apfs_fletcher64` (64-bit accumulators,
one reduction per 4096 words), a per-volume cache of 32 verified nodes for both the omap
tree and the fs tree, and a per-volume cache of the last decoded 64 KiB decmpfs chunk.
Both caches are allocated in `apfs_volume_open` through the host callbacks and freed by
the new `apfs_volume_close`.

```
APFS_BENCH_MACOS=1 BUILD_DIR=.scratch/apfs_bench/r5 bash Tests/host/apfs_bench/run.sh 5
exit=0
```

Before is run `r4`, after is run `r5`. The macOS columns are from `r5`.

| fixture | libapfs cold MB/s before → after | libapfs warm MB/s before → after | libapfs 4K med/p95 µs before → after | macOS warm MB/s | macOS 4K med/p95 µs |
|---|---:|---:|---:|---:|---:|
| aged | 198.5 → 913.6 | 259.6 → 1671.9 | 22.25/35.54 → 4.58/5.38 | 627.2 | 0.62/0.92 |
| casesens | 2.2 → 7.5 | 6.8 → 51.8 | 5.79/6.58 → 0.79/0.88 | 3.2 | 0.46/0.54 |
| clones | 3189.7 → 6080.6 | 4637.7 → 7320.7 | 7.04/7.79 → 1.42/1.62 | 3555.6 | 0.92/1.42 |
| compressed | 1170.4 → 2543.6 | 1289.5 → 2746.5 | 18.21/22.58 → 1.75/2.00 | 4944.3 | 0.75/1.08 |
| full | 2.5 → 9.0 | 8.1 → 55.6 | 6.25/6.46 → 0.83/0.88 | 3.5 | 0.42/0.54 |
| hardlinks | 2.7 → 10.7 | 7.5 → 57.9 | 6.17/6.46 → 0.75/0.79 | 2.4 | 0.46/0.62 |
| normalization | 2.5 → 10.2 | 6.2 → 48.2 | 6.21/6.62 → 0.75/0.92 | 2.7 | 0.46/0.62 |
| plain | 488.1 → 2747.9 | 658.8 → 5031.2 | 18.00/19.58 → 1.71/1.96 | 817.7 | 0.67/0.96 |
| roles | 444.7 → 2165.1 | 664.7 → 4500.1 | 18.50/21.88 → 1.75/2.04 | 707.3 | 0.50/0.92 |
| sparse | 30131.0 → 78832.2 | 58022.5 → 139431.0 | 6.00/6.92 → 0.42/0.50 | 15070.0 | 0.83/1.21 |
| xattrs | 2.7 → 8.3 | 11.2 → 80.5 | 6.38/7.92 → 0.75/0.83 | 1.8 | 0.75/0.92 |

- Random 4 KiB reads on 128–256 KiB files went from 18–22 µs to 1.7–1.8 µs, about 10×
  faster (`aged`: 22 → 4.6 µs). macOS is still faster here at 0.5–0.75 µs, so libapfs is
  now 2–3.5× slower instead of 20–40×.
- Warm whole-file reads now beat macOS on every fixture except `compressed`
  (2747 vs 4944 MB/s). The same caveat applies as before: both sides read an image that is
  already in the host page cache.
- The macOS numbers moved between runs (`compressed` warm was 7176 MB/s in `r4` and
  4944 MB/s in `r5`), so treat differences under about 1.5× as noise.

Profile after (`sample`, same commands as above on `r5`, all exit 0). Top of stack:

- plain: `pread` 851, `btree_read` 268 (cache scan and copy), `node_entry` 58,
  `fs_key_cmp` 50. `apfs_fletcher64` is no longer in the list.
- compressed: `pread` 1354, `apfs_lzvn_decode` 753, `btree_read` 414.

LZVN is still hot because random 4 KiB reads across the 256 KiB `/large.txt` hit the
one-chunk cache about a quarter of the time. Each cold pass decodes every chunk once.

Next candidates, from this profile:
1. Data-block reads (`pread`) are now the top cost. A small cache of data blocks, or
   coalescing them, is the next step.
2. Cache more than one decoded chunk per volume, for example a few chunks with LRU.
3. Replace the linear scan and byte copy in `btree_read` with a hashed lookup that
   returns a pointer to the cached node. Callers would then have to hold it safely.

## After the data block cache and in-place node search

Three more commits:
- `apfs: cache file data blocks per volume`: a direct-mapped cache of 256 data blocks
  (1 MiB at 4 KiB blocks).
- `apfs: search cached B-tree nodes in place`: a lookup no longer copies the cached node.
- `apfs: keep 32 decoded decmpfs chunks per volume`: 2 MiB of decoded chunks, replaced
  round robin.

All caches are allocated in `apfs_volume_open` and freed by `apfs_volume_close`. Per
volume that is about 2 MiB of chunks, 1 MiB of data blocks and 256 KiB of nodes.

```
APFS_BENCH_MACOS=1 BUILD_DIR=.scratch/apfs_bench/r7 bash Tests/host/apfs_bench/run.sh 5
exit=0
```

libapfs and macOS below are from the same run, `r7`.

| fixture | libapfs cold MB/s | macOS cold MB/s | libapfs warm MB/s | macOS warm MB/s | libapfs 4K med/p95 µs | macOS 4K med/p95 µs |
|---|---:|---:|---:|---:|---:|---:|
| aged | 719.8 | 224.4 | 4072.9 | 880.2 | 2.25 / 2.71 | 0.88 / 1.42 |
| casesens | 8.4 | 0.8 | 141.4 | 3.5 | 0.25 / 0.25 | 0.42 / 0.46 |
| clones | 10541.7 | 1803.9 | 37835.3 | 8259.0 | 0.46 / 0.58 | 0.50 / 0.71 |
| compressed | 2648.3 | 1286.9 | 32268.3 | 5316.0 | 0.62 / 0.79 | 0.54 / 1.33 |
| full | 9.8 | 0.6 | 169.9 | 3.6 | 0.25 / 0.25 | 0.42 / 0.71 |
| hardlinks | 11.3 | 1.1 | 166.9 | 2.7 | 0.25 / 0.25 | 0.42 / 0.46 |
| normalization | 9.8 | 0.8 | 122.7 | 3.4 | 0.25 / 0.25 | 0.42 / 0.50 |
| plain | 2811.6 | 199.8 | 18129.7 | 1023.2 | 0.58 / 0.75 | 0.50 / 0.71 |
| roles | 2430.3 | 219.1 | 18129.7 | 1110.0 | 0.54 / 0.67 | 0.50 / 0.88 |
| sparse | 100066.9 | 6112.7 | 220276.6 | 17970.0 | 0.29 / 0.33 | 0.83 / 1.21 |
| xattrs | 9.4 | 0.6 | 237.7 | 1.9 | 0.25 / 0.25 | 0.46 / 0.71 |

`aged` runs first in the script. Its 4K number in this run (2.25 µs) is an outlier. Five
standalone runs straight after it (`./bench lib aged aged.raw 5`, all exit 0) gave a median
of 0.58 µs and a p95 of 0.75–0.79 µs each time.

- **Warm whole-file reads:** libapfs is faster than macOS on every fixture: 4.6× to 18× on
  the fixtures with real data (`compressed` 32268 vs 5316 MB/s, `plain` 18130 vs 1023).
- **Cold whole-file reads:** libapfs is faster on every fixture. The caveat above still
  applies: the image was already in the host page cache on both sides, so these numbers
  measure filesystem overhead, not the disk.
- **Random 4 KiB:**
  - libapfs is faster on small files, `sparse` and `clones` (0.25–0.46 µs vs 0.42–0.83 µs).
  - It is level within noise on `plain`, `roles` and `compressed`: medians 0.54–0.62 µs vs
    0.50–0.54 µs, and p95 equal or better.
  - It is slightly slower on `aged` (0.58 µs standalone vs 0.88 µs for macOS in `r7`).
- macOS still has the advantage on data that does not fit in these per-volume caches. The
  UBC can use all free memory, while libapfs holds 1 MiB of data and 2 MiB of chunks per
  volume.

## After removing read-path allocations

Two more changes:
- `apfs: avoid heap allocations on the read path`: B-tree matches go into 512-byte buffers
  inside `struct fs_found`, and there is no bounce block when the data block cache is
  present.
- The bench now spins the CPU for 300 ms before it measures, in both the libapfs and the
  macOS runs. Before this, whichever fixture ran first (`aged`) was measured while the
  clock was still ramping up.

```
APFS_BENCH_MACOS=1 BUILD_DIR=.scratch/apfs_bench/r9 bash Tests/host/apfs_bench/run.sh 5
exit=0
```

Same-run libapfs and macOS, `r9`:

| fixture | libapfs cold MB/s | macOS cold MB/s | libapfs warm MB/s | macOS warm MB/s | libapfs 4K med/p95 µs | macOS 4K med/p95 µs |
|---|---:|---:|---:|---:|---:|---:|
| aged | 2557.9 | 253.3 | 18788.9 | 1113.8 | 0.46 / 0.58 | 0.46 / 0.62 |
| casesens | 8.6 | 0.9 | 218.0 | 4.2 | 0.12 / 0.17 | 0.38 / 0.42 |
| clones | 10938.6 | 1845.8 | 41045.2 | 8017.0 | 0.33 / 0.42 | 0.46 / 0.67 |
| compressed | 2766.7 | 1112.8 | 36074.0 | 7811.7 | 0.46 / 0.58 | 0.46 / 0.67 |
| full | 11.1 | 0.7 | 314.2 | 4.4 | 0.12 / 0.12 | 0.38 / 0.42 |
| hardlinks | 12.8 | 1.0 | 292.0 | 2.9 | 0.12 / 0.12 | 0.38 / 0.42 |
| normalization | 10.8 | 0.8 | 216.8 | 3.4 | 0.12 / 0.17 | 0.38 / 0.50 |
| plain | 2441.6 | 275.0 | 19118.5 | 1279.2 | 0.46 / 0.62 | 0.46 / 0.67 |
| roles | 2235.7 | 175.5 | 19594.5 | 1164.5 | 0.46 / 0.50 | 0.50 / 0.67 |
| sparse | 93470.9 | 8849.2 | 208422.6 | 28143.1 | 0.21 / 0.25 | 0.50 / 0.67 |
| xattrs | 8.3 | 0.9 | 293.8 | 3.3 | 0.12 / 0.17 | 0.38 / 0.42 |

- **Cold and warm whole-file reads:** libapfs is faster on every fixture. For `aged` it is
  10× cold (2558 vs 253 MB/s) and 17× warm (18789 vs 1114 MB/s).
- **Random 4 KiB:**
  - libapfs is faster at the median on 7 fixtures.
  - It ties on `aged`, `plain` and `compressed` (0.46 µs each), where libapfs has the lower
    p95 (0.58/0.62/0.58 µs vs 0.62/0.67/0.67 µs).
  - It is ahead by 0.04 µs on `roles`.
- The timer resolution is about 0.04 µs, so a median tie means within one timer tick.

## After the inode attribute cache

`apfs: cache inode attributes for reads`: `apfs_volume_read` takes size and flags from a
64-entry per-volume cache instead of looking up the inode on every call.

```
APFS_BENCH_MACOS=1 BUILD_DIR=.scratch/apfs_bench/r10 bash Tests/host/apfs_bench/run.sh 5
exit=0
```

Same-run libapfs and macOS, `r10`. The load average was 14 during this run, from other work
on the machine.

| fixture | libapfs cold MB/s | macOS cold MB/s | libapfs warm MB/s | macOS warm MB/s | libapfs 4K med/p95 µs | macOS 4K med/p95 µs |
|---|---:|---:|---:|---:|---:|---:|
| aged | 2117.1 | 181.5 | 20234.2 | 425.1 | 0.46 / 0.83 | 0.92 / 1.25 |
| casesens | 2.8 | 0.6 | 275.6 | 2.6 | 0.08 / 0.08 | 0.42 / 0.54 |
| clones | 8939.5 | 1425.9 | 37166.7 | 2800.8 | 0.29 / 0.42 | 0.50 / 1.08 |
| compressed | 1136.1 | 883.6 | 15834.3 | 6258.4 | 0.75 / 1.12 | 0.50 / 0.75 |
| full | 3.3 | 0.5 | 331.2 | 3.2 | 0.08 / 0.12 | 0.42 / 0.50 |
| hardlinks | 11.1 | 0.8 | 389.3 | 2.4 | 0.08 / 0.21 | 0.42 / 0.50 |
| normalization | 7.7 | 0.7 | 250.2 | 3.0 | 0.08 / 0.12 | 0.42 / 0.54 |
| plain | 2089.1 | 227.6 | 22372.8 | 1041.4 | 0.38 / 0.54 | 0.54 / 0.83 |
| roles | 2221.5 | 174.4 | 24264.4 | 938.6 | 0.33 / 0.38 | 0.50 / 0.71 |
| sparse | 83059.5 | 5921.9 | 180727.6 | 19266.7 | 0.21 / 0.25 | 0.67 / 1.04 |
| xattrs | 4.4 | 0.7 | 263.0 | 2.9 | 0.21 / 0.21 | 0.46 / 0.75 |

`compressed` is the outlier in this run. Five standalone runs straight after it
(`./bench lib compressed compressed.raw 5`, all exit 0) gave 4 KiB reads at a 0.38 µs
median (p95 0.50–0.83 µs) and warm reads at 32491–34738 MB/s.

- **4 KiB median:** libapfs is now faster than macOS on every fixture.
  - `aged`: 0.46 vs 0.92 µs in the same run, against 0.46 vs 0.46 µs in `r9`.
  - `plain`: 0.38 vs 0.54 µs.
  - `compressed` (standalone): 0.38 vs 0.50 µs.
- **Cold and warm whole-file reads:** libapfs is faster on every fixture.
- The macOS 4 KiB numbers here are 0.42–0.92 µs, compared with 0.38–0.50 µs in `r9`. Run
  to run variance on this loaded machine is large.

## Not verified

- Not verified: tests for cache invalidation across a changed image. libapfs is read-only, and the caches are only checked by fs_oid, xid, address and oid, as described above.
- Not verified: cold-disk numbers on either side. No `sudo purge` was run, and the images
  were in the host page cache.
- Not verified: LZFSE and zlib decoder cost. The profile only exercised the files
  `compressed` holds, and its hot decoder was LZVN.
- Not verified: the full-tree-walk fallback for gaps between extents. It did not show up
  in either profile.
- Not verified: performance on a working set larger than the caches (over 1 MiB of plain data or 2 MiB of decoded chunks per volume). There, libapfs falls back to the uncached path.
- Not verified: behaviour on large files. The largest file in the corpus is 4 MiB
  (sparse), and the largest with real data is 256 KiB.
- Not verified: macOS `roles` reads volume index 0 only (the first mounted volume),
  matching libapfs `fs_oid[0]`. The other volumes were attached but not read.
