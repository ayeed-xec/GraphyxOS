<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# APFS read-write: the design

Status: design for P3 and P4 of [roadmap.md](roadmap.md), written before the code. The decisions
are ADR-216 to ADR-222 in [Docs/DECISIONS.md](../../DECISIONS.md). Letters and numbers in brackets
are sections of [probes.md](probes.md): what a real Mac did. "Ours" marks a choice that macOS does
not show or that we could not measure.

## 1. The layers

```
 vnode operations, pager, sync        Kernel/Extensions/apfs     knows xnu, not the format
 -----------------------------------------------------------------------------------------
 volume operations                    libapfs  names.c, ...      create, link, rename, extents ...
 volume transaction                   libapfs  volume_txn.c      a volume's trees in a transaction
 container transaction, checkpoint    libapfs  txn.c             exists (P1)
 B-trees, object maps, space          libapfs                    exists (P1)
 block cache                          libapfs  cache.c           new, below all of them
 -----------------------------------------------------------------------------------------
 device                               struct apfs_host           buffers in the kernel, a file in tests
```

The format is known to libapfs alone. The kext never sees a record, and the host tests run the same
code that the kernel runs.

## 2. The block cache

The write core changes a tree by building the new node and calling `write_blocks` for it, once for
each record. Creating a file changes about five records in three trees, so without a cache it would
write some twenty blocks, and most of them again for the next file.

`cache.c` is a `struct apfs_host` that stands in front of another one. Every metadata block passes
through it, in both directions.

- Blocks are found by address in a hash table. Clean ones are kept in the order of their last use
  and the oldest gives way.
- A written block stays in memory, marked dirty. **`barrier` writes all dirty blocks first**, in
  the order of their addresses and joined into runs of up to 1 MiB, and only then calls the
  device's barrier. The commit's order (contents, barrier, superblock, barrier) is thus kept
  without a change to `txn.c`.
- A dirty block may be written earlier when the cache is full. That is safe at any time: a
  transaction writes only blocks that no checkpoint refers to (ADR-214).
- The checksum of a block is verified when it comes from the disk. It is not computed again when
  the block is found in memory: `verified` is a property of the cached block, and a write clears it
  only if the block's bytes come from outside the library, which never happens.
- A block that is freed in the transaction that made it is dropped without being written.
- Limits: the size of the cache is given at creation. The kext takes 1/64 of the memory, at least
  2 MiB and at most 128 MiB for a container.
- An error of an early write is remembered and returned by the next barrier, so no commit
  can miss it.

File contents do not pass through it. They are in the unified buffer cache, once.

## 3. Transactions

### 3.1 How an operation joins

There is one open transaction for a container. An operation is a call into libapfs that

1. **looks**: reads all it needs, and refuses what cannot be done (`EEXIST`, `ENOENT`, `ENOSPC`,
   a name that is not allowed). Nothing has changed yet, so a refusal costs nothing;
2. **reserves**: asks the space manager whether the most blocks that it can need are there;
3. **changes** the records. From here on nothing can be refused.

An error in step 3 is a failed read or write, damage on the disk, or no memory. The transaction
then holds half an operation and must never become a checkpoint: it is marked, and the container
stops (section 5). There is no roll-back of a single operation. It would be code that only
runs when the machine is already failing, and it could fail for the same reason. Other journals
draw the line in the same place.

An operation is therefore whole or absent after a power cut. So is every pair of operations
in their order: if the second is there, the first is.

### 3.2 When a transaction commits

- `sync`, `F_FULLFSYNC`, `F_BARRIERFSYNC`, `fsync_volume_np`, unmount, and the change to
  read-only: at once, one checkpoint each, none when nothing changed (C.1).
- By size: when 2048 blocks of metadata (8 MiB) are dirty, or a quarter of the cache, whichever is
  less. macOS closes one at 254 to 300 freed blocks (C.1); ours is larger because our
  commit has a fixed price of two barriers. The free queue's nodes set a second limit: the
  transaction also ends before the queue could outgrow its place in the checkpoint.
- By time: 5 seconds after the first change. macOS took 1 to 22 s (C.1). While a file is mapped for
  writing, its pages are looked at every 30 seconds: nothing says when a program writes to them.
- For space: when an allocation finds nothing but the queue holds blocks, see section 6.

