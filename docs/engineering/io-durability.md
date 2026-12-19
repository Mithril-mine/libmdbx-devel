# Cross-platform I/O durability: from engine flush modes to device commands

<!-- @anchor: io-durability-overview -->
> Engineering reference for what each flush primitive on each platform actually
> guarantees, how a request travels from `osal_fsync()` down to a command on the
> medium, how to observe every level, and how to repeat the durability
> measurements made in
> [issue 1015](https://github.com/Mithril-mine/libmdbx-devel/issues/1015).
> Every non-trivial statement carries a link to a primary source that was
> actually opened while writing this document (2026-12-19); what could not be
> confirmed is collected in [Known gaps](#known-gaps) instead of being stated
> as fact.

The engine commits pages through the OS abstraction layer, the OS writes them
through its caches, the bus carries them to the device, and only a device
command — a flush or a force-unit-access write — makes them survive a power
loss. Each of the four levels has its own vocabulary, its own guarantees and
its own way to lie: a "successful" flush may mean only that pages left the
process, that they left the page cache, or that the device committed them to
non-volatile media. This document walks the four levels and ties them to the
flush modes libmdbx asks for.

- Platform primitives (the request vocabulary of each OS): [Platform primitives](#platform-primitives)
- What reaches the medium (buses and device commands): [From the OS to the medium](#from-the-os-to-the-medium)
- Observation, level by level: [Monitoring I/O at each level](#monitoring-io-at-each-level)
- How to repeat the issue-1015 measurements: [Measurement methodology](#measurement-methodology)
- Flush modes mapped to primitives: [Flush modes mapped to primitives](#flush-modes-mapped-to-primitives)
- Sources: [Primary sources](#primary-sources), unconfirmed items: [Known gaps](#known-gaps)

Related documents that are not duplicated here: the user-facing sync-mode
contract in [durability-modes.md](../en/getting-started/durability-modes.md),
the test-side durability matrix in
[test-durability-strategy.md](test-durability-strategy.md), the debugging
scenarios in [debugging-methodology.md](debugging-methodology.md).

<!-- @anchor: io-engine-flush-model -->
## The engine's flush model

<!-- @anchor: io-engine-flush-model-current -->
### The vocabulary as it is today

The engine asks the OS layer for one of a handful of sync modes. Today they
are the bits of `enum osal_syncmode_bits` in
[src/osal/osal.h](../../src/osal/osal.h): `MDBX_SYNC_NONE` (0),
`MDBX_SYNC_KICK` (1), `MDBX_SYNC_DATA` (2), `MDBX_SYNC_SIZE` (4),
`MDBX_SYNC_IODQ` (8), combined by OR. The platform mapping lives in
`osal_fsync()` of `src/osal/posix/osal-file.c` and
`src/osal/windows/osal-file.c` (the latter carries the design comment at
`@anchor:windows-msync-fsync-granularity`), and in `osal_msync()` of the
`osal-mmap.c` twins; the call sites are in `src/dxb.c` (`dxb_sync_locked()`)
and `src/env.c`. What each bit was meant to ask for — and where the vocabulary
falls short — is the subject of
[issue 1015](https://github.com/Mithril-mine/libmdbx-devel/issues/1015): the
bits mix two different things, protection against write reordering (a
*barrier*) and durability of the written data, and some call sites cannot
express what they actually need.

<!-- @anchor: io-engine-flush-model-planned -->
### The planned vocabulary

The rework discussed in the issue replaces the bits with an orthogonal,
documented set: a non-blocking *kick* (start pushing data out, device queue
untouched), a write-ordering *barrier* (later writes never complete before
earlier ones), and the levels of durability up to the full one — plus a
wait/no-wait modifier, with the barrier always standing between the data pages
and the meta page that references them. That is the intent as recorded in the
issue discussion; the exact bits and per-platform mappings are the draft PR's
business, and when it lands this section and the tables of
[Flush modes mapped to primitives](#flush-modes-mapped-to-primitives) must be
re-pinned to the code. Until then the tables below describe the code as it is
on `master`.

<!-- @anchor: io-primitives -->
## Platform primitives

Each subsection states what a primitive does per its primary source, what it
costs on a measured host where the issue measured it, and what it does *not*
guarantee.

<!-- @anchor: io-primitives-linux -->
### Linux

<!-- @anchor: io-primitives-linux-fsync -->
#### `fsync()`, `fdatasync()`

`fsync()` "transfers ("flushes") all modified in-core data of (i.e., modified
buffer cache pages for) the file", "also flushes the metadata information
associated with the file", and — the load-bearing sentence — "This includes
writing through or flushing a disk cache if present"
([fsync(2)](https://man7.org/linux/man-pages/man2/fsync.2.html)). The same
page warns that "The fsync() implementations in older kernels and lesser used
filesystems do not know how to flush disk caches".

`fdatasync()` "does not flush modified metadata unless that metadata is needed
in order to allow a subsequent data retrieval to be correctly handled"; a
timestamp change does not require a flush, while "a change to the file size
(st_size, as made by say ftruncate(2)), would require a metadata flush"
([fsync(2)](https://man7.org/linux/man-pages/man2/fsync.2.html)). The
availability of `fdatasync()` is signalled by `_POSIX_SYNCHRONIZED_IO`; the
libmdbx POSIX `osal_fsync()` uses it for `MDBX_SYNC_DATA` exactly under that
guard, and treats `MDBX_SYNC_SIZE` on Linux as satisfied by `fdatasync()` only
since kernel 3.6 — that kernel-version claim comes from the source comment and
`ASSERT` in `src/osal/posix/osal-file.c`, not from the man page, which carries
no kernel version (see [Known gaps](#known-gaps)). This is the documented
medium boundary on Linux: `fdatasync()` is as much of a device-barrier as the
portable API offers, which is why the issue argues against moving Linux to
`sync_file_range()`.

<!-- @anchor: io-primitives-linux-msync -->
#### `msync()` — the mmap path

`MS_SYNC` "Requests an update and waits for it to complete"; `MS_ASYNC`
"Specifies that an update be scheduled, but the call returns immediately"; and
"(Since Linux 2.6.19, MS_ASYNC is in fact a no-op, since the kernel properly
tracks dirty pages and flushes them to storage as necessary)"
([msync(2)](https://man7.org/linux/man-pages/man2/msync.2.html)). The POSIX
`osal_msync()` maps a request without `MDBX_SYNC_DATA` to `MS_ASYNC` and one
with it to `MS_SYNC`, adding `fsync()` when the size bit is set
(`src/osal/posix/osal-mmap.c`). So on Linux an `MS_ASYNC`-grade request is a
hint the kernel ignores by design: the dirty pages leave whenever writeback
decides to. A flush of a mapped page that must order against other writes
needs `MS_SYNC` on Linux.

<!-- @anchor: io-primitives-linux-syncfilerange -->
#### `sync_file_range()` — a kick, not a barrier

The three flags (wait-before, write, wait-after) start and await write-out of
dirty pages of a range; "None of these operations writes out the file's
metadata". The man page is blunt
([sync_file_range(2)](https://man7.org/linux/man-pages/man2/sync_file_range.2.html)):

> This system call is extremely dangerous and should not be used in portable
> programs. ... This system call does not flush disk write caches and thus
> does not provide any data integrity on systems with volatile disk write
> caches.

On copy-on-write filesystems ("e.g., btrfs") "an overwrite of existing
allocated blocks is impossible", so crash behaviour is not defined by the
overwrite semantics the caller may assume. This is the exact primitive a
`flush_kick`-style request maps to on Linux in the planned model: it moves
pages toward the device without touching the device queue, and the issue
discussion rejects it as a *barrier* for precisely the reasons the man page
gives.

<!-- @anchor: io-primitives-linux-oflags -->
#### `O_SYNC`, `O_DSYNC`, `O_DIRECT` — write side of the open flags

- `O_SYNC`: write operations complete "according to the requirements of
  synchronized I/O file integrity completion"; by the time `write()` returns,
  "the output data and associated file metadata have been transferred to the
  underlying hardware"
  ([open(2)](https://man7.org/linux/man-pages/man2/open.2.html)).
- `O_DSYNC`: the data-integrity variant, "as though each write(2) was followed
  by a call to fdatasync(2)"; since Linux 2.6.33 it shares the historical
  `O_SYNC` numeric value.
- `O_DIRECT`: "minimize cache effects of the I/O to and from this file";
  "File I/O is done directly to/from user-space buffers" with alignment
  restrictions on buffer, length and offset; it "makes an effort to transfer
  data synchronously, but does not give the guarantees of the O_SYNC flag" —
  the man page says to use `O_SYNC` in addition when synchronous I/O is
  required.

The direct path changes the cost of every write (no page cache, strict
alignment) and, per the flag definitions, still does not make a plain write
durable: `O_DIRECT` is a caching mode, not a durability mode.

<!-- @anchor: io-primitives-linux-syncfs-ioring -->
#### `syncfs()` and io_uring

`syncfs(fd)` "is like sync(), but synchronizes just the filesystem containing
file referred to by the open file descriptor fd"; since Linux 5.8 it also
reports writeback errors of that filesystem since the previous call, and on
Linux "sync() or syncfs() provide the same guarantees as fsync() called on
every file in the system or filesystem respectively"
([sync(2)](https://man7.org/linux/man-pages/man2/sync.2.html)). It is the
whole-filesystem counterpart of `FlushFileBuffers()` on a volume handle.

In io_uring, `IORING_OP_FSYNC` is "File sync. See also fsync(2)", and its
`fsync_flags` "may contain either 0, for a normal file integrity sync, or
IORING_FSYNC_DATASYNC to provide data sync only semantics"
([io_uring_enter(2)](https://man7.org/linux/man-pages/man2/io_uring_enter.2.html)).
Asynchronous submission does not change the semantics: the completion still
means what the synchronous call means.

<!-- @anchor: io-primitives-linux-fs -->
#### Filesystems and the block layer

The block layer knows exactly two mechanisms, and their definitions are the
ones the rest of this document reuses
([writeback_cache_control.html](https://docs.kernel.org/block/writeback_cache_control.html)):
a forced cache flush — `REQ_PREFLUSH`, which "explicitly guarantees that
previously completed write requests are on non-volatile storage before the
flagged bio starts" — and the Force Unit Access flag, `REQ_FUA`, whose
completion "is only signaled after the data has been committed to non-volatile
storage". Devices without a volatile write cache need none of this: "the block
layer completes empty REQ_PREFLUSH requests before entering the driver" and
strips the flags; a `blk-mq` driver without FUA support gets an emulated flush
after the write instead.

On ext4, "The default data=ordered mode works by logging metadata blocks to
the journal"; the journal page warns that file data blocks are not guaranteed
consistent after a crash and points at the mount options for stronger levels
([ext4 journal](https://docs.kernel.org/filesystems/ext4/journal.html)). The
filesystem's own ordering sits *below* `fsync()`: a successful `fdatasync()`
must still push through the device cache, per the `fsync(2)` quote above, but
what the journal does between the `write()` and the `fsync()` is filesystem
policy — btrfs-style CoW layouts additionally forbid assuming that a rewrite
of an already-allocated block lands on the same sectors, per the
`sync_file_range(2)` note.

<!-- @anchor: io-primitives-windows -->
### Windows

<!-- @anchor: io-primitives-windows-flush-api -->
#### The flush calls: `FlushFileBuffers()` and `NtFlushBuffersFileEx()`

`FlushFileBuffers()` "writes all the buffered information for a specified file
to the device or pipe"; the handle needs `GENERIC_WRITE`; the page warns it
"can be inefficient when used after every write" and suggests unbuffered I/O
instead; and "To flush all open files on a volume, call FlushFileBuffers with
a handle to the volume", which needs administrative privileges
([FlushFileBuffers](https://learn.microsoft.com/en-us/windows/win32/api/fileapi/nf-fileapi-flushfilebuffers)).

`NtFlushBuffersFileEx()` sends a flush request for a file to the file system
with a `Flags` argument; "The flush operation is synchronous"
([NtFlushBuffersFileEx](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/ntifs/nf-ntifs-ntflushbuffersfileex)).
The documented meaning per flag — the exact sentences that decide what
reaches the medium:

| `Flags` value | Documented meaning (Microsoft Learn, ntifs.h) |
|---|---|
| 0 (normal) | "File data and metadata in the file cache will be written, and the underlying storage is synchronized to flush its cache." Supported on NTFS, ReFS, FAT, exFAT. |
| `FLUSH_FLAGS_FILE_DATA_ONLY` | "File data in the file cache will be written. No metadata is written and the underlying storage is not synchronized to flush its cache." NTFS, FAT, exFAT; "not valid with volume handles". |
| `FLUSH_FLAGS_NO_SYNC` | "File data and metadata in the file cache will be written. The underlying storage is not synchronized to flush its cache." NTFS, FAT, exFAT; "not valid with volume handles". |
| `FLUSH_FLAGS_FILE_DATA_SYNC_ONLY` | "Data from the given file will be written from the Windows in-memory cache. Only metadata that is necessary for data retrieval will be flushed (timestamp updating will be skipped as much as possible). The underlying storage is synchronized to flush its cache." NTFS only; "not valid with volume or directory handles". |

The phrase "the underlying storage is not synchronized to flush its cache" is
the whole gap of
[issue 1015](https://github.com/Mithril-mine/libmdbx-devel/issues/1015): the
two unsynced grades drain the Windows file cache and stop at the volatile
device cache; only Flags=0 and `FLUSH_FLAGS_FILE_DATA_SYNC_ONLY` document a
storage flush. Which file systems accept which grades is documented in the
same table; the issue's traces ran on NTFS, and the code falls back to
`FlushFileBuffers()` when a grade is rejected (undocumented behaviour, see
[Known gaps](#known-gaps)).

<!-- @anchor: io-primitives-windows-caching -->
#### Handle caching flags: `FILE_FLAG_WRITE_THROUGH`, `FILE_FLAG_NO_BUFFERING`, `FILE_FLAG_OVERLAPPED`

The caching-behaviour remarks of
[CreateFileA](https://learn.microsoft.com/en-us/windows/win32/api/fileapi/nf-fileapi-createfilea)
define what a handle can promise per write:

- `FILE_FLAG_WRITE_THROUGH` alone (system caching still in effect): "the data
  is written to the system cache but is flushed to disk without delay".
- `FILE_FLAG_WRITE_THROUGH` with `FILE_FLAG_NO_BUFFERING`: "the data is
  immediately flushed to disk without going through the Windows system cache.
  The operating system also requests a write-through of the hard disk's local
  hardware cache to persistent media." — with the caveat "Not all hard disk
  hardware supports this write-through capability". The hardware-cache
  write-through is documented only for the combined case.
- "A write-through request via FILE_FLAG_WRITE_THROUGH also causes NTFS to
  flush any metadata changes ... that result from processing the request."
- `FILE_FLAG_NO_BUFFERING` — "no system caching for data reads and writes";
  "This flag does not affect hard disk caching or memory mapped files"
  ([CreateFileA](https://learn.microsoft.com/en-us/windows/win32/api/fileapi/nf-fileapi-createfilea)).
- With `FILE_FLAG_NO_BUFFERING` combined with `FILE_FLAG_OVERLAPPED` the flags
  "give maximum asynchronous performance"; even then "the file metadata may
  still be cached ... To ensure that the metadata is flushed to disk, use the
  FlushFileBuffers function."

Whether the documented "write-through of the hard disk's local hardware cache"
actually reaches an NVMe device as a flush or an FUA write is a measured
question, not a documented one: on the host of the issue's trace it did not —
see the device-level trace below (`@anchor:io-measurements-device-trace`, this
document).

<!-- @anchor: io-primitives-windows-lazywriter -->
#### What the cache manager does on its own

File data by default sits in a write-back cache: "File data in the system file
cache is written to the disk at intervals determined by the operating system",
the policy is called lazy writing, and "a sudden system failure (such as a
loss of power to the computer) will happen before the flush. In the latter
instance, the cached data will be lost."
([File Caching](https://learn.microsoft.com/en-us/windows/win32/fileio/file-caching))
Two more sentences of the same page matter for the engine: "File system
metadata is always cached. Therefore, to store any metadata changes to disk,
the file must either be flushed or be opened with FILE_FLAG_WRITE_THROUGH";
and a `FILE_ATTRIBUTE_TEMPORARY` file is kept in cache "if sufficient cache
memory is available" — the system may avoid writing it at all. An OS crash
without power loss stays safe for flushed-but-unsynced grades because the data
has already left the file cache — this distinction (file cache drained, device
cache not) is exactly the one the issue's incident exploits.

<!-- @anchor: io-primitives-macos -->
### macOS and iOS

<!-- @anchor: io-primitives-macos-fsync-fullfsync -->
#### `fsync()` and `F_FULLFSYNC`

The Darwin `fsync(2)` man page is unusually honest about the device level:
"while fsync() will flush all data from the host to the drive (i.e. the
'permanent storage device'), the drive itself may not physically write the
data to the platters for quite some time and it may be written in an
out-of-order sequence", and "if the drive loses power or the OS crashes, the
application may find that only some or none of their data was written"
([fsync(2), Apple](https://developer.apple.com/library/archive/documentation/System/Conceptual/ManPages_iPhoneOS/man2/fsync.2.html)).

For the stronger guarantee the same page points at the fcntl: "The
F_FULLFSYNC fcntl asks the drive to flush all buffered data to permanent
storage. Applications, such as databases, that require a strict ordering of
writes should use F_FULLFSYNC to ensure that their data is written in the
order they expect." The header confirms the verbs:
`F_FULLFSYNC` (51) is "fsync + ask the drive to flush to the media",
`F_BARRIERFSYNC` (85) is "fsync + issue barrier to drive", `F_NOCACHE` (48)
is "turn data caching off/on for this fd"
([xnu `bsd/sys/fcntl.h`](https://raw.githubusercontent.com/apple-oss-distributions/xnu/main/bsd/sys/fcntl.h),
the archived [fcntl(2)](https://developer.apple.com/library/archive/documentation/System/Conceptual/ManPages_iPhoneOS/man2/fcntl.2.html)
documents `F_FULLFSYNC`, `F_NOCACHE` and `F_PREALLOCATE` but predates
`F_BARRIERFSYNC`). libmdbx uses `F_FULLFSYNC` for `MDBX_SYNC_IODQ` requests
on Apple under the `MDBX_OSX_WANNA_DURABILITY` build option
(`src/options.h`, `src/osal/posix/osal-file.c`).

<!-- @anchor: io-primitives-macos-msync -->
#### `msync()` and the mapped path

macOS `msync` keeps the POSIX `MS_SYNC`/`MS_ASYNC` distinction — the Darwin
man pages document `MS_SYNC` as a synchronous wait and `MS_ASYNC` as a
scheduled update (the archived Darwin man pages are the citable copy; the
FreeBSD `msync(2)` wording, "MS_SYNC Perform synchronous writes", is the
closest fetched primary source —
[FreeBSD msync(2)](https://man.freebsd.org/cgi/man.cgi?query=msync&sektion=2)).
Unlike Linux, `MS_ASYNC` on XNU is *not* documented as a no-op; whether it
pushes dirty pages to the device on Apple silicon is not confirmed by a
primary source in this document (see [Known gaps](#known-gaps)).

<!-- @anchor: io-primitives-other -->
### FreeBSD, other BSDs, Solaris, AIX, Android, Wine

- FreeBSD: `fsync()` "causes all modified data and attributes of the file
  referenced by the file descriptor fd to be moved to a permanent storage
  device", and `fdatasync()` "causes all modified data of fd to be moved to a
  permanent storage device" without the attribute guarantee
  ([FreeBSD fsync(2)](https://man.freebsd.org/cgi/man.cgi?query=fsync&sektion=2)).
  The libmdbx POSIX layer therefore behaves on FreeBSD as on other POSIX
  systems. NetBSD/OpenBSD/DragonFly keep the same POSIX vocabulary, but their
  man pages were not fetched for this document (see
  [Known gaps](#known-gaps)).
- Solaris and AIX: the Oracle and IBM online pages for `fsync(2)` were not
  reachable while writing; their semantics are not confirmed here — see
  [Known gaps](#known-gaps).
- Android: bionic is a libc over the Linux kernel, and libmdbx's Android
  builds use the POSIX leg; the bionic source file implementing `fsync` was
  not reachable during this writing, so the claim is not confirmed by a
  primary source here (see [Known gaps](#known-gaps)).
- Wine: a Windows program under Wine gets `NtFlushBuffersFileEx()`, but the
  implementation **ignores the flags** — `FIXME( "flags 0x%08x ignored\n",
  flags )` — and calls `fsync(fd)` for regular files
  ([Wine `dlls/ntdll/unix/file.c`](https://raw.githubusercontent.com/wine-mirror/wine/master/dlls/ntdll/unix/file.c)).
  So every grade, data-only included, maps to a full POSIX `fsync()` barrier:
  Wine is *stronger* than native Windows for the unsynced grades.

<!-- @anchor: io-device-path -->
## From the OS to the medium

Below the OS sit the bus and the device. This section is what "flush" turns
into as a device command, per the specifications; the volatile-cache semantics
are what makes the difference between "pushed out of the OS" and "will survive
power loss".

<!-- @anchor: io-device-path-nvme -->
### NVMe: Flush, FUA, the volatile write cache

The NVMe Flush command "is used to request that the contents of volatile
write cache be made non-volatile"; if a volatile write cache is enabled, the
Flush "shall commit data and metadata associated with the specified
namespace(s) to non-volatile storage medium", it "applies to all commands for
the specified namespace(s) completed by the controller prior to the submission
of the Flush command", and the controller "may also flush additional data
and/or metadata from any namespace". When there is no volatile write cache, or
it is disabled, "Flush commands shall have no effect" and complete
successfully
([NVM Express Base Specification rev. 2.0e](https://nvmexpress.org/wp-content/uploads/NVM-Express-Base-Specification-2.0e-2024.07.29-Ratified.pdf),
section 7.1; the specification family is listed at
[nvmexpress.org](https://nvmexpress.org/specification/nvm-express-base-specification/)).
Flush is a *barrier for everything completed before it* — precisely the
ordering property an engine commit needs between its data pages and its meta
page.

The volatile write cache is advertised per controller: "Bit 0 if set to '1'
indicates that a volatile write cache is present", and the host enables or
disables it with Set Features — "Volatile Write Cache (Feature Identifier
06h)" ([Base Specification 2.0e](https://nvmexpress.org/wp-content/uploads/NVM-Express-Base-Specification-2.0e-2024.07.29-Ratified.pdf),
Identify Controller `VWC` field and section 5.27.1.4).

The Write command carries Force Unit Access: "Force Unit Access (FUA): If set
to '1', then the controller shall write the data, and metadata, if any, to
non-volatile media before indicating command completion. There is no implied
ordering with other commands."
([NVM Express Base Specification rev. 1.4c](https://nvmexpress.org/wp-content/uploads/NVM-Express-1_4c-2021.06.28-Ratified.pdf),
Write command `CDW12`). Note the second sentence: FUA makes *one write*
durable but orders nothing — a barrier between two writes still needs a Flush
between them. The same 1.4c text defines the honest power-loss semantics of a
write cache: after a completed write, reads return the new data, *unless* the
controller has a volatile write cache, it is enabled, the write carried no
FUA, no flush for that namespace completed before shutdown, and the shutdown
itself did not follow the normal or abrupt shutdown procedure — in words: what
a completed write means depends on power.

Deallocation of unused blocks (the `Unmap`/trim path) is the Dataset
Management command; the 2.0e base specification refers it to the NVM Command
Set specification ("Dataset Management command ... to deallocate logical
blocks"). It is a hint about ranges, not a durability operation; its exact
semantics live outside the base specification (see
[Known gaps](#known-gaps)).

<!-- @anchor: io-device-path-sata-ata -->
### SATA/ATA: FLUSH CACHE EXT and the write-cache feature bits

The ATA command is blunt about completion semantics
([ACS-3 working draft, T13/2161-D rev. 5, section 7.11](https://people.freebsd.org/~imp/asiabsdcon2015/works/d2161r5-ATAATAPI_Command_Set_-_3.pdf)):

> The FLUSH CACHE EXT command requests the device to flush the volatile write
> cache. If there is data in the volatile write cache, that data shall be
> written to the non-volatile media. This command shall not indicate
> completion until the data is flushed to the non-volatile media or an error
> occurs. If the volatile write cache is disabled or no volatile write cache
> is present, the device shall indicate command completion without error.

with the warning that it "may take longer than 30 seconds to complete". The
volatile write cache itself is enabled/disabled by the SET FEATURES
"Volatile Write Cache" subcommand, its state visible in IDENTIFY DEVICE word
85 (same document, sections 7.45.7 and A.11).

<!-- @anchor: io-device-path-scsi -->
### SCSI/SBC: SYNCHRONIZE CACHE (10)

The SCSI counterpart "requests that the device server ensure that the
specified logical blocks have their most recent data values recorded in
non-volatile cache and/or on the medium, based on the SYNC_NV bit", and — the
difference a flush cannot paper over — "Logical blocks may or may not be
removed from volatile cache and non-volatile cache as a result of the
synchronize cache operation"
([SBC-3 working draft, T10/1799-D rev. 25, section 5.24](http://www.13thmonkey.org/documentation/SCSI/sbc3r25.pdf)).
On Windows the translation of this command is documented to be the NVMe
Flush: `Synchronize Cache (10)` → `Flush`
([StorNVMe SCSI translation support](https://learn.microsoft.com/en-us/windows-hardware/drivers/storage/stornvme-scsi-translation-support)),
the same page translating `Write (10)`/`Write (16)` to a plain NVMe `Write`
with no statement about FUA.

<!-- @anchor: io-device-path-volatile-cache -->
### Volatile write caches, power loss, and the layers in between

The kernel document names the problem class: devices "come with volatile write
back caches", and such a device "signals I/O completion to the operating
system before data actually has hit the non-volatile storage"
([writeback_cache_control.html](https://docs.kernel.org/block/writeback_cache_control.html)).
Everything between the file system and the platters — the drive's DRAM cache,
a RAID controller's cache, a USB-SATA bridge, an SD/eMMC controller, a
hypervisor's emulated device — may hold, reorder or lose completed writes when
power disappears, unless a flush command or an FUA write stands between them;
the NVMe read-after-write exception quoted above is the specification-level
form of the same fact. The issue's incident is this class, not a hypothetical:
after the granular-flush change a Windows `MDBX_NOMETASYNC` commit left the
commit's data pages and its steady meta page in the device's volatile cache at
the same moment, with no command between them
([issue 1015](https://github.com/Mithril-mine/libmdbx-devel/issues/1015)).

FUA and virtualization: the issue's trace on an NVMe device with FUA
advertised saw **no FUA on any write** from any Windows handle or flush grade
— the flag vanished somewhere below the file system, on both NTFS and FAT32,
while an explicit Flush command did reach the device. What a virtualized or
bridged device does with flush and FUA is a per-stack measurement, not a
property one may assume (see [Known gaps](#known-gaps) for what this document
could not confirm). SMR/QLC rewrites and drive-internal garbage collection
change latencies, not the documented flush semantics above.

<!-- @anchor: io-monitoring -->
## Monitoring I/O at each level

Three levels, three tool families: the syscall a process made (the engine's
level), the block I/O the kernel issued (the OS level), and the command that
reached the device (the medium level). The device level is the only one that
shows what issue 1015 is about.

<!-- @anchor: io-monitoring-linux -->
### Linux

Syscall level — which flushes the engine issues, and their cost:

```sh
strace -f -c -e trace=fsync,fdatasync,msync,sync_file_range,syncfs -p <PID>   # counts per call
strace -f -e trace=fsync,fdatasync,msync,sync_file_range,syncfs -T <command>  # every call with duration
```

(`strace` options `-e trace=`, `-c`, `-f`, `-p` per
[strace(1)](https://manpages.ubuntu.com/manpages/jammy/en/man1/strace.1.html).)

Block level — flush and FUA requests issued to a disk, several independent
ways:

```sh
blktrace -d /dev/sda -o run -w 30          # capture the block events of one device
blkparse -i run                            # decode them (see blkparse(1))
iostat -x 1                                # per-device utilisation and latencies
grep . /proc/diskstats                     # fields 16/17: flush requests completed, ms spent flushing
```

(`blktrace` usage `blktrace -d dev [ -o output ] [ -w time ]` per
[blktrace(8)](https://manpages.ubuntu.com/manpages/jammy/en/man8/blktrace.8.html);
flush fields per
[the kernel's iostats document](https://docs.kernel.org/admin-guide/iostats.html),
which also notes "Block layer combines flush requests and executes at most one
at a time".) For ad-hoc counting of flush-type requests, a `bpftrace` one-liner
over the block tracepoints is the flexible form; the tracepoint set is browsable
per kernel under `/sys/kernel/tracing/events/block` (the
[bpftrace reference guide](https://github.com/bpftrace/bpftrace/blob/master/docs/reference_guide.md)
is the language reference).

Device level — what the drive reports and accepts:

```sh
hdparm -W /dev/sda                         # volatile write cache state (get/set), hdparm(8)
nvme get-feature /dev/nvme0 --feature-id=0x06   # Volatile Write Cache feature, nvme-get-feature(1)
smartctl -a /dev/sda                       # SMART/log pages, smartmontools
```

(`-W` is documented as "Get/set the IDE/SATA drive's write-caching feature" in
[hdparm(8)](https://manpages.ubuntu.com/manpages/jammy/en/man8/hdparm.8.html);
`get-feature` usage per
[nvme-get-feature(1)](https://manpages.ubuntu.com/manpages/jammy/en/man1/nvme-get-feature.1.html),
feature 06h per the NVMe specification above;
[smartmontools](https://www.smartmontools.org) reads the drive's own logs.)
Whether a barrier reaches the medium, though, is only proven by tracing the
device commands — the kernel-level counters of `/proc/diskstats` and the
`REQ_PREFLUSH`/`REQ_FUA` accounting inside `blktrace` output are the two
mechanical ways on Linux.

<!-- @anchor: io-monitoring-windows -->
### Windows

Syscall and file level — which flush grade the process issues:

- `NtFlushBuffersFileEx` can be counted and its `Flags` argument read with
  debugger breakpoints; the issue used hardware execute breakpoints on
  `ntdll!NtFlushBuffersFileEx`, `ntdll!NtFlushBuffersFile` and
  `FlushFileBuffers()` — the full recipe is below
  (`@anchor:io-measurements-call-counting`, this document). The `bp`/`bu`/`bm`
  breakpoint commands are the documented entry point
  ([WinDbg: Setting a Breakpoint](https://learn.microsoft.com/en-us/windows-hardware/drivers/debugger/bp--bu--bm--set-breakpoint-)).
- [Process Monitor](https://learn.microsoft.com/en-us/sysinternals/downloads/procmon)
  shows the file-level events of a process; the `Flags` breakdown of a flush
  call is the debugger method above.

Block and device level — flush and FUA as seen by the kernel and the adapter:

- ETW with the kernel disk provider and the StorPort provider is how the
  issue's trace saw NVMe opcodes and `CDW12` per command: opcode 0 = Flush,
  bit 30 of `CDW12` = FUA. The recorder is WPR (`wpr -start <profile>
  -filemode`, `wpr -stop <file>.etl`; list the built-in profiles with
  `wpr -profiles` — [WPR command-line options](https://learn.microsoft.com/en-us/windows-hardware/test/wpt/wpr-command-line-options)),
  the analysis tool is WPA; the provider names used in the issue's trace are
  recorded in the trace recipe below (`@anchor:io-measurements-device-trace`,
  this document).
- Performance counters:
  `Get-Counter -Counter "\PhysicalDisk(_Total)\Current Disk Queue Length"
  -SampleInterval 1` and the whole `\PhysicalDisk` counter set (paths
  listable with `Get-Counter -ListSet PhysicalDisk`, per
  [Get-Counter](https://learn.microsoft.com/en-us/powershell/module/microsoft.powershell.diagnostics/get-counter)).
- [diskspd](https://github.com/microsoft/diskspd) is Microsoft's storage load
  generator for controlled experiments (repository README).

<!-- @anchor: io-monitoring-macos -->
### macOS and other systems

`fs_usage` and the Instruments I/O templates are the standard syscall-level
observers on macOS, `iostat`/`gstat` the usual block-level ones on the BSDs;
fio runs on macOS with the caveat that its `fdatasync` "falls back to using
fsync(2)" there ([fio(1)](https://raw.githubusercontent.com/axboe/fio/master/fio.1)).
This document did not fetch an online primary source for the macOS/BSD tool
man pages — the commands are named so an engineer on that platform can open
the local man pages (see [Known gaps](#known-gaps)).

<!-- @anchor: io-measurements -->
## Measurement methodology

Everything in this section's first half is the reporter's method from
[issue 1015](https://github.com/Mithril-mine/libmdbx-devel/issues/1015) — the
workloads, the numbers and the limitations are quoted from there; the second
half is the Linux and macOS analogue of each measurement. The common rule for
all of them: measure a *fixed* workload, take the difference between a run
with N events and a run with N-1 of them where noise dominates, and repeat in
passes to see the spread before trusting any single number.

<!-- @anchor: io-measurements-call-counting -->
### Counting flush calls per commit (Windows, native)

The question: does mode X actually issue a flush call that reaches the
storage, per commit?

1. Build a fixed workload: fixed geometry (the issue used 64 MiB), 20,000
   records, a forced `mdbx_env_sync_ex()`, then 50 commits of 300 updates
   each.
2. Attach WinDbg and set hardware execute breakpoints on
   `ntdll!NtFlushBuffersFileEx`, `ntdll!NtFlushBuffersFile` and
   `FlushFileBuffers()`. For `NtFlushBuffersFileEx`, condition the breakpoint
   on the `Flags` argument so each grade gets its own counter (the
   `bp`/`bu`/`bm` family is the documented entry point —
   [WinDbg breakpoints](https://learn.microsoft.com/en-us/windows-hardware/drivers/debugger/bp--bu--bm--set-breakpoint-)).
3. Self-test the counters first: issue one call of each kind from the same
   program before the workload and check that exactly those counters moved —
   this is the reporter's check that the breakpoint set observes what it
   claims to observe.
4. Run the workload and read the counters. The issue's result table on the
   pre-change build was 50 `FlushFileBuffers()` per 50 `MDBX_NOMETASYNC`
   commits; on the post-change build, 50 calls with
   `Flags=FLUSH_FLAGS_FILE_DATA_ONLY` and none that flushes the storage; the
   `MDBX_SYNC_DURABLE` build made none (write-through handles).
5. The Linux analogue is the same count with strace over the commit loop:

```sh
strace -f -c -e trace=fsync,fdatasync,sync_file_range,msync -p <PID> &
# ... run the commit workload ...
```

or, per-call with timestamps, drop `-c` and add `-T`. A `bpftrace` counter
over the syscall tracepoints gives the same numbers with less overhead.

<!-- @anchor: io-measurements-flush-cost -->
### The cost of each flush grade

The question: what does one call of each grade cost on this volume?

- Workload (the reporter's): one 4 KiB write into a preallocated file, then
  the flush under test; 1000 rounds, two passes; report both passes, not the
  average of one.
- The issue's numbers on Windows 11/NTFS/NVMe (Intel Core i7-8705G,
  SSDPEKNW020T8): `FLUSH_FLAGS_FILE_DATA_ONLY` 81–82 µs,
  `FLUSH_FLAGS_NO_SYNC` 120–123 µs, `FLUSH_FLAGS_FILE_DATA_SYNC_ONLY`
  574–616 µs, `FlushFileBuffers()` 643–662 µs — i.e. about 40 µs of file
  metadata and about 500 µs of storage flush on that host.
- fio makes the same measurement portable, with its own options verified from
  the man page: a write job with `fdatasync=1` per write, or `fsync=1`, or
  `sync_file_range=<op>:<N>`, or `barrier=<N>` for a barrier every N-th write
  ([fio(1)](https://raw.githubusercontent.com/axboe/fio/master/fio.1)).
  Mind the platform holes fio documents: on Windows, DragonFlyBSD and macOS
  `fdatasync` "falls back to using fsync(2)" — so the fio `fdatasync` grade
  is *not* the Windows data-only grade; the Windows grades need the native
  loop above.
- The Linux one-liner equivalent of the reporter's loop, when a purpose-built
  probe is not at hand, is a small C program doing
  `pwrite(); fdatasync();` N times against a preallocated file, timed per
  call — the strace `-T` variant above gives a first look without writing one.

<!-- @anchor: io-measurements-commit-profile -->
### The commit profile of a mode

The question: what does one commit of mode X issue (writes, flushes, FUA) at
the three levels?

The reporter's difference method avoids measuring setup noise: run the whole
program once with a single commit and once with 201 commits of the same size,
and take the per-command difference of every counter (ETW device commands on
Windows, `strace -c` syscalls and `/proc/diskstats` flush fields on Linux).
Applied to the issue's host it produced the trace tables quoted in
[the device-level trace](#measurements-device-trace): pre-change
`MDBX_SYNC_DURABLE` commits sent writes but zero Flush commands; post-change
`MDBX_NOMETASYNC` sent zero Flush commands — both at every handle mode
shared/exclusive/`MDBX_WRITEMAP`.

<!-- @anchor: io-measurements-lost-write-images -->
### The composed-images lost-write test

The question: when the medium keeps only part of a commit, what does the
engine do at the next open?

The reporter's method composes file images instead of cutting power (which a
host cannot do repeatably): take the final database file, build (a) the
control image unchanged, (b) an image with only the three meta pages of the
final state (all data of the 50 commits dropped), (c) an image with the data
pages of the last commit dropped, then open each read-only and run a full
cursor walk, recording the open status, the steady txn, the record count and
any error. On the issue's host, images (b) and (c) opened with
`MDBX_SUCCESS`, reported the *steady* meta of the last commit and walked 1 and
907 of 20,000 records — no error, silent loss; the volatile write cache may
leave either image after a power loss when no storage flush separated meta
from data.

The Linux analogue is the same composition: build the images by writing the
final file, then produce the degraded variants by zeroing the byte ranges of
the data pages (the page offsets come from the fixed geometry and the meta
layout; a small script over `dd`/`punch hole` per range works), and run the
same read-only cursor walk. What the *medium* would really keep after a power
loss is a device property — the composed image is a model of one possible
outcome, which is exactly how the reporter framed it ("I did not reproduce a
real power loss" — the volatile-cache assumption is stated, not measured).

<!-- @anchor: io-measurements-device-trace -->
### The device-level trace: which commands reach the medium

The decisive measurement — does a flush *command* reach the device, and does
any write carry FUA?

- Windows: record ETW with the kernel disk provider plus the
  `Microsoft-Windows-StorPort` provider, where `stornvme` logs each NVMe
  command with its opcode and `CDW12` (opcode 0 = Flush, bit 30 of `CDW12` =
  FUA). Record with WPR (`wpr -start <profile> -filemode`, list profiles with
  `wpr -profiles`; [WPR command-line options](https://learn.microsoft.com/en-us/windows-hardware/test/wpt/wpr-command-line-options)),
  decode in WPA. Calibrate the trace first: the reporter's positive control
  was a `READ(10)` with the FUA bit through SCSI pass-through, which showed
  up with `CDW12 = 0x40000000`, and the same read without the bit showed
  `CDW12 = 0`. The issue's results on that host: `Flags=1` and `Flags=2`
  sent the data writes and **no Flush command, no FUA**; `Flags=4`,
  `Flags=0` and `FlushFileBuffers()` each sent one Flush per call (median
  device time 485 µs); every write-through handle variant (`FILE_FLAG_WRITE_THROUGH`,
  with/without `FILE_FLAG_NO_BUFFERING`, with/without `FILE_FLAG_OVERLAPPED`)
  sent plain writes — no Flush, no FUA, on NTFS and FAT32 alike.
- Linux: the same question in one line per level — strace for the syscall,
  `blktrace`/`blkparse` for the block requests (flush and FUA are visible
  request properties), `/proc/diskstats` fields 16–17 for flush counts, and
  the NVMe device's own view via `nvme get-feature --feature-id=0x06` for the
  cache state. A `bpftrace` over `block`/`nvme`/`scsi` tracepoints joins the
  three levels into one timeline.
- macOS: the same question has no documented kernel-trace answer in this
  document; `fs_usage` covers the syscall level only (see
  [Known gaps](#known-gaps)).

What the trace still does not tell: what the device *keeps* across a power
loss. That needs the power-cut experiment, which the issue explicitly did not
run; the volatile-cache assumption is documented device behaviour
([writeback_cache_control.html](https://docs.kernel.org/block/writeback_cache_control.html),
[NVMe 1.4c](https://nvmexpress.org/wp-content/uploads/NVM-Express-1_4c-2021.06.28-Ratified.pdf))
until measured on the concrete drive.

<!-- @anchor: io-mode-mapping -->
## Flush modes mapped to primitives

The tables below are read from the current code (`master`, see the files in
[src/osal](../../src/osal)); the planned rework of
[The planned vocabulary](#io-engine-flush-model-planned) will re-pin them.

<!-- @anchor: io-mode-mapping-current -->
### Current mapping, by sync request

| Request (`osal_syncmode_bits`) | Linux (`posix/osal-file.c`) | Windows (`windows/osal-file.c`) | What reaches the medium |
|---|---|---|---|
| `SYNC_NONE`, `SYNC_KICK` | nothing (return success) | nothing (`mode_bits < MDBX_SYNC_DATA`) | nothing is requested |
| `SYNC_DATA` (no `SIZE`, no `IODQ`) | `fdatasync()` (under `_POSIX_SYNCHRONIZED_IO`) | `FLUSH_FLAGS_FILE_DATA_ONLY` | Linux: documented storage flush; Windows: file-cache drain only, "the underlying storage is not synchronized" |
| `SYNC_SIZE` (no `IODQ`) | on Linux ≥ 3.6: nothing (source `ASSERT`); otherwise `fsync()` | `FLUSH_FLAGS_NO_SYNC` | Linux: storage flush via `fdatasync` history, per the source comment; Windows: data+metadata drain, no storage flush |
| any with `SYNC_IODQ` (incl. `DATA\|SIZE\|IODQ`) | `fsync()` | `FLUSH_FLAGS_FILE_DATA_SYNC_ONLY` (full set falls through to `FlushFileBuffers()`) | Linux and Windows: documented storage flush |
| rejected grade / no `NtFlushBuffersFileEx` | — | `FlushFileBuffers()` fallback | documented storage flush |
| macOS, `SYNC_IODQ` under `MDBX_OSX_WANNA_DURABILITY` | `fcntl(F_FULLFSYNC)` | — | drive flush to media |
| mmap: no `SYNC_DATA` | `msync(MS_ASYNC)` (Linux: a no-op since 2.6.19) | `FlushViewOfFile()` + `osal_fsync()` | scheduled writeback only |
| mmap: `SYNC_DATA` | `msync(MS_SYNC)` (+ `fsync()` with `SYNC_SIZE`) | `FlushViewOfFile()` + `osal_fsync()` | file-cache flush; storage only if the mode asks for it |

Per-mode, on the host the issue measured (Windows 11, NVMe with a volatile
write cache): a `MDBX_SYNC_DURABLE` commit issued write-through writes and
**no** Flush command and **no** FUA — the three writes of the commit were
still in the device's volatile cache when the commit returned; a
`MDBX_NOMETASYNC` commit before the granular-flush change issued one
`FlushFileBuffers()` per commit, after it issued only `Flags=1` drains
([issue 1015](https://github.com/Mithril-mine/libmdbx-devel/issues/1015),
device-level trace). That is the empirical content of the table above.

<!-- @anchor: io-mode-mapping-planned -->
### The planned model, in one table

The issue's rework maps each new request to the strongest primitive the
platform documents for it; the shape, per the discussion (the definitive
wording lands with the rework):

| Request | Linux | Windows |
|---|---|---|
| kick (start writeback, device queue untouched) | `sync_file_range(WRITE)` | no-op for a file handle |
| kick + wait | `sync_file_range(WRITE \| WAIT_AFTER)` | `FLUSH_FLAGS_FILE_DATA_ONLY` |
| barrier (write ordering, no durability claim) | `fdatasync()` | a storage flush (`FLUSH_FLAGS_FILE_DATA_SYNC_ONLY`, or `FlushFileBuffers()`) |
| data durability | `fdatasync()` | `FLUSH_FLAGS_FILE_DATA_SYNC_ONLY` |
| data + file size | `fdatasync()` (kernel ≥ 3.6), else `fsync()` | `FLUSH_FLAGS_FILE_DATA_SYNC_ONLY` |
| full durability (data + all metadata) | `fsync()` | `FlushFileBuffers()` |
| nowait on a blocking-only operation | `MDBX_ENOSYS` | `MDBX_ENOSYS` |

On macOS the durability grades additionally issue `F_FULLFSYNC` under
`MDBX_OSX_WANNA_DURABILITY`, as today. What each row guarantees at the medium
follows from [Platform primitives](#platform-primitives): the barrier rows are
documented storage flushes on both platforms; the kick rows never claim one;
and Wine, which ignores the Windows flags entirely, turns every Windows row
into the POSIX `fsync()` of its host.

<!-- @anchor: io-primary-sources -->
## Primary sources

<!-- @anchor: io-primary-sources-list -->
### Sources opened and verified while writing

All URLs below were opened (HTTP fetch) during the writing of this document,
2026-12-19. Quotes in the text come from these.

Linux:

- [fsync(2)](https://man7.org/linux/man-pages/man2/fsync.2.html) — fsync/fdatasync semantics, disk-cache sentence.
- [msync(2)](https://man7.org/linux/man-pages/man2/msync.2.html) — MS_SYNC/MS_ASYNC, the 2.6.19 no-op note.
- [sync_file_range(2)](https://man7.org/linux/man-pages/man2/sync_file_range.2.html) — the danger and no-device-flush warning, CoW note.
- [open(2)](https://man7.org/linux/man-pages/man2/open.2.html) — O_SYNC/O_DSYNC/O_DIRECT.
- [sync(2)](https://man7.org/linux/man-pages/man2/sync.2.html) — syncfs and the Linux guarantees sentence.
- [io_uring_enter(2)](https://man7.org/linux/man-pages/man2/io_uring_enter.2.html) — IORING_OP_FSYNC, IORING_FSYNC_DATASYNC.
- [Write cache control](https://docs.kernel.org/block/writeback_cache_control.html) — REQ_PREFLUSH/REQ_FUA definitions.
- [I/O statistics](https://docs.kernel.org/admin-guide/iostats.html) — `/proc/diskstats` fields incl. flush.
- [ext4 journal](https://docs.kernel.org/filesystems/ext4/journal.html) — data=ordered default.

Windows:

- [NtFlushBuffersFileEx](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/ntifs/nf-ntifs-ntflushbuffersfileex) — the Flags table.
- [FlushFileBuffers](https://learn.microsoft.com/en-us/windows/win32/api/fileapi/nf-fileapi-flushfilebuffers) — full flush, volume handle.
- [CreateFileA](https://learn.microsoft.com/en-us/windows/win32/api/fileapi/nf-fileapi-createfilea) — caching behaviour, WRITE_THROUGH/NO_BUFFERING.
- [File Caching](https://learn.microsoft.com/en-us/windows/win32/fileio/file-caching) — lazy writer, metadata always cached.
- [StorNVMe SCSI translation](https://learn.microsoft.com/en-us/windows-hardware/drivers/storage/stornvme-scsi-translation-support) — Synchronize Cache → Flush.
- [WPR command-line options](https://learn.microsoft.com/en-us/windows-hardware/test/wpt/wpr-command-line-options), [WinDbg breakpoints](https://learn.microsoft.com/en-us/windows-hardware/drivers/debugger/bp--bu--bm--set-breakpoint-), [Process Monitor](https://learn.microsoft.com/en-us/sysinternals/downloads/procmon), [Get-Counter](https://learn.microsoft.com/en-us/powershell/module/microsoft.powershell.diagnostics/get-counter) — tooling.

macOS:

- [fsync(2), Apple archive](https://developer.apple.com/library/archive/documentation/System/Conceptual/ManPages_iPhoneOS/man2/fsync.2.html) — drive-cache warning, F_FULLFSYNC paragraph.
- [fcntl(2), Apple archive](https://developer.apple.com/library/archive/documentation/System/Conceptual/ManPages_iPhoneOS/man2/fcntl.2.html) — F_FULLFSYNC/F_NOCACHE/F_PREALLOCATE.
- [xnu `bsd/sys/fcntl.h`](https://raw.githubusercontent.com/apple-oss-distributions/xnu/main/bsd/sys/fcntl.h) — F_FULLFSYNC/F_BARRIERFSYNC/F_NOCACHE verbs.

Other platforms:

- [FreeBSD fsync(2)](https://man.freebsd.org/cgi/man.cgi?query=fsync&sektion=2), [FreeBSD msync(2)](https://man.freebsd.org/cgi/man.cgi?query=msync&sektion=2).
- [Wine `dlls/ntdll/unix/file.c`](https://raw.githubusercontent.com/wine-mirror/wine/master/dlls/ntdll/unix/file.c) — NtFlushBuffersFileEx ignores flags, calls fsync.

Device specifications (PDF, fetched and searched):

- [NVM Express Base Specification rev. 2.0e](https://nvmexpress.org/wp-content/uploads/NVM-Express-Base-Specification-2.0e-2024.07.29-Ratified.pdf) — Flush (7.1), VWC, Feature 06h; listed at [nvmexpress.org](https://nvmexpress.org/specification/nvm-express-base-specification/).
- [NVM Express Base Specification rev. 1.4c](https://nvmexpress.org/wp-content/uploads/NVM-Express-1_4c-2021.06.28-Ratified.pdf) — Write FUA, read-after-write exception.
- [ATA/ATAPI Command Set-3 draft (T13/2161-D r5)](https://people.freebsd.org/~imp/asiabsdcon2015/works/d2161r5-ATAATAPI_Command_Set_-_3.pdf) — FLUSH CACHE EXT (7.11), write-cache feature bits.
- [SCSI Block Commands-3 draft (T10/1799-D r25)](http://www.13thmonkey.org/documentation/SCSI/sbc3r25.pdf) — SYNCHRONIZE CACHE (10) (5.24).

Tools:

- [strace(1)](https://manpages.ubuntu.com/manpages/jammy/en/man1/strace.1.html), [blktrace(8)](https://manpages.ubuntu.com/manpages/jammy/en/man8/blktrace.8.html), [iostat(1)](https://manpages.ubuntu.com/manpages/jammy/en/man1/iostat.1.html), [hdparm(8)](https://manpages.ubuntu.com/manpages/jammy/en/man8/hdparm.8.html), [nvme-get-feature(1)](https://manpages.ubuntu.com/manpages/jammy/en/man1/nvme-get-feature.1.html), [fio(1)](https://raw.githubusercontent.com/axboe/fio/master/fio.1), [diskspd](https://github.com/microsoft/diskspd), [nvme-cli](https://github.com/linux-nvme/nvme-cli), [smartmontools](https://www.smartmontools.org), [bpftrace reference](https://github.com/bpftrace/bpftrace/blob/master/docs/reference_guide.md).

The measurements, numbers and trace methods attributed to the issue come from
[issue 1015](https://github.com/Mithril-mine/libmdbx-devel/issues/1015) (its
body and all six comments, read via the GitHub API while writing).

<!-- @anchor: io-known-gaps -->
## Known gaps

What this document could not confirm against a primary source, stated per the
documentation rules (§10 of [AGENTS.md](../../AGENTS.md)):

- **The kernel-3.6 claim for `fdatasync()` and file size** comes from the
  libmdbx source comment and `ASSERT` in `src/osal/posix/osal-file.c`; the
  fetched [fsync(2)](https://man7.org/linux/man-pages/man2/fsync.2.html) does
  not carry a kernel version. The underlying ext4 kernel change was not
  located in the kernel git while writing.
- **`F_BARRIERFSYNC` availability** (which macOS/iOS releases accept it) —
  only the XNU header constant was verified; no Apple page stating version
  availability was fetched.
- **Apple `MS_ASYNC` behaviour on XNU** — whether `msync(MS_ASYNC)` pushes
  dirty pages toward the device is not documented in any fetched source.
- **APFS-specific flush behaviour** (what an APFS flush does on Apple SSD/NVMe
  below the OS) — no primary source fetched.
- **NetBSD/OpenBSD/DragonFly `fsync`/`msync` man pages** — not fetched; the
  POSIX vocabulary is assumed from the fetched FreeBSD pages.
- **Solaris and AIX `fsync`/`fdatasync` semantics** — the Oracle and IBM doc
  pages were unreachable (404) while writing; nothing is claimed.
- **Android bionic internals** — the bionic source file for `fsync` was not
  reachable at the paths tried; bionic-over-Linux is unverified here.
- **The Windows granular-grade rejection behaviour** — which systems reject
  which `NtFlushBuffersFileEx` flags and with what status (the code's
  fallback path) is undocumented in the fetched source; the code comment says
  so too.
- **ReFS/exFAT durability specifics** beyond the per-flag support table of
  the [NtFlushBuffersFileEx](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/ntifs/nf-ntifs-ntflushbuffersfileex)
  page (volume flush, journal semantics) — not fetched.
- **Where FUA is dropped on the issue's Windows/NVMe stack** — measured as
  absent, cause unknown below the file system; no Microsoft statement found
  (the issue searched and did not find one either).
- **NVMe Dataset Management full semantics** — they live in the NVM Command
  Set specification, which was not fetched; only the base-specification
  cross-reference is quoted.
- **Virtio/KVM, RAID-controller, USB-bridge and SD/eMMC flush behaviour** —
  class-level statements only (volatile write cache above); no per-stack
  primary source fetched.
- **macOS/BSD monitoring tools** (`fs_usage`, ` Instruments`, `gstat`) —
  named without an online primary source; use the local man pages.
- **libmdbx-side** — the planned `osal_flushmode` mapping is the issue
  discussion's intent, not merged code; the tables here are pinned to
  `master` as of 2026-12-19 and must be re-pinned by the rework PR.
