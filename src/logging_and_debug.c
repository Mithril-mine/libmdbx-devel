/// \copyright SPDX-License-Identifier: Apache-2.0
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2015-2026

#include "internals.h"

/*------------------------------------------------------------------------------
 logging */

__cold void debug_log_va(int level, const char *function, int line, const char *fmt, va_list args) {
  ENSURE(osal_fastmutex_acquire(&globals.debug_lock) == 0);
  if (globals.logger.ptr) {
    if (globals.logger_buffer == nullptr)
      globals.logger.fmt(level, function, line, fmt, args);
    else {
      int len = vsnprintf(globals.logger_buffer, globals.logger_buffer_size, fmt, args);
      if (len < 0 || (size_t)len >= globals.logger_buffer_size) {
        /* truncated: C99 vsnprintf() returns the full length, _vsnprintf() returns -1 */
        globals.logger_buffer[globals.logger_buffer_size - 1] = '\0';
        len = (int)strlen(globals.logger_buffer);
      }
      if (len > 0)
        globals.logger.nofmt(level, function, line, globals.logger_buffer, len);
    }
#if IS_WINDOWS
  } else if (IsDebuggerPresent()) {
    int prefix_len = 0;
    char *prefix = nullptr;
    if (function && line > 0)
      prefix_len = osal_asprintf(&prefix, "%s:%d ", function, line);
    else if (function)
      prefix_len = osal_asprintf(&prefix, "%s: ", function);
    else if (line > 0)
      prefix_len = osal_asprintf(&prefix, "%d: ", line);
    if (prefix_len > 0 && prefix) {
      OutputDebugStringA(prefix);
      osal_free(prefix);
    }
    char *msg = nullptr;
    int msg_len = osal_vasprintf(&msg, fmt, args);
    if (msg_len > 0 && msg) {
      OutputDebugStringA(msg);
      osal_free(msg);
    }
#endif /* IS_WINDOWS */
  } else {
#if !IS_WINDOWS || !MDBX_WITHOUT_MSVC_CRT
    if (function && line > 0)
      fprintf(stderr, "%s:%d ", function, line);
    else if (function)
      fprintf(stderr, "%s: ", function);
    else if (line > 0)
      fprintf(stderr, "%d: ", line);
    vfprintf(stderr, fmt, args);
    fflush(stderr);
#endif /* !IS_WINDOWS || !MDBX_WITHOUT_MSVC_CRT */
  }
  ENSURE(osal_fastmutex_release(&globals.debug_lock) == 0);
}

__cold void debug_log(int level, const char *function, int line, const char *fmt, ...) {
  va_list args;
  va_start(args, fmt);
  debug_log_va(level, function, line, fmt, args);
  va_end(args);
}

__cold void log_error(const int err, const char *func, unsigned line) {
  ASSERT(err != MDBX_SUCCESS);
  if (unlikely(globals.runtime_flags & MDBX_DBG_ERR)) {
    const bool is_error = err != MDBX_RESULT_TRUE && err != MDBX_NOTFOUND;
    const MDBX_log_level_t level = is_error ? MDBX_LOG_ERROR : MDBX_LOG_VERBOSE;
    if (globals.loglevel > level) {
      char buf[256];
      debug_log(level, func, line, "%s %d (%s)\n", is_error ? "error" : "condition", err,
                mdbx_strerror_r(err, buf, sizeof(buf)));
    }
  }
}

