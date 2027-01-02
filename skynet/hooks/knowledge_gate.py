#!/usr/bin/env python3
"""The knowledge gate hook of the swarm (skynet/knowledge-gate.md,
`@anchor:agents-swarm-knowledge-gate-hook`; issue
https://github.com/Mithril-mine/libmdbx-devel/issues/1231).

A harness configuration hook: it counts, per session, the calls to the two
knowledge MCP servers (`shared-graph-memory.mdbx`, `codebase-memory`) and
denies the session's first edit until one call to either server happened -
the consultation condition is the server membership alone, not a list of
tool names: every tool of either server is one kind, `consult`, whatever
it does in the store, so a tool added to a server tomorrow must never deny
an edit and no registry here needs maintaining. Every invocation reads one
JSON document from stdin (the hooks-family input) and answers per the event:

- PreToolUse of a tool of either knowledge server - journaled as
  `consult`; a read or a write of the store counts the same, one
  `consult` lifts the deny for the rest of the session;
- PreToolUse of an edit tool (`Edit|Write|ApplyPatch`; the harness may
  surface an ApplyPatch under the Write/Edit alias): a path that sits
  inside the state directory is skipped; an edit whose session id is
  missing, or carries a character outside `[A-Za-z0-9_.-]`, is journaled
  as `unknown` and never denied - such an id cannot own a journal file
  (two ids would share one file and a consultation in one would pass for
  the other), so the gate takes no decision on it and fails open;
  otherwise, with no journaled consultation in the session, the call is
  denied - the JSON decision form, because it carries the reason to the
  model (per the harness documentation - read, not measured; an exit
  code 2 would block without a delivered text) - and the attempt is
  journaled as `denied` (the false-denial rollback trigger is measured,
  not guessed). With the consultation present the edit is journaled as
  `edit`;
- SessionStart - a `start` line (the denominator of the measurement);
- Stop - a `summary` line carrying the journal's raw counts
  (consult/denied/unknown); measurement only, no continuation is
  requested;
- anything else (an unknown event, an unparsable input) - an `unknown`
  line, exit 0, no output: the gate fails open.

The journal is `<state-dir>/<session_id>.jsonl`, one JSON object per
line: {ts, event, kind, tool}. There are no flags: the counters are
derived from the journal at every invocation (hooks are separate
processes; the journal is the session's state). The state directory is
the machine-global `~/.cache/skynet-knowledge-gate`, keyed by the
session id alone: the id names the journal wherever the session works,
so a consultation survives a move between the root checkout and a
worktree (the per-project journal restarted in every worktree, denied a
consulted session's edit and died with the worktree cleanup - two false
denials measured on 2026-12-28, issue
https://github.com/Mithril-mine/libmdbx-devel/issues/1231). Appends are
locked (`fcntl.flock` where the platform has it), so parallel hook
calls cannot tear a line. No network and no store calls: a run costs
journal reads and one line append.

This is an experiment with a term and a rollback trigger (the section named
above): false denials or a cost over the threshold remove the `hooks` block
from the configuration, and after the experiment's verdict is fixed the
script and its tests leave the tree.
"""

import datetime
import json
import os
import re
import sys

try:
    import fcntl
except ImportError:  # a platform without flock: the append is small and
    fcntl = None     # line-sized, the experiment tolerates a torn line

# The two knowledge servers; the server token may carry a suffix
# ("shared-graph-memory.mdbx" surfaces as "shared-graph-memory_mdbx"),
# hence the [A-Za-z0-9_.-]* run before the "__tool" separator. The
# consultation condition is this membership alone: whatever follows the
# separator - a read, a write, a tool added tomorrow - is one kind,
# `consult`. This regex is spelled character-for-character identical to
# the matcher in the installation snippet of skynet/knowledge-gate.md - the
# one classification of what counts as a consultation.
_SERVER_PREFIX_RE = re.compile(
    r"^mcp__(shared-graph-memory[A-Za-z0-9_.-]*"
    r"|codebase-memory[A-Za-z0-9_.-]*)__")

# The edit tools; ApplyPatch may arrive aliased to Write/Edit, the same
# input shape (tool_input.file_path) answers either way.
_EDIT_TOOLS_RE = re.compile(r"^(?:Edit|Write|ApplyPatch)$")

# A session id must be usable as a journal file name without collisions:
# an id with any other character lands in the shared unknown-session file,
# where it can neither be attributed nor separated - no decision is ever
# taken from that file (see handle()).
_SESSION_ID_RE = re.compile(r"[A-Za-z0-9_.-]+")

UNKNOWN_SESSION = "unknown-session"


def state_dir():
    """`~/.cache/skynet-knowledge-gate`, machine-global: the journal is
    keyed by the session id alone, so one journal follows the session
    across every workspace it works in - the root checkout, the worktrees
    - and survives their cleanup (the per-project journal restarted in
    each worktree and denied a consulted session's edit). The premise is
    uniqueness of the id among the sessions of one machine - enough for
    one journal per session; what the subagent sessions carry is still
    unmeasured (the hook section of skynet/knowledge-gate.md)."""
    return os.path.join(os.path.expanduser("~"), ".cache",
                        "skynet-knowledge-gate")


def journal_path(session):
    """The session's journal file; a missing or unusable session id lands
    in the shared unknown-session file - measurement only, never a
    decision input (an unusable id is handled like a missing one)."""
    name = session if session and _SESSION_ID_RE.fullmatch(session) \
        else UNKNOWN_SESSION
    return os.path.join(state_dir(), name + ".jsonl")


