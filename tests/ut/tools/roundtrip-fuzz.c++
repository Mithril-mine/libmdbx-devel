/// \copyright Copyright (c) 2015-2026 Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru>. All Rights Reserved.
///
/// Part of the libmdbx test suite and its supporting infrastructure, which is licensed under the non-free
/// Test Suite Proprietary License: the full license text is in the `tests/LICENCE` file of this repository.
/// The Apache-2.0 license that governs the libmdbx library sources does NOT apply to this file.
///
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2026

#include "../../support/env-guard.h++"
#include "../../support/fd-guard.h++"
#include "../../support/timeout-skip.h++"
#include "../issues/tool_runner.h++"
#include "../test-env.h++"
#include "mdbx.h"
#include <gtest/gtest.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>

/* The deterministic mdbx_dump -> mdbx_load -> mdbx_copy round-trip family
 * (issue https://github.com/Mithril-mine/libmdbx-devel/issues/552, the tools
 * round-trip half): a shape x seed matrix of table shapes (integer-keyed,
 * printable strings, dupsort multis, dupfixed, overflow-page values, empty
 * keys/values, keys with embedded NULs and high bytes), each seed perturbing
 * keys, values and the duplicates distribution. Every seed runs the full
 * round trip:
 *   - fill a database through the public API;
 *   - mdbx_dump -n (raw bytevalue) -> mdbx_load from the dump file;
 *   - mdbx_dump -> mdbx_load through real stdin/stdout pipes (the stdio path
 *     where load-nul-byte-silent-truncation and its silent-swallow siblings
 *     lived);
 *   - mdbx_load -p (purge) of the same dump into a fresh database, the
 *     purge-scan path of load-purge-multitable-trailing-main, and into a
 *     junk-seeded destination the purge must clean out (for the dupsort
 *     shapes that destination's main table is a DUPSORT one, whose purge
 *     rides mdbx_drop - the ACCEDE probes cannot classify there);
 *   - mdbx_copy -f (plain) and mdbx_copy -c (compacting);
 *   - byte-exact full cursor scans comparing the source content against every
 *     reloaded/copied database (exact comparison, not a checksum);
 *   - a re-dump of every reloaded/copied database compared byte-for-byte
 *     with the original dump: the dump text is a pure function of the stored
 *     content, the table flags, the page size and the geometry, and
 *     mdbx_load inherits the geometry from the dump header, so no
 *     normalization of any kind is applied (verified for the file/pipe/
 *     purge legs and both copy modes);
 *   - exit 0 and zero stderr noise asserted for every tool invocation, so a
 *     silent truncation warning cannot hide behind a successful exit code.
 *
 * The named-tables cases (named_tables) add the multi-table section
 * machinery: named tables (dupsort, plain-binary, dupfixed, empty) alongside
 * raw main-table records, `mdbx_dump -a` sections with the trailing
 * main-table section, `mdbx_load -p` through the real pipe (the canonical
 * load-purge-multitable-trailing-main pipeline) and over a pre-populated
 * destination whose junk the purge must actually delete, and the
 * `mdbx_dump -s` / `mdbx_load -s` single-table shape. Seeds 2 and 3 carry
 * exotic table names (a NUL-bearing one, one with the newline and one with
 * the line-sentinel byte): the whole dump file becomes a VERSION=4 one
 * (the dump-v4-name-safe-set grammar of
 * https://github.com/Mithril-mine/libmdbx-devel/issues/1291, the marked
 * `database-len=` + hex `database=` pair per section), and every leg's
 * round-trip - including the byte-equal re-dumps - verifies the names.
 * The raw main-table keys cover both classes: they carry embedded NUL
 * bytes on every seed but 1, their positions rotating
 * leading/middle/trailing across the records and the seeds (the Guard
 * follow-up of issue
 * https://github.com/Mithril-mine/libmdbx-devel/issues/1235), while seed 1
 * keeps the ordinary NUL-free keys (the post-merge review of PR
 * https://github.com/Mithril-mine/libmdbx-devel/pull/1293): the old
 * `mdbx_dump -a` enumeration skipped NUL-keyed records before the ACCEDE
 * probe (dump-raw-main-nul-key-silently-dropped) and lost them silently
 * from the trailing MAIN section; since the enumeration's pre-scan fix a
 * raw record rides the trailing section whatever its key carries, and the
 * corpus exercises both classes on the `-a` legs - while staying clear of
 * the tables' byte patterns (a key that opens as a table under the ACCEDE
 * probe would be reclassified into a named section). Named-table content
 * keys and values carry NULs freely, and the main-table-only dump legs of
 * the binary shape cover NUL keys on the non-`-a` path.
 *
 * Deterministic: std::mt19937 with fixed per-(shape, seed) seeds, no clocks -
 * any failure reproduces exactly. POSIX-only (pipes and fork), registered
 * alongside the ut_tools corpus under UNIX && MDBX_BUILD_TOOLS. */

namespace {

constexpr unsigned kSeeds = 8;

enum class shape_id { ints, strings, multis, dupfixed, overflow, empties, binary };

struct rec {
  std::vector<uint8_t> key, val;
};

static std::string hex_view(const std::vector<uint8_t> &v) {
  static const char digits[] = "0123456789abcdef";
  std::string out;
  const size_t n = std::min<size_t>(v.size(), 16);
  for (size_t i = 0; i < n; ++i) {
    out += digits[v[i] >> 4];
    out += digits[v[i] & 15];
  }
  if (v.size() > n)
    out += "...";
  return out;
}

/* Tools are taken from the environment (the registration site passes the
 * $<TARGET_FILE:...> paths, the gh0485 pattern) or, when unset, looked up
 * next to the running test executable. */
static std::string tool_from_env_or_sibling(const char *env_name, const char *tool) {
  const char *via_env = getenv(env_name);
  return (via_env && *via_env) ? std::string(via_env) : tool_runner::tool_path(tool);
}

static const std::string dump_tool = tool_from_env_or_sibling("MDBX_TOOL_DUMP", "mdbx_dump");
static const std::string load_tool = tool_from_env_or_sibling("MDBX_TOOL_LOAD", "mdbx_load");
static const std::string copy_tool = tool_from_env_or_sibling("MDBX_TOOL_COPY", "mdbx_copy");

/* ------------------------------------------------------------------------ */
/* scratch artifacts: NOSUBDIR databases and the plain pipeline files       */

struct roundtrip_names {
  std::string src, rlf, rlp, rlp2, junk, cpf, cpc;
  std::string dump, pipe_stdout;
  std::string err_dump_f, err_dump_p, err_load_f, err_load_p, err_load_p2, err_load_pj, err_copy_f, err_copy_c;
  std::string redump_rlf, redump_rlp, redump_rlp2, redump_junk, redump_cpf, redump_cpc;
  std::string err_redump_rlf, err_redump_rlp, err_redump_rlp2, err_redump_junk, err_redump_cpf, err_redump_cpc;

  explicit roundtrip_names(const char *prefix) {
    const std::string base(prefix);
    src = base + "-src.mdbx";
    rlf = base + "-reload-file.mdbx";
    rlp = base + "-reload-pipe.mdbx";
    rlp2 = base + "-reload-purge.mdbx";
    junk = base + "-junk.mdbx";
    cpf = base + "-copy-plain.mdbx";
    cpc = base + "-copy-compact.mdbx";
    dump = base + "-dump.raw";
    pipe_stdout = base + "-load.stdout";
    err_dump_f = base + "-dump-file.stderr";
    err_dump_p = base + "-dump-pipe.stderr";
    err_load_f = base + "-load-file.stderr";
    err_load_p = base + "-load-pipe.stderr";
    err_load_p2 = base + "-load-purge.stderr";
    err_load_pj = base + "-load-purge-junk.stderr";
    err_copy_f = base + "-copy-plain.stderr";
    err_copy_c = base + "-copy-compact.stderr";
    redump_rlf = base + "-redump-file.raw";
    redump_rlp = base + "-redump-pipe.raw";
    redump_rlp2 = base + "-redump-purge.raw";
    redump_junk = base + "-redump-junk.raw";
    redump_cpf = base + "-redump-copy-plain.raw";
    redump_cpc = base + "-redump-copy-compact.raw";
    err_redump_rlf = base + "-redump-file.stderr";
    err_redump_rlp = base + "-redump-pipe.stderr";
    err_redump_rlp2 = base + "-redump-purge.stderr";
    err_redump_junk = base + "-redump-junk.stderr";
    err_redump_cpf = base + "-redump-copy-plain.stderr";
    err_redump_cpc = base + "-redump-copy-compact.stderr";
  }

