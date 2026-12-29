/// \copyright Copyright (c) 2015-2026 Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru>. All Rights Reserved.
///
/// Part of the libmdbx test suite and its supporting infrastructure, which is licensed under the non-free
/// Test Suite Proprietary License: the full license text is in the `tests/LICENCE` file of this repository.
/// The Apache-2.0 license that governs the libmdbx library sources does NOT apply to this file.
///
/// The software is provided "AS IS", without warranty of any kind, express or implied, including but not
/// limited to the warranties of merchantability, fitness for a particular purpose and non infringement.
/// In no event shall the authors or copyright holders be liable for any claim, damages or other liability,
/// whether in an action of contract, tort or otherwise, arising from, out of or in connection with the
/// software or the use or other dealings in the software.
///
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2015-2026

#pragma once

/* The testing API: introspection, testing and debugging extensions.
 *
 * This header is included from the end of mdbx.h (between dist-cutoff
 * markers, under #if MDBX_ENABLE_TESTS), so every consumer of the public
 * header sees these declarations in development builds. The implementation
 * lives in tests/api.c, which is compiled into the library itself
 * (src/alloy.c includes it under #if MDBX_ENABLE_TESTS, and the non-alloy
 * CMake source list appends it), so the wrappers can reach internal
 * interfaces without link-time acrobatics. The amalgamation (`make dist`)
 * strips every dist-cutoff region and the MDBX_ENABLE_TESTS default, so
 * none of this is present in the distributed sources - see tests/AGENTS.md
 * for the rules of adding new entries.
 *
 * Naming rules: every public function is prefixed with `mdbx_tst_`, every
 * private (implementation-internal) function/type with `tst_`; the public
 * mirror constants follow the same MDBX_TST_* pattern. As this API grows,
 * the monolithic tests/api.c will be split into per-area parts in the
 * tests/api/ directory. */

