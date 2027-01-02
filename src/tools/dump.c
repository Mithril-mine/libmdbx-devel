/// \copyright SPDX-License-Identifier: Apache-2.0
/// \note Please refer to the COPYRIGHT file for explanation of license change, credits and acknowledgments.
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2015-2026
///
/// mdbx_dump.c - memory-mapped database dump tool
///

#define xMDBX_TOOLS /* Avoid using internal ASSERT(), etc */
#include "essentials.h"

#include "tools/common.h"
#include <ctype.h>

#if IS_WINDOWS

/* Bit of madness for Windows console */

#include "wingetopt.h"

#endif /* WINDOWS */

#define PRINT 1
#define GLOBAL 2
#define CONCISE 4
static int mode = GLOBAL;

typedef struct flagbit {
  int bit;
  char *name;
} flagbit;

static const flagbit dbflags[] = {{MDBX_REVERSEKEY, "reversekey"},
                                  {MDBX_DUPSORT, "dupsort"},
                                  {MDBX_INTEGERKEY, "integerkey"},
                                  {MDBX_DUPFIXED, "dupfix"},
                                  {MDBX_INTEGERDUP, "integerdup"},
                                  {MDBX_REVERSEDUP, "reversedup"},
                                  {0, nullptr}};

static void dumpval(const MDBX_val *v) {
  const char alpha_offset = 'a' - '9' - 1;
  putchar(' ');
  for (const unsigned char *c = v->iov_base, *end = c + v->iov_len; c < end; ++c) {
    if (mode & PRINT) {
      if (isprint(*c) && *c != '\\' && !(*c == ' ' && c == v->iov_base)) {
        putchar(*c);
        continue;
      } else
        putchar('\\');
    }
    const int8_t hi = *c >> 4;
    const int8_t lo = *c & 15;
    putchar('0' + hi + (((9 - hi) >> 7) & alpha_offset));
    putchar('0' + lo + (((9 - lo) >> 7) & alpha_offset));
  }
  putchar('\n');
}

static bool quiet = false, rescue = false;
static const char *prog;
static void error(const char *func, int rc) {
  if (!quiet)
    fprintf(stderr, "%s: %s() error %d %s\n", prog, func, rc, mdbx_strerror(rc));
}

/* A table name carried length-explicitly: the VERSION=4 dump format names
 * tables a text line cannot (NUL and control bytes included), so the
 * C-string routines (strlen, printf "%s") are unusable on it. */
typedef struct tbl_name {
  char *bytes; /* a NUL byte is appended for diagnostics only */
  size_t len;  /* the name's byte length */
} tbl_name_t;

/* Emit `prefix=` + the bytes as lowercase hex + a newline: the marked name
 * pair's value line (see the grammar comment at the name-safe-set below). */
static void print_hex_line(const char *prefix, const void *data, size_t bytes) {
  fputs(prefix, stdout);
  for (const unsigned char *c = data, *end = c + bytes; c < end; ++c)
    printf("%02x", *c);
  putchar('\n');
}

