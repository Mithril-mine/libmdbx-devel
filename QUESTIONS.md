# QUESTIONS.md — gh1240-envmode (issue https://github.com/Mithril-mine/libmdbx-devel/issues/1240, the macOS FUTEX envmode refusals)

Open questions / contradictions met on the way, per the brief. None of them
blocked the work; each is stated with what the tree shows and what was done.
Places are named by file, unit and function — the anchor rule, never by a line
number.

## 1. The failure numbers' direction is inverted: the envmode-diff ERROR prints its two values swapped

The brief (and the issue's reading) decode the red signature
`current mode/flags 0x12054000 incompatible with requested 0x0` as "the
region's envmode 0x12054000 against the opener's request 0x0". The tree says
the opposite: the ERROR statement beside the `env_rigorous_envmode_diff()` call
in `env_open()` passes `env->flags` (the opener's request) into the
"current mode/flags" slot and `snap_flags` (the region's stored envmode) into
the "requested" slot — the two arguments sit in each other's places. The true
shapes, proven by a two-open probe program on Linux (the check is
flavor-independent):

- `heal_leaves_the_live_sibling_alone`: the *lazy_weak_tail* sibling opener
  (`0x12054000` = ENV_TXKEY | COALESCE | NOMETASYNC | SAFE_NOSYNC | NOSUBDIR)
  refused against the *durable* region's envmode `0x0` of the raw C-API first
  env;
- `ro_txn_busy_after_three_transient_waits`: the *durable* forked holder
  (`0x12004000`, `MDBX_ENV_DEFAULTS`) refused against the *lazy_weak_tail*
  region's envmode `0x50000` of the parent's env.

Both signatures were reproduced byte-for-byte on Linux with the unfixed shapes.
The swapped labels are an engine log defect of their own (they materially
misled the issue's diagnosis); the owner directed the fix into this band, and
it lands as the follow-up commit of this change.

## 2. The Linux green of both units is a skip-green; no red-before-green is provable on Linux

Every failing TEST carries `MDBX_TST_FLAVOR_SKIP(MDBX_TST_LOCKING_FUTEX)`, and
the FUTEX flavor autoselects on macOS 14.4+ alone (`src/options.h`): the Linux
cells run POSIX2008 by default, so these TESTs have never run on a Linux cell —
the "green on Linux" is their skip. Consequently the FUTEX legs cannot be
exercised on a Linux host at all (an explicit `MDBX_LOCKING=MDBX_LOCKING_FUTEX`
request is `#error`ed for any non-Apple SDK at preprocessing time), and the
red-before-green proof for the choreography change is: the macOS cell's
byte-identical failures on two heads (the issue's evidence), plus the Linux
probe reproducing both signatures with the unfixed shapes and opening cleanly
with the fixed ones. The macos-lock-futex dispatch on this head is the final
leg.

## 3. A same-class shape, unreachable by construction, left alone

`byte_survives_the_fileid_failure_close` (the same file as the first red unit)
opens its `env_b` durable against `env_a`'s lazy_weak_tail region — the same
mixed-durability shape. The injected identity-query failure (`MDBX_EIO` at
`@anchor:lck-setup-fileid-failure-restore`) fails that open inside
`lck_setup()` before the envmode check, deterministically, so the refusal is
unreachable there. Per the fix-class rule the band did not widen the fix to it;
if the fault site ever moves, the `EXPECT_EQ(MDBX_EIO, ...)` pin reddens first.

## 4. The gh0798-whole-binary lane: the compat-audit-windows cells have no `-full$` exclusion (owner decision)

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

Recorded decision (the owner, 2026-12-28, issue
https://github.com/Mithril-mine/libmdbx-devel/issues/1279): the
runtime-limit skips exist in the budget-bearing scopes only — the canonical
rule and the scope list live in tests/AGENTS.md (the coverage-honesty
"budget-bearing scopes" bullet), the wrapper mechanics in
testing-codex.md. The coverage export's composition follows: the
`coverage` profile's three cells carry the `.*-full$` ctest exclude — the
per-unit entries measure the same source lines the whole-binary entries do,
and the unskipped whole-binary wall cannot hold inside the cells'
30-minute job caps; what the export deliberately does not run (the bespoke
whole-binary profiles `rkl-full`/`get-cached-full`, the shuffled
whole-binary process-state check) is named in the registry's whole-binary
note.

Stays open, narrowed to its residual, for the owner: the audit night's
capacity. The compat-audit-windows cells (55 after the matrix-dedup flips
of issue https://github.com/Mithril-mine/libmdbx-devel/issues/1282 — 37
build-only, the 18 ctest-running ones all `"ctest": null`, no `-full$`
exclusion, unchanged in this lane) run their weekly full-scope night under
the same no-skip semantics already (they ride the `ci-windows` schedule's
`nightly` input), so the `<slug>-full` entries run unskipped inside the
60-minute job cap; whether that cap holds the wall once the entries land
is the open question (issue
https://github.com/Mithril-mine/libmdbx-devel/issues/1264 rewords it this
way). The dispatch lane raises the same wall-vs-cap class: a scope=full
dispatch now runs unskipped under the ci-run.yml job cap (30 minutes for a
scheduled, non-nightly run — the 60-minute window stays schedule-bound)
with 19 of the 25 `full`-profile cells carrying no ctest narrowing,
awaiting evidence from a real dispatch.

The dispatch-reachable classes, named for completeness (no schedule runs
them at full scope today): the win-arm64 profile's 23 `"ctest": null`
cells (its one ctest-carrying cell carries the exclusion; the profile is
dispatch-only) and the three push-quick/full cells
(`win-cxx-v142-win2022-win32-release-std20` — `full` and push-quick, fast
scope there, `win-cxx-v145-winlatest-x64-release-std23` — `full`, and
`win-msvc-v145-x64-debug-shared-on-mscrt-off-avoid-msync-off` —
push-quick; all three keep `"ctest": null`, none carries a `-full$`
exclusion) — a ci-dispatch of the `full` profile with scope=full runs
every `<slug>-full` entry on them today, so the config note's "carried by
the other nightlies alone" holds for the scheduled cells only.

A residual of the gh0891 cure recorded here without rework: the
fresh-process racer answers its verdict by the exit code, so a gtest SKIP
inside the racer's own run would read as a pass — unreachable today (the
body's skips are the parent's own, each checked before the exec, and the
racer inherits the identical environment), a note for any future role
body that may skip.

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
(dump_tbl handles them correctly). Enabled on the spot by the
gh1235-corpus-nulkeys lane: the corpus's raw MAIN keys carry embedded
NULs (positions rotating per seed) since that lane's avoidance removal —
the class the issue's Guard asks for is exercised by every named_tables leg.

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

---

# QUESTIONS.md — gh1235-dump-nul-raw-keys (issue https://github.com/Mithril-mine/libmdbx-devel/issues/1235, the dump -a NUL-key half)

Open questions met on the way, per the brief. None of them blocked the work.
Places are named by file and unit — the anchor rule, never by a line number.

## 1. The issue's Guard follow-up (the roundtrip-fuzz NUL-key corpus class)

The Guard section of issue
https://github.com/Mithril-mine/libmdbx-devel/issues/1235 says the tools
round-trip family "currently avoids NUL keys in raw MAIN records at the
corpus site (commented in place)" and asks to enable that corpus class once
the `-a` emission is fixed. The avoidance comment was absent at the base
this fix was written on (`941594e8`) and is present since the round-trip
corpus landed (`56888de4`, PR
https://github.com/Mithril-mine/libmdbx-devel/pull/1239;
`tests/ut/tools/roundtrip-fuzz.c++`, the `named_tables` shape: "The raw
main-table records: their KEYS stay NUL-free, because the `mdbx_dump -a`
enumeration currently drops raw records...") — the master this branch
rebases onto (`d25cb99e1`) and every tree since the round-trip corpus
landed (`56888de4`) carry it, so the enable path is exactly what the
issue asks: removing the in-place NUL avoidance in the `named_tables` shape
so its raw MAIN records travel the `-a` legs. Left to the owner: the new
unit `tests/ut/issues/dump-a-nul-raw-keys-gh1235.c++` pins the fixed
behaviour red-before-green meanwhile. Enabled on the spot: the corpus's
raw MAIN keys carry embedded NULs (positions rotating per seed) since
this lane's avoidance removal — the class the issue's Guard asks for is
exercised by every named_tables leg.

The owner has since decided the NUL-named-table semantics on the PR review
(directive folded into this commit): the `-a` walk probes every MAIN key as
a table name (the `mdbx_dbi_open_ex2()` ACCEDE probe, the `mdbx_load` purge
walk's precedent — the engine's own answer classifies the record, no
key-shape guess), a raw record rides the trailing section whatever its key
carries, and a NUL-named table (creatable via `mdbx_dbi_open2()`, which
takes the name as a length-explicit slice; `dbi_open()` validates only the
length) is refused with an error and a non-zero exit, because the text
format's `database=` header cannot carry the name and `dump_tbl()` would
truncate it at the NUL — never a silent loss. The unit's
`dump_a_refuses_nul_named_table` pins the refusal.

---

# QUESTIONS.md — gh1289-dump-hygiene (issue https://github.com/Mithril-mine/libmdbx-devel/issues/1289, the gh1235 final-review follow-ups)

Open questions / contradictions met on the way, per the brief. None of them
blocked the work; each is stated with what the tree shows and what was done.
Places are named by file and function — the anchor rule, never by a line
number.

## 1. Two of the brief's three load.c strdup sites already carry the check

The brief names the unchecked-`osal_strdup` sites in `mdbx_load` at the
`forced_subname` reset in `readhdr()` and at the `database=` header
handling of `readhdr()`, beside the `-s` option of `main()`. The tree says
otherwise: the `readhdr()` sites already check the result and follow the
existing failure path (`perror("strdup()")` + `exit(EXIT_FAILURE)`), and
only the `-s` option site stores the unchecked result. The fix therefore
covers the `-s` site alone (the option loop's own convention: the same
`perror("strdup()")` message as the same-cause `readhdr()` path, the loop's
`return EXIT_FAILURE` as the exit) — the same-cause class the brief asks to
repair is already repaired there, presumably by one of the commits this
follow-up was cut after. Nothing else in `src/tools/` stores an unchecked
`osal_strdup()` result (checked by grep over the tools' sources).

---

# QUESTIONS.md — gh1262-parent-death (issue https://github.com/Mithril-mine/libmdbx-devel/issues/1262, the residuals 3+4)

Contradictions and decisions met on the way. None of them blocked the work;
the work continued on the recorded resolutions and names them in the report.

## 1. The race-probe contract, brief item (b) vs the tree

The brief says a child that arms with a WRONG `expected_parent` "must refuse
(the documented stderr literal + `_exit(EXIT_FAILURE)`)". The tree's
documented and implemented contract is the other shape: the mismatching
orphan `_exit`s with **`EXIT_SUCCESS` and silently**
(tests/support/parent-death.h++, ex tests/framework/utils.h++: "the orphan
_exits(EXIT_SUCCESS) — nothing failed and the code is unobservable, for the
mismatch means the parent is dead"); the stderr literal +
`_exit(EXIT_FAILURE)` belongs to the **prctl refusal**, not to the parent
mismatch. The unit pins the actual contract (exit `EXIT_SUCCESS`, empty
captured stderr; a probe regression turns the leg red through the exit code
and the captured marker). If the owner wants the mismatch to fail loudly
instead, that is a helper change whose silent-exit unobservability rationale
must be re-derived first — not done here.

## 2. The loud-refusal leg is not behaviorally inducible

`prctl(PR_SET_PDEATHSIG, SIGKILL)` fails on an unprivileged run only under a
seccomp filter (or with an invalid signal — the helper passes the constant
`SIGKILL`). No seccomp rig was built; the loud-refusal contract stays pinned
by the helper's source and the lemma (which cites issue #1262), stated as
such in the unit's header comment.

## 3. Locations named by the brief vs the tree

The helper is not in fork.c++: it lived in `tests/framework/utils.h++`
(callers: fork.c++ x2, osal-unix.c++) and this work moved it verbatim to the
shared leaf `tests/support/parent-death.h++` — the single copy, for the gtest
unit must exercise the real helper without the framework's `base.h++` chain
(the machinery-growth rule of tests/AGENTS.md, "The test machinery"; the
"leaf compiles standalone" rule of the same section). The Windows "Job
Object arming" is not in fork.c++ either: it is `actors_job()` plus the
suspended-start assignment in `tests/framework/osal-windows.c++`
(`osal_actor_start`). All four arming sites are named in the lemma.

## 4. The lemma's placement

The issue's sketch proposed `docs/engineering/libmdbx-invariants/`; the
brief delegated the choice to the docs-map ownership. That catalog's README
scopes it to the libmdbx engine's invariants (subsystems S1–S14, the ABI
boundary, the review checklist of `src/`); the cascade is a
testing-machinery contract, so the lemma went into tests/AGENTS.md — its
closing subsection of the machinery section,
`@anchor:framework-parent-death-cascade` — with the layout section listing
the new support leaf and the four code sites citing the anchor.
