<!-- @anchor: background-round-task -->
# The background round — the task the `skynet-schedule` automation executes

This file is the canonical description of the task the ZCode automation
`skynet-schedule` executes on its schedule. The automation itself is launched
by its fixed start prompt
([skynet/background-round-start-prompt.md](background-round-start-prompt.md),
`@anchor:background-round-start-prompt`): enter the `skynet-schedule` worktree
of this repository, switch to `master`, pull, and execute the task described
here. The task description lives in git and is edited as needed — the owner
edits this file, the start prompt stays fixed. The round's order and bounds
are stated in [skynet/AGENTS-swarm.md](AGENTS-swarm.md), "The background
round"; this file is the operational text of the assignment, not a
restatement of the rules — the rules are cited, not copied.

## Context

The round is the project's standing instrument of the double loop and
kaizen: the knowledge learned in the tasks of the period reaches git the day
it is learned, the rules are re-examined against the period's evidence, the
stale references are repaired, one slice of the known documentation gaps is
closed, and the round reports with the period's metrics. The knowledge
process the round serves — the lifecycle, the delivery, the two loops
(`@anchor:knowledge-codex-double-loop`) and the metrics
(`@anchor:knowledge-codex-metrics`) — is
[skynet/knowledge-codex.md](knowledge-codex.md); the self-improvement rules
it serves are in [AGENTS.md](../AGENTS.md),
`@anchor:agents-md-self-improvement`. Nothing waits for the round, and a
task does not start it.

## Goals

A round is assessed by:

- every deviation of the period is classified and has left its trace — a
  record, a check or a rule proposal;
- the rules learn: a recurring class gets its one outcome from the funnel of
  the double loop, not a repeated reminder;
- what lives in discussions, sessions and the store reaches git the day it
  is learned — no git, no project;
- a known gap of the documentation is closed by the work that met it;
- a reviewer's or the owner's remark becomes a checklist question or a lint
  check where a check can enforce it;
- the tokens and the time of the round are reported from the harness
  counters, not estimated by the participants;
- the `Analysis:`/`Rules:` lines of the period's PR bodies are the
  retrospective's input.

## Procedure

The steps in a fixed order; the content of each is the `documentation`
profile's DOC-ROUND
([skills/profiles/documentation/SKILL.md](../skills/profiles/documentation/SKILL.md))
and [skynet/AGENTS-swarm.md](AGENTS-swarm.md), "The background round":

1. **Read the context.** [AGENTS.md](../AGENTS.md),
   [skynet/AGENTS-swarm.md](AGENTS-swarm.md) and the
   [`documentation` profile](../skills/profiles/documentation/SKILL.md) bind
   the round as any swarm session.
2. **Set up the worktree.** `git fetch`; fast-forward the local `master` to
   `origin/master`; reuse the worktree `.zcode/background-round` on the
   branch `background-round`. If the branch cannot be fast-forwarded — a
   rebase conflict, a dirty state — record it in `Round state`, stop and
   report.
3. **Volume gate.** Find the date of the last commit whose subject begins
   with `background round:`, and count the commits of `master` since it. No
   previous round commit — the first run: a full round. Fewer than ten
   commits since it: report `nothing to do` and stop. Ten to forty: a light
   round — steps 4, 5, 6 and 8. More than forty: a full round — steps 4
   through 8.
4. **Drain into git.** The project knowledge that lives only in discussions,
   sessions and the store: comments, lemmas, records, then the knowledge
   export ("The store's export into git" in
   [skynet/AGENTS-swarm.md](AGENTS-swarm.md)). The task analyses since the
   previous round are collected with their outcomes — a rule-change proposal
   or *nothing to change*.
5. **Retrospect.** The deviations of the period by class, from the
   `Analysis:`/`Rules:` lines of the period's PR bodies and the period's
   metrics (`@anchor:knowledge-codex-metrics`); a class that repeats gets
   its one proposal in the report.
6. **Repair.** The stale references — links, identifiers, anchor
   references, line and numbered-section references, lemma names that no
   longer resolve. The gate:
   `python3 skynet/MCP-shared-graph-memory/tools/scan_anchors.py --check . --no-out`.
7. **Document** (a full round only). One slice of the known gaps
   ("Documentation map" in [AGENTS.md](../AGENTS.md)), chosen by evidence:
   where the rework happened, what changed most, what the hot paths rely on.
8. **Report.** In the round's draft PR: the links recorded by kind and
   level, the repairs, the lessons with their outcomes, the period's
   metrics, the tokens spent — from the counters — and a `Round state`
   section naming what did not complete and why.

## How the work is done

The round is led by its coordinator session (GLM-5.4 in the owner's current
setup); the edits and the first review are dispatched to the subagents
`worker-glm-flash`, `reviewer-glm-flash` and `reviewer-glm` per
[skynet/fix-review-cycle.md](fix-review-cycle.md). The rights and the
bounds:

- commits go only to the round's branch `background-round`;
- one open draft PR of the round; its title and the round's commit subjects
  begin with `background round:`;
- comments to issues and PRs start with the line `// skynet here`; issues
  are referenced by their full URLs, never by a bare `#N`;
- the round is additive and reversible: records and links are added or
  merged, nothing is purged or unlinked; documentation and records change,
  code does not;
- a rule or a check lands only as text in the round's draft PR — the owner
  decides;
- the round stops after the draft PR is created or updated: the final
  review, CI and ready-for-review are the interactive coordinator session's
  work, not the automation's.

## Limits

- One pass: a step that cannot be completed is recorded in `Round state`
  and retried at most once.
- An MCP server, `gh`, `ssh` or a subagent profile unavailable — stop and
  report the exact error; no retry loop feeds the failure.
- The environment specifics — the host aliases, the paths of the local
  notes and the plan, the harness accounts — come from the automation's or
  the session's local configuration, never from this file.
