# background-round.md — the background round of the swarm

The canonical statement of the background round — the bounded round
that serves self-improvement and the engineering documentation. Moved
here from [skynet/AGENTS-swarm.md](AGENTS-swarm.md) when the swarm file
was compacted; the swarm file and the root [AGENTS.md](../AGENTS.md)
("The background round") point here. The self-improvement rules it
serves are in [AGENTS.md](../AGENTS.md) ("Self-improvement: the rules
learn from the work"); the knowledge process it serves is
[skynet/knowledge-codex.md](knowledge-codex.md).

## The background round

Self-improvement and the engineering documentation run as a bounded round in
the background. The round runs on a schedule — the ZCode automation
`skynet-schedule` launches it at least once every two weeks, and the owner
may run it more often, up to daily. The automation's fixed start prompt —
[skynet/background-round-start-prompt.md](background-round-start-prompt.md)
(`@anchor:background-round-start-prompt`) — enters the `skynet-schedule`
worktree, switches to `master`, pulls and executes the task in
[skynet/background-round-task.md](background-round-task.md)
(`@anchor:background-round-task`); the task description lives in git and is
edited as needed. The owner may also launch the round manually. Nothing
waits for the round, and a task does not start it. The
self-improvement rules it serves are in [AGENTS.md](../AGENTS.md)
("Self-improvement: the rules learn from the work"); the knowledge process
the round serves — the lifecycle, the delivery, the two loops, the metrics —
is [skynet/knowledge-codex.md](knowledge-codex.md). The round follows the
[`documentation` profile](../skills/profiles/documentation/SKILL.md) in a
fixed order:

1. **Drain into git** — the project knowledge that lives only in discussions,
   sessions and the store: comments, lemmas, records, then the knowledge
   export ("The store's export into git" in
   [skynet/AGENTS-swarm.md](AGENTS-swarm.md)). The task analyses since the
   previous round are collected with their outcomes — a rule-change proposal
   or *nothing to change*.
2. **Retrospect** — the deviations of the period by class, from the
   `Analysis:`/`Rules:` lines of the PR bodies of the period and the
   period's metrics: a class that repeats gets one proposal in the report —
   a record, a check or a rule change; a rule ignored twice is replaced; a
   rule without an incident is proposed for removal.
3. **Repair** — the stale references: links, identifiers, anchor references,
   line references, numbered section references and lemma names that no
   longer resolve.
4. **Document** — one slice of the known gaps ("Documentation map" in
   [AGENTS.md](../AGENTS.md)), chosen by evidence: where the rework happened,
   what changed most, what the hot paths rely on.
5. **Report** — in the round's draft PR: the links recorded by kind and level,
   the repairs, the lessons with their outcomes, the period's metrics (the
   knowledge cards of the tasks, consulted/recorded, the recurring deviation
   classes, the tokens spent). Overhead is
   measured, not estimated.

The round is additive and reversible: records and links are added or merged,
nothing is purged or unlinked; comments and documentation change, code does
not; a rule or a check lands only through a draft PR of its own; one round —
one draft PR, its title naming the round.