A commit is done by the thread that asks for it, or by the container's own thread for time. A call
that finds another commit under way waits for it and needs one of its own only if that one began
before the call did, so many programs that sync at once share checkpoints.

### 3.3 The volume's part

At commit, before the container's object map: the extent-reference tree, the file-system tree,
the volume's object map, then the volume superblock (the order of B.4). The counters of the
superblock (files, directories, symbolic links, blocks allocated and freed, `apfs_fs_alloc_count`)
are kept in memory and written with it. `apfs_last_mod_time` is set by each commit that
changed the volume.

Unmount sets `apfs_unmount_time`, adds the entry to `apfs_modified_by`, and copies the newest
superblock to block 0, as macOS does (C.3). The name we write there is `apfs.kext (GRAPHYX)`.

## 4. Locks

In the order in which they are taken:

| Lock | Kind | Protects |
|---|---|---|
| `flush_lock` | mutex, one for each mount | one flush of the whole volume at a time |
| `node.data` | read-write, one for each regular file | the size of the file, and what is reserved and dirty. Shared: `read`, writing inside the file. Exclusive: a new size, a hole |
| the gate | a count of holders | the point of a commit. Held from the allocation of blocks until their contents are on the disk; a commit waits until nobody holds it |
| `core_lock` | mutex | everything in libapfs: the trees, the caches, the open transaction |
| `node.leaf` | mutex, one for each file | what is known of the inode in memory |

`node_lock` (the table of files in use), `gate_lock` and `work_lock` are taken by themselves.

- An operation on names takes only `core_lock`. The tree is the truth about names, so there is
  nothing else to lock, and two directories never have to be locked in an order. A rename checks
  for a loop under the same lock that changes the tree.
- Two files' `node.data` are never held at once.
- **The pager never takes `node.data`.** It can run for a thread that holds it, and for a page that
  such a thread waits for. A new size is therefore made in an order that is right for a pager at any
  point: the size in memory, then the pages (`ubc_setsize`), then the tree. A hole that is being made
  is noted under `node.leaf`, and pages in it are written nowhere.
- User memory is never touched under the gate or `core_lock`: it may be a mapping of a file here,
  whose page-in needs them. Nothing is asked of the pages, and no vnode is made or let go of there.
- The name cache is changed under `core_lock`, so it never holds a name that the tree does not have.
  That is safe because letting go of a directory takes none of these locks; a deleted one is
  taken out of the tree by the container's own thread.
- What waits in memory for a file (times, a mode) is written to the tree when the file goes out of
  use, at a commit, or when the tree's record is changed anyway.
- `core_lock` is held for the time of an operation, which works in memory, and by a commit for all of
  its writes. An operation may have to allocate memory under it while the pageout thread waits
  for it with a page of a file. The memory then comes from clean pages and the compressor, whose
  threads never wait here.

## 5. When something fails

A failed commit, a failed metadata write, or an error in step 3 of an operation stops the container,
as ADR-212 has it for the writer:

- the volume says so once in the log and becomes read-only: every call that would change it gives
  `EROFS`, `fsync` and `sync` give `EIO`;
- reading goes on. The trees in memory are what the last operation left, their dirty blocks stay in
  the cache;
- unmount works and writes nothing;
- the disk holds the last checkpoint, whole.

There is no panic. A write of file contents that fails is the business of that file: `EIO`
to the caller or to the next `fsync`, and the volume goes on. Its blocks belong to the file and
hold what the disk gives back. The pages stay dirty and the file stays on the list of what the next sync
has to write, so whoever asks again is told again, or the contents get there.

A barrier of the device that fails stops the container like a failed commit, also when nothing
waited for one: nobody knows what the device has lost then.

## 6. Space

*Contents are allocated late.* `write` puts pages in the unified buffer cache and notes, for the
blocks that the file does not have yet, a **reservation**. The blocks are chosen when the pages
are written out, for the whole reserved run at once, so a file written in small pieces is
still one extent, and one that is deleted at once never reaches the disk. When there is not
enough left to reserve, `write` gives `ENOSPC`, never a later step.

