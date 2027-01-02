"""Tests of the knowledge gate hook (skynet/hooks/knowledge_gate.py -
skynet/knowledge-gate.md, `@anchor:agents-swarm-knowledge-gate-hook`, issue
https://github.com/Mithril-mine/libmdbx-devel/issues/1231): the first edit
of a session is denied until one call to either knowledge server happened
(the denial is the JSON decision with the reason, the exit code stays 0,
the attempt is journaled as `denied`); the consultation condition is the
server membership alone - every tool of either server is one kind,
`consult` (a read or a write of the store counts the same, a tool added
tomorrow needs no change here), any other tool is no consultation; after
the consult the edits pass and are journaled; an edit call without a
session id - or with an id carrying a character outside
[A-Za-z0-9_.-] - fails open (an unknown line, never a deny, and no
decision is ever taken from the shared fallback file: a consult under an
unusable id does not lift another id's deny); the Stop event answers with
the summary line of the raw counts (consult, denied, unknown); an unknown
event and malformed inputs fail open (exit 0, no output, an unknown
line); a path inside the state directory is skipped, a sibling under .cache
and a path outside the state directory obey the same rule; the journal
follows the session, not the workspace - a consultation made in one
workspace lifts the deny in another (the false-denial lesson of
2026-12-28); an ApplyPatch without an extractable path applies the rule
too. The cases, named for
the check at the bottom of this file:
test_edit_denied_before_consultation,
test_edit_allowed_after_consultation,
test_journal_follows_the_session_not_the_workspace,
test_store_tool_line_fields,
test_store_write_also_consults, test_server_membership_is_the_classification,
test_stop_summary_counts, test_edit_without_session_fails_open,
test_unusable_session_id_is_no_decision_input,
test_sibling_state_path_stays_fenced, test_unknown_event_is_logged,
test_state_dir_path_is_skipped, test_path_outside_state_dir_is_denied,
test_applypatch_without_path, test_malformed_inputs_fail_open,
test_docstring_enumerates_every_case.
Run: python3 -m pytest skynet/hooks/test_knowledge_gate.py -q"""

import importlib.util
import json
import os
import subprocess
import sys
import tempfile

_here = os.path.dirname(os.path.abspath(__file__))
_spec = importlib.util.spec_from_file_location(
    "knowledge_gate_under_test", os.path.join(_here, "knowledge_gate.py"))
kg = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(kg)

HOOK = os.path.abspath(os.path.join(_here, "knowledge_gate.py"))


def run_hook(payload, home, raw=None, workspace=None):
    """One hook invocation as the harness makes it: the JSON on stdin, the
    synthetic home; `workspace` sets the canary workspace variable
    (HARNESS_PROJECT_DIR) to a path the journal must NOT follow - the
    journal is machine-global, keyed by the session id alone. Returns
    (done, state_dir)."""
    state = os.path.join(home, ".cache", "skynet-knowledge-gate")
    env = dict(os.environ)
    env["HOME"] = home
    # the canary spelling of the workspace project-dir variable: the
    # incident's variable class; the script reads no environment
    env["HARNESS_PROJECT_DIR"] = workspace if workspace is not None \
        else os.path.join(home, "workspace")
    stdin = raw if raw is not None else json.dumps(payload).encode("utf-8")
    done = subprocess.run([sys.executable, "-I", HOOK], input=stdin,
                          capture_output=True, env=env)
    return done, state


def journal(state, session):
    path = os.path.join(state, session + ".jsonl")
    if not os.path.exists(path):
        return []
    with open(path, encoding="utf-8") as f:
        return [json.loads(line) for line in f if line.strip()]


def kinds(state, session):
    return [item.get("kind") for item in journal(state, session)]


def test_edit_denied_before_consultation():
    with tempfile.TemporaryDirectory() as home:
        payload = {"session_id": "s1", "hook_event_name": "PreToolUse",
                   "tool_name": "Edit",
                   "tool_input": {"file_path": "/tmp/elsewhere/src/x.c"},
                   "tool_use_id": "t1"}
        done, state = run_hook(payload, home)
        # the denial is the JSON decision carrying the reason, exit code 0
        assert done.returncode == 0
        assert done.stdout.strip() != b""
        decision = json.loads(done.stdout.decode("utf-8"))
        out = decision["hookSpecificOutput"]
        assert out["hookEventName"] == "PreToolUse"
        assert out["permissionDecision"] == "deny"
        reason = out["permissionDecisionReason"]
        assert "Recorded knowledge" in reason
        assert "mcp__shared-graph-memory_mdbx__*" in reason
        # the denied attempt is journaled (the rollback trigger is
        # measured), but it consults nothing
        assert kinds(state, "s1") == ["denied"]