/* Dump in BDB-compatible format */
static int dump_tbl(MDBX_txn *txn, MDBX_dbi dbi, const tbl_name_t *name, const bool v4, const tbl_name_t *skip_names,
                    const unsigned skip_count) {
  unsigned flags;
  int rc = mdbx_dbi_flags(txn, dbi, &flags);
  if (unlikely(rc != MDBX_SUCCESS)) {
    error("mdbx_dbi_flags", rc);
    return rc;
  }

  MDBX_stat ms;
  rc = mdbx_dbi_stat(txn, dbi, &ms, sizeof(ms));
  if (unlikely(rc != MDBX_SUCCESS)) {
    error("mdbx_dbi_stat", rc);
    return rc;
  }

  MDBX_envinfo info;
  rc = mdbx_env_info_ex(mdbx_txn_env(txn), txn, &info, sizeof(info));
  if (unlikely(rc != MDBX_SUCCESS)) {
    error("mdbx_env_info_ex", rc);
    return rc;
  }

  printf("VERSION=%u\n", v4 ? 4 : 3);
  if (mode & GLOBAL) {
    mode -= GLOBAL;
    if (info.mi_geo.upper != info.mi_geo.lower)
      printf("geometry=l%" PRIu64 ",u%" PRIu64 ",s%" PRIu64 ",g%" PRIu64 "\n", info.mi_geo.lower, info.mi_geo.upper,
             info.mi_geo.shrink, info.mi_geo.grow);
    printf("mapsize=%" PRIu64 "\n", info.mi_geo.upper);
    /* printf("maxreaders=%u\n", info.mi_maxreaders); */

    MDBX_canary canary;
    rc = mdbx_canary_get(txn, &canary);
    if (unlikely(rc != MDBX_SUCCESS)) {
      error("mdbx_canary_get", rc);
      return rc;
    }
    if (canary.v)
      printf("canary=v%" PRIu64 ",x%" PRIu64 ",y%" PRIu64 ",z%" PRIu64 "\n", canary.v, canary.x, canary.y, canary.z);
  }
  printf("format=%s\n", mode & PRINT ? "print" : "bytevalue");
  if (name) {
    if (v4) {
      /* The VERSION=4 marked pair: the name's byte length and the name's
       * bytes as lowercase hex (the grammar at the name-safe-set below). */
      printf("database-len=%zu\n", name->len);
      print_hex_line("database=", name->bytes, name->len);
    } else {
      /* a representable name rides the line verbatim, as in every VERSION=3
       * dump - the byte-identical output the clean dumps depend on */
      printf("database=%s\n", name->bytes);
    }
  }
  printf("type=btree\n");
  printf("db_pagesize=%u\n", ms.ms_psize);
  /* if (ms.ms_mod_txnid)
    printf("txnid=%" PRIaTXN "\n", ms.ms_mod_txnid);
  else if (!name)
    printf("txnid=%" PRIaTXN "\n", mdbx_txn_id(txn)); */

  printf("duplicates=%d\n", (flags & (MDBX_DUPSORT | MDBX_DUPFIXED | MDBX_INTEGERDUP | MDBX_REVERSEDUP)) ? 1 : 0);
  for (int i = 0; dbflags[i].bit; i++)
    if (flags & dbflags[i].bit)
      printf("%s=1\n", dbflags[i].name);

  uint64_t sequence;
  rc = mdbx_dbi_sequence(txn, dbi, &sequence, 0);
  if (unlikely(rc != MDBX_SUCCESS)) {
    error("mdbx_dbi_sequence", rc);
    return rc;
  }
  if (sequence)
    printf("sequence=%" PRIu64 "\n", sequence);

  printf("HEADER=END\n"); /*-------------------------------------------------*/

  MDBX_cursor *cursor;
  MDBX_val key, data;
  rc = mdbx_cursor_open(txn, dbi, &cursor);
  if (unlikely(rc != MDBX_SUCCESS)) {
    error("mdbx_cursor_open", rc);
    return rc;
  }
  if (rescue) {
    rc = mdbx_cursor_ignord(cursor);
    if (unlikely(rc != MDBX_SUCCESS))
      error("mdbx_cursor_ignord", rc);
  }

  while ((rc = mdbx_cursor_get(cursor, &key, &data, MDBX_NEXT)) == MDBX_SUCCESS) {
    if (user_break) {
      rc = MDBX_EINTR;
      break;
    }
    if (skip_names) {
      /* the records of named tables are dumped as their own sections */
      bool skipped = false;
      for (unsigned i = 0; i < skip_count; ++i) {
        if (key.iov_len == skip_names[i].len && memcmp_checklen(key.iov_base, skip_names[i].bytes, key.iov_len) == 0) {
          skipped = true;
          break;
        }
      }
      if (skipped)
        continue;
    }
    dumpval(&key);
    dumpval(&data);
    if ((flags & MDBX_DUPSORT) && (mode & CONCISE)) {
      while ((rc = mdbx_cursor_get(cursor, &key, &data, MDBX_NEXT_DUP)) == MDBX_SUCCESS) {
        if (user_break) {
          rc = MDBX_EINTR;
          break;
        }
        putchar(' ');
        dumpval(&data);
      }
      if (rc != MDBX_NOTFOUND)
        break;
    }
  }
  /* Without the trailer `mdbx_load` reports a truncated dump; rescue mode closes a damaged table to go on. */
  if (rc == MDBX_NOTFOUND || (rescue && rc != MDBX_EINTR))
    printf("DATA=END\n");
  if (rc == MDBX_NOTFOUND)
    rc = MDBX_SUCCESS;
  if (unlikely(rc != MDBX_SUCCESS))
    error("mdbx_cursor_get", rc);

  mdbx_cursor_close(cursor);
  return rc;
}

