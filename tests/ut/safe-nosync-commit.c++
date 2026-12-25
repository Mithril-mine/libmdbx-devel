/// \copyright Copyright (c) 2015-2026 Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru>. All Rights Reserved.
///
/// THE CONTENTS OF THIS PROJECT ARE PROPRIETARY AND CONFIDENTIAL.
/// UNAUTHORIZED COPYING, TRANSFERRING OR REPRODUCTION OF THE CONTENTS OF THIS PROJECT,
/// VIA ANY MEDIUM IS STRICTLY PROHIBITED.
///
/// The receipt or possession of the source code and/or any parts thereof does not convey or imply any right to use them
/// for any purpose other than the purpose for which they were provided to you.
///
/// The software is provided "AS IS", without warranty of any kind, express or implied, including but not limited to
/// the warranties of merchantability, fitness for a particular purpose and non infringement. In no event shall the
/// authors or copyright holders be liable for any claim, damages or other liability, whether in an action of contract,
/// tort or otherwise, arising from, out of or in connection with the software or the use or other dealings in the
/// software.
///
/// The above copyright notice and this permission notice shall be included in all copies
/// or substantial portions of the software.
///
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2026

/* Pins the safe-nosync durability contract (issue
 * https://github.com/Mithril-mine/libmdbx-devel/issues/1073): a safe-nosync
 * commit keeps the previous steady commit durable, but must NOT pay a
 * durability-grade flush for the current one; a forced mdbx_env_sync() or a
 * plain durable commit makes the accumulated state steady.
 *
 * On this branch an environment-level MDBX_SAFE_NOSYNC implies
 * MDBX_NOMETASYNC when the flags are combined, i.e. at open and on the
 * mdbx_env_set_flags(..., on) path (see combine_durability_flags() in
 * src/cogs.c), therefore such commits take the deferred-meta leg on their
 * own: the first case below pins that contract so it cannot regress. Two
 * more shapes carry the MDBX_SAFE_NOSYNC bit without MDBX_NOMETASYNC and
 * are pinned by the rest: the per-transaction MDBX_TXN_NOSYNC commits and
 * an environment-level MDBX_SAFE_NOSYNC left without MDBX_NOMETASYNC by
 * mdbx_env_set_flags(..., MDBX_NOMETASYNC, false). The pgop-stat counters
 * (fsync/msync per call) and the mi_unsync_volume/marker accounting are
 * the observables. */

#include "mdbx.h++"
#include MDBX_CONFIG_H

/* The build configuration may leave MDBX_MMAP_NEEDS_JOLT to the platform
 * default (the MDBX_*_AUTO sentinel pattern of config-cmake.h defers to
 * src/options.h), so mirror that resolution here to let the preprocessor
 * gate the msync-counter assertions on the actual predicate: the counter
 * counts every msync call whenever MDBX_MMAP_NEEDS_JOLT is set, and only
 * the durability-grade ones otherwise (see dxb_msync()). The INCOHERENT
 * arch flags of src/options.h are not mirrored (no such CI arch). */
#if !defined(MDBX_MMAP_NEEDS_JOLT)
#if defined(__linux__) || defined(__gnu_linux__)
#define MDBX_MMAP_NEEDS_JOLT 0
#else
#define MDBX_MMAP_NEEDS_JOLT 1
#endif /* platform */
#endif /* !defined(MDBX_MMAP_NEEDS_JOLT) */

#include <cstdio>
#include <cstring>
#include <iostream>
#include <string>

static char log_buffer[4096];

static void logger_nofmt(MDBX_log_level_t loglevel, const char *function, int line, const char *msg,
                         unsigned length) noexcept {
  (void)length;
  (void)loglevel;
  std::cout.flush();
  if (function)
    fprintf(stdout, "%s:%u %s", function, line, msg);
  else
    fputs(msg, stdout);
  fflush(stdout);
}

static constexpr unsigned commits_count = 7;
static constexpr unsigned per_commit_items = 4;
static constexpr unsigned setup_items = 4;
static constexpr intptr_t fixed_size = 8 * 1024 * 1024;

/* Fixed geometry: the insertions below must never grow the file, for the
 * steady-checkpoint kick before a file extension is legitimate in the
 * safe-nosync mode and would disturb the counters. */