  std::vector<const std::string *> env_paths() const { return {&src, &rlf, &rlp, &rlp2, &junk, &cpf, &cpc}; }
  std::vector<const std::string *> file_paths() const {
    return {&dump,           &pipe_stdout,    &err_dump_f,     &err_dump_p,      &err_load_f,
            &err_load_p,     &err_load_p2,    &err_load_pj,    &err_copy_f,      &err_copy_c,
            &redump_rlf,     &redump_rlp,     &redump_rlp2,    &redump_junk,     &redump_cpf,
            &redump_cpc,     &err_redump_rlf, &err_redump_rlp, &err_redump_rlp2, &err_redump_junk,
            &err_redump_cpf, &err_redump_cpc};
  }
};

/* Removes the plain (non-database) scratch files on every exit path; the
 * databases themselves are covered by the env_files_guard. */
class scratch_files_guard {
  const std::vector<std::string> paths;

  static void remove_one(const std::string &path, bool teardown) {
    if (remove(path.c_str()) != 0 && errno != ENOENT) {
      if (teardown)
        ADD_FAILURE() << "scratch_files_guard: unable to remove `" << path << "`, errno " << errno;
    }
  }

public:
  scratch_files_guard(std::initializer_list<std::string> names) : paths(names) {
    for (const auto &path : paths)
      remove_one(path, false);
  }
  ~scratch_files_guard() {
    for (const auto &path : paths)
      remove_one(path, true);
  }
};

static void wipe_scratch(const roundtrip_names &names) {
  for (const auto &path : names.env_paths())
    mdbx_env_delete(path->c_str(), MDBX_ENV_JUST_DELETE);
  for (const auto &path : names.file_paths())
    remove(path->c_str());
}

/* ------------------------------------------------------------------------ */
/* the deterministic data-shape generator                                   */

static MDBX_db_flags_t shape_flags(shape_id shape) {
  switch (shape) {
  case shape_id::ints:
    return MDBX_INTEGERKEY;
  case shape_id::multis:
    return MDBX_DUPSORT;
  case shape_id::dupfixed:
    return MDBX_DUPSORT | MDBX_DUPFIXED;
  default:
    return MDBX_db_flags_t(0);
  }
}

/* The byte-lexicographic order of libmdbx's default comparator: memcmp over
 * the common prefix, then the length. The explicit comparison avoids the
 * GCC-13 -Wstringop-overread false positive, which the synthesized
 * vector<uint8_t> spaceship triggers by misestimating the bound of its
 * __builtin_memcmp (an out-of-range [2^63, 2^64) length). */
static int bytes_lexical_cmp(const std::vector<uint8_t> &a, const std::vector<uint8_t> &b) {
  const size_t common = std::min(a.size(), b.size());
  const int rc = common ? std::memcmp(a.data(), b.data(), common) : 0;
  if (rc)
    return rc;
  return (a.size() < b.size()) ? -1 : (a.size() > b.size()) ? +1 : 0;
}

static void sort_records(shape_id shape, std::vector<rec> &recs) {
  if (shape == shape_id::ints) {
    /* the integerkey comparator: native-order uint32 keys of equal size */
    std::sort(recs.begin(), recs.end(), [](const rec &a, const rec &b) {
      uint32_t ka = 0, kb = 0;
      memcpy(&ka, a.key.data(), sizeof(ka));
      memcpy(&kb, b.key.data(), sizeof(kb));
      if (ka != kb)
        return ka < kb;
      return bytes_lexical_cmp(a.val, b.val) < 0;
    });
    return;
  }
  std::sort(recs.begin(), recs.end(), [](const rec &a, const rec &b) {
    const int rc = bytes_lexical_cmp(a.key, b.key);
    return rc ? rc < 0 : bytes_lexical_cmp(a.val, b.val) < 0;
  });
}

static std::vector<rec> generate_records(shape_id shape, unsigned seed) {
  std::mt19937 rng(UINT32_C(0x51ED270B) + seed * UINT32_C(0x9E3779B9) + 104729u * static_cast<unsigned>(shape));
  auto draw = [&rng]() -> unsigned { return static_cast<unsigned>(rng() & 0xffffffffu); };
  /* seed 0 is the empty database; seeds 1-3 are tiny; the rest are medium
   * (the overflow shape guarantees big multi-page values there) */
  const unsigned count = (seed == 0) ? 0u : (seed < 4u) ? 6u + draw() % 36u : 140u + draw() % 120u;
  std::vector<rec> recs;
  recs.reserve(count * 2u);
  char buf[48];
  uint32_t ints_key = UINT32_C(0x40000000);
  for (unsigned i = 0; i < count; ++i) {
    rec r;
    bool dup_only = false;
    switch (shape) {
    case shape_id::ints: {
      /* strictly increasing keys: a random per-record step accumulates */
      ints_key += 1u + draw() % 3u;
      r.key.resize(sizeof(ints_key));
      memcpy(r.key.data(), &ints_key, sizeof(ints_key));
      r.val.resize(draw() % 64u);
      for (auto &b : r.val)
        b = static_cast<uint8_t>(draw() & 0xff);
      break;
    }
    case shape_id::strings: {
      snprintf(buf, sizeof(buf), "k%06u-%08x", i, draw());
      r.key.assign(buf, buf + strlen(buf));
      r.val.resize(4u + draw() % 96u);
      for (auto &b : r.val)
        b = static_cast<uint8_t>('a' + draw() % 26u);
      break;
    }
    case shape_id::multis: {
      snprintf(buf, sizeof(buf), "m%06u", i);
      r.key.assign(buf, buf + strlen(buf));
      const unsigned dups = 1u + draw() % ((seed < 4u) ? 3u : 6u);
      for (unsigned d = 0; d < dups; ++d) {
        rec dup;
        dup.key = r.key;
        if (d == 0u && draw() % 5u == 0u) {
          /* an empty duplicate, at most one per key since (key, "") is unique */
          dup.val.clear();
        } else {
          snprintf(buf, sizeof(buf), "d%03u-%08x", d, draw());
          dup.val.assign(buf, buf + strlen(buf));
          /* keep at least the `d%03u` part, so duplicates stay unique */
          dup.val.resize(4u + draw() % std::max<size_t>(1u, dup.val.size() - 4u));
        }
        recs.push_back(std::move(dup));
      }
      dup_only = true;
      break;
    }
    case shape_id::dupfixed: {
      snprintf(buf, sizeof(buf), "f%06u", i);
      r.key.assign(buf, buf + strlen(buf));
      const unsigned dups = 1u + draw() % 4u;
      for (unsigned d = 0; d < dups; ++d) {
        rec dup;
        dup.key = r.key;
        /* every duplicate exactly 16 bytes long, as DUPFIXED requires */
        snprintf(buf, sizeof(buf), "%06x%08x", d, draw());
        dup.val.assign(16u, static_cast<uint8_t>('p'));
        memcpy(dup.val.data(), buf, strlen(buf));
        recs.push_back(std::move(dup));
      }
      dup_only = true;
      break;
    }
    case shape_id::overflow: {
      snprintf(buf, sizeof(buf), "o%06u", i);
      r.key.assign(buf, buf + strlen(buf));
      /* every fourth medium record spans overflow pages at any CI page size */
      const bool big = (seed >= 4u) && (i % 4u == 0u);
      r.val.resize(big ? (32u << 10) + draw() % 16384u : 8u + draw() % 600u);
      for (size_t j = 0; j < r.val.size(); ++j)
        r.val[j] = static_cast<uint8_t>('a' + (j * 7u + i) % 26u);
      break;
    }
    case shape_id::empties: {
      if (i == 0u)
        r.key.clear(); /* the only zero-length key possible */
      else {
        snprintf(buf, sizeof(buf), "e%06u", i);
        r.key.assign(buf, buf + strlen(buf));
      }
      if (i % 3u == 0u)
        r.val.clear();
      else {
        r.val.resize(2u + draw() % 40u);
        for (auto &b : r.val)
          b = static_cast<uint8_t>('a' + draw() % 26u);
      }
      break;
    }
    case shape_id::binary: {
      static const uint8_t specials[] = {0x00, 0x01, 0x09, 0x1F, 0x7F, 0x80, 0xC0, 0xFE, 0xFF};
      snprintf(buf, sizeof(buf), "b%06u", i);
      r.key.assign(buf, buf + strlen(buf));
      const unsigned tail = 1u + draw() % 5u;
      for (unsigned t = 0; t < tail; ++t)
        r.key.push_back((draw() % 2u == 0u) ? specials[draw() % (sizeof(specials) / sizeof(specials[0]))]
                                            : static_cast<uint8_t>(draw() & 0xff));
      if (draw() % 5u == 0u) {
        r.val.clear();
      } else {
        r.val.resize(1u + draw() % 200u);
        for (auto &b : r.val)
          b = static_cast<uint8_t>(draw() & 0xff);
      }
      break;
    }
    }
    if (dup_only)
      continue; /* the multis/dupfixed records were pushed per-duplicate */
    /* zero-length keys/values are legal content; only a record that would be
     * entirely empty (which happens nowhere but the empties shape) is skipped */
    if (!r.key.empty() || !r.val.empty() || shape == shape_id::empties)
      recs.push_back(std::move(r));
  }
  if (shape == shape_id::overflow && seed >= 4u) {
    /* the byte-count edges of the dump/load line machinery, appended after
     * the random stream so the historical seeds keep their generated records:
     * a key at the page-size-derived maxkeysize (the size mdbx_load dims its
     * key buffer around, taken from the limits API, never a constant), a
     * value whose hex line fits the loader's initial line buffer and one just
     * past it, and a value whose hex line crosses the loader's bounded
     * read-fragment size. */
    rec big_key;
    const size_t maxkey = (size_t)mdbx_limits_keysize_max(0, MDBX_db_flags_t(0));
    big_key.key.resize(maxkey);
    big_key.key[0] = 'o';
    big_key.key[1] = 'm';
    for (size_t i = 2; i < big_key.key.size(); ++i)
      big_key.key[i] = static_cast<uint8_t>('k' + (i * 13u) % 26u);
    big_key.val.assign(64u, 'e');
    recs.push_back(std::move(big_key));
    static const size_t edge_sizes[] = {2047, 2048, 40000};
    for (unsigned e = 0; e < sizeof(edge_sizes) / sizeof(edge_sizes[0]); ++e) {
      rec edge;
      snprintf(buf, sizeof(buf), "oz%06u", e);
      edge.key.assign(buf, buf + strlen(buf));
      edge.val.resize(edge_sizes[e]);
      for (size_t j = 0; j < edge.val.size(); ++j)
        edge.val[j] = static_cast<uint8_t>('a' + (j * 11u + e) % 26u);
      recs.push_back(std::move(edge));
    }
  }
  sort_records(shape, recs);
  return recs;
}

/* Two junk records the destination of the purge-over-junk leg is seeded
 * with: shape-compatible, and their keys cannot collide the generated set
 * (the ints keys stay around 0x40000000, the others carry their shape's
 * letter prefix), so a leftover junk record is always a detectable
 * difference. The dupfixed shape's value size stays 16: DUPFIXED pins one
 * duplicate size per table (dupfix_size), and a junk seed of another width
 * would make the load itself refuse the destination with MDBX_BAD_VALSIZE. */
static std::vector<rec> junk_records(shape_id shape) {
  std::vector<rec> recs;
  char buf[16];
  const size_t value_size = (shape == shape_id::dupfixed) ? 16u : 7u;
  for (unsigned j = 0; j < 2u; ++j) {
    rec r;
    if (shape == shape_id::ints) {
      uint32_t k;
      static_assert(sizeof(k) == 4, "the junk ints key rides the native uint32 width");
      k = UINT32_C(0xfffffff0) + j;
      r.key.assign(reinterpret_cast<const uint8_t *>(&k), reinterpret_cast<const uint8_t *>(&k) + sizeof(k));
      r.val.assign(4u, static_cast<uint8_t>('J' + j));
    } else {
      snprintf(buf, sizeof(buf), "junk-%02u", j);
      r.key.assign(buf, buf + strlen(buf));
      r.val.assign(value_size, static_cast<uint8_t>('J' + j));
    }
    recs.push_back(std::move(r));
  }
  return recs;
}

/* ------------------------------------------------------------------------ */
/* filling and scanning the databases                                       */

static void create_db(const char *path, shape_id shape, const std::vector<rec> &recs) {
  MDBX_env *env = nullptr;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_create(&env));
  /* the overwrite_live_dest_gh0058/59/71/72 idiom: an explicit modest upper bound, since
   * the default ~8 GiB geometry cannot be mapped by the spawned tools in the
   * ASan/Valgrind cells; the dump carries it to mdbx_load as the geometry
   * line, so the reloaded databases inherit it and no -G override is needed */
  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_set_geometry(env, -1, -1, 64 << 20, -1, -1, -1));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_open(env, path, MDBX_NOSUBDIR, 0644));
  MDBX_txn *txn = nullptr;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_begin(env, nullptr, MDBX_TXN_READWRITE, &txn));
  MDBX_dbi dbi = 0;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn, nullptr, shape_flags(shape) | MDBX_CREATE, &dbi));
  for (const rec &r : recs) {
    MDBX_val key = {(void *)r.key.data(), r.key.size()};
    MDBX_val data = {(void *)r.val.data(), r.val.size()};
    ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn, dbi, &key, &data, MDBX_UPSERT)) << "put failed at key " << hex_view(r.key);
  }
  ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_commit(txn));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_close(env));
}