/* Dump a val in ascii or hexadecimal. */
__cold const char *mdbx_dump_val(const MDBX_val *val, char *const buf, const size_t bufsize) {
  if (!val)
    return "<null>";
  if (!val->iov_len)
    return "<empty>";
  if (!buf || bufsize < 4)
    return nullptr;

  if (!val->iov_base) {
/* ISO-pure for the mingw format archetypes: unsigned long is 32-bit on
 * every Windows leg (LLP64), and the lengths the dump sees are the
 * engine's own, capped by MDBX_MAXDATASIZE (< 4 GiB), so the narrowing
 * cast loses nothing. The i686 mingw-w64 ms_printf archetype predates %z,
 * and %Iu is rejected by -Wpedantic, so neither fits here. This bare
 * snprintf is the only one in the engine outside the logging wrappers with
 * their own archetypes. */
#if defined(_WIN32)
    int len = snprintf(buf, bufsize, "<nullptr.%lu>", (unsigned long)val->iov_len);
#else
    int len = snprintf(buf, bufsize, "<nullptr.%zu>", val->iov_len);
#endif
    ASSERT(len > 0 && (size_t)len < bufsize);
    (void)len;
    return buf;
  }

  bool is_ascii = true;
  enum { ASCII_PRINTABLE_MIN = 0x20, ASCII_PRINTABLE_MAX = 0x7E };
  const uint8_t *const data = val->iov_base;
  for (size_t i = 0; i < val->iov_len; i++)
    if (data[i] < ASCII_PRINTABLE_MIN || data[i] > ASCII_PRINTABLE_MAX) {
      is_ascii = false;
      break;
    }

  if (is_ascii) {
    /* Outer (int) cast: both branches of the ternary already produce int, but Embarcadero
     * infers the expression type as long; the cast is a no-op on any conforming compiler. */
    int len = snprintf(buf, bufsize, "%.*s", (int)((val->iov_len > INT_MAX) ? INT_MAX : (int)val->iov_len), data);
    if (unlikely(len < 0))
      buf[0] = '\0';
    else if (unlikely((size_t)len >= bufsize))
      buf[bufsize - 1] = '\0';
    else
      ASSERT(len > 0);
  } else {
    const char alpha_offset = 'a' - '9' - 1;
    char *const detent = buf + bufsize - 2;
    char *ptr = buf;
    *ptr++ = '<';
    for (size_t i = 0; i < val->iov_len && ptr < detent; i++) {
      const int8_t hi = data[i] >> 4;
      const int8_t lo = data[i] & 15;
      ptr[0] = (char)('0' + hi + (((9 - hi) >> 7) & alpha_offset));
      ptr[1] = (char)('0' + lo + (((9 - lo) >> 7) & alpha_offset));
      ptr += 2;
    }
    if (ptr < detent)
      *ptr++ = '>';
    *ptr = '\0';
  }
  return buf;
}

__cold static int setup_debug(MDBX_log_level_t level, MDBX_debug_flags_t flags, union logger_union logger, char *buffer,
                              size_t buffer_size) {
  ENSURE(osal_fastmutex_acquire(&globals.debug_lock) == 0);

  const int rc = globals.runtime_flags | (globals.loglevel << 16);
  if (level != MDBX_LOG_DONTCHANGE) {
    level = clamp_unsigned(level, MDBX_LOG_FATAL, (MDBX_DEBUG > 0) ? MDBX_LOG_EXTRA : MDBX_LOG_NOTICE);
    globals.loglevel = (uint8_t)level;
  }

  if (flags != MDBX_DBG_DONTCHANGE) {
    flags &= MDBX_DBG_DUMP | MDBX_DBG_LEGACY_MULTIOPEN | MDBX_DBG_LEGACY_OVERLAP | MDBX_DBG_DONT_UPGRADE | MDBX_DBG_ERR
#if MDBX_DEBUG > 0
             | MDBX_DBG_JITTER
#endif
#if MDBX_CHECKING > 1
             | MDBX_DBG_ASSERT
#endif
#if MDBX_CHECKING > 2
             | MDBX_DBG_AUDIT
#endif
        ;
    globals.runtime_flags = (uint8_t)flags;
  }

  ASSERT(MDBX_LOGGER_DONTCHANGE == ((MDBX_debug_func)(intptr_t)-1));
  if (logger.ptr != (void *)((intptr_t)-1)) {
    globals.logger.ptr = logger.ptr;
    globals.logger_buffer = buffer;
    globals.logger_buffer_size = buffer_size;
  }

  ENSURE(osal_fastmutex_release(&globals.debug_lock) == 0);
  ASSERT(rc >= 0);
  return rc;
}

__cold int mdbx_setup_debug_nofmt(MDBX_log_level_t level, MDBX_debug_flags_t flags, MDBX_debug_func_nofmt logger,
                                  char *buffer, size_t buffer_size) {
  union logger_union thunk;
  thunk.nofmt = logger ? logger : MDBX_LOGGER_NOFMT_DONTCHANGE;
  const bool logger_changed = (thunk.nofmt != MDBX_LOGGER_NOFMT_DONTCHANGE);
  const bool buffer_configured = (buffer != nullptr && buffer_size != 0);
  if (unlikely(logger_changed != buffer_configured))
    return -1;
  return setup_debug(level, flags, thunk, buffer, buffer_size);
}

