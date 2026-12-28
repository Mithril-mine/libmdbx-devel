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

/* Dump in BDB-compatible format */
static int dump_tbl(MDBX_txn *txn, MDBX_dbi dbi, char *name, const char *const *skip_names, const unsigned skip_count) {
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

  printf("VERSION=3\n");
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
    if (tool_name_has_control(name)) {
      if (!quiet)
        fprintf(stderr, "%s: refuse to dump a table whose name contains control characters\n", prog);
      return MDBX_EINVAL;
    }
    printf("database=%s\n", name);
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
        if (key.iov_len == strlen(skip_names[i]) && memcmp_checklen(key.iov_base, skip_names[i], key.iov_len) == 0) {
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
  char *subname = nullptr, *buf4free = nullptr;
  const char *outname = nullptr;
  unsigned envflags = 0;
  bool alldbs = false, list = false;
  bool refused_nul_name = false;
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

    bool have_raw = false;
    int count = 0;
    MDBX_val key;
    /* The named tables' records are dumped as their own sections below, so
     * the trailing main-table section must skip them. */
    char **table_names = nullptr;
    unsigned n_table_names = 0;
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
        break;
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
        if (!rescue)
          break;
      } else if (memchr(key.iov_base, '\0', key.iov_len)) {
        /* The probe opened a table whose name carries an embedded NUL: the
         * text format cannot represent it (the `database=` header is a text
         * line, dump_tbl() takes a NUL-terminated C-string and would
         * truncate the name), so refuse with an error instead of silently
         * losing the table - the owner's decision (QUESTIONS.md); the
         * engine itself accepts NUL-named tables via mdbx_dbi_open2(). The
         * refusal fires during this scan, before any section is emitted. */
        if (!quiet)
          fprintf(stderr, "%s: refuse to dump a table whose name contains an embedded NUL\n", prog);
        /* Release the probed slot: every scan exit releases it (the success
         * path above). The close's own failure, if any, is reported and
         * cannot shadow the refusal - the refusal stays the exit cause. */
        int close_err = mdbx_dbi_close(env, sub_dbi);
        if (unlikely(close_err != MDBX_SUCCESS))
          error("mdbx_dbi_close", close_err);
        err = MDBX_EINVAL;
        refused_nul_name = true;
        break;
      } else {
        count++;
        subname = osal_realloc(buf4free, key.iov_len + 1);
        if (!subname) {
          err = MDBX_ENOMEM;
          break;
        }

        buf4free = subname;
        memcpy_checklen(subname, key.iov_base, key.iov_len);
        subname[key.iov_len] = '\0';

        char **resized = osal_realloc(table_names, (n_table_names + 1) * sizeof(char *));
        if (!resized) {
          err = MDBX_ENOMEM;
          break;
        }
        table_names = resized;
        char *const dup = osal_strdup(subname);
        if (!dup) {
          err = MDBX_ENOMEM;
          break;
        }
        table_names[n_table_names++] = dup;
        /* Release the slot: the sections are dumped after the whole scan
         * (the mdbx_load purge walk's pattern), so a long MAIN cannot
         * exhaust maxdbs by the scan's own probes. */
        err = mdbx_dbi_close(env, sub_dbi);
        if (unlikely(err != MDBX_SUCCESS)) {
          error("mdbx_dbi_close", err);
          break;
        }
      }
    }
    mdbx_cursor_close(cursor);
    cursor = nullptr;
    mdbx_setup_debug((MDBX_log_level_t)(saved_log_state >> 16), MDBX_DBG_DONTCHANGE, MDBX_LOGGER_DONTCHANGE);

    /* The named tables' own sections, in the scan order - emitted after the
     * whole scan, so the NUL-named-table refusal above fires before any
     * section reaches the output and a `-f` file never holds a partial dump
     * that silently lost the refused table. */
    for (i = 0; i < (int)n_table_names && (err == MDBX_SUCCESS || err == MDBX_NOTFOUND); ++i) {
      if (list) {
        tool_print_sanitized(table_names[i], strlen(table_names[i]));
        putchar('\n');
        continue;
      }
      MDBX_dbi sub_dbi;
      int rc = mdbx_dbi_open_ex(txn, table_names[i], MDBX_DB_ACCEDE, &sub_dbi, rescue ? equal_or_greater : nullptr,
                                rescue ? equal_or_greater : nullptr);
      if (unlikely(rc != MDBX_SUCCESS)) {
        error("mdbx_dbi_open_ex", rc);
        if (!rescue) {
          err = rc;
          break;
        }
        /* the scan bound this name to an openable table, so in the rescue
         * mode just skip it and carry on with the next one */
        continue;
      }
      rc = dump_tbl(txn, sub_dbi, table_names[i], nullptr, 0);
      if (unlikely(rc != MDBX_SUCCESS)) {
        if (!rescue) {
          err = rc;
          break;
        }
        if (!quiet)
          fprintf(stderr, "%s: %s: ignore %s for `%s` and continue\n", prog, envname, mdbx_strerror(rc),
                  table_names[i]);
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

    /* The plain main-table records are dumped as a trailing section with an
     * explicitly empty `database=` value, which names the main table (see the
     * `database=` handling in mdbx_load); the named-table records are skipped
     * here as they belong to the tables' own sections above. */
    if (!list && have_raw && (err == MDBX_SUCCESS || err == MDBX_NOTFOUND)) {
      /* name = nullptr: the section carries no `database=` line, so mdbx_load
       * (which resets the name at every section header) restores the records
       * into the main table. */
      err = dump_tbl(txn, MAIN_DBI, nullptr, (const char *const *)table_names, n_table_names);
      if (unlikely(err != MDBX_SUCCESS))
        error("dump_tbl", err);
    } else if (!have_raw && !count && err == MDBX_NOTFOUND) {
      if (!quiet)
        fprintf(stderr, "%s: %s does not contain multiple databases\n", prog, envname);
      err = MDBX_NOTFOUND;
    }
    for (i = 0; i < (int)n_table_names; ++i)
      osal_free(table_names[i]);
    osal_free(table_names);
  } else {
    err = dump_tbl(txn, dbi, subname, nullptr, 0);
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

  switch (err) {
  case MDBX_NOTFOUND:
    err = MDBX_SUCCESS;
    __fallthrough;
  case MDBX_SUCCESS:
    break;
  case MDBX_EINTR:
    if (!quiet)
      fprintf(stderr, "Interrupted by signal/user\n");
    break;
  default:
    /* The NUL-named-table refusal names its cause at the refusing site
     * (the dump_tbl() control-character refusal's print-and-exit shape),
     * so the generic mdbx_cursor_get() label would misname it. */
    if (unlikely(err != MDBX_SUCCESS) && !refused_nul_name)
      error("mdbx_cursor_get", err);
  }

  mdbx_dbi_close(env, dbi);
txn_abort:
  mdbx_txn_abort(txn);
env_close:
  mdbx_env_close(env);
  free(buf4free);

  return err ? EXIT_FAILURE : EXIT_SUCCESS;
}