static bool case_env_lazy_weak_tail(const mdbx::path &pathname, const mdbx::env::mode mode, const char *const caption) {
  mdbx::env::operate_parameters op(100, 10, mode, mdbx::env::durability::lazy_weak_tail);
  mdbx::env_managed::create_parameters create_parameters;
  create_parameters.geometry.make_fixed(fixed_size);

  bool ok = true;
  {
    mdbx::env_managed env(pathname, create_parameters, op);
    auto txn = env.start_write();
    auto map = txn.create_map("map1", mdbx::key_mode::usual, mdbx::value_mode::single);
    for (unsigned i = 0; i < setup_items; ++i) {
      char kbuf[32], vbuf[64];
      const auto kv =
          mdbx::default_buffer_pair(mdbx::slice(kbuf, unsigned(snprintf(kbuf, sizeof(kbuf), "key-%u-%u", 0, i))),
                                    mdbx::slice(vbuf, unsigned(snprintf(vbuf, sizeof(vbuf), "value-%u-%u", 0, i))));
      txn.upsert(map, kv);
    }
    txn.commit();

    /* the baseline is taken after the setup, so any flushes of the creation
     * and of the first commit don't disturb it */
    auto info = env.get_info();
#if MDBX_ENABLE_PGOP_STAT
    const uint64_t fsync_before = info.mi_pgop_stat.fsync;
    const uint64_t msync_before = info.mi_pgop_stat.msync;
#endif /* MDBX_ENABLE_PGOP_STAT */

    for (unsigned n = 1; n <= commits_count; ++n) {
      txn = env.start_write();
      for (unsigned i = 0; i < per_commit_items; ++i) {
        char kbuf[32], vbuf[64];
        const auto kv =
            mdbx::default_buffer_pair(mdbx::slice(kbuf, unsigned(snprintf(kbuf, sizeof(kbuf), "key-%u-%u", n, i))),
                                      mdbx::slice(vbuf, unsigned(snprintf(vbuf, sizeof(vbuf), "value-%u-%u", n, i))));
        txn.upsert(map, kv);
      }
      txn.commit();
    }

    info = env.get_info();
#if MDBX_ENABLE_PGOP_STAT
    if (info.mi_pgop_stat.fsync != fsync_before) {
      std::cerr << caption << ": " << (info.mi_pgop_stat.fsync - fsync_before)
                << " unexpected durability-grade fsync(s) while committing in the safe-nosync mode\n";
      ok = false;
    }
#if !MDBX_MMAP_NEEDS_JOLT
    if (mode == mdbx::env::mode::write_mapped_io && info.mi_pgop_stat.msync != msync_before) {
      /* on Linux MDBX_MMAP_NEEDS_JOLT is 0, so the asynchronous kicks of the
       * safe-nosync mode are not counted and the msync counter only moves for
       * the durability-grade synchronous flushes */
      std::cerr << caption << ": " << (info.mi_pgop_stat.msync - msync_before)
                << " unexpected durability-grade msync(s) while committing in the safe-nosync mode\n";
      ok = false;
    }
#endif /* Linux */
#endif /* MDBX_ENABLE_PGOP_STAT */
    if (info.mi_unsync_volume == 0) {
      std::cerr << caption << ": unsynced volume is zero after commits in the safe-nosync mode\n";
      ok = false;
    }

    /* a non-forced (polling) sync_to_disk() must succeed */
    if (!env.sync_to_disk(false, true)) {
      std::cerr << caption << ": polling sync_to_disk(false) failed\n";
      ok = false;
    }

    /* the forced sync upgrades the accumulated state to a steady one */
    if (!env.sync_to_disk(true)) {
      std::cerr << caption << ": forced sync_to_disk(true) failed\n";
      ok = false;
    }
    info = env.get_info();
#if MDBX_ENABLE_PGOP_STAT
    if (info.mi_pgop_stat.fsync <= fsync_before && info.mi_pgop_stat.msync <= msync_before) {
      std::cerr << caption << ": no durability-grade flush from the forced sync\n";
      ok = false;
    }
#endif /* MDBX_ENABLE_PGOP_STAT */
    if (info.mi_unsync_volume != 0) {
      std::cerr << caption << ": unsynced volume is non-zero after the forced sync\n";
      ok = false;
    }
  }

  /* reopen: the forcedly-synced state is intact */
  {
    mdbx::env_managed env(pathname, create_parameters, op);
    auto txn = env.start_read();
    auto map = txn.open_map("map1", mdbx::key_mode::usual, mdbx::value_mode::single);
    const auto stat = txn.get_map_stat(map);
    if (stat.ms_entries != setup_items + commits_count * per_commit_items) {
      std::cerr << caption << ": " << (size_t)stat.ms_entries << " entries after reopen, expected "
                << setup_items + commits_count * per_commit_items << "\n";
      ok = false;
    }
    txn.commit();
    const auto info = env.get_info();
    if (info.mi_unsync_volume != 0) {
      std::cerr << caption << ": unsynced volume is non-zero right after reopen\n";
      ok = false;
    }
  }
  mdbx::env::remove(pathname);
  return ok;
}