static rec take_rec(const MDBX_val &k, const MDBX_val &v) {
  rec r;
  if (k.iov_len) {
    const uint8_t *kb = static_cast<const uint8_t *>(k.iov_base);
    r.key.assign(kb, kb + k.iov_len);
  }
  if (v.iov_len) {
    const uint8_t *vb = static_cast<const uint8_t *>(v.iov_base);
    r.val.assign(vb, vb + v.iov_len);
  }
  return r;
}

/* Full cursor scan of one table (name = nullptr for the main table) of an
 * environment, duplicates flattened in the stored order. The name rides a
 * length-explicit slice (mdbx_dbi_open2): the exotic table names carry
 * NUL and control bytes a C-string would truncate. EXPECT-only: usable
 * from a value-returning helper; a broken scan yields an empty vector and
 * the comparison reports. */
static std::vector<rec> scan_table(const char *path, const std::string *name) {
  std::vector<rec> recs;
  MDBX_env *env = nullptr;
  EXPECT_EQ(MDBX_SUCCESS, mdbx_env_create(&env));
  /* a named table cannot be opened without a dbi slot: the default maxdbs
   * of a fresh environment is zero (MDBX_DBS_FULL) */
  EXPECT_EQ(MDBX_SUCCESS, mdbx_env_set_maxdbs(env, 1));
  EXPECT_EQ(MDBX_SUCCESS, mdbx_env_open(env, path, MDBX_RDONLY, 0));
  MDBX_txn *txn = nullptr;
  EXPECT_EQ(MDBX_SUCCESS, mdbx_txn_begin(env, nullptr, MDBX_TXN_RDONLY, &txn));
  MDBX_dbi dbi = 0;
  MDBX_val name_val = name ? MDBX_val{(void *)name->data(), name->size()} : MDBX_val{nullptr, 0};
  EXPECT_EQ(MDBX_SUCCESS, mdbx_dbi_open2(txn, name ? &name_val : nullptr, MDBX_DB_ACCEDE, &dbi));
  unsigned flags = 0;
  EXPECT_EQ(MDBX_SUCCESS, mdbx_dbi_flags(txn, dbi, &flags));
  const bool dupsort = (flags & MDBX_DUPSORT) != 0;
  MDBX_cursor *cursor = nullptr;
  EXPECT_EQ(MDBX_SUCCESS, mdbx_cursor_open(txn, dbi, &cursor));
  MDBX_val key, data;
  int rc = mdbx_cursor_get(cursor, &key, &data, MDBX_FIRST);
  while (rc == MDBX_SUCCESS) {
    recs.push_back(take_rec(key, data));
    rc = mdbx_cursor_get(cursor, &key, &data, dupsort ? MDBX_NEXT_DUP : MDBX_NEXT);
    if (dupsort && rc == MDBX_NOTFOUND)
      rc = mdbx_cursor_get(cursor, &key, &data, MDBX_NEXT);
  }
  EXPECT_EQ(MDBX_NOTFOUND, rc) << "cursor walk of `" << path << "` failed, rc " << rc;
  mdbx_cursor_close(cursor);
  mdbx_txn_abort(txn);
  EXPECT_EQ(MDBX_SUCCESS, mdbx_env_close(env));
  return recs;
}

static std::vector<rec> scan_db(const char *path) { return scan_table(path, nullptr); }

/* A printable view of a table name for diagnostics: the exotic names carry
 * NUL and control bytes that would truncate or leak into a failure
 * message. */
static std::string name_view(const std::string &name) {
  static const char digits[] = "0123456789abcdef";
  std::string out;
  for (const unsigned char c : name) {
    if (c >= 0x20 && c != 0x7f)
      out.push_back(static_cast<char>(c));
    else {
      out.push_back('\\');
      out.push_back('x');
      out.push_back(digits[c >> 4]);
      out.push_back(digits[c & 15]);
    }
  }
  return out;
}

/* The raw main-table records of a multi-table database: the records whose
 * keys do not name one of the named tables. The descriptors are main-table
 * records too, and mdbx_dump -a / mdbx_load -p split them out by the ACCEDE
 * probe; here the scan skips the names the test itself created - identical
 * split for content that never collides a raw key with a table name. */