*What the trees need for it.* A reservation has to hold however many pieces the contents end up in,
and each piece adds records. So `apfs_volume_reserve` holds everything that is promised, together,
against the blocks and against the most nodes that the trees can grow by. A promised block is
at worst an extent of its own behind a new hole, and the first of its file: 192 bytes in at most
3 leaves of the file-system tree and 40 in the extent-reference tree. A full leaf makes one new leaf,
and a third one needs half a node of records. So a tree grows by at most the leaves that are
reached, or by all it has if that is less, and by one for each half node of records; then the
nodes above, and the object map for all of them. Entries, attributes and contents without a
reservation leave the same amount alone.

That is far more than is used in the end, so a refusal is the last word only when nothing is promised.
Before that the kext writes out what waits, which turns the promises into what they really take,
and tries again (`apfs_room_make`). Each round leaves a part of the rest, so the rounds before a
volume is full are few. One limit stays: a single `write` that asks for nearly all that is
free is refused although its blocks would just fit.

*Full leaves.* The bound holds because records that go into a full node soon fill the new one (E.1). They do
not when the full node is the last one below its parent: the new node can end up below the next parent,
where the next record cannot be moved, and each record would leave a node with one record
behind. A file whose holes were filled from its end did that, and took the space that deleting needs.
Such a node is divided in the middle, unless it is the last of the tree, which grows at its end.

*What a program is told.* `f_bavail` is what is free, plus what the queue will give back, less
reservations and the amount held back (B.5: it rises in the call that deletes).

*What is held back.* So that deleting always works, contents may not take the last blocks: twice
the most a transaction may dirty, at most 1/64 of the container and at least 256 blocks. Creating
an entry stops at half of that, and removing one may use it all. The rule of macOS is unknown (B.5).

*Blocks in the queue.* A freed block can be used again after 33 transactions or when the queue
is over 1/32 of the container (B.3). When an allocation finds nothing else, the oldest entries are
released early, but never one that the newest checkpoint or the one before it can reach (D.3).
If that is not enough, one commit makes more of them old enough. So a full volume from which a file
was deleted takes a new one at once.

## 7. File contents

- **Overwriting** goes to the same blocks when the file owns them alone (B.4). No transaction.
- **Order.** A checkpoint must not refer to blocks whose contents are still on their way, or a power
  cut would show what another file left there. Whoever writes to newly allocated blocks holds
  `gate` until the write is done, and the commit waits for it.
- **The size on disk** never passes what has blocks or holes: a commit while pages wait writes the
  old size. This is what macOS shows (C.1: an append keeps the old size).
- **Holes** are extents with address 0, without gaps (K.2). Truncating up makes one, whatever the
  size; writing far past the end makes one between. Hole-filling is by blocks, not in the
  steps of 16 KiB that an arm64 Mac takes.
- **Pages** come and go through `cluster_*` with `VNOP_BLOCKMAP`. A mapped file is the same pages.
- **What is dirty** is remembered as ranges of the file, added after the pages are. A flush takes the
  ranges, writes the pages in them and puts back what failed, so it never looks through a whole
  file to find one page.
  A page of a hole that a mapping made dirty has no reservation; its blocks are taken when it
  is written, and if there are none, the pager reports the error to `msync` and `fsync`.
- **Compressed files** are decompressed when they are opened for writing (I.4), a few MiB at a
  time, so that others get at the volume in between. Setting one of the two attributes that such a
  file is made of decompresses it as well, as macOS does (probes Q.5).

## 8. What the calls promise

| Call | Contents | New files, sizes, names | After a power cut |
|---|---|---|---|
| `write` | in memory | in memory | nothing promised |
| `fsync` | on the way to the disk | no checkpoint | overwritten bytes are there if the disk kept them |
| `F_BARRIERFSYNC` | written | one checkpoint | what follows is not there without it |
| `F_FULLFSYNC` | written | one checkpoint | everything up to the call is there |
| `sync`, `fsync_volume_np` | of all files, written | one checkpoint | the same |

This is what macOS does (C.1), including that `fsync` alone does not make a new file safe. Apple's
manual page says so and names `F_FULLFSYNC` for it. Ours differs in one point: our commit always
waits for the disk, so `F_BARRIERFSYNC` is as strong as `F_FULLFSYNC`.