def test_edit_allowed_after_consultation():
    with tempfile.TemporaryDirectory() as home:
        consult = {"session_id": "s1", "hook_event_name": "PreToolUse",
                   "tool_name": "mcp__shared-graph-memory_mdbx__lookup",
                   "tool_input": {"term": "mresize"}, "tool_use_id": "t1"}
        done, state = run_hook(consult, home)
        assert done.returncode == 0 and done.stdout.strip() == b""
        assert kinds(state, "s1") == ["consult"]
        edit = {"session_id": "s1", "hook_event_name": "PreToolUse",
                "tool_name": "Edit",
                "tool_input": {"file_path": "/tmp/elsewhere/src/x.c"},
                "tool_use_id": "t2"}
        done, state = run_hook(edit, home)
        assert done.returncode == 0 and done.stdout.strip() == b""
        assert kinds(state, "s1") == ["consult", "edit"]


def test_journal_follows_the_session_not_the_workspace():
    # the false-denial lesson (2026-12-28): a session that moves between
    # workspaces keeps one journal - the consultation made in one
    # workspace lifts the deny in another; the canary workspace variable
    # names a path the journal must not follow
    with tempfile.TemporaryDirectory() as home, \
            tempfile.TemporaryDirectory() as other_workspace:
        consult = {"session_id": "s9", "hook_event_name": "PreToolUse",
                   "tool_name": "mcp__shared-graph-memory_mdbx__lookup",
                   "tool_input": {"term": "mresize"}, "tool_use_id": "t1"}
        done, state = run_hook(consult, home)
        assert done.returncode == 0 and done.stdout.strip() == b""
        assert kinds(state, "s9") == ["consult"]
        edit = {"session_id": "s9", "hook_event_name": "PreToolUse",
                "tool_name": "Edit",
                "tool_input": {"file_path": "/tmp/elsewhere/src/x.c"},
                "tool_use_id": "t2"}
        done, state = run_hook(edit, home, workspace=other_workspace)
        assert done.returncode == 0 and done.stdout.strip() == b""
        assert kinds(state, "s9") == ["consult", "edit"]


def test_store_tool_line_fields():
    # a store tool call - a write like safe_store counted the same as a
    # read - is one consult line carrying the tool name and the fields
    with tempfile.TemporaryDirectory() as home:
        store = {"session_id": "s1", "hook_event_name": "PreToolUse",
                 "tool_name": "mcp__shared-graph-memory_mdbx__safe_store",
                 "tool_input": {"key": "fact:osal:mresize"},
                 "tool_use_id": "t1"}
        done, state = run_hook(store, home)
        assert done.returncode == 0 and done.stdout.strip() == b""
        lines = journal(state, "s1")
        assert [i.get("kind") for i in lines] == ["consult"]
        assert lines[0]["tool"].endswith("safe_store")
        assert lines[0]["event"] == "PreToolUse"
        assert set(lines[0]) >= {"ts", "event", "kind", "tool"}


def test_store_write_also_consults():
    # the consultation condition is the server membership: a store write
    # lifts the deny the same way a read does
    with tempfile.TemporaryDirectory() as home:
        store = {"session_id": "s1", "hook_event_name": "PreToolUse",
                 "tool_name": "mcp__shared-graph-memory_mdbx__link",
                 "tool_input": {"subject_key": "fact:osal:mresize",
                                "predicate": "related-to",
                                "object_key": "anchor:dxb-setup-geometry"},
                 "tool_use_id": "t1"}
        done, state = run_hook(store, home)
        assert done.returncode == 0 and done.stdout.strip() == b""
        edit = {"session_id": "s1", "hook_event_name": "PreToolUse",
                "tool_name": "Write",
                "tool_input": {"file_path": "/tmp/elsewhere/src/y.c"},
                "tool_use_id": "t2"}
        done, state = run_hook(edit, home)
        assert done.returncode == 0 and done.stdout.strip() == b""
        assert kinds(state, "s1") == ["consult", "edit"]


def test_server_membership_is_the_classification():
    # every tool of either knowledge server is one kind, consult - a read,
    # a write, a trap-named tracer, a tool added to the server tomorrow;
    # anything outside the two servers is no consultation at all
    for server in ("mcp__shared-graph-memory_mdbx__",
                   "mcp__codebase-memory-mcp__"):
        for name in ("lookup", "recall", "search", "safe_store", "link",
                     "gc", "purge", "trace_path", "search_graph",
                     "db_recover", "brand_new_tool", "some-Hyphen-Tool",
                     "coverage_insert", "cg_callers_of"):
            assert kg.classify(server + name) == "consult", (server, name)
    for name in ("Bash", "Edit", "Write", "ApplyPatch", "NotebookEdit",
                 "mcp__other-server__lookup", "shared-graph-memory__lookup",
                 ""):
        assert kg.classify(name) is None, name


