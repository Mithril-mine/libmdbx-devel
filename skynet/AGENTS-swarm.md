# AGENTS-swarm.md — the swarm's own rules

This file holds the swarm's own machinery: the comment signature of its
messages, its two MCP servers with the knowledge store's write policy
and export into git, its skills update and the session restart. It binds
the sessions of the swarm — the general rules stay in the root
[AGENTS.md](../AGENTS.md) — as its loading section defines. The
knowledge gate hook lives in [skynet/knowledge-gate.md](knowledge-gate.md);
the background round lives in
[skynet/background-round.md](background-round.md).

## How this file is loaded

No harness loads this file by itself. The loaded file is the root
`AGENTS.md` — `GIGACODE.md` is its symlink — and its loaders are ZCode,
opencode, Claude Code, Codex, Copilot's agent. The root's pointer clause
is only text — no harness parses it: open this file first. On the
owner's machine (ZCode) one `SessionStart` command hook in the untracked
`<repo>/.zcode/config.json` (`hooks.enabled: true`) prints
`{"additionalContext": <the file text>}` for
`${ZCODE_PROJECT_DIR}/skynet/AGENTS-swarm.md` (case-sensitive; absent
file: nothing, exit 0). It runs after the owner's approval in the client
(workspace scope), bound to the exact hook text: an edited hook needs a
new approval, an edited document does not. Scope: this project only;
the hook is not part of a clone; removal deletes it. On ZCode a
subagent receives only the workspace `AGENTS.md`; the rules reach a
subagent only through its task, the file or its path passed per task.
The file binds the sessions of the swarm — the owner's sessions and the
subagents they dispatch — and any session that changes the swarm's own
machinery, the files under `skynet/`; once loaded, it binds like the
root file.
Other harnesses, set up locally: opencode — `opencode.json` in the
repository root with `{"instructions": ["skynet/AGENTS-swarm.md"]}`;
Claude Code — `CLAUDE.local.md` with its two lines `@AGENTS.md` and
`@skynet/AGENTS-swarm.md`; keep the created file untracked (neither name
is in `.gitignore`, unlike `.zcode/` — list it in the exclude file).
Codex, GigaCode, Copilot — nothing verified, the clause only; so are
GigaCode's root-file reading, another harness's subagent injection and
the hook in a worktree workspace. The branch `skynet` is an unpublished
archive; this file does not reference it.

## Object ownership: issues, PRs, branches, worktrees

Every agent keeps an explicit registry of its own objects — issues, pull
requests, branches, worktrees and CI runs — tied to its session/task.

- **The registry survives compaction and restarts**: it lives in an
  external carrier — the session's HANDOFF file, never in the agent's
  working memory, which is exactly what a context compaction wipes;
  after a compaction or restart the active objects are reconciled
  against the registry first.
- **The coordinator keeps the session's registry**: the coordinating agent
  (skills/profiles/coordinator/SKILL.md) maintains the registry of the
  session's issues, pull requests, branches, worktrees, CI runs and SHAs, and
  the HANDOFF file `.zcode/plans/<slug>/HANDOFF.md` (the goals, the stage
  status, the objects, the next step, the open questions), updating it after
  every stage; the reconciliation against the registry precedes any work
  after a compaction or a restart.
- **An object enters the registry when its task is received** (from the
  owner or the coordinating session). Ownership is checked before work:
  the issue assignee, the coordinator's assignment, the task-named
  branch and the worktree path.
- **The ownership marker**: while an agent works on an object, it comments
  the issue/PR with exactly `skynet-{session-id}`. A marker with a
  different session id means a conflict — reconcile with the coordinator
  or the owner; no marker on an object that the registry claims means a
  lost or forgotten object — raise it with the coordinator.
- **Markers are checked and maintained**: on every touch the agent
  re-reads the marker — a foreign marker means STOP and reconcile; on
  an ownership handoff the previous agent's marker is removed and the
  new agent's marker is set by the new owner. Deleting a foreign marker
  without an ownership handoff is a violation.
- **Shared memory is ownership-marked**: memory records and store
  summaries carry their author; before acting on a remembered item —
  issues, PRs, tasks — the agent checks the author and the marker: a
  record written by another agent is context, not an assignment.
- **Foreign objects are not mutated**: no edits, no ready/merge, no
  review cycles, no CI-run cancellations. Reading them, reviewing on the
  coordinator's assignment, and asking questions in a foreign issue
  remain fine — the forbidden thing is the ownership-changing action.
