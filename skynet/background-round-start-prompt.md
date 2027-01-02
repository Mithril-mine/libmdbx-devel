<!-- @anchor: background-round-start-prompt -->
# The `skynet-schedule` automation — the fixed start prompt

The ZCode automation `skynet-schedule` launches the background round by the
fixed start prompt below. The task the prompt names lives in git —
[skynet/background-round-task.md](background-round-task.md),
`@anchor:background-round-task` — and is edited as needed: the owner edits
the task file, the start prompt stays fixed. The environment specifics the
prompt defers to the automation's configuration (the host access, the local
notes) are not part of the repository.

The start prompt, verbatim:

```
In the worktree `skynet-schedule` of this repository: `git checkout master && git pull`, then read and execute the task described in `skynet/background-round-task.md` (`@anchor:background-round-task`); follow `AGENTS.md`, `skynet/AGENTS-swarm.md` and `skynet/background-round.md`. Environment specifics (host access, local notes) come from this automation's configuration.
```
