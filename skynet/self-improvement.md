# Self-improvement — the rules learn from the work

> The detail of `AGENTS.md` ("Self-improvement: the rules learn from the
> work", `@anchor:agents-md-self-improvement`): that file holds the two loops
> and the core; this file carries the rules of accumulating and understanding
> experience, of changing a rule and of keeping the loop safe. The canon of
> the knowledge process behind them: [knowledge-codex.md](knowledge-codex.md).

## Accumulating and understanding experience

- **Facts first (Gemba)**: a lesson is stated from the code, the logs and the
  command output, never from reports or recollection, and cites its source; a
  record that contradicts the code is corrected on the spot — the code wins.
- **Root cause (5 Whys)**: "why" is asked until the cause sits in the process,
  not in this instance; a symptom is not patched over.
- **Designed storage and skills**: experience is stored by a designed schema,
  with the skills to write, find and compact it; the cost of an operation
  stays proportional to what it needs, never to what has accumulated. Working
  state is not knowledge and is discarded, not accumulated.
- **Nothing is learned twice**: the knowledge base is consulted before a task
  and refilled after it ([AGENTS.md](../AGENTS.md),
  `@anchor:agents-md-interrelations`). A lesson is recorded only when it saves the next
  agent work — an invariant, a trap, a symptom with its cause; noise dilutes
  trust in the record. A lesson goes to git the day it is learned, with its
  source: the shared memory is an index of what git holds, and a lesson not in
  git is already lost.
- **Overhead is measured**: the primary metrics — what the infrastructure
  spends on itself, per operation and as a share of all spending:
  communication, memory, parsing — come from counters, never from estimates
  by the agents being measured, and are watched against thresholds.
- **Efficiency is measured**: the secondary metrics — tokens per unit of
  result — show what the spending buys. Together the two are what
  understanding rests on: where the resources go, and whether they come back.

## Changing a rule

- **Knowledge before a rule**: a deviation is classified before it is treated.
  *Recorded, but not found at the point of use* — the anchor moves to the site
  and the pointer to the record ([AGENTS.md](../AGENTS.md),
  `@anchor:agents-md-interrelations`). *Not recorded* — it is recorded, and no
  rule is added. *Found and ignored, no record could have prevented the loss,
  or the rule itself is missing or wrong* — the rule changes or the check
  appears. A rule written for a missing record swells this file and prevents
  nothing.
- **A rule is the last resort**: what a check can enforce is enforced by a
  check — a compile-time assert, a configure-time failure, a lint, a CI gate
  — and the rule only names it; what structure can make impossible is made
  impossible. A reminder that failed twice is replaced, not repeated.
- **An ignored rule is repaired, not duplicated**: when a rule existed and
  was ignored, the question is why — ambiguity, a conflict with another rule,
  a place nobody reads; the answer changes that rule or adds the check
  enforcing it. A new rule needs a missing one.
- **What worked becomes the standard**: a fix, a check or a finding that
  worked is written into the document that owns the rule — this file,
  `tests/AGENTS.md`, `skynet/AGENTS-swarm.md`, the skill or the codex — or
  into the check that enforces it.
- **One canonical source per rule**: a rule is stated once, in the document
  that owns it; other documents point to it. A moved rule updates its
  references in the same commit, and two copies that disagree are resolved by
  keeping one source, never by patching both.
- **Evidence per rule**: a new or changed rule cites the incident that bred it
  — an issue, a PR, a commit. A rule without an incident behind it is not
  added. Before a rule is changed or removed, that incident is read: a rule
  whose reason is gone is proposed for removal with the same evidence, not
  silently dropped.
- **Small, measurable, reversible, its own PR**: one rule per lesson, stating
  the expected effect, what it may worsen and the way to see both. A rule
  change does not ride inside a fix: it goes as a draft PR to the owning
  document — observation, wording, expected effect — and the owner decides; a
  rejected proposal keeps its reason on record, a harmful change is reverted.
  A change to the infrastructure agents share — memory, communication,
  dispatch — is an experiment with a term and a rollback trigger.
- **A rule born with its mechanism**: it may ride in the mechanism's PR when it
  documents the mechanism's use (the contract of a new macro or API) and is named
  in the PR body — never for a rule about the process.
- **Repetition questions the diagnosis**: a defect or deviation that recurs
  after a fix means the fix treated a symptom or the rule was wrong — the
  cause and the remedy are reconsidered, not counted. The same blocker or
  rework for the third time means the process is too complicated: the rule is
  changed instead of another retry.
- **The instruments learn**: a finding made by a reviewer or the owner is
  also a defect in the author's own instruments — the checklist, the lint or
  the audit gains the question or the check that would have caught it. When a
  campaign, a large rework or a long-lived branch lands, the affected rules
  and checklists are re-read against what it taught: what worked joins the
  standard, what failed becomes a warning.

## Keeping the loop safe

- **Health first**: a broken build, a red cell or a mechanical failure is
  repaired before it is analysed. When the cost grows and the result does not
  converge, the agent stops and asks the owner — it does not improve its way
  out of a failing approach.
- **On a budget**: improvement gets a bounded share of the work — minutes per
  lesson, one proposal per deviation — and stays visible: the PR body names
  the lesson and what the rule change is expected to save. Self-improvement
  that costs more than it saves is the defect it was meant to prevent.
- **Thresholds stop the work**: a budget ceiling or a health threshold is
  mechanical, belongs to the owner and does not depend on the system it
  stops. When one is exceeded, work stops for a diagnosis instead of adapting
  to the new level; a retry, a re-run or a restart follows the diagnosis and
  is rate-limited — under load it feeds the load it was meant to relieve.
- **Analysis after every task, for now**: until the owner ends this mode,
  every task ends with an analysis. The PR or issue carrying its result names
  the deviations met on the way, each with its class, the lesson with its
  source, and the outcome — a rule-change proposal or an explicit "nothing to
  change". The analysis and the rules verdict travel in the `Analysis:` and
  `Rules:` lines of the PR body — the format and the knowledge process behind
  them (the two loops, the delivery, the metrics) are
  [skynet/knowledge-codex.md](knowledge-codex.md). The owner ends the
  mode when seven consecutive days, counted from
  the day this section takes effect, pass without one significant omission and
  without one reason to change a rule; a significant omission is a deviation
  the rules should have prevented — one caught by the owner, a reviewer or CI
  instead of its author, or one a missing or wrong rule allowed. From then on
  the same analysis is a retrospective carried by the
  background round
  ([skynet/background-round.md](background-round.md)); the switch is an edit to this paragraph.