__cold int mdbx_setup_debug(MDBX_log_level_t level, MDBX_debug_flags_t flags, MDBX_debug_func logger) {
  union logger_union thunk;
  thunk.fmt = logger;
  return setup_debug(level, flags, thunk, nullptr, 0);
}

/*------------------------------------------------------------------------------
 debug stuff */

__cold const char *pagetype_caption(const uint8_t type, char buf4unknown[16]) {
  switch (type) {
  case P_BRANCH:
    return "branch";
  case P_LEAF:
    return "leaf";
  case P_LEAF | P_SUBP:
    return "subleaf";
  case P_LEAF | P_DUPFIX:
    return "dupfix-leaf";
  case P_LEAF | P_DUPFIX | P_SUBP:
    return "dupfix-subleaf";
  case P_LEAF | P_DUPFIX | P_SUBP | P_LEGACY_DIRTY:
    return "dupfix-subleaf.legacy-dirty";
  case P_LARGE:
    return "large";
  default:
    snprintf(buf4unknown, 16, "unknown_0x%x", type);
    return buf4unknown;
  }
}

__cold static const char *leafnode_type(node_t *n) {
  static const char *const tp[2][2] = {{"", ": DB"}, {": sub-page", ": sub-DB"}};
  return (node_flags(n) & N_BIG) ? ": large page" : tp[!!(node_flags(n) & N_DUP)][!!(node_flags(n) & N_TREE)];
}

/* Display all the keys in the page. */
__cold void page_list(page_t *mp) {
  pgno_t pgno = mp->pgno;
  const char *type;
  node_t *node;
  size_t i, nkeys, nsize, total = 0;
  MDBX_val key;
  DKBUF;

  switch (page_type(mp)) {
  case P_BRANCH:
    type = "Branch page";
    break;
  case P_LEAF:
    type = "Leaf page";
    break;
  case P_LEAF | P_SUBP:
    type = "Leaf sub-page";
    break;
  case P_LEAF | P_DUPFIX:
    type = "Leaf2 page";
    break;
  case P_LEAF | P_DUPFIX | P_SUBP:
    type = "Leaf2 sub-page";
    break;
  case P_LARGE:
    VERBOSE("Overflow page %" PRIaPGNO " pages %u\n", pgno, mp->pages);
    return;
  case P_META:
    VERBOSE("Meta-page %" PRIaPGNO " txnid %" PRIu64 "\n", pgno, unaligned_peek_u64(4, page_meta(mp)->txnid_a));
    return;
  default:
    VERBOSE("Bad page %" PRIaPGNO " flags 0x%X\n", pgno, mp->flags);
    return;
  }

  nkeys = page_numkeys(mp);
  VERBOSE("%s %" PRIaPGNO " numkeys %zu\n", type, pgno, nkeys);

  for (i = 0; i < nkeys; i++) {
    if (is_dupfix_leaf(mp)) { /* DUPFIX pages have no entries[] or node headers */
      key = page_dupfix_key(mp, i, nsize = mp->dupfix_ksize);
      total += nsize;
      VERBOSE("key %zu: nsize %zu, %s\n", i, nsize, DKEY(&key));
      continue;
    }
    node = page_node(mp, i);
    key.iov_len = node_ks(node);
    key.iov_base = node->payload;
    nsize = NODESIZE + key.iov_len;
    if (is_branch(mp)) {
      VERBOSE("key %zu: page %" PRIaPGNO ", %s\n", i, node_pgno(node), DKEY(&key));
      total += nsize;
    } else {
      if (node_flags(node) & N_BIG)
        nsize += sizeof(pgno_t);
      else
        nsize += node_ds(node);
      total += nsize;
      nsize += sizeof(indx_t);
      VERBOSE("key %zu: nsize %zu, %s%s\n", i, nsize, DKEY(&key), leafnode_type(node));
    }
    total = EVEN_CEIL(total);
  }
  VERBOSE("Total: header %u + contents %zu + unused %zu\n", is_dupfix_leaf(mp) ? PAGEHDRSZ : PAGEHDRSZ + mp->lower,
          total, page_room(mp));
}

#if MDBX_CHECKING >= 0