static std::vector<rec> scan_raw_main(const char *path, const std::vector<std::string> &skip_names) {
  std::vector<rec> recs;
  MDBX_env *env = nullptr;
  EXPECT_EQ(MDBX_SUCCESS, mdbx_env_create(&env));
  EXPECT_EQ(MDBX_SUCCESS, mdbx_env_open(env, path, MDBX_RDONLY, 0));
  MDBX_txn *txn = nullptr;
  EXPECT_EQ(MDBX_SUCCESS, mdbx_txn_begin(env, nullptr, MDBX_TXN_RDONLY, &txn));
  MDBX_dbi dbi = 0;
  EXPECT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn, nullptr, MDBX_DB_ACCEDE, &dbi));
  MDBX_cursor *cursor = nullptr;
  EXPECT_EQ(MDBX_SUCCESS, mdbx_cursor_open(txn, dbi, &cursor));
  MDBX_val key, data;
  int rc = mdbx_cursor_get(cursor, &key, &data, MDBX_FIRST);
  while (rc == MDBX_SUCCESS) {
    bool skipped = false;
    for (const auto &name : skip_names) {
      if (key.iov_len == name.size() && memcmp(key.iov_base, name.data(), key.iov_len) == 0) {
        skipped = true;
        break;
      }
    }
    if (!skipped)
      recs.push_back(take_rec(key, data));
    rc = mdbx_cursor_get(cursor, &key, &data, MDBX_NEXT);
  }
  EXPECT_EQ(MDBX_NOTFOUND, rc) << "main-table walk of `" << path << "` failed, rc " << rc;
  mdbx_cursor_close(cursor);
  mdbx_txn_abort(txn);
  EXPECT_EQ(MDBX_SUCCESS, mdbx_env_close(env));
  return recs;
}

static void expect_same_content(const char *label, const std::vector<rec> &origin, const std::vector<rec> &other) {
  ASSERT_EQ(origin.size(), other.size()) << label << ": the entry count differs";
  for (size_t i = 0; i < origin.size(); ++i) {
    if (origin[i].key != other[i].key) {
      ADD_FAILURE() << label << ": key of entry " << i << " differs: " << hex_view(origin[i].key) << " vs "
                    << hex_view(other[i].key);
      return;
    }
    if (origin[i].val != other[i].val) {
      ADD_FAILURE() << label << ": value of entry " << i << " (key " << hex_view(origin[i].key) << ") differs, "
                    << origin[i].val.size() << "B vs " << other[i].val.size() << "B";
      return;
    }
  }
}

/* ------------------------------------------------------------------------ */
/* running the tools                                                        */

static std::string joined_args(const std::vector<std::string> &args) {
  std::string out;
  for (const auto &a : args) {
    if (!out.empty())
      out += ' ';
    out += a;
  }
  return out;
}

/* In development builds (MDBX_DEBUG > 0) the library NOTICE-logs its internal
 * traces to stderr unless a logger is installed, and the quiet-mode tools
 * don't install one. Such lines are environment noise, not the tools'
 * contract (the golden_runner allows them at marked positions): every library
 * trace carries the `function:line ` (or bare `line: `) prefix, so a stderr
 * line without it can only be the tool's own diagnostic - a failure here.
 * Release builds log nothing, so the assertion is strict there. */
static bool is_library_trace_line(const std::string &line) {
  size_t name = 0;
  while (name < line.size() && (isalnum(static_cast<unsigned char>(line[name])) || line[name] == '_'))
    ++name;
  if (name == 0) {
    /* the no-function form of the debug_log() prefix */
    size_t digits = 0;
    while (digits < line.size() && isdigit(static_cast<unsigned char>(line[digits])) != 0)
      ++digits;
    return digits > 0 && digits < line.size() && line[digits] == ' ';
  }
  size_t digits = name + 1;
  while (digits < line.size() && isdigit(static_cast<unsigned char>(line[digits])) != 0)
    ++digits;
  return digits > name + 1 && digits < line.size() && line[digits] == ' ';
}

static void expect_stderr_quiet(const char *label, const std::string &path) {
  std::ifstream in(path, std::ios::binary);
  const std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  size_t begin = 0;
  while (begin < content.size()) {
    size_t end = content.find('\n', begin);
    if (end == std::string::npos)
      end = content.size();
    const std::string line = content.substr(begin, end - begin);
    if (!line.empty() && !is_library_trace_line(line)) {
      ADD_FAILURE() << label << " wrote to stderr: `" << line << "`";
      return;
    }
    begin = end + 1;
  }
}

static void run_tool_quietly(const char *label, const std::vector<std::string> &args, const std::string &stderr_path) {
  const int rc = tool_runner::run(args, nullptr, nullptr, stderr_path.c_str());
  ASSERT_EQ(0, rc) << "`" << joined_args(args) << "` exited " << rc;
  expect_stderr_quiet(label, stderr_path);
}

/* child-side redirection for the pipeline below; the children exec at once,
 * so nothing else of the parent's state leaks into them */
static void child_redirect(int target_fd, const std::string &path) {
  const int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
  if (fd < 0 || dup2(fd, target_fd) < 0)
    _exit(126);
  close(fd);
}

/* mdbx_dump with its stdout wired to a real pipe feeding mdbx_load's stdin:
 * the stdio pass-through path (printf -> pipe -> fgets/fgetc) in which the
 * campaign's load defects lived. Both exit codes must be zero and both
 * stderr captures empty. */
static void run_pipeline(const std::vector<std::string> &producer_args, const std::vector<std::string> &consumer_args,
                         const std::string &producer_stderr, const std::string &consumer_stdout,
                         const std::string &consumer_stderr) {
  int fds[2];
  ASSERT_EQ(0, pipe(fds));
  std::vector<std::string> producer = producer_args, consumer = consumer_args;
  std::vector<char *> producer_argv, consumer_argv;
  for (auto &a : producer)
    producer_argv.push_back(&a[0]);
  for (auto &a : consumer)
    consumer_argv.push_back(&a[0]);
  producer_argv.push_back(nullptr);
  consumer_argv.push_back(nullptr);

  const pid_t pid_write = fork();
  ASSERT_NE(-1, pid_write);
  if (pid_write == 0) {
    mdbx_tst::xdup2(fds[1], STDOUT_FILENO);
    close(fds[0]);
    close(fds[1]);
    child_redirect(STDERR_FILENO, producer_stderr);
    execvp(producer_argv[0], producer_argv.data());
    _exit(127);
  }
  const pid_t pid_read = fork();
  ASSERT_NE(-1, pid_read);
  if (pid_read == 0) {
    mdbx_tst::xdup2(fds[0], STDIN_FILENO);
    close(fds[0]);
    close(fds[1]);
    child_redirect(STDOUT_FILENO, consumer_stdout);
    child_redirect(STDERR_FILENO, consumer_stderr);
    execvp(consumer_argv[0], consumer_argv.data());
    _exit(127);
  }
  close(fds[0]);
  close(fds[1]);

  int status = 0;
  ASSERT_EQ(pid_write, waitpid(pid_write, &status, 0));
  const int rc_write = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
  status = 0;
  ASSERT_EQ(pid_read, waitpid(pid_read, &status, 0));
  const int rc_read = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);

  ASSERT_EQ(0, rc_write) << "`" << joined_args(producer_args) << "` (pipe producer) exited " << rc_write;
  ASSERT_EQ(0, rc_read) << "`" << joined_args(consumer_args) << "` (pipe consumer) exited " << rc_read;
  expect_stderr_quiet("mdbx_dump (pipe producer)", producer_stderr);
  expect_stderr_quiet("mdbx_load (pipe consumer)", consumer_stderr);
}

/* ------------------------------------------------------------------------ */
/* the dump byte-equality of the round trip                                  */

/* Two dump files must be byte-for-byte identical; any difference is reported
 * with the first differing byte offset (not a checksum: exact bytes). */
static void expect_file_bytes_equal(const char *expected_path, const char *actual_path, const char *label) {
  std::ifstream expected_in(expected_path, std::ios::binary);
  ASSERT_TRUE(expected_in.is_open()) << label << ": cannot read `" << expected_path << "`";
  const std::string expected((std::istreambuf_iterator<char>(expected_in)), std::istreambuf_iterator<char>());
  std::ifstream actual_in(actual_path, std::ios::binary);
  ASSERT_TRUE(actual_in.is_open()) << label << ": cannot read `" << actual_path << "`";
  const std::string actual((std::istreambuf_iterator<char>(actual_in)), std::istreambuf_iterator<char>());
  ASSERT_EQ(expected.size(), actual.size())
      << label << ": the dump size differs, " << expected.size() << "B vs " << actual.size() << "B";
  for (size_t i = 0; i < expected.size(); ++i) {
    if (expected[i] != actual[i]) {
      ADD_FAILURE() << label << ": the dumps differ at byte " << i << " of " << expected.size();
      return;
    }
  }
}

/* Re-dumps one leg's database (`mdbx_dump -n`, the same bytevalue mode and
 * the same -a shape the original dump used) and compares the bytes with the
 * reference dump. No normalization: the dump text is a pure function of the
 * stored content, the table flags, the page size and the geometry, and
 * mdbx_load inherits the geometry from the dump header, so the re-dump of a
 * correctly reloaded or copied database is byte-identical to the original
 * dump. */
