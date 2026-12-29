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
libmdbx POSIX `osal_fsync()` uses it for `MDBX_SYNC_DATA` under that guard, and
on Linux without it: musl has the function, but does not define the macro
([issue 1353](https://github.com/Mithril-mine/libmdbx-devel/issues/1353)). It
treats `MDBX_SYNC_SIZE` on Linux as satisfied by `fdatasync()` only
since kernel 3.6 — that kernel-version claim comes from the source comment and
`ASSERT` in `src/osal/posix/osal-file.c`, not from the man page, which carries
no kernel version (see [Known gaps](#known-gaps)). This is the documented
medium boundary on Linux: `fdatasync()` is as much of a device-barrier as the
portable API offers, which is why issue 1015 argues against moving Linux to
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
  `sync_file_range=<flags>:<N>` (the flags are `wait_before`, `write`,
  `wait_after`, issued for every N-th write operation), or
  `write_barrier=<N>` — "Make every N-th write a barrier write"
  ([fio(1)](https://raw.githubusercontent.com/axboe/fio/master/fio.1)).
  Mind the platform holes fio documents: on Windows, DragonFlyBSD and macOS
  `fdatasync` "falls back to using fsync(2)" ([fio(1)](https://raw.githubusercontent.com/axboe/fio/master/fio.1))
  — so the fio `fdatasync` grade is *not* the Windows data-only grade; the
  Windows grades need the native loop above.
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
Applied to the issue's host it produced the trace tables quoted in the
device-level trace below (`@anchor:io-measurements-device-trace`, this
document): pre-change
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
the data pages — the byte offsets follow the on-disk layout of
[src/layout-dxb.h](../../src/layout-dxb.h): the three meta pages occupy pages
0–2 and the data pages follow them, so a degraded image is a `pwrite`/`dd` of
zeroes over the data-page ranges, keeping the meta pages byte-exact — and run
the same read-only cursor walk. What the *medium* would really keep after a power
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
[src/osal](../../src/osal)); the planned rework of the planned vocabulary
above (`@anchor:io-engine-flush-model-planned`, this document) will re-pin
them.

<!-- @anchor: io-mode-mapping-current -->
### Current mapping, by sync request

| Request (`osal_syncmode_bits`) | Linux (`posix/osal-file.c`) | Windows (`windows/osal-file.c`) | What reaches the medium |
|---|---|---|---|
| `SYNC_NONE`, `SYNC_KICK` | nothing (return success) | nothing (`mode_bits < MDBX_SYNC_DATA`) | nothing is requested |
| `SYNC_DATA` (no `SIZE`, no `IODQ`) | `fdatasync()` | `FLUSH_FLAGS_FILE_DATA_ONLY` | Linux: documented storage flush; Windows: file-cache drain only, "the underlying storage is not synchronized" |
| `SYNC_SIZE` (no `IODQ`) | on Linux ≥ 3.6: nothing (source `ASSERT`); otherwise `fsync()` | `FLUSH_FLAGS_NO_SYNC` | Linux: storage flush via `fdatasync` history, per the source comment; Windows: data+metadata drain, no storage flush |
| `SYNC_DATA \| SYNC_IODQ` (steps 1–2 of a small durable commit) | `fdatasync()` — the POSIX switch is over `SYNC_DATA \| SYNC_SIZE` only, the `IODQ` bit is masked out (`src/osal/posix/osal-file.c`); Apple with the default build option replaces the whole switch with `fcntl(F_FULLFSYNC)` | `FLUSH_FLAGS_FILE_DATA_SYNC_ONLY` | Linux and Windows: documented storage flush |
| `SYNC_DATA \| SYNC_SIZE \| SYNC_IODQ` (step 1 of a growing durable commit) | `fsync()` (the `SIZE` bit selects the `fsync` leg of the same switch) | `FlushFileBuffers()` (the full-set gate, `@anchor:windows-msync-fsync-granularity`) | documented storage flush |
| rejected grade / no `NtFlushBuffersFileEx` | — | `FlushFileBuffers()` fallback | documented storage flush |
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

<!-- @anchor: io-budget -->
## Syscall and device-command budget per durability mode

This section carries everything an end-to-end test needs to assert that the
engine issues exactly the flush traffic a mode calls for: the expected
syscall sequence and counts per durability mode and per engine I/O leg, the
device-level invariants that are deterministic, the counting tools, and the
test recipe. Two code states are budgeted side by side:

- **master** — the `osal_syncmode_bits` vocabulary, the code this document's
  other sections describe;
- **flushmode** — the `enum osal_flushmode` rework as materialized on its
  branch (`fix-gh1015-flushmode`, head `b134a1c52` at the time of writing;
  not merged yet — when it lands, re-pin this section and the mapping tables
  to master).

Every number below is derived by reading the named code paths of the named
tree; the derivation path follows each table. Conditional values carry their
conditions. Nothing here is measured on a device except where the issue's
trace is cited.

<!-- @anchor: io-budget-workload -->
### Reference workload, counting conventions, assumptions

Workload **R** (the one all budgets below answer):

1. open an environment for creation with a fixed geometry (64 MiB, the
   `flush_scene::scenario_geometry()` of the regression tests), no growth at
   open;
2. 50 small write transactions, one `mdbx_put()` each — each dirties a couple
   of pages and does **not** extend the file;
3. one growing transaction that extends `first_unallocated` beyond the steady
   meta's `geometry.now`;
4. one forced `mdbx_env_sync_ex(env, force=true, nonblock=false)`;
5. close by the last process.

Counting conventions:

- a **sync call** is one syscall (or one Win32/Nt call) whose sole purpose is
  a flush request: `fdatasync`, `fsync`, `sync_file_range`, `msync`,
  `fcntl(F_FULLFSYNC)` on POSIX; `NtFlushBuffersFileEx`, `FlushFileBuffers`,
  `FlushViewOfFile` on Windows. These are exactly countable and are the
  budget's hard numbers;
- a **write call** is one data-transfer call: `pwrite`/`pwritev` on POSIX,
  `WriteFile`/`NtWriteFile` on Windows. The count per commit is a *range*
  `[1 .. dirty_pages]`: the engine batches contiguous dirty pages into one
  iovec through its io-ring abstraction (`iov_write()`, `src/page-iov.c`),
  so the exact number depends on page contiguity, not on the mode;
- a **meta write** is the `pwrite` pair (or single write) that commits a meta
  page: 2 `pwrite` in the normal draft-then-commit transport (the draft with
  the identity erased, the identity), 1 `pwrite` for
  the sign-only re-commit of the head meta, 1 idempotent parity `pwrite` with the
  `MDBX_META_RW_ALIAS`-enabled build (the alias stores go to the mapping, the
  single `pwrite` carries the durability)
  — `src/dxb.c`, the tail commit and the sign-only
  branch of `dxb_sync_locked()`;
- the close-time `ftruncate(lck, 0)` of `src/lck-posix.c` (`lck_destroy()` of
  the last process, once the lck pages are synced) is a size syscall, not a
  sync request: it appears in `ftruncate` traces and in the strace tier's
  `ftruncate` class, not in the sync-class budget.

Assumptions behind every table: Linux kernel ≥ 3.6 with a working
`fdatasync()`; `MDBX_MMAP_NEEDS_JOLT` = 0; `MDBX_AVOID_MSYNC` = 0 on POSIX
and 1 on Windows (as the build sets it, `src/options.h`); no
`MDBX_META_RW_ALIAS`; no spill (workload R stays below the spill threshold);
neither autosync threshold nor autosync period fires (small workload); no
kernel io_uring behind the engine's io-ring (the fallback issues
`pwritev`). The page size is never assumed: a test reads it at runtime —
`mdbx_env_info_ex()` → `mi_dxb_pagesize`, or `mdbx_env_stat_ex()` /
`mdbx_dbi_stat()` → `ms_psize` (`mdbx.h`) — because the small-vs-growing
split of workload R is a function of it: the library's default page size is
the OS's, clamped (`mdbx_default_pagesize()`, `src/api-cold.c`), and a
large page size makes even a small first commit extend `first_unallocated`
past the steady `geometry.now`, turning the growing-commit rows into the
budget.

<!-- @anchor: io-budget-sites -->
### Where the engine asks for a flush (request-site map)

| Site (file, function) | master request | flushmode request |
|---|---|---|
| commit step 1 — data sync (`src/dxb.c`, `dxb_sync_locked()`) | `SYNC_DATA` \| `SYNC_SIZE` if growing \| `SYNC_IODQ` unless NOMETASYNC | `flush_barrier` \| `flush_size` if growing \| `flush_data` if NOMETASYNC |
| commit step 1, NOMETASYNC with exactly 1 unsynced page | skip (`skip_lastmeta_sync`) | skip (same condition) |
| commit step 1, `MDBX_SAFE_NOSYNC`/`MDBX_UTTERLY_NOSYNC` | `SYNC_NONE` — nothing | `flush_kick \| flush_nowait` |
| commit step 2 — meta sync, mapped transport (`src/dxb.c`) | NOMETASYNC ? `SYNC_NONE` : `SYNC_DATA \| SYNC_IODQ` | NOMETASYNC/UNSYNC ? `flush_none` : `flush_data` |
| commit step 2 — meta sync, explicit-write transport (`src/dxb.c`) | NOMETASYNC ? account +1 unsynced : `SYNC_DATA \| SYNC_IODQ` | NOMETASYNC/UNSYNC ? account +1 unsynced : `flush_data` |
| presync before a writer (`src/env.c`, `env_sync()`, `unsynced_pages > presync_threshold`) | `SYNC_DATA` | `flush_kick \| flush_wait` |
| forced sync (`env_sync(force=true)`) | mode bits cleared to the durable shape (`flags &= MDBX_WRITEMAP`) | same clearing, durable shape |
| periodic full flush (flushmode only, `src/dxb.c` after step 2) | — | `flush_full` once per `flush_full_period` (42 s default, `src/api-opts.c`) in durable modes |
| close of the last process (flushmode only, `src/lck-posix.c` / `src/lck-windows.c`) | — | `flush_full`, every writing mode except RDONLY/in-core |
| steady checkpoint at the allocation growth edge, no autosync (`src/gc-get.c`, the gc-make-steady branch of `gc_alloc_ex()`) | durable-shaped checkpoint — `dxb_sync_locked(env, env->flags & (MDBX_WRITEMAP \| MDBX_NOMETASYNC))` masks `SAFE_NOSYNC` out — i.e. the mode's durable sync pair; clears `unsynced_pages` | same durable shape: `flush_barrier` \| `flush_size` if growing \| `flush_data` if NOMETASYNC, then step 2's `flush_data` (`flush_none` for NOMETASYNC) |
| first allocation under `MDBX_UTTERLY_NOSYNC`, the steady-point wipe (`src/gc-get.c`, the gc-wipe-steady branch of `gc_alloc_ex()`, via `meta_wipe_steady()`) | `SYNC_DATA` \| `SYNC_IODQ` | `flush_data` |
| `meta_sync()`, `meta_wipe_steady()`, `meta_override()` (`src/meta.c`) | `SYNC_DATA \| SYNC_IODQ` | `flush_data` |
| spill (`src/spill.c`) and resize (`src/dxb-resize.c`) kicks | `SYNC_KICK` | `flush_kick` |
| lck-region init, once per open (`src/lck.c`) | `SYNC_DATA \| SYNC_SIZE` | `flush_size` |
| `mdbx_env_copy*` on the copy fd (`src/api-copy.c`) | `SYNC_DATA \| SYNC_SIZE`, then the full `SYNC_DATA \| SYNC_SIZE \| SYNC_IODQ` | `flush_size`, then `flush_full` |

Derivation: the request expressions are read directly at the named sites;
the master/flushmode osal mappings that turn each request into syscalls are
in `src/osal/{posix,windows}/osal-file.c` and `osal-mmap.c` of the
respective tree (master mapping quoted in
[Flush modes mapped to primitives](#flush-modes-mapped-to-primitives);
flushmode `osal_fsync()`: kick → `sync_file_range(WRITE)` plus
`WAIT_AFTER` with `flush_wait`, barrier/data/size → `fdatasync()`, full →
`fsync()`, Apple durability grades add `F_FULLFSYNC`; Windows: data →
`FLUSH_FLAGS_FILE_DATA_SYNC_ONLY`, barrier → `FILE_DATA_ONLY` (`NO_SYNC`
with size), kick|wait → `FILE_DATA_ONLY`, full or unavailable →
`FlushFileBuffers()`).

<!-- @anchor: io-budget-posix-fd -->
### Budgets: POSIX, explicit-write leg (no MDBX_WRITEMAP)

On POSIX a write-through `dsync_fd` (`O_DSYNC`) is opened alongside the
buffered `lazy_fd` for every non-RDONLY, non-`SAFE_NOSYNC` open
(`src/env.c`, the dsync-handle setup of `env_open()`; the
`MDBX_OPEN_DXB_DSYNC` case of `osal_openfile()`), and `fd4meta = dsync_fd`
unless NOMETASYNC. A commit whose data batch fits
`MDBX_opt_writethrough_threshold` (default 2 dirty pages,
`MDBX_WRITETHROUGH_THRESHOLD_DEFAULT` of `src/page-iov.h`) and finds no
unsynced pages writes through the `dsync_fd` (`src/txn-basal.c`, the fd
choice of `txn_basal_commit()`) — no `unsynced_pages` growth, no step-1
sync — and the durable modes commit their meta through it too, skipping
step 2's meta sync (the `fd4meta == lazy_fd` gate of `dxb_sync_locked()`).
The step-1 sync fires only for commits that wrote through the buffered
`lazy_fd` (batches above the threshold or preceded by unsynced pages).
Sync-call counts per event of workload R:

| Event | DURABLE master | DURABLE flushmode | NOMETASYNC master | NOMETASYNC flushmode | SAFE_NOSYNC / UTTERLY_NOSYNC master | flushmode |
|---|---|---|---|---|---|---|
| small commit: sync calls | 0 for a batch under the writethrough threshold (data and meta go through the `dsync_fd`); 1 × `fdatasync` (step 1) for a batch that outgrew it — workload R's 50 small commits pay 2 in total | 2 × `fdatasync` (steps 1+2) | 1 × `fdatasync` (step 1) | 1 × `fdatasync` (step 1) | 0 | 1 × `sync_file_range(WRITE)` |
| growing commit: sync calls | 1 × `fsync` (step 1, `DATA\|SIZE\|IODQ` — `SIZE` selects the `fsync` leg) + 0 × `fdatasync` (step 2 skipped — the meta goes through the `dsync_fd`) | 2 × `fdatasync` | 1 × `fsync` (`DATA\|SIZE`) | 1 × `fdatasync` (`barrier\|data\|size`) | 0 | 1 × `sync_file_range(WRITE)` |
| growing commit: file size | 1 × `fallocate`/`ftruncate` (`osal_fsetsize`) | same | 1 × `fallocate`/`ftruncate` | same | 1 × `fallocate`/`ftruncate` | same |
| meta writes per commit | 2 × `pwrite` | 2 × `pwrite` | 2 × `pwrite` | 2 × `pwrite` | 2 × `pwrite` | 2 × `pwrite` |
| data writes per commit | `1..dirty_pages` × `pwritev` | same | same | same | same | same |
| forced `mdbx_env_sync_ex(true)` after the commits | 0 — nothing to sync (`env_sync()` bails out when `unsynced_pages==0` and the head meta is steady) | 0 | 2 × `fdatasync` (cleared `DATA\|IODQ` hits the `DATA` case at both steps) | 2 × `fdatasync` | SAFE: 1 × `fsync` + 1 × `fdatasync` (the gc-make-steady checkpoint kept the old `geometry.now`, so the cleared durable shape carries the `SIZE` bit — step 1 takes the `fsync` leg); UTTERLY: 2 × `fdatasync` (its checkpoint was wiped — no `SIZE` bit) | 2 × `fdatasync` |
| close (last process) | 0 | 1 × `fsync` (`flush_full`) | 0 | 1 × `fsync` | 0 | 1 × `fsync` |
| periodic full flush | — | ≤ 1 × `fsync` per 42-s window | — | none | — | none |
| open (once): lck init | 1 × `msync(MS_SYNC)` + 1 × `fsync` (on the lck fd) | 1 × `msync(MS_SYNC)` + 1 × `fdatasync` (lck fd) | same as durable | same | same | same |

Workload R totals, sync calls on the data fd, both trees counted over the
same events (50 small + 1 growing + forced + close): DURABLE master
2 × `fdatasync` (only the small commits whose batches outgrew the
writethrough threshold pay step 1; the rest write through the `dsync_fd`,
and every durable step 2 is skipped) + 1 × `fsync` (step 1 of the growing
one), no close/periodic flush; DURABLE flushmode
102 × `fdatasync` (50×2 small + 2 of the growing one) + 1 × `fsync` (close)
+ ≤ 1 × `fsync` per 42-s window (periodic); NOMETASYNC master 51 ×
`fdatasync` (49 small + 2 forced — the first small commit rides the
write-through `dsync_fd`, `snap == 0` at step 1; commits 2..50 pay through
`lazy_fd`) + 1 × `fsync` (growing); NOMETASYNC
flushmode 53 × `fdatasync` (50 small + 1 growing + 2 forced) + 1 × `fsync`
(close); SAFE_NOSYNC master 2 × `fdatasync` (the growing commit's
gc-make-steady checkpoint + forced step 2) + 1 × `fsync` (the forced
sync's `SIZE` leg), flushmode
51 × `sync_file_range(WRITE)` (commits) + 2 × `fdatasync` (forced) +
1 × `fsync` (close). These totals were re-pinned to the engine against the
measurement evidence of
[PR #1051](https://github.com/Mithril-mine/libmdbx-devel/pull/1051) (its
characterization unit carries the regression net).

The Apple leg of the same table (`src/osal/posix/osal-file.c`, the
`__APPLE__` branch, active with the default build option — unless
`MDBX_APPLE_SPEED_INSTEADOF_DURABILITY` opts into speed): **master
replaces** the whole switch with a single `fcntl(F_FULLFSYNC)` for any
request carrying `SYNC_IODQ`; requests without `IODQ` pay the plain switch,
whose `fdatasync` case is compiled out on darwin
(`_POSIX_SYNCHRONIZED_IO` is not defined there), so its DATA grades fall to
the default `fsync` leg. The darwin open carries the same write-through
`dsync_fd` (`O_DSYNC` is defined there — the `MDBX_OPEN_DXB_DSYNC` case of
`osal_openfile()`), so a DURABLE small commit pays 0 sync-class calls (a
batch above the writethrough threshold pays the step-1 request; on the
16 KiB-page darwin-arm64 CI cells no small commit exceeds the threshold
and workload R's 50 small commits pay 0 — on 4 KiB pages the
split-driven batches outgrow it and pay 2 × `F_FULLFSYNC` in total, the
step-1 `IODQ` replacing the switch), a growing DURABLE commit pays
1 × `F_FULLFSYNC`
(step 1; step 2 is skipped, the meta goes through the `dsync_fd`), a
forced sync 0 (`env_sync()` bails out). NOMETASYNC carries no `IODQ`; its
sync class on darwin is `fsync`, not `fdatasync`. Its first small commit is
free: `need_flush_for_nometasync` is false and the batch rides the
write-through `dsync_fd`, so step 1 sees `snap == 0` and the whole step-1
block is skipped by `if (snap_unsynced_pages)` — `skip_lastmeta_sync`
(`snap == 1 && NOMETASYNC`) never fires on the fd leg. Commits 2..50 ride
the lazy chain: the `fd4meta = lazy_fd` +1 residue keeps
`need_flush_for_nometasync` true and the data goes through the buffered
`lazy_fd`, `snap >= 2` at step 1 — 1 × `fsync` per paying commit, 49 over
workload R's 50 smalls. The growing commit's `DATA|SIZE` step 1 pays
1 × `fsync`, a forced sync 2 × `F_FULLFSYNC` (the cleared durable shape
carries `IODQ` at both steps). **flushmode adds** `F_FULLFSYNC` after
the `fdatasync`/`fsync` of every request carrying data/size/full — a
DURABLE commit pays 2 × `fdatasync` + 1 × `F_FULLFSYNC` (the step-1
barrier has no add-on, the step-2 `flush_data` does), a growing one
2 + 2, a NOMETASYNC one 1 × `fdatasync` + 1 × `F_FULLFSYNC`; the UNSYNC
kick is a no-op outside Linux (the `sync_file_range` block is
`__linux__`-gated), 0 calls. The `msync` rows are unchanged on Apple in
both trees, except that flushmode's `osal_msync()` calls `osal_fsync()`
internally, so the add-on flows there too (a mapped DURABLE commit pays
`msync(MS_SYNC)` + `fdatasync` + `F_FULLFSYNC` per step). The
small-vs-growing split itself depends on the page size — see the runtime
page-size rule in [the workload conventions](#io-budget-workload).

Derivation paths: `src/dxb.c` step 1/step 2 request expressions (table
above); `src/osal/posix/osal-file.c` `osal_fsync()` switch per tree
(master: the switch is over `mode_bits & (SYNC_DATA | SYNC_SIZE)` — the
`IODQ` bit is masked out, so `DATA`→`fdatasync`, `SIZE`-carrying→`fsync`,
`SIZE` alone→no-op since kernel 3.6; flushmode:
barrier/size/data→`fdatasync`, full→`fsync`, plus the Apple add-on
above); `src/txn-basal.c`
`unsynced_pages` accounting; `src/env.c` `env_sync()` clearing and bailout;
`src/dxb-resize.c` kick and `src/osal/posix/osal-mmap.c` resize
(`osal_fsetsize`); `src/lck.c` init `osal_msync`; close flush at
`src/lck-posix.c` (flushmode only).

<!-- @anchor: io-budget-posix-writemap -->
### Budgets: POSIX, MDBX_WRITEMAP leg

Dirty pages live in the mapping; persistence goes through `dxb_msync()`.
`osal_msync()` of each tree turns the request into `msync()` plus, for
non-kick requests, an `osal_fsync()` on the file (master: `msync(MS_SYNC)`
for `DATA`, plus `fsync` for `SIZE`; flushmode: `MS_SYNC` then `osal_fsync`
of the same mode). Sync-call counts per event:

| Event | DURABLE master | DURABLE flushmode | NOMETASYNC master | NOMETASYNC flushmode | SAFE_NOSYNC / UTTERLY_NOSYNC master | flushmode |
|---|---|---|---|---|---|---|
| small commit: sync calls | 2 × `msync(MS_SYNC)` (steps 1+2) | 2 × `msync(MS_SYNC)` + 2 × `fdatasync` | 1 × `msync(MS_SYNC)` (step 1) | 1 × `msync(MS_SYNC)` + 1 × `fdatasync` | 0 (step 1 request is `SYNC_NONE`) | 0 (kick-only request, `MS_ASYNC` is a documented no-op) |
| growing commit | + 1 × `fallocate`/`ftruncate`, + 1 × `fsync` (the `SIZE` leg of step 1's `osal_msync`); resize kick 0 — for allocation-time growth the request carries no MAY_UNMAP/MAY_MOVE permissions and `unsynced_pages` is commit-time-accounted, 0 mid-txn (a resize carrying those permissions, `mdbx_env_set_geometry()`, with unsynced pages pays 1 × `msync(MS_ASYNC)`) | + 1 × `fallocate`/`ftruncate` (sync calls stay as in the row above; the resize kick is a jolt-only request → 0) | + 1 × `fallocate`/`ftruncate` + 1 × `fsync`; resize kick 0 (as the durable cell) | + 1 × `fallocate`/`ftruncate` (kick → 0) | + 1 × `fallocate`/`ftruncate` (no step-1 sync); resize kick 0 (no MAY_UNMAP/MAY_MOVE on the request, and the steady checkpoint has cleared `unsynced_pages`) | + 1 × `fallocate`/`ftruncate` (kick → 0) |
| meta writes per commit | 0 (in-mapping update) | 0 | 0 | 0 | 0 | 0 |
| data writes per commit | 0 | 0 | 0 | 0 | 0 | 0 |
| forced sync | 0 — nothing to sync (the durable commits left `unsynced_pages` == 0, `env_sync()` bails out) | 2 × `msync(MS_SYNC)` + 2 × `fdatasync` | 1 × `msync(MS_SYNC)` (`meta_sync()`; the head is steady in-mapping, nothing unsynced) | 2 × `msync(MS_SYNC)` + 2 × `fdatasync` | SAFE: 2 × `msync(MS_SYNC)` + 1 × `fsync` (the `SIZE` leg of step 1's `osal_msync` — the gc-make-steady checkpoint kept the old `geometry.now`); UTTERLY: 2 × `msync(MS_SYNC)` (its checkpoint was wiped — no `SIZE` bit) | 2 × `msync(MS_SYNC)` + 2 × `fdatasync` |
| close (last process) | 0 | 1 × `fsync` (`flush_full` via `osal_fsync`, no msync) | 0 | 1 × `fsync` | 0 | 1 × `fsync` |
| periodic full flush | — | 1 × `fsync` per 42-s window | — | none | — | none |
| open (once): lck init | 1 × `msync(MS_SYNC)` + 1 × `fsync` (lck fd) | 1 × `msync(MS_SYNC)` + 1 × `fdatasync` (lck fd) | same | same | same | same |

Derivation paths: as the POSIX fd leg, with `src/osal/posix/osal-mmap.c`
`osal_msync()` of each tree; `MDBX_AVOID_MSYNC`=0 keeps the mapped transport
on POSIX (`src/options.h`); the WRITEMAP step-2 accounting branch of
`src/txn-basal.c` (`unsynced_pages += dirty_npages`). The leg's counts were
re-pinned to the engine against the measurement evidence of
[PR #1051](https://github.com/Mithril-mine/libmdbx-devel/pull/1051) (its
characterization unit carries the regression net).

<!-- @anchor: io-budget-windows -->
### Budgets: Windows — the write-through iopath and the buffered legs

Windows opens the durable iopath (`src/env.c`, the `#if IS_WINDOWS`
`durable_iopath` block) unless the mode is RDONLY/`MDBX_SAFE_NOSYNC`/
`MDBX_NOMETASYNC` or `MDBX_EXCLUSIVE` without the fast path
(`env_exclusive_fastpath()` requires the `MDBX_ENABLE_EXCLUSIVE_FASTPATH`
build option, an exclusive writable open, no recovery mode, and not Wine —
`src/lck.h`). The iopath gives two write-through handles: `overlapped_fd`
(`FILE_FLAG_OVERLAPPED | FILE_FLAG_WRITE_THROUGH`) for data and `dsync_fd`
(`FILE_FLAG_WRITE_THROUGH`) for meta (`MDBX_OPEN_DXB_DSYNC` /
`MDBX_OPEN_DXB_OVERLAPPED` in `src/osal/windows/osal-file.c`). Writes
through them do not grow `unsynced_pages` (`src/txn-basal.c`, the
`ctx->fd == env->lazy_fd` guard; the Windows fd choice is
`overlapped_fd ? overlapped_fd : lazy_fd`), so both commit steps see nothing
to flush and skip. That is exactly what the issue's trace measured: zero
`Flush` commands per durable commit, on every handle combination
([issue 1015](https://github.com/Mithril-mine/libmdbx-devel/issues/1015),
device-level trace). `MDBX_AVOID_MSYNC`=1 makes even `MDBX_WRITEMAP` write
data explicitly (`src/txn-basal.c`, the dirtylist branch), through the same
handles.

| Event | DURABLE, iopath on (master) | DURABLE, iopath on (flushmode) | DURABLE, EXCLUSIVE w/o fastpath (master) | DURABLE, EXCLUSIVE w/o fastpath (flushmode) | NOMETASYNC (both trees, no iopath) | SAFE/UTTERLY_NOSYNC (both trees) |
|---|---|---|---|---|---|---|
| small commit: flush calls | 0 | 0 | 2 × `NtFlushBuffersFileEx(DATA_SYNC_ONLY)` | 2 (`DATA_ONLY` barrier + `DATA_SYNC_ONLY`) | 1 × `NtFlushBuffersFileEx` — master `DATA_ONLY`, flushmode `DATA_SYNC_ONLY` | 0 |
| small commit: writes | `1..dirty_pages` × `WriteFile` via `overlapped_fd` (write-through) | same | `1..dirty_pages` × `WriteFile` via `lazy_fd` (buffered) | same | via `lazy_fd` | via `lazy_fd` |
| meta writes per commit | 2 × `pwrite`: draft via `lazy_fd` (buffered), identity via `fd4meta` = `dsync_fd` (write-through); on the exclusive fastpath both via `fd4meta` (the locked meta region admits only its lock owner's handle) | same | 2 × `pwrite` via `lazy_fd` (no `dsync_fd` in this shape, `fd4meta` aliases `lazy_fd`) | same | 2 × `pwrite` via `lazy_fd` | 2 × `pwrite` via `lazy_fd` |
| growing commit | + 1 resize (remap; `SetFileInformationByHandle(FileEndOfFileInfo)` or `SetFilePointerEx`+`SetEndOfFile`, `src/osal/windows/osal-file.c` `osal_fsetsize`), 0 extra flushes | same | step 1 becomes `FlushFileBuffers()` (the `SIZE\|IODQ` full-set gate, `@anchor:windows-msync-fsync-granularity`) + step 2 `DATA_SYNC_ONLY` | step 1 `NO_SYNC` + step 2 `DATA_SYNC_ONLY` | master: 1 × `NtFlushBuffersFileEx(NO_SYNC)` — step 1's `SYNC_DATA \| SYNC_SIZE` takes the no-sync grade of the switch (the `SIZE` bit selects it, `@anchor:windows-msync-fsync-granularity`; the doc's `DATA_ONLY` here was the granularity misread class — `DATA\|SIZE` grades `no_sync`, not `data_only`); flushmode: still exactly 1 `DATA_SYNC_ONLY` (pinned by the re-pinned `ntflush-granularity-gh0847.c++`: growing → 1, no `data_only`, no full); both + 1 resize | + resize, 0 flushes |
| forced sync | 0 (nothing unsynced → `env_sync()` bails out) | 0 | 2 × `NtFlushBuffersFileEx(DATA_SYNC_ONLY)` | `DATA_ONLY` (barrier) + `DATA_SYNC_ONLY` | master: 2 × `DATA_SYNC_ONLY`; flushmode: `DATA_ONLY` + `DATA_SYNC_ONLY` | master: 2 × `DATA_SYNC_ONLY`; flushmode: `DATA_ONLY` + `DATA_SYNC_ONLY` (cleared durable shape) |
| close (last process) | 0 — the close-time `env_sync(force=true)` bails out (nothing unsynced after the workload's forced sync) | 1 × `FlushFileBuffers()` (`flush_full`) | 0 — the close-time `env_sync(force=true)` bails out (nothing unsynced after the workload's forced sync) | 1 × `FlushFileBuffers()` | master: 0 — the close-time `env_sync(force=true)` bails out (nothing unsynced after the workload's forced sync); flushmode: 1 × `FlushFileBuffers()` (`flush_full`) | master: 0 — the close-time `env_sync(force=true)` bails out (nothing unsynced after the workload's forced sync); flushmode: 1 × `FlushFileBuffers()` (`flush_full`) |
| periodic full flush | 1 × `FlushFileBuffers()` per 42-s window | same | same | same | none | none |
| open (once): lck init | 1 × `FlushViewOfFile` + 1 × `NtFlushBuffersFileEx(NO_SYNC)` (master) / (`DATA_SYNC_ONLY`, flushmode `flush_size`) on the lck mapping's fd | | | | same | same |

The master close pays the durable shape only for whatever is unsynced at close — the close-time `env_sync(force=true)` of `mdbx_env_close_ex()` syncs what is unsynced or bails out — and workload R ends with nothing unsynced after its forced sync, hence the 0s.

Derivation paths: the handles and their flags at `src/osal/windows/osal-file.c`
(`osal_openfile()` cases) and `src/env.c` (`durable_iopath`, `fd4meta =
dsync_fd`); the fd choice and the no-accounting rule at `src/txn-basal.c`;
step 1/step 2 gates (`mode_bits >= MDBX_SYNC_DATA`,
`mode_bits < DATA|SIZE|IODQ` on master; `flush_full`/`fd4meta == lazy_fd`
gates on flushmode) at `src/dxb.c`; `osal_fsetsize` Windows body in
`src/osal/windows/osal-file.c`; periodic and close sites in `src/dxb.c`,
`src/lck-windows.c`. The measured confirmation of the iopath rows (writes
but no Flush commands, with and without `MDBX_WRITEMAP`, shared/exclusive)
is the issue's ETW trace.

<!-- @anchor: io-budget-media -->
### What the test can assert at the device level

The device level is where exact numbers stop and invariants begin — the
kernel and the filesystem add activity the engine does not control:

- **deterministic per primitive** (from the documented semantics and the
  issue's trace): a storage-sync flush request (`fdatasync`/`fsync` on
  Linux; `FLUSH_FLAGS_FILE_DATA_SYNC_ONLY`, Flags=0 or `FlushFileBuffers()`
  on Windows) reaches the medium as ≥ 1 flush command — NVMe `Flush`, ATA
  `FLUSH CACHE EXT`, or SCSI `SYNCHRONIZE CACHE (10)` per the translation
  table of the platform; a data-only grade (`FLUSH_FLAGS_FILE_DATA_ONLY`,
  `FLUSH_FLAGS_NO_SYNC`) reaches it as **0** flush commands and **0** FUA
  writes — measured on the issue's host for both grades, both file systems;
  a kick (`sync_file_range`, buffered writes) likewise commands nothing.
- **the upper bound is the kernel's, not the engine's**: Linux merges flush
  requests — "Block layer combines flush requests and executes at most one
  at a time" ([the kernel's iostats document](https://docs.kernel.org/admin-guide/iostats.html)),
  so K sync calls yield **1 ≤ commands ≤ K** inside a window; a test asserts
  the inequality over the window, not equality per call.
- **FUA is a per-stack property, not a budget item**: on Linux the block
  layer either passes `REQ_FUA` or emulates it with a flush after the write
  ([writeback_cache_control.html](https://docs.kernel.org/block/writeback_cache_control.html)),
  per device capabilities; on the issue's Windows/NVMe host no write ever
  carried FUA although the device advertised it. A test may assert "flush
  commands present, FUA consistent with the platform's measured pattern",
  never "FUA on the meta write".
- **the filesystem spends its own I/O on the file's behalf**: journal
  writes, size metadata, the Windows `$LogFile` (the issue's trace saw 1–202
  `$LogFile` writes per 200-round window depending on the flush grade) —
  these are inside the capture and cannot be subtracted exactly; the budget
  for them is "present, nonzero, toleranced", and the file's own size
  changes are asserted through the engine's accounting, not through the
  device trace.
- **write-through handles are not a durability mechanism on the issue's
  host**: every `FILE_FLAG_WRITE_THROUGH` handle variant produced plain
  writes with the same device time as plain buffered writes — the
  documented hardware-cache write-through of the combined
  `WRITE_THROUGH | NO_BUFFERING` case did not materialize as FUA or as
  Flush commands. The device-level budget must not assume durability from
  handle flags.

<!-- @anchor: io-budget-tools -->
### Counting tools and noise control

Three counting levels, one per budget column:

- **in-process (the repo's own pinned way)** — the probe-bus sites:
  `msync_fsync_data_only` / `msync_fsync_no_sync` /
  `msync_fsync_data_sync_only` / `msync_fsync_full` in the Windows
  `osal_fsync()` (both trees), the `flush_mode` wrapper probe on
  `dxb_fsync()`/`dxb_msync()` (flushmode tree, `src/dxb.c`), read through
  `mdbx_tst_probe_ctl()`; the helpers live in
  `tests/support/flush-scene.h++` (flushmode tree) and the pinned
  expectations in `tests/ut/issues/ntflush-granularity-gh0847.c++` (three small
  NOMETASYNC commits → exactly 3 `data_sync_only`, growing → 1) and, on the
  flushmode branch, `tests/ut/issues/issue_gh1015.c++` (per NOMETASYNC commit
  exactly one step-1 request `barrier|data`; the mapped transport sees two
  requests with `flush_none` last). This is syscall-grade counting without
  external tools, and it is what the regression tests assert.
- **syscall level** — `strace -f -c -e trace=write,pwrite,pwritev,fsync,fdatasync,sync_file_range,msync,ftruncate,fallocate -p <PID>`
  for totals, or per-call with `-T`; `bpftrace` over the syscall tracepoints
  for per-thread/per-fd attribution (see
  [Monitoring I/O at each level](#monitoring-io-at-each-level) for the
  verified command shapes).
- **device level** — the ETW window (Kernel-Disk + StorPort providers, the
  issue's method, `@anchor:io-measurements-device-trace`) on Windows;
  `blktrace`/`blkparse` and `/proc/diskstats` fields 16–17 on Linux; filter
  by pid where the tool allows it.

Noise control — the sources of extra traffic and how to bracket them:

- capture **windows**, not wall-clock: start and stop the counters around a
  scenario (the in-process probes make window boundaries exact; for ETW use
  `wpr -start`/`-stop` per scenario; for strace, attach/detach per window);
- **quiet period** before each window: sync the file (`fdatasync`), sleep
  past the lazy-writer interval, and check `/proc/diskstats` flush counters
  stopped moving — the Windows lazy writer queues flushes on its own
  schedule ([File Caching](https://learn.microsoft.com/en-us/windows/win32/fileio/file-caching)),
  and Linux writeback does the same;
- run the engine **alone** (no other processes writing the same volume), or
  the kernel's flush merging and the filesystem's journal make even the
  inequality bounds noisy;
- correlate LBAs when volume traffic can't be avoided: the file's block
  ranges are enumerable from userspace (extent introspection), and
  `blktrace` rows carry the LBA — matching them to the database file's
  extents separates engine writes from foreign ones (the extent-query
  interface itself is not cited here; see
  [Known gaps](#known-gaps)).

<!-- @anchor: io-budget-recipe -->
### Test recipe

Per scenario (mode × transport × platform leg), one capture window over a
fresh environment. The master-tree default-build columns of the
per-platform tables — the Linux/Android, Apple and Windows columns (the
flushmode columns and the Windows EXCLUSIVE-fastpath column are outside
these pins) — are pinned by `tests/ut/durability/io-budget.c++` (the
in-process probe-bus and pgop channels, per-platform strict tables) and
by the Linux-scoped strace totals driver
`tests/ut/tools/io_budget_strace.py`; the per-platform coverage is
catalogued in the unit's header, and the engine-pinning deviations in
the unit's header and the platform tables' comment blocks.

1. **prepare**: create the env with fixed geometry; optionally disable the
   drive's volatile write cache (`hdparm -W0` / the NVMe Feature 06h) for
   the runs that must not depend on power-loss semantics, or record its
   state; quiesce the volume (sync + idle check, above).
2. **run workload R inside the window**, with the in-process probes reset
   right before and read right after (`flush_scene::reset(...)` /
   `mdbx_tst_probe_ctl`), strace attached (or ETW recording).
3. **assert, in order of strictness**:
   - *exact equality* — the in-process flush-request sequence per commit
     (mode → primitive request, per the request-site map: this is what
     `ntflush-granularity-gh0847.c++` pins on master — the flushmode branch
     pins it by its `issue_gh1015.c++`, not yet on master — and what the
     budget tables' "flush calls" rows state);
   - *exact equality* — sync-class syscall counts in the strace totals
     (`fdatasync`/`fsync`/`sync_file_range`/`msync` counts per the
     budget tables, including the close-time and periodic `flush_full`);
   - *equality with documented tolerance* — write-call counts:
     `1 ≤ writes ≤ dirty_pages` per commit, exact totals only for meta
     writes (2 per commit, 1 for a sign-only re-commit);
   - *inequalities* — device flush commands in the window:
     `1 ≤ flushes ≤ sync_calls` per storage-sync window, `flushes == 0`
     for data-only/kick windows; FUA present iff the platform's measured
     pattern has it;
   - *presence, not counts* — filesystem's own traffic (journal,
     `$LogFile`, writeback of the page cache beyond the engine's pages).
4. **repeat each scenario** at least twice and require identical
   *sync-class* counts (they are deterministic by construction) and
   overlapping write-call ranges; a mismatch in sync counts is a regression
   or an unaccounted flush path — either way a bug to file.

Known nondeterminism a test must tolerate or exclude: the lazy writer and
writeback jitter ([File Caching](https://learn.microsoft.com/en-us/windows/win32/fileio/file-caching),
the kernel's flush merging above); filesystem journal activity outside the
file; readahead and page-cache effects on the read side; spill and
autosync thresholds if the workload exceeds them (keep workload R below
them, or set the thresholds explicitly via the options API); the periodic
`flush_full` (42-s window — either stop the clock inside one window or
force it by waiting out the period, which the flushmode tests do by
rewinding the lck timestamp through the testing API); virtualization
(a hypervisor may merge or drop flush commands — budget only the OS-level
counts as exact there, see
[Known gaps](#known-gaps)).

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
  named without an online primary source; use the local man pages. The
  budget's Apple rows are syscall-level only: no primary-source method for
  observing device flush commands on macOS is described here, and the
  16-KiB Apple Silicon OS page behind the library's default page size is a
  runtime fact to read via the environment info API, not assumed by this
  document.
- **libmdbx-side** — the planned `osal_flushmode` mapping is the issue
  discussion's intent, not merged code; the tables here are pinned to
  `master` as of 2026-12-19 and must be re-pinned by the rework PR.
- **budget-section specifics** (see
  [the budget section](#syscall-and-device-command-budget-per-durability-mode)):
  exact write-call counts are ranges — the io-ring segmentation of dirty
  pages (`src/page-iov.c`) is a runtime property, not derivable statically;
  `fallocate` vs `ftruncate` for a growth depends on the
  `MDBX_USE_FALLOCATE` gate and filesystem support; the upper bound of the
  kernel's flush merging inside a window is not fixed; FUA presence on
  Linux is per-driver and on Windows absent on the measured host with the
  cause unresolved; extent-introspection interfaces for LBA correlation
  were not fetched from a primary source and are named without one; the
  behavior under `MDBX_MMAP_NEEDS_JOLT` systems (msync paths) is not
  budgeted; the flushmode-branch numbers carry the branch provenance named
  in the section and must be re-pinned when the rework merges.
