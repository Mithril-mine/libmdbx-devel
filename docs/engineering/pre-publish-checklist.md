# Pre-publish self-review checklist

> The checklist of `AGENTS.md` ("Pre-publish self-review checklist"); run it
> before requesting review. The test items detail
> [tests/AGENTS.md](../../tests/AGENTS.md), "Pre-publish checklist (tests)";
> a change of the rules they reference updates the item here in the same
> change.

Run this before requesting review; the related skills
[`requesting-code-review`](../../skills/superpowers/requesting-code-review/SKILL.md)
(a short self-check before the request) and
[`verification-before-completion`](../../skills/superpowers/verification-before-completion/SKILL.md)
(the verification levels) complement it.

**Correctness and quality (§8 of [AGENTS.md](../../AGENTS.md)):**

- [ ] the four standing rules of §8 hold;
- [ ] units, word widths and alignments re-checked (§8.3);
- [ ] each computation exists once; no helper was copied, no duplicated constant
  was introduced;
- [ ] both legs of every conditional structure were reviewed ("Correctness:
  units, word width, alignment" lists the pairs);
- [ ] failure paths return the engine's own codes; nothing is swallowed or
  silently defaulted;
- [ ] comments are true (no unverified rationale), no dead or commented-out
  code, no leftover debug output;
- [ ] the hot path is untouched, or its cost is accounted for in the commit
  (§8.4);
- [ ] `-Wall -Wextra -Werror` clean and `tests/ci/check-clang-format.sh` clean;
- [ ] every moved/renamed path is updated in comments, docs and lint pins — the
  commit message is part of the change's documentation, and its account of the move
  is read against the base;
- [ ] a place inside a function is cited by a resolving anchor, never by a line
  number;
- [ ] the interrelations of the change were enumerated before the code (§8.7)
  and the enumeration in the PR body is closed; for a swarm session the
  task-trail lines of the PR body pass `tests/ci/check_task_trail.py`;
  a discovered link or algorithm is recorded at the three levels with its
  proof; a known gap met is closed.

**Tests** (details in [tests/AGENTS.md](../../tests/AGENTS.md), "Pre-publish
checklist (tests)"):

- [ ] the test fails on the unfixed code and passes on the fixed one, and both
  host-width legs are proven;
- [ ] real library code, no simulacra, no `src/` inclusion outside the testing
  API;
- [ ] hygiene guards cover every exit path; `hygiene-scan` is green;
- [ ] timeout entry present, manifest sorted, in-test budgets scaled;
- [ ] the unit is order-independent and visible in the intended CI scope
  (`ctest -N -L '<label>'`).

**Process:**

- [ ] the history is folded (no "fix"/"WIP" commits), one cause per commit;
- [ ] the ChangeLog entry follows §7 (user-observable wording, ≤100 characters,
  issue links);
- [ ] the PR references every related issue and, when it completes one, says
  `Closes <the issue's full URL>` in its description; the body carries the
  verification evidence — what was run and what was not;
- [ ] the verification levels of §9.1 are reached that the change warrants;
- [ ] every deviation met on the way is fixed and has left a trace; the task's
  analysis is with its result (§15);
- [ ] the knowledge card was delivered in the brief and its facts carry their
  sources; the discovered knowledge is recorded (key → anchor/lemma/doc) or
  explicitly none with a reason; the deviations' analysis and the rules
  verdict are in the PR body — for a swarm session in the four trail lines
  checked by `tests/ci/check_task_trail.py`
  ([skynet/knowledge-codex.md](../../skynet/knowledge-codex.md),
  [skynet/fix-review-cycle.md](../../skynet/fix-review-cycle.md));
- [ ] the PR is a draft until the work is complete and CI is green (§5);
- [ ] a flavor whose cells are not part of the PR-time gate is proven on the PR head before
  the PR leaves draft ([docs/engineering/workflows.md](workflows.md),
  `@anchor:ci-flavor-dispatch-before-ready`);
- [ ] the worktree, temporary branches and temporary files are removed.
