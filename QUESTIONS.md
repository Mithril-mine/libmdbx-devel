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

