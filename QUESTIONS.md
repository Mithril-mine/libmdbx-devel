# QUESTIONS.md — gh0817-shrink (issue #817, the closing pin-map shrink)

Open questions / contradictions met on the way, per the brief. None of them
blocked the work; each is stated with what the tree shows and what was done.
Places are named by file, unit and leg — the anchor rule, never by a line
number.

## 1. The brief's premise "these run on the DURABLE default today" is false for the declaration sites

The brief names six declaration sites (in managed-dtor-lifetime-gh0060.c++ the
declarations of both its legs, nested-spill-abort-gh0010.c++'s `all` leg,
txn-lifecycle-stress-gh0011.c++'s `all` leg, and options-flags-roundtrip-gh0318.c++'s
`roundtrip_make_flags` and `read_on_writer_thread` legs) as "the 6 DURABLE
DECLARATION SITES ... these run on the DURABLE default today (the follow-up
assignment after the assignments was NOT applied; they are NOT light)".

The tree says otherwise: every one of these sites assigns
`op.durability = mdbx::env::durability::lazy_weak_tail;` right after the
declaration — added by the issues lane's commit 5b174c5a7 ("test: the issues
units name the light durability of their opens", issue #817). They run
**lazy_weak_tail**, not the durable default. What was not applied is the
**named-form rewrite**: the post-declaration assignment sits outside the
construction window the lint checks, so the sites stayed pinned.

Consequence, within the owner-accepted direction ("rewrite into the named form
ONLY if the units are light tests"): all five units are light (small RAII /
regression scenarios, already committing in the light mode), and the rewrite
moves the existing explicit choice into the construction window — the runtime
durability of every site is preserved byte-for-byte. No unit was switched
between durability modes anywhere in this change.

## 2. A seventh post-declaration site the brief's list missed

`validation-flag-roundtrip-gh0030.c++`'s `all` leg carries the same
post-declaration-assignment shape (also from 5b174c5a7) and was still pinned by
its transitional issues-corpus entry. Removing that pin without a rewrite would
have reddened the lint, so the site got the same named-form rewrite. If it
should have been treated differently (pinned instead), the pin can be restored —
one entry in `_DURABILITY_EXEMPT_DETAILS`.

## 3. Stale line numbers in the brief

The brief's line numbers drifted against the tree it names: the two
managed-dtor-lifetime-gh0060.c++ sites are its `dtor_on_foreign_thread_...`
and `close_busy_keeps_handle_alive` legs (the brief's second number points one
line above the second declaration), and options-flags-roundtrip-gh0318.c++'s
conversion input is the `roundtrip_make_flags` leg's declaration (the brief's
"70/71" numbers land in the `read_on_writer_thread` leg). The intent was
applied to the actual places: the file keeps a pin whose reason states the
real exception (a make_flags() conversion input, not an open — no durability
applies), while the `read_on_writer_thread` writable open was rewritten into
the named form.

## 4. The durability-lane pins whose stated reason does not hold

The shared reason "the crash-recovery units' subject is the durability semantics
themselves, the durable mode is deliberate" does not hold for four of the six
durability-directory files:

- `io-budget.c++` — an I/O-budget measurement over the durability modes, every
  leg named by its own post-declaration assignment (the PR #1196 review's F1
  site). Rewritten into the named form (each leg constructs with
  `set_durability()`), pin removed.
- `lck-less.c++` — the lck-less entry-conditions matrix, no durability
  assertion anywhere. The three opens name `.robust_synchronous()` explicitly
  (the exact mode they silently ran before), pin removed.
- `windows-lck-race.c++` — the lck restored-copy opener race (lock semantics,
  not durability). Same treatment: the two opens name `.robust_synchronous()`,
  pin removed.
- `windows-mmap-extent.c++` — the pin was stale for the lint's window (its only
  writable construction sits in the `#else` Windows leg the lint never sees).
  The writable leg names `.robust_synchronous()` now (both legs of the
  conditional reviewed), pin removed.

These four name the **durable** mode deliberately, preserving today's exact
runtime behavior — switching them to the light mode would have been a semantic
change, which this shrink does not make. If the owner prefers these units moved
to the sweep's light default instead, that is a separate decision.

