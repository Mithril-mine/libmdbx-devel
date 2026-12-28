# AGENTS-swarm.md — the swarm's own rules

This file holds the swarm's own machinery: the comment signature of its
messages, its two MCP servers with the knowledge store's write policy and
export into git, its skills update and the session restart, and its
background round. It binds the sessions of the swarm — the general rules
for every agent and developer stay in the root [AGENTS.md](../AGENTS.md) —
as its loading section defines. The root file points here from its header;
from the clause after the Direction section; from the Interrelations
section (the table's lead-in and its "Recorded knowledge" cell, the
shared-graph-memory bullet, the scanner paragraph); from "Documentation map";
from the "MCP servers" and "Agent skills profiles" sections; from
"Skills update & session restart"; and from the Self-improvement section
with its "The background round" subsection.

## How this file is loaded

No harness loads this file by itself. The loaded file is the root
`AGENTS.md` — `GIGACODE.md` is its symlink — and its loaders are ZCode,
opencode, Claude Code, Codex, Copilot's agent. The root's pointer clause is
only text — no harness parses it: open this file first. On the owner's
machine (ZCode) one `SessionStart` command hook in
the untracked `<repo>/.zcode/config.json` (`hooks.enabled: true`, `jq` on
PATH) prints `{"additionalContext": <the file text>}` for
`${ZCODE_PROJECT_DIR}/skynet/AGENTS-swarm.md` (case-sensitive; absent file:
nothing, exit 0). It runs after the owner's approval in the client (Settings →
Hooks, workspace scope; the session-start request waits ten minutes), bound to
the exact hook text: an edited hook needs a new approval, an edited document
does not. Scope: this project only, never the user's global files; the hook
is not part of a clone — another machine configures its own; removal
deletes it. On ZCode a subagent receives only the workspace `AGENTS.md`;
the rules reach a subagent only through its task, the file or its path
passed per task. The file binds the sessions of the swarm — those the owner
starts for the swarm's work and the subagents they dispatch — and any
session that changes the swarm's own machinery, the files under `skynet/`;
once loaded, it binds like the root file.
Other harnesses, set up locally: opencode — create in the repository root
`opencode.json` with the whole object
`{"instructions": ["skynet/AGENTS-swarm.md"]}`; Claude Code — create
`CLAUDE.local.md` in the repository root with its two lines `@AGENTS.md` and
`@skynet/AGENTS-swarm.md`. Keep the created file untracked: neither name is
in `.gitignore` (unlike `.zcode/`), so list it in the exclude file
(`git rev-parse --git-path info/exclude`).
Codex, GigaCode, Copilot — nothing verified, the clause only.
Check: a session asked what it received besides `AGENTS.md` quotes this
file's first line; the check waits for merge and approval.
Unverified: GigaCode's root-file reading, another harness's subagent
injection, the copy a session gets across root and worktree, the hook in a
worktree workspace. The branch `skynet` is an unpublished archive; this file
does not reference it.

## Object ownership: issues, PRs, branches, worktrees

Every agent keeps an explicit registry of its own objects — issues, pull
requests, branches, worktrees and CI runs — tied to its session/task.

- **The registry survives compaction and restarts**: it lives in an
  external carrier — the session's HANDOFF file (for example
  `HANDOFF.md` in the worktree or on the handoff branch), never in the
  agent's working memory, which is exactly what a context compaction
  wipes. After a compaction or restart, the active objects are
  reconciled against the registry first.
- **An object enters the registry when its task is received** (from the
  owner or the coordinating session). Ownership is checked before work:
  the issue assignee, the coordinator's assignment, the task-named
  branch and the worktree path.
- **The ownership marker**: while an agent works on an object, it comments
  the issue/PR with exactly `skynet-{session-id}`. A marker with a
  different session id means a conflict — the object is being worked on
  by another agent; do not touch it and reconcile with the coordinator
  or the owner. No marker on an object that the registry claims means a
  lost or forgotten object — raise it with the coordinator.
- **Markers are checked and maintained**: on every touch of an object the
  agent re-reads the marker — a foreign marker means STOP and reconcile;
  on an ownership handoff (a task moved to another agent) the previous
  agent's marker is removed and the new agent's marker is set by the
  new owner. Deleting a foreign marker without an ownership handoff is
  a violation.
- **Shared memory is ownership-marked**: the agents share memory files
  and the store — a record written by one agent is not another agent's
  task. Memory records and store summaries carry their author (the
  agent/session that wrote them); before acting on a remembered item —
  issues, PRs, tasks — the agent checks the author and the marker: a
  record written by another agent is context, not an assignment.