static void expect_redump_byte_equal(const std::string &reference_dump, const char *label, bool all_tables,
                                     const std::string &db, const std::string &out, const std::string &err) {
  std::vector<std::string> args = {dump_tool, "-q", "-n"};
  if (all_tables)
    args.push_back("-a");
  args.push_back("-f");
  args.push_back(out);
  args.push_back(db);
  run_tool_quietly("mdbx_dump (re-dump)", args, err);
  expect_file_bytes_equal(reference_dump.c_str(), out.c_str(), label);
}

/* ------------------------------------------------------------------------ */
/* the round trip itself                                                    */

static void roundtrip_case(shape_id shape, const roundtrip_names &names) {
  for (unsigned seed = 0; seed < kSeeds; ++seed) {
    wipe_scratch(names);
    const std::vector<rec> expected = generate_records(shape, seed);
    create_db(names.src.c_str(), shape, expected);

    const std::vector<rec> origin = scan_db(names.src.c_str());
    expect_same_content("generated records vs source scan", expected, origin);

    /* dump -> dump file -> load */
    run_tool_quietly("mdbx_dump", {dump_tool, "-q", "-n", "-f", names.dump, names.src}, names.err_dump_f);
    run_tool_quietly("mdbx_load", {load_tool, "-q", "-n", "-f", names.dump, names.rlf}, names.err_load_f);

    /* dump -> stdout pipe -> load stdin */
    run_pipeline({dump_tool, "-q", "-n", names.src}, {load_tool, "-q", "-n", names.rlp}, names.err_dump_p,
                 names.pipe_stdout, names.err_load_p);

    /* dump -> load -p (purge) from the dump file into a fresh database: the
     * purge-scan path of load-purge-multitable-trailing-main over a main
     * table that carries no named tables */
    run_tool_quietly("mdbx_load -p", {load_tool, "-q", "-n", "-p", "-f", names.dump, names.rlp2}, names.err_load_p2);

    /* load -p over a pre-populated destination: the purge must delete the
     * junk, not fail and not leave it behind (the named family's junk leg
     * over the plain shapes). For the dupsort shapes the destination's main
     * table is a DUPSORT one, whose purge rides mdbx_drop(): every ACCEDE
     * probe of a DUPSORT main answers MDBX_NOTFOUND (dbi_open_locked()'s
     * DUPSORT-main early return), indistinguishable from the walk's own
     * end, so the LOCKFREE=OFF builds stopped the classification walk at
     * its first record, deleting nothing yet reporting success. */
    create_db(names.junk.c_str(), shape, junk_records(shape));
    run_tool_quietly("mdbx_load -p (junk)", {load_tool, "-q", "-n", "-p", "-f", names.dump, names.junk},
                     names.err_load_pj);

    /* copies: forced plain and compacting */
    run_tool_quietly("mdbx_copy", {copy_tool, "-q", "-n", "-f", names.src, names.cpf}, names.err_copy_f);
    run_tool_quietly("mdbx_copy", {copy_tool, "-q", "-n", "-c", names.src, names.cpc}, names.err_copy_c);

    expect_same_content("reload from dump file vs source", origin, scan_db(names.rlf.c_str()));
    expect_same_content("reload through stdin/stdout pipes vs source", origin, scan_db(names.rlp.c_str()));
    expect_same_content("purged reload vs source", origin, scan_db(names.rlp2.c_str()));
    expect_same_content("plain copy vs source", origin, scan_db(names.cpf.c_str()));
    expect_same_content("compacting copy vs source", origin, scan_db(names.cpc.c_str()));

    /* the re-dump of every leg's database must be byte-equal to the original
     * dump (no normalization, see expect_redump_byte_equal) */
    expect_redump_byte_equal(names.dump, "re-dump of the file-reloaded database vs the original dump", false, names.rlf,
                             names.redump_rlf, names.err_redump_rlf);
    expect_redump_byte_equal(names.dump, "re-dump of the pipe-reloaded database vs the original dump", false, names.rlp,
                             names.redump_rlp, names.err_redump_rlp);
    expect_redump_byte_equal(names.dump, "re-dump of the purged reload vs the original dump", false, names.rlp2,
                             names.redump_rlp2, names.err_redump_rlp2);
    expect_same_content("purged reload over junk vs source", origin, scan_db(names.junk.c_str()));
    expect_redump_byte_equal(names.dump, "re-dump of the junk-purged reload vs the original dump", false, names.junk,
                             names.redump_junk, names.err_redump_junk);
    expect_redump_byte_equal(names.dump, "re-dump of the plain copy vs the original dump", false, names.cpf,
                             names.redump_cpf, names.err_redump_cpf);
    expect_redump_byte_equal(names.dump, "re-dump of the compacting copy vs the original dump", false, names.cpc,
                             names.redump_cpc, names.err_redump_cpc);
  }
}

static void run_roundtrip_test(shape_id shape, const char *prefix) {
  const roundtrip_names names(prefix);
  const env_files_guard env_guard({names.src.c_str(), names.rlf.c_str(), names.rlp.c_str(), names.rlp2.c_str(),
                                   names.junk.c_str(), names.cpf.c_str(), names.cpc.c_str()});
  const scratch_files_guard files_guard(
      {names.dump,           names.pipe_stdout,    names.err_dump_f,     names.err_dump_p,      names.err_load_f,
       names.err_load_p,     names.err_load_p2,    names.err_load_pj,    names.err_copy_f,      names.err_copy_c,
       names.redump_rlf,     names.redump_rlp,     names.redump_rlp2,    names.redump_junk,     names.redump_cpf,
       names.redump_cpc,     names.err_redump_rlf, names.err_redump_rlp, names.err_redump_rlp2, names.err_redump_junk,
       names.err_redump_cpf, names.err_redump_cpc});
  roundtrip_case(shape, names);
}

/* ------------------------------------------------------------------------ */
/* the named-tables family: the dump -a section machinery, the load -p purge *
 * and the dump/load -s single-table shape                                   */

constexpr unsigned kNamedSeeds = 4;

/* The generated content of a multi-table database: the named tables (the
 * std::map keeps them in the main table's key order, which is the order the
 * `mdbx_dump -a` sections follow) and the raw main-table records. */
struct named_content {
  using tables_t = std::map<std::string, std::pair<MDBX_db_flags_t, std::vector<rec>>>;
  tables_t tables;
  std::vector<rec> raw;
};

/* Scratch artifacts of the named-tables cases: eight databases (source,
 * file reload, pipe purge reload, purge-over-junk destination, both copies,
 * the -s reload, the -s v4 reload) and their dumps, re-dumps and stderr
 * captures. */
struct named_names {
  std::string src, rlf, rlp, junk, cpf, cpc, srl, s4rl;
  std::string dump, sdump, s4dump, pipe_stdout;
  std::string err_dump_a, err_dump_p, err_load_f, err_load_p, err_load_pj, err_dump_s, err_load_s;
  std::string err_dump_s4, err_load_s4;
  std::string err_copy_f, err_copy_c;
  std::string redump_rlf, redump_rlp, redump_junk, redump_cpf, redump_cpc, redump_s, redump_s4;
  std::string err_redump_rlf, err_redump_rlp, err_redump_junk, err_redump_cpf, err_redump_cpc, err_redump_s;
  std::string err_redump_s4;

  explicit named_names(const char *prefix) {
    const std::string base(prefix);
    src = base + "-src.mdbx";
    rlf = base + "-reload-file.mdbx";
    rlp = base + "-reload-pipe.mdbx";
    junk = base + "-junk.mdbx";
    cpf = base + "-copy-plain.mdbx";
    cpc = base + "-copy-compact.mdbx";
    srl = base + "-s-reload.mdbx";
    s4rl = base + "-s4-reload.mdbx";
    dump = base + "-dump-all.raw";
    sdump = base + "-dump-s.raw";
    s4dump = base + "-dump-s4.raw";
    pipe_stdout = base + "-load.stdout";
    err_dump_a = base + "-dump-all.stderr";
    err_dump_p = base + "-dump-pipe.stderr";
    err_load_f = base + "-load-file.stderr";
    err_load_p = base + "-load-pipe.stderr";
    err_load_pj = base + "-load-purge-junk.stderr";
    err_dump_s = base + "-dump-s.stderr";
    err_load_s = base + "-load-s.stderr";
    err_dump_s4 = base + "-dump-s4.stderr";
    err_load_s4 = base + "-load-s4.stderr";
    err_copy_f = base + "-copy-plain.stderr";
    err_copy_c = base + "-copy-compact.stderr";
    redump_rlf = base + "-redump-file.raw";
    redump_rlp = base + "-redump-pipe.raw";
    redump_junk = base + "-redump-junk.raw";
    redump_cpf = base + "-redump-copy-plain.raw";
    redump_cpc = base + "-redump-copy-compact.raw";
    redump_s = base + "-redump-s.raw";
    redump_s4 = base + "-redump-s4.raw";
    err_redump_rlf = base + "-redump-file.stderr";
    err_redump_rlp = base + "-redump-pipe.stderr";
    err_redump_junk = base + "-redump-junk.stderr";
    err_redump_cpf = base + "-redump-copy-plain.stderr";
    err_redump_cpc = base + "-redump-copy-compact.stderr";
    err_redump_s = base + "-redump-s.stderr";
    err_redump_s4 = base + "-redump-s4.stderr";
  }