#ifdef __cplusplus
extern "C" {
#endif

/** \addtogroup c_testing
 * \brief The testing API: introspection, testing and debugging extensions
 * (development builds only).
 *
 * Everything here exists exclusively for the test suite, debugging and
 * introspection. The API is never present in the amalgamated
 * (distributed) sources, is not subject to the ABI stability rules and
 * must stay inert unless explicitly used by a caller. */

/* Options for mdbx_tst_walk_pages(), mirroring the internal
 * walk_options_t (asserted to match at compile time in tests/api.c). */
#define MDBX_TST_WALK_DONT_CHECK_KEYS_ORDERING 0x01u
#define MDBX_TST_WALK_DONT_WALK_GC 0x02u
#define MDBX_TST_WALK_DONT_WALK_MAIN 0x04u
#define MDBX_TST_WALK_DONT_CHECK_REVISIT 0x08u

/* The page kinds reported by the walk visitor, mirroring the internal
 * page_type_t (asserted to match at compile time in tests/api.c). */
enum MDBX_tst_page_type {
  MDBX_TST_PAGE_BROKEN = 0,
  MDBX_TST_PAGE_LARGE = 0x04,
  MDBX_TST_PAGE_BRANCH = 0x01,
  MDBX_TST_PAGE_LEAF = 0x02,
  MDBX_TST_PAGE_DUPFIX_LEAF = 0x20,
  MDBX_TST_PAGE_SUB_LEAF = 0x42,
  MDBX_TST_PAGE_SUB_DUPFIX_LEAF = 0x60,
};

/* The cursor zone flags reported by mdbx_tst_cursor_state(),
 * mirroring the internal cursor zone byte (asserted to match at compile
 * time in tests/api.c; see the comment before enum cursor_state in
 * src/cursor.h for the state-machine contract). */
#define MDBX_TST_Z_INNER 0x01u
#define MDBX_TST_Z_GCU_PREPARATION 0x02u
#define MDBX_TST_Z_FRESH 0x04u
#define MDBX_TST_Z_AFTER_DELETE 0x08u
#define MDBX_TST_Z_INNER_TAIL_DELETED 0x10u
#define MDBX_TST_Z_EOF_SOFT 0x20u
#define MDBX_TST_Z_EOF_HARD 0x40u
#define MDBX_TST_Z_HOLLOW 0x80u

/** \brief The visitor of mdbx_tst_walk_pages().
 *
 * Every page of the snapshot is delivered exactly once. Returning a
 * non-zero value aborts the walk and becomes the return code of
 * mdbx_tst_walk_pages().
 *
 * \param ctx              The caller's context, passed through.
 * \param pgno             The page number; for a sub-page visit this is the
 *                         enclosing leaf's number.
 * \param number_pages     1 for ordinary pages, the contiguous span length
 *                         for large/overflow chains, 0 for sub-page visits
 *                         (a dup bush stored inside a node - excluded from
 *                         the page accounting).
 * \param deep             The tree depth: 0 at the root, +1 per branch
 *                         level; sub-trees and large chains are +1 deeper.
 * \param table_name       "GC", "MAIN" or the named table's key bytes.
 * \param table_name_len   The length of table_name in bytes.
 * \param table_nested     Non-zero when the visit belongs to a nested
 *                         (dupsort sub-tree) table.
 * \param page_size        The page size in bytes; the span size in bytes
 *                         for large pages; the node size for sub-pages.
 * \param page_type        One of MDBX_TST_PAGE_*.
 * \param page_txnid       The page's MVCC stamp.
 * \param page_errcode     The per-page corruption verdict found while
 *                         classifying (MDBX_SUCCESS for a healthy page).
 * \param nentries         The number of keys/nodes (1 for large pages).
 * \param payload_bytes    The key+value payload bytes of the page.
 * \param header_bytes     The page header + node headers + entries bytes.
 * \param unused_bytes     The free space of the page (align included).
 * \param parent_pgno      The referring page, 0 for tree roots. */
typedef int MDBX_tst_walk_func(void *ctx, const MDBX_txn *txn, size_t pgno, unsigned number_pages, unsigned deep,
                               const char *table_name, size_t table_name_len, int table_nested, size_t page_size,
                               int page_type, uint64_t page_txnid, int page_errcode, size_t nentries,
                               size_t payload_bytes, size_t header_bytes, size_t unused_bytes, size_t parent_pgno);

/** \brief Walks every page of the snapshot through the visitor.
 *
 * A direct exposure of the internal walk engine (the same one
 * mdbx_env_chk() drives): every legal page shape must satisfy
 * payload_bytes + header_bytes + unused_bytes == page_size, every page is
 * visited exactly once (unless MDBX_TST_WALK_DONT_CHECK_REVISIT),
 * and the sum of the visited spans plus the three meta pages equals
 * first_unallocated.
 *
 * \param txn      A read transaction to walk.
 * \param visitor  The visitor (mandatory).
 * \param ctx      Passed through to the visitor.
 * \param options  A bitwise OR of MDBX_TST_WALK_*, or 0.
 * \return MDBX_SUCCESS, the visitor's non-zero abort code, or an error. */
LIBMDBX_API int mdbx_tst_walk_pages(MDBX_txn *txn, MDBX_tst_walk_func *visitor, void *ctx, unsigned options);

/** \brief Overrides the mmap limit (globals.mmap_limit) for testing.
 *
 * Affects the code paths that consult the limit (meta validation's
 * MDBX_TOO_LARGE branch, geometry clamps). Dev-only and process-wide:
 * use narrowly around the checked call and restore immediately.
 *
 * \param limit  The limit in bytes to install.
 * \return The previous limit, to pass to mdbx_tst_restore_mmap_limit(). */
LIBMDBX_API uint64_t mdbx_tst_override_mmap_limit(uint64_t limit);

/** \brief Runs the internal troika-FSM self-proof (src/meta.c).
 *
 * Exhaustively re-derives the packed troika byte for every combination of
 * the three meta comparison states and asserts the unpacked decisions
 * equal the reference computation. Normally runs only under
 * MDBX_CHECKING; dead code in release builds - this wrapper makes it
 * runnable everywhere. \return true when the proof holds. */
LIBMDBX_API bool mdbx_tst_troika_verify_fsm(void);

/** \brief Runs the internal pv2pages round-trip self-proof (src/cogs.c).
 *
 * Exhaustively checks the 16-bit packed (exponential quantized)
 * page-count round-trip for all 65536 packed values. Normally runs only
 * under MDBX_CHECKING; dead code in release builds - this wrapper makes
 * it runnable everywhere. \return true when the proof holds. */
LIBMDBX_API bool mdbx_tst_pv2pages_verify(void);

/** \brief Reads the transaction's first-unallocated page number.
 *
 * The exact number of pages in the snapshot: every page below it is either
 * used by a table or listed in the GC, the three meta pages included.
 *
 * \param txn  The transaction to inspect.
 * \return The first unallocated page number, or 0 for a bad handle. */
LIBMDBX_API uint64_t mdbx_tst_geo_first_unallocated(const MDBX_txn *txn);

/** \brief The number of the mdbx_reader_list() rows skipped as the recycle composites (the
 * zeroed used with a valid txnid) since the process start, i.e. the diagnostics counter of
 * the lemma `@anchor:zero-used-never-held-with-valid-txnid`'s enforcement. */
LIBMDBX_API uint64_t mdbx_tst_reader_list_zeroed_rows(void);

/** \brief The raw snapshot of one reader-table slot, for the tests' own lock-region
 * diagnostics.
 *
 * Unlike mdbx_reader_list(), this is a bare field snapshot: no stability revalidation,
 * no wipe-guard checks, no panics - a test's scanner must be able to observe the table
 * (the recycle composites included) without the engine's guards killing the process
 * first, so a journal around an aborting scan survives. The fields are independent
 * loads: a torn row pairs the words of different instants and is the caller's to
 * interpret. The txnid is the raw word: a value at or below MDBX_TST_MAX_TXNID is a
 * real or committed txnid, above it - the unpublish marker's family, and a raw zero
 * with a published pid is the lock-region wipe shape the engine never produces. */
typedef struct MDBX_tst_reader_slot {
  /** The slot's index in the reader table. */
  unsigned slot;
  /** The published owner process id, 0 for a free slot. */
  uint32_t pid;
  /** The owner's thread id (0 with MDBX_NOSTICKYTHREADS). */
  uint64_t tid;
  /** The raw txnid word (the marker and the wipe shapes included, see above). */
  uint64_t txnid_raw;
  /** The snapshot's first-unallocated page number. */
  uint32_t pages_used;
  /** The retired pages at the snapshot's begin. */
  uint64_t pages_retired;
} MDBX_tst_reader_slot_t;

/** \brief The raw snapshot of the reader-table slots, without the engine's guards.
 *
 * \param env     The environment whose reader table to snapshot.
 * \param out     The rows to fill, at least \p max elements.
 * \param max     The capacity of \p out.
 * \param filled  Receives the number of rows written (never above \p max).
 * \return MDBX_SUCCESS (including the no-reader-table exclusive case, \p filled 0)
 *   or an error code for a bad handle. */
LIBMDBX_API int mdbx_tst_reader_slots(const MDBX_env *env, MDBX_tst_reader_slot_t *out, size_t max, size_t *filled);

/** \brief The lock region's wipe-guard pair: the region's current value and the
 * environment's adopted copy (lck_t::wipe_guard and MDBX_env::lck_wipe_guard, the lemma
 * `@anchor:lck-region-wipe-guard` of docs/engineering/libmdbx-invariants/lemma-lck-region-wipe-guard.md).
 *
 * A region value that differs from the environment's copy means the lock region was
 * initialized again after this environment adopted it - the wipe the reader-table scan
 * guards panic on. No checks, no panics: the raw diagnostic pair for a test's scanner.
 *
 * \param env           The environment to inspect.
 * \param region_value  Receives the region's current wipe-guard value.
 * \param env_copy      Receives the environment's adopted copy. */
LIBMDBX_API int mdbx_tst_lck_wipe_guards(const MDBX_env *env, uint64_t *region_value, uint64_t *env_copy);

/** \brief Opens the given path read-only through the engine's osal_openfile() (the
 * `MDBX_OPEN_DXB_READ` purpose: a plain `O_RDONLY` open, no locks taken).
 *
 * The fresh-descriptor instrument of the reader-slot diagnostics (the gh1048 slot
 * journal's file-vs-map discriminator and its lck file-tap): a fresh open re-resolves
 * the name, so the returned descriptor's identity answers "what does this name point
 * at now", while the engine's own descriptors stay untouched.
 *
 * \param env  The environment whose parameters serve the open (the osal_openfile()
 *   contract); the engine's own descriptors are not touched.
 * \param path The file to open (the lock file's `-lck` companion included).
 * \param fd   Receives the fresh read-only descriptor (INVALID_HANDLE_VALUE on failure).
 * \return MDBX_SUCCESS or the error code (the errno of the failed open). */
LIBMDBX_API int mdbx_tst_file_open_readonly(const MDBX_env *env, const char *path, mdbx_filehandle_t *fd);

/** \brief Closes a descriptor opened by \ref mdbx_tst_file_open_readonly() (the
 * osal_closefile() forward).
 * \return MDBX_SUCCESS or the error code. */
LIBMDBX_API int mdbx_tst_file_close(mdbx_filehandle_t fd);

/** \brief One pread through the engine's osal_pread(): exactly \p bytes into \p buf
 * at \p offset, the bytes the caller owns for the duration of the call.
 *
 * \param fd     The descriptor to read through.
 * \param offset The byte offset in the file.
 * \param buf    The destination buffer, at least \p bytes.
 * \param bytes  The number of bytes to read.
 * \return MDBX_SUCCESS on the full read, MDBX_ENODATA on a short read (including
 *   a read past the file's end), otherwise the errno of the failed read. */
LIBMDBX_API int mdbx_tst_file_pread(mdbx_filehandle_t fd, size_t offset, void *buf, size_t bytes);

/** \brief The file's system identity by the descriptor (the osal_fileid_by_fd()
 * forward): on POSIX the dev+inode pair of fstat(), on Windows the volume serial
 * with the file index. Two identities from this accessor pair are equal iff the
 * system names the same file.
 *
 * \param fd  The descriptor to identify.
 * \param dev Receives the identity's first word (st_dev on POSIX).
 * \param ino Receives the identity's second word (st_ino on POSIX).
 * \return MDBX_SUCCESS or the error code. */
LIBMDBX_API int mdbx_tst_file_id_by_fd(mdbx_filehandle_t fd, uint64_t *dev, uint64_t *ino);

/** \brief The file's system identity by the name (the osal_fileid_by_path() forward):
 * the by-name counterpart of \ref mdbx_tst_file_id_by_fd, answering what the given
 * name points at now.
 *
 * \param path The file to identify.
 * \param dev  Receives the identity's first word (st_dev on POSIX).
 * \param ino  Receives the identity's second word (st_ino on POSIX).
 * \return MDBX_SUCCESS or the error code (ENOENT included - a name gone). */
LIBMDBX_API int mdbx_tst_file_id_by_path(const char *path, uint64_t *dev, uint64_t *ino);

/** \brief The calling thread's OS identity (the osal_thread_self() forward): the same
 * value the engine stores in a reader slot's tid field (where the sticky-thread mode
 * holds), so a test's own journal rows join with the engine's slot rows.
 * \return The thread's OS identity. */
LIBMDBX_API uint64_t mdbx_tst_thread_self(void);

/** \brief The reader-table slot journal hook of the engine: "the test installs the hook".
 *
 * When installed, the engine's slot-modifying sites (the seize of
 * mvcc_bind_slot(), the publication protocol of ro_seize(), the releases and
 * cleanups of the ending transactions, the clone's publish/rollback/bailout
 * and the kicks of the oldest-computation and the hsr) report every operation
 * into the test's function: \p site is a static literal naming the code
 * location, \p slot is the slot's index in the reader table, \p txnid is the
 * operation's txnid word (the word written, or the departing word a reset
 * erases), and \p begin_cycles/\p end_cycles are the two osal_cpu_cycles()
 * stamps of the operation's begin and end - the CPU's own counter, never the
 * OS timer ticks. The journal receives the events only for the operations
 * completed after the install: the \p fn/\p context pair must be installed
 * before the threads and environments that produce the events and must not
 * be changed while they run (plain stores, no locking). Uninstalled (the
 * default) the engine pays one pointer check and one begin-stamp check per
 * site; installing the receiver is the runtime enablement - the journal is
 * off until the install, no option-level activation. The engine's rows
 * exist only in the MDBX_DEBUG > 0 builds: at MDBX_DEBUG < 1 the engine's
 * sites are compiled out (no traces of the instrument in the engine's code)
 * and the journal degrades to the test's own rows. The `# leg:` marker of
 * the unit's journal file conflates the legs: hooks-off means no engine row
 * reached the journal - both the hook-less legs (MDBX_DEBUG < 1) and the
 * platforms whose cycle counter yields zeros (the all-zero begin stamps
 * never fire the events) land there; when in doubt, verify the build
 * configuration beside the marker. The tier discipline of
 * `@anchor:tests-agents-md-slot-journal` (tests/AGENTS.md).
 *
 * \param fn       The receiver, nullptr to uninstall.
 * \param context  The receiver's context, handed back as the first argument. */
typedef void (*MDBX_tst_rdt_journal_fn_t)(void *context, const char *site, unsigned slot, uint64_t txnid,
                                          uint64_t begin_cycles, uint64_t end_cycles);

/** \brief Installs (or uninstalls) the reader-table slot journal hook, see
 * MDBX_tst_rdt_journal_fn_t. */
LIBMDBX_API void mdbx_tst_journal_hook(MDBX_tst_rdt_journal_fn_t fn, void *context);

/** \brief Reads the CPU's own cycle counter (osal_cpu_cycles()): the same clock
 * the engine's journal-hook events are stamped with, for a test's own rows
 * and for the anchor pairs against CLOCK_MONOTONIC. Zeros on the legs
 * without a user-space counter. */
LIBMDBX_API uint64_t mdbx_tst_cpu_cycles(void);

/** \brief Restores the mmap limit previously overridden.
 *
 * \param previous  The value returned by mdbx_tst_override_mmap_limit(). */
LIBMDBX_API void mdbx_tst_restore_mmap_limit(uint64_t previous);

/** \brief Overrides the cgroupfs mount root for testing.
 *
 * Redirects the root that the process-memory-limit probe of
 * mdbx_get_sysraminfo() walks (the Linux cgroups), so a test can present
 * a fake cgroupfs tree deterministically. Dev-only and process-wide:
 * install narrowly around the checked call and restore immediately.
 *
 * \param path  The mount root to install, nullptr restores the default
 *              ("/sys/fs/cgroup"). The string must outlive the override. */
LIBMDBX_API void mdbx_tst_sysram_cgroup_root(const char *path);

/** \brief Overrides the /proc/self/cgroup file for testing.
 *
 * Redirects the file that the own-cgroup discovery of the
 * process-memory-limit probe reads (the Linux cgroups), so a test can
 * present the v1/hybrid hierarchy lines deterministically on any host,
 * the v2-only runners included. Dev-only and process-wide: install
 * narrowly around the checked calls and restore immediately.
 *
 * \param path  The file to read instead, nullptr restores the real
 *              "/proc/self/cgroup". The string must outlive the override. */
LIBMDBX_API void mdbx_tst_sysram_proc_cgroup_path(const char *path);

/** \brief Toggles the MDBX_SYSRAM_LEGACY report mode for testing.
 *
 * Flips the global that mdbx_get_sysraminfo() consults instead of the
 * MDBX_SYSRAM_LEGACY environment variable: the variable is read once at
 * the library initialization (like the other MDBX_* booleans), and the
 * in-process toggle of the test suite goes through this hook. Dev-only
 * and process-wide.
 *
 * \param enabled  The mode to install.
 * \returns        The previous mode, to restore when done. */
LIBMDBX_API bool mdbx_tst_sysram_report_legacy(bool enabled);

/** \brief Calls the engine's assume_ram_pages(): the RAM-derived estimate
 * behind the default database geometry.
 *
 * The engine computes the value once at the library initialization, so the
 * in-process geometry globals cannot show how a process's memory limit
 * would feed the fresh computation; this forward lets a test present a
 * fake limit (mdbx_tst_sysram_cgroup_root()) and pin the host-wide
 * contract of that computation, a database file need not fit in RAM.
 * Dev-only: a thin one-to-one forward, no logic of its own. */
LIBMDBX_API size_t mdbx_tst_assume_ram_pages(void);

/** \brief Reads the internal cursor state (the zone byte, stack top, index).
 *
 * Exposes the cursor state machine for characterization: the zone flags
 * (MDBX_TST_Z_*), the stack top (negative for a poor/hollow cursor)
 * and the current index at the top level.
 *
 * \param mc          The cursor to inspect.
 * \param zone_flags  Optional, receives the zone byte (MDBX_TST_Z_*).
 * \param top         Optional, receives the stack top.
 * \param ki_top      Optional, receives the index at the top level
 *                    (0 when the cursor is poor).
 * \return MDBX_SUCCESS or MDBX_EINVAL for a null cursor. */
LIBMDBX_API int mdbx_tst_cursor_state(const MDBX_cursor *mc, unsigned *zone_flags, int *top, unsigned *ki_top);

/** @} end of c_testing */

/* The scan4seq family (src/gc-scan4seq.h): the descending-list search for
 * a page number N whose neighbor N - seq is also in the list - the GC
 * reclaim candidate probe. The differential test
 * (tests/ut/details/details_scan4seq.c) drives every compiled variant through
 * these wrappers and cross-checks them against each other, the internal
 * checker and a written-from-spec oracle. */

/** \brief The identifiers of the scan4seq implementations.
 * \ingroup c_testing */
enum MDBX_tst_scan4seq_variant {
  /** The portable reference loop, always available. */
  MDBX_TST_SCAN4SEQ_FALLBACK = 0,
  /** The SSE2 variant, when compiled for an x86 target with SSE2. */
  MDBX_TST_SCAN4SEQ_SSE2 = 1,
  /** The AVX2 variant, when compiled with AVX2 codegen. */
  MDBX_TST_SCAN4SEQ_AVX2 = 2,
  /** The AVX-512BW variant, when compiled with AVX-512 codegen. */
  MDBX_TST_SCAN4SEQ_AVX512BW = 3,
  /** The runtime CPU dispatch (the resolver the engine itself uses),
   * always available. */
  MDBX_TST_SCAN4SEQ_IMPL = 4
};

/** \brief Reports the scan4seq variants available in this build and on this
 * CPU.
 *
 * A bit `1 << variant` is set when the variant is compiled in and the CPU
 * provides the required features (the runtime probe is done inside the
 * library, mirroring the resolver's own gates). The fallback bit is always
 * set.
 * \ingroup c_testing */
LIBMDBX_API unsigned mdbx_tst_scan4seq_variants_mask(void);

/** \brief Runs one scan4seq implementation over a descending list.
 *
 * \param variant  One of \ref MDBX_tst_scan4seq_variant; a not-available
 *                 variant returns nullptr.
 * \param range    The edge of the descending list: the address just past
 *                 its last element (the scan runs backwards from here).
 * \param len      The number of the list's pages.
 * \param seq      The sequence gap to look for (len - 1 for the neighbor).
 * \return The address of the found list element, or nullptr when no
 *         element pairs with the sequence gap.
 * \ingroup c_testing */
LIBMDBX_API uint32_t *mdbx_tst_scan4seq_variant(unsigned variant, uint32_t *range, size_t len, size_t seq);

/** \brief Runs the internal scan4seq consistency checker over a headed
 * page-number list (the size word at index 0, the descending pages after
 * it).
 *
 * \return The address of the element found by the checker's independent
 *         traversal, or nullptr when it finds no sequence pair.
 * \ingroup c_testing */
LIBMDBX_API const uint32_t *mdbx_tst_scan4seq_checker(const uint32_t *pnl, size_t seq);

/** \brief Runs the exact-length sequence search over a headed page-number
 * list (the size word at index 0, the descending pages after it).
 *
 * Unlike \ref mdbx_tst_scan4seq_variant, this returns only a sequence of
 * exactly `seq + 1` pages: a longer contiguous run is skipped as a whole, so
 * that it stays available to a larger request (the ALLOC_EXACTLY mode of the
 * page-sequence allocator).
 *
 * \return The address of the sequence's tail (the lowest page number), or
 *         nullptr when the list holds no sequence of exactly that length.
 * \ingroup c_testing */
LIBMDBX_API const uint32_t *mdbx_tst_scan4seq_exact(const uint32_t *pnl, size_t seq);

/** \brief Runs the gc_store_retired hook-replacement case matrix (the
 * gc-store-retired-growth-corruption regression scenario): crafted retired lists with an in-window
 * retired-pages growth injected by a cursor_put stub, FIFO/LIFO arms,
 * goodchunk windows - the REAL store loop from src/gc-store-retired.h is
 * compiled into the testing API unit with its callees stubbed.
 *
 * \return The number of failed internal checks (0 = pass).
 * \ingroup c_testing */
LIBMDBX_API int mdbx_tst_gc_store_retired_cases(void);

/* The GC dense-packing solver (src/gc-dense.h — dissolved back into
 * gc-put.c, the entry is MDBX_INTERNAL there): the closed-form solution
 * covering a `volume` of pages with at most `slots` GC records, cutting
 * chunks from the runs of the page-usage histogram. The differential test
 * (tests/ut/details/details_gc_dense_solve.c) drives it against an independent
 * exact per-run partition DP oracle. */

/** \brief The library's page header size in bytes (the layout constant
 * the GC slot-capacity arithmetic derives from). Pinned to the internal
 * PAGEHDRSZ by a STATIC_ASSERT in tests/api.c.
 * \ingroup c_testing */
#define MDBX_TST_PAGEHDRSZ 20u

/** \brief Runs the GC dense-packing solver (the gc-dense-solver-unbounded-stall closed form).
 *
 * \param slots           The available GC records/identifiers.
 * \param volume          The pages to cover.
 * \param hist_counts     The page-usage histogram: hist_counts[i] = the
 *                        runs of length i+1.
 * \param hist_end        The histogram boundary (the number of counters).
 * \param first_page      The capacity of a single-page-span chunk.
 * \param other_pages     The per-extra-page capacity of longer chunks.
 * \param solution_counts Out: the chunks per span (at least 31 entries).
 * \param solution_end    Out: the number of used span kinds.
 * \param found           Out: true when the volume is fully covered.
 * \return 0 on a completed solve, -2 when the internal solution
 *         self-check fails (never with correct inputs).
 * \ingroup c_testing */
LIBMDBX_API int mdbx_tst_gc_dense_pack(size_t slots, size_t volume, const uint32_t *hist_counts, unsigned hist_end,
                                       size_t first_page, size_t other_pages, uint32_t *solution_counts,
                                       unsigned *solution_end, bool *found);

/* The white-box migration seams (issue https://github.com/Mithril-mine/libmdbx-devel/issues/519): read-only
 * introspection of the internal state and the build-configuration values that the legacy white-box units reached by
 * including src/internals.h. The derived/layout values are computed inside tests/api.c from the real definitions
 * (drift-proof by construction); the semantic mirrors are the MDBX_TST_*
 * macros pinned by STATIC_ASSERT_MSG in tests/api.c. */

/** \brief The number of the meta pages in the data file (the internal
 * NUM_METAS). Pinned to the internal value by a STATIC_ASSERT in tests/api.c.
 * \ingroup c_testing */
#define MDBX_TST_NUM_METAS 3

/** \brief Reports the build configuration's MDBX_AVOID_MSYNC option.
 *
 * Non-zero when the persistence of write-mapped dirty pages is routed
 * through explicit writes instead of msync() - the mode where per-commit
 * whole-mapping flushes must not happen.
 * \return The option's value, 0 or 1.
 * \ingroup c_testing */
LIBMDBX_API int mdbx_tst_config_avoid_msync(void);

/** \brief Reports the build configuration's MDBX_MMAP_NEEDS_JOLT option.
 *
 * Non-zero when write-mapped memory needs an explicit MS_ASYNC "jolt" to
 * become visible/persistable (e.g. macOS/BSD/Windows), so one cheap async
 * msync per no-sync commit is the designed behavior there.
 * \return The option's value, 0 or 1.
 * \ingroup c_testing */
LIBMDBX_API int mdbx_tst_config_mmap_needs_jolt(void);

/** \brief Reports the build configuration's MDBX_ENABLE_EXCLUSIVE_FASTPATH
 * option.
 *
 * Non-zero when the MDBX_EXCLUSIVE mode keeps the normal (shareable) i/o
 * handles - the overlapped write-through and dsync ones - and enforces
 * exclusivity by the constant byte-range locks.
 * \return The option's value, 0 or 1.
 * \ingroup c_testing */
LIBMDBX_API int mdbx_tst_config_exclusive_fastpath(void);

/** \brief Reads the data-file mapping's geometry.
 *
 * A read-only introspection of the internal dxb_mmap: the base address,
 * the mapping length (NOT a size of the file nor DB) and the currently
 * recorded/mapped size. The address-range seams (reserving the range right
 * after the mapping, checking that a resize moved nothing) need the base
 * and the limit; the "recorded size must not exceed the mapping" contract
 * compares the current size against the limit.
 *
 * \param env      The environment to inspect.
 * \param base     Optional, receives the mapping base address.
 * \param limit    Optional, receives the mapping length in bytes.
 * \param current  Optional, receives the recorded (mapped) size in bytes.
 * \return MDBX_SUCCESS or MDBX_EINVAL for a null handle.
 * \ingroup c_testing */
LIBMDBX_API int mdbx_tst_env_mapping(const MDBX_env *env, void **base, size_t *limit, size_t *current);

/** \brief Reads the steady checkpoint of the environment's meta-pages.
 *
 * Reports the checkpoint recovery would prefer and whether it is steady — the
 * durability state a defragmentation must not degrade: if the meta-pages held a
 * steady checkpoint when it started, it leaves one behind, and the truncation
 * of the datafile follows a steady checkpoint while it runs.
 *
 * \param env        The environment to inspect.
 * \param txnid      Optional, receives the txnid of the preferred checkpoint.
 * \param is_steady  Optional, receives non-zero when that checkpoint is steady.
 * \return MDBX_SUCCESS or MDBX_EINVAL for a null handle.
 * \ingroup c_testing */
LIBMDBX_API int mdbx_tst_env_steady_checkpoint(const MDBX_env *env, uint64_t *txnid, int *is_steady);

/** \brief Issues the plain grow request of the datafile mapping, exactly as
 * txn_setup_primal() does when a read txn starts with a snapshot larger than
 * the mapping it saw.
 *
 * txn_setup_primal() checks the snapshot against the mapping without the
 * remap-lock, so by the time this request runs, another thread may have grown
 * the mapping past the requested size; such a stale request must not reduce
 * the mapping.
 *
 * \param env        The environment, opened.
 * \param used_pgno  The first unallocated page of the snapshot.
 * \param size_pgno  The datafile size of the snapshot, in pages.
 * \return The result of the internal dxb_resize(), or MDBX_EINVAL for a bad
 *         handle, used_pgno > size_pgno or a size beyond the mapping limit.
 * \ingroup c_testing */
LIBMDBX_API int mdbx_tst_dxb_grow(MDBX_env *env, uint64_t used_pgno, uint64_t size_pgno);

/** \brief Reads the slot's sequence counter of the environment's dbi registry
 * (env->dbi_seqs[dbi]) with acquire semantics - the publication edge the
 * non-locking dbi consumers pair their config reads with.
 *
 * Read-only introspection of the registry's publication edges: a change of
 * the returned value is how a rebind (dbi_rebind()), a close (dbi_close_locked(),
 * dbi_update()), a re-issue (the clone leg of dbi_open_locked()) or a
 * rollback restore (dbi_rebind_rollback()) becomes observable from outside
 * the library. For the dbi-slot publication legs of the issue
 * https://github.com/Mithril-mine/libmdbx-devel/issues/1094 unit.
 *
 * \param env  The environment to inspect.
 * \param dbi  The slot number, below the environment's maps limit.
 * \return The slot's sequence counter value, 0 for a bad handle or an
 *         out-of-range slot.
 * \ingroup c_testing */
LIBMDBX_API uint32_t mdbx_tst_dbi_seq(const MDBX_env *env, size_t dbi);

/** \brief Arms the hold of the environment's next shared-slot fill
 * (tbl_setup_ifneed_shared(), src/table.c): the entrant that finds the arm
 * consumes it, reports itself via \ref mdbx_tst_dbi_fill_hold_hit() and spins
 * until \ref mdbx_tst_dbi_fill_hold_release(), holding the window between the
 * fill's baseline read of the slot's sequence and its stores - so the unit
 * (dbi-slot-clc-publication-gh1094, the issue
 * https://github.com/Mithril-mine/libmdbx-devel/issues/1094) lands a complete
 * concurrent rebind inside it, forcing the fill-vs-rebind interleave
 * deterministically: the resumed fill's plain stores land after the rebind's
 * per-field ones and the post-bracket sequence read detects the drift.
 * Arming resets the hit and release words. The hold is honored by an entrant
 * whose fill happens-after this arming (the consult's relaxed load may miss
 * an arm raised concurrently with an entrant already in flight): start or
 * release the victim's trigger after arming, as the unit does.
 *
 * The injectors are a debug instrument: the engine's machinery exists only in
 * the MDBX_DEBUG > 0 builds (the TST_RDT_JOURNAL tier discipline of
 * `@anchor:tests-agents-md-dbi-holds`, tests/AGENTS.md) - at MDBX_DEBUG < 1
 * the arm/hit/release trio answers MDBX_ENOSYS and the units degrade to the
 * unforced legs (the honest injectors-off leg marker).
 * \param env  The environment whose fills to hold.
 * \return MDBX_SUCCESS, or MDBX_EINVAL for a null environment.
 * \ingroup c_testing */
LIBMDBX_API int mdbx_tst_dbi_fill_hold_arm(MDBX_env *env);

/** \brief Reports whether the entrant armed by \ref mdbx_tst_dbi_fill_hold_arm()
 * has reached the hold inside the shared-slot fill already. The test polls it
 * with a deadline of its own - the held entrant waits for the release, not
 * for the poll.
 * \return MDBX_RESULT_TRUE once the held entrant reported itself,
 *   MDBX_RESULT_FALSE until then, or MDBX_EINVAL for a null environment.
 * \ingroup c_testing */
LIBMDBX_API int mdbx_tst_dbi_fill_hold_hit(const MDBX_env *env);

/** \brief Releases the hold armed by \ref mdbx_tst_dbi_fill_hold_arm(): the
 * held fill resumes, its stores landing after whatever the test ran inside
 * the held window. Releasing with no hold pending is harmless.
 * \return MDBX_SUCCESS, or MDBX_EINVAL for a null environment.
 * \ingroup c_testing */
LIBMDBX_API int mdbx_tst_dbi_fill_hold_release(MDBX_env *env);

/** \brief Arms the hold of the environment's next rebind (dbi_rebind(),
 * src/dbi.c): the entrant that finds the arm consumes it, reports itself via
 * \ref mdbx_tst_dbi_rebind_hold_hit() and spins until
 * \ref mdbx_tst_dbi_rebind_hold_release(), holding the mid-rebind window
 * between the poison-window bump of the slot's sequence and the rebind's
 * config stores - the slot reads DB_POISON with the bumped sequence while
 * the hold keeps, so the unit lands the raced fill (and its repair's
 * poison-wait leg, tbl_slot_repair()) inside it. Arming resets the hit and
 * release words. The hold is honored by an entrant whose rebind
 * happens-after this arming: start the victim after arming, as the unit does.
 *
 * The injectors are a debug instrument: at MDBX_DEBUG < 1 the arm/hit/release
 * trio answers MDBX_ENOSYS (see the fill hold above and
 * `@anchor:tests-agents-md-dbi-holds` of tests/AGENTS.md).
 * \param env  The environment whose rebinds to hold.
 * \return MDBX_SUCCESS, or MDBX_EINVAL for a null environment.
 * \ingroup c_testing */
LIBMDBX_API int mdbx_tst_dbi_rebind_hold_arm(MDBX_env *env);

/** \brief Reports whether the entrant armed by
 * \ref mdbx_tst_dbi_rebind_hold_arm() has reached the hold inside dbi_rebind()
 * already. The test polls it with a deadline of its own - the held entrant
 * waits for the release, not for the poll.
 * \return MDBX_RESULT_TRUE once the held entrant reported itself,
 *   MDBX_RESULT_FALSE until then, or MDBX_EINVAL for a null environment.
 * \ingroup c_testing */
LIBMDBX_API int mdbx_tst_dbi_rebind_hold_hit(const MDBX_env *env);

/** \brief Releases the hold armed by \ref mdbx_tst_dbi_rebind_hold_arm(): the
 * held rebind resumes its config stores and publication. Releasing with no
 * hold pending is harmless.
 * \return MDBX_SUCCESS, or MDBX_EINVAL for a null environment.
 * \ingroup c_testing */
LIBMDBX_API int mdbx_tst_dbi_rebind_hold_release(MDBX_env *env);

/** \brief Reads the readahead anchor edge in bytes.
 *
 * The internal readahead anchor packs the enable-bit in its LSB and the
 * edge page number shifted left by one; this accessor returns the edge
 * (the anchor shifted right by one) multiplied by the page size - the
 * value the test's "the readahead edge must lie within the mapping"
 * checks compare against the mapping's current size.
 *
 * \param env  The environment to inspect.
 * \return The edge in bytes, or 0 for a null handle / no lock table.
 * \ingroup c_testing */
LIBMDBX_API uint64_t mdbx_tst_env_readahead_bytes(const MDBX_env *env);

/** \brief Reads the environment's data-file i/o handles.
 *
 * The overlapped write-through handle (Windows only: on the other platforms
 * the internal field does not exist and 0 is reported), the dsync handle
 * and the handle the meta pages are written through. The exclusive-fastpath
 * characterization checks that a durable exclusive environment opens the
 * very same handles as a non-exclusive one (the overlapped and the dsync
 * ones) and that meta goes through the dsync handle.
 *
 * \param env            The environment to inspect.
 * \param overlapped_fd  Optional, receives the overlapped write-through
 *                       handle (always 0 on non-Windows platforms).
 * \param dsync_fd       Optional, receives the dsync handle.
 * \param fd4meta        Optional, receives the meta-write handle.
 * \return MDBX_SUCCESS or MDBX_EINVAL for a null handle.
 * \ingroup c_testing */
LIBMDBX_API int mdbx_tst_env_io_fds(const MDBX_env *env, mdbx_filehandle_t *overlapped_fd, mdbx_filehandle_t *dsync_fd,
                                    mdbx_filehandle_t *fd4meta);

/** \brief Reads the write transaction's loose-page accounting in one call.
 *
 * The internal loose counter and the actual length of the loose-pages
 * chain (walked through the engine's own page_next() linkage at the start
 * of the entries): the characterization seam for the loose-counter
 * contract - the counter must always equal the number of the linked
 * pages, at every exit point of a nested-transaction begin.
 *
 * \param txn      The write transaction to inspect.
 * \param counter  Optional, receives the internal loose-pages counter.
 * \param linked   Optional, receives the number of pages actually linked
 *                 in the transaction's loose-pages chain.
 * \return MDBX_SUCCESS or MDBX_EINVAL for a null handle.
 * \ingroup c_testing */
LIBMDBX_API int mdbx_tst_txn_loose_pages(const MDBX_txn *txn, size_t *counter, size_t *linked);

/** \brief The resolved locking scheme of this build.
 *
 * Returns the internal `MDBX_LOCKING` value (1988, 2001, 2008, SYSV or
 * WIN32FILES): the runtime counterpart of the compile-time configuration,
 * for the tests whose scenario depends on the locking flavor.
 * \ingroup c_testing */
LIBMDBX_API int mdbx_tst_config_locking_scheme(void);

/** \brief The offset of the subtable root field inside a `tree_t` record.
 *
 * Computed via `offsetof()` from the live definition, so a layout drift
 * is impossible by construction (the subtree-root-corrupt-gh0017
 * diagnostic writes through this offset).
 * \ingroup c_testing */
LIBMDBX_API size_t mdbx_tst_tree_offset_root(void);

/** \brief The offset of `rdt_length` inside the lock file's `lck_t`.
 *
 * Computed via `offsetof()` from the live definition (the
 * rdt-length-clamp-gh0079 diagnostic writes through this offset).
 * \ingroup c_testing */
LIBMDBX_API size_t mdbx_tst_lck_offset_rdt_length(void);

/** \brief The offset of `cached_oldest_txnid` inside the lock file's `lck_t`.
 *
 * Computed via `offsetof()` from the live definition (the
 * cached-oldest-clamp-gh0081 diagnostic writes through this offset).
 * \ingroup c_testing */
LIBMDBX_API size_t mdbx_tst_lck_offset_cached_oldest_txnid(void);

/** \brief The offset of `rdt_refresh_flag` inside the lock file's `lck_t`.
 *
 * Computed via `offsetof()` from the live definition (the
 * cached-oldest-clamp-gh0081 diagnostic writes through this offset).
 * \ingroup c_testing */
LIBMDBX_API size_t mdbx_tst_lck_offset_rdt_refresh_flag(void);

/** \brief The offset of the reader-table (`rdt[]`) inside the lock file's `lck_t`.
 *
 * Computed via `offsetof()` from the live definition. The lock file's mapping
 * covers the file from offset 0 (the osal_mmap() call of lck_setup()), so the
 * in-mapping offset is the file offset: the reader-slot diagnostics' file
 * instruments (the gh1048 slot journal's discriminator and file-tap) place the
 * slots' words through this offset, the slot stride and the word's offset.
 * \ingroup c_testing */
LIBMDBX_API size_t mdbx_tst_lck_offset_rdt(void);

/** \brief The size of one reader-table slot (`reader_slot_t` of src/layout-lck.h):
 * the stride between the consecutive slots' words in the lock file.
 * \ingroup c_testing */
LIBMDBX_API size_t mdbx_tst_reader_slot_stride(void);

/** \brief The offset of `txnid` inside `reader_slot_t`: the word the reader-slot
 * diagnostics watch (the raw zero with a published pid is the hunted shape).
 * \ingroup c_testing */
LIBMDBX_API size_t mdbx_tst_reader_slot_txnid_offset(void);

/** \brief The "nothing changed" refresh signature of the reader table.
 *
 * Returns the internal `NOTHING_CHANGED_SIGNATURE` value (the single
 * definition lives in src/layout-lck.h and is returned by name), so a
 * signature drift is impossible by construction.
 * \ingroup c_testing */
LIBMDBX_API uint32_t mdbx_tst_lck_refresh_none(void);

/** \brief Copies the opaque bytes of the environment's write-lock mutex.
 *
 * A read-only introspection for the dead-owner diagnostics: the contents
 * of `lck->wrt_lock` (a process-shared pthread mutex, a semaphore or the
 * owner word of the `FUTEX` scheme - the generation `{stamp31, pid32}` and
 * the waiters flag in its top bit) are copied into the caller's buffer, up to
 * `cap` bytes, and the number of actually copied bytes is returned. A negative
 * value means there is no lock mapping to read from.
 *
 * \param env  The environment to inspect.
 * \param buf  The destination buffer, at least `cap` bytes.
 * \param cap  The buffer capacity.
 * \return The number of copied bytes, or a negative value when the
 *   environment has no lock mapping (always so on the WIN32FILES locking
 *   scheme, where no opaque mutex exists).
 * \ingroup c_testing */
LIBMDBX_API ptrdiff_t mdbx_tst_lck_wrt_lock_bytes(const MDBX_env *env, void *buf, size_t cap);

/** \brief Replaces a lock object of the lock file by the given bytes, the
 * opposite of \ref mdbx_tst_lck_wrt_lock_bytes(). With the image of a mutex
 * held by a chosen thread a test plants what a dead owner leaves behind,
 * whatever the insides of the mutex are. The lock is replaced
 * unconditionally: nobody may use it meanwhile. For the posix2001-owner unit.
 *
 * \param env  The environment whose lock file to change.
 * \param reader_table  The lock of the reader table instead of the write one.
 * \param buf  The new bytes.
 * \param bytes  Their number, which must be the size of the lock object.
 * \return MDBX_SUCCESS, or MDBX_EINVAL for a null environment, another size, or
 *   when there is no lock object (no lock file, the WIN32FILES scheme).
 * \ingroup c_testing */
LIBMDBX_API int mdbx_tst_lck_poke_lock_bytes(const MDBX_env *env, bool reader_table, const void *buf, size_t bytes);

/** \brief Forgets the write transaction left by a dead thread, for the
 * environment to be closed.
 *
 * Unless the lock is recovered after the death of its owner, the close is
 * refused with MDBX_BUSY for ever, so the memory is leaked, and on Windows the
 * files can not be deleted. For the thread-id-gh1320 unit.
 *
 * \param env  The environment, it is good for the close only afterwards.
 * \ingroup c_testing */
LIBMDBX_API void mdbx_tst_env_forget_writer(MDBX_env *env);

/** \brief Probes the process-liveness byte of the lock file for the given
 * pid (the internal \ref lck_livepid_check wrapper for testing).
 * \param env  The environment whose lock file to probe.
 * \param pid  The process id to check.
 * \return MDBX_RESULT_TRUE (alive), MDBX_RESULT_FALSE (dead), or an error.
 * \ingroup c_testing */
LIBMDBX_API int mdbx_tst_lck_livepid_check(const MDBX_env *env, uint32_t pid);

/** \brief Plants a dead holder's word into the FUTEX flavor's write-txn
 * mutex: the given pid with the stamp zero, which no live process carries -
 * the leftover a crashed holder leaves behind, in particular when the kernel
 * re-uses its pid. With `waiters`, the word carries the flag that a waiter
 * leaves on it when it stops waiting without a wake: a takeover of the word
 * must not depend on the flag's absence. The word is replaced unconditionally:
 * the environment is expected to be idle (no write transaction anywhere).
 * For the dead-owner regressions of the dead-owner unit that are specific to
 * this flavor.
 * \param env  The environment whose lock file's word to replace.
 * \param pid  The process id the planted word names.
 * \param waiters  Whether the planted word carries the waiters flag.
 * \return MDBX_SUCCESS on the FUTEX flavor, MDBX_EINVAL for a null
 *   environment or without a lock file there, MDBX_ENOSYS on every other
 *   locking flavor - the stubs refuse unconditionally, a null environment
 *   included (see `lck_poke_wrt_owner()` in src/lck.h).
 * \ingroup c_testing */
LIBMDBX_API int mdbx_tst_lck_poke_wrt_owner(const MDBX_env *env, uint32_t pid, bool waiters);

/** \brief Plants the holder's liveness word into the FUTEX flavor's
 * reader-table mutex, the one a read-only transaction takes
 * (`lck_rdt_lock()`): the given pid with the stamp zero, which no live
 * process carries - the leftover a crashed holder leaves behind (in
 * particular when the kernel re-uses its pid), or a live sibling's pid
 * naming a word its liveness byte holds. The word is replaced
 * unconditionally: the environment is expected to be idle (no read
 * transaction anywhere, no acquisition running), for the acquisition the
 * word drives is the busy-ladders' one of the same cold path the write-txn
 * mutex takes (src/lck-futex.c). For the reader-table leg of the
 * busy-ladders unit
 * (https://github.com/Mithril-mine/libmdbx-devel/issues/733).
 * \param env  The environment whose lock file's word to replace.
 * \param pid  The process id the planted word names.
 * \return MDBX_SUCCESS on the FUTEX flavor, MDBX_EINVAL for a null
 *   environment or without a lock file there, MDBX_ENOSYS on every other
 *   locking flavor - the stubs refuse unconditionally, a null environment
 *   included (see `lck_poke_rdt_owner()` in src/lck.h).
 * \ingroup c_testing */
LIBMDBX_API int mdbx_tst_lck_poke_rdt_owner(const MDBX_env *env, uint32_t pid);

/** \brief Arms the FUTEX flavor's busy-ladder injection for the liveness
 * probe (src/lck-futex.c, the cold acquisition alone): the next `count`
 * probes the environment's acquisitions run answer `err` - an "unknown" of
 * the probe's ladder - instead of the F_GETLK's answer, which no test can
 * fail from the outside. Each fired probe consumes one of the count; zero
 * count disarms. The injection knows nothing of the probe-bus: it works in
 * the builds without MDBX_PROBES, and an armed FAULT site of the same
 * answer point overrides it. The consumption is not atomic: the hook arms
 * a test-driven, serialized use - a test must not leave the injection
 * armed across concurrent acquisitions of other threads. For the
 * busy-ladders unit
 * (https://github.com/Mithril-mine/libmdbx-devel/issues/733).
 * \param env  The environment whose acquisitions to inject.
 * \param err  The chosen error the probes answer; an "alive"/"dead" answer
 *   (MDBX_RESULT_TRUE/MDBX_RESULT_FALSE) is refused.
 * \param count  How many of the next probes answer `err`, zero disarms.
 * \return MDBX_SUCCESS, or MDBX_EINVAL for a null environment or an answer
 *   that is not an error.
 * \ingroup c_testing */
LIBMDBX_API int mdbx_tst_lck_inject_probe_err(const MDBX_env *env, int err, unsigned count);

/** \brief Arms the FUTEX flavor's busy-ladder injection for the wait
 * primitive (src/lck-futex.c, the cold acquisition alone): the next `count`
 * waits the environment's acquisitions run answer `err` instead of the
 * primitive's own result, which no test can fail from the outside. Each
 * fired wait consumes one of the count; zero count disarms. The injection
 * knows nothing of the probe-bus: it works in the builds without
 * MDBX_PROBES, and an armed FAULT site of the same answer point overrides
 * it. The consumption is not atomic: the hook arms a test-driven,
 * serialized use - a test must not leave the injection armed across
 * concurrent acquisitions of other threads. For the busy-ladders unit
 * (https://github.com/Mithril-mine/libmdbx-devel/issues/733).
 * \param env  The environment whose acquisitions to inject.
 * \param err  The chosen error the waits answer; a non-error of the wait
 *   (MDBX_SUCCESS, ETIMEDOUT, EINTR) is refused - the latter two on the
 *   FUTEX flavor alone: on the other locking flavors the hook is inert,
 *   the armed state is never consumed.
 * \param count  How many of the next waits answer `err`, zero disarms.
 * \return MDBX_SUCCESS, or MDBX_EINVAL for a null environment or a
 *   non-error answer.
 * \ingroup c_testing */
LIBMDBX_API int mdbx_tst_lck_inject_wait_err(const MDBX_env *env, int err, unsigned count);

/** \brief Arms the one-shot delay of the process's choice of the fcntl
 * op-codes (src/lck-posix.c, the OFD-locks builds alone): the next entrant
 * into the choice sleeps `ms` milliseconds between the word's zero-load and
 * the publishing CAS, so the regression unit (first-open-choice-race-gh0891)
 * hits the choice's race window deterministically instead of statistically -
 * the racing entries and a fork land inside it together. The delay is
 * consumed by the entrant that consults it (a child forked in the window
 * inherits no armed delay); zero disarms. A zero call doubles as the
 * availability probe, for the choice exists only where the OFD locks are
 * compiled in.
 * \param ms  The delay of the next choice, in milliseconds; zero disarms.
 * \return MDBX_SUCCESS, or MDBX_ENOSYS in a build without the op-codes'
 *   choice (where the choice does not exist, the engine's leg answers
 *   MDBX_ENOSYS).
 * \ingroup c_testing */
LIBMDBX_API int mdbx_tst_lck_choice_delay(unsigned ms);

/** \brief Arms the hold of the next lck_op() entry (src/lck-posix.c, the
 * OFD-locks builds alone): the entrant that finds the arm consumes it,
 * reports itself and spins until \ref mdbx_tst_lck_op_hold_release(),
 * holding the window between the caller's capture of the fcntl op-code and
 * lck_op()'s decisions - so the regression unit
 * (first-open-choice-race-gh0891) lands \ref mdbx_tst_lck_fcntl_ops_downgrade()
 * inside a liveness probe deterministically. Arming resets the hit word.
 * The hold is honored by an entrant whose lck_op() call happens-after this
 * arming (the consult's relaxed load may miss an arm raised concurrently
 * with an entry already in flight): start the victim after arming, as the
 * unit does.
 * \return MDBX_SUCCESS, or MDBX_ENOSYS in a build without the op-codes'
 *   choice (no OFD locks, Windows).
 * \ingroup c_testing */
LIBMDBX_API int mdbx_tst_lck_op_hold_arm(void);

/** \brief Reports whether the entrant armed by \ref mdbx_tst_lck_op_hold_arm()
 * has reached the hold inside lck_op() already. The test polls it with a
 * deadline of its own - the held entrant waits for the release, not for the
 * poll.
 * \return MDBX_RESULT_TRUE once the held entrant reported itself,
 *   MDBX_RESULT_FALSE until then, or MDBX_ENOSYS in a build without the
 *   op-codes' choice (no OFD locks, Windows).
 * \ingroup c_testing */
LIBMDBX_API int mdbx_tst_lck_op_hold_hit(void);

/** \brief Releases the hold armed by \ref mdbx_tst_lck_op_hold_arm(): the
 * held entrant resumes its lck_op() call. Releasing with no hold pending is
 * harmless.
 * \return MDBX_SUCCESS, or MDBX_ENOSYS in a build without the op-codes'
 *   choice (no OFD locks, Windows).
 * \ingroup c_testing */
LIBMDBX_API int mdbx_tst_lck_op_hold_release(void);

/** \brief Performs the forced OFD-to-classic downgrade of the one-shot word
 * (src/lck-posix.c): the same CAS of the whole word as the engine's real
 * downgrade (lck_op()'s ENOSYS/EINVAL fallback), so the regression unit's
 * held probe races a real-shaped kind-flip between its capture of the
 * op-code and the call's decision.
 * \return MDBX_SUCCESS if the classic triple was published,
 *   MDBX_NOTFOUND if the word was not the OFD triple and nothing was
 *   done - the process runs the classic leg already, or the choice has not
 *   been made yet (the word is still zero) and there was no OFD choice to
 *   flip - or MDBX_ENOSYS in a build without the op-codes' choice (no OFD
 *   locks, Windows).
 * \ingroup c_testing */
LIBMDBX_API int mdbx_tst_lck_fcntl_ops_downgrade(void);

/** \brief Reports whether the process's one-shot choice of the fcntl
 * op-codes (src/lck-posix.c, the OFD-locks builds alone) is still unchosen:
 * the word is zero and the next entrant into the choice makes it with the
 * debug flags of its moment. Read-only - unlike
 * \ref mdbx_tst_lck_fcntl_ops_downgrade() the word is never written, so a
 * probe does not disturb the state it reports: the regression unit
 * (first-open-choice-race-gh0891) asks for the state the forked children
 * inherit, and the ask must not choose instead.
 * \return MDBX_RESULT_TRUE while the word is unchosen, MDBX_RESULT_FALSE
 *   once a triple is published (this process made the choice already - an
 *   open ran in it, e.g. a sibling unit's in a whole-binary entry), or
 *   MDBX_ENOSYS in a build without the op-codes' choice (no OFD locks,
 *   Windows).
 * \ingroup c_testing */
LIBMDBX_API int mdbx_tst_lck_fcntl_ops_unchosen(void);

/** \brief Runs the FUTEX flavor's heal of the crash leftovers - the one an
 * open of the process performs (src/lck-futex.c) - with the first waiter of
 * another process played inside it: between the heal's read of the lock
 * words and the release of them, the waiter's flag is raised on the
 * write-lock word by a CAS of the value just read, and the liveness probe
 * answers "dead". A heal that frees a word only as it read it before the
 * probe leaves the leftover in place, with the flag on it. The leftover is
 * planted by \ref mdbx_tst_lck_poke_wrt_owner() beforehand, with the pid of
 * the calling process - the heal frees only the words that carry this
 * process' pid with another stamp - and the environment is expected to be
 * idle (no write transaction anywhere).
 * \param env  The environment whose lock file's words to heal.
 * \return MDBX_SUCCESS on the FUTEX flavor, MDBX_EINVAL for a null
 *   environment or without a lock file there, MDBX_ENOSYS on every other
 *   locking flavor - the stubs refuse unconditionally, a null environment
 *   included (see `lck_heal_raced_by_waiter()` in src/lck.h).
 * \ingroup c_testing */
LIBMDBX_API int mdbx_tst_lck_heal_raced_by_waiter(const MDBX_env *env);

/* ------------------------------------------------------------------------ */
/* The pnl/rkl/txl algorithm engines (issue https://github.com/Mithril-mine/libmdbx-devel/issues/519 stage 4).
 *
 * The deepest white-box characterizations (details_pnl.c++, details_rkl.c++)
 * exercise the pnl/rkl/txl engines through this mirror: thin one-to-one
 * forwards of the live linked functions, opaque instance handles for the
 * internal record types, and narrow accessors for the corruption-pokes
 * that drive the defensive branches. No implementation code is copied -
 * every call reaches the real engine (see tests/AGENTS.md,
 * `@anchor:tests-agents-md-testing-api`). */

/** \brief The mirror of the internal `MAX_TXNID`.
 * Pinned to the live definition by a STATIC_ASSERT in tests/api.c.
 * \ingroup c_testing */
#define MDBX_TST_MAX_TXNID UINT64_C(0xFFFFFFFEFFFFFFFF)

/** \brief The mirror of the internal `MIN_TXNID`.
 * Pinned to the live definition by a STATIC_ASSERT in tests/api.c.
 * \ingroup c_testing */
#define MDBX_TST_MIN_TXNID UINT64_C(1)

/** \brief The mirror of the internal `INVALID_TXNID`.
 * Pinned to the live definition by a STATIC_ASSERT in tests/api.c.
 * \ingroup c_testing */
#define MDBX_TST_INVALID_TXNID UINT64_MAX

/** \brief Opaque storage for an instance of the internal `rkl_t` record.
 *
 * The payload is pinned to the internal type's `sizeof` by a STATIC_ASSERT
 * in tests/api.c, so a layout drift is a build break. The record holds one
 * pointer, so its size follows the address width: the handle repeats the
 * record's shape, fifteen 64-bit units and one pointer-width word, and the
 * exact pin holds on every target. The layout knowledge itself stays
 * inside the testing API (see tests/AGENTS.md,
 * `@anchor:tests-agents-md-testing-api`). Instances are created and
 * initialized by \ref mdbx_tst_rkl_init and released by
 * \ref mdbx_tst_rkl_destroy - no engine state is allocated by the handle
 * itself.
 * \ingroup c_testing */
typedef struct MDBX_tst_rkl {
  uint64_t aligned_opaque[15];
  uintptr_t pointer_sized_opaque;
} MDBX_tst_rkl_t;

/** \brief Opaque storage for an instance of the internal `rkl_iter_t`.
 *
 * The payload is pinned to the internal type's `sizeof` by a STATIC_ASSERT
 * in tests/api.c, so a layout drift is a build break. The record holds one
 * pointer and two `unsigned` counters, so its size follows the address
 * width: the handle repeats the record's shape, one pointer-width word and
 * two unsigned words, and the exact pin holds on every target. Iterators
 * are produced by \ref mdbx_tst_rkl_iterator and \ref mdbx_tst_rkl_find.
 * \ingroup c_testing */
typedef struct MDBX_tst_rkl_iter {
  uintptr_t pointer_sized_opaque;
  unsigned unsigned_opaque[2];
} MDBX_tst_rkl_iter_t;

/** \brief The mirror of the internal `rkl_hole_t` result.
 *
 * The internal type is returned by value from \ref mdbx_tst_rkl_hole and
 * read field-wise by the hole-scan characterizations; the mirror is pinned
 * to the internal type's `sizeof` and field offsets by STATIC_ASSERTs in
 * tests/api.c.
 * \ingroup c_testing */
typedef struct MDBX_tst_rkl_hole {
  uint64_t begin;
  uint64_t end;
} MDBX_tst_rkl_hole_t;

/** \brief Forwards the live rkl_init(): brings a handle to the empty state.
 * \ingroup c_testing */
LIBMDBX_API void mdbx_tst_rkl_init(MDBX_tst_rkl_t *rkl);

/** \brief Forwards the live rkl_destroy(): releases the list's resources.
 * \ingroup c_testing */
LIBMDBX_API void mdbx_tst_rkl_destroy(MDBX_tst_rkl_t *rkl);

/** \brief Forwards the live rkl_clear_and_shrink(): empties the list and
 * collapses an external buffer back to the inplace one.
 * \ingroup c_testing */
LIBMDBX_API void mdbx_tst_rkl_clear_and_shrink(MDBX_tst_rkl_t *rkl);

/** \brief Forwards the live rkl_empty() (the solid-interval emptiness).
 * \ingroup c_testing */
LIBMDBX_API bool mdbx_tst_rkl_empty(const MDBX_tst_rkl_t *rkl);

/** \brief Forwards the live rkl_check(): the defensive validity invariant.
 * \ingroup c_testing */
LIBMDBX_API bool mdbx_tst_rkl_check(const MDBX_tst_rkl_t *rkl);

/** \brief Forwards the live rkl_len(): the number of the list elements.
 * \ingroup c_testing */
LIBMDBX_API size_t mdbx_tst_rkl_len(const MDBX_tst_rkl_t *rkl);

/** \brief Forwards the live rkl_lowest().
 * \ingroup c_testing */
LIBMDBX_API uint64_t mdbx_tst_rkl_lowest(const MDBX_tst_rkl_t *rkl);

/** \brief Forwards the live rkl_highest().
 * \ingroup c_testing */
LIBMDBX_API uint64_t mdbx_tst_rkl_highest(const MDBX_tst_rkl_t *rkl);

/** \brief Forwards the live rkl_push(): adds an id, extends solid/list.
 * \ingroup c_testing */
LIBMDBX_API int mdbx_tst_rkl_push(MDBX_tst_rkl_t *rkl, uint64_t id);

/** \brief Forwards the live rkl_pop(): removes and returns the extreme id.
 * \ingroup c_testing */
LIBMDBX_API uint64_t mdbx_tst_rkl_pop(MDBX_tst_rkl_t *rkl, bool highest_not_lowest);

/** \brief Forwards the live rkl_reserve(): grows the list's buffer.
 * \ingroup c_testing */
LIBMDBX_API int mdbx_tst_rkl_reserve(MDBX_tst_rkl_t *rkl, size_t wanna_size);

/** \brief Forwards the live rkl_resize().
 *
 * The file-static engine function is un-hidden (declared in src/rkl.h)
 * for this mirror: the shrink-failure (MDBX_PROBLEM) path and the
 * inplace-buffer collapses are unreachable through \ref
 * mdbx_tst_rkl_reserve, which guards `wanna_size` by the length.
 * \ingroup c_testing */
LIBMDBX_API int mdbx_tst_rkl_resize(MDBX_tst_rkl_t *rkl, size_t wanna_size);

/** \brief Forwards the live rkl_merge(): merges src into dst.
 * \ingroup c_testing */
LIBMDBX_API int mdbx_tst_rkl_merge(const MDBX_tst_rkl_t *src, MDBX_tst_rkl_t *dst, bool ignore_duplicates);

/** \brief Forwards the live rkl_destructive_merge().
 * \ingroup c_testing */
LIBMDBX_API int mdbx_tst_rkl_destructive_merge(MDBX_tst_rkl_t *src, MDBX_tst_rkl_t *dst, bool ignore_duplicates);

/** \brief Forwards the live rkl_copy(): copies src to a fresh dst.
 * \ingroup c_testing */
LIBMDBX_API int mdbx_tst_rkl_copy(const MDBX_tst_rkl_t *src, MDBX_tst_rkl_t *dst);

/** \brief Forwards the live rkl_destructive_move().
 * \ingroup c_testing */
LIBMDBX_API void mdbx_tst_rkl_destructive_move(MDBX_tst_rkl_t *src, MDBX_tst_rkl_t *dst);

/** \brief Forwards the live rkl_iterator(): makes a forward/reverse cursor.
 * \ingroup c_testing */
LIBMDBX_API MDBX_tst_rkl_iter_t mdbx_tst_rkl_iterator(const MDBX_tst_rkl_t *rkl, bool reverse);

/** \brief Forwards the live rkl_turn(): the iterator's next element.
 * \ingroup c_testing */
LIBMDBX_API uint64_t mdbx_tst_rkl_turn(MDBX_tst_rkl_iter_t *iter, bool reverse);

/** \brief Forwards the live rkl_left(): elements remaining.
 * \ingroup c_testing */
LIBMDBX_API size_t mdbx_tst_rkl_left(MDBX_tst_rkl_iter_t *iter, bool reverse);

/** \brief Forwards the live rkl_find(): positions the iterator at the id.
 * \ingroup c_testing */
LIBMDBX_API bool mdbx_tst_rkl_find(const MDBX_tst_rkl_t *rkl, uint64_t id, MDBX_tst_rkl_iter_t *iter);

/** \brief Forwards the live rkl_contain().
 * \ingroup c_testing */
LIBMDBX_API bool mdbx_tst_rkl_contain(const MDBX_tst_rkl_t *rkl, uint64_t id);

/** \brief Forwards the live rkl_hole(): the next hole interval.
 * \ingroup c_testing */
LIBMDBX_API MDBX_tst_rkl_hole_t mdbx_tst_rkl_hole(MDBX_tst_rkl_iter_t *iter, bool reverse);

/** \brief Forwards the live rkl_extend_solid().
 *
 * The file-static engine function is un-hidden (declared in src/rkl.h)
 * for this mirror: the defensive gap_head/gap_tail branches are exercised
 * only through the crafted inconsistent states that \ref
 * mdbx_tst_rkl_set_solid, \ref mdbx_tst_rkl_set_length and \ref
 * mdbx_tst_rkl_set_inplace provide.
 * \ingroup c_testing */
LIBMDBX_API int mdbx_tst_rkl_extend_solid(MDBX_tst_rkl_t *rkl, uint64_t solid_begin, uint64_t solid_end, uint64_t id);

/** \brief Reports whether the list's buffer is the inplace one.
 *
 * The pointer-identity introspection for the inplace-to-external buffer
 * transitions: a grow moves the buffer out of the handle's inplace
 * storage, a shrink may return it back.
 *
 * \param rkl  The list to inspect.
 * \return True when the list lives in the inplace storage.
 * \ingroup c_testing */
LIBMDBX_API bool mdbx_tst_rkl_is_inplace(const MDBX_tst_rkl_t *rkl);

/** \brief The inplace storage capacity, computed from the live definition.
 * \ingroup c_testing */
LIBMDBX_API size_t mdbx_tst_rkl_inplace_capacity(void);

/** \brief Writes both solid-interval bounds (always a pair in the tests).
 *
 * The corruption-poke for the rkl_check/rkl_extend_solid defensive branches:
 * the bounds are meaningless separately, so a single accessor covers the
 * pair (see tests/AGENTS.md, `@anchor:tests-agents-md-testing-api`,
 * the surface design rule).
 *
 * \param rkl    The list to corrupt.
 * \param begin  The new solid_begin value.
 * \param end    The new solid_end value.
 * \ingroup c_testing */
LIBMDBX_API void mdbx_tst_rkl_set_solid(MDBX_tst_rkl_t *rkl, uint64_t begin, uint64_t end);

/** \brief Writes the list_length field (the corruption-poke).
 * \ingroup c_testing */
LIBMDBX_API void mdbx_tst_rkl_set_length(MDBX_tst_rkl_t *rkl, size_t length);

/** \brief Writes the list_limit field (the corruption-poke for the
 * limit-below-inplace and the external-limit branches of rkl_check).
 * \ingroup c_testing */
LIBMDBX_API void mdbx_tst_rkl_set_limit(MDBX_tst_rkl_t *rkl, size_t limit);

/** \brief Writes one element of the inplace storage (the corruption-poke).
 *
 * \param rkl    The list to corrupt; `index` must be less than \ref
 *               mdbx_tst_rkl_inplace_capacity.
 * \param index  The element's position.
 * \param id     The new value.
 * \ingroup c_testing */
LIBMDBX_API void mdbx_tst_rkl_set_inplace(MDBX_tst_rkl_t *rkl, size_t index, uint64_t id);

/** \brief Points the list's buffer at the inplace storage.
 *
 * The corruption-poke for the limit-below-inplace branch of rkl_check,
 * which requires an inplace-resident list with a spoiled limit - a state
 * no engine path produces deliberately.
 * \ingroup c_testing */
LIBMDBX_API void mdbx_tst_rkl_list_to_inplace(MDBX_tst_rkl_t *rkl);

/** \brief Steps the iterator's position back by one.
 *
 * The re-dereference semantics check: after a pop that shrinks the list
 * behind a positioned iterator, the stale position must still be
 * serviceable by \ref mdbx_tst_rkl_hole - stepping the position is the
 * only way to reach that path.
 * \ingroup c_testing */
LIBMDBX_API void mdbx_tst_rkl_iter_stepback(MDBX_tst_rkl_iter_t *iter);

/** \brief Forwards the live pnl_intersect().
 * \ingroup c_testing */
LIBMDBX_API bool mdbx_tst_pnl_intersect(const uint32_t *a, const uint32_t *b);

/** \brief Forwards the live pnl_check_lite().
 * \ingroup c_testing */
LIBMDBX_API bool mdbx_tst_pnl_check_lite(const uint32_t *pnl, size_t limit);

/** \brief Forwards the live pnl_check_full().
 * \ingroup c_testing */
LIBMDBX_API bool mdbx_tst_pnl_check_full(const uint32_t *pnl, size_t limit);

/** \brief Forwards the live pnl_merge(): merges src into dst.
 * \ingroup c_testing */
LIBMDBX_API size_t mdbx_tst_pnl_merge(uint32_t *dst, const uint32_t *src);

/** \brief Reads the size word of a pnl (the number of the pages).
 * \ingroup c_testing */
LIBMDBX_API size_t mdbx_tst_pnl_size(const uint32_t *pnl);

/** \brief Builds a pnl in the caller's buffer, encoding the live layout.
 *
 * The representation constructor for the merge/check characterizations:
 * writes the alloclen word, the size word and the (already ordered by the
 * caller) items exactly as the engine's layout expects - the layout
 * knowledge stays here, not in the tests. The items are copied verbatim,
 * so malformed lists (duplicates, disorder) are constructible for the
 * check-failure paths.
 *
 * \param buf       The caller's buffer, at least `alloclen + 1 + count`
 *                  32-bit words.
 * \param alloclen  The capacity to encode (the merge's alloclen ASSERT is
 *                  exercised through deliberately tight values).
 * \param count     The number of the items, may be zero.
 * \param items     The items to copy, may be null for a zero count.
 * \return The pnl pointer into the buffer.
 * \ingroup c_testing */
LIBMDBX_API uint32_t *mdbx_tst_pnl_make(uint32_t *buf, size_t alloclen, size_t count, const uint32_t *items);

/** \brief The internal `txl_max` length limit, computed from the live
 * definition (build-config dependent, so it is an accessor, not a mirror).
 * \ingroup c_testing */
LIBMDBX_API size_t mdbx_tst_txl_max(void);

/** \brief Forwards the live txl_alloc().
 * \ingroup c_testing */
LIBMDBX_API uint64_t *mdbx_tst_txl_alloc(void);

/** \brief Forwards the live txl_free().
 * \ingroup c_testing */
LIBMDBX_API void mdbx_tst_txl_free(uint64_t *txl);

/** \brief Forwards the live txl_size() inline.
 * \ingroup c_testing */
LIBMDBX_API size_t mdbx_tst_txl_size(const uint64_t *txl);

/** \brief Forwards the live txl_alloclen() inline.
 * \ingroup c_testing */
LIBMDBX_API size_t mdbx_tst_txl_alloclen(const uint64_t *txl);

/** \brief Forwards the live txl_append().
 * \ingroup c_testing */
LIBMDBX_API int mdbx_tst_txl_append(uint64_t **ptxl, uint64_t id);

/** \brief Forwards the live txl_contain().
 * \ingroup c_testing */
LIBMDBX_API bool mdbx_tst_txl_contain(const uint64_t *txl, uint64_t id);

/** \brief Forwards the live txl_sort().
 * \ingroup c_testing */
LIBMDBX_API void mdbx_tst_txl_sort(uint64_t *txl);

/** \brief Forwards the live txl_reserve().
 *
 * The file-static engine function is un-hidden (declared in src/txl.h)
 * for this mirror: the "too long" MDBX_TXN_FULL branch is unreachable
 * through \ref mdbx_tst_txl_append, which guards by the current size.
 * \ingroup c_testing */
LIBMDBX_API int mdbx_tst_txl_reserve(uint64_t **ptxl, size_t wanna);

/** \brief Forwards the live hamming_weight() (the population count).
 *
 * The parameter mirrors the internal function's own `size_t` width, so the
 * callers pass the same-width complements (`~set` of a `size_t` set) as-is -
 * without the implicit widening to a wider parameter (which trips the MSVC
 * C4319 warning; the population count itself would not change).
 * \ingroup c_testing */
LIBMDBX_API size_t mdbx_tst_hamming_weight(size_t v);

/** \brief Reports the internal cursor_couple_t's size and the word bits.
 *
 * The auxiliary diagnostic of the rkl characterization: the model's
 * footprint reference. Both out-params are optional.
 *
 * \param couple_size  Optional, receives sizeof(cursor_couple_t).
 * \param word_bits    Optional, receives the internal MDBX_WORDBITS.
 * \return MDBX_SUCCESS or MDBX_EINVAL for a null couple_size.
 * \ingroup c_testing */
LIBMDBX_API int mdbx_tst_cursor_couple_layout(size_t *couple_size, unsigned *word_bits);

/** \brief Reports whether the probe-bus is compiled into this build.
 *
 * The positive availability query for the probe-driven edge cases: the
 * scenarios check it at runtime instead of compile-time cuts, and skip
 * with a "cannot work here" rationale when the probe-bus is absent.
 * \ingroup c_testing */
LIBMDBX_API int mdbx_tst_probes_active(void);

/** \brief Forwards the live mdbx_probe_ctl() request/reply exchange.
 *
 * The generic probe-bus seam: activation, disarming of the dev-asserts,
 * the alloc-fault injection and the per-site counters are all driven by
 * the request strings; the reply buffer is the caller's. Returns
 * MDBX_ENOSYS when the probe-bus is not compiled into this build.
 * \ingroup c_testing */
LIBMDBX_API int mdbx_tst_probe_ctl(const char *request, char *reply, size_t capacity);

/** \brief Reports whether the probe-bus file-IPC leg is active.
 *
 * Non-zero once the probe-bus lazy activation consumed a non-empty
 * `MDBX_PROBE_CTL` (the IPC state bit is on), zero while the bus runs
 * in-process only. The read-only introspection of the probe-bus
 * self-deadlock pin (issue
 * https://github.com/Mithril-mine/libmdbx-devel/issues/960): only it
 * tells "the ctl directory was seen and consumed" from "the variable
 * never reached the process", the ctl surface itself cannot. Returns
 * MDBX_ENOSYS when the probe-bus is not compiled into this build.
 * \ingroup c_testing */
LIBMDBX_API int mdbx_tst_probe_ipc_active(void);

/* ------------------------------------------------------------------------ */
/* The resolved locking-scheme constants (issue https://github.com/Mithril-mine/libmdbx-devel/issues/519 stage 7).
 *
 * The durability characterizations select their scenario legs by the locking
 * flavor the build resolved; the values mirror the internal MDBX_LOCKING_*
 * family (pinned in tests/api.c), the resolved flavor itself is read at
 * runtime through mdbx_tst_config_locking_scheme(). */

/** \brief The mirror of the internal `MDBX_LOCKING_POSIX1988`.
 * Pinned to the internal value by a STATIC_ASSERT in tests/api.c.
 * \ingroup c_testing */
#define MDBX_TST_LOCKING_POSIX1988 1988

/** \brief The mirror of the internal `MDBX_LOCKING_POSIX2001`.
 * Pinned to the internal value by a STATIC_ASSERT in tests/api.c.
 * \ingroup c_testing */
#define MDBX_TST_LOCKING_POSIX2001 2001

/** \brief The mirror of the internal `MDBX_LOCKING_POSIX2008` (the robust
 * mutexes).
 * Pinned to the internal value by a STATIC_ASSERT in tests/api.c.
 * \ingroup c_testing */
#define MDBX_TST_LOCKING_POSIX2008 2008

/** \brief The mirror of the internal `MDBX_LOCKING_SYSV`.
 * Pinned to the internal value by a STATIC_ASSERT in tests/api.c.
 * \ingroup c_testing */
#define MDBX_TST_LOCKING_SYSV 5

/** \brief The mirror of the internal `MDBX_LOCKING_FUTEX` (the hand-made
 * robust mutexes on the wait-on-address primitives, macOS 14.4+).
 * Pinned to the internal value by a STATIC_ASSERT in tests/api.c.
 * \ingroup c_testing */
#define MDBX_TST_LOCKING_FUTEX 6

/** \brief The mirror of the internal `MDBX_LOCKING_WIN32FILES`.
 * Pinned to the internal value by a STATIC_ASSERT in tests/api.c.
 * \ingroup c_testing */
#define MDBX_TST_LOCKING_WIN32FILES (-1)

/** \brief The mirror of the waiters flag of the `FUTEX` flavor's lock word - the
 * top bit of the word that mdbx_tst_lck_wrt_lock_bytes() copies. The word is
 * `{flag | stamp << 32 | pid}`: the stamp is read after the flag is masked
 * out. The value is a constant of that flavor's lock-file format; pinned to
 * the internal one by a STATIC_ASSERT in tests/api.c, whose counterpart is
 * defined on every flavor for the pin's sake (src/layout-lck.h).
 * \ingroup c_testing */
#define MDBX_TST_LCK_WAITERS_FLAG (UINT64_C(1) << 63)

/* ------------------------------------------------------------------------ */
/* The scenario framework seam (issue https://github.com/Mithril-mine/libmdbx-devel/issues/519, the framework's tails).
 *
 * The CLI-driven scenario framework (tests/framework/, mdbx_test) drives the
 * very build it tests: the resolved config knobs, the OSAL primitives and
 * the return-code classification come from these mirrors and forwards
 * instead of the engine headers (tests/AGENTS.md,
 * `@anchor:tests-agents-md-testing-api`). */

/** \brief The mirror of the internal `MDBX_IS_ERROR()` classification: an
 * error, as opposed to the MDBX_RESULT_TRUE/FALSE informational results.
 * Pinned to the live definition by a STATIC_ASSERT in tests/api.c.
 * \ingroup c_testing */
#define MDBX_TST_IS_ERROR(rc) ((rc) != MDBX_RESULT_TRUE && (rc) != MDBX_RESULT_FALSE)

/** \brief The mirror of the internal `MAIN_DBI`: the handle of the default
 * (main) DB. Pinned to the live definition by a STATIC_ASSERT in tests/api.c.
 * \ingroup c_testing */
#define MDBX_TST_MAIN_DBI 1

/** \brief Forwards the live osal_getpid(): the actor logging prefixes carry
 * the same process identity the engine's OSAL provides.
 * \ingroup c_testing */
LIBMDBX_API mdbx_pid_t mdbx_tst_osal_getpid(void);

/** \brief Forwards the live osal_yield(): the engine OSAL's scheduling hint.
 * \ingroup c_testing */
LIBMDBX_API bool mdbx_tst_osal_yield(void);

/** \brief Reports whether the process runs under Valgrind.
 *
 * The runtime client request, accurate regardless of the build's
 * MDBX_ENABLE_MEMCHECK: a plain false when the valgrind headers are not
 * installed. The single shared detection for the gtest environment and the
 * scenario framework (moved here from tests/ut/test-env, one source of
 * truth).
 * \ingroup c_testing */
LIBMDBX_API bool mdbx_tst_running_on_valgrind(void);

/** \brief Reports the build's MDBX_DEBUG level (the compile-time knob).
 *
 * The scenario framework picks its default logging verbosity from it at
 * runtime, instead of a compile-time cut against the engine headers.
 * \ingroup c_testing */
LIBMDBX_API int mdbx_tst_config_debug(void);

/** \brief Reports the build's MDBX_CHECKING level (the compile-time knob).
 *
 * The deviant-usage legs of the units pick their runtime skip from it (the
 * engine's eASSERT0() ladders are gated on this level, so a leg that a
 * checking build reaches through a deviant state must skip there), instead of
 * a compile-time cut against the engine headers.
 * \ingroup c_testing */
LIBMDBX_API int mdbx_tst_config_checking(void);

/** \brief Reports the build's MDBX_WORDBITS (32 or 64).
 *
 * The runtime check of the build's word width: per the engine rules a width
 * difference is a runtime check, never a compile-time cut.
 * \ingroup c_testing */
LIBMDBX_API unsigned mdbx_tst_config_word_bits(void);

/* ------------------------------------------------------------------------ */
/* The on-disk meta format (issue https://github.com/Mithril-mine/libmdbx-devel/issues/519 stage 5).
 *
 * The meta_validate reject-branch corpus and the crafted-meta regressions
 * exercise the meta validation through this mirror: the behavioral seam runs
 * the live meta_validate() over a caller-held page buffer, and the
 * layout-accessor family provides the field-level crafting/inspection of the
 * page header and the meta payload. The layout knowledge (the PAGEHDRSZ
 * offset, the meta_t/geo_t/tree_t field positions and widths, the pv
 * encoding) stays inside the testing API - see tests/AGENTS.md,
 * `@anchor:tests-agents-md-testing-api`. */

/** \brief The mirror of the internal `MDBX_MAGIC` stamp.
 * Pinned to the live definition by a STATIC_ASSERT in tests/api.c.
 * \ingroup c_testing */
#define MDBX_TST_MAGIC UINT64_C(0x59659DBDEF4C11)

/** \brief The mirror of the internal `MIN_PAGENO`.
 * Pinned to the live definition by a STATIC_ASSERT in tests/api.c.
 * \ingroup c_testing */
#define MDBX_TST_MIN_PAGENO 3u

/** \brief The mirror of the internal `MAX_PAGENO`.
 * Pinned to the live definition by a STATIC_ASSERT in tests/api.c.
 * \ingroup c_testing */
#define MDBX_TST_MAX_PAGENO UINT32_C(0x7FFFFFFF)

/** \brief The mirror of the internal `MAX_MAPSIZE64` envelope.
 * Pinned to the live definition by a STATIC_ASSERT in tests/api.c.
 * \ingroup c_testing */
#define MDBX_TST_MAX_MAPSIZE64 UINT64_C(0x800000000000)

/** \brief The mirror of the internal `P_INVALID` page number.
 * Pinned to the live definition by a STATIC_ASSERT in tests/api.c.
 * \ingroup c_testing */
#define MDBX_TST_P_INVALID UINT32_C(0xFFFFFFFF)

/** \brief The mirror of the internal `P_META` page-flags bit.
 * Pinned to the live definition by a STATIC_ASSERT in tests/api.c.
 * \ingroup c_testing */
#define MDBX_TST_PAGE_FLAG_META 0x08u

/** \brief The mirror of the internal `P_LEAF` page-flags bit.
 * Pinned to the live definition by a STATIC_ASSERT in tests/api.c.
 * \ingroup c_testing */
#define MDBX_TST_PAGE_FLAG_LEAF 0x02u

/** \brief Selectors of the 64-bit meta fields read/written as words.
 *
 * The values are the wrapper's own dispatch contract (pinned by a
 * STATIC_ASSERT in tests/api.c per the regulation form).
 * \ingroup c_testing */
enum MDBX_tst_meta_u64_field {
  /** The magic-and-version stamp (the low byte is the data version). */
  MDBX_TST_META_MAGIC_AND_VERSION = 0,
  /** The first phase of the two-phase committed-txnid pair. */
  MDBX_TST_META_TXNID_A = 1,
  /** The second phase of the two-phase committed-txnid pair. */
  MDBX_TST_META_TXNID_B = 2,
  /** The steady-sign union (the calculated sign of a steady meta). */
  MDBX_TST_META_SIGN = 3
};

/** \brief Selectors of the meta's geometry fields.
 *
 * The values are the wrapper's own dispatch contract (pinned by a
 * STATIC_ASSERT in tests/api.c per the regulation form).
 * \ingroup c_testing */
enum MDBX_tst_meta_geo_field {
  MDBX_TST_META_GEO_LOWER = 0,
  MDBX_TST_META_GEO_UPPER = 1,
  MDBX_TST_META_GEO_NOW = 2,
  MDBX_TST_META_GEO_FIRST_UNALLOCATED = 3,
  /** The growth step in the pv encoding (see \ref mdbx_tst_pages2pv). */
  MDBX_TST_META_GEO_GROW_PV = 4,
  /** The shrink step in the pv encoding. */
  MDBX_TST_META_GEO_SHRINK_PV = 5
};

/** \brief Selectors of the meta's two table trees.
 * The values are the wrapper's own dispatch contract (pinned by a
 * STATIC_ASSERT in tests/api.c per the regulation form).
 * \ingroup c_testing */
enum MDBX_tst_meta_tree { MDBX_TST_TREE_GC = 0, MDBX_TST_TREE_MAIN = 1 };

/** \brief Selectors of the tree_t fields the characterizations craft.
 *
 * The values are the wrapper's own dispatch contract (pinned by a
 * STATIC_ASSERT in tests/api.c per the regulation form).
 * \ingroup c_testing */
enum MDBX_tst_meta_tree_field {
  MDBX_TST_TREE_FLAGS = 0,
  MDBX_TST_TREE_HEIGHT = 1,
  MDBX_TST_TREE_ROOT = 2,
  MDBX_TST_TREE_BRANCH_PAGES = 3,
  MDBX_TST_TREE_LEAF_PAGES = 4,
  MDBX_TST_TREE_ITEMS = 5,
  MDBX_TST_TREE_MOD_TXNID = 6
};

/** \brief Runs the live meta_validate() over a caller-held page buffer.
 *
 * The behavioral seam of the meta_validate reject-branch corpus and the
 * crafted-meta regressions: the buffer is interpreted as a whole meta page
 * (the page header and the payload overlay it exactly like a mapped meta
 * page), and the verdict is the engine's own return code. The engine may
 * write the corrected geometry values back into the buffer (the same
 * mutation-back semantics as the internal call sites), so the buffer must
 * be writable and 8-byte aligned (the unaligned u64 access inside requires
 * it).
 *
 * \param env            The OPEN environment: the engine reads the file size
 *                       and the mmap-limit globals from it.
 * \param page_buffer    The caller's page buffer, at least one page size
 *                       bytes.
 * \param meta_number    The meta slot the page claims to be (0..2).
 * \param guess_pagesize Optional, receives the meta's pagesize when the
 *                       pagesize branch latches it (the engine's probe-out;
 *                       the corpus passes null).
 * \return The engine's verdict (MDBX_SUCCESS and the reject-branch codes).
 * \ingroup c_testing */
LIBMDBX_API int mdbx_tst_meta_validate(MDBX_env *env, void *page_buffer, unsigned meta_number,
                                       unsigned *guess_pagesize);

/** \brief Reads one of the 64-bit meta fields as a word.
 *
 * \param page_buffer  The caller's page buffer.
 * \param field        The field selector.
 * \return The field's 64-bit value, or 0 for a null buffer / bad selector.
 * \ingroup c_testing */
LIBMDBX_API uint64_t mdbx_tst_meta_field_get(void *page_buffer, enum MDBX_tst_meta_u64_field field);

/** \brief Reports whether the read-write meta alias is placed below the main mapping's base
 *   (the placement the geometry-raise path requires on Windows, where the raise probes free
 *   space directly above the main view's reservation). No address is exposed - a boolean and
 *   an absence witness only.
 *
 * \param env  The environment (a writable non-WRITEMAP open of an option-on build carries the
 *   alias).
 * \return 1 = the alias exists and sits below the main mapping's base, 0 = no alias or above.
 * \ingroup c_testing */
LIBMDBX_API int mdbx_tst_meta_alias_below(const MDBX_env *env);

/** \brief Writes one of the 64-bit meta fields as a word.
 *
 * \param page_buffer  The caller's page buffer.
 * \param field        The field selector.
 * \param value        The value to store.
 * \ingroup c_testing */
LIBMDBX_API void mdbx_tst_meta_field_set(void *page_buffer, enum MDBX_tst_meta_u64_field field, uint64_t value);

/** \brief Reads the meta's pagesize field.
 * \ingroup c_testing */
LIBMDBX_API uint32_t mdbx_tst_meta_pagesize_get(void *page_buffer);

/** \brief Writes the meta's pagesize field (the crafting of the pagesize
 * reject branches).
 * \ingroup c_testing */
LIBMDBX_API void mdbx_tst_meta_pagesize_set(void *page_buffer, uint32_t pagesize);

/** \brief Reads one of the meta's geometry fields.
 * \ingroup c_testing */
LIBMDBX_API uint64_t mdbx_tst_meta_geo_get(void *page_buffer, enum MDBX_tst_meta_geo_field field);

/** \brief Writes one of the meta's geometry fields.
 *
 * The pgno-width fields are narrowed to the internal pgno_t and the pv
 * fields to their 16-bit encoding; the narrowing knowledge stays here.
 * \ingroup c_testing */
LIBMDBX_API void mdbx_tst_meta_geo_set(void *page_buffer, enum MDBX_tst_meta_geo_field field, uint64_t value);

/** \brief Writes one of the table-tree fields (the GC or the main tree).
 *
 * The value is narrowed to the field's internal width (the flags/height to
 * 16 bits, the page counts to pgno_t, the counters to 64 bits).
 * \ingroup c_testing */
LIBMDBX_API void mdbx_tst_meta_tree_set(void *page_buffer, enum MDBX_tst_meta_tree tree,
                                        enum MDBX_tst_meta_tree_field field, uint64_t value);

/** \brief Re-signs the meta as steady (the 1:1 forward of the live inline).
 *
 * Every crafting case except the sign-mismatch one refreshes the sign so
 * the checksum branch passes and the branch under test decides the
 * verdict.
 * \ingroup c_testing */
LIBMDBX_API void mdbx_tst_meta_sign_as_steady(void *page_buffer);

/** \brief Reads the page header's pgno field.
 * \ingroup c_testing */
LIBMDBX_API uint32_t mdbx_tst_page_get_pgno(const void *page_buffer);

/** \brief Writes the page header's pgno field.
 * \ingroup c_testing */
LIBMDBX_API void mdbx_tst_page_set_pgno(void *page_buffer, uint32_t pgno);

/** \brief Writes the page header's flags field (the crafting of the
 * page-flags reject branch).
 * \ingroup c_testing */
LIBMDBX_API void mdbx_tst_page_set_flags(void *page_buffer, unsigned flags);

/** \brief Reads the environment's page size.
 * \ingroup c_testing */
LIBMDBX_API unsigned mdbx_tst_env_pagesize(const MDBX_env *env);

/** \brief Reads the environment's data-file size in bytes (0 when the
 * environment has no data file mapped).
 * \ingroup c_testing */
LIBMDBX_API uint64_t mdbx_tst_env_filesize(const MDBX_env *env);

/** \brief Copies a mapped page into the caller's buffer.
 *
 * The snapshotting seam: the baseline of the corpus and the crafted-meta
 * regressions is a real committed meta page copied out of the opened
 * environment's mapping (the same read the engine's pgno2page() does).
 *
 * \param env         The open environment.
 * \param pgno        The page number to read.
 * \param dest        The destination buffer, at least `bytes` long.
 * \param bytes       The number of bytes to copy (typically the page size).
 * \return MDBX_SUCCESS or MDBX_EINVAL for a null handle/buffer.
 * \ingroup c_testing */
LIBMDBX_API int mdbx_tst_env_read_page(const MDBX_env *env, uint32_t pgno, void *dest, size_t bytes);

/** \brief Encodes a page count into the pv form (the live encoder).
 *
 * The growth-step crafting uses the live pv encoding instead of a
 * hand-computed constant, so an encoding drift is impossible by
 * construction.
 * \ingroup c_testing */
LIBMDBX_API uint16_t mdbx_tst_pages2pv(size_t pages);

/** \brief The maximal tree height the engine accepts (the live
 * CURSOR_STACK_SIZE bound, build-dependent).
 * \ingroup c_testing */
LIBMDBX_API unsigned mdbx_tst_cursor_stack_size(void);

/* ------------------------------------------------------------------------ */
/* The probe-bus dev-visible surface (issue https://github.com/Mithril-mine/libmdbx-devel/issues/519 stage 6).
 *
 * The probe-bus self-test places probe sites in its own translation unit -
 * the same thing the engine's MPROBE_* macros do in the library TUs. The
 * site anchor and the kind are mirrored here (pinned against the live
 * definitions in tests/api.c), and the fire/fault/assert/alloc evaluators
 * are thin forwards of the live exported ones, so a probe built through
 * this surface drives the real registry and control bus. The MDBX_TST_
 * MPROBE_* fire macros are the self-contained counterparts of the internal
 * MPROBE_COLLECT/WATCH/FAULT: they declare the site and call the forwards,
 * with no knowledge of the internal macro definitions.
 *
 * Available only in the probe builds (MDBX_PROBES=ON at configure time;
 * the units using it are registered under the same CMake gate). */

/** \brief The mirror of the internal `mprobe_kind`.
 * The values are pinned to the live enumeration by STATIC_ASSERTs in
 * tests/api.c.
 * \ingroup c_testing */
enum MDBX_tst_mprobe_kind {
  /** Statistics/metrics channel (aggregation). */
  MDBX_TST_MPROBE_KIND_COLLECT = 0,
  /** Observable fact/branch (event channel). */
  MDBX_TST_MPROBE_KIND_WATCH = 1,
  /** Injection point: may force an error return/value. */
  MDBX_TST_MPROBE_KIND_FAULT = 2,
  /** Deviant-caller assertion (DEV_ASSERT). */
  MDBX_TST_MPROBE_KIND_ASSERT = 3
};

/** \brief The mirror of the internal per-call-site anchor `mprobe_site`.
 *
 * The canonical state lives in the engine's process-wide registry keyed by
 * `name`; the anchor is the cheap metadata the fire macros declare at each
 * call site. Pinned by STATIC_ASSERTs (the size and every field offset) in
 * tests/api.c - a layout drift is a build break.
 * \ingroup c_testing */
typedef struct MDBX_tst_mprobe_site {
  /** Semantic tag (primary key), stable across refactors. */
  const char *name;
  /** `__FILE__` auxiliary. */
  const char *file;
  /** `__LINE__` auxiliary. */
  unsigned line;
  /** The site kind (see \ref MDBX_tst_mprobe_kind). */
  uint32_t kind;
  /** The registry record slot, resolved lazily by the engine. */
  size_t rec;
} MDBX_tst_mprobe_site_t;

/** \brief Fires a COLLECT site (the mirror of the internal evaluator).
 * \ingroup c_testing */
LIBMDBX_API void mdbx_tst_probe_fire(MDBX_tst_mprobe_site_t *site, intptr_t value);

/** \brief Fires a FAULT site (the mirror of the internal evaluator): when a
 * fault rule is armed for the tag, `*var` is mutated to the injected code.
 * \ingroup c_testing */
LIBMDBX_API void mdbx_tst_probe_fault(MDBX_tst_mprobe_site_t *site, void *var);

/** \brief Fires an ASSERT site's failed-assert report (the mirror of the
 * internal evaluator): reports per the current action mode, may abort.
 * \ingroup c_testing */
LIBMDBX_API void mdbx_tst_probe_assert_failed(MDBX_tst_mprobe_site_t *site, const char *expr);

/** \brief Forwards the live allocation wrapper (the target of the
 * `alloc-fault` rules): returns null for the first `alloc-fault N` forced
 * failures, the real allocation afterwards.
 * \ingroup c_testing */
LIBMDBX_API void *mdbx_tst_mprobe_alloc(size_t bytes, const char *site);

/* The unique-per-expansion naming machinery for the static site anchors,
 * the counterpart of the internal MDBX_MPROBE_* helpers: __LINE__ (not
 * __COUNTER__) evaluates to the same call-site value within one expansion,
 * keeping the declaration and its references in sync. */
#define MDBX_TST_MPROBE_CAT_(a, b) a##b
#define MDBX_TST_MPROBE_CAT(a, b) MDBX_TST_MPROBE_CAT_(a, b)
#define MDBX_TST_MPROBE_VAR(base) MDBX_TST_MPROBE_CAT(base, __LINE__)

/** \brief The COLLECT fire macro: declares a static site anchored to the
 * caller and aggregates `value` (count + last seen) through the live
 * registry. The expansion counterpart of the internal `MPROBE_COLLECT`.
 * \ingroup c_testing */
#define MDBX_TST_MPROBE_COLLECT(name, value)                                                                           \
  do {                                                                                                                 \
    static MDBX_tst_mprobe_site_t MDBX_TST_MPROBE_VAR(mprobe_site_) = {#name, __FILE__, __LINE__,                      \
                                                                       MDBX_TST_MPROBE_KIND_COLLECT, 0};               \
    mdbx_tst_probe_fire(&MDBX_TST_MPROBE_VAR(mprobe_site_), (intptr_t)(value));                                        \
  } while (0)

/** \brief The WATCH fire macro: records that the branch/fact was observed.
 * The expansion counterpart of the internal `MPROBE_WATCH`.
 * \ingroup c_testing */
#define MDBX_TST_MPROBE_WATCH(name, value)                                                                             \
  do {                                                                                                                 \
    static MDBX_tst_mprobe_site_t MDBX_TST_MPROBE_VAR(mprobe_site_) = {#name, __FILE__, __LINE__,                      \
                                                                       MDBX_TST_MPROBE_KIND_WATCH, 0};                 \
    mdbx_tst_probe_fire(&MDBX_TST_MPROBE_VAR(mprobe_site_), (intptr_t)(value));                                        \
  } while (0)

/** \brief The FAULT fire macro: observes the site and mutates `var` to the
 * injected error code when a fault rule is armed. The expansion counterpart
 * of the internal `MPROBE_FAULT`.
 * \ingroup c_testing */
#define MDBX_TST_MPROBE_FAULT(name, var)                                                                               \
  do {                                                                                                                 \
    static MDBX_tst_mprobe_site_t MDBX_TST_MPROBE_VAR(mprobe_site_) = {#name, __FILE__, __LINE__,                      \
                                                                       MDBX_TST_MPROBE_KIND_FAULT, 0};                 \
    mdbx_tst_probe_fault(&MDBX_TST_MPROBE_VAR(mprobe_site_), &(var));                                                  \
  } while (0)

#ifdef __cplusplus
} /* extern "C" */
#endif