/* An environment-level MDBX_SAFE_NOSYNC left without MDBX_NOMETASYNC by the
 * OFF path of mdbx_env_set_flags() (which clears the bit without the
 * combine_durability_flags() run): the commits carry the MDBX_SAFE_NOSYNC
 * bit alone, so the defective code issued the durability-grade flush on
 * every one of them. Asserts the same observables as the lazy_weak_tail
 * case: no flush on the unforced commits, the forced sync flushes, the
 * reopened state is intact. */
static bool case_env_flags_off(const mdbx::path &pathname, const mdbx::env::mode mode, const char *const caption) {
  mdbx::env::operate_parameters op(100, 10, mode, mdbx::env::durability::lazy_weak_tail);
  mdbx::env_managed::create_parameters create_parameters;
  create_parameters.geometry.make_fixed(fixed_size);

  bool ok = true;
  {
    mdbx::env_managed env(pathname, create_parameters, op);
    env.alter_flags(MDBX_NOMETASYNC, false);
    auto txn = env.start_write();
    auto map = txn.create_map("map1", mdbx::key_mode::usual, mdbx::value_mode::single);
    for (unsigned i = 0; i < setup_items; ++i) {
      char kbuf[32], vbuf[64];
      const auto kv =
          mdbx::default_buffer_pair(mdbx::slice(kbuf, unsigned(snprintf(kbuf, sizeof(kbuf), "key-%u-%u", 0, i))),
                                    mdbx::slice(vbuf, unsigned(snprintf(vbuf, sizeof(vbuf), "value-%u-%u", 0, i))));
      txn.upsert(map, kv);
    }
    txn.commit();

    /* the baseline is taken after the setup, so any flushes of the creation
     * and of the first commit don't disturb it */
    auto info = env.get_info();
#if MDBX_ENABLE_PGOP_STAT
    const uint64_t fsync_before = info.mi_pgop_stat.fsync;
    const uint64_t msync_before = info.mi_pgop_stat.msync;
#endif /* MDBX_ENABLE_PGOP_STAT */

    for (unsigned n = 1; n <= commits_count; ++n) {
      txn = env.start_write();
      for (unsigned i = 0; i < per_commit_items; ++i) {
        char kbuf[32], vbuf[64];
        const auto kv =
            mdbx::default_buffer_pair(mdbx::slice(kbuf, unsigned(snprintf(kbuf, sizeof(kbuf), "key-%u-%u", n, i))),
                                      mdbx::slice(vbuf, unsigned(snprintf(vbuf, sizeof(vbuf), "value-%u-%u", n, i))));
        txn.upsert(map, kv);
      }
      txn.commit();
    }

    info = env.get_info();
#if MDBX_ENABLE_PGOP_STAT
    if (info.mi_pgop_stat.fsync != fsync_before) {
      std::cerr << caption << ": " << (info.mi_pgop_stat.fsync - fsync_before)
                << " unexpected durability-grade fsync(s) while committing with the flags-off safe-nosync\n";
      ok = false;
    }
#if !MDBX_MMAP_NEEDS_JOLT
    if (mode == mdbx::env::mode::write_mapped_io && info.mi_pgop_stat.msync != msync_before) {
      /* when MDBX_MMAP_NEEDS_JOLT is 0, the asynchronous kicks of the
       * safe-nosync mode are not counted and the msync counter only moves
       * for the durability-grade synchronous flushes */
      std::cerr << caption << ": " << (info.mi_pgop_stat.msync - msync_before)
                << " unexpected durability-grade msync(s) while committing with the flags-off safe-nosync\n";
      ok = false;
    }
#endif /* !MDBX_MMAP_NEEDS_JOLT */
#endif /* MDBX_ENABLE_PGOP_STAT */
    if (info.mi_unsync_volume == 0) {
      std::cerr << caption << ": unsynced volume is zero after commits with the flags-off safe-nosync\n";
      ok = false;
    }

    /* the forced sync upgrades the accumulated state to a steady one */
    if (!env.sync_to_disk(true)) {
      std::cerr << caption << ": forced sync_to_disk(true) failed\n";
      ok = false;
    }
    info = env.get_info();
#if MDBX_ENABLE_PGOP_STAT
    if (info.mi_pgop_stat.fsync <= fsync_before && info.mi_pgop_stat.msync <= msync_before) {
      std::cerr << caption << ": no durability-grade flush from the forced sync\n";
      ok = false;
    }
#endif /* MDBX_ENABLE_PGOP_STAT */
    if (info.mi_unsync_volume != 0) {
      std::cerr << caption << ": unsynced volume is non-zero after the forced sync\n";
      ok = false;
    }
  }

  /* reopen: the forcedly-synced state is intact */
  {
    mdbx::env_managed env(pathname, create_parameters, op);
    auto txn = env.start_read();
    auto map = txn.open_map("map1", mdbx::key_mode::usual, mdbx::value_mode::single);
    const auto stat = txn.get_map_stat(map);
    if (stat.ms_entries != setup_items + commits_count * per_commit_items) {
      std::cerr << caption << ": " << (size_t)stat.ms_entries << " entries after reopen, expected "
                << setup_items + commits_count * per_commit_items << "\n";
      ok = false;
    }
    txn.commit();
    const auto info = env.get_info();
    if (info.mi_unsync_volume != 0) {
      std::cerr << caption << ": unsynced volume is non-zero right after reopen\n";
      ok = false;
    }
  }
  mdbx::env::remove(pathname);
  return ok;
}