crash-storm.c++ and dead-owner.c++ keep their pins: their reason holds (the
crash-recovery units' subject is the durability semantics themselves).

## 5. The rebase round (CI triage of the draft PR)

- The rebase onto origin/master resolved one conflict in the pin map: master's
  api-contract-gh0319 work added a real keep (`ut/issues/api-contract-gh0319.c++`,
  the rigorous durability mismatch among the forked openers) amid the
  transitional entries the shrink removes. The keep stays — the map is 12
  entries. Master's other issues-corpus changes do not touch the rewritten
  files.
- The anchor gate's six E_LINE_REF errors were this file's own line-number
  citations (the file traveled into the commit untracked-to-tracked, and the
  gate began to see it). Fixed by naming every place as this file now does;
  the citations the gate rejected do not exist on origin/master at all.

## 6. The sysdeps-macos red

The run's only non-success job besides its dependent (sysdeps-merge, skipped):
`sysdeps-macos` ended `cancelled` with zero executed steps, a runner never
assigned, and the log fetch answers BlobNotFound (no blob was ever written).
No test assertion was reached — the red is the macOS starvation / job-time
cancellation class, not a test failure and not this change's rewrite. The
`.robust_synchronous()` naming cannot change macOS behavior in any case: it
names the field's own default member initializer
(mdbx++/decl-env.h++, `operate_parameters::durability`), and the two files it
touches on POSIX (lck-less.c++) or Windows-only (windows-lck-race.c++,
windows-mmap-extent.c++) run in that sysdeps job only through lck-less.


## 7. The arm64-debug red (safe64_write assert) is master-level, and the arm fix touches src/ under a borderline classification

The `win-cxx-v143-win2022-arm64-debug-std17` cell of run 51986221215 died in
`ro-txn-corrupted-under-commit-gh0380` (`safe64_write`'s checking assert, the
misfire fixed at `@anchor:safe64-assert-atomic-read` in src/atomics-ops.h —
the commit whose message carries this section). Facts that place the failure
at master level, not this PR's diff:

- The unit, its support includes and the whole `src/` are byte-identical
  between the PR base (master 2258ba373) and the PR head; the PR changes nine
  other test files and the pin map — whose testing-API lint lives in the same
  file, tests/ci/check-testing-api.py — besides this ledger.
- The same unit and cell already produced the reader-slot kick misfire fixed
  on master by f5cd6f2d (issue #1175), with the same log signature
  (`kick stuck reader[0 of 1] ...` immediately before the assert); this run's
  log carries two such kicks (txnids 379/381 and 203/205), the second about a
  millisecond before the death (the first about 18 ms before it).
- The same cell ran the unit green on master's own full-flavor gate
  (run 51974870937, head 4deb6d2b6, 40.06 s) 90 minutes earlier, and on this
  PR's own earlier head e30451c70 — dispatch run 51965919623, job
  160671860272, the unit passed 40.05 s in the same cell at 15:24Z — the
  unit's own header says a single green run proves nothing for this
  choreography.

The recalibration 039faf5fa could not have changed the unit's runtime shape:
that commit only exports a nightly-gated `GTEST_RUNTIME_LIMIT` at the
registration site (a runaway-only guard, 945 s against a 16.92 s wall), and
it is an ancestor of master's head, i.e. present in both the green and the
red runs alike.

The borderline: the fix edits src/atomics-ops.h — engine code — which the
house classification reserves to the owner when the cause is "engine
semantics", i.e. a defect in the publication protocol or its use. The cause
here is not the protocol (the lemma `@anchor:reader-slot-txnid-writer-set`
holds: only the owner publishes real txnids, only markers come from the
kickers) but the checking reads of the safe64 family itself: plain, unordered
`p->weak` loads that have no caching/ordering relation to the family's
type-punned atomic stores, inside a loop whose retry shape the kicks open for
real on weakly-ordered hardware. The change swaps those reads for the same
`atomic_load64(..., mo_Relaxed)` the engine already uses for this exact word
in ro_slot_clean() ("the atomic read rules out a torn assert"); on the
whole-width legs it costs the same single read as the plain load (the
split-read legs take the half-load stability ladder instead), and the zero
footprint at `MDBX_CHECKING < 1` holds. Classified as checking-code hygiene,
not semantics — the owner may wish to re-classify or re-home the one-sentence
rule ("checking reads of safe64 words are atomic") in the lemma or
tests/AGENTS.md; it is recorded at the site only for now.

## 8. The gh0798-whole-binary lane: the compat-audit-windows cells have no `-full$` exclusion (owner decision)

The whole-binary lane (issue #798) extends the Windows wall protection: the
win-gate and win-nightly cells that lacked any `ctest.exclude` (ten cells:
the two win-gate Release runners and the eight win-nightly ctest runners)
now carry the same
`crunched-delete|distance-scroll-distribute|cursor-closing|doubtless-positioning|-full$`
pattern as the other 29 Windows cells, so the 31 new `<slug>-full`
entries stay out of every scheduled nightly full-scope Windows run
(win-gate and win-nightly; the nightly job cap is 60 minutes; the summed
budgets of the new entries alone are 16770 s — 7260 s in
tests/CMakeLists.txt plus 9510 s in tests/ut/issues/CMakeLists.txt).
Two texts were aligned with that actual extent (tests/AGENTS.md, the
merged-clusters rule; tests/ci/config.json notes).

Left open, for the owner: the compat-audit-windows profile (59 cells, the
weekly full-scope audit night, same ci-windows scope=full resolution and
the same 60-minute job cap) still carries no `-full$` exclusion — those
cells run everything today, `rkl-full` and `get-cached-full` included, so
the audit already accepts the heaviest entries. Adding the pattern there
protects the same cap but silently drops the pair from the audit's
Windows runs (they remain covered by the linux/mac/android nightlies);
leaving it as is adds the 31 entries' wall to the weekly audit. This lane
does not decide the audit's composition; the same question covers the
dispatch-only win-arm64 cells that belong to the audit's profile-less
mass, and the two dispatch-reachable Windows full-scope cells of no
profile (`win-cxx-v142-win2022-win32-release-std20`,
`win-cxx-v145-winlatest-x64-release-std23`; both keep `"ctest": null`,
neither belongs to win-gate or win-nightly) — a ci-dispatch of a
full-scope profile (full, fail-safe) with scope=full runs every
`<slug>-full` entry on them today, so the config note's "carried by the
other nightlies alone" holds for the scheduled cells only. Until
decided, the weekly audit may redden on the job cap once the
`<slug>-full` entries land.

---

# QUESTIONS.md — gh0552-tools-roundtrip (issue #552, the tools round-trip half)

Open questions / defects met on the way, per the brief. None of them blocked
the work; the defect below is reported, not fixed (a tools change, outside
this lane's scope). Places are named by file and unit leg — the anchor rule,
never by a line number.

## 1. `mdbx_dump -a` silently drops MAIN raw records whose key contains an embedded NUL byte

Discovered 2026-12-27 by the round-trip ground-truth experiment of this lane,
verified deterministic on the worktree build of master 43aa52cf2:

- A database holding a named table plus one raw main-table record whose key
  contains an embedded NUL byte (`"raw" || 0x00 || "2"`, value `"v2"`) dumps
  under `mdbx_dump -a` with exit 0 and a quiet stderr, but the trailing
  main-table section is absent: the record is lost, and the loss is stable
  (the re-dump of the reloaded database is byte-equal to the lossy dump).
- When at least one NUL-free raw record exists as well, the trailing
  main-table section IS dumped and it includes the NUL-keyed records — the
  dump format itself carries them; only the section-presence detection
  misses them.
- Without named tables (the main table holds only NUL-keyed raw records),
  `mdbx_dump -a` exits 0 with a completely empty dump: the
  "does not contain multiple databases" notice is suppressed by `-q` and the
  MDBX_NOTFOUND refusal is mapped to success at the exit switch.

Root cause: src/tools/dump.c, the `-a` enumeration loop — the
`memchr(key, '\0', key.iov_len)` sentinel skip of table-name probes runs
BEFORE the ACCEDE probe, so a NUL-keyed raw record never reaches the probe
and never sets `have_raw`; the trailing main-table section (whose
dump_tbl walk would have emitted the record) is then omitted when such
records were the only raw ones.

Defect class: the same silent-swallow-at-an-embedded-NUL-byte class as
load-nul-byte-silent-truncation (fixed on master by 2b4647455), on the dump
side. The round-trip unit keeps the raw main-table keys of its `-a` legs
NUL-free with a comment at the generator naming this defect; named-table
content keys/values and the main-table-only dump legs carry NUL keys freely
(dump_tbl handles them correctly).

Action requested: file the fix issue (coordinator); the fix is a tools
change, outside this lane's scope per the brief. Fix candidate: probe before
the skip, or set the raw-records-present flag for skipped keys.

## 2. `mdbx_dump -a -q` of a main-table-only database exits 0 with empty output

The `!have_raw && !count && err == MDBX_NOTFOUND` refusal (the
"does not contain multiple databases" notice) maps MDBX_NOTFOUND to success
at the exit switch, so with `-q` (the notice suppressed) `mdbx_dump -a` of a
database without named tables exits 0 producing zero bytes — the caller
cannot distinguish "empty dump" from "refused dump". Possibly intended
`-a` semantics; flagged for the same review as the item above.

