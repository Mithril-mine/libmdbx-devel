# Code style codex — correctness, performance, compactness

> The canonical home of the detailed code rules. [AGENTS.md](../../AGENTS.md)
> ("Code style, correctness and performance", `@anchor:agents-md-code-style`)
> holds the four standing rules and the formatting rules (8.1) and points
> here; this file carries the sections 8.2–8.6. A rule change goes into the
> section of this file that owns it; the section numbers mirror the
> numbering of the "Code style, correctness and performance" section of
> `AGENTS.md`.

## 8.2 Preprocessor

- **Conditionals**: minimize preprocessor conditionals — do not introduce new
  `#if`/`#else`/`#endif`; migrate existing ones into system-dependent modules
  (`src/osal/osal.h`, platform files) gradually. Prefer fallback `#define`s
  resolving to no-op functions/macros and runtime `MDBX_OPTION_*`-style
  branches over compile-time cuts (e.g. the `MPROBE_*` probes are no-op outside
  `MDBX_PROBES` builds without any `#if` at the call site): probes and
  instrumentation are welcome, but never gated by `#if`.
- **Page size**: never compare it or a derived value with a constant —
  "Correctness: units, word width, alignment" below (the preprocessor and
  tests included).
- **Options**: a compile-time option changes cost, never semantics: a build
  with the option off still builds and passes the scope that makes sense for
  it; where a test only exists with the option on, the registration is gated
  in CMake and the missing coverage is stated
  ([tests/AGENTS.md](../../tests/AGENTS.md), "Coverage honesty").