  std::vector<const std::string *> env_paths() const { return {&src, &rlf, &rlp, &junk, &cpf, &cpc, &srl, &s4rl}; }
  std::vector<const std::string *> file_paths() const {
    return {&dump,           &sdump,          &s4dump,         &pipe_stdout,    &err_dump_a,
            &err_dump_p,     &err_load_f,     &err_load_p,     &err_load_pj,    &err_dump_s,
            &err_load_s,     &err_dump_s4,    &err_load_s4,    &err_copy_f,     &err_copy_c,
            &redump_rlf,     &redump_rlp,     &redump_junk,    &redump_cpf,     &redump_cpc,
            &redump_s,       &redump_s4,      &err_redump_rlf, &err_redump_rlp, &err_redump_junk,
            &err_redump_cpf, &err_redump_cpc, &err_redump_s,   &err_redump_s4};
  }
};

static void wipe_named_scratch(const named_names &names) {
  for (const auto &path : names.env_paths())
    mdbx_env_delete(path->c_str(), MDBX_ENV_JUST_DELETE);
  for (const auto &path : names.file_paths())
    remove(path->c_str());
}

/* The table roster and the raw-record count of a seed. `alpha` (dupsort,
 * printable keys) exists in every seed so the -s legs are uniform; seeds 2
 * and 3 add the exotic names (a NUL-bearing one, one with the newline, one
 * with the line-sentinel byte and the 8124-byte bound one at the 16 KiB
 * page), making their dumps VERSION=4 files;
 * seed 3 carries no raw main-table records at all, the `mdbx_dump -a`
 * shape whose output has no trailing main-table section. */
static void named_roster(unsigned seed, bool &alpha, bool &zebra, bool &fixtbl, bool &emptytbl, bool &exotic,
                         unsigned &raw_count) {
  alpha = true;
  zebra = (seed == 1u || seed == 2u);
  fixtbl = (seed == 2u || seed == 3u);
  emptytbl = (seed == 1u || seed == 2u);
  exotic = (seed == 2u || seed == 3u);
  switch (seed) {
  case 0:
    raw_count = 1u;
    break;
  case 1:
    raw_count = 3u;
    break;
  case 2:
    raw_count = 40u;
    break;
  default:
    raw_count = 0u;
    break;
  }
}

/* The exotic table names of the VERSION=4 legs (seeds 2 and 3): a
 * NUL-bearing one, one with the newline byte and one with the 0x01 line
 * sentinel - bytes no plain `database=` line can carry (the
 * dump-v4-name-safe-set grammar). Stored length-explicitly: a C-string
 * would truncate at the NUL. */
static const std::string nul_name("ex\0otic", 7);
static const std::string newline_name(std::string("ctl\nx", 5));
static const std::string sentinel_name(std::string("d\x01l", 3));
/* The over-long exotic name (issue
 * https://github.com/Mithril-mine/libmdbx-devel/issues/1291's test plan): a
 * table name at the engine's per-page bound, exercised at the 16 KiB page
 * where the bound is 8124 bytes and the marked `database=` line (~16.3 KB)
 * crosses the loader's initial 4096-byte header buffer (readhdr's grow
 * loop). The length derives from the limits API at that page size - the
 * DUPSORT flavor computes it by the same leaf expression that bounds
 * dbi_open()'s names - never a constant; the create ASSERT of
 * create_named_db() checks the premise. */
static const std::string long_exotic_name([] {
  const size_t bound = (size_t)mdbx_limits_keysize_max(16384, MDBX_DUPSORT);
  std::string name("longname-");
  name.resize(bound, 'l');
  return name;
}());

static void append_dupsort_dups(std::vector<rec> &recs, const std::string &key, unsigned dups, unsigned salt) {
  char buf[64];
  for (unsigned d = 0; d < dups; ++d) {
    rec dup;
    dup.key.assign(key.begin(), key.end());
    if (d == 0u && (salt + d) % 5u == 0u) {
      /* an empty duplicate, at most one per key since (key, "") is unique */
      dup.val.clear();
    } else {
      snprintf(buf, sizeof(buf), "d%02u-%08x", d, salt * 2654435761u + d * 40503u);
      dup.val.assign(buf, buf + strlen(buf));
    }
    recs.push_back(std::move(dup));
  }
}

static named_content generate_named(unsigned seed) {
  std::mt19937 rng(UINT32_C(0x51ED270B) + UINT32_C(0xC0FFEE11) + seed * UINT32_C(0x9E3779B9));
  auto draw = [&rng]() -> unsigned { return static_cast<unsigned>(rng() & 0xffffffffu); };
  char buf[64];
  static const uint8_t specials[] = {0x00, 0x01, 0x09, 0x1F, 0x7F, 0x80, 0xC0, 0xFE, 0xFF};
  named_content content;
  bool alpha, zebra, fixtbl, emptytbl, exotic;
  unsigned raw_count;
  named_roster(seed, alpha, zebra, fixtbl, emptytbl, exotic, raw_count);

  if (alpha) {
    std::vector<rec> recs;
    const unsigned keys = 2u + draw() % 9u;
    for (unsigned i = 0; i < keys; ++i) {
      snprintf(buf, sizeof(buf), "a%04u", i);
      append_dupsort_dups(recs, std::string(buf), 1u + draw() % 5u, i + seed * 17u);
    }
    std::sort(recs.begin(), recs.end(), [](const rec &a, const rec &b) {
      const int rc = bytes_lexical_cmp(a.key, b.key);
      return rc ? rc < 0 : bytes_lexical_cmp(a.val, b.val) < 0;
    });
    content.tables["alpha"] = {MDBX_DUPSORT, std::move(recs)};
  }
  if (zebra) {
    /* the plain-binary named table: keys carry NUL and high bytes in their
     * tails, values are arbitrary bytes including NULs */
    std::vector<rec> recs;
    const unsigned keys = 2u + draw() % 13u;
    for (unsigned i = 0; i < keys; ++i) {
      rec r;
      snprintf(buf, sizeof(buf), "z%04u", i);
      r.key.assign(buf, buf + strlen(buf));
      const unsigned tail = 1u + draw() % 5u;
      for (unsigned t = 0; t < tail; ++t)
        r.key.push_back((draw() % 2u == 0u) ? specials[draw() % (sizeof(specials) / sizeof(specials[0]))]
                                            : static_cast<uint8_t>(draw() & 0xff));
      if (draw() % 5u == 0u)
        r.val.clear();
      else {
        r.val.resize(1u + draw() % 120u);
        for (auto &b : r.val)
          b = static_cast<uint8_t>(draw() & 0xff);
      }
      recs.push_back(std::move(r));
    }
    std::sort(recs.begin(), recs.end(), [](const rec &a, const rec &b) {
      const int rc = bytes_lexical_cmp(a.key, b.key);
      return rc ? rc < 0 : bytes_lexical_cmp(a.val, b.val) < 0;
    });
    content.tables["zebra"] = {MDBX_db_flags_t(0), std::move(recs)};
  }
  if (fixtbl) {
    std::vector<rec> recs;
    const unsigned keys = 2u + draw() % 9u;
    for (unsigned i = 0; i < keys; ++i) {
      snprintf(buf, sizeof(buf), "f%04u", i);
      const std::string key(buf);
      const unsigned dups = 1u + draw() % 4u;
      for (unsigned d = 0; d < dups; ++d) {
        rec dup;
        dup.key.assign(key.begin(), key.end());
        /* every duplicate exactly 16 bytes long, as DUPFIXED requires */
        snprintf(buf, sizeof(buf), "%06x%08x", d, draw());
        dup.val.assign(16u, static_cast<uint8_t>('p'));
        memcpy(dup.val.data(), buf, strlen(buf));
        recs.push_back(std::move(dup));
      }
    }
    std::sort(recs.begin(), recs.end(), [](const rec &a, const rec &b) {
      const int rc = bytes_lexical_cmp(a.key, b.key);
      return rc ? rc < 0 : bytes_lexical_cmp(a.val, b.val) < 0;
    });
    content.tables["fixtbl"] = {MDBX_DUPSORT | MDBX_DUPFIXED, std::move(recs)};
  }
  if (emptytbl)
    /* a named table with a descriptor and no records: a `mdbx_dump -a`
     * section whose header is followed by DATA=END right away */
    content.tables["emptytbl"] = {MDBX_db_flags_t(0), {}};
  if (exotic) {
    /* the exotic-named tables: their names force the whole dump file to
     * the VERSION=4 format (the marked pair), their records stay plain
     * printable so the name machinery alone is under test. Placed after
     * the print-format draws above so the historical seeds keep their
     * generated records. */
    for (const std::string &name : {nul_name, newline_name, sentinel_name, long_exotic_name}) {
      std::vector<rec> recs;
      for (unsigned i = 0; i < 1u + draw() % 5u; ++i) {
        rec r;
        snprintf(buf, sizeof(buf), "x%02u-%08x", i, draw());
        r.key.assign(buf, buf + strlen(buf));
        r.val.resize(2u + draw() % 30u);
        for (auto &b : r.val)
          b = static_cast<uint8_t>('a' + draw() % 26u);
        recs.push_back(std::move(r));
      }
      std::sort(recs.begin(), recs.end(), [](const rec &a, const rec &b) {
        const int rc = bytes_lexical_cmp(a.key, b.key);
        return rc ? rc < 0 : bytes_lexical_cmp(a.val, b.val) < 0;
      });
      content.tables[name] = {MDBX_db_flags_t(0), std::move(recs)};
    }
  }

  /* The raw main-table records: their keys carry an embedded NUL byte on
   * every seed but 1, its position rotating leading/middle/trailing across
   * the records and the seeds (the Guard follow-up of issue
   * https://github.com/Mithril-mine/libmdbx-devel/issues/1235), while seed 1
   * keeps the ordinary NUL-free keys (the post-merge review of PR
   * https://github.com/Mithril-mine/libmdbx-devel/pull/1293). The keys used
   * to stay NUL-free because the old `mdbx_dump -a` enumeration dropped
   * NUL-keyed raw records silently from the trailing MAIN section
   * (dump-raw-main-nul-key-silently-dropped); since the enumeration's
   * pre-scan fix the records travel the `-a` legs byte-identically, and the
   * corpus exercises both the NUL-bearing and the ordinary NUL-free classes
   * on the `-a` legs. The textual part keeps the keys unique and clear of
   * the named tables' names, the exotic ones included (a key that opens as
   * a table under the ACCEDE probe would be reclassified into a named
   * section); the values carry NUL and high bytes freely. */
  for (unsigned i = 0; i < raw_count; ++i) {
    rec r;
    snprintf(buf, sizeof(buf), "r%04u", i);
    r.key.assign(buf, buf + strlen(buf));
    if (seed != 1u) /* seed 1 keeps NUL-free keys only */
      switch ((i + seed) % 3u) {
      case 0: /* leading */
        r.key.insert(r.key.begin(), UINT8_C(0x00));
        break;
      case 1: /* middle */
        r.key.insert(r.key.cbegin() + r.key.size() / 2u, UINT8_C(0x00));
        break;
      default: /* trailing */
        r.key.push_back(UINT8_C(0x00));
        break;
      }
    if (i % 3u == 0u)
      r.val.clear();
    else {
      r.val.resize(1u + draw() % 90u);
      for (auto &b : r.val)
        b = static_cast<uint8_t>(draw() & 0xff);
    }
    content.raw.push_back(std::move(r));
  }
  std::sort(content.raw.begin(), content.raw.end(), [](const rec &a, const rec &b) {
    const int rc = bytes_lexical_cmp(a.key, b.key);
    return rc ? rc < 0 : bytes_lexical_cmp(a.val, b.val) < 0;
  });
  return content;
}