def test_stop_summary_counts():
    with tempfile.TemporaryDirectory() as home:
        seq = [
            {"session_id": "s1", "hook_event_name": "SessionStart"},
            {"session_id": "s1", "hook_event_name": "PreToolUse",
             "tool_name": "mcp__codebase-memory-mcp__trace_path",
             "tool_input": {"function_name": "dxb_setup"},
             "tool_use_id": "t1"},
            {"session_id": "s1", "hook_event_name": "PreToolUse",
             "tool_name": "mcp__shared-graph-memory_mdbx__link",
             "tool_input": {"subject_key": "fact:osal:mresize",
                            "predicate": "related-to",
                            "object_key": "anchor:dxb-setup-geometry"},
             "tool_use_id": "t2"},
            {"session_id": "s1", "hook_event_name": "PreToolUse",
             "tool_name": "Write",
             "tool_input": {"file_path": "/tmp/elsewhere/src/y.c"},
             "tool_use_id": "t3"},
            {"session_id": "s1", "hook_event_name": "Stop"},
        ]
        for payload in seq:
            done, state = run_hook(payload, home)
            assert done.returncode == 0, payload
        # a second Stop repeats the summary (the summary line itself is
        # not counted into it); the summary carries the journal's raw
        # kinds - consult, denied, unknown
        done, state = run_hook(seq[-1], home)
        lines = journal(state, "s1")
        assert [i.get("kind") for i in lines] == \
            ["start", "consult", "consult", "edit", "summary", "summary"]
        assert lines[-1]["tool"] == "consult=2,denied=0,unknown=0"
        assert lines[-2]["tool"] == "consult=2,denied=0,unknown=0"


def test_edit_without_session_fails_open():
    # a valid edit call the gate cannot attribute to a session: an unknown
    # line in the shared fallback file, never a deny
    with tempfile.TemporaryDirectory() as home:
        payload = {"hook_event_name": "PreToolUse", "tool_name": "Edit",
                   "tool_input": {"file_path": "/tmp/elsewhere/src/x.c"},
                   "tool_use_id": "t1"}
        done, state = run_hook(payload, home)
        assert done.returncode == 0 and done.stdout.strip() == b""
        fallback = os.path.join(state, kg.UNKNOWN_SESSION + ".jsonl")
        with open(fallback, encoding="utf-8") as f:
            items = [json.loads(line) for line in f if line.strip()]
        assert [i.get("kind") for i in items] == ["unknown"]


def test_unusable_session_id_is_no_decision_input():
    # a session id with a character outside [A-Za-z0-9_.-] cannot own a
    # journal file: a/1 and a/2 would share one file and a consultation
    # in one would pass for the other. So an unusable id is handled like
    # a missing one: its events are journaled (measurement only), but no
    # decision is ever taken from the shared file - an edit under another
    # unusable id stays fail-open (an unknown line, not an attributed
    # edit), and a valid session's deny is never lifted by it
    with tempfile.TemporaryDirectory() as home:
        consult = {"session_id": "a/1", "hook_event_name": "PreToolUse",
                   "tool_name": "mcp__shared-graph-memory_mdbx__lookup",
                   "tool_input": {"term": "mresize"}, "tool_use_id": "t1"}
        done, state = run_hook(consult, home)
        assert done.returncode == 0 and done.stdout.strip() == b""
        fallback = os.path.join(state, kg.UNKNOWN_SESSION + ".jsonl")
        with open(fallback, encoding="utf-8") as f:
            items = [json.loads(line) for line in f if line.strip()]
        assert [i.get("kind") for i in items] == ["consult"]
        edit_other = {"session_id": "a/2", "hook_event_name": "PreToolUse",
                      "tool_name": "Edit",
                      "tool_input": {"file_path": "/tmp/elsewhere/x.c"},
                      "tool_use_id": "t2"}
        done, state = run_hook(edit_other, home)
        # fail-open: no deny, and the shared consult did not become this
        # id's consultation - the line is an unknown, not an edit
        assert done.returncode == 0 and done.stdout.strip() == b""
        with open(fallback, encoding="utf-8") as f:
            items = [json.loads(line) for line in f if line.strip()]
        assert [i.get("kind") for i in items] == ["consult", "unknown"]
        # a valid session with no consultation of its own is denied: the
        # shared file never feeds a decision
        edit_valid = {"session_id": "s1", "hook_event_name": "PreToolUse",
                      "tool_name": "Edit",
                      "tool_input": {"file_path": "/tmp/elsewhere/y.c"},
                      "tool_use_id": "t3"}
        done, state = run_hook(edit_valid, home)
        decision = json.loads(done.stdout.decode("utf-8"))
        assert decision["hookSpecificOutput"]["permissionDecision"] == "deny"
        assert kinds(state, "s1") == ["denied"]


