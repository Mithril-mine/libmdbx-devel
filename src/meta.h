/// \copyright SPDX-License-Identifier: Apache-2.0
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2015-2026

#pragma once

#include "essentials.h"

static inline uint64_t meta_sign_calculate(const meta_t *meta) {
  uint64_t sign = DATASIGN_NONE;
#if 0 /* TODO */
  sign = hippeus_hash64(...);
#else
  (void)meta;
#endif
  /* LY: newer returns DATASIGN_NONE or DATASIGN_WEAK */
  return (sign > DATASIGN_WEAK) ? sign : ~sign;
}

static inline uint64_t meta_sign_get(const volatile meta_t *meta) { return unaligned_peek_u64_volatile(4, meta->sign); }

static inline void meta_sign_as_steady(meta_t *meta) { unaligned_poke_u64(4, meta->sign, meta_sign_calculate(meta)); }

static inline bool meta_is_steady(const volatile meta_t *meta) { return SIGN_IS_STEADY(meta_sign_get(meta)); }

MDBX_INTERNAL troika_t meta_tap(const MDBX_env *env);
MDBX_INTERNAL unsigned meta_eq_mask(const troika_t *troika);
MDBX_INTERNAL bool meta_should_retry(const MDBX_env *env, troika_t *troika);
MDBX_MAYBE_UNUSED MDBX_INTERNAL bool troika_verify_fsm(void);

struct meta_ptr {
  txnid_t txnid;
  union {
    const volatile meta_t *ptr_v;
    const meta_t *ptr_c;
  };
  size_t is_steady;
};

MDBX_INTERNAL meta_ptr_t meta_ptr(const MDBX_env *env, unsigned n);
MDBX_INTERNAL txnid_t meta_txnid(const volatile meta_t *meta);
MDBX_INTERNAL txnid_t recent_committed_txnid(const MDBX_env *env);
MDBX_INTERNAL int meta_sync(const MDBX_env *env, const meta_ptr_t head);

MDBX_INTERNAL const char *durable_caption(const meta_t *const meta);
MDBX_INTERNAL void meta_troika_dump(const MDBX_env *env, const troika_t *troika);

#define METAPAGE(env, n) page_meta(pgno2page(env, n))
#define METAPAGE_END(env) METAPAGE(env, NUM_METAS)

static inline meta_ptr_t meta_recent(const MDBX_env *env, const troika_t *troika) {
  meta_ptr_t r;
  r.txnid = troika->txnid[troika->recent];
  r.ptr_v = METAPAGE(env, troika->recent);
  r.is_steady = (troika->fsm >> troika->recent) & 1;
  return r;
}

static inline meta_ptr_t meta_prefer_steady(const MDBX_env *env, const troika_t *troika) {
  meta_ptr_t r;
  r.txnid = troika->txnid[troika->prefer_steady];
  r.ptr_v = METAPAGE(env, troika->prefer_steady);
  r.is_steady = (troika->fsm >> troika->prefer_steady) & 1;
  return r;
}

static inline meta_ptr_t meta_tail(const MDBX_env *env, const troika_t *troika) {
  const uint8_t tail = troika->tail_and_flags & 3;
  MDBX_ANALYSIS_ASSUME(tail < NUM_METAS);
  meta_ptr_t r;
  r.txnid = troika->txnid[tail];
  r.ptr_v = METAPAGE(env, tail);
  r.is_steady = (troika->fsm >> tail) & 1;
  return r;
}

static inline bool meta_is_used(const troika_t *troika, unsigned n) {
  return n == troika->recent || n == troika->prefer_steady;
}

static inline bool meta_bootid_match(const meta_t *meta) {
  return memcmp(&meta->bootid, &globals.bootid, 16) == 0 && (globals.bootid.x | globals.bootid.y) != 0;
}

static inline bool meta_weak_acceptable(const MDBX_env *env, const meta_t *meta, const int lck_exclusive) {
  return lck_exclusive
             ? /* exclusive lock */ meta_bootid_match(meta)
             : /* db already opened */ env->lck_mmap.lck && (env->lck_mmap.lck->envmode.weak & MDBX_RDONLY) == 0;
}