__cold const char *object2class(const void *ptr) {
  if (!ptr)
    return "null";

  int32_t snap_signature = 0;
  if (!osal_safe_peek_int32(ptr, &snap_signature))
    return "bad";

  switch (snap_signature) {
  case env_signature:
    return "env";
  case txn_signature:
    return "txn";
  case cur_signature_live:
    return "cursor.live";
  case cur_signature_ready4dispose:
    return "cursor.r4clo";
  case cur_signature_wait4eot:
    return "cursor.w4eot";
  }

  return "unknown";
}

MDBX_NORETURN static void panic_internal(const char *msg, const char *func, unsigned line, const void *obj) {
  const char *obj_class = object2class(obj);
  MDBX_DTRACE5(panic, func, line, msg, obj_class, obj);
  const MDBX_panic_func panic_func = globals.panic_func;
  if (panic_func)
    panic_func(msg, func, line, obj, obj_class);
  debug_log(MDBX_LOG_FATAL, func, line, obj ? "MDBX-ASSERTION: %s (%s %p)\n" : "MDBX-ASSERTION: %s\n", msg, obj_class,
            (void *)obj);
  osal_panic(msg, func, line);
}

__cold __noinline void panic_at_obj(const struct MDBX_panic_point *const at, const void *obj) {
  panic_internal(at->msg, at->function, at->line, obj);
}

__cold __noinline void panic_at(const struct MDBX_panic_point *const at) { panic_at_obj(at, nullptr); }

__cold __noinline void panic_at_fmt(const struct MDBX_panic_point *const at, const void *obj, ...) {
  va_list ap;
  va_start(ap, obj);
  char *message = nullptr;
  const int num = osal_vasprintf(&message, at->msg, ap);
  va_end(ap);
  const char *const final_message = unlikely(num < 1 || !message) ? "<vasprintf() failed>" : message;
  panic_internal(final_message, at->function, at->line, obj);
  __unreachable();
}

__cold void mdbx_assert_fail(const char *msg, const char *func, unsigned line) {
  panic_internal(msg, func, line, nullptr);
}

#endif /* MDBX_CHECKING >= 0 */

/*----------------------------------------------------------------------------*/

static inline const char *sanitizer_probe_page_dangling(const MDBX_txn *txn, const MDBX_cursor *const mc,
                                                        const page_t *mp, bool allow_subpage) {
  /* Checking the page structure or header fields is generally inappropriate here, since the function can be called
   * during modification of the b-tree structure, when there may be temporary and incomplete pages on the cursor stacks.
   */
  if (!mp)
    return "null-address";
  const char poison = sanitizer_kind_of_poison(mp, PAGEHDRSZ);
  switch (poison) {
  case 'P':
    return "ASAN.poisoned";
  case 'N':
    return "MEMCHECK.non-addressable";
  case 'U':
    return "MEMCHECK.undefined";
  default:
    return "SANITIZER.other-poison";
  case 0:
    break;
  }

  const size_t mmap_offset = ptr_dist(mp, txn->env->dxb_mmap.base);
  if (mmap_offset < txn->env->dxb_mmap.limit) {
    /* mp in the mapped region */
    size_t pgno = bytes2pgno(txn->env, mmap_offset);
    if (pgno < NUM_METAS || pgno >= txn->geo.first_unallocated)
      return "MMAP.outside-allocation-range";
    if (!allow_subpage && (mmap_offset & (txn->env->ps - 1)) != 0)
      return "unexpected-suppage";
    return nullptr;
  }

#if MDBX_DEBUG_SPILLING > 0
  for (unsigned i = 0; i < mc->tmp_split_top; ++i)
    if (mc->tmp_split[i] == mp)
      return nullptr;
#else
  (void)mc;
#endif /* MDBX_DEBUG_SPILLING */

  if ((txn->flags & (MDBX_WRITEMAP | txn_ro_flat)) != 0 || !txn->wr.dirtylist)
    return "MMAP.outside-mmap-region";

  do {
    for (size_t i = 1; i <= txn->wr.dirtylist->length; ++i) {
      const size_t dirty_offset = ptr_dist(mp, txn->wr.dirtylist->items[i].ptr);
      if (dirty_offset >= txn->env->ps)
        continue;
      if (dirty_offset && !allow_subpage)
        return "unexpected-suppage";
      return nullptr;
    }
    txn = txn->parent;
  } while (txn);

  return "TXN.outside-dirty-pages";
}