- **Foreign objects are not mutated**: no edits, no ready/merge, no
  review cycles, no CI-run cancellations. Reading them, reviewing on the
  coordinator's assignment, and asking questions in a foreign issue
  remain fine — the forbidden thing is the ownership-changing action.
- The rule's incident (2026-12-27): after a context compaction an agent
  took the foreign
  [PR #1197](https://github.com/Mithril-mine/libmdbx-devel/pull/1197)
  and its issue for its own — budget wasted, another agent obstructed.
  The same day a second agent-class failure was reported: agents do not
  distinguish their shared-memory records from other agents' — one agent
  "remembered" another agent's issues/PRs/tasks as its own.

## Comments on issues and pull requests

- Comments posted to issues/PRs start with the line `// skynet here`. Comment
  on related issues, close fixed ones, answer comments, and thank contributors
  for clarifications.

## The store's export into git

- A store record reaches git only under a key prefix of the export's
  allow-list (`ALLOWED_PREFIXES` of
  [export-knowledge.py](MCP-shared-graph-memory/tools/export-knowledge.py)),
  and a link to a code symbol stays in the store: what must outlive the store
  is written as a lemma or a document. The ADRs are exported whole,
  regardless of the prefix allow-list, into
  `skynet/knowledge-adr.yaml`.

## The MCP servers

Two MCP servers are installed locally and registered in the developer's MCP
config (e.g. `~/.config/opencode/opencode.json`); opencode loads both
automatically at session startup, and the skills in `skills/` and
`.opencode/skills/` complement them. Configuration differs per developer and
per harness — the roles, not installation paths:

### `codebase-memory`

- **Purpose**: structural code queries via the project's knowledge graph —
  tracing call chains (`trace_path`), dependency analysis, structural maps
  (`get_architecture`, `get_file_outline`), dead-code detection, impact
  analysis (`detect_changes`).
- **Skills**: the largest skill set bundled with this server
  (`codebase-memory`, `code-reviewer`, `debugging-assistant`,
  `discovery-process`, `doc-coauthoring`, `idea-refine`, `jobs-to-be-done`,
  `notes-synthesis`, `prioritization-advisor`, `product-brainstorming`,
  `prompt-improver`, `repository-analyzer`, and others).
- **Config section**: `"codebase-memory"` in `opencode.json`.

### `shared-graph-memory.mdbx`

- **Database**: MDBX-based shared memory for the project's knowledge graph
  (path set via the `SHARED_GRAPH_MEMORY_PATH` environment variable).
- **Purpose**: project-wide knowledge store — persistent facts, decisions,
  procedures, and archives managed across agent sessions; includes backup
  tiers, scan/coverage tools, the registry of the explicit code anchors
  ("Interrelations: enumerate, respect, record" in
  [AGENTS.md](../AGENTS.md)), and `SKILL.md` for memory procedures. What is
  knowledge, its lifecycle, delivery, the two loops and the metrics — the
  canon of the process is
  [skynet/knowledge-codex.md](knowledge-codex.md).
- **Repository source**: `skynet/MCP-shared-graph-memory/` — the links are
  listed in the documentation map ("Documentation map" in
  [AGENTS.md](../AGENTS.md)).
- **Knowledge index**: [skynet/knowledge-map.md](knowledge-map.md),
  with `skynet/knowledge-records.yaml` and `skynet/knowledge-adr.yaml`.
<!-- @anchor: agents-swarm-find-record-without-key -->
- **Finding a record without its key**: `lookup` by a term — the keys of the
  records carrying all the terms; `keys_list` by a prefix — the full key
  list of a family, unbounded; `recall` — by a key prefix, a glob in the
  middle of the pattern finds nothing, and its answer caps at ten records
  without paging (`keys_list` is the completeness tool); `search` mixes the
  structural layer in with the full symbol bodies — for records, with a
  small `limit` only. The key grammar and the normative wording of the
  recipes — [skynet/knowledge-codex.md](knowledge-codex.md),
  `@anchor:knowledge-codex-find-record`; the canon of the knowledge process
  is that codex.
- **Writes**: an agent records as it works
  ("Interrelations: enumerate, respect, record" in
  [AGENTS.md](../AGENTS.md)) — `safe_store` (a new key, or a merge that
  keeps the previous body in the history), `link`,
  `vocab_add`, `cbm_link`, reads with `touch=true` — and returns the store to
  read-only; purging, unlinking, tiering (`gc`), the branch layers and the
  schema are the owner's.
  The base-layer structural map and the `meta.map_revision`/`map_scanned_at`
  revision keys, together with the `meta.map_error`/`map_error_target`/
  `map_error_at` failure record the scan leaves behind, are not
  agent-regenerated: the catch-up scan launched at
  server start is their only writer, and it runs whenever master differs
  from the recorded revision — any difference, not only forward. Per-layer
  map data (`cg_put_symbol`, `cg_put_edge`, the "Сканирование под ветку"
  procedure) stays agent-writable.
- **Config section**: `"shared-graph-memory.mdbx"` in `opencode.json`.

### Skills mapping

The canonical and active copies are stated in "Repository layout pointers" in
[AGENTS.md](../AGENTS.md); each server's skills are loaded independently
through the `skill` tool.

<!-- @anchor: agents-swarm-knowledge-gate-hook -->
## The knowledge gate hook (an experiment)

The hook is the enforceable half of the consult-before-a-task rule
(AGENTS.md, "Interrelations: enumerate, respect, record", "Recorded
knowledge"; the trail of the task in the PR body — the four
`Knowledge-consulted`/`Knowledge-recorded`/`Analysis`/`Rules` lines,
[skynet/fix-review-cycle.md](fix-review-cycle.md); issue
https://github.com/Mithril-mine/libmdbx-devel/issues/1231): a harness
configuration hook (`skynet/hooks/knowledge_gate.py`, pytest-covered;
the installation below is ZCode's) counts, per session, the calls to
the tools of the two knowledge servers — `shared-graph-memory.mdbx`
and `codebase-memory` — and denies the session's first edit
(`Edit`/`Write`/`ApplyPatch`) until one call to either server happened. The consultation condition is the server
membership alone, not a list of tool names: every tool of either server
is one kind, `consult`, whatever it does in the store, so a tool added to
a server tomorrow cannot deny an edit and the script carries no tool
lists to maintain — the enforceable half of "consult before a task",
where the text rules alone did not hold (AGENTS.md, "Interrelations:
enumerate, respect, record"). One consult lifts the deny for the rest of
the session: the gate counts per session, not per task. The matched
events land in a per-session journal
(`~/.cache/skynet-knowledge-gate/<session_id>.jsonl`, one JSON object per
line `{ts, event, kind, tool}`; the directory is machine-global, keyed by
the session id alone — a session keeps one journal across the worktrees
it works in, and the journal survives their cleanup: the per-project
journal restarted in every worktree, denied a consulted session's edit,
and died
with the worktree — issue
https://github.com/Mithril-mine/libmdbx-devel/issues/1231) - an edit
inside the state directory and tools outside the matchers land nowhere:
the consultations (`consult`), the denied attempts (`denied` — the
false-denial rollback trigger is measured, not guessed) and the edits
(`edit`), with the `start` denominator and the `Stop` summary of the raw
counts (consult, denied, unknown) — the cost and the coverage of the rule
are measured, not estimated. The hook fails open: an unknown event, a
malformed input, a missing session id - or an id carrying a character
outside `[A-Za-z0-9_.-]`, which cannot own a journal file (two such ids
would share one file and a consultation in one would pass for the other)
- are journaled as `unknown` and never block, no decision is ever taken
from the shared fallback file, a journaling failure is ignored with one
stderr line, and the deny travels as the JSON decision with its reason
(exit code 0), so a broken hook cannot fence a session. The bypass is as
trivial as the trail's: one standing call (an `exists`) consults for the
whole session, and edits through `Bash` or `NotebookEdit` are not fenced
at all - the journal tells how often that happened.

Installation — per machine, on the owner's machine first: the untracked
`<repo>/.zcode/config.json` carries the top-level `hooks` key with
`enabled: true` (configuration-file hooks are disabled by default), and
workspace-scope hooks run only after the owner's approval in the client
(Settings → Hooks); an edited hook needs a new approval, an edited script
does not. The four entries - two `PreToolUse` matchers, `SessionStart`,
`Stop` - all call the same script; the trailing `|| true` neutralizes a
dead installation (a missing script or interpreter exits nonzero, which
would fail the tool call - fail-closed), while a live denial travels as
the JSON decision with exit 0 and passes the guard untouched:

```json
{
  "hooks": {
    "enabled": true,
    "events": {
      "PreToolUse": [
        { "matcher": "^mcp__(shared-graph-memory[A-Za-z0-9_.-]*|codebase-memory[A-Za-z0-9_.-]*)__",
          "hooks": [ { "type": "command",
                       "command": "python3 -I ${ZCODE_PROJECT_DIR}/skynet/hooks/knowledge_gate.py || true" } ] },
        { "matcher": "^(Edit|Write|ApplyPatch)$",
          "hooks": [ { "type": "command",
                       "command": "python3 -I ${ZCODE_PROJECT_DIR}/skynet/hooks/knowledge_gate.py || true" } ] }
      ],
      "SessionStart": [
        { "hooks": [ { "type": "command",
                       "command": "python3 -I ${ZCODE_PROJECT_DIR}/skynet/hooks/knowledge_gate.py || true" } ] }
      ],
      "Stop": [
        { "hooks": [ { "type": "command",
                       "command": "python3 -I ${ZCODE_PROJECT_DIR}/skynet/hooks/knowledge_gate.py || true" } ] }
      ]
    }
  }
}
```

The matchers are the harness's case-sensitive tool-name regexes; the
knowledge matcher names the two servers, not the tools - and the script
carries no tool lists either (`classify()`: whatever follows the
`mcp__<server>__` separator is one kind, `consult`), so a tool added to
either server needs no change in the matcher or the script. The matcher
and the script's server regex are spelled character-for-character
identical. An ApplyPatch may surface under the `Write`/`Edit` alias, the
script reads the same `tool_input.file_path` either way and, when no path
is extractable, the rule applies. The session id is taken from the hook
input, not from a template variable. An edit whose path sits inside the
state directory is skipped: the gate does not fence its own journal.

The hook command names the script through the workspace variable, so a
session runs the version of its current checkout: a worktree lane trials
its own branch's script (this is how the machine-global journal change
was trialed), and a hook edit reaches a session only when its checkout
carries it.

Measured on the first day (2026-12-28, the issue above): the hook input
carries the full `mcp__<server>__<tool>` name (e.g.
`mcp__shared-graph-memory_mdbx__lookup`); the denial reason reaches the
model; the hook fires in a worktree workspace — whence, read together
with the per-worktree journals the old script left behind, the workspace
variable is exported into the hook process carrying the session's
current workspace, and the `${...}` of the command string expands (the
literal spelling would not resolve); that the command runs through a
shell stays with the harness documentation, not a measurement — and the
per-project journal question is void, the journal being machine-global.

Not measured yet — the installation spike still owes answers to: what
`session_id` the subagent sessions carry (their own or the coordinator's
— the counters of a task may not connect across the session boundary),
what the hook process's working directory is and how a relative
`tool_input.file_path` resolves against it (the state-directory check
resolves both), whether the `|| true` guard rescues a dead installation
(the observed runs were live), and the per-call latency under the real
harness (locally the script costs a journal read and a locked append, no
network; the cost itself — the interpreter start included — is
unmeasured).

Term and rollback (AGENTS.md, "Self-improvement: the rules learn from the
work" — an experiment with a term and a rollback trigger): the experiment
runs for 14 days after the hooks block is installed, or until 20 swarm PRs
have passed under it — whichever comes first. A false denial, or a per-call
cost over 100 ms, is the rollback trigger. The trigger fired on
2026-12-28 — two false denials of one session whose per-project journal
restarted in a worktree; the owner's direction of the same day is fix,
not roll back, so the experiment continues with the machine-global
journal, and the denials of the transition (a session consulted under
the per-project scheme, not yet migrated) do not count toward the
trigger. The rollback is the removal of
the `hooks` block from the configuration; after the experiment's verdict
is fixed, the script and its tests leave the tree (a script kept only for
its documentation is dead code), unless the term is extended by a record
in this same section. The aggregator is the background round (AGENTS.md,
"The background round"): it folds the term's journals into its report,
taking the last summary line per session (a summary is written on every
`Stop`).

## Agent skills profiles

Skills live in [`skills/`](../skills/README.md) with active copies in
`.opencode/skills/` (usable through the `skill` tool — or read
`skills/profiles/<name>/SKILL.md` where the harness registers none). Pick a
profile by task and load it — the task→profile table is in
[skills/README.md](../skills/README.md).

## Skills update & session restart

Skills are loaded into opencode sessions at startup; where a harness loads
its skills at startup, a change takes effect after a restart. When you
change `skills/**` or `.opencode/skills/**`:

- sync the active copies in `.opencode/skills/` (relative-link depth differs
  there);
- mark the commit/PR with `SKILLS-UPDATED` and note "restart sessions
  required";
- refresh the `skill-tree` worktree (`git fetch && git reset --hard
  origin/<branch>`);
- the coordinator restarts canonical sessions afterwards.

Full workflow: [skynet/skill-tree.md](skill-tree.md).

## Store summaries in git

- The shared-graph-memory store summaries are exported into git
  (`skynet/knowledge-map.md`, `skynet/knowledge-records.yaml`,
  `skynet/knowledge-adr.yaml` — the ADRs whole) and therefore
  follow the campaign-slug rule ("Campaign findings", abbreviated, in
  [AGENTS.md](../AGENTS.md)) — write store summaries in the slug
  language, not in campaign-internal ids.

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
   export ("The store's export into git"). The task analyses since the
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