MDBX_NOTHROW_PURE_FUNCTION static inline txnid_t constmeta_txnid(const meta_t *meta) {
  const txnid_t a = unaligned_peek_u64(4, &meta->txnid_a);
  const txnid_t b = unaligned_peek_u64(4, &meta->txnid_b);
  return likely(a == b) ? a : 0;
}

/* The L6 protocol's stores (the lemma L6 of docs/engineering/libmdbx-invariants.md), shared by the
 * main-mapping leg (MDBX_WRITEMAP, meta_update_begin/-end) and the alias leg (meta_alias_update_begin/-end):
 * erase the identity, then the release-store of the new one.
 *
 * Failure model: these stores cannot fail - they are plain memory writes through a live mapping or
 * alias view, with no error return at all. Every fallible step of the meta commit sits around this
 * block: the durability pwrite through fd4meta and the meta-sync that follow it, and the reader-side
 * visibility needs no fallback either - a reader samples the pair through meta_snap()'s double-read
 * with mo_AcquireRelease (src/meta.c), which pairs with exactly these release-stores of txnid_a and
 * txnid_b: an intermediate state (a zeroed half-pair) samples as invalid and is never selected over
 * a valid alternative, the same contract the WRITEMAP leg has relied on.
 *
 * The fences of the protocol (issue https://github.com/Mithril-mine/libmdbx-devel/issues/1086): a
 * release-store orders only the stores preceding it, so the erase's release-stores leave the image
 * stores that follow unordered - a reader holding a stale troika could pair the previous identity
 * with the fresh image (a mixed snapshot). Therefore both in-place legs (the WRITEMAP stores and
 * the alias stores) take a producer fence between the erase and the image stores, and another one
 * before the durability write; the pwrite transport of the option-off builds is a separate shape
 * whose two writes need none - the lemma `@anchor:meta-two-pwrite-update`
 * (docs/engineering/libmdbx-invariants.md). The readers acquire-anchor the identity through
 * meta_snap()/meta_txnid() (src/meta.c). The erase-to-image fence is the carve-out of
 * `@anchor:explicit-fence-last-resort` (docs/engineering/libmdbx-invariants.md): the image is
 * plain-structured fields, the order is not expressible by atomic accesses - the migration of
 * these plain image fields is not covered by the open #1050 (the volatile-validation family),
 * a separate decision.
 *
 * A zero head is still electable when no page is valid at all - a tap stretched by jitter4testing()
 * catches different pages in the erase windows of successive commits and samples every one zero;
 * such a head is cut off by the ro_seize() guard (`@anchor:ro-seize-torn-head-retap`, src/txn-ro.c),
 * see the lemma `@anchor:reader-slot-txnid-minimum` (docs/engineering/libmdbx-invariants.md). */
/* Erases the identity (both halves of the pair, the same ENABLE_UBSAN-aware form as the other
 * L6 stores): the undo's starting point, where the current identity may be NEWER than the
 * restored one and the begin-shape's ordering asserts would not hold. */
static inline void meta_update_erase_stores(meta_t *meta) {
#if (defined(__amd64__) || defined(__e2k__)) && !defined(ENABLE_UBSAN) && MDBX_UNALIGNED_OK >= 8
  atomic_store64((mdbx_atomic_uint64_t *)&meta->txnid_b, 0, mo_AcquireRelease);
  atomic_store64((mdbx_atomic_uint64_t *)&meta->txnid_a, 0, mo_AcquireRelease);
#else
  atomic_store32(&meta->txnid_b[__BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__], 0, mo_AcquireRelease);
  atomic_store32(&meta->txnid_b[__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__], 0, mo_AcquireRelease);
  atomic_store32(&meta->txnid_a[__BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__], 0, mo_AcquireRelease);
  atomic_store32(&meta->txnid_a[__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__], 0, mo_AcquireRelease);
#endif
}