`sync` returns nothing. `fsync_volume_np` and `unmount` give an error if anything of any file did not get
to the disk. The VFS drops what the file system says to the first; it ends with an `F_FULLFSYNC` of the
root directory, which therefore speaks for the whole volume here. An `unmount` that would lose
something fails while the files are still there, and `umount -f` does it anyway. So it is with the
last thing an unmount writes: when the checkpoint with the time of the unmount, or block 0, does not
get to the disk, the unmount fails and the volume stays, stopped. A volume that has stopped
(section 5) has said so already and can always go, also without `-f`: the VFS syncs before it
unmounts and gives up after an error, so a sync of such a volume says nothing.

What did not get to the disk stays in memory and is tried again, so the error of a file is that of
the newest try: `fsync` after a failure that has passed says nothing. A file that leaves memory
with such an error (the VFS asks before it takes a vnode away, and drops the answer) has nobody
left to tell. The volume keeps that error for whoever asks it next, `fsync_volume_np` or `unmount`,
and says it once.

Pages can be turned away without a fault of theirs: the pages before them have no blocks yet, a
hole is being made where they are, or `mount -u` is at work. A sync sends them again until none is
turned away. It does not give up after a number of rounds: each of the causes ends by itself.

## 9. Deleting

- The last name of a file that is in use goes to the private directory as `0x<inode>-dead`
  (K.6). Its records go when the last user is done.
- A file with many extents is deleted from its end in steps, each a whole operation, so no
  transaction is without limit. A power cut in between leaves a shorter file in the private
  directory.
- A read-write mount finishes what is left there.

## 10. Mounting

1. Choose the checkpoint: the newest whose container **and every node of the file-system trees** are
   good (D.2). Nodes are read in the order of their addresses, in runs, and checked. If the
   newest fails, one step back is taken, and said in the log.
2. For writing: refuse what `apfs_writer_open` refuses (ADR-214), volumes with snapshots,
   encryption, a seal, a clone we cannot count (P5, P6, P9, P10), or an unknown feature.
   These mount read-only when asked to.
3. Nothing is written by a mount (C.3), except to finish deletions.

`mount -u` from read-only to read-write opens the writer; the other way commits and closes it, and
gives `EBUSY` while a file is open or mapped for writing. The VFS remembers who may write to a vnode, so those
answers are forgotten then.

### Who mounts, and with which flags

The file system has no rule of its own for this, as Apple's has none: device nodes and set-id
files of a volume are honoured unless the mount says `nodev` and `nosuid`. xnu's `mount(2)` adds
both for a caller who is not root. Whatever mounts a disk that a user brought, as root and for
them, has to pass both itself, as Apple's disk arbitration does for removable media. There is no
such helper in the tree yet; this is the rule for it.

### A limit of the cluster layer

A program can map a file and give that mapping to `write` for the same file. A fault on a page that
the write itself holds would never end, so contents go through a buffer of the kernel when the
file is mapped. That is looked at before each part of 1 MiB. A mapping that another thread
makes while a part is being copied is not seen, and that program then waits for itself. The cluster
layer of xnu has the same in each of its own writes; no interface for kexts copies without a
fault, and `VNOP_MMAP` cannot wait for the write, for it is called with the map locked.

## 11. Limits on hostile disks

As in ADR-214: every count and size is held to the block or the tree that it is in. No
recursion follows the disk; the depth of a tree is at most 16. The names of a directory that share
a hash are at most what fits in the tree, and are searched in it, not collected.

The work of an open is held to the container as well: a walk reads no more nodes than its tree
counts, the objects of a checkpoint are no more than its data area, and the node limits of the free
queues are at least what the size of the container gives. A writer reads the last block that the
container counts before it makes room for the space manager, whose tables grow with that count. The
mount, for reading too, and `fsck_apfs` compare the count with the size of the device before that.
Such a mount gives `EIO`: an assumption, for what macOS gives has not been measured. A
name from the disk has no `/` and no NUL, and the parent of a directory is another directory.

### Looked at, and left as it is

- **An inode whose attributes do not parse cannot be removed.** Only damage makes one; putting it
  right is the work of `fsck_apfs`.
- **The old form of `readdir` cuts a name at 255 bytes.** Its record has no room for more, and only
  the call from before 64-bit inode numbers uses it.
- **An error after a change has begun stops the container** (ADR-217). It says so once in the log
  and every change gives `EROFS` from then on. The mount is not marked read-only under files that
  are open for writing.
