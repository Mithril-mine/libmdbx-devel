# Interrelations codex — enumerate, respect, record

> The working details of `AGENTS.md` ("Interrelations: enumerate, respect,
> record", `@anchor:agents-md-interrelations`): that file states the core and
> names the kinds; this file carries the kinds table with where to look, the
> scope of an enumeration, the limits of the code graph, the three levels of
> recording and the anchor grammar.

## The kinds and where to look

| Kind | What is enumerated | Where to look |
|---|---|---|
| Callers | internal and public callers, `mdbx.h` inline wrappers, the C++ layer, callbacks, function pointers | `cg_callers_of`, `detect_changes`, `git grep` |
| Twins | the same rule on the other legs — platform/OS flavor, DBI flags, RO/RW, 32/64-bit, nested/outer, `stable`/`lts` | code style codex 8.3, 8.6 |
| Stated contracts | every sentence on the changed behaviour — `mdbx.h`, `mdbx++/`, engineering docs, ChangeLog | `git grep` over both API layers |
| Shared state | other setters, clearers, readers of the field, flag, lock, counter; its state machine | `git grep` of the field; the lemma naming its sites |
| Units and layouts | the converters already present; struct and on-disk layout with `STATIC_ASSERT`s | code style codex 8.3 |
| Pinning tests | tests, golden files, stubs; the CI cells reaching them | `coverage_symbols`, `ctest -N -L` |
| Build structure | CMake registration, amalgamation, lint pins, timeouts manifest, CI cells | tests/AGENTS.md, `@anchor:tests-agents-md-coverage-honesty` |
| Recorded knowledge | stored decisions, facts, bugs, procedures | shared graph memory `search`/`recall`/`graph` ([skynet/AGENTS-swarm.md](../../skynet/AGENTS-swarm.md), "The MCP servers"); tracker — `gh issue list --search`, `gh pr list --search`, issues a related item links; [skynet/knowledge-map.md](../../skynet/knowledge-map.md) |


## The scope of an enumeration

- **A local fix** names its callers, its twins and the tests that pin it; a
  change to a contract, a state machine, a public behaviour or a build
  structure enumerates every kind; in doubt, the larger. A task handed to
  another agent carries the enumeration of its slice.
- **The code graph is the start, not the end**: it sees direct calls only;
  macros, function pointers and the bodies of inactive configurations are
  enumerated by reading, and an enumeration stops at the public boundary only
  when the inline wrappers and the C++ layer are counted — the enumeration of
  one behaviour that counted the internal callers only missed its seven public
  entry points.

## Recording: the three levels

- **Record what was discovered**, the day it is discovered — what the author
  had to find out to make a change is the cheapest documentation; what is
  worth a record is the criterion of "Nothing is learned twice" in §15 — at
  three levels that point to each other. The canon of the knowledge process —
  the lifecycle of a record, its delivery to the point of use, the two loops,
  the metrics — is [skynet/knowledge-codex.md](../../skynet/knowledge-codex.md):
  - *at the site*: a comment names the other end and cites the canonical
    statement, so the reader of the code finds the link without leaving the
    file;
  - *in the engineering documentation*: the full statement under its own
    descriptive name (§13) — an invariant or a contract as a lemma of
    `libmdbx-invariants/` or `module-interfaces.md` that lists its sites, an
    algorithm in the deep-dive or the engineering document of its area, a
    testing trap in `tests/AGENTS.md`. The name is the join key: the sites
    cite it, `git grep` finds them all;
  - *in the shared graph memory* — a record whose key follows the store's
    grammar and whose summary is in the slug language (§13), pointing at the
    git-held statement and linked to the keys of what it relates — records
    and code symbols — so that a walk from either end finds it
    ([skynet/AGENTS-swarm.md](../../skynet/AGENTS-swarm.md), "The MCP servers").

## The anchor grammar

- **A place inside a function or a section of a document is named by an
  explicit code anchor, never by a line number or a section number**: the
  source carries a tag — a comment alone on the line right before the place,
  `/* @anchor: slug */` or `// @anchor: slug` in C/C++, a hash comment of the
  same shape in Python, CMake, YAML, shell and make, an HTML comment right
  above the heading in a document — and the citing text names the document
  beside a code span of `@anchor:` and the slug. The slug is `[a-z0-9-]+`,
  unique in the repository, named by meaning (§13) and carrying the prefix of
  its area, e.g. `cursor-put-alldups-seek`; a whole function is cited by its
  name. A tag stays out of Doxygen comments — the strict audit fails on an
  unknown command. The scanner `tools/scan_anchors.py` of the memory module
  ([skynet/AGENTS-swarm.md](../../skynet/AGENTS-swarm.md), "The MCP servers")
  is the grammar: it builds the registry, refuses a malformed or duplicate
  tag, resolves every reference of the documents and of the source comments
  (`--check`; a CI gate) and rejects a new reference to a line number
  (E_LINE_REF) or to a section of a document by number (E_SECTION_REF)
  outside the exclusion lists, which only shrink; the section-reference list
  exempts a listed file from references to other documents only, never from
  a reference to either guideline file; the generated exports of the store
  stay exempt forever. A citation that runs over several numbers is replaced
  as a whole in one edit: after a partial replacement the gate no longer
  sees the residual number. In the store the registry is the table
  `anchors`, and `anchor:{slug}` is a node a record links to
  (`link(record, "related-to", "anchor:<slug>")`). A line number appears
  only in generated tables.

## Statements and proofs

- **A non-trivial algorithm is stated, not left to reverse-engineering**: a
  protocol, a state machine or a hand-tuned loop carries the idea and the
  invariants it relies on in a comment block at its entry point; the full
  derivation lives in the documentation, and the code points to it.
- **A record cites what proves it** — a test, an assertion, a commit, an issue.
  A guess is an open question in the document's known gaps (§10), never a fact
  in its text.