static void usage_msg(FILE *out) {
  fprintf(out,
          "usage: %s "
          "[-V] [-q] [-c] [-f file] [-l] [-p] [-r] [-a|-s table] [-u|U] [-h|--help] "
          "dbpath\n"
          "  -V\t\tprint version and exit\n"
          "  -q\t\tbe quiet\n"
          "  -c\t\tconcise mode without repeating keys,\n"
          "  \t\tbut incompatible with Berkeley DB and LMDB\n"
          "  -f\t\twrite to file instead of stdout\n"
          "  -l\t\tlist tables and exit\n"
          "  -p\t\tuse printable characters\n"
          "  -r\t\trescue mode (ignore errors to dump corrupted DB)\n"
          "  -a\t\tdump main DB and all tables\n"
          "  -s name\tdump only the specified named table\n"
          "  -u\t\twarmup database before dumping\n"
          "  -U\t\twarmup and try lock database pages in memory before dumping\n"
          "  \t\tby default dump only the main DB\n"
          "  -h|--help\tprint this usage message and exit\n",
          prog);
}

static void usage(void) {
  usage_msg(stderr);
  exit(EXIT_FAILURE);
}

static void help(void) {
  usage_msg(stdout);
  exit(EXIT_SUCCESS);
}

static int equal_or_greater(const MDBX_val *a, const MDBX_val *b) {
  return (a->iov_len == b->iov_len && memcmp_checklen(a->iov_base, b->iov_base, a->iov_len) == 0) ? 0 : 1;
}