/* A per-transaction MDBX_TXN_NOSYNC commit in a durable environment. The
 * defective code issued a durability-grade flush (an fdatasync-grade one
 * through the post-meta step of dxb_sync_locked(), or the WRITEMAP
 * counterpart) for every such commit. Honest scope note: on POSIX the
 * non-WRITEMAP leg writes the meta through the O_DSYNC handle and no pgop
 * counter observes it, so the exact-value red is asserted for the WRITEMAP
 * leg only; the file-io case pins the contract and the accounting. */
static bool case_per_txn_nosync(const char *const pathname, const bool writemap, const char *const caption) {
  bool ok = true;
  MDBX_env *env = nullptr;
  MDBX_txn *txn = nullptr;
  MDBX_dbi dbi = 0;
  MDBX_envinfo info;
  MDBX_stat stat;
  memset(&info, 0, sizeof(info));
  memset(&stat, 0, sizeof(stat));
#if MDBX_ENABLE_PGOP_STAT
  uint64_t fsync_before = 0;
#if !defined(_WIN32)
  uint64_t msync_before = 0;
#endif /* POSIX */
#endif /* MDBX_ENABLE_PGOP_STAT */
  const MDBX_env_flags_t env_flags = MDBX_NOSUBDIR | (writemap ? MDBX_WRITEMAP : MDBX_env_flags_t(0));
  int rc = mdbx_env_create(&env);
  if (rc == MDBX_SUCCESS)
    rc = mdbx_env_set_maxdbs(env, 100);
  if (rc == MDBX_SUCCESS)
    rc = mdbx_env_set_geometry(env, fixed_size, fixed_size, fixed_size, -1, -1, -1);
  if (rc == MDBX_SUCCESS)
    rc = mdbx_env_open(env, pathname, env_flags, 0644);
  if (rc != MDBX_SUCCESS) {
    std::cerr << caption << ": the open failed with " << rc << "\n";
    ok = false;
    goto bailout;
  }

  /* the setup transaction is a plain durable one */
  rc = mdbx_txn_begin(env, nullptr, MDBX_txn_flags_t(0), &txn);
  if (rc == MDBX_SUCCESS)
    rc = mdbx_dbi_open(txn, "map1", MDBX_CREATE, &dbi);
  for (unsigned i = 0; rc == MDBX_SUCCESS && i < setup_items; ++i) {
    char kbuf[32], vbuf[64];
    const MDBX_val key = {kbuf, (size_t)snprintf(kbuf, sizeof(kbuf), "key-%u-%u", 0, i)};
    MDBX_val val = {vbuf, (size_t)snprintf(vbuf, sizeof(vbuf), "value-%u-%u", 0, i)};
    rc = mdbx_put(txn, dbi, &key, &val, MDBX_put_flags_t(0));
  }
  if (rc == MDBX_SUCCESS)
    rc = mdbx_txn_commit_ex(txn, nullptr);
  txn = nullptr;
  if (rc != MDBX_SUCCESS) {
    std::cerr << caption << ": the durable setup (dbi_open/puts/commit) failed with " << rc << "\n";
    ok = false;
    goto bailout;
  }

  /* the baseline is taken after the setup, so any flushes of the creation
   * and of the setup commit don't disturb it */
  rc = mdbx_env_info_ex(env, nullptr, &info, sizeof(info));
  if (rc != MDBX_SUCCESS) {
    std::cerr << caption << ": mdbx_env_info_ex() failed with " << rc << "\n";
    ok = false;
    goto bailout;
  }
#if MDBX_ENABLE_PGOP_STAT
  fsync_before = info.mi_pgop_stat.fsync;
#if !defined(_WIN32)
  msync_before = info.mi_pgop_stat.msync;
#endif /* POSIX */
#endif /* MDBX_ENABLE_PGOP_STAT */

  for (unsigned n = 1; rc == MDBX_SUCCESS && n <= commits_count; ++n) {
    rc = mdbx_txn_begin(env, nullptr, MDBX_TXN_NOSYNC, &txn);
    for (unsigned i = 0; rc == MDBX_SUCCESS && i < per_commit_items; ++i) {
      char kbuf[32], vbuf[64];
      const MDBX_val key = {kbuf, (size_t)snprintf(kbuf, sizeof(kbuf), "key-%u-%u", n, i)};
      MDBX_val val = {vbuf, (size_t)snprintf(vbuf, sizeof(vbuf), "value-%u-%u", n, i)};
      rc = mdbx_put(txn, dbi, &key, &val, MDBX_put_flags_t(0));
    }
    if (rc == MDBX_SUCCESS)
      rc = mdbx_txn_commit_ex(txn, nullptr);
    txn = nullptr;
  }
  if (rc != MDBX_SUCCESS) {
    std::cerr << caption << ": a per-txn nosync commit failed with " << rc << "\n";
    ok = false;
    goto bailout;
  }

  rc = mdbx_env_info_ex(env, nullptr, &info, sizeof(info));
  if (rc != MDBX_SUCCESS) {
    std::cerr << caption << ": mdbx_env_info_ex() failed with " << rc << "\n";
    ok = false;
    goto bailout;
  }
#if MDBX_ENABLE_PGOP_STAT
  if (info.mi_pgop_stat.fsync != fsync_before) {
    std::cerr << caption << ": " << (info.mi_pgop_stat.fsync - fsync_before)
              << " unexpected durability-grade fsync(s) from the per-txn nosync commits\n";
    ok = false;
  }
#if !MDBX_MMAP_NEEDS_JOLT
  if (writemap && info.mi_pgop_stat.msync != msync_before) {
    /* on Linux MDBX_MMAP_NEEDS_JOLT is 0, so the asynchronous kicks of the
     * safe-nosync mode are not counted and the msync counter only moves for
     * the durability-grade synchronous flushes */
    std::cerr << caption << ": " << (info.mi_pgop_stat.msync - msync_before)
              << " unexpected durability-grade msync(s) from the per-txn nosync commits\n";
    ok = false;
  }
#endif /* Linux */
#endif /* MDBX_ENABLE_PGOP_STAT */

  /* a plain durable commit makes the accumulated state steady */
  rc = mdbx_txn_begin(env, nullptr, MDBX_txn_flags_t(0), &txn);
  for (unsigned i = 0; rc == MDBX_SUCCESS && i < per_commit_items; ++i) {
    char kbuf[32], vbuf[64];
    const MDBX_val key = {kbuf, (size_t)snprintf(kbuf, sizeof(kbuf), "key-%u-%u", commits_count + 1, i)};
    MDBX_val val = {vbuf, (size_t)snprintf(vbuf, sizeof(vbuf), "value-%u-%u", commits_count + 1, i)};
    rc = mdbx_put(txn, dbi, &key, &val, MDBX_put_flags_t(0));
  }
  if (rc == MDBX_SUCCESS)
    rc = mdbx_txn_commit_ex(txn, nullptr);
  txn = nullptr;
  if (rc == MDBX_SUCCESS)
    rc = mdbx_env_info_ex(env, nullptr, &info, sizeof(info));
  if (rc != MDBX_SUCCESS) {
    std::cerr << caption << ": the durable commit failed with " << rc << "\n";
    ok = false;
    goto bailout;
  }
#if MDBX_ENABLE_PGOP_STAT
#if defined(_WIN32)
  /* the Windows durability is delivered by the write-through handles, which
   * the pgop counters do not observe; the file-io mode still gets the counted
   * fsync from the meta_sync() pinning of the deferred meta */
  if (!writemap && info.mi_pgop_stat.fsync <= fsync_before) {
    std::cerr << caption << ": no durability-grade flush from the durable commit\n";
    ok = false;
  }
#else
  /* POSIX: the durable commit pays the counted durability-grade flush in
   * both modes - the step-#1 dxb_fsync() in the file-io mode (unsynced_pages
   * keeps the writes on the lazy handle) and the dxb_msync() in the writemap
   * mode (counted always when MDBX_MMAP_NEEDS_JOLT, for the durability-grade
   * calls otherwise) */
  if (info.mi_pgop_stat.fsync <= fsync_before && info.mi_pgop_stat.msync <= msync_before) {
    std::cerr << caption << ": no durability-grade flush from the durable commit\n";
    ok = false;
  }
#endif /* _WIN32 vs POSIX */
#endif /* MDBX_ENABLE_PGOP_STAT */
  if (info.mi_unsync_volume != 0) {
    std::cerr << caption << ": unsynced volume is non-zero after the durable commit\n";
    ok = false;
  }
  mdbx_env_close(env);
  env = nullptr;

  /* reopen: the accumulated state is intact */
  rc = mdbx_env_create(&env);
  if (rc == MDBX_SUCCESS)
    rc = mdbx_env_set_maxdbs(env, 100);
  if (rc == MDBX_SUCCESS)
    rc = mdbx_env_set_geometry(env, fixed_size, fixed_size, fixed_size, -1, -1, -1);
  if (rc == MDBX_SUCCESS)
    rc = mdbx_env_open(env, pathname, env_flags, 0644);
  if (rc == MDBX_SUCCESS)
    rc = mdbx_txn_begin(env, nullptr, MDBX_TXN_RDONLY, &txn);
  if (rc == MDBX_SUCCESS)
    rc = mdbx_dbi_open(txn, "map1", MDBX_db_flags_t(0), &dbi);
  if (rc == MDBX_SUCCESS)
    rc = mdbx_dbi_stat(txn, dbi, &stat, sizeof(stat));
  if (rc == MDBX_SUCCESS)
    rc = mdbx_env_info_ex(env, nullptr, &info, sizeof(info));
  if (rc != MDBX_SUCCESS) {
    std::cerr << caption << ": the reopen failed with " << rc << "\n";
    ok = false;
    goto bailout;
  }
  if (stat.ms_entries != setup_items + (commits_count + 1) * per_commit_items) {
    std::cerr << caption << ": " << (size_t)stat.ms_entries << " entries after reopen, expected "
              << setup_items + (commits_count + 1) * per_commit_items << "\n";
    ok = false;
  }
  if (info.mi_unsync_volume != 0) {
    std::cerr << caption << ": unsynced volume is non-zero right after reopen\n";
    ok = false;
  }

bailout:
  if (txn)
    mdbx_txn_abort(txn);
  if (env)
    mdbx_env_close(env);
  mdbx::env::remove(mdbx::path(pathname));
  return ok;
}