- The rule's incident (2026-12-27): after a context compaction an agent
  took the foreign
  [PR #1197](https://github.com/Mithril-mine/libmdbx-devel/pull/1197)
  and its issue for its own; the same day a second agent "remembered"
  another agent's issues/PRs/tasks as its own.

## Comments on issues and pull requests

- Comments posted to issues/PRs start with the line `// skynet here`.
  Comment on related issues, close fixed ones, answer comments, thank
  contributors for clarifications.

## The store's export into git

- A store record reaches git only under a key prefix of the export's
  allow-list (`ALLOWED_PREFIXES` of
  [export-knowledge.py](MCP-shared-graph-memory/tools/export-knowledge.py)),
  and a link to a code symbol stays in the store: what must outlive the store
  is written as a lemma or a document. The ADRs are exported whole,
  regardless of the prefix allow-list, into
  `skynet/knowledge-adr.yaml`.

## The MCP servers

Two MCP servers are installed locally and registered in the developer's
MCP config; the roles, not the installation paths:

### `codebase-memory`

- **Purpose**: structural code queries via the project's knowledge
  graph — call chains (`trace_path`), structural maps
  (`get_architecture`, `get_file_outline`), impact analysis
  (`detect_changes`); the largest bundled skill set of the two.

### `shared-graph-memory.mdbx`

- **Purpose**: the project-wide knowledge store — persistent facts,
  decisions, procedures and archives managed across agent sessions; the
  registry of the explicit code anchors; backup tiers, scan/coverage
  tools. The canon of the knowledge process —
  [skynet/knowledge-codex.md](knowledge-codex.md); the tool reference —
  [skynet/MCP-shared-graph-memory/SKILL.md](MCP-shared-graph-memory/SKILL.md);
  the source and the links — `skynet/MCP-shared-graph-memory/`,
  [skynet/knowledge-map.md](knowledge-map.md).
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
  `@anchor:knowledge-codex-find-record`.
- **Writes**: an agent records as it works ("Interrelations: enumerate,
  respect, record" in [AGENTS.md](../AGENTS.md)) — `safe_store` (a new
  key, or a merge keeping the previous body in the history), `link`,
  `vocab_add`, `cbm_link`, reads with `touch=true` — and returns the
  store to read-only; purging, unlinking, tiering (`gc`), the branch
  layers and the schema are the owner's. The base-layer structural map
  and its revision keys are not agent-regenerated: the catch-up scan
  launched at server start is their only writer; per-layer map data
  (`cg_put_symbol`, `cg_put_edge`) stays agent-writable.

### Skills mapping

The canonical and active copies are stated in "Repository layout pointers" in
[AGENTS.md](../AGENTS.md); each server's skills are loaded independently
through the `skill` tool.

## The knowledge gate hook

The enforceable half of the consult-before-a-task rule — the harness hook
(`skynet/hooks/knowledge_gate.py`, pytest-covered) that counts the calls
to the knowledge servers and denies the session's first edit until one
consult happened, its installation, its journal and its experiment term —
is stated in [skynet/knowledge-gate.md](knowledge-gate.md)
(`@anchor:agents-swarm-knowledge-gate-hook`).

## Agent skills profiles

Skills live in [`skills/`](../skills/README.md) with active copies in
`.opencode/skills/` (usable through the `skill` tool — or read
`skills/profiles/<name>/SKILL.md` where the harness registers none). Pick a
profile by task and load it — the task→profile table is in
[skills/README.md](../skills/README.md).

## Skills update & session restart

Skills are loaded into harness sessions at startup; a change takes effect
after a restart. The active copies are generated, not hand-synced: run
`python3 tests/ci/sync_skills.py` — it regenerates `.opencode/skills/` and
`.agents/skills/` from the canonical sources in `skills/` (both copy trees
sit at the same depth; it differs from the canonical depth, so the
relative links are rewritten). When you change `skills/**` or
either active-copy tree:

- regenerate the active copies with the generator and commit them together
  with the sources;
- mark the commit/PR with `SKILLS-UPDATED` and note "restart sessions
  required";
- the coordinator restarts the canonical sessions afterwards.

## Store summaries in git

- The store summaries are exported into git (`skynet/knowledge-map.md`,
  `skynet/knowledge-records.yaml`, `skynet/knowledge-adr.yaml` — the
  ADRs whole) and follow the campaign-slug rule ("Campaign findings" in
  [AGENTS.md](../AGENTS.md)) — write them in the slug language, not in
  campaign-internal ids.

## The background round

Self-improvement and the engineering documentation run as a bounded round
in the background: the schedule, the fixed start prompt
([skynet/background-round-start-prompt.md](background-round-start-prompt.md)),
the task ([skynet/background-round-task.md](background-round-task.md)) and
the five-step order — [skynet/background-round.md](background-round.md).
Nothing waits for the round, and a task does not start it.
