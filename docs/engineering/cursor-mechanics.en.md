# libmdbx cursor mechanics — states, laws, transition tables

> English translation of the canonical document
> [cursor-mechanics.md](cursor-mechanics.md) (Russian); both are updated in
> the same PR — the Russian text is authoritative. Statement format:
> «law → derivation» (marked "by L-N"), «measured by CM-…» (the
> `mechanics-measure` harness) or «@code» (verified against the source with
> a `file:function` anchor). Sources pin: the anchors were verified on
> master `4219fa63`; the cursor files `src/cursor*` have not changed since
> `8ee9b26d` — valid (re-checked at every revision). Related: positioning rules R1–R5 and
> invariants PAIR-N6/N7, INV-CC4/CC5 —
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
> (bunch_delete).

## 1. Method

- **Probe set** (all observable state is expressed through it): `eof`,
  `on_first`, `on_last`, `on_first_dup`, `on_last_dup`, `GET_CURRENT`
  (with data and with `data==NULL` — the separate GCK probe), `NEXT`,
  `PREV` — each on a `mdbx_cursor_copy()` copy so the probes never move
  the cursor under observation.
- **Provenance of statements**: «by L-N» — derived from a law of section 3;
  «measured by CM-…» — confirmed by `tests/ut/cursor/mechanics-measure.c++`
  (the `CM|` lines): 22,431 lines, of which 22,398 in five golden phases
  (the line count + the digest of masked lines are pinned in the harness —
  any behaviour change breaks the golden test): get 21,898, put_del 250,
  mc 23, bunch 198, put_flags_lifecycle 29; the rest are service lines
  (env/tables/start recipes/phase totals). Every `CM|` line passes through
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
not from separate checks. NB: the comment in the header of
`src/cursor.h:37-43` ("filled — without `z_eof_soft`") contradicts its own
`is_filled = flags < z_eof_hard` predicate ([#677](https://github.com/Mithril-mine/libmdbx-devel/issues/677)) — trust the predicate.

**L-2 — EOF is logical, the position is physical.** eof-states do not erase
the position: `z_eof_soft` — physically on the last record; `z_eof_hard` —
physically past it (`ki==numkeys`) or on it. A backward move from hard
re-enters the last record; a forward move from eof returns `MDBX_NOTFOUND`
without moving. After every **user** forward move `z_eof_hard` is cleared
when `ki` is inside the page (`eof_hard_clear`,
`cursor-seek.c:cursor_ops`). **Exception**: the service inner steps — the
"axe" moves of `scan`/`scan_from` (`api-cursor.c:scan_continue`) and the
`SET_UPPERBOUND` fixup (`cursor-seek.c:cursor_ops`) — run a raw
`cursor_step` without `eof_hard_clear`, so their exhaustion lands in `Xb`,
not `E` (measured, @code).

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
@code `cursor-setup.c:255-261`).

## 4. States observable through the API

States are defined by their **probe signature** (section 1) — that is their
only API-visible definition; the internal encoding is given for the
implementer.

| Code | Probe signature | Internally | Arises |
|---|---|---|---|
| `U` | every probe refuses: `mdbx_cursor_copy` → `EINVAL`, operations → `EINVAL` | unbound (`ready4dispose`) | `create` before bind; **after a transaction end** (kept); after an OUSTED reset — indistinguishable by probes (harmonized with the contract) |
| `N` | `eof=T`, GC=`ENODATA`, NEXT and PREV are records | `z_fresh` | create/bind/reset |
| `P` | `eof=T`, all three `ENODATA`, first=last=T | poor | after emptying a tree / drop / defrag / errors; on a one-page tree indistinguishable from H by probes (`P-or-H`) |
| `H` | `eof=T`, GC=`ENODATA`, NEXT=`ENODATA` | `z_hollow`, warm stack | a miss of the exact search (SET/SET_KEY/GET_BOTH) |
| `R` | `eof=F`, GC=a record | plain/edge | successful positioning |
| `E` | `eof=T`, GC=a record, NEXT=`NOTFOUND`, PREV≠GC | `z_eof_soft` | a user forward move from the last record (`eof_hard_clear` fired) |
| `Xa` | `eof=T`, GC=`NOTFOUND`, GCK=`NOTFOUND`, NEXT=`NOTFOUND`, PREV=a record | `z_eof_soft|z_eof_hard`, `ki==numkeys` | a miss **from a rightmost-leaf anchor** (the fast path `cursor-seek.c:95-117`) |
| `Xb` | `eof=T`, GC=a record (the last one), GCK=a record, NEXT=`NOTFOUND`, PREV==GC | the same flags, `ki==numkeys−1` | a miss via the tree+sibling_right (no anchor / another leaf), a service UB/scan step, deleting the last record |
| `Xv` | `eof=T`, GC=`ENODATA`, NEXT=`NOTFOUND`, PREV=a record, `on_*_dup=T` | like `Xb` + the inner reset (`inner_gone`) | a past-end miss on a DUPSORT couple via an inner-resetting path (from N/P; deleting the last key) |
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
`Xb`/`Xv` (both return the last key, @code `cursor-seek.c:299-304`);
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
| `Xa` | `MDBX_NOTFOUND` — `ki==numkeys` (@code `cursor-seek.c:287-288`) |
| `Xb` | a record (the last one) — `ki==numkeys−1` is readable |
| `Xv` | `MDBX_ENODATA` — the inner is reset (@code `:308-314`) |
| `Vx`/`Vt` | `MDBX_NOTFOUND` — the position is past the value tail; from `Vt`/`D` on the last value GET_CURRENT advances to the next record (the L-3 swallow) |
| `data==NULL` | the key is returned without a value: from `Xb` — the last key with `SUCCESS`; from `Xa` — `NOTFOUND`; from `H` — `ENODATA` (@code `:299-304`) |

### 5.2 Absolute search: `SET`, `SET_KEY`, `SET_RANGE`

| Situation | Outcome | |
|---|---|---|
| key found | `MDBX_SUCCESS`, state `R` (±V*: on the first/given value) | L-2 |
| exact miss (no such key, a greater one exists) | `SET`/`SET_KEY`: `NOTFOUND`, `H`; `SET_RANGE`: positioned on the greater one, `SUCCESS` | L-2/L-6 |
| miss past the end, **a rightmost-leaf anchor** | `SET`/`SET_KEY`: `NOTFOUND`, `H`; `SET_RANGE`/LB/UB: `NOTFOUND`, **`Xa`** (the fast path `ki==numkeys`, @code `cursor-seek.c:95-117`) | L-2, L-6 |
| miss past the end, **no anchor or another-leaf anchor** | `SET`/`SET_KEY`: `NOTFOUND`, `H`; `SET_RANGE`/LB/UB: `NOTFOUND`, **`Xb`** (tree+sibling_right, `ki==numkeys−1`, @code `:150-154` + `cursor-nav.c:cursor_sibling_right`); on DUPSORT with an inner reset — **`Xv`** | L-2, L-6 |
| empty table | `NOTFOUND`; **the state unchanged** (`N` stays `N`, `D0` stays `D0` — measured; other poor — poor) | L-1 |
| `key==NULL` | `MDBX_EINVAL`, the state unchanged | L-1 |
| `key>maxkey`, a variable-length-key table | the key is searched as absent → the "miss" outcomes above (`NOTFOUND`+H/Xa/Xb; measured, @code `cogs.h:check_key` — `BAD_VALSIZE` only when `lmin==lmax`) | L-1 |
| `key>maxkey`, fixed-size keys (`INTEGERKEY`) | `MDBX_BAD_VALSIZE` (@code `cogs.h:check_key`) | L-1 |

### 5.3 `GET_BOTH`, `GET_BOTH_RANGE` (DUPSORT only)

| Situation | Outcome |
|---|---|
| the pair found | `SUCCESS`, `R` on the given value (GBR — on the first ≥ the given one; @code `cursor-seek.c:219-256`) |
| the key exists, the value does not (GBR) | `SUCCESS` on the first > the given one, or `NOTFOUND` (past the dupset tail) |
| a multi key, the pair/value not found | `NOTFOUND`, `H` |
| a single key, the value not found (GBR) | `NOTFOUND`, `H` (measured; the contract GBR-4/5 wording "no state is set" does not reproduce at the current pin) |
| the pair/key not found (GB) | `NOTFOUND`, `H` |
| a non-DUPSORT table | `MDBX_INCOMPATIBLE` (@code `cursor-seek.c:329-332`) |
| `data==NULL` | `EINVAL` (@code `cursor-seek.c:327-329`) |
| `data>lmax` of a value (GBR) | `MDBX_BAD_VALSIZE` (@code `cursor-seek.c:221-224`) |

### 5.4 `FIRST`, `LAST`

| Situation | Outcome |
|---|---|
| empty table | `NOTFOUND`, poor (L-1; @code `tree-search.c:44-49`) |
| otherwise | `SUCCESS`, `R`·first/last value; `LAST` leaves the readable-eof mark (`E` — bring with eof, L-2; @code `cursor-nav.c:cursor_brim`); every pre-state is overwritten |
| `E`+`LAST` | stays `E` |

### 5.5 Relative: `NEXT`, `NEXT_DUP`, `NEXT_NODUP`, `PREV`, `PREV_DUP`, `PREV_NODUP`

| Pre-state | Forward (NEXT*) | Backward (PREV*) |
|---|---|---|
| `N` (`z_fresh`) | degenerates to FIRST (L-3); `NEXT_DUP` degenerates too (measured) | degenerates to LAST (L-3); `PREV_DUP` — the same |
| `P`/`H` without `z_after_delete` | `ENODATA` (L-3) | `ENODATA` (L-3) |
| `D` (a position exists, `z_after_delete`) | `SUCCESS` — returns the physically-next record (the L-3 swallow; `mdbx.h:6846-6849`) | a move backward from the position |
| `D0` (poor+after_delete) | `NOTFOUND` (the swallow on poor, L-3) | `NOTFOUND` |
| `E`/`Xa`/`Xb`/`Xv` (eof) | `NOTFOUND` without moving (L-2) | `E`/`Xb`/`Xv`: PREV → the second-to-last / the same record; `Xa`: re-entry into the last one (L-2) |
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
`NOTFOUND`; the state — by the anchor class and the path: **`Xa`** (a
rightmost-leaf anchor, the fast path) / **`Xb`** (no anchor, another leaf)
/ **`Xv`** (DUPSORT with an inner reset). The inner value search is skipped
when `data==NULL` (the LOWERBOUND semantics; otherwise it would be a
`BAD_VALSIZE`).

`SET_UPPERBOUND`: the first pair > the given one; found (not the last) →
`SUCCESS`, `R`. A match with the last record → `NOTFOUND` + **`Xb`**: the
UB fixup runs a raw `outer_next` without `eof_hard_clear` — the service
step is not equivalent to a user NEXT (the L-2 exception; @code
`cursor-seek.c:485-493` vs `:418-423`; measured: `hit_last` → `Xb`). A
**search past the end** (no pair > the given one at all) → `NOTFOUND` +
the seek state by the anchor class — `Xa`/`Xb`/`Xv` as in 5.2 (measured:
`miss_high` → `Xa`).

### 5.9 `TO_KEY_*` — doubtless positioning by key

Never an error on a missing key: the cursor lands on the nearest key
satisfying the bound; `NOTFOUND` — only when no key satisfies it at all.

| Bound | found==key | seek gave a greater one | seek NOTFOUND |
|---|---|---|---|
| LESSER_THAN | `PREV_NODUP` | `PREV_NODUP` | `PREV_NODUP` |
| LESSER_OR_EQUAL | stays | `PREV_NODUP` | `PREV_NODUP` |
| EQUAL | stays | `NOTFOUND`; the cursor **stays `R` on the greater key** (@code `cursor-seek.c:516-517`) | `NOTFOUND` |
| GREATER_OR_EQUAL | stays | stays (SUCCESS) | stays |
| GREATER_THAN | `NEXT_NODUP` | stays (`SUCCESS`) | stays |

On an **empty** table: `EQUAL`/`GREATER_OR_EQUAL`/`GREATER_THAN` →
`NOTFOUND` always; `LESSER_THAN`/`LESSER_OR_EQUAL` → `NOTFOUND` from `N`
(the degeneration), `ENODATA` from a stale poor (@code
`cursor-seek.c:514-517` + `cursor-nav.c:169-170`). An exact GREATER_THAN
hit on the last record → `NEXT_NODUP` past the end → `NOTFOUND` + `Xb` (a
raw step, the L-2 exception; @code `:512-513`); a seek miss past the end →
the seek state by the anchor class (measured: `miss_high` → `Xa`).

### 5.10 `TO_EXACT_KEY_VALUE_*` (DUPSORT; the key must match exactly)

The `SET_KEY` must hit exactly; then the inner value seek:

| Inner outcome | LESSER_THAN | LESSER_OR_EQUAL | EQUAL | GREATER_OR_EQUAL | GREATER_THAN |
|---|---|---|---|---|---|
| the exact value | `inner_prev` | stays | stays | stays | `inner_next` |
| inexact (a greater value exists) | `inner_prev` | `inner_prev` | `NOTFOUND`+Vx | stays | stays |
| past the dupset tail | `inner_prev` | `inner_prev` | `NOTFOUND`+Vx | `NOTFOUND`; the inner past-the-tail (ki per the miss path — `numkeys` or `numkeys−1`, @code `cursor-seek.c:538-556`) | `NOTFOUND`; the inner past-the-tail (the same) |

A lonely key (no dupset): a pure comparison of the current value without
movement. An `EQUAL` miss normalizes the inner cursor to the single
past-the-tail state: `ki==numkeys`, `z_eof_soft|z_eof_hard` (L-6).

### 5.11 `TO_PAIR_*` (DUPSORT; bounds over pairs)

`SET_RANGE` + the inner seek; the relative steps are `NEXT`/`PREV` (they
cross key boundaries):

| Inner outcome | *_LESSER_THAN | *_LESSER_OR_EQUAL | *_EQUAL | *_GREATER_OR_EQUAL | *_GREATER_THAN |
|---|---|---|---|---|---|
| the exact pair | `PREV` | stays | stays | stays | `NEXT` |
| inexact | `PREV` | `PREV` | `NOTFOUND`+Vx | `NEXT` | `NEXT` |
| NOTFOUND | `PREV` | `PREV` | `NOTFOUND`+Vx | `NEXT` | `NEXT` |

A lonely key: a value comparison, an `outer_prev/next` step when the bound
is not met. The EQUAL-miss normalization — as in 5.10 (L-6). The
past-end-miss cells — by the anchor class, as in 5.2 (`Xa`/`Xb`/`Xv`).

### 5.12 `mdbx_cursor_put` — post-states and flags

| Situation | Outcome |
|---|---|
| inserting a new key (UPSERT/NOOVERWRITE/APPEND) | `SUCCESS`, `R` on the inserted record; `z_after_delete` cleared; APPEND requires a key ≥ the current last one (a smaller one → `EKEYMISMATCH`), the position is prepared at `ki==numkeys` (L-6) |
| APPEND with a key **equal** to the last one | `SUCCESS`, an **in-place update** (@code `cursor-mut.c:131-143` — `cmp==0 → exact`; measured); the state `E` (the last record with a readable-eof mark) |
| a replace of the same size (CURRENT/UPSERT) | `SUCCESS`, the position kept (L-5: a replace does not move) |
| CURRENT with a different size / a DUPSORT value | a delete + an insert: as a delete, then as an insert (@code `cursor-mut.c:54-68`) |
| CURRENT not on a record | the code from GET_CURRENT: `Xb` → replaces the last record on a key match, otherwise `EKEYMISMATCH`; `Xa` → `NOTFOUND`; `N`/`P`/`H` → `ENODATA` (@code `cursor-mut.c:27-32`) |
| NOOVERWRITE on an existing key | `MDBX_KEYEXIST`, positioned on the existing record, `data` = the old value (@code `cursor-mut.c:157-161`; measured — the contract's "KEYEXIST vs EKEYMISMATCH" disagreement does not reproduce) |
| APPENDDUP with a value ≤ an existing single one | `EKEYMISMATCH` (@code `cursor-mut.c:397-401`) |
| RESERVE | `SUCCESS`, `data` receives a pointer to the reserved space; on DUPSORT/REVERSEDUP/INTEGERDUP/DUPFIXED tables → `INCOMPATIBLE` (@code `api-cursor.c:716-720`; measured) |
| MULTIPLE | requires `MDBX_DUPFIXED` (otherwise `INCOMPATIBLE`); `data[1]` — the in/out counter; +RESERVE → `EINVAL`; a zero element size → `BAD_VALSIZE` (@code `cursor-mut.c:843-850`); with CURRENT requires a subcur → `EINVAL` (@code `:34-36`) |
| ALLDUPS without CURRENT | legal: on a match — the whole dupset is deleted (`NOTFOUND` if positioned; `NO_ROOT` on an empty tree) and the single new value is inserted as the new dupset; on a plain table it works as an upsert-replace (measured) |
| an insert with a page split | the position on the inserted record (on the sister or with new ancestors — L-7) |
| `key/data == NULL`, unknown flag bits | `EINVAL` (@code `api-cursor.c:699-704`) |
| a key length outside `lmin..lmax` | `BAD_VALSIZE` unconditionally (unlike seek; @code `cursor-mut.c:862-863`) |
| an error | `MDBX_TXN_ERROR`; the final state depends on the failure point (outside the perimeter, §1; @code `cursor-mut.c:832-840`) |

### 5.13 `mdbx_cursor_del` — post-states

| Situation | Outcome |
|---|---|
| deleting a record that has a successor | `SUCCESS`, `D` (L-3, L-5); the position is physically on the next record |
| deleting the last record of a plain table | `SUCCESS`, `Xb` — past the end, PREV returns the former last one (L-6; measured) |
| deleting the last **key** of a DUPSORT table with a multi-value on the new last one | `SUCCESS`; a foreign cursor past the end: the state **`Xv`** (`cursor_sibling_right` seats the outer half on the new last record, `inner_gone` resets the inner → GET_CURRENT=`ENODATA`); PREV restores the values (after `cursor_sibling_right`+`inner_gone`, @code `cursor-mut.c:1111-1121`); at the current pin measured for a cursor on the key itself: `Xb.Vs` (alldups) / `R.Vn` (a delete below) — a historical divergence from the contract (Xv) — see §10 |
| deleting the only record of a page → merge/rebalance | as above after the L-7 corrections; `D` or `Xb` |
| a delete that emptied the table | `SUCCESS`, poor (the `D0` class); every cursor of the table poor+`z_after_delete` (L-7) |
| DUPSORT: deleting a value of a multi-value | `R` on the next value; the cursors to the right get an inner `ki−1` |
| DUPSORT: deleting the last value of a key | `Vt` (`z_inner_tail_deleted`); a repeated del — a `SUCCESS` no-op; GET_CURRENT moves on to the next key |
| DUPSORT: `ALLDUPS` | as deleting the whole key |
| a non-filled cursor | `ENODATA`; from eof-hard — one forward-step attempt, then `ENODATA` (@code `cursor-mut.c:925-930`) |
| the Vt state | a `SUCCESS` no-op |

### 5.14 Mass operations and "positioned"

Two different predicates (§2): the mass operations' checks are not the same
— the cells below distinguish "a stack exists" (`is_pointed`) and "the
position is valid" (`is_filled`).

| Operation | The check | From H/Xa/Xb (a stack exists) | From N/P (no stack) | Start |
|---|---|---|---|---|
| `get_batch` | `is_eof` → `NOTFOUND`/`ENODATA` | `NOTFOUND` (every eof variant) | `ENODATA` | **from the current record inclusive** (@code `api-cursor.c:615-626`); `D` — from the next one; the end of the table → `MDBX_RESULT_TRUE`; only `NEXT`/`FIRST`; non-DUPSORT only |
| `scroll` | `is_pointed` only (`ENODATA`) | **passes** — runs from the stale `ki` | `ENODATA` | `scroll(amount)` |
| `delete_range` | both endpoint cursors admitted to the "effective current record" (§5.15, `ENODATA`) | `ENODATA` (`H`, past-tail `Xa`); the readable states (`Xb` on the last record, `D`, eof-soft) are canonicalized onto the `GET_CURRENT` record | `ENODATA` | a cursor pair |
| `bunch_delete` | admitted to the "effective current record" (except `DELETE_WHOLE` → always available, `[#503](https://github.com/Mithril-mine/libmdbx-devel/issues/503)`) | `ENODATA` (`H`, past-tail `Xa`, the DUPSORT tail without a following record); the readable states (`Xb` on the last record, `D`, eof-soft, the tail with a following record) are canonicalized — the actions run from the `GET_CURRENT` record | `ENODATA` | see 5.15 |
| `estimate_move/distance` | `is_pointed` | passes (a clone) | `ENODATA` | a cursor clone |

### 5.15 `mdbx_cursor_bunch_delete` — 11 actions

Preconditions: an RW transaction; `action>DELETE_WHOLE` → `EINVAL`; the output
`number_of_affected` is zeroed at the entry. For every action except the
position-independent `DELETE_WHOLE` the **admission to the "effective current
record"** applies — the record `MDBX_GET_CURRENT` would return
(`cut_position_current()`, @code `api-cursor.c`; [#503](https://github.com/Mithril-mine/libmdbx-devel/issues/503), [#670](https://github.com/Mithril-mine/libmdbx-devel/issues/670)):

- a state without such a record — poor/fresh (no stack), hollow after a
  failed exact seek, past the tail `Xa` (`ki == numkeys` with eof flags
  after a miss anchored on the right leaf), the DUPSORT tail of deleted
  multivalues without a following record — **is refused with `MDBX_ENODATA`
  before any change**;
- a readable state (`D`/`z_after_delete`, eof-soft `E`, past the tail `Xb`
  on the last record, the tail with a following record) **is
  canonicalized**: the cursor lands filled plain on the `GET_CURRENT`
  record, and the actions run from it (in particular, `*_EXCLUDING`
  excludes exactly the `GET_CURRENT` record).

The same admission applies to both endpoint cursors of
`mdbx_cursor_delete_range()`; `begin` is normalized before `end` is
admitted, so when `end` is refused the deferred state of `begin` stays
consumed (a repeated `cursor_del` at the tail of a dupset is no longer a
no-op). Hence the `cutoff_storey` / `tree_diff_level` asserts (filled plain
cursors on both sides) are unreachable from the public API. An error
returned after the cut has deleted at least one record marks the
transaction `MDBX_TXN_ERROR`. The signal is the count of the table: the
lowering of `tree->items` never lags behind the deletions of the cut on an
error exit. A whole key is counted by `cursor_del()` before the deletion
itself; one value of a DUPSORT key is deleted through the nested cursor, and
when the nested delete returns an error after the deletion, `cursor_del()`
lowers the count of the table on that exit as well. The records of the
duplicate loop of `cutoff_storey()` — which deletes through one cursor
alone, through a complete clone with a private copy of the nested tree when
it is the begin-side trimmer of a range — are counted on every exit of the
loop, the error one included, which makes the count of the table, the
copy of the other cursor and the header of the nested tree follow the b-tree.
The check is one comparison of the count, on the exit of
`tree_cutoff_range()` and of `mdbx_cursor_bunch_delete()`. The check is a
comparison, not a mark on the error exits of the cut: the steps mark the
transaction on most of their errors by
themselves (`page_get()`, `cursor_push()`, `cursor_del()` at its `fail:`
label, `tbl_purge()` and `cutoff_zikkurat()`), while the few unmarked codes
(`MDBX_TXN_FULL` of `cursor_touch()`, `MDBX_CORRUPTED` of
`check_leaf_type()` and of `cursor_dupsort_setup()`, `MDBX_INCOMPATIBLE` and
the audit exit of `cursor_del()`, `MDBX_NOTFOUND` of a navigation step) can
return after a deletion from any of a dozen exits, and an exit does not know
whether a deletion has happened before it in the cut — the count of the
table does. It is exact: an error that returns with the count
intact — the `MDBX_TXN_FULL` of a first `cursor_touch()` included — has
deleted nothing and leaves the transaction committable, as `cursor_del()`
does when that touch is its own failure; on an error of the duplicate loop
after a deletion, `number_of_affected` is the number of records the loop
has removed, and on the error exit of the nested delete it is the one value
deleted. The marking the other steps do on their own errors is
unchanged: `cursor_del()` marks at its `fail:` label, `tbl_purge()` and
`cutoff_zikkurat()` on any of their errors, before their own first
deletion included. The multival actions are DUPSORT only
(on plain tables they are excluded from the matrix; the DUPSORT requirement
of the actions). The range actions (`*_BEFORE/AFTER_*`) work as an "axe"
(`tree_cutoff_range`) — they cut out whole pages.

The measured matrix (plain and dup, 197 scenarios; honest affected counts):

| Action | From the current record | On the first | On the last |
|---|---|---|---|
| `DELETE_CURRENT_VALUE` | `SUCCESS`, `D` (or `Xb` if it was the last); affected=1 | — | `Xb` |
| `MULTIVAL_BEFORE_EXCLUDING` | the values to the left in the dupset: `SUCCESS` (0 = nothing), the position `R.Vs`-start of the dupset | affected=0 | — |
| `MULTIVAL_BEFORE_INCLUDING` | including the current value: `SUCCESS`, a `D.V1`-class on the next value/key | affected=1 → `D` | — |
| `MULTIVAL_AFTER_INCLUDING` / `_AFTER_EXCLUDING` | the dupset tail from the current one (inclusive/exclusive): `SUCCESS`, the position on the tail → the `Xb` class if the dupset was the last | — | affected=1 / 0 |
| `MULTIVAL_ALL` | the whole dupset of the current key: `SUCCESS`, the `D` class (the next key) | — | the `Xb`/`Xv` class |
| `DELETE_BEFORE_EXCLUDING` / `_INCLUDING` | everything before the current one (excluding/including it): `SUCCESS`, affected=n; excluding keeps `R` in place, including → `D`; an emptied table → `P-or-H` | — | — |
| `DELETE_AFTER_INCLUDING` / `_AFTER_EXCLUDING` | everything from the current one (inclusive/exclusive): `SUCCESS`, `Xb` on the new last; an INCLUDING emptied table → `P-or-H` | — | affected=1 / 0 (`Xb`) |
| `DELETE_WHOLE` | the whole table: `SUCCESS`; **every cursor of the table poor** (`N` stays `N` — the fresh bit survives, L-7/L-5 canonicalization) | — | — |

`AFTER_EXCLUDING` on the last record of a dupset — affected=0; the input
state is canonicalized by the admission (§5.15), after which the raw
`outer_next` (`MDBX_NEXT_DUP`) goes past the tail and the inner cursor stays
in the `Xb` class: `PREV` from it returns the current (last) record, not the
previous one (@code `api-cursor.c`; measured, pinned by the `bunch` golden
198/5676c7bd64a3bd1c).

### 5.16 `mdbx_cursor_scan`, `mdbx_cursor_scan_from`

- The start: positioning per 5.9–5.11 (`start_op`/`from_op`); `scan_from`
  does not normalize the state after the from-operation — the cursor stays
  in that operation's own end state (e.g. a UB miss → `Xb`; a SET_KEY miss
  → `H`); with `value==NULL` a service GET_CURRENT fetch runs (SCF-3).
- The "axe" moves: raw `outer_next/prev` without `eof_hard_clear` (the L-2
  exception) — a scan exhaustion leaves **`Xb`** (CRUD blocked until a
  backward move), while a user `NEXT` loop stops in **`E`**
  (@code `api-cursor.c:472,483` vs `cursor-seek.c:422-423`; the scan itself
  is not covered by the harness — outside its phases).
- The predicate return code: any code ≠ `RESULT_FALSE` stops the scan and
  is returned unchanged (@code `api-cursor.c:469-471`).
- The SCAN outcome: `RESULT_TRUE` (found), `RESULT_FALSE` (not found/end),
  otherwise — a positioning error code or the user's one.

### 5.17 `mdbx_cursor_distribute`

- `is_pointed` begin/last → otherwise `ENODATA`; the leftover cursors
  (processed ≥ amount) → poor (`be_poor`, `RESULT_TRUE`) (@code
  `cursor-seek.c:858-889`).
- A `last` that is part of the array is cloned — the caller's cursor state
  survives; `begin` is only a copy source.
- `EINVAL`: both first+last NULL; `!array || size<1`; a NULL array item;
  different DBI/txn; no free cursor besides begin/end.

### 5.18 Lifecycle corners

| Case | Outcome | |
|---|---|---|
| `copy` from an unbound (`U`) | `EINVAL` (@code `cursor-setup.c:536-539`; measured) | |
| an unknown op in `get` | `EINVAL` (@code `cursor-seek.c:673-675`) | |
| a cursor on FREE_DBI (GC) | binding is allowed in a read transaction (reading works — measured); in a write/nested one — `EACCESS` on bind; `put` in any read → `EACCESS`; `mdbx_put` on FREE_DBI → `BAD_DBI`; `drop(FREE_DBI)` → `EACCESS` (@code `api-cursor.c:30-31`) | |
| `release_all_cursors_ex(unbind=true)` | every cursor of the txn and parents → drown+`ready4dispose` (reusable), counted; `unbind=false` — the memory freed (@code `api-cursor.c:243-286`) | |
| a failed child commit | the cursors are restored from the shadows — as an abort (L-8; @code `cursor-setup.c:255-261`) | |
| bind/renew/copy of a parent cursor while an active child uses it | `EINVAL` ("cursor is used by nested"; refused in `cursor_rebind`/`unbind` — @code `api-cursor.c:40-41, 106-108`; the contract LC-9/LC-17/LC-29) | |
| `drop(del=true)` | the table handle is closed by the caller; the table's cursors → poor (see the "drop of a table" row, @code `table.c:186-187`), the handles are the caller's job (OUT-21) | |
| OUSTED/park (read) | park — the cursors untouched; auto-unpark — the positions kept; OUSTED → a txn reset, the cursors → `U` (@code `txn-ro.c:425-427`) | |
| `drop` of a table | every cursor of the table → poor; **fresh (`N`) stays fresh** (`z_fresh` survives `be_poor`) and still degenerates to FIRST/LAST (@code `table.c:188-191`) | |
| `defrag` in the same transaction | every cursor of the table → poor (in the same txn; not `U` — @code `defrag.c:1293-1304`) | |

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
  (the parent cursor transparently works in the child — measured; the
  wording of `mdbx.h:6221-6223, 6249-6251` diverges from the code — see §10 ask). The
  child's commit: the position is kept, the binding returns from the
  shadow. The abort **and a failed commit** (`MDBX_TXN_ERROR`):
  `*cursor = *shadow` — a full restoration (@code
  `cursor-setup.c:255-261`). Cursors bound only to the parent and untouched
  by the child get no shadow.
- Read transactions: a cursor is reused by `mdbx_cursor_renew` after
  `mdbx_txn_reset`; park/auto-unpark — the positions kept; OUSTED → a
  reset, the cursors → `U` (§5.18).

## 8. The contract (brief rules for the user)

1. The cursor state is always expressed by the probe set; the admissibility
   of an operation follows from the state's zone (L-1), not from history.
2. A failed positioning never damages the cursor: an exact miss leaves a
   warm hollow, a miss past the end leaves a readable eof (`Xa`/`Xb`/`Xv`
   by the anchor class and the path); a backward move from beyond the end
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

- **Measurement**: `ctest -R '^mechanics-measure$'` prints the `CM|` lines —
  the full «operation × pre-state × argument → outcome/state» matrix (22,431
  lines, 5 phases, 0 unmatched states). The tables of section 5 are checked
  against this log; the statements marked "@code" are verified against the
  source with anchors.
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

Every question is a discovered defect/mismatch, filed as a separate issue: [#669](https://github.com/Mithril-mine/libmdbx-devel/issues/669) (the past-end trio), [#671](https://github.com/Mithril-mine/libmdbx-devel/issues/671) (the mdbx.h wording), [#672](https://github.com/Mithril-mine/libmdbx-devel/issues/672) (APPEND KEYEXIST), [#674](https://github.com/Mithril-mine/libmdbx-devel/issues/674) (the R3 tension of a GBR/TO_KEY_EQUAL miss). The section is last on purpose: when a question is resolved its row is removed without renumbering the other sections.

| ID | Question | The fact at the current pin | The owner's verdict |
|---|---|---|---|
| ask-1 — [#669](https://github.com/Mithril-mine/libmdbx-devel/issues/669) | Unifying the past-end states `Xa`/`Xb`/`Xv` (the contract proposed a "change" — collapse into one) | all three exist at the current pin with distinct probe signatures (GCK/GC tell them apart); the paths are deterministic per the anchor class | ? |
| ask-3 — [#671](https://github.com/Mithril-mine/libmdbx-devel/issues/671) | The wording of `mdbx.h:6221-6223, 6249-6251` on parent cursors in a nested transaction diverges from the code (a transparent rebind via `dbi_check`) | the behaviour measured (mc-11/12) | ? |
| ask-5 — [#674](https://github.com/Mithril-mine/libmdbx-devel/issues/674) | a TO_KEY_EQUAL/GBR miss leaves the cursor on a neighbouring greater record, and it stays readable (`GET_CURRENT`/`del`) — a tension with R3/R4 | measured: `NOTFOUND` + the position on the greater record (see 5.9/5.3) | ? |
| closed (A4-NOOVERWRITE) | "KEYEXIST vs EKEYMISMATCH" for NOOVERWRITE | does not reproduce: NOOVERWRITE → `KEYEXIST` with `data`=the old value — confirms the contract's PUT-4 (@code+measured) | — |
| ask-4 (A4-APPEND) — [#672](https://github.com/Mithril-mine/libmdbx-devel/issues/672) | a doc-vs-`mdbx.h` divergence: `mdbx.h:6803-6807` promises `KEYEXIST` for an unsorted APPEND, the code and `mdbx_put()` give `EKEYMISMATCH` (`cursor-mut.c:137-139`; the behaviour in 5.12 is stated correctly) | ? |