- **Zero footprint at the quiet levels**: at `MDBX_CHECKING < 1` the
  executable engine code carries no trace of the assert-like checks —
  zero footprint, not merely disabled branches; at `MDBX_DEBUG < 1`
  no trace of the debug facilities remains, and at `MDBX_DEBUG == 0`
  only the logging more severe than `MDBX_LOG_VERBOSE` stays
  (the owner's direction, 2026-12-25).
- **Word width**: a word-width or capability difference is a runtime check
  (`sizeof`, `MDBX_WORDBITS`, `MDBX_OPTION_*`), not a compile-time cut: the
  32-bit legs must stay reachable from the same source — the win32/armeabi CI
  cells rely on it.

## 8.3 Correctness: units, word width, alignment

The defects that reach users are almost never typos — they are unit, width and
aliasing mistakes that compile quietly on the other platform.

- **Cross-platform correctness**: never compare a page size or a derived value
  against a constant — it is platform-dependent; take the actual value from
  the environment or the library, and state the unit.
- **A unit belongs to the name and to the type contract.** A byte count, a page
  count and an entry count are different things; never pass one where another
  is expected. Before converting, read what the helper already returns:
  `MDBX_PNL_SIZEOF()` and `gc_chunk_bytes()` already yield bytes, `pnl_size()`
  yields entries, `pgno2bytes()` yields bytes — a "fix" that converts a second
  time multiplies a page reservation instead of repairing it.
- **Word width is explicit.** `size_t` is the host address width, `uint64_t`
  the on-disk value width; products of on-disk quantities (page count ×
  pagesize, offsets, txnids) are formed in 64 bits and compared with the host
  envelope (`INTPTR_MAX`, `globals.mmap_limit`) before narrowing. Such a
  product wraps *silently*: every calculation of this kind is re-checked on a
  32-bit target.
- **One source of truth per computation.** Two paths forming the same value
  share a helper (the two geometry-from-db branches of `dxb_setup()` diverged,
  only one was hardened, the other kept wrapping). Where a helper's arithmetic
  is unusable (a `size_t` helper where 64 bits are needed), put the twin next
  to the original, name both in the comments and share the limits — never copy
  the block.
- **Alignment and aliasing.** A `char`/`uint8_t` buffer cast to `page_t *`,
  `meta_t *` or a `uint64_t` field requires `MDBX_ALIGNAS(8)`: a plain array
  may legally sit at any byte address, which trips the `unaligned_peek()`
  assertion and leaves a misaligned access in a release build.
  `unaligned_peek/poke(N, ...)` names the alignment it relies on; the caller
  guarantees it.
- **Atomics**: through `src/atomics-ops.h` and the `osal_fence_*` ladder,
  never hand-rolled — `osal_fence_consumer()` goes after the ordered read,
  `osal_fence_producer()` before the ordered write. Memory barriers are the
  last resort: an explicit fence requires the exhaustive proof that the
  ordering is inexpressible by atomic operations, refactoring or redesign —
  where the fields are atomic, release-stores of the fields themselves carry
  the order (the lemma `@anchor:explicit-fence-last-resort` of
  docs/engineering/libmdbx-invariants/lemma-explicit-fence-last-resort.md; the
  [#1048](https://github.com/Mithril-mine/libmdbx-devel/issues/1048) rework from
  three producer fences to release-stores is the reference case).
- **Handshakes**: the order of operations of a handshake (a store of one location
  and a read of another) is argued from the C11 memory model operation by
  operation, before the code is written and in review; physical arguments ("one
  cache line", "the kernel re-checks") never substitute for it (the owner's
  direction, 2026-12-06).
- **Failure is reported, not hidden.** Every fallible call is checked and the
  engine's own code is propagated (`LOG_IFERR`); a generic `-1`, a swallowed
  error or a silent fallback that conceals a refusal is a defect in disguise —
  the user must see `MDBX_INCOMPATIBLE`, not a database opened with a zeroed
  field.
- **Both legs of a conditional structure are reviewed.** RO/RW,
  exclusive/shared, 32/64-bit, recovery/fast-path: a hardening applied to one
  branch is checked against the other, or the difference is stated in the
  comment.
- **API, ABI and the on-disk format are contracts.** A public signature, a
  struct layout, an on-disk field or a lock-file format is not changed without
  the owner's decision; the invariants and the ABI boundary live in
  [docs/engineering/libmdbx-invariants/abi-boundary.md](libmdbx-invariants/abi-boundary.md),
  the module map in [docs/engineering/module-interfaces.md](module-interfaces.md).
  A format change comes with the crafted-format corpus update, the docs and a
  ChangeLog note in the same PR; a lock-file format change additionally states
  the upgrade path for an already-existing environment.
- **Module interfaces**: a function used across modules is declared in
  `src/proto.h` or its module header — in the alloy build an undeclared one
  turns `static` and is lost. A function moved between modules is checked in
  both build modes, alloy and `-DMDBX_ALLOY_BUILD=OFF`; a `static` definition
  behind an `MDBX_INTERNAL` declaration is rejected by
  `tests/ci/check-internal-static.py`. The C core never
  depends on `mdbx.h++` or `mdbx++/`.
- **The class of a fix**: a fix repairs every path on which the same cause
  acts — the class is defined by the broken invariant, not by the incident —
  and stops there: a known same-cause failure keeps the fix open; an
  unrelated or merely imagined variant does not widen it.

## 8.4 Performance

- **Hot path discipline**: keep the hot paths free of allocation, I/O, logging
  and validation — b-tree search/insert/delete, cursor movement, commit and
  page allocation run without a lazy allocation, a `fprintf` or a debug-only
  branch. The cold/diagnostic parts live in `__cold` helpers; the hot helpers
  are marked `__hot` (or inlined) to guide the compiler's code placement. The
  compile-time knobs (`MDBX_DEBUG`, `MDBX_CHECKING`, `MDBX_ENABLE_PGOP_STAT`)
  change the cost, never the semantics.
- **Indirect calls** cost a branch-prediction slot: the built-in fast path
  (comparator, key transform, page access) stays direct, and a custom callback
  is dispatched outside the inner loop or behind a cold/opt-in branch.
- **Code size**: prefer smaller code on a hot path over an unrolled or
  duplicated variant unless a measurement says otherwise — instruction-cache
  pressure is a real cost in the b-tree loops.
- **Operations and branches**: always minimized, most of all in the hot paths
  and in the functions marked `__hot` — order conditions by probability, merge
  consecutive guards into one predicate, use arithmetic or a table where the
  "switch" is a value classification, and hand the rare case to a
  `__cold`/`__hot` branch. `likely()`/`unlikely()` mark a genuinely skewed
  branch — as decoration they cost as much as the branch they were meant to
  remove.
- **Optimization tactics**: the obvious ones and the known efficient
  algorithms are applied always, and inefficient code is replaced. An
  optimization is reasoned out from what the code does; it does not wait for a
  profiler run.
- **Rare cases**: do not add a branch, a call, a lock or a memory barrier to a
  hot path to serve a rare case; serve that case from a separate (cold) path.
- **Memory layout**: keep it tight — cacheline alignment for contended atomics
  and locks, exact packing where the on-disk format requires it, no accidental
  padding in per-reader/per-page structures; the `sizeof` of hot structures is
  pinned by `STATIC_ASSERT`s where the format depends on it.
- **Deliberate code**: an odd construct on a hot path — branchless comparison,
  unrolling, `__restrict`, packed layout — is a micro-optimization. Find its
  origin (`git log -S`, `git blame`, the linked issue) before simplifying it.
- **Cost**: a hot-path change states in its commit what it adds or removes —
  branches, indirect calls, memory accesses, struct bytes. Timing measurements
  are not required for a routine change: `make bench` takes 30–120 minutes and
  host noise can exceed the effect many times over.

> *Note*: write amplification (WAF) per single-point update is an architectural
> property of the MVCC+CoW B+tree (≈ tree height) and is not a per-commit
> metric — it is governed by higher-level algorithms, not by local code changes.

## 8.5 Compactness and clarity

The standing rules of "Code style, correctness and performance" — concision
and reuse, clarity and simplicity — hold always; what they mean for the
shape of the code:

- **No hypothetical generality**: no unused parameter, option, "reserved" field
  or abstraction with a single call site. Dead, disabled and commented-out code
  is deleted — git remembers it.
- **No duplicated helper or constant**: reuse `src/utils.h`, `src/cogs.h`,
  `src/unaligned.h`; a second copy of `ceil_powerof2()`-style semantics is
  exactly how two branches drift apart (see §8.3).
- **Functions** do one thing and fit on a screen: early returns over nested
  `if`s, `const` on read-only parameters and locals, and a name that carries
  the unit and the ownership (`allocated_bytes`, `retired_pgno`).
- **Comments** explain *why* and must be true: a wrong rationale ("a wider
  parameter zero-extends the value and changes the count" — it does not) is
  worse than no comment. Cite the mechanism, the invariant or the issue; never
  restate the code.
- **Constants**: a magic number gets a named constant and a derivation;
  on-disk offsets come from `offsetof()` and are pinned with `STATIC_ASSERT`,
  never hand-computed.
- **Stale references** are bugs: after moving or renaming anything, `git grep`
  the old path and update the comments in `src/**`, `tests/api.*`,
  `docs/engineering/*` and the lint pin lists in the same commit.
- **A place inside a function is cited by its anchor, never by a line number**
  (§8.7): the tag moves with the place, so a move repairs no reference.

## 8.6 Change discipline

- **One cause — one commit and one PR**: an unrelated CI tweak, a formatting
  sweep or a timeout bump does not ride inside a fix (it hides the fix's own
  risk and makes `git bisect` less useful); a defect found on the way gets its
  own issue.
- **Backports** are re-derived for this branch, not translated: check the
  branch's own helpers and units — a faithful-looking port can be a no-op, or
  can apply a conversion twice. When the upstream fix has no counterpart here,
  drop it and say so in the PR.
- **Test hooks**: library test hooks go into the testing API
  ([tests/AGENTS.md](../../tests/AGENTS.md), "The testing API (`tests/api.{h,c}`)"),
  never into the public headers and never behind an `#if` in the sources.
- **PR body**: states what was verified and how — build types, `ctest`
  scopes/labels, CI cells, measurements — not only what changed; it carries the
  enumeration of the change's interrelations (§8.7). For a swarm session the
  PR body also carries the trail of the task — the consulted and recorded
  knowledge, the analysis of deviations and the verdict on the rules — whose
  grammar CI checks with `tests/ci/check_task_trail.py`
  ([skynet/fix-review-cycle.md](../../skynet/fix-review-cycle.md),
  `@anchor:fix-review-cycle-knowledge-card`).