__cold MDBX_ATTRIBUTE_NO_SANITIZE_ADDRESS(MDBX_NOTHING) void cursor_stack(const MDBX_cursor *const mc, const char *func,
                                                                          unsigned line, const char *prefix) {
  MDBX_log_level_t lvl = MDBX_LOG_VERBOSE - 1;
  if (LOG_ENABLED(lvl)) {
    debug_log(lvl, func, line, "cursor%s-%p[%i, flags 0x%X]", prefix, __Wpedantic_format_voidptr(mc), mc->top,
              (uint8_t)mc->flags);
    for (intptr_t i = 0, last = mc->top + mc->stash; i <= last; ++i) {
      char page_flags[16], *pf = page_flags;
      const page_t *mp = mc->pg[i];
      const char *sanitizer_probe = sanitizer_probe_page_dangling(mc->txn, mc, mp, i == 0 && is_inner(mc));
      if (sanitizer_probe) {
        *pf++ = '#';
        *pf++ = '>';
        VALGRIND_DISABLE_ADDR_ERROR_REPORTING_IN_RANGE(mp, sizeof(*mp));
      } else {
        if (is_branch(mp))
          *pf++ = 'B';
        if (is_leaf(mp))
          *pf++ = 'L';
        if (is_dupfix_leaf(mp))
          *pf++ = 'F';
        if (is_subpage(mp))
          *pf++ = 'S';
        *pf++ = '_';

        if (page_check(mc, mp) != MDBX_SUCCESS)
          *pf++ = '%';
        if (!is_correct(mc->txn, mp))
          *pf++ = '!';
        if (is_frozen(mc->txn, mp))
          *pf++ = 'f';
        if (is_shadowed(mc->txn, mp))
          *pf++ = 'h';
        if (is_spilled(mc->txn, mp))
          *pf++ = 's';
        if (is_modifiable(mc->txn, mp))
          *pf++ = 'm';
      }
      *pf = 0;
      debug_log(lvl, nullptr, 0, "%s%zu->%u.%p_%s:%u%s", i ? ", " : "", i, sanitizer_probe ? 0 : mp->pgno,
                __Wpedantic_format_voidptr(mp), page_flags, mc->ki[i], sanitizer_probe ? "\n" : "");
      if (sanitizer_probe) {
#if !IS_WINDOWS || !MDBX_WITHOUT_MSVC_CRT
        fflush(nullptr);
#endif
        ASAN_DESCRIBE_ADDRESS(mp);
        VALGRIND_ENABLE_ADDR_ERROR_REPORTING_IN_RANGE(mp, sizeof(*mp));
      }
    }
    debug_log(lvl, nullptr, 0, "\n");
  }
}

__hot void txn_probe_dbi_cursors_stacks(const MDBX_txn *txn, size_t dbi, const char *func, unsigned line) {
  for (const MDBX_cursor *mc = txn->cursors[dbi]; mc; mc = mc->next) {
    const MDBX_cursor *mx = mc;
    while (!is_poor(mx)) {
      for (intptr_t i = 0, last = mx->top + mx->stash; i <= last; ++i) {
        page_t *mp = mx->pg[i];
        const char *cause = sanitizer_probe_page_dangling(txn, mx, mp, i == 0 && is_inner(mx));
        if (unlikely(cause)) {
          cursor_stack(mc, func, line, ".outer");
          if (mx != mc)
            cursor_stack(mx, func, line, ".inner");
          /* Using the page_check() is mostly invalid here, since the page is known to be dangling,
           * but hope this could help debugging. */
          cASSERT0(mc, mp && page_check(mx, mp) == MDBX_SUCCESS);

          panic_fmt(mc,
                    "Dangling reference from the cursor's stack to a freed page is detected: %s-cursor %p dbi %zu, "
                    "top %i, stash %i, at level %zi, page %p, cause %s",
                    is_inner(mx) ? "inner" : "outer", __Wpedantic_format_voidptr(mx), cursor_dbi(mx), mx->top,
                    mx->stash, i, __Wpedantic_format_voidptr(mp), cause);
        }
      }
      if (!outer_on_duptree_and_inner_pointed(mx))
        break;
      mx = &mx->subcur->cursor;
    }
  }
}

__hot void txn_probe_all_cursors_against_dangling(MDBX_txn *txn, const char *func, unsigned line) {
  TXN_FOREACH_DBI_ALL(txn, dbi) { txn_probe_dbi_cursors_stacks(txn, dbi, func, line); }
}