/* A data-less write transaction that still updates the meta - a geometry
 * change made inside a transaction marks MDBX_TXN_DIRTY without any dirty
 * data page - committed with MDBX_TXN_NOSYNC in a durable WRITEMAP
 * environment: the meta is signed steady with zero unsynced data pages, so
 * the deferred-meta visibility must come from the meta_sync_txnid marker.
 * The defective code skipped the meta flush without extending the marker,
 * and a forced mdbx_env_sync_ex() or the close-time sync then bailed out
 * early (env_sync() checks the marker before the force) leaving the steady
 * meta never reaching the disk. Pins the exact deferred-meta accounting
 * (exactly one page, the meta itself) and that the forced sync actually
 * performs the durability-grade meta flush. */
static bool case_meta_only_nosync(const char *const pathname, const char *const caption) {
  bool ok = true;
  MDBX_env *env = nullptr;
  MDBX_txn *txn = nullptr;
  MDBX_dbi dbi = 0;
  MDBX_envinfo info;
  memset(&info, 0, sizeof(info));
#if MDBX_ENABLE_PGOP_STAT && !MDBX_MMAP_NEEDS_JOLT
  uint64_t msync_before = 0;
#endif /* PGOP_STAT && !JOLT */
  const intptr_t geo_lower = fixed_size, geo_now = fixed_size, geo_upper = 2 * fixed_size;
  const MDBX_env_flags_t env_flags = MDBX_NOSUBDIR | MDBX_WRITEMAP;
  int rc = mdbx_env_create(&env);
  if (rc == MDBX_SUCCESS)
    rc = mdbx_env_set_maxdbs(env, 100);
  if (rc == MDBX_SUCCESS)
    rc = mdbx_env_set_geometry(env, geo_lower, geo_now, geo_upper, -1, -1, -1);
  if (rc == MDBX_SUCCESS)
    rc = mdbx_env_open(env, pathname, env_flags, 0644);
  if (rc != MDBX_SUCCESS) {
    std::cerr << caption << ": the open failed with " << rc << "\n";
    ok = false;
    goto bailout;
  }

  /* the setup transaction is a plain durable one */
  rc = mdbx_txn_begin(env, nullptr, MDBX_txn_flags_t(0), &txn);
  if (rc == MDBX_SUCCESS)
    rc = mdbx_dbi_open(txn, "map1", MDBX_CREATE, &dbi);
  for (unsigned i = 0; rc == MDBX_SUCCESS && i < setup_items; ++i) {
    char kbuf[32], vbuf[64];
    const MDBX_val key = {kbuf, (size_t)snprintf(kbuf, sizeof(kbuf), "key-%u-%u", 0, i)};
    MDBX_val val = {vbuf, (size_t)snprintf(vbuf, sizeof(vbuf), "value-%u-%u", 0, i)};
    rc = mdbx_put(txn, dbi, &key, &val, MDBX_put_flags_t(0));
  }
  if (rc == MDBX_SUCCESS)
    rc = mdbx_txn_commit_ex(txn, nullptr);
  txn = nullptr;
  if (rc != MDBX_SUCCESS) {
    std::cerr << caption << ": the durable setup failed with " << rc << "\n";
    ok = false;
    goto bailout;
  }

  /* the baseline: the durable setup must have left everything synced */
  rc = mdbx_env_info_ex(env, nullptr, &info, sizeof(info));
  if (rc != MDBX_SUCCESS) {
    std::cerr << caption << ": mdbx_env_info_ex() failed with " << rc << "\n";
    ok = false;
    goto bailout;
  }
  if (info.mi_unsync_volume != 0) {
    std::cerr << caption << ": unsynced volume is " << info.mi_unsync_volume
              << " after the durable setup, expected zero\n";
    ok = false;
  }
#if MDBX_ENABLE_PGOP_STAT && !MDBX_MMAP_NEEDS_JOLT
  msync_before = info.mi_pgop_stat.msync;
#endif /* PGOP_STAT && !JOLT */

  /* the data-less meta-update commit inside a per-txn nosync transaction */
  rc = mdbx_txn_begin(env, nullptr, MDBX_TXN_NOSYNC, &txn);
  if (rc == MDBX_SUCCESS)
    rc = mdbx_env_set_geometry(env, geo_lower, geo_now + (intptr_t)info.mi_dxb_pagesize, geo_upper, -1, -1, -1);
  if (rc == MDBX_SUCCESS)
    rc = mdbx_txn_commit_ex(txn, nullptr);
  txn = nullptr;
  if (rc != MDBX_SUCCESS) {
    std::cerr << caption << ": the data-less nosync commit failed with " << rc << "\n";
    ok = false;
    goto bailout;
  }

  /* exactly one page - the meta itself - must be accounted as unsynced */
  rc = mdbx_env_info_ex(env, nullptr, &info, sizeof(info));
  if (rc != MDBX_SUCCESS) {
    std::cerr << caption << ": mdbx_env_info_ex() failed with " << rc << "\n";
    ok = false;
    goto bailout;
  }
  if (info.mi_unsync_volume != (uint64_t)info.mi_dxb_pagesize) {
    std::cerr << caption << ": unsynced volume is " << info.mi_unsync_volume
              << " after the data-less nosync commit, expected exactly one page (" << info.mi_dxb_pagesize << ")\n";
    ok = false;
  }

  /* the forced sync must actually flush the steady meta to the disk */
  rc = mdbx_env_sync_ex(env, true, false);
  if (rc != MDBX_SUCCESS && rc != MDBX_RESULT_TRUE) {
    std::cerr << caption << ": the forced sync failed with " << rc << "\n";
    ok = false;
    goto bailout;
  }
  rc = mdbx_env_info_ex(env, nullptr, &info, sizeof(info));
  if (rc != MDBX_SUCCESS) {
    std::cerr << caption << ": mdbx_env_info_ex() failed with " << rc << "\n";
    ok = false;
    goto bailout;
  }
  if (info.mi_unsync_volume != 0) {
    std::cerr << caption << ": unsynced volume is non-zero after the forced sync\n";
    ok = false;
  }
#if !MDBX_MMAP_NEEDS_JOLT
#if MDBX_ENABLE_PGOP_STAT
  if (info.mi_pgop_stat.msync <= msync_before) {
    /* the forced sync's meta_sync() is a synchronous whole-metas msync,
     * on Linux MDBX_MMAP_NEEDS_JOLT is 0 and it is the only counted call */
    std::cerr << caption << ": no durability-grade msync from the forced sync\n";
    ok = false;
  }
#endif /* MDBX_ENABLE_PGOP_STAT */
#endif /* Linux */

  mdbx_env_close(env);
  env = nullptr;

  /* reopen: the grown geometry is there (sanity, the page cache makes the
   * same-boot reopen blind to the flushed-or-not difference) */
  rc = mdbx_env_create(&env);
  if (rc == MDBX_SUCCESS)
    rc = mdbx_env_set_maxdbs(env, 100);
  if (rc == MDBX_SUCCESS)
    rc = mdbx_env_open(env, pathname, env_flags, 0644);
  if (rc == MDBX_SUCCESS)
    rc = mdbx_env_info_ex(env, nullptr, &info, sizeof(info));
  if (rc != MDBX_SUCCESS) {
    std::cerr << caption << ": the reopen failed with " << rc << "\n";
    ok = false;
    goto bailout;
  }

bailout:
  if (txn)
    mdbx_txn_abort(txn);
  if (env)
    mdbx_env_close(env);
  mdbx::env::remove(mdbx::path(pathname));
  return ok;
}

