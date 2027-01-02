# knowledge-gate.md — the knowledge gate hook of the swarm

The canonical statement of the knowledge gate hook — the enforceable
half of the consult-before-a-task rule. Moved here from
[skynet/AGENTS-swarm.md](AGENTS-swarm.md) when the swarm file was
compacted; the swarm file points here.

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