static inline void meta_update_begin_stores(meta_t *meta, txnid_t txnid) {
#if (defined(__amd64__) || defined(__e2k__)) && !defined(ENABLE_UBSAN) && MDBX_UNALIGNED_OK >= 8
  atomic_store64((mdbx_atomic_uint64_t *)&meta->txnid_b, 0, mo_AcquireRelease);
  atomic_store64((mdbx_atomic_uint64_t *)&meta->txnid_a, txnid, mo_AcquireRelease);
#else
  atomic_store32(&meta->txnid_b[__BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__], 0, mo_AcquireRelease);
  atomic_store32(&meta->txnid_b[__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__], 0, mo_AcquireRelease);
  atomic_store32(&meta->txnid_a[__BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__], (uint32_t)txnid, mo_AcquireRelease);
  atomic_store32(&meta->txnid_a[__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__], (uint32_t)(txnid >> 32), mo_AcquireRelease);
#endif
}

static inline void meta_update_begin(const MDBX_env *env, meta_t *meta, txnid_t txnid) {
  eASSERT0(env, meta >= METAPAGE(env, 0) && meta < METAPAGE_END(env));
  eASSERT0(env, unaligned_peek_u64(4, meta->txnid_a) < txnid && unaligned_peek_u64(4, meta->txnid_b) < txnid);
  (void)env;
  meta_update_begin_stores(meta, txnid);
}

/* The release-store of the identity, split from meta_update_end_stores() for the undo: there
 * the bootid of the saved image is restored, not the current process's one stamped. */
static inline void meta_update_commit_stores(meta_t *meta, txnid_t txnid) {
#if (defined(__amd64__) || defined(__e2k__)) && !defined(ENABLE_UBSAN) && MDBX_UNALIGNED_OK >= 8
  atomic_store64((mdbx_atomic_uint64_t *)&meta->txnid_b, txnid, mo_AcquireRelease);
#else
  atomic_store32(&meta->txnid_b[__BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__], (uint32_t)txnid, mo_AcquireRelease);
  atomic_store32(&meta->txnid_b[__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__], (uint32_t)(txnid >> 32), mo_AcquireRelease);
#endif
}

static inline void meta_update_end_stores(meta_t *meta, txnid_t txnid) {
  jitter4testing(true);
  memcpy(&meta->bootid, &globals.bootid, 16);
  meta_update_commit_stores(meta, txnid);
}

static inline void meta_update_end(const MDBX_env *env, meta_t *meta, txnid_t txnid) {
  eASSERT0(env, meta >= METAPAGE(env, 0) && meta < METAPAGE_END(env));
  eASSERT0(env, unaligned_peek_u64(4, meta->txnid_a) == txnid);
  eASSERT0(env, unaligned_peek_u64(4, meta->txnid_b) < txnid);
  (void)env;
  meta_update_end_stores(meta, txnid);
}

/* Acquire-loads of the meta-page data fields that are sampled for the reader-slot publication
 * (ro_seize(), src/txn-ro.c): each is an acquire anchor for the identity re-check
 * `meta_txnid()` that follows, so the re-check cannot be satisfied before both samples
 * complete, on weakly-ordered CPUs too - the acquire-load form of the former explicit load
 * fence there (bdee260b4), per the lemma `@anchor:explicit-fence-last-resort`
 * (docs/engineering/libmdbx-invariants.md). The plain fields are read through the atomic
 * union pointers, whose representation is identical; re-typing the fields themselves is the
 * rest of the volatile→atomics migration
 * ([#1050](https://github.com/Mithril-mine/libmdbx-devel/issues/1050)). The pair-read shape
 * mirrors fetch_txnid() (src/meta.c), so the tearing class of the former volatile peek is
 * unchanged. */
MDBX_MAYBE_UNUSED static inline pgno_t meta_first_unallocated(const volatile meta_t *meta) {
  return atomic_load32((const volatile mdbx_atomic_uint32_t *)&meta->geometry.first_unallocated, mo_AcquireRelease);
}

MDBX_MAYBE_UNUSED static inline uint64_t meta_pages_retired(const volatile meta_t *meta) {
#if (defined(__amd64__) || defined(__e2k__)) && !defined(ENABLE_UBSAN) && MDBX_UNALIGNED_OK >= 8
  return atomic_load64((const volatile mdbx_atomic_uint64_t *)&meta->pages_retired, mo_AcquireRelease);
#else
  const uint32_t l = atomic_load32(
      (const volatile mdbx_atomic_uint32_t *)&meta->pages_retired[__BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__],
      mo_AcquireRelease);
  const uint32_t h = atomic_load32(
      (const volatile mdbx_atomic_uint32_t *)&meta->pages_retired[__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__],
      mo_AcquireRelease);
  return (uint64_t)h << 32 | l;
#endif
}