- **Blocks that a transaction frees may be given back when it ends.** The next transaction is the
  first that can use them, and the checkpoint that is then on the disk no longer refers to them.
- **Two things stay refused** until something measures them (probes.md, section P): an LZFSE block
  with the header `bvx1`, and a name with more than 32 combining marks in a row.

## 12. The tools

`newfs_apfs` and `fsck_apfs` are in `Commands/apfs_cmds`, with their back end for devices and image
files. Both use libapfs, which `Manifests/libapfs_static` builds for programs.

- **`newfs_apfs`** writes what macOS writes: the same geometry (B.7), objects, identifiers and flags,
  and two checkpoints. It uses the write core: an empty container is laid down as checkpoint 1,
  and the volume is the first transaction. Options that we cannot honour (encryption) are refused with a
  message.
- **The checker** is `Commands/apfs_cmds/check`: a library with a callback for its messages, used by
  `fsck_apfs` and the tests. It verifies each object, then what they say of each other: owners
  and counts of extents, links, names and hashes, sizes, sibling records, the object map
  against the trees, and every block of the space manager against all users.
- It walks the maps and trees itself, and takes checksums, name hashes and the geometry from
  libapfs, so a fault in those could hide from it. `Tests/host/apfs_crash/inspect.c` shares no code
  with either and stays the second opinion.
- **A lost checkpoint.** Apple's tool can go back to an older checkpoint and exit 0 (probes 12, D.1). Ours
  exits with the same code, and says on a line of its own which checkpoint was lost and which
  one it checked.

## 13. How it is proven

- The volume operations against a model in memory: long random runs, each followed by reading
  everything back, the checker, and `inspect.c`.
- The crash suite with files in its workload, a cut at each barrier.
- Every read, write, barrier and allocation fails once; the disk must hold the last checkpoint.
- Files of one block, and files in 512 pieces, filled forwards, backwards and anyhow, until nothing is promised
  any more: each promise is kept, everything can be deleted on the full volume, and it then takes as
  much again (`files promises`).
- Fuzzing of records behind good checksums, through the operations that change them.
- On macOS in CI: `fsck_apfs -n` and a mount of images that `newfs_apfs` made and images that the
  model run and our kernel wrote.
- In the guest, on 4 processors: many processes on the same files and directories, a restart, a
  power cut, and the speeds (`Tests/boot/smoke-apfs-write.sh`). Afterwards the volumes go through our
  `fsck_apfs`, through `inspect.c`, and through Apple's `fsck_apfs` and mount
  (`Tests/boot/apfswrite/macos.sh`), where the program of the guest checks the files again.

## 14. How fast it is

Measured on 2026-12-30 in the guest of `smoke-apfs-write.sh`: QEMU that emulates every
instruction, on a busy server, with a disk image in its page cache. The numbers show how the
costs grow and where one is out of line. They do not compare with the Mac's of probes N.

| | x86_64, 4 processors | arm64, 1 processor |
|---|---|---|
| write 64 MiB in a row | 113 MiB/s | 215 MiB/s |
| read it, not from the cache | 429 MiB/s | 371 MiB/s |
| write 2000 blocks at random | 2447 a second | 1335 a second |
| read 2000 blocks at random | 1135 a second | 1028 a second |
| `fsync` of a changed block | 859 a second | 651 a second |
| `F_FULLFSYNC` of a changed block | 84 a second | 67 a second |
| make 6000 files of 1000 bytes, by quarters | 818, 792, 242, 762 a second | 924, 300, 899, 882 a second |
| `sync` after that | 3.1 s | 6.0 s |
| delete them, by quarters | 562, 566, 632, 698 a second | 751, 767, 792, 823 a second |

A quarter in which the worker writes a checkpoint is slower. None gets slower with the number of
files. The library alone, on the same server and with the volume in memory:

| files on the volume | to make one | to mount | blocks read for that |
|---|---|---|---|
| 100 | 73 us | 0.2 ms | 78 |
| 10,000 | 57 us | 3.3 ms | 1,031 |
| 100,000 | 84 us | 36 ms | 10,041 |
| 400,000 | 107 us | 132 ms | 41,851 |

Mounting reads the whole file-system tree, as macOS does (D.2), so it takes a time that grows with
the number of files, and on a real disk most of it is reading those blocks: 39 MiB for 100,000.