/* The pre-populated destination for the load -p purge leg: the same table
 * set and flags as the spec (the load opens the existing tables with the
 * dump's flags), junk records the purge must delete - the per-section
 * mdbx_drop for the named tables and the main-table scan for the raw
 * records. No raw junk when the spec has no raw records: the dump of such a
 * database carries no main-table section, so a purge could not remove it. */
static named_content junk_content(const named_content &spec) {
  char buf[64];
  named_content junk;
  for (const auto &it : spec.tables) {
    std::vector<rec> recs;
    const unsigned value_size = (it.second.first & MDBX_DUPFIXED) ? 16u : 7u;
    for (unsigned j = 0; j < 2u; ++j) {
      rec r;
      snprintf(buf, sizeof(buf), "junk-%02u", j);
      r.key.assign(buf, buf + strlen(buf));
      r.val.assign(value_size, static_cast<uint8_t>('J' + j));
      recs.push_back(std::move(r));
    }
    junk.tables[it.first] = {it.second.first, std::move(recs)};
  }
  for (unsigned j = 0; j < 2u; ++j) {
    if (spec.raw.empty())
      break;
    rec r;
    snprintf(buf, sizeof(buf), "junk-raw-%02u", j);
    r.key.assign(buf, buf + strlen(buf));
    r.val.assign(5u, static_cast<uint8_t>('w' + j));
    junk.raw.push_back(std::move(r));
  }
  return junk;
}

static void create_named_db(const char *path, const named_content &content, intptr_t pagesize = -1) {
  MDBX_env *env = nullptr;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_create(&env));
  /* the overwrite_live_dest_gh0058/59/71/72 idiom: an explicit modest upper bound, since
   * the default ~8 GiB geometry cannot be mapped by the spawned tools in the
   * ASan/Valgrind cells; the dump carries it to mdbx_load as the geometry
   * line, so the reloaded databases inherit it and no -G override is needed.
   * The page size follows the roster: the over-long exotic name exists only
   * at the 16 KiB page (its bound), so the seeds carrying it run there. */
  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_set_geometry(env, -1, -1, 64 << 20, -1, -1, pagesize));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_set_maxdbs(env, content.tables.size() + 2));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_open(env, path, MDBX_NOSUBDIR, 0644));
  MDBX_txn *txn = nullptr;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_begin(env, nullptr, MDBX_TXN_READWRITE, &txn));
  for (const auto &it : content.tables) {
    MDBX_dbi dbi = 0;
    /* the length-explicit open: the exotic names carry NUL/control bytes a
     * C-string would truncate (mdbx_dbi_open2, the dump-v4 grammar's
     * counterpart) */
    MDBX_val name_val = {(void *)it.first.data(), it.first.size()};
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open2(txn, &name_val, it.second.first | MDBX_CREATE, &dbi))
        << "dbi_open failed for table `" << name_view(it.first) << "`";
    for (const rec &r : it.second.second) {
      MDBX_val key = {(void *)r.key.data(), r.key.size()};
      MDBX_val data = {(void *)r.val.data(), r.val.size()};
      ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn, dbi, &key, &data, MDBX_UPSERT))
          << "put failed in table `" << it.first << "` at key " << hex_view(r.key);
    }
  }
  if (!content.raw.empty()) {
    MDBX_dbi dbi = 0;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn, nullptr, MDBX_CREATE, &dbi));
    for (const rec &r : content.raw) {
      MDBX_val key = {(void *)r.key.data(), r.key.size()};
      MDBX_val data = {(void *)r.val.data(), r.val.size()};
      ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn, dbi, &key, &data, MDBX_UPSERT))
          << "put failed in the main table at key " << hex_view(r.key);
    }
  }
  ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_commit(txn));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_close(env));
}

/* Every named table and the raw main-table records of `path` must match the
 * expected content (byte-exact, the scan_table/scan_raw_main walks). */
static void expect_named_content(const char *path, const named_content &expected, const char *label) {
  std::vector<std::string> table_names;
  for (const auto &it : expected.tables)
    table_names.push_back(it.first);
  for (const auto &it : expected.tables) {
    const std::string table_label = std::string(label) + ", table `" + name_view(it.first) + "`";
    expect_same_content(table_label.c_str(), it.second.second, scan_table(path, &it.first));
  }
  const std::string raw_label = std::string(label) + ", raw main-table records";
  expect_same_content(raw_label.c_str(), expected.raw, scan_raw_main(path, table_names));
}