/*----------------------------------------------------------------------------*/
/* The read-write alias of the meta-pages region (the lemma meta-rw-alias of
 * docs/engineering/libmdbx-invariants.md): created under the MDBX_META_RW_ALIAS build option
 * for a writable non-WRITEMAP environment, it carries the commit's direct stores, while the
 * readers keep consuming the main mapping. Without the option (the non-default builds) no alias
 * exists and the commit runs the master's two-write pwrite() protocol. */

/* The presence predicate: the non-zero scrambled reference is the live-alias sentinel (the
 * zero is the "no alias" value, see meta_rw_alias_ref_set()). The commit protocol of
 * dxb_sync_locked() and the resize detach/reattach gates branch on it, never on the
 * MDBX_META_RW_ALIAS option directly: the option-off build runs the pwrite() protocol,
 * while read-only and WRITEMAP environments never commit metas through this path, and the
 * alias-related helpers are inert by this zero on their own. */
MDBX_MAYBE_UNUSED static inline bool meta_rw_alias_present(const MDBX_env *env) { return env->meta_rw.scrambled != 0; }

/* The alias view's length: the NUM_METAS meta pages rounded to the OS allocation granularity
 * (the platform where a view occupies whole granularity slots requires it, the others are
 * unaffected - the alias is file-backed and no access ever goes beyond the meta region). */
MDBX_MAYBE_UNUSED static inline size_t meta_rw_alias_bytes(const MDBX_env *env) {
  return ceil_powerof2((size_t)NUM_METAS << env->ps2ln, globals.sys_allocation_granularity);
}

/* The symmetric XOR-scramble of the alias's base address: the encode (storing the reference)
 * and the decode (using it) are this one operation. */
MDBX_MAYBE_UNUSED static inline uintptr_t meta_rw_scramble(const MDBX_env *env, const uintptr_t address) {
  return address ^ env->meta_rw.secret;
}

/* Stores the scrambled reference of the live alias. The zero value of meta_rw.scrambled is
 * the "no alias" sentinel, so the collision of the minted secret with the base (the mint is
 * already non-zero, see meta_rw_secret_mint()) is resolved by a deterministic one-bit flip
 * of the secret: no fresh OS entropy is taken here, for the osal_guid() call leaves mapped
 * regions behind and must run before the main mmap (see meta_rw_secret_mint()). */
MDBX_MAYBE_UNUSED static inline void meta_rw_alias_ref_set(MDBX_env *env, const void *base) {
  env->meta_rw.scrambled = meta_rw_scramble(env, (uintptr_t)base);
  if (unlikely(env->meta_rw.scrambled == 0)) {
    env->meta_rw.secret ^= 1;
    env->meta_rw.scrambled = meta_rw_scramble(env, (uintptr_t)base);
  }
  eASSERT0(env, env->meta_rw.scrambled != 0);
}

/* The immutable header fields, which the L6 protocol's stores never carry: the stamp, the
 * reserved trio and the dxbid. The commit copies them in the begin phase (the meta is
 * unselectable from the erase onward), the undo restores them with the rest of the saved
 * image - so the alias's view always holds the complete image, and the idempotent durability
 * pwrite carries no correction, only the write parity. */
static inline void meta_alias_header_stores(meta_t *alias, const meta_t *image) {
  memcpy(alias->magic_and_version, image->magic_and_version, sizeof(alias->magic_and_version));
  alias->reserve16 = image->reserve16;
  alias->validator_id = image->validator_id;
  alias->extra_pagehdr = image->extra_pagehdr;
  alias->dxbid = image->dxbid;
}

/* Decodes the XOR-scrambled base of the alias and translates `main_ptr` (a pointer into the
 * main mapping's meta-pages region) into the alias. The decoded pointer exists only as a LOCAL
 * of the caller - no direct pointer to the alias is ever stored. */