int main(int argc, char *argv[]) {
  int i, err;
  MDBX_env *env;
  MDBX_txn *txn;
  MDBX_dbi dbi;
  prog = argv[0];
  char *envname;
  char *subname = nullptr;
  const char *outname = nullptr;
  unsigned envflags = 0;
  bool alldbs = false, list = false;
  /* The first probe refusal the `-a` scan cannot classify (neither a raw
   * record's answer nor a named table's success): reported at its site in
   * the scan, and never turned into a success afterwards - rescue mode
   * keeps dumping what it can, but it does not get to hide the refusal
   * (the https://github.com/Mithril-mine/libmdbx-devel/issues/1268 bypass:
   * the walk's own MDBX_NOTFOUND end is a success, while a refusal may
   * share the very same code). MDBX_SUCCESS is the sentinel of "no
   * refusal happened" - no error code ever equals it. The single-section
   * dump carries no probe, so it stays inert there. */
  int probe_refusal = MDBX_SUCCESS;
  bool warmup = false;
  MDBX_warmup_flags_t warmup_flags = MDBX_warmup_default;

  if (argc < 2)
    usage();

  if (tool_help_requested(argc, argv, "uUaf:lnps:Vrcqh"))
    help();

  while ((i = getopt(argc, argv,
                     "uU"
                     "a"
                     "f:"
                     "l"
                     "n"
                     "p"
                     "s:"
                     "V"
                     "r"
                     "c"
                     "q"
                     "h")) != EOF) {
    switch (i) {
    case 'h':
      help();
      break;
    case 'V':
      tool_version_print("dump");
      return EXIT_SUCCESS;
    case 'l':
      list = true;
      __fallthrough;
    case 'a':
      if (subname)
        usage();
      alldbs = true;
      break;
    case 'f':
      outname = optarg;
      break;
    case 'n':
      break;
    case 'c':
      mode |= CONCISE;
      break;
    case 'p':
      mode |= PRINT;
      break;
    case 's':
      if (alldbs)
        usage();
      subname = optarg;
      break;
    case 'q':
      quiet = true;
      break;
    case 'r':
      rescue = true;
      break;
    case 'u':
      warmup = true;
      break;
    case 'U':
      warmup = true;
      warmup_flags = MDBX_warmup_force | MDBX_warmup_touchlimit | MDBX_warmup_lock;
      break;
    default:
      usage();
    }
  }

  if (optind != argc - 1)
    usage();

  if (outname) {
    /* The output file is opened only after the command line has been fully
     * validated, so a mistyped/erroneous invocation cannot truncate it. */
    if (freopen(outname, "w", stdout) == nullptr) {
      fprintf(stderr, "%s: %s: reopen: %s\n", prog, outname, mdbx_strerror(errno));
      return EXIT_FAILURE;
    }
  }

  tool_break_setup();

  envname = argv[optind];
  if (!quiet) {
    fprintf(stderr, "mdbx_dump %s (%s, T-%s)\nRunning for %s...\n", mdbx_version.git.describe,
            mdbx_version.git.datetime, mdbx_version.git.tree, envname);
    fflush(nullptr);
    mdbx_setup_debug(MDBX_LOG_NOTICE, MDBX_DBG_DONTCHANGE, tool_logger_default);
  }

  err = mdbx_env_create(&env);
  if (unlikely(err != MDBX_SUCCESS)) {
    error("mdbx_env_create", err);
    return EXIT_FAILURE;
  }

  if (alldbs || subname) {
    err = mdbx_env_set_maxdbs(env, 2);
    if (unlikely(err != MDBX_SUCCESS)) {
      error("mdbx_env_set_maxdbs", err);
      goto env_close;
    }
  }

  err = mdbx_env_open(env, envname, envflags | (rescue ? MDBX_RDONLY | MDBX_EXCLUSIVE | MDBX_VALIDATION : MDBX_RDONLY),
                      0);
  if (unlikely(err != MDBX_SUCCESS)) {
    error("mdbx_env_open", err);
    goto env_close;
  }

  if (warmup) {
    err = mdbx_env_warmup(env, nullptr, warmup_flags, 3600 * 65536);
    if (MDBX_IS_ERROR(err)) {
      error("mdbx_env_warmup", err);
      goto env_close;
    }
  }

  err = mdbx_txn_begin(env, nullptr, MDBX_TXN_RDONLY, &txn);
  if (unlikely(err != MDBX_SUCCESS)) {
    error("mdbx_txn_begin", err);
    goto env_close;
  }

  err = mdbx_dbi_open(txn, subname, MDBX_DB_ACCEDE, &dbi);
  if (unlikely(err != MDBX_SUCCESS)) {
    error("mdbx_dbi_open", err);
    goto txn_abort;
  }

  if (alldbs) {
    ASSERT(dbi == MAIN_DBI);

    /* The persisted flags of the main table decide the scan's shape, and
     * they are the same on every MDBX_ENABLE_DBI_LOCKFREE build: a
     * DUPSORT main table cannot carry named tables (the mixing refusal of
     * dbi_open_locked()), so with one every record is raw key-value data
     * and the scan below probes nothing - there is no classification to
     * make, and the dump cannot differ between the builds (the owner's
     * decision on the lookalike divergence of
     * https://github.com/Mithril-mine/libmdbx-devel/issues/1268: a
     * page-crafted N_TREE record would be opened as a named section by
     * the fastpath and classified raw by the slowpath). Without
     * DUPSORT the scan probes every MAIN key as a table name - the
     * engine's own answer classifies the record (the silent-loss defect
     * of the same issue lives there). */
    unsigned main_flags = 0;
    err = mdbx_dbi_flags(txn, MAIN_DBI, &main_flags);
    if (unlikely(err != MDBX_SUCCESS)) {
      error("mdbx_dbi_flags", err);
      goto txn_abort;
    }
    const bool main_dupsort = (main_flags & MDBX_DUPSORT) != 0;

    bool have_raw = false;
    int count = 0;
    MDBX_val key;
    /* The named tables' records are dumped as their own sections below, so
     * the trailing main-table section must skip them. */
    tbl_name_t *table_names = nullptr;
    unsigned n_table_names = 0;
    /* At least one name outside the safe set makes the whole file a
     * VERSION=4 one: the sections are emitted after this scan, so the
     * file's VERSION is uniform from its first line. */
    bool v4_names = false;

    if (main_dupsort) {
      /* No named table can exist beside a DUPSORT main table, so there is
       * nothing to classify and nothing to probe: every record is raw
       * key-value data and the trailing main-table section below takes
       * them all - an empty main table included, whose dupsort=1 header
       * would otherwise be lost in the dump→load round-trip. The probe
       * walk itself would only re-read what dump_tbl() reads again (the
       * speed point of the external review of the PR). */
      have_raw = true;
      err = MDBX_NOTFOUND;
    } else {
      MDBX_cursor *cursor;
      err = mdbx_cursor_open(txn, MAIN_DBI, &cursor);
      if (unlikely(err != MDBX_SUCCESS)) {
        error("mdbx_cursor_open", err);
        goto txn_abort;
      }
      if (rescue) {
        err = mdbx_cursor_ignord(cursor);
        if (unlikely(err != MDBX_SUCCESS))
          error("mdbx_cursor_ignord", err);
      }

      /* The probes bind a dbi slot per probed key and log a NOTICE for every
       * raw record that merely looks like a table name; raise the threshold
       * for the scan so it stays silent, restore after (the mdbx_load purge
       * walk's guard). Unlike that walk's `if (!quiet)`, the raise here is
       * unconditional: under `-q` no logger setup runs at all and the
       * engine's default level is MDBX_LOG_NOTICE, so a guarded raise would
       * leave the scan flooding stderr with a NOTICE per raw record. */
      /* The raise returns the previous settings with the level in the bits
       * 16-31 (mdbx_setup_debug(), per mdbx.h), and the restore brings back
       * exactly that level: a hard-coded one would assume the caller's own
       * setup instead of preserving it. Both calls are straight-line
       * neighbours of the scan loop, so every leg out of the scan - and the
       * rescue-mode `goto env_close` legs of the section loop below, which
       * run strictly after the restore - passes through both. */
      const int saved_log_state = mdbx_setup_debug(MDBX_LOG_WARN, MDBX_DBG_DONTCHANGE, MDBX_LOGGER_DONTCHANGE);
      while (MDBX_SUCCESS == (err = mdbx_cursor_get(cursor, &key, nullptr, MDBX_NEXT_NODUP))) {
        if (user_break) {
          err = MDBX_EINTR;
          goto scan_reported;
        }

        /* Every MAIN key is probed as a table name (the mdbx_dbi_open_ex2()
         * ACCEDE probe, the mdbx_load purge walk's precedent): the engine's
         * own answer classifies the record, no key-shape guess. An ordinary
         * record answers MDBX_INCOMPATIBLE; an over-long key answers
         * MDBX_EINVAL, for dbi_open() rejects a name longer than the engine's
         * per-page bound (leaf_nodemax - NODESIZE - sizeof(tree_t)) before it
         * looks at the record at all - a key the engine refuses to name a
         * table with cannot be one, and the record is a raw main-table one
         * riding the trailing main-table section below. A memchr() skip
         * before the probe silently lost MAINs holding NUL-keyed records; a
         * NUL-free over-long key failed the dump with a spurious EINVAL
         * (https://github.com/Mithril-mine/libmdbx-devel/issues/1235). */
        MDBX_dbi sub_dbi;
        err = mdbx_dbi_open_ex2(txn, &key, MDBX_DB_ACCEDE, &sub_dbi, rescue ? equal_or_greater : nullptr,
                                rescue ? equal_or_greater : nullptr);
        if (unlikely(err != MDBX_SUCCESS)) {
          if (err == MDBX_INCOMPATIBLE || err == MDBX_EINVAL) {
            have_raw = true;
            continue;
          }
          error("mdbx_dbi_open_ex2", err);
          if (probe_refusal == MDBX_SUCCESS)
            probe_refusal = err;
          if (!rescue)
            goto scan_reported;
        } else {
          count++;
          tbl_name_t *resized = osal_realloc(table_names, (n_table_names + 1) * sizeof(tbl_name_t));
          if (resized)
            table_names = resized;
          char *copy = resized ? osal_malloc(key.iov_len + 1) : nullptr;
          if (!copy) {
            error(resized ? "osal_malloc" : "osal_realloc", MDBX_ENOMEM);
            err = MDBX_ENOMEM;
            goto scan_reported;
          }
          tbl_name_t *const tn = &table_names[n_table_names++];
          memcpy_checklen(copy, key.iov_base, key.iov_len);
          copy[key.iov_len] = '\0';
          tn->bytes = copy;
          tn->len = key.iov_len;
          /* The dump/load text format's table names (the grammar, mirrored by
           * the `database=` handling in mdbx_load's readhdr()):
           *  - a dump whose every table name is "representable" is written
           *    exactly as the VERSION=3 format always was: a plain
           *    `database=NAME` line per section, byte-identical output for
           *    the clean databases (the golden corpus and the diff-based
           *    tooling depend on it);
           *  - a name is representable when it survives mdbx_load's line
           *    machinery and its `database=` handler verbatim, i.e. every
           *    byte outside [0x00..0x1F] and 0x7F: load's line_fetched_length()
           *    refuses an embedded NUL and the LINE_SENTINEL (0x01) mimic,
           *    valstr() terminates the value at a newline, the Windows
           *    text-mode reads alter CR (eaten before the line's LF) and
           *    stop at Ctrl-Z, and load's handler itself refuses the rest of
           *    the control range (tool_data_has_control over the value). So
           *    the safe set is
           *    bytes 0x20..0x7E and 0x80..0xFF, and `tool_data_has_control()`
           *    is its exact complement check;
           *  - a dump with at least one unrepresentable name is written as
           *    VERSION=4, and every section carrying a name emits the marked
           *    pair `database-len=<N>` + `database=<lowercase hex of N
           *    bytes>`; an older mdbx_load refuses such a file loudly at its
           *    VERSION check. The trailing main-table section carries no
           *    name and no pair (its records are raw, not a name).
           * The supersession: dump no longer refuses NUL-named (#1276) or
           * control-char-named (gh0072) tables - it represents them. */
          /* @anchor: dump-v4-name-safe-set */
          if (tool_data_has_control(tn->bytes, tn->len))
            v4_names = true;

          /* Release the slot: the sections are dumped after the whole scan
           * (the mdbx_load purge walk's pattern), so a long MAIN cannot
           * exhaust maxdbs by the scan's own probes. */
          err = mdbx_dbi_close(env, sub_dbi);
          if (unlikely(err != MDBX_SUCCESS)) {
            error("mdbx_dbi_close", err);
            goto scan_reported;
          }
        }
      }
      /* The walk's own failure is the only one that reaches the switch
       * without a report anywhere else - named here before the switch,
       * while every other leg named itself at its site, and the break legs
       * above jump past this report to theirs. MDBX_NOTFOUND stays out of
       * the report: it is the enumeration's normal end, the outcome the
       * legs below (and the switch) treat as a success - reporting it here
       * printed a spurious error line for every healthy -a/-l dump of a
       * non-DUPSORT main table. */
      if (unlikely(err != MDBX_SUCCESS) && err != MDBX_EINTR && err != MDBX_NOTFOUND)
        error("mdbx_cursor_get", err);
    scan_reported:
      mdbx_cursor_close(cursor);
      mdbx_setup_debug((MDBX_log_level_t)(saved_log_state >> 16), MDBX_DBG_DONTCHANGE, MDBX_LOGGER_DONTCHANGE);
    }

    /* The named tables' own sections, in the scan order - emitted after the
     * whole scan, so the v4 decision above is known before the first
     * `VERSION=` line and the file's format is uniform. */
    for (i = 0; i < (int)n_table_names && (err == MDBX_SUCCESS || err == MDBX_NOTFOUND); ++i) {
      const tbl_name_t *const tn = &table_names[i];
      if (list) {
        tool_print_sanitized(stdout, tn->bytes, tn->len);
        putchar('\n');
        continue;
      }
      MDBX_val name = {.iov_base = tn->bytes, .iov_len = tn->len};
      MDBX_dbi sub_dbi;
      int rc = mdbx_dbi_open_ex2(txn, &name, MDBX_DB_ACCEDE, &sub_dbi, rescue ? equal_or_greater : nullptr,
                                 rescue ? equal_or_greater : nullptr);
      if (unlikely(rc != MDBX_SUCCESS)) {
        error("mdbx_dbi_open_ex2", rc);
        if (!rescue) {
          err = rc;
          break;
        }
        /* the scan bound this name to an openable table, so in the rescue
         * mode just skip it and carry on with the next one */
        continue;
      }
      rc = dump_tbl(txn, sub_dbi, tn, v4_names, nullptr, 0);
      if (unlikely(rc != MDBX_SUCCESS)) {
        if (!rescue) {
          /* the failure was reported inside dump_tbl() itself */
          err = rc;
          break;
        }
        if (!quiet) {
          fprintf(stderr, "%s: %s: ignore %s for `", prog, envname, mdbx_strerror(rc));
          tool_print_sanitized(stderr, tn->bytes, tn->len);
          fprintf(stderr, "` and continue\n");
        }
        /* Here is a hack for rescue mode, don't do that:
         *  - we should restart transaction in case error due
         *    database corruption;
         *  - but we won't close cursor, reopen and re-positioning it
         *    for new a transaction;
         *  - this is possible since DB is opened in read-only exclusive
         *    mode and transaction is the same, i.e. has the same address
         *    and so on. */
        err = mdbx_txn_reset(txn);
        if (unlikely(err != MDBX_SUCCESS)) {
          error("mdbx_txn_reset", err);
          goto env_close;
        }
        err = mdbx_txn_renew(txn);
        if (unlikely(err != MDBX_SUCCESS)) {
          error("mdbx_txn_renew", err);
          goto env_close;
        }
      }
      rc = mdbx_dbi_close(env, sub_dbi);
      if (unlikely(rc != MDBX_SUCCESS)) {
        error("mdbx_dbi_close", rc);
        err = rc;
        break;
      }
    }

    /* The plain main-table records are dumped as a trailing section with no
     * `database=` line at all (see the `database=` handling in mdbx_load);
     * the named-table records are skipped here as they belong to the tables'
     * own sections above. */
    if (!list && have_raw && (err == MDBX_SUCCESS || err == MDBX_NOTFOUND)) {
      /* name = nullptr: the section carries no `database=` line (no marked
       * pair either - it names no table), so mdbx_load (which resets the
       * name at every section header) restores the records into the main
       * table. */
      err = dump_tbl(txn, MAIN_DBI, nullptr, v4_names, table_names, n_table_names);
    } else if (!have_raw && !count && err == MDBX_NOTFOUND) {
      /* the claim is made only for a fully classified walk - with a
       * bypassed refusal whether the database carries named tables is
       * unknown, and the refusal surfaces in the exit code below */
      if (!quiet && probe_refusal == MDBX_SUCCESS)
        fprintf(stderr, "%s: %s does not contain multiple databases\n", prog, envname);
      err = MDBX_NOTFOUND;
    }
    /* A bypassed refusal is carried past everything the walk could dump:
     * rescue mode keeps the dump of what it classified, but the exit code
     * must not turn the refusal into a success (the refusal was reported
     * at its probe site in the scan). The rescue-mode exit contract: a
     * failed section dump is damage salvaged in place - the table is
     * closed with its DATA=END and the walk goes on, the exit stays a
     * success; a probe refusal is not damage to salvage - the record it
     * guards never entered the dump, so only the exit code can carry that
     * gap. */
    if (probe_refusal != MDBX_SUCCESS && (err == MDBX_SUCCESS || err == MDBX_NOTFOUND))
      err = probe_refusal;
    for (i = 0; i < (int)n_table_names; ++i)
      osal_free(table_names[i].bytes);
    osal_free(table_names);
  } else {
    /* The `-s`/default single-section dump: the argv name is NUL-free by
     * construction, but may carry control bytes - those make the file a
     * VERSION=4 one (the marked pair, the grammar at the name-safe-set). */
    tbl_name_t name = {.bytes = subname, .len = subname ? strlen(subname) : 0};
    err = dump_tbl(txn, dbi, subname ? &name : nullptr, name.bytes && tool_data_has_control(name.bytes, name.len),
                   nullptr, 0);
  }

  fflush(stdout);
  if (ferror(stdout)) {
    /* The dump stream swallowed a write error earlier, so the output is
     * incomplete; report it instead of pretending a successful dump. The
     * normal enumeration ends with MDBX_NOTFOUND - the output error wins
     * there too, or the switch below would turn it into a success. */
    if (!quiet)
      fprintf(stderr, "%s: failed to write dump output\n", prog);
    if (err == MDBX_SUCCESS || err == MDBX_NOTFOUND)
      err = MDBX_EIO;
  }

  /* Everything that reaches this switch has been reported at its site:
   * the walk's own failure at the scan's end, dump_tbl()'s internals, the
   * probe/dbi legs' own error() calls, the output-error fprintf above.
   * The switch only decides the exit code's shape - a new leg that sets
   * `err` must report before it does. */
  switch (err) {
  case MDBX_NOTFOUND:
  case MDBX_SUCCESS:
    /* The walk's natural end and the "does not contain multiple
     * databases" shape are successes; a bypassed probe refusal keeps its
     * code and exits the failure - it was reported at its site in the
     * scan. */
    if (probe_refusal == MDBX_SUCCESS)
      err = MDBX_SUCCESS;
    break;
  case MDBX_EINTR:
    if (!quiet)
      fprintf(stderr, "Interrupted by signal/user\n");
    break;
  }

  mdbx_dbi_close(env, dbi);
txn_abort:
  mdbx_txn_abort(txn);
env_close:
  mdbx_env_close(env);

  return err ? EXIT_FAILURE : EXIT_SUCCESS;
}