static void named_roundtrip_case(const named_names &names, unsigned seed) {
  wipe_named_scratch(names);
  const named_content expected = generate_named(seed);
  /* the exotic seeds' roster carries the over-long name, which exists only
   * at the 16 KiB page: every env of those seeds runs at that page size */
  const intptr_t named_pagesize = expected.tables.count(long_exotic_name) ? 16384 : -1;
  create_named_db(names.src.c_str(), expected, named_pagesize);
  expect_named_content(names.src.c_str(), expected, "generated named content vs source scan");

  /* dump -a: the named sections plus, when raw records exist, the trailing
   * main-table section */
  run_tool_quietly("mdbx_dump -a", {dump_tool, "-q", "-n", "-a", "-f", names.dump, names.src}, names.err_dump_a);
  /* the format decision pins itself: the file is a VERSION=4 one exactly
   * when the roster carries an unrepresentable name (the
   * dump-v4-name-safe-set grammar), a VERSION=3 one otherwise */
  {
    std::ifstream in(names.dump, std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    /* the element type is spelled out: a generic (auto-parameter) lambda
     * needs C++14, the supported MDBX_CXX_STANDARD=11 cells build this
     * unit too */
    const bool has_exotic = std::any_of(expected.tables.begin(), expected.tables.end(),
                                        [](const named_content::tables_t::value_type &table) {
                                          for (const unsigned char c : table.first)
                                            if (c < 0x20 || c == 0x7f)
                                              return true;
                                          return false;
                                        });
    EXPECT_EQ(has_exotic, text.find("VERSION=3\n") == std::string::npos)
        << "the dump format version must follow the roster's names: " << has_exotic;
    EXPECT_EQ(has_exotic, text.find("VERSION=4\n") != std::string::npos) << "a v4 roster must produce a v4 file";
  }
  run_tool_quietly("mdbx_load", {load_tool, "-q", "-n", "-f", names.dump, names.rlf}, names.err_load_f);
  expect_named_content(names.rlf.c_str(), expected, "reload from the dump -a file");
  expect_redump_byte_equal(names.dump, "re-dump of the file-reloaded database vs the original dump -a", true, names.rlf,
                           names.redump_rlf, names.err_redump_rlf);

  /* the canonical load-purge-multitable-trailing-main pipeline: dump -a |
   * load -p through real stdin/stdout pipes (was: MDBX_INCOMPATIBLE on the
   * trailing main-table section after the earlier sections had committed) */
  run_pipeline({dump_tool, "-q", "-n", "-a", names.src}, {load_tool, "-q", "-n", "-p", names.rlp}, names.err_dump_p,
               names.pipe_stdout, names.err_load_p);
  expect_named_content(names.rlp.c_str(), expected, "reload through stdin/stdout pipes with -p");
  expect_redump_byte_equal(names.dump, "re-dump of the pipe-purged reload vs the original dump -a", true, names.rlp,
                           names.redump_rlp, names.err_redump_rlp);

  /* load -p over a pre-populated destination: the purge must delete the junk
   * (the main-table scan for the raw records, the per-section drop for the
   * named tables), not fail and not leave it behind */
  create_named_db(names.junk.c_str(), junk_content(expected), named_pagesize);
  run_tool_quietly("mdbx_load -p", {load_tool, "-q", "-n", "-p", "-f", names.dump, names.junk}, names.err_load_pj);
  expect_named_content(names.junk.c_str(), expected, "purged reload over a pre-populated destination");
  expect_redump_byte_equal(names.dump, "re-dump of the purged reload vs the original dump -a", true, names.junk,
                           names.redump_junk, names.err_redump_junk);

  /* copies of a multi-table database: forced plain and compacting */
  run_tool_quietly("mdbx_copy", {copy_tool, "-q", "-n", "-f", names.src, names.cpf}, names.err_copy_f);
  run_tool_quietly("mdbx_copy", {copy_tool, "-q", "-n", "-c", names.src, names.cpc}, names.err_copy_c);
  expect_named_content(names.cpf.c_str(), expected, "plain copy");
  expect_named_content(names.cpc.c_str(), expected, "compacting copy");
  expect_redump_byte_equal(names.dump, "re-dump of the plain copy vs the original dump -a", true, names.cpf,
                           names.redump_cpf, names.err_redump_cpf);
  expect_redump_byte_equal(names.dump, "re-dump of the compacting copy vs the original dump -a", true, names.cpc,
                           names.redump_cpc, names.err_redump_cpc);

  /* the single-table -s shape of both tools (alpha exists in every seed);
   * the -s dump carries alpha's name alone - a representable one - so it
   * stays a VERSION=3 file even for the exotic seeds */
  const std::string alpha("alpha");
  run_tool_quietly("mdbx_dump -s", {dump_tool, "-q", "-n", "-s", "alpha", "-f", names.sdump, names.src},
                   names.err_dump_s);
  run_tool_quietly("mdbx_load -s", {load_tool, "-q", "-n", "-s", "alpha", "-f", names.sdump, names.srl},
                   names.err_load_s);
  expect_same_content("the -s reload of `alpha`", expected.tables.at("alpha").second,
                      scan_table(names.srl.c_str(), &alpha));
  run_tool_quietly("mdbx_dump -s (re-dump)", {dump_tool, "-q", "-n", "-s", "alpha", "-f", names.redump_s, names.srl},
                   names.err_redump_s);
  expect_file_bytes_equal(names.sdump.c_str(), names.redump_s.c_str(), "re-dump of the -s reload");

  /* the -s shape over an unrepresentable name (the argv cannot carry a
   * NUL byte, so the leg uses the newline-named table): the single-table
   * dump must emit the marked v4 pair, `mdbx_load -s` must consume it
   * and restore the exact table, and the re-dump must be byte-equal */
  if (expected.tables.count(newline_name)) {
    run_tool_quietly("mdbx_dump -s (v4)", {dump_tool, "-q", "-n", "-s", newline_name, "-f", names.s4dump, names.src},
                     names.err_dump_s4);
    {
      std::ifstream in(names.s4dump, std::ios::binary);
      const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
      EXPECT_NE(std::string::npos, text.find("VERSION=4\n"))
          << "the -s dump of a control-byte name must be a VERSION=4 file: " << name_view(newline_name);
      const std::string pair = "database-len=" + std::to_string(newline_name.size()) +
                               "\ndatabase=" + hex_view({newline_name.begin(), newline_name.end()}) + "\n";
      EXPECT_NE(std::string::npos, text.find(pair))
          << "the marked pair must carry the name " << name_view(newline_name) << ": " << text;
    }
    run_tool_quietly("mdbx_load -s (v4)", {load_tool, "-q", "-n", "-s", newline_name, "-f", names.s4dump, names.s4rl},
                     names.err_load_s4);
    expect_same_content("the -s v4 reload of the newline-named table", expected.tables.at(newline_name).second,
                        scan_table(names.s4rl.c_str(), &newline_name));
    run_tool_quietly("mdbx_dump -s (v4 re-dump)",
                     {dump_tool, "-q", "-n", "-s", newline_name, "-f", names.redump_s4, names.s4rl},
                     names.err_redump_s4);
    expect_file_bytes_equal(names.s4dump.c_str(), names.redump_s4.c_str(), "re-dump of the -s v4 reload");
  }
}

static void run_named_roundtrip_test(const char *prefix) {
  const named_names names(prefix);
  const env_files_guard env_guard({names.src.c_str(), names.rlf.c_str(), names.rlp.c_str(), names.junk.c_str(),
                                   names.cpf.c_str(), names.cpc.c_str(), names.srl.c_str(), names.s4rl.c_str()});
  const scratch_files_guard files_guard(
      {names.dump,           names.sdump,          names.s4dump,         names.pipe_stdout,    names.err_dump_a,
       names.err_dump_p,     names.err_load_f,     names.err_load_p,     names.err_load_pj,    names.err_dump_s,
       names.err_load_s,     names.err_dump_s4,    names.err_load_s4,    names.err_copy_f,     names.err_copy_c,
       names.redump_rlf,     names.redump_rlp,     names.redump_junk,    names.redump_cpf,     names.redump_cpc,
       names.redump_s,       names.redump_s4,      names.err_redump_rlf, names.err_redump_rlp, names.err_redump_junk,
       names.err_redump_cpf, names.err_redump_cpc, names.err_redump_s,   names.err_redump_s4});
  for (unsigned seed = 0; seed < kNamedSeeds; ++seed)
    named_roundtrip_case(names, seed);
}

} // namespace

TEST(roundtrip_fuzz, ints) {
  MDBX_TST_TIMEOUT_SKIP();
  run_roundtrip_test(shape_id::ints, "rtf-ints");
}

TEST(roundtrip_fuzz, strings) {
  MDBX_TST_TIMEOUT_SKIP();
  run_roundtrip_test(shape_id::strings, "rtf-strings");
}

TEST(roundtrip_fuzz, multis) {
  MDBX_TST_TIMEOUT_SKIP();
  run_roundtrip_test(shape_id::multis, "rtf-multis");
}

TEST(roundtrip_fuzz, dupfixed) {
  MDBX_TST_TIMEOUT_SKIP();
  run_roundtrip_test(shape_id::dupfixed, "rtf-dupfixed");
}

TEST(roundtrip_fuzz, overflow) {
  MDBX_TST_TIMEOUT_SKIP();
  run_roundtrip_test(shape_id::overflow, "rtf-overflow");
}

TEST(roundtrip_fuzz, empties) {
  MDBX_TST_TIMEOUT_SKIP();
  run_roundtrip_test(shape_id::empties, "rtf-empties");
}

TEST(roundtrip_fuzz, binary) {
  MDBX_TST_TIMEOUT_SKIP();
  run_roundtrip_test(shape_id::binary, "rtf-binary");
}

TEST(roundtrip_fuzz, named_tables) {
  MDBX_TST_TIMEOUT_SKIP();
  run_named_roundtrip_test("rtf-named");
}