def append_line(path, line):
    """One journaled JSON object, locked against parallel hook calls."""
    os.makedirs(os.path.dirname(path), exist_ok=True)
    fd = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_APPEND, 0o644)
    try:
        if fcntl is not None:
            fcntl.flock(fd, fcntl.LOCK_EX)
        os.write(fd, (json.dumps(line, ensure_ascii=False) + "\n")
                 .encode("utf-8"))
        if fcntl is not None:
            fcntl.flock(fd, fcntl.LOCK_UN)
    finally:
        os.close(fd)


def read_lines(path):
    """The journal's parsed lines; a missing file is an empty history."""
    try:
        with open(path, encoding="utf-8", errors="replace") as f:
            out = []
            for line in f:
                line = line.strip()
                if not line:
                    continue
                try:
                    item = json.loads(line)
                except ValueError:
                    continue
                if isinstance(item, dict):
                    out.append(item)
            return out
    except OSError:
        return []


def classify(tool_name):
    """'consult' for a tool of the two knowledge servers, None for every
    other tool - the deny condition is the server membership alone, so a
    tool of a known server answers 'consult' whatever it does, and a tool
    added to a server tomorrow answers 'consult' without a change here."""
    return "consult" if _SERVER_PREFIX_RE.match(tool_name) else None


def inside(path, directory):
    """Whether `path` sits inside `directory`; both are absolutized and
    `~`-expanded here, the caller may pass anything."""
    path = os.path.abspath(os.path.expanduser(path))
    directory = os.path.abspath(os.path.expanduser(directory))
    return path == directory or path.startswith(directory + os.sep)


def deny_reason():
    """The text the denied model sees: it names the rule and the servers
    whose call lifts the deny."""
    return ("the knowledge gate: consult the knowledge stores before the "
            "first edit of this session - AGENTS.md (\"Interrelations: "
            "enumerate, respect, record\", \"Recorded knowledge\"); one "
            "call to any tool of the knowledge servers - "
            "mcp__shared-graph-memory_mdbx__* (lookup / recall / search, "
            "cg_callers_of, ...) or mcp__codebase-memory-mcp__* "
            "(trace_path / search_graph, ...) - lifts the deny")


def handle(event, payload):
    """One hook invocation: (stdout_text, journaled_line_or_None)."""
    tool = payload.get("tool_name") if isinstance(payload, dict) else None
    tool = tool if isinstance(tool, str) else ""
    line = {
        "ts": datetime.datetime.now(datetime.timezone.utc)
              .isoformat(timespec="milliseconds"),
        "event": event,
        "kind": "",
        "tool": tool,
    }
    if event == "PreToolUse":
        if classify(tool):
            line["kind"] = "consult"
            return None, line
        if _EDIT_TOOLS_RE.match(tool):
            path = None
            tool_input = payload.get("tool_input") \
                if isinstance(payload, dict) else None
            if isinstance(tool_input, dict) \
                    and isinstance(tool_input.get("file_path"), str):
                path = tool_input["file_path"]
            if path and inside(path, state_dir()):
                # the gate's own journal: an edit there is the experiment
                # writing, not a task edit - skip silently
                return None, None
            session = payload.get("session_id") \
                if isinstance(payload, dict) else None
            if not isinstance(session, str) \
                    or not _SESSION_ID_RE.fullmatch(session):
                # a missing or unusable session id (a character outside
                # [A-Za-z0-9_.-] - two such ids would share one journal
                # file): journaled unknown, no decision taken - the gate
                # fails open, it does not deny
                line["kind"] = "unknown"
                return None, line
            consulted = any(item.get("kind") == "consult"
                            for item in read_lines(journal_path(session)))
            if not consulted:
                # the denied attempt is journaled: the false-denial
                # rollback trigger stays measurable
                return json.dumps({
                    "hookSpecificOutput": {
                        "hookEventName": "PreToolUse",
                        "permissionDecision": "deny",
                        "permissionDecisionReason": deny_reason(),
                    },
                }), dict(line, kind="denied")
            line["kind"] = "edit"
            return None, line
        return None, None
    if event == "SessionStart":
        line["kind"] = "start"
        return None, line
    if event == "Stop":
        session = payload.get("session_id") \
            if isinstance(payload, dict) else None
        items = read_lines(journal_path(session))
        counts = {kind: sum(1 for i in items if i.get("kind") == kind)
                  for kind in ("consult", "denied", "unknown")}
        line["kind"] = "summary"
        line["tool"] = ("consult=%d,denied=%d,unknown=%d"
                        % (counts["consult"], counts["denied"],
                           counts["unknown"]))
        return None, line
    line["kind"] = "unknown"
    return None, line


def main():
    try:
        payload = json.load(sys.stdin)
    except ValueError:
        payload = {}
    if not isinstance(payload, dict):
        payload = {}
    event = payload.get("hook_event_name")
    if not isinstance(event, str) or not event:
        event = "Unknown"
    session = payload.get("session_id")
    session = session if isinstance(session, str) else None
    out = None
    try:
        out, line = handle(event, payload)
        if line is not None and line.get("kind"):
            append_line(journal_path(session), line)
    except Exception as e:  # the gate fails open: a broken journal or an
        # unexpected input shape must never block a session
        sys.stderr.write("knowledge-gate: the failure is ignored (%s)\n" % e)
        out = None
    if out:
        sys.stdout.write(out + "\n")
    # every path exits 0: the deny travels in the JSON decision, an error
    # must not block the session
    return 0


if __name__ == "__main__":
    sys.exit(main())