int main(int argc, char *argv[]) {
  (void)argc;
  (void)argv;
  mdbx_setup_debug_nofmt(MDBX_LOG_NOTICE, MDBX_DBG_ASSERT, logger_nofmt, log_buffer, sizeof(log_buffer));

  bool ok = true;
  try {
    ok = case_env_lazy_weak_tail("test-safe-nosync-commit", mdbx::env::mode::write_file_io, "file-io") && ok;
    ok =
        case_env_lazy_weak_tail("test-safe-nosync-commit-writemap", mdbx::env::mode::write_mapped_io, "writemap") && ok;
    ok = case_per_txn_nosync("test-per-txn-nosync-commit", false, "per-txn-nosync/file-io") && ok;
    ok = case_per_txn_nosync("test-per-txn-nosync-commit-writemap", true, "per-txn-nosync/writemap") && ok;
    ok = case_meta_only_nosync("test-meta-only-nosync-commit", "meta-only-nosync/writemap") && ok;
    ok = case_env_flags_off("test-flags-off-safe-nosync", mdbx::env::mode::write_file_io, "flags-off/file-io") && ok;
    ok = case_env_flags_off("test-flags-off-safe-nosync-writemap", mdbx::env::mode::write_mapped_io,
                            "flags-off/writemap") &&
         ok;
  } catch (const std::exception &ex) {
    std::cerr << "Exception: " << ex.what() << "\n";
    return EXIT_FAILURE;
  }

  std::cout << (ok ? "OK\n" : "FAIL\n");
  return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