MDBX_MAYBE_UNUSED static inline meta_t *meta_rw_alias(const MDBX_env *env, const void *main_ptr) {
  meta_t *const alias = (meta_t *)meta_rw_scramble(env, env->meta_rw.scrambled);
  const size_t offset = (size_t)ptr_dist(main_ptr, env->dxb_mmap.base);
  eASSERT0(env, alias != nullptr && env->dxb_mmap.base != nullptr && env->meta_rw.scrambled != 0);
  eASSERT0(env, offset < env->meta_rw.length);
  return (meta_t *)ptr_disp(alias, offset);
}

/* The range assert for an already-decoded alias pointer. */
MDBX_MAYBE_UNUSED static inline void meta_rw_alias_assert(const MDBX_env *env, const void *alias_ptr) {
  const meta_t *const alias = (const meta_t *)meta_rw_scramble(env, env->meta_rw.scrambled);
  const ptrdiff_t offset = ptr_dist(alias_ptr, alias);
  eASSERT0(env, env->meta_rw.scrambled != 0 && offset >= 0 && (size_t)offset < env->meta_rw.length);
}

static inline void meta_alias_update_begin(const MDBX_env *env, meta_t *alias, txnid_t txnid) {
  meta_rw_alias_assert(env, alias);
  eASSERT0(env, unaligned_peek_u64(4, alias->txnid_a) < txnid && unaligned_peek_u64(4, alias->txnid_b) < txnid);
  meta_update_begin_stores(alias, txnid);
}

static inline void meta_alias_update_end(const MDBX_env *env, meta_t *alias, txnid_t txnid) {
  meta_rw_alias_assert(env, alias);
  eASSERT0(env, unaligned_peek_u64(4, alias->txnid_a) == txnid);
  eASSERT0(env, unaligned_peek_u64(4, alias->txnid_b) < txnid);
  meta_update_end_stores(alias, txnid);
}

static inline void meta_set_txnid(const MDBX_env *env, meta_t *meta, const txnid_t txnid) {
  eASSERT0(env, !env->dxb_mmap.base || meta < METAPAGE(env, 0) || meta >= METAPAGE_END(env));
  (void)env;
  /* update inconsistently since this function used ONLY for filling meta-image
   * for writing, but not the actual meta-page */
  memcpy(&meta->bootid, &globals.bootid, 16);
  unaligned_poke_u64(4, meta->txnid_a, txnid);
  unaligned_poke_u64(4, meta->txnid_b, txnid);
}

static inline uint8_t meta_cmp2int(txnid_t a, txnid_t b, uint8_t s) {
  return unlikely(a == b) ? 1 * s : (a > b) ? 2 * s : 0 * s;
}

static inline uint8_t meta_cmp2recent(uint8_t ab_cmp2int, bool a_steady, bool b_steady) {
  ASSERT(ab_cmp2int < 3 /* && a_steady< 2 && b_steady < 2 */);
  return ab_cmp2int > 1 || (ab_cmp2int == 1 && a_steady > b_steady);
}

static inline uint8_t meta_cmp2steady(uint8_t ab_cmp2int, bool a_steady, bool b_steady) {
  ASSERT(ab_cmp2int < 3 /* && a_steady< 2 && b_steady < 2 */);
  return a_steady > b_steady || (a_steady == b_steady && ab_cmp2int > 1);
}

static inline bool meta_choice_recent(txnid_t a_txnid, bool a_steady, txnid_t b_txnid, bool b_steady) {
  return meta_cmp2recent(meta_cmp2int(a_txnid, b_txnid, 1), a_steady, b_steady);
}

static inline bool meta_choice_steady(txnid_t a_txnid, bool a_steady, txnid_t b_txnid, bool b_steady) {
  return meta_cmp2steady(meta_cmp2int(a_txnid, b_txnid, 1), a_steady, b_steady);
}

MDBX_INTERNAL meta_t *meta_init_triplet(const MDBX_env *env, void *buffer);

MDBX_INTERNAL int meta_validate(MDBX_env *env, meta_t *const meta, const page_t *const page, const unsigned meta_number,
                                unsigned *guess_pagesize);

MDBX_INTERNAL int __must_check_result meta_validate_copy(MDBX_env *env, const meta_t *meta, meta_t *dest);

MDBX_INTERNAL int __must_check_result meta_override(MDBX_env *env, size_t target, txnid_t txnid, const meta_t *shape);

MDBX_INTERNAL int meta_wipe_steady(MDBX_env *env, txnid_t inclusive_upto);
