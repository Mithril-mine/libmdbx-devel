# libmdbx cursor mechanics — states, laws, transition tables

> English translation of the canonical document
> [cursor-mechanics.md](cursor-mechanics.md) (Russian); both are updated in
> the same PR — the Russian text is authoritative. Statement format:
> «law → derivation» (marked "by L-N"), «measured by CM-…» (the
> `mechanics-measure` harness) or «@code» (verified against the source with a
> `file:function` anchor). Places inside functions are cited by explicit code
> anchors: a code span of `@anchor:` immediately followed by the slug, the tag
> `/* @anchor: slug */` on its own line right before the place in the code;
> the scanner `scan_anchors.py` checks that every reference resolves.
> Sources pin: the
> anchors were verified on master `7d39719cf` and re-verified at the change of
> the `MDBX_ALLDUPS` leg
> ([#688](https://github.com/Mithril-mine/libmdbx-devel/issues/688)) and at the
> move of the places inside functions to explicit anchors, on master
> `7a9d8ecbb`; an
> anchor is re-checked when its file changes. Related: positioning rules R1–R5
> and invariants PAIR-N6/N7, INV-CC4/CC5 —
> [libmdbx-invariants.md](libmdbx-invariants.md) §5, §7 (cited here, not
> duplicated); the state-byte zone contract — the header of
> [src/cursor.h](../../src/cursor.h). Related issues:
> [#301](https://github.com/Mithril-mine/libmdbx-devel/issues/301),
> [#304](https://github.com/Mithril-mine/libmdbx-devel/issues/304),
> [#305](https://github.com/Mithril-mine/libmdbx-devel/issues/305),
> [#313](https://github.com/Mithril-mine/libmdbx-devel/issues/313),
> [#326](https://github.com/Mithril-mine/libmdbx-devel/issues/326),
> [#388](https://github.com/Mithril-mine/libmdbx-devel/issues/388)
> (the returned-pair contract — the method exemplar),
> [#503](https://github.com/Mithril-mine/libmdbx-devel/issues/503)
> (bunch_delete),
> [#688](https://github.com/Mithril-mine/libmdbx-devel/issues/688)
> (a put seeks again after its own deletion — L-9).

## 1. Method

- **Probe set** (all observable state is expressed through it): `eof`,
  `on_first`, `on_last`, `on_first_dup`, `on_last_dup`, `GET_CURRENT`
  (with data and with `data==NULL` — the separate GCK probe), `NEXT`,
  `PREV` — each on a `mdbx_cursor_copy()` copy so the probes never move
  the cursor under observation.
- **Provenance of statements**: «by L-N» — derived from a law of section 3;
  «measured by CM-…» — confirmed by `tests/ut/cursor/mechanics-measure.c++`
  (the `CM|` lines): 23,862 lines in five golden phases (the line count +
  the digest of masked lines are pinned in the harness — any behaviour
  change breaks the golden test): get 23,362, put_del 250,
  mc 23, bunch 198, put_flags_lifecycle 29; outside the digests are only
  the 9 setup header lines and the one `put_del` note (see §9). Every
  `CM|` line passes through
  the platform mask (page size, maxkey, depth, value lengths); the phase
  digest is asserted inline at the end of each phase — the test order does
  not matter (GTEST_SHUFFLE-safe); the scope is `ut.cursor` (not heavy):
  the unit runs in every PR cell; «@code» — verified against the source with an
  anchor.
- **Pin and platform**: measured on Linux/gcc at the pin from the header;
  the contract cross-check ([cursor-contract.md @
  c26d8d4b](https://github.com/Mithril-mine/libmdbx-devel/blob/c26d8d4b/docs/engineering/cursor-contract.md)) ran on Windows+Linux — when carrying verdicts
  across pins re-check them (some of the contract's verdicts do not
  reproduce at the current pin — see §10).
- **Perimeter**: cursor mechanics under healthy transactions. Failure
  scenarios (a page/allocation error, `CURSOR_FULL`, broken-txn,
  use-after-free, a mid-operation failure resetting to P —
  `cursor-nav.c:sibling`) — outside the contract (needs MDBX_PROBES fault
  injection; the contract `MID-1..6`). OUSTED/park — see §5.18 and §7.

## 2. State carriers

The cursor state is exactly the following fields (everything else is
invisible to the user):

| Carrier | Where | Content |
|---|---|---|
| `combo_state` | `src/internals.h` (`struct MDBX_cursor`) | one 32-bit word = the `flags` field (`int16_t`; the zone contract is the low byte, new flags only in bits above the 7th) + `top` (stack top, −1 = not positioned) + `stash` (levels parked above `top`). A negative word = not positioned; one store resets the cursor (`z_poor_mark`, `z_fresh_mark`) |
| `pg[]`, `ki[]` | there | the position stack: page + index per tree level; depth `CURSOR_STACK_SIZE = 16 + MDBX_WORDBITS/4` (32 on 64-bit; 24 on 32-bit); live range `0..top+stash` |
| the inner cursor | `cursor_couple_t.inner` | a full `MDBX_cursor` with its own `combo_state`/stack + `nested_tree` — the DUPSORT value axis |
| `subcur` | there | the outer cursor's pointer to the inner one; non-NULL ⇔ DUPSORT table |
| `signature` | there | lifecycle: `live` / `ready4dispose` (unbound, reusable) / `wait4eot` (closed inside a nested transaction) |
| `backup` | there | the shadow snapshot taken on entering a nested transaction |
| `txn`, `tree`, `dbi_state`, `clc` | there | binding: transaction, live tree header, DBI state, comparators |
| `next` | there | the link in `txn->cursors[dbi]` — how mutations and structural events find the cursors |

The flag byte (`src/cursor.h`, `enum cursor_state`; the zone contract is
pinned by `STATIC_ASSERT`):

| Bit | Flag | Meaning |
|---|---|---|
| 0x01 | `z_inner` | this is the inner cursor of a couple |
| 0x02 | `z_gcu_preparation` | GC-update preparation |
| 0x04 | `z_fresh` | fresh: a relative move degenerates to FIRST/LAST |
| 0x08 | `z_after_delete` | the previous operation was a delete; physically standing on the next record; the nearest relative move is swallowed |
| 0x10 | `z_inner_tail_deleted` | the inner cursor is past the tail of the key's values; a repeated delete is a legal no-op |
| 0x20 | `z_eof_soft` | logical end, physically on the last record; the position is readable and CRUD is allowed (the edge zone) |
| 0x40 | `z_eof_hard` | logically past the end; CRUD forbidden; a backward move re-enters the last record |
| 0x80 | `z_hollow` | position undefined (the stack may be warm) |

Byte zones: `0x00–0x07` plain, `0x08–0x3F` edge, `0x40–0x7F` eof,
`0x80…`/`top<0` hollow — see L-1.

Predicates (all pure functions of the byte and `top`): `is_poor` (`top<0`),
`is_pointed`, `is_hollow` (`flags<0`), `is_eof` (`flags>=z_eof_soft`),
`is_filled` (`flags<z_eof_hard`), `inner_pointed/filled/hollow`,
`inner_tail_deleted`, `be_poor`, `be_filled`, `eof_hard_clear`,
`inner_gone` — `src/cursor.h`.

**Two different "has a position" predicates** (a common confusion —
pinned here): `is_pointed` = "a stack exists" (possibly stale: H, Xa, Xb
pass such checks), `is_filled` = "the position is valid for CRUD". Mass
operations check differently — see §5.14.

## 3. Laws

**L-1 — Zones.** The state byte is monotone: plain (full access) → edge
(the position is readable, CRUD possible: `z_after_delete`,
`z_inner_tail_deleted`, `z_eof_soft`) → eof (only `z_eof_hard`: CRUD
forbidden, the position partially readable) → hollow (nothing to read).
The admissibility and the outcome of every operation follow from the zone,
not from separate checks. The header of `src/cursor.h` describes the same zones
([#677](https://github.com/Mithril-mine/libmdbx-devel/issues/677)).

**L-2 — EOF is logical, the position is physical.** eof-states do not erase
the position: `z_eof_soft` — physically on the last record; `z_eof_hard` —
physically past it (`ki==numkeys`) or on it. A backward move from hard
re-enters the last record; a forward move from eof returns `MDBX_NOTFOUND`
without moving. After every **user** forward move `z_eof_hard` is cleared
when `ki` is inside the page (`eof_hard_clear`, `cursor-seek.c:cursor_ops`);
the turns of `scan`/`scan_from` (`api-cursor.c:scan_continue`) and the
failed step of the `*_AFTER_EXCLUDING` cut actions
(`api-cursor.c:mdbx_cursor_bunch_delete`) clear it the same way.
**Exception**: the `SET_UPPERBOUND` fixup (`cursor-seek.c:cursor_ops`) runs
a raw `cursor_step` without `eof_hard_clear`, so its exhaustion lands in
`Xb`, not `E` (measured, @code).

**L-3 — A relative move is one step.** `NEXT*`/`PREV*` move exactly one
position along their axis. `z_after_delete` swallows the nearest relative
move (the physical position is already the next record). `z_fresh`
degenerates to FIRST (forward) / LAST (backward). The failure
discriminator of a relative move: poor with `z_after_delete` → `NOTFOUND`;
poor/hollow without it → `MDBX_ENODATA`. **Asymmetry**: the from-`N`
degeneration applies to `NEXT_DUP`/`PREV_DUP` and plain `NEXT`/`PREV`, but
NOT to `FIRST_DUP`/`LAST_DUP` (from `N` — `ENODATA`; measured and @code
`cursor-seek.c:cursor_ops`).

**L-4 — The outer+inner couple.** In a DUPSORT couple a relative move first
runs the inner cursor (the values of the current key); its exhaustion means
moving to the adjacent key for `NEXT`/`PREV` and the dupset boundary
(`MDBX_NOTFOUND`) for `*_DUP`. The `V*` value-axis states are a projection
of the inner cursor (`nested_tree`: a sub-page or a sub-tree,
`cursor_dupsort_setup`).

**L-5 — Mutations mark, never move.** An insert shifts `ki` by +1 for
cursors with `ki ≥` the insertion point (a cursor standing at the point
keeps the record that moves down; a replace-insert shifts nobody). A delete: the cursor standing on the deleted node gets
`z_after_delete` and an inner reset; one standing to the right gets
`ki−=1`. The mass deletes (`delete_range`, `bunch_delete`) obey the same:
the survivors are marked/shifted, never relocated. A foreign failed call
(an argument error, `MAP_FULL`) changes no positions. There are no other
moves of foreign positions.

**L-6 — Past-the-tail canonicalization.** `ki==numkeys` is legal only in
the single eof state `z_eof_soft|z_eof_hard` (±`z_after_delete`
±`z_inner_tail_deleted`); otherwise the position is canonicalized at once:
`cursor_sibling_right` (a step to the next record) or that same eof state.

**L-7 — Structural events rewrite the stacks wholesale.** A root split
lifts every cursor's stack by one level, shifting the whole `top+stash`
extent ("never trusting the stored height"); a root collapse lowers it
(`top−=1`, `top<0` → poor); a merge moves the cursor off the vanishing page
(`ki+=dst_nkeys`, the parent slot taken from the merge cursor) and
decrements the right neighbours; node_move relocates the cursor standing
exactly on the moved node. All adjustments are inline loops over
`txn->cursors[dbi]` filtered by `is_related`; `stash` parks levels during
structural work (`cursor_enroot`/`cursor_undo_enroot`).

**L-8 — A cursor outlives a transaction.** At the end of a transaction the
cursor object is not destroyed: it is unbound and made poor ("kept
cursors"), resumable via `mdbx_cursor_renew`/`bind`. Entering a nested
transaction: a lazy shadow snapshot of all fields (`cursor_shadow`); the
child's commit keeps the position acquired in the child and restores only
the parent binding; the abort — and a failed child commit
(`MDBX_TXN_ERROR`) — restores the snapshot wholesale (`cursor_eot`,
@code `@anchor:cursor-setup-nested-restore-shadow`).

**L-9 — A put seeks again after its own deletion.** When a put deletes before
inserting — the `MDBX_CURRENT` legs (several values under the key, or one value
left in a sub-page or in a sub-tree when the size of the put value differs, a
value too large for the node, a `MDBX_MULTIPLE` batch; @code
`@anchor:cursor-put-multiple-leg`, `@anchor:cursor-put-current-replace-values`,
`@anchor:cursor-put-current-oversize-node-del`: the current value alone, or the key's node with all its
values), the `MDBX_ALLDUPS` leg (@code `@anchor:cursor-put-alldups-replace-values`: the key's node
with all its values) and the self-deletion of `mdbx_put()` with `MDBX_CURRENT`
on a multi-valued key (@code `@anchor:api-put-current-alldups-decode`, which leaves the seek to
`cursor_put()`) — the key is sought again: the position the deletion left is not
an insertion slot. After a delete the cursor is on the next record with
`z_after_delete` or past the end of its leaf (L-3, L-6), and an insert there put
a key that was the last of the table before its predecessor, or a key that was
the last of its leaf into the leaf to its right, where a seek no longer found it
([#688](https://github.com/Mithril-mine/libmdbx-devel/issues/688)). The seek
leaves the cursor between the neighbours — the slot an ordinary upsert uses. A
failure of that seek is a failure scenario, outside the perimeter of §1; it is
stated here from the code, as the exception, because the values are deleted
already: the `MDBX_ALLDUPS` leg sets `MDBX_TXN_ERROR` at its failing return
(@code `@anchor:cursor-put-dupsort-deletion-txn-error`), while the `MDBX_CURRENT` legs and the
self-deletion of `mdbx_put()` return the error of the shared seek as it is
(@code `@anchor:cursor-put-current-deletion-no-spoil`) — a bad page has spoiled the transaction where it
arose (@code `@anchor:page-get-leaf-txn-error`), a leaf of a wrong type has not
(`check_leaf_type`, @code `@anchor:cursor-seek-leaf-type-check`). The difference between the
legs is a known divergence, not a contract: whether the transaction is spoiled
at the other two sites as well is an open decision of the owner. The
`alldups-single-value-gh0688` unit pins the `MDBX_ALLDUPS` leg.

## 4. States observable through the API

States are defined by their **probe signature** (section 1) — that is their
only API-visible definition; the internal encoding is given for the
implementer.

| Code | Probe signature | Internally | Arises |
|---|---|---|---|
| `U` | every probe refuses: `mdbx_cursor_copy` → `EINVAL`, operations → `EINVAL` | unbound (`ready4dispose`) | `create` before bind; **after a transaction end** (kept); after an OUSTED reset — indistinguishable by probes (harmonized with the contract) |
| `N` | `eof=T`, GC=`ENODATA`, NEXT and PREV are records | `z_fresh` | create/bind/reset |
| `P` | `eof=T`, all three `ENODATA`, first=last=T | poor | after emptying a tree / drop / defrag / errors; on a one-page tree indistinguishable from H by probes (`P-or-H`) |
| `H` | `eof=T`, GC=`ENODATA`, NEXT=`ENODATA`, PREV=`ENODATA` | `z_hollow`, warm stack | an exact-key search miss (SET/SET_KEY/GET_BOTH/GET_BOTH_RANGE) and an exact-pair search miss (`TO_EXACT_KEY_VALUE_*` with the key absent) |
| `R` | `eof=F`, GC=a record | plain/edge | successful positioning |
| `E` | `eof=T`, GC=a record, NEXT=`NOTFOUND`, PREV≠GC | `z_eof_soft` | a user forward move from the last record (`eof_hard_clear` fired) |
| `Xa` | `eof=T`, GC=`NOTFOUND`, GCK=`NOTFOUND`, NEXT=`NOTFOUND`, PREV=a record | `z_eof_soft|z_eof_hard`, `ki==numkeys` | a miss past the end, **any search path** (`@anchor:cursor-seek-eof-right-edge`, `@anchor:cursor-seek-miss-past-end-slot`) |
| `Xb` | `eof=T`, GC=a record (the last one), GCK=a record, NEXT=`NOTFOUND`, PREV==GC | the same flags, `ki==numkeys−1` | the raw-step exceptions (the UB fixup; the TO_KEY_GREATER raw next — on plain, on a DUPSORT multi key it leaves a readable eof hybrid with a dead inner — described in 5.9, a single value on the last key is unmeasured; the tree+sibling miss parks `Xa` since the seek normalization), a service UB/scan step, deleting the last record |
| `Xv` | `eof=T`, GC=`ENODATA`, NEXT=`NOTFOUND`, PREV=a record, `on_*_dup=T` | like `Xb` + the inner reset (`inner_gone`) | the raw-step hybrids of a DUPSORT couple via an inner-resetting path (from N/P; deleting the last key) |
| `D` | `eof=F`, GC=a record, NEXT==GC | `z_after_delete` | deleting the current record (the position is on the next one) |
| `D0` | like N, NEXT/PREV=`NOTFOUND` | poor + `z_after_delete` | a delete that emptied the table |

The value axis (DUPSORT, a suffix to `R`/`E`/`D`/`Xb`): `Vs` — a single
value; `V1` — the first; `Vm` — a middle one; `Vn` — the last; `Vd` — the
position on the next value after a delete; `Vt` — `z_inner_tail_deleted`
(past the value tail; a repeated del is a no-op); `Vx` — the inner's single
past-the-tail state after an EQUAL miss among multi-values.

**Probe-set limitations** (pinned, harmonized with the contract M-3/M-4):
the pairs `P`/`H` (on a one-page tree), `E`/"`R` on the last record" and
`N`/`D0` (on an empty one) are indistinguishable by probes — the document
names them `P-or-H`, `N-or-D0` and tells `E`/`R` only by NEXT. **The extra
GCK probe** (`GET_CURRENT` with `data==NULL`) tells `Xa` (`NOTFOUND`) from
`Xb`/`Xv` (both return the last key, @code `@anchor:cursor-ops-get-current-node-read`);
`Xb`/`Xv` are told apart by the GC probe (a record vs `ENODATA`). The
hybrid `Xb.Vx` (an outer `Xb` + the inner in the past-the-tail state) has
a fourth signature: GC=`NOTFOUND` (via the inner), GCK=the outer key.
Another probe-indistinguishable pair is `Vx`/`Vt` on the last key.

## 5. Transition tables per family

Each table exhausts the «pre-state × argument» matrix — cells derived from
the laws are marked «(L-N)»; the others are stated explicitly with an
anchor/measurement. The full measured matrices live in the
`mechanics-measure` log (`CM|op=…`), 0 unmatched.

### 5.1 `GET_CURRENT`

| Pre-state | Outcome |
|---|---|
| `R`, `E`, `Xb`, `D` (±V*) | the current record; the state unchanged (L-1: the position is readable) |
| `H`, `P`, `N`, `D0` | `MDBX_ENODATA` (L-1: hollow) |
| `Xa` | `MDBX_NOTFOUND` — `ki==numkeys` (@code `@anchor:cursor-ops-ki-numkeys-notfound`) |
| `Xb` | a record (the last one) — `ki==numkeys−1` is readable |
| `Xv` | `MDBX_ENODATA` — the inner is reset (@code `@anchor:cursor-ops-nodup-descend-subcur`) |
| `Vx`/`Vt` | `MDBX_NOTFOUND` — the position is past the value tail; from `Vt`/`D` on the last value GET_CURRENT advances to the next record (the L-3 swallow) |
| `data==NULL` | the key is returned without a value: from `Xb` — the last key with `SUCCESS`; from `Xa` — `NOTFOUND`; from `H` — `ENODATA` (@code `@anchor:cursor-ops-get-current-node-read`) |

### 5.2 Absolute search: `SET`, `SET_KEY`, `SET_RANGE`

| Situation | Outcome | |
|---|---|---|
| key found | `MDBX_SUCCESS`, state `R` (±V*: on the first/given value) | L-2 |
| exact miss (no such key, a greater one exists) | `SET`/`SET_KEY`: `NOTFOUND`, `H`; `SET_RANGE`: positioned on the greater one, `SUCCESS` | L-2/L-6 |
| miss past the end, **a rightmost-leaf anchor** | `SET`/`SET_KEY`: `NOTFOUND`, `H`; `SET_RANGE`/LB/UB: `NOTFOUND`, **`Xa`** (the fast path `ki==numkeys`, @code `@anchor:cursor-seek-eof-right-edge`) | L-2, L-6 |
| miss past the end, **no anchor or another-leaf anchor** | `SET`/`SET_KEY`: `NOTFOUND`, `H`; `SET_RANGE`/LB/UB: `NOTFOUND`, **`Xa`** — the same slot as the fast path (tree+sibling_right, the search normalizes `ki==numkeys`, @code `@anchor:cursor-seek-inexact-leaf-sibling` + `@anchor:cursor-seek-miss-past-end-slot` + `cursor-nav.c:cursor_sibling_right`); an inner reset on the DUPSORT inner does not change the outer slot (measured: `GET_CURRENT`=`NOTFOUND` on plain/DUPSORT/DUPFIXED) | L-2, L-6 |
| empty table | `NOTFOUND`; **the state unchanged** (`N` stays `N`, `D0` stays `D0` — measured; other poor — poor) | L-1 |
| `key==NULL` | `MDBX_EINVAL`, the state unchanged | L-1 |
| `key>maxkey`, a variable-length-key table | the key is searched as absent → the "miss" outcomes above (`NOTFOUND`+H/Xa; measured, @code `cogs.h:check_key` — `BAD_VALSIZE` only when `lmin==lmax`) | L-1 |
| `key>maxkey`, fixed-size keys (`INTEGERKEY`) | `MDBX_BAD_VALSIZE` (@code `cogs.h:check_key`) | L-1 |

<!-- @anchor: cursor-both-family-tables-en -->
### 5.3 `GET_BOTH`, `GET_BOTH_RANGE` (DUPSORT only)

| Situation | Outcome |
|---|---|
| the pair found | `SUCCESS`, `R` on the given value (GBR — on the first ≥ the given one; @code `@anchor:cursor-seek-dupsort-range-leg`) |
| a value below the single one (GBR): a single key | `SUCCESS` on that single value — it is exactly the first one at or after the sought one (@code `@anchor:cursor-seek-single-value-compare-leg`) |
| the key exists, the value does not (GBR) | `SUCCESS` on the first > the given one, or `NOTFOUND` (past the dupset tail) |
| a multi key, the pair/value not found | `NOTFOUND`, `H` |
| a single key, the value not found (GBR) | `NOTFOUND`, `H` — the same hollow normalization as for a multi key and `GET_BOTH`, from every pre-state (the contract of [#674](https://github.com/Mithril-mine/libmdbx-devel/issues/674); @code `@anchor:cursor-seek-single-value-compare-leg` + `@anchor:cursor-seek-target-not-found-hollow`) |
| the pair/key not found (GB) | `NOTFOUND`, `H` |
| a non-DUPSORT table | `MDBX_INCOMPATIBLE` (@code `@anchor:cursor-ops-multival-args-checks`) |
| `data==NULL` | `EINVAL` (@code `@anchor:cursor-ops-multival-args-checks`) |
| `data>lmax` of a value (GBR) | `MDBX_BAD_VALSIZE` (@code `@anchor:cursor-seek-dupsort-badvalsize`) |
| a value length outside the dupset's `lmin..lmax` on a multi key (GB/GBR; DUPFIXED/INTEGERDUP) | `MDBX_BAD_VALSIZE`; the couple stays consistent: from `N` the inner is dropped and `GET_CURRENT`=`ENODATA`; from `R` (±V*) the outer stays at the sought key (having moved there from another key included): `GET_CURRENT` answers a sub-page dupset's first value (the inner repositioned by the setup), for a nested-tree dupset (`N_DUP|N_TREE`) the inner stays fresh and `GET_CURRENT` answers `MDBX_ENODATA`; every other error of these exits (and of the same setup contour in `cursor_bring()`) leaves the whole couple poor — `GET_CURRENT`=`ENODATA` (@code `@anchor:cursor-seek-dup-err-pair-normalize`; before the [#917](https://github.com/Mithril-mine/libmdbx-devel/issues/917) fix `N` was left, for a sub-page dupset, as "hollow outer + positioned inner" and the `is_hollow()` assertion tripped, while every other error left the outer positioned and tripped the `cursor_ops()` poor check; pinned by the `dupset-miss-inner-cursor-gh0917` unit) |

### 5.4 `FIRST`, `LAST`

| Situation | Outcome |
|---|---|
| empty table | `NOTFOUND`, poor (L-1; @code `@anchor:tree-search-empty-root-notfound`) |
| otherwise | `SUCCESS`, `R`·first/last value; `LAST` leaves the readable-eof mark (`E` — bring with eof, L-2; @code `cursor-nav.c:cursor_brim`); every pre-state is overwritten |
| `E`+`LAST` | stays `E` |

### 5.5 Relative: `NEXT`, `NEXT_DUP`, `NEXT_NODUP`, `PREV`, `PREV_DUP`, `PREV_NODUP`

| Pre-state | Forward (NEXT*) | Backward (PREV*) |
|---|---|---|
| `N` (`z_fresh`) | degenerates to FIRST (L-3); `NEXT_DUP` degenerates too (measured) | degenerates to LAST (L-3); `PREV_DUP` — the same |
| `P`/`H` without `z_after_delete` | `ENODATA` (L-3) | `ENODATA` (L-3) |
| `D` (a position exists, `z_after_delete`) | `SUCCESS` — returns the physically-next record (the L-3 swallow; `mdbx_cursor_del()`) | a move backward from the position |
| `D0` (poor+after_delete) | `NOTFOUND` (the swallow on poor, L-3) | `NOTFOUND` |
| `E`/`Xa`/`Xb`/`Xv` (eof) | `NOTFOUND` without moving (L-2); from `Xb` the move canonicalizes the state into the readable eof-soft `E` on the same last record (`eof_hard_clear` while `ki` is inside the page, @code `@anchor:cursor-seek-eof-hard-downgrade`; measured), from `Xa`/`Xv` — the state unchanged | `E`/`Xb`/`Xv`: PREV → the second-to-last / the same record; `Xa`: re-entry into the last one (L-2) |
| `R` (±V*) | the next position along the axis: SUCCESS; the end of the axis → `NOTFOUND` + an eof state (L-2, L-4) | the previous position along the axis; from the first → `NOTFOUND` keeping the position |
| `*_DUP` at the dupset boundary | `NOTFOUND` (L-4) | symmetric (L-4) |

After user forward moves `z_eof_hard` is cleared while `ki` is inside the
page (L-2). `NEXT_NODUP`/`PREV_NODUP` ignore the inner cursor (L-4).

### 5.6 `FIRST_DUP`, `LAST_DUP` (DUPSORT)

Require `data!=NULL` (`EINVAL`). A non-filled cursor → `ENODATA` (measured:
from `H`/`N`/`Xa`/`Xv` — `ENODATA`; from `R.V*` — a move to the first/last
value, `SUCCESS`). **From `N` there is no FIRST/LAST degeneration** — an
asymmetry with L-3 for `NEXT_DUP` (pinned as a measured fact; @code
`cursor-seek.c:cursor_ops`).

### 5.7 `GET_MULTIPLE`, `NEXT_MULTIPLE`, `PREV_MULTIPLE`, `SEEK_AND_GET_MULTIPLE`

Only `MDBX_DUPFIXED` tables, otherwise `MDBX_INCOMPATIBLE`. `GET_MULTIPLE`
returns a page of values wholesale (`data` = the array), the cursor lands
on the last element of the batch; a non-filled cursor → `ENODATA`.
`NEXT_MULTIPLE` = a `NEXT_DUP` step + the batch; **from `N` it degenerates
to FIRST (L-3) and returns the first batch** (measured). `PREV_MULTIPLE` —
a step to the previous dupfix page. `SEEK_AND_GET_MULTIPLE` = `SET` + the
batch (`key` is required); **the seek runs BEFORE the `data`/DUPFIXED
checks** — an `EINVAL`/`INCOMPATIBLE` leaves the cursor on the found key,
not in the pre-state (a torn state, measured). A zero `data->iov_len` →
`BAD_VALSIZE`.

### 5.8 `SET_LOWERBOUND`, `SET_UPPERBOUND`

`SET_LOWERBOUND`: positioned on the first pair ≥ the given one; an exact
match → `SUCCESS`, otherwise — positioned on the next pair and
`MDBX_RESULT_TRUE` (L-2 plus the code refinement). A miss past the end →
`NOTFOUND`; the state — **`Xa`** for both paths (the fast path and
tree+sibling_right; a DUPSORT with an inner reset — the outer `Xa` with
the inner reset). The inner value search is skipped
when `data==NULL` (the LOWERBOUND semantics; otherwise it would be a
`BAD_VALSIZE`).

`SET_UPPERBOUND`: the first pair > the given one; found (not the last) →
`SUCCESS`, `R`. A match with the last record → `NOTFOUND` + **`Xb`**: the
UB fixup runs a raw `outer_next` without `eof_hard_clear` — the service
step is not equivalent to a user NEXT (the L-2 exception; @code
`@anchor:cursor-ops-upperbound-fixups` vs `@anchor:cursor-seek-eof-hard-downgrade`; measured: `hit_last` → `Xb`). A
**search past the end** (no pair > the given one at all) → `NOTFOUND` +
the seek state — **`Xa`** for both paths, as in 5.2 (measured:
`miss_high` → `Xa`).

### 5.9 `TO_KEY_*` — doubtless positioning by key

Never an error on a missing key: the cursor lands on the nearest key
satisfying the bound; `NOTFOUND` — only when no key satisfies it at all.

| Bound | found==key | seek gave a greater one | seek NOTFOUND |
|---|---|---|---|
| LESSER_THAN | `PREV_NODUP` | `PREV_NODUP` | `PREV_NODUP` |
| LESSER_OR_EQUAL | stays | `PREV_NODUP` | `PREV_NODUP` |
| EQUAL | stays | `NOTFOUND`; the cursor **stays `R` on the greater key** (@code `@anchor:cursor-ops-to-key-equal-notfound`) | `NOTFOUND` |
| GREATER_OR_EQUAL | stays | stays (SUCCESS) | stays |
| GREATER_THAN | `NEXT_NODUP` | stays (`SUCCESS`) | stays |

On an **empty** table: `EQUAL`/`GREATER_OR_EQUAL`/`GREATER_THAN` →
`NOTFOUND` always; `LESSER_THAN`/`LESSER_OR_EQUAL` → `NOTFOUND` from `N`
(the degeneration), `ENODATA` from a stale poor (@code
`@anchor:cursor-ops-nodup-outer-steps` + `@anchor:cursor-step-after-delete-notfound`). An exact GREATER_THAN
hit on the last record → `NEXT_NODUP` past the end → `NOTFOUND` + `Xb` (a raw
step, the L-2 exception; @code `@anchor:cursor-ops-to-key-greater-raw-next`;
measured on plain). On a DUPSORT with a multi-value on the last key the same
raw step leaves a state outside the section 4 list — a readable eof-soft on
the last key with a dead inner: GC=its first value, GCK=the key, PREV=its
last value, `CNT=0` (measured, deterministic for a multi-value; a single
value on the last key is unmeasured — the harness matrix has no single
values); a seek miss past the
end → **`Xa`** for both paths, as in 5.2 (measured: `miss_high` → `Xa`).

### 5.10 `TO_EXACT_KEY_VALUE_*` (DUPSORT; the key must match exactly)

The `SET_KEY` must hit exactly; then the inner value seek:

| Inner outcome | LESSER_THAN | LESSER_OR_EQUAL | EQUAL | GREATER_OR_EQUAL | GREATER_THAN |
|---|---|---|---|---|---|
| the exact value | `inner_prev` | stays | stays | stays | `inner_next` |
| inexact (a greater value exists) | `inner_prev` | `inner_prev` | `NOTFOUND`+Vx | stays | stays |
| past the dupset tail | `inner_prev` | `inner_prev` | `NOTFOUND`+Vx | `NOTFOUND`; the inner past-the-tail (ki per the miss path — the unified `numkeys`, @code `@anchor:cursor-ops-inner-dupsort-seek`) | `NOTFOUND`; the inner past-the-tail (the same) |

A lonely key (no dupset): a pure comparison of the current value without
movement. An `EQUAL` miss leaves the cursor on the same key (`R.Vs`,
the record is readable; measured) — the inner normalization to the single
past-the-tail state: `ki==numkeys`, `z_eof_soft|z_eof_hard` (L-6) is
measured only for a miss among multi-values, the `NOTFOUND`+Vx cells
above.

### 5.11 `TO_PAIR_*` (DUPSORT; bounds over pairs)

`SET_RANGE` + the inner seek; the relative steps are `NEXT`/`PREV` (they
cross key boundaries):

| Inner outcome | *_LESSER_THAN | *_LESSER_OR_EQUAL | *_EQUAL | *_GREATER_OR_EQUAL | *_GREATER_THAN |
|---|---|---|---|---|---|
| the exact pair | `PREV` | stays | stays | stays | `NEXT` |
| inexact | `PREV` | `PREV` | `NOTFOUND`+Vx | `NEXT` | `NEXT` |
| NOTFOUND | `PREV` | `PREV` | `NOTFOUND`+Vx | `NEXT` | `NEXT` |

A lonely key: a value comparison, an `outer_prev/next` step when the bound
is not met. An `EQUAL` miss takes no step beyond the seek itself: on a miss
by key the cursor is at the pair where the seek stopped (the first greater
one), on a miss by value — at the record of the sought key (`R.Vs`), the
record is readable; the EQUAL-to-past-the-tail normalization is measured
only among multi-values (the `NOTFOUND`+Vx cells; measured, the R3 tension —
[#674](https://github.com/Mithril-mine/libmdbx-devel/issues/674)).
The past-end-miss cells — **`Xa`** for both paths, as in 5.2 (an inner reset
on a DUPSORT does not change the outer slot).
The exception: the `GREATER_*` misses on a DUPSORT multi key leave the
hybrid `Xb.Vx` — the outer past the end of the last key, the inner in the
past-the-tail Vx; GET_CURRENT=`NOTFOUND` (via the inner), GCK=the outer
key (@code `@anchor:cursor-ops-pair-greater-outer-next`,
`@anchor:cursor-ops-nodup-descend-subcur`; measured, 128 log lines).

### 5.12 `mdbx_cursor_put` — post-states and flags

| Situation | Outcome |
|---|---|
| inserting a new key (UPSERT/NOOVERWRITE/APPEND) | `SUCCESS`, `R` on the inserted record; `z_after_delete` cleared; APPEND requires a key ≥ the current last one (a smaller one → `EKEYMISMATCH`), the position is prepared at `ki==numkeys` (L-6) |
| APPEND with a key **equal** to the last one | `SUCCESS`, an **in-place update** (@code `@anchor:cursor-put-append-equal-update-inplace` — `cmp==0 → exact`; measured); the state `E` (the last record with a readable-eof mark) |
| a replace of the same size (CURRENT/UPSERT) | `SUCCESS`, the position kept (L-5: a replace does not move) |
| CURRENT with a different size / a DUPSORT value | a delete + an insert: as a delete, then as an insert after a new seek (L-9; @code `@anchor:cursor-put-current-replace-values`, `@anchor:cursor-put-current-oversize-node-del`) |
| CURRENT not on a record | the code from GET_CURRENT: `Xb` → replaces the last record on a key match, otherwise `EKEYMISMATCH`; `Xa` → `NOTFOUND`; `N`/`P`/`H` → `ENODATA` (@code `@anchor:cursor-put-current-get-ekeymismatch`) |
| NOOVERWRITE on an existing key | `MDBX_KEYEXIST`, positioned on the existing record, `data` = the old value (@code `@anchor:cursor-put-nooverwrite-keyexist`; measured — the contract's "KEYEXIST vs EKEYMISMATCH" disagreement does not reproduce) |
| APPENDDUP with a value below an existing single one | `EKEYMISMATCH` (@code `@anchor:cursor-put-appenddup-ekeymismatch`); an equal one writes nothing — the equality is answered before the ordering check (@code `@anchor:cursor-put-samedata-noop`) |
| RESERVE | `SUCCESS`, `data` receives a pointer to the reserved space; on DUPSORT/REVERSEDUP/INTEGERDUP/DUPFIXED tables → `INCOMPATIBLE` (@code `@anchor:api-cursor-reserve-incompatible`; measured) |
| MULTIPLE | requires `MDBX_DUPFIXED` (otherwise `INCOMPATIBLE`); `data[1]` — the in/out counter; +RESERVE → `EINVAL`; a zero element size → `BAD_VALSIZE` (@code `@anchor:cursor-check-multiple-flags`); an empty batch → `SUCCESS`, nothing is written (@code `@anchor:cursor-put-multiple-zero-len-success`) — without `MDBX_CURRENT`: with it the current values are deleted before that answer (@code `@anchor:cursor-put-multiple-del-then-insert`); with CURRENT requires a subcur → `EINVAL` (@code `@anchor:cursor-put-multiple-leg`) |
| ALLDUPS without CURRENT | legal: on a match — a single value in a plain node equal to the put value writes nothing, and answers `MDBX_KEYEXIST` with `MDBX_NODUPDATA` (not with `MDBX_MULTIPLE`: the batch is written, its first element equal to the old value or not); any other state of the key — other values, or one value left in a sub-page or a sub-tree by a delete (@code `@anchor:cursor-del-nested-tree-update`) — is replaced: the key's node is deleted with all its values, the key is sought again and the new value is inserted at the slot the seek gives (L-9), and `MDBX_NODUPDATA` answers `SUCCESS` there as well — nothing is left to conflict with; with `MDBX_APPENDDUP` the ordering check does not apply, the value set is replaced, an equal single value of a plain node writes nothing; with `MDBX_APPEND` the key must be the last of the table, as without `MDBX_ALLDUPS`: a key before the last is refused with `EKEYMISMATCH` before anything is deleted; on a plain table it works as an upsert-replace (@code `@anchor:cursor-put-append-block` for the append, `@anchor:cursor-put-alldups-replace-values` for the branch; the `alldups-single-value-gh0688` unit pins every case of this row) |
| an insert with a page split | the position on the inserted record (on the sister or with new ancestors — L-7) |
| `key/data == NULL`, unknown flag bits | `EINVAL` (@code `@anchor:api-cursor-put-args-validation`) |
| a key length outside `lmin..lmax` | `BAD_VALSIZE` unconditionally (unlike seek; @code `@anchor:cursor-put-checklen-key-size`) |
| an error | `MDBX_TXN_ERROR`; the final state depends on the failure point (outside the perimeter, §1; @code `@anchor:cursor-put-nested-hive-problem`) |

### 5.13 `mdbx_cursor_del` — post-states

| Situation | Outcome |
|---|---|
| deleting a record that has a successor | `SUCCESS`, `D` (L-3, L-5); the position is physically on the next record |
| deleting the last record of a plain table | `SUCCESS`, `Xb` — past the end, PREV returns the former last one (L-6; measured) |
| deleting the last **key** of a DUPSORT table with a multi-value on the new last one | `SUCCESS`; the state **`Xv`** in every choreography of the deletion — for the cursor on the key itself and for the foreign cursors (the one standing on the key and the one past the end; all three measured, one signature: GET_CURRENT=`ENODATA`, GCK=the new last key): `cursor_sibling_right` seats the outer half on the new last record, `inner_gone` resets the inner; PREV restores the values (after `cursor_sibling_right`+`inner_gone`, @code `@anchor:cursor-del-inner-past-end`) |
| deleting the only record of a page → merge/rebalance | as above after the L-7 corrections; `D` or `Xb` |
| a delete that emptied the table | `SUCCESS`, poor (the `D0` class); every cursor of the table poor+`z_after_delete` (L-7) |
| DUPSORT: deleting a value of a multi-value | `R` on the next value; the cursors to the right get an inner `ki−1` |
| DUPSORT: deleting the last value of a key | `Vt` (`z_inner_tail_deleted`); a repeated del — a `SUCCESS` no-op; GET_CURRENT moves on to the next key |
| DUPSORT: `ALLDUPS` | as deleting the whole key |
| a non-filled cursor | `ENODATA`; from eof-hard — one forward-step attempt, then `ENODATA` (@code `@anchor:cursor-del-not-filled-enodata`) |
| the Vt state | a `SUCCESS` no-op |

### 5.14 Mass operations and "positioned"

Two different predicates (§2): the mass operations' checks are not the same
— the cells below distinguish "a stack exists" (`is_pointed`) and "the
position is valid" (`is_filled`).

| Operation | The check | From H/Xa/Xb (a stack exists) | From N/P (no stack) | Start |
|---|---|---|---|---|
| `get_batch` | `is_eof` → `NOTFOUND`/`ENODATA` | `NOTFOUND` (every eof variant) | `ENODATA` | **from the current record inclusive** (@code `@anchor:api-cursor-get-batch-eof`); `D` — from the next one; the end of the table → `MDBX_RESULT_TRUE`; only `NEXT`/`FIRST`; non-DUPSORT only |
| `scroll` | `is_pointed` only (`ENODATA`) | **passes** — runs from the stale `ki` | `ENODATA` | `scroll(amount)` |
| `delete_range` | both endpoints act on the record `MDBX_GET_CURRENT` answers from the table (§5.15, `ENODATA`); a refused cut consumes neither | `ENODATA` (`H`, past-tail `Xa` — after any search path past the end, the anchor and the tree alike); the readable states (`Xb` on the last record, `D`, eof-soft) are canonicalized onto the `GET_CURRENT` record | `ENODATA` | a cursor pair |
| `bunch_delete` | by the record of the action (§5.15): `DELETE_CURRENT_VALUE`/`MULTIVAL_ALL` are the plain delete, unadmitted; `*_CURRENT_MULTIVAL_*` need a value of the key under the cursor; `*_BEFORE/AFTER_*` act on the `GET_CURRENT` record of the table; `DELETE_WHOLE` is always available (`[#503](https://github.com/Mithril-mine/libmdbx-devel/issues/503)`) | `ENODATA` (`H`, past-tail `Xa`, the DUPSORT tail: always for the actions on the key, without a following record for the actions on the table); the readable states are canonicalized — the actions run from the `GET_CURRENT` record | `ENODATA` | see 5.15 |
| `estimate_move/distance` | `is_pointed` | passes (a clone) | `ENODATA` | a cursor clone |

### 5.15 `mdbx_cursor_bunch_delete` — 11 actions

Preconditions: an RW transaction; `action>DELETE_WHOLE` → `EINVAL`; the output
`number_of_affected` is zeroed at the entry. The **admission** of an action
follows the record the action acts on (@code `api-cursor.c:mdbx_cursor_bunch_delete`;
[#503](https://github.com/Mithril-mine/libmdbx-devel/issues/503),
[#670](https://github.com/Mithril-mine/libmdbx-devel/issues/670)):

- `DELETE_CURRENT_VALUE` and `DELETE_CURRENT_MULTIVAL_ALL` are the plain
  delete: they reach `cursor_del()` unadmitted and answer every state as
  `mdbx_cursor_del()` does with `MDBX_CURRENT` or `MDBX_ALLDUPS` — with the
  position on the next record after a delete (`D`), with the legal no-op of a
  repeated delete at the tail of a dupset (`Vt`), with `MDBX_ENODATA` from the
  eof state the delete of a last record leaves (`Xb`, `Xv`) and from a hollow,
  poor or fresh cursor;
- the four `*_CURRENT_MULTIVAL_BEFORE/AFTER_*` act on a value of **the key
  under the cursor** (`cut_position_current()` with `of_a_key`): a readable deferred state
  inside the key is consumed onto the `GET_CURRENT` record, as described
  below; when the tail of the values of the key was consumed by a delete
  (`Vt`), the action is **refused with `MDBX_ENODATA` before any deletion** —
  the key keeps its earlier values, while `MDBX_GET_CURRENT` would answer a
  record of the next key;
- the four `*_BEFORE/AFTER_*` and both endpoints of
  `mdbx_cursor_delete_range()` act on **the record of the table that
  `MDBX_GET_CURRENT` answers** (`cut_position_current()`): a state without
  such a record — poor/fresh (no stack), hollow after a failed exact seek,
  past the tail `Xa` (`ki == numkeys` with eof flags after a miss past the
  end — any search path, the anchor and the tree alike), the DUPSORT tail
  without a following record — **is refused
  with `MDBX_ENODATA` before any deletion**; a readable state (`D`/
  `z_after_delete`, eof-soft `E`, past the tail `Xb` on the last record, the
  tail with a following record) **is canonicalized**: the cursor lands filled
  plain on the `GET_CURRENT` record, and the actions run from it (in
  particular, `*_EXCLUDING` excludes exactly the `GET_CURRENT` record);
- `DELETE_WHOLE` needs no record.

A refused cut changes no state of the cursor: the next operation answers from
it as if the cut had not been called. The admission of an endpoint of
`mdbx_cursor_delete_range()` moves a cursor in a deferred state, so both
endpoints are tried on clones first and consumed only when both have a record
(L-5). Hence the `cutoff_storey` / `tree_diff_level` asserts (filled plain
cursors on both sides) are unreachable from the public API. An error returned
after the cut has deleted at least one record marks the transaction
`MDBX_TXN_ERROR`; an error returned before the first deletion leaves the
transaction as the failing step leaves it. One comparison of the count of the
table tells the two apart, on the exit of `tree_cutoff_range()` and of
`mdbx_cursor_bunch_delete()`: the count follows every deletion of the cut
before an error can return — the property `INV-CUT-COUNT` of
[libmdbx-invariants.md](libmdbx-invariants.md) §7.4, with its sites and its
proof. Hence `number_of_affected` after an error is the number of the records
removed, with two exceptions: a cut of the whole tree, whose count is reset
only once the purge completes, and a failure while a leaf of a range is
retired, where `tree_cutoff_twig()` lowers the count of the leaf before the
page leaves the tree, and a failure after that lowering needs no corrupted
page: the lack of memory while the page is added to the retired list
(`pnl_append_span()`) or to the list of the pages for reuse
(`pnl_insert_span()`), or the overflow of the cursor's stack
(`MDBX_CURSOR_FULL` from `cursor_push()`, which marks the transaction
itself); the other failures there are marked by `cutoff_zikkurat()`. The
marking the other steps do on their own errors is
unchanged: `cursor_del()` marks at its `fail:` label, `tbl_purge()` and
`cutoff_zikkurat()` on any of their errors, before their own first deletion
included. On a plain table the engine acts on the record as the only value
of its key; `mdbx.h` does not say whether it must (an open question of the
owner), and the matrices pin what it does. The range actions
(`*_BEFORE/AFTER_*`)
work as an "axe" (`tree_cutoff_range`) — they cut out whole pages. Two
matrices prove it ([#670](https://github.com/Mithril-mine/libmdbx-devel/issues/670)):
`cut-txn-error` (all the 11 actions and all the 7 forms of
`mdbx_cursor_delete_range()` failing after the first deletion) and
`cut_state_matrix` of `delete-range-contracts` (every action and every form
of the range from every state of a cursor: the return code,
`number_of_affected`, the records left, the count of the table, the commit;
the two record deletes against `mdbx_cursor_del()` on a twin table, a refused
cut followed by the plain delete on the subject and on the twin).

The measured matrix (plain and dup, 197 scenarios; honest affected counts):

| Action | From the current record | On the first | On the last |
|---|---|---|---|
| `DELETE_CURRENT_VALUE` | `SUCCESS`, `D` (or `Xb` if it was the last); affected=1 | — | `Xb` |
| `MULTIVAL_BEFORE_EXCLUDING` | the values to the left in the dupset: `SUCCESS` (0 = nothing), the position `R.Vs`-start of the dupset | affected=0 | — |
| `MULTIVAL_BEFORE_INCLUDING` | including the current value: `SUCCESS`, a `D.V1`-class on the next value/key | affected=1 → `D` | — |
| `MULTIVAL_AFTER_INCLUDING` / `_AFTER_EXCLUDING` | the dupset tail from the current one (inclusive/exclusive): `SUCCESS`, the position on the tail → the `Xb` class if the dupset was the last | — | affected=1 / 0 (eof-soft: the cursor stays on its value) |
| `MULTIVAL_ALL` | the whole dupset of the current key: `SUCCESS`, the `D` class (the next key) | — | the `Xb`/`Xv` class |
| `DELETE_BEFORE_EXCLUDING` / `_INCLUDING` | everything before the current one (excluding/including it): `SUCCESS`, affected=n; excluding keeps `R` in place, including → `D`; an emptied table → `P-or-H` | — | — |
| `DELETE_AFTER_INCLUDING` / `_AFTER_EXCLUDING` | everything from the current one (inclusive/exclusive): `SUCCESS`, `Xb` on the new last; an INCLUDING emptied table → `P-or-H` | — | affected=1 / 0 (eof-soft: the cursor stays on the record) |
| `DELETE_WHOLE` | the whole table: `SUCCESS`; **every cursor of the table poor** (`N` stays `N` — the fresh bit survives, L-7/L-5 canonicalization) | — | — |

`AFTER_EXCLUDING` with nothing after the current record — affected=0 —
leaves the cursor on that record in the `E` class, as a failed `MDBX_NEXT`
does. The input state is canonicalized by the admission, then the step of
the action (`outer_next`, `MDBX_NEXT_DUP` or `MDBX_NEXT`) fails and leaves
`z_eof_hard`, which the action clears (`eof_hard_clear()`, as
`cursor_ops()` does after every failed next-op). Left in place, the mark
made `PREV` answer the current record again and `mdbx_cursor_del()` refuse
with `MDBX_ENODATA`: for a cursor without the eof-soft mark always, and for
one reached by `MDBX_LAST` / `MDBX_LAST_DUP` since the admission consumes
that mark (@code `api-cursor.c:mdbx_cursor_bunch_delete`;
`nothing_after_keeps_cursor_usable` of `delete-range-contracts`; the
`bunch` golden 198/26dc6c7efd990079; [#814](https://github.com/Mithril-mine/libmdbx-devel/issues/814)).

### 5.16 `mdbx_cursor_scan`, `mdbx_cursor_scan_from`

- The start: positioning per 5.9–5.11 (`start_op`/`from_op`); `scan_from`
  does not normalize the state after the from-operation — the cursor stays
  in that operation's own end state (e.g. a UB miss that stops on the last
  record → `Xb`; a SET_KEY miss
  → `H`); with `value==NULL` a service GET_CURRENT fetch runs (SCF-3).
- The "axe" moves call `outer_next/prev` directly and clear the eof state of
  a failed next-op as `cursor_ops()` does (`api-cursor.c:scan_continue`;
  [#707](https://github.com/Mithril-mine/libmdbx-devel/issues/707)) — a scan
  exhaustion leaves **`E`**, as a user `NEXT` loop does (the scan is not a
  phase of the measurement unit; the state is pinned by the scenario of
  issue 707 in `dupsort_seek_value_gh0378`).
- The predicate return code: any code ≠ `RESULT_FALSE` stops the scan and
  is returned unchanged (@code `@anchor:api-cursor-scan-predicate-return`).
- The SCAN outcome: `RESULT_TRUE` (found), `RESULT_FALSE` (not found/end),
  otherwise — a positioning error code or the user's one.

### 5.17 `mdbx_cursor_distribute`

- `is_pointed` begin/last → otherwise `ENODATA`; the leftover cursors
  (processed ≥ amount) → poor (`be_poor`, `RESULT_TRUE`) (@code
  `@anchor:cursor-distribute-poor-behind`).
- A `last` that is part of the array is cloned — the caller's cursor state
  survives; `begin` is only a copy source.
- `EINVAL`: both first+last NULL; `!array || size<1`; a NULL array item;
  different DBI/txn; no free cursor besides begin/end.

### 5.18 Lifecycle corners

| Case | Outcome | |
|---|---|---|
| `copy` from an unbound (`U`) | `EINVAL` (@code `@anchor:cursor-check-signature-badsign`; measured) | |
| an unknown op in `get` | `EINVAL` (@code `@anchor:cursor-ops-default-unhandled`) | |
| a cursor on FREE_DBI (GC) | binding is allowed in a read transaction (reading works — measured); in a write/nested one — `EACCESS` on bind; `put` in any read → `EACCESS`; `mdbx_put` on FREE_DBI → `BAD_DBI`; `drop(FREE_DBI)` → `EACCESS` (@code `@anchor:cursor-rebind-free-dbi-eaccess`) | |
| `release_all_cursors_ex(unbind=true)` | every cursor of the txn and parents → drown+`ready4dispose` (reusable), counted; `unbind=false` — the memory freed (@code `mdbx_txn_release_all_cursors_ex()`) | |
| a failed child commit | the cursors are restored from the shadows — as an abort (L-8; @code `@anchor:cursor-setup-nested-restore-shadow`) | |
| bind/renew/copy of a parent cursor while an active child uses it | `EINVAL` ("cursor is used by nested"; refused in `cursor_rebind`/`unbind` — @code `@anchor:cursor-rebind-backup-einval`, `@anchor:api-cursor-unbind-backup-todo-einval`; the contract LC-9/LC-17/LC-29) | |
| `drop(del=true)` | the table handle is closed by the caller; the table's cursors → poor (see the "drop of a table" row, @code `@anchor:table-purge-dbi-cursors-poor`), the handles are the caller's job (OUT-21) | |
| OUSTED/park (read) | park — the cursors untouched; auto-unpark — the positions kept; OUSTED → a txn reset, the cursors → `U` (@code `@anchor:txn-ro-unpark-ousted-reset`) | |
| `drop` of a table | every cursor of the table → poor; **fresh (`N`) stays fresh** (`z_fresh` survives `be_poor`) and still degenerates to FIRST/LAST (@code `@anchor:table-purge-dbi-cursors-poor`) | |
| `defrag` in the same transaction | every cursor of the table → poor (in the same txn; not `U` — @code `@anchor:defrag-cycle-tables-poor`) | |

### 5.19 `get_batch` / `scan` / the rest — the outcome summary

The per-«pre-state × family» outcome summary — in the measured log; the
key differences from `get`: `get_batch` tells H (`NOTFOUND`) from N/P
(`ENODATA`) by the eof check, a `scan` stops in `Xb`, the `scroll` moves
run from a stale position.

## 6. Tracking during structural events

All adjustments are inline loops over the `txn->cursors[dbi]` list, filtered
by `is_related` (`base->top <= scan->top && base != scan`); for a couple,
the outer or the inner half is processed. Clone cursors register in the
list temporarily and must unregister on every exit (INV-CC4/CC5).

| Event | The adjustment rule for a foreign cursor | Anchor |
|---|---|---|
| a root split | the whole stack (over `top+stash`) is shifted up; `ki[0]` → the boolean "the child is right of the point" (0/1); `top+=1` — measured (mc-2: depth 2→3, the position kept) | `page-split.c:page_split` |
| a leaf/branch split | a cursor on the split page with `ki>=the split point` moves to the sister (`ki−=n`), the ancestors are copied from the clone; `ki ≥` the insertion point — `ki+1` (a replace-insert does not move); at the parent level `ki+1` right of the new entry | the same |
| a merge (a page vanishes) | a cursor on the vanishing page: the page = the destination, `ki+=dst_nkeys`, the parent slot = the merge cursor's slot; right of the merge point in the same parent: `ki[top−1]−=1` | `tree-ops.c:page_merge` |
| an empty root | every cursor of the table: poor + `z_after_delete`; the tree is zeroed | `tree-ops.c:tree_rebalance` |
| a root collapse | the stack down one level over `top+stash`, `top−=1`, `top<0` → poor | the same |
| a borrow/node_move | a cursor standing exactly on the moved node is relocated (`pg`=the destination, `ki`=the destination slot, the parent `ki` ±1); right of the moved node on the source page — `ki−1`; right of the insertion point on the destination page — `ki+1` | `tree-ops.c:node_move` |
| put: a DUPSORT sub-page grows | the cursors pushed past the sub-page tail: the single eof state + `z_after_delete` (L-6) | `cursor-mut.c` |
| del: a DUPSORT sub-page shrinks | those past the tail: the single eof state + `z_after_delete`; the inner ones past the tail: `z_inner|z_eof_soft|z_eof_hard|z_inner_tail_deleted` | `cursor-mut.c` |
| a cutout (bunch/delete_range) | the survivors right of the cut: the L-6 canonicalization (a ki shift, sibling_right); those inside the range: the `D` class at the boundary | `tree-cutoff.c` |

## 7. Lifecycle and nested transactions

- `create` → `U`; `bind`/`open` → registration in `txn->cursors[dbi]`,
  state `N` (`z_fresh_mark`); a repeated `bind` into the same txn+DBI pair
  is a no-op.
- `reset` → `N`; `unbind` → unlink from the list + poor, `ready4dispose`
  (the DBI is remembered for `renew`); `close`/`close2` — unbind and
  freeing; closing inside a nested transaction is deferred (`wait4eot`).
- The end of a transaction: every DBI's cursor list is drained; each cursor
  gets `drown` + `ready4dispose` (L-8). The object memory is freed only by
  `close*` or `mdbx_txn_release_all_cursors_ex`.
- A nested transaction: the shadow snapshot is taken lazily — at the first
  touch of the DBI (`dbi_check`) — and copies all the fields of the outer
  and inner cursors; the live cursor switches to the nested transaction
  (the parent cursor transparently works in the child — measured mc-11/12; the
  wording of `mdbx.h` was brought into line,
  [#671](https://github.com/Mithril-mine/libmdbx-devel/issues/671)). The
  child's commit: the position is kept, the binding returns from the
  shadow. The abort **and a failed commit** (`MDBX_TXN_ERROR`):
  `*cursor = *shadow` — a full restoration (@code
  `@anchor:cursor-setup-nested-restore-shadow`). Cursors bound only to the parent and untouched
  by the child get no shadow.
- Read transactions: a cursor is reused by `mdbx_cursor_renew` after
  `mdbx_txn_reset`; park/auto-unpark — the positions kept; OUSTED → a
  reset, the cursors → `U` (§5.18).

## 8. The contract (brief rules for the user)

1. The cursor state is always expressed by the probe set; the admissibility
   of an operation follows from the state's zone (L-1), not from history.
2. A failed positioning never damages the cursor: an exact miss leaves a
   warm hollow, a search miss past the end leaves the single unreadable eof
   slot `Xa` (any search path past the end; the raw-step exceptions are
   5.8/5.9); a backward move from beyond the end
   is always possible (L-2).
3. A relative move is one step; after a delete the first move is swallowed;
   `NOTFOUND` after a delete means "no more records", `ENODATA` means
   "there was no position" (L-3).
4. DUPSORT: the values are the second level of movement; `*_DUP` stops at
   the dupset boundary; `NODUP` ignores the values (L-4).
5. Mutations never move foreign positions — at most they mark them
   (`after_delete`, `ki±1`) and canonicalize the past-the-tail (L-5, L-6);
   the mass deletes too.
6. Structural rebuilds (split/merge/rebalance) are transparent: a cursor
   position keeps pointing at the same record (L-7).
7. A cursor outlives a transaction: after its end it is unbound and poor,
   fit for `renew`/`bind`; inside a nested one — the commit carries the
   position over, the abort (and a failed commit) rolls it back (L-8).
8. Every operation returns an exact code: `SUCCESS`/`NOTFOUND`/`ENODATA`/
   `RESULT_TRUE`/`EINVAL`/`INCOMPATIBLE`/`EKEYMISMATCH`/`KEYEXIST`/
   `BAD_VALSIZE` — the semantics of each is pinned by the tables of
   section 5.

## 9. Verification

- **Measurement**: `ctest -R '^mechanics-measure$'` writes the `CM|` lines
  to the `mechanics-measure.log` file in the test's working directory (the
  ctest entry names the record after the unit through `MDBX_TST_UNIT_NAME`;
  a direct run of the binary names it after the executable). The
  file holds the phases of the «operation × pre-state × argument →
  outcome/state» matrix (23,862 lines by the golden digests: get 23,362,
  put_del 250, mc 23, bunch 198, put_flags_lifecycle 29), the 9 setup
  header lines and one `put_del` note - 23,872 lines on a green run (5
  phases, 0 unmatched states); stdout carries only the `CM|golden` lines
  (line-by-line output through the captured stdout was measured at ~1 ms
  per line on some runner fleets). The file survives the run; a red cell
  collects it into the `cell-failure` artifact. The tables of section 5 are
  checked against this log; the statements marked "@code" are verified
  against the source with anchors.
- **Coverage honesty**: the tables §5.1–5.13, §5.15 and the mc/bunch parts
  of §6 are "measured" (the golden digests); §5.16 (scan), parts of §5.14
  and §5.18 are "@code" (the harness does not generate those paths; a scan
  phase is a candidate for the harness extension). The regression contract
  is implemented by the per-phase golden digests asserted inline at the end
  of each phase TEST: any behaviour change breaks a phase digest until the
  doc is updated.
- **Test derivation**: every row of the tables is a test postcondition: a
  pre-state recipe (as in the harness) → the operation → an assert on
  `(rc, ret, the probe set)`. The scenario generator: enumerate the table
  rows over the state vertices (stateful model-based testing).
- **Re-implementation**: sections 2–3 define the structure and the laws;
  sections 5–6 define the behaviour sufficient for an independent
  implementation; the code serves only as anchors.
- The rules R1–R5 ([libmdbx-invariants.md](libmdbx-invariants.md) §5) and
  PAIR-N6/N7, INV-CC4/CC5 (§7) remain in force; any change to a table of
  this document requires re-running the measurer and updating the log in
  the same PR.

## 10. Open questions ("ask") and historical divergences

Every question is a discovered defect/mismatch, filed as a separate issue: [#674](https://github.com/Mithril-mine/libmdbx-devel/issues/674) (the R3 tension of a GBR/TO_KEY_EQUAL miss). A search miss past the end is collapsed to one slot ([#689](https://github.com/Mithril-mine/libmdbx-devel/issues/689)); the [#669](https://github.com/Mithril-mine/libmdbx-devel/issues/669) question of the number of the past-end states is resolved keeping `Xb`/`Xv`: the search misses past the end — the single unreadable `Xa`, the readable `Xb`/`Xv` remain to the raw steps and deletions (see 4, 5.5, 5.9 and 5.13). The [#674](https://github.com/Mithril-mine/libmdbx-devel/issues/674) tension is resolved: `TO_KEY_EQUAL` — the keep verdict with the cursor's fate written into the `mdbx.h` contract, the GBR miss on a single key is collapsed to `H` (the verdict's record — the family table above, `@anchor:cursor-both-family-tables-en`, and the invariants' lemma `cursor-seek-exact-miss-hollow`). The section is last on purpose: when a question is resolved its row is removed without renumbering the other sections.

| ID | Question | The fact at the current pin | The owner's verdict |
|---|---|---|---|
| closed (A4-NOOVERWRITE) | "KEYEXIST vs EKEYMISMATCH" for NOOVERWRITE | does not reproduce: NOOVERWRITE → `KEYEXIST` with `data`=the old value — confirms the contract's PUT-4 (@code+measured) | — |