def test_sibling_state_path_stays_fenced():
    # only the state directory itself is skipped: a sibling under .cache
    # stays under the rule
    with tempfile.TemporaryDirectory() as home:
        target = os.path.join(home, ".cache", "wt", "other", "x.c")
        payload = {"session_id": "s1", "hook_event_name": "PreToolUse",
                   "tool_name": "Edit",
                   "tool_input": {"file_path": target}, "tool_use_id": "t1"}
        done, state = run_hook(payload, home)
        assert done.returncode == 0
        decision = json.loads(done.stdout.decode("utf-8"))
        assert decision["hookSpecificOutput"]["permissionDecision"] == "deny"
        assert kinds(state, "s1") == ["denied"]


def test_unknown_event_is_logged():
    with tempfile.TemporaryDirectory() as home:
        payload = {"session_id": "s1", "hook_event_name": "Whatever",
                   "tool_name": "Bash"}
        done, state = run_hook(payload, home)
        assert done.returncode == 0 and done.stdout.strip() == b""
        assert kinds(state, "s1") == ["unknown"]


def test_state_dir_path_is_skipped():
    with tempfile.TemporaryDirectory() as home:
        state = os.path.join(home, ".cache", "skynet-knowledge-gate")
        target = os.path.join(state, "s1.jsonl")
        payload = {"session_id": "s1", "hook_event_name": "PreToolUse",
                   "tool_name": "Write",
                   "tool_input": {"file_path": target}, "tool_use_id": "t1"}
        done, state = run_hook(payload, home)
        # no denial (the gate does not fence its own journal) and no edit
        # line: a skipped call is neither a denial nor a counted edit
        assert done.returncode == 0 and done.stdout.strip() == b""
        assert kinds(state, "s1") == []


def test_path_outside_state_dir_is_denied():
    # a path under another synthetic home is not inside the state
    # directory: the rule applies
    with tempfile.TemporaryDirectory() as home_a, \
            tempfile.TemporaryDirectory() as home_b:
        payload = {"session_id": "s1", "hook_event_name": "PreToolUse",
                   "tool_name": "Edit",
                   "tool_input": {"file_path": os.path.join(
                       home_b, "src", "x.c")}}
        done, state = run_hook(payload, home_a)
        assert done.returncode == 0
        decision = json.loads(done.stdout.decode("utf-8"))
        assert decision["hookSpecificOutput"]["permissionDecision"] == "deny"
        assert kinds(state, "s1") == ["denied"]


def test_applypatch_without_path():
    # an ApplyPatch (or any edit tool) whose input carries no extractable
    # path: the rule applies - denied while unconsulted, an edit after it
    with tempfile.TemporaryDirectory() as home:
        payload = {"session_id": "s1", "hook_event_name": "PreToolUse",
                   "tool_name": "ApplyPatch", "tool_input": {"patch": "..."},
                   "tool_use_id": "t1"}
        done, state = run_hook(payload, home)
        decision = json.loads(done.stdout.decode("utf-8"))
        assert decision["hookSpecificOutput"]["permissionDecision"] == "deny"
        consult = {"session_id": "s1", "hook_event_name": "PreToolUse",
                   "tool_name": "mcp__shared-graph-memory_mdbx__recall",
                   "tool_input": {"pattern": "bug:osal:*"}, "tool_use_id":
                   "t2"}
        done, state = run_hook(consult, home)
        assert done.returncode == 0
        done, state = run_hook(payload, home)
        assert done.returncode == 0 and done.stdout.strip() == b""
        assert kinds(state, "s1") == ["denied", "consult", "edit"]


def test_malformed_inputs_fail_open():
    with tempfile.TemporaryDirectory() as home:
        # no session id, no event: unknown lines in the shared fallback
        # file, exit 0, no output, nothing denied
        done, state = run_hook({"tool_name": "Edit",
                                "tool_input": {"file_path": "/tmp/x.c"}},
                               home, raw=b"{}")
        assert done.returncode == 0 and done.stdout.strip() == b""
        # not JSON at all
        done, state = run_hook({}, home, raw=b"not json")
        assert done.returncode == 0 and done.stdout.strip() == b""
        fallback = os.path.join(state, kg.UNKNOWN_SESSION + ".jsonl")
        with open(fallback, encoding="utf-8") as f:
            items = [json.loads(line) for line in f if line.strip()]
        assert [i.get("kind") for i in items] == ["unknown", "unknown"]
        # a malformed form never denies
        assert not any(i.get("kind") == "edit" for i in items)


def test_docstring_enumerates_every_case():
    """The module docstring must name every test of this module: the
    header can never omit a test again."""
    with open(os.path.abspath(__file__), encoding="utf-8") as f:
        module = f.read()
    end = module.index('"""', module.index('"""') + 3) + 3
    header = module[:end]
    for line in module.splitlines():
        if line.startswith("def test_"):
            name = line[4:line.index("(")]
            assert name in header, "the module docstring does not name " + name
