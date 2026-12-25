#!/usr/bin/env python3
"""The level-1 external observer of the io-budget unit (the strace totals
tier of docs/engineering/io-durability.md, the counting tools of
`@anchor:io-budget-tools` and the recipe `@anchor:io-budget-recipe`; the
methodology of https://github.com/Mithril-mine/libmdbx-devel/issues/1015).

Runs the io-budget unit's gtest binary under `strace -c` (the process totals
of the I/O- and durability-related syscalls) and compares the totals against
this driver's own compact expectation table - the reconciled engine budget
of the unit (tests/ut/durability/io-budget.c++, its io_budget_rows control
table and the unit's record file carry the per-phase derivations; the totals
below are their process-wide sum). Exact equality on the sync-class totals
(the recipe's second tier: "sync-class syscall counts in the strace totals
are deterministic by construction"); a range only for the write-call class,
which the doc itself budgets as "1..dirty_pages per commit" - the batch
splitting of the engine's io-ring (src/page-iov.c) makes the exact number a
page-contiguity property, not a mode property. A second, full trace of the
same legs checks the growth offsets: each growth step allocates only the
added space, never again from offset 0 (check_growth_offsets()).

Usage:
  io_budget_strace.py <gtest-binary>
    runs the platform's io_budget legs (the negative gtest filter excludes
    the legs whose budget rows another platform's tier owns - the Windows
    leg on POSIX hosts) under strace; prints the expected/actual table;
    exit 0 on match, non-zero on
    a mismatch, and 0 with a SKIP line when the environment cannot carry
    the counting (no strace-grade kernel, an in-core/tmpfs working
    directory, a filesystem without fallocate, a LeakSanitizer build).
  io_budget_strace.py --self-test
    parses the embedded crafted strace summaries (both summary shapes and
    an EINTR-retried fdatasync row) and asserts the totals - the parser's
    own proof, no tools required.

The traced child runs with MDBX_IOBUDGET_COSTS=0 (the unit's cost/perf
scenes distort under strace) and keeps the probe/pgop/device channels as
they are - none of them issues traced syscalls.

Per-scenario derivations behind the totals (x2 for the unit's two workload
repeats, `@anchor:io-budget-recipe` repeat rule; 8 scenarios: the
{explicit-write fd, WRITEMAP} legs x {durable, nometasync, safe-nosync,
utterly-nosync}):

  open (every scenario): the lck init pays msync(MS_SYNC) + the size leg's
      fsync (the lck-init osal_msync of lck_setup_locked(), src/lck.c), the
      creation pays fallocate+ftruncate of the lck region and of the
      datafile (osal_mmap's SETLENGTH leg), the dxb_setup filesize
      reconcile (src/dxb.c) is a no-op syscall-wise, and the initial meta
      image is one pwrite;
  small commits (x50): WRITEMAP durable 2 x msync(MS_SYNC) per commit,
      WRITEMAP nometasync 1 (one commit takes skip_lastmeta_sync in
      dxb_sync_locked()), WRITEMAP safe/utterly 0 (the engine forces
      MDBX_NOMETASYNC in combine_durability_flags(), src/cogs.c);
      explicit-write durable ~0 (the POSIX dsync_fd write-through routing,
      the dsync-handle setup of env_open(), src/env.c; two outlier commits
      pay fdatasync), explicit-write nometasync 1 x fdatasync per commit
      minus the free first commit; the UTTERLY wipe-steady adds one sync
      (the gc-wipe-steady branch of gc_alloc_ex(), src/gc-get.c);
  growing commit: one fallocate+ftruncate pair (one growth step covers the
      transaction, the gc_alloc_ex() no_gc branch), explicit-write durable/
      nometasync 1 x fsync (step 1, the SIZE bit), WRITEMAP durable 2 x
      msync + the size fsync, WRITEMAP nometasync 1 x msync + the size
      fsync, the SAFE gc-make-steady checkpoint (src/gc-get.c) 1 sync;
  forced sync: durable 0 (env_sync bails out), explicit-write nometasync 2
      x fdatasync, WRITEMAP nometasync 1 x msync (meta_sync() via the
      meta_sync tail of env_sync(), src/env.c), SAFE/UTTERLY 2 syncs of
      their transport;
  close: no flush (master), and the lck teardown truncates the lock file
      with a direct ftruncate(lck, 0) once the pages are synced
      (lck_destroy(), src/lck-posix.c).

Kernel note: osal_fsetsize() works around an old ext4 bug with an extra
fdatasync on kernels below 5.11 (src/osal/posix/osal-file.c, the
fstatfs/EXT4 branch); this driver skips on such kernels instead of
budgeting the quirk.
"""

import glob
import os
import re
import shutil
import subprocess
import sys

# The expectation table: syscall class -> (expected, kind).
# kind EXACT = the recipe's equality tier; kind RANGE = the doc's
# write-call tier, the pair is (lower, upper) of the combined
# pwrite/pwritev volume.
SYNC_CLASSES = ("fdatasync", "fsync", "msync", "sync_file_range")
EXACT_TOTALS = {
    # per workload run (x2 repeats in the totals): the WRITEMAP leg pays 0
    # (its syncs are msyncs); the explicit-write leg pays durable 2 (the
    # dsync_fd write-through outliers), nometasync 49 + 2 forced, safe
    # 0 growing + 1 forced, utterly 1 wipe + 2 forced = 58 per run.
    "fdatasync": 116,
    # per workload run: the lck init's size-leg fsync (1 per scenario = 8),
    # the WRITEMAP SIZE shapes (durable growing, nometasync growing, safe
    # forced = 3), and the explicit-write growing/forced fsyncs (durable
    # growing, nometasync growing, safe forced = 3): 14 per run.
    "fsync": 28,
    # WRITEMAP: durable 103, nometasync 52, safe 4, utterly 4 per run (lck
    # init 1 + the commit rows); fd legs: 1 per scenario (the lck init).
    "msync": 334,
    # flushmode-only primitive, master never issues it.
    "sync_file_range": 0,
    # every scenario: the lck region, the datafile creation and one growth
    # step = 3 fallocate per workload run.
    "fallocate": 48,
    # the same three + the close-time lck ftruncate of lck_destroy()
    # (src/lck-posix.c) = 4 ftruncate per workload run.
    "ftruncate": 64,
}
# The write-call tier: the doc budgets "1..dirty_pages per commit". Lower:
# one write call per commit of the explicit-write scenarios at least (4
# scenarios x 2 repeats x 53 commits); upper: the same commits with the
# workload's dirty-page worst case plus meta writes, plus the growing
# transaction's batch, with slack for the io-ring's iovec splitting.
WRITE_CALL_RANGE = (424, 2500)
# The growth steps of the growth-offset tier: the one growing commit per
# workload run, 8 scenarios x 2 repeats.
GROWTH_STEPS = 16

# The per-architecture syscall names differ (x86-64/aarch64 carry pwrite64,
# the 32-bit legs pwrite/pwritev2 and ftruncate64): strace rejects a name it
# does not know, so the set is probed once and the classes fold the
# aliases together when parsing.
TRACE_CANDIDATES = ("fdatasync", "fsync", "msync", "sync_file_range",
                    "pwrite64", "pwrite", "pwritev", "pwritev2",
                    "fallocate", "ftruncate", "ftruncate64")
WRITE_CLASSES = ("pwrite64", "pwrite", "pwritev", "pwritev2")
FTRUNCATE_CLASSES = ("ftruncate", "ftruncate64")

# The legs the Linux strace tier runs: the writemap + file_io legs. The
# Windows leg's rows are the win cells' tier (the classifier grades + pgop
# channels are unavailable under strace), and the strace tier itself is
# Linux-scoped (the doc's counting-tools section) - non-Linux hosts skip.
LEG_EXCLUSIONS = ("io_budget.windows_leg",)


def leg_exclusions():
    return LEG_EXCLUSIONS if sys.platform == "linux" else ()


def probe_trace_set(candidates=TRACE_CANDIDATES):
    known = []
    for name in candidates:
        probe = subprocess.run(["strace", "-c", "-f", "-e", "trace=%s" % name, "/bin/true"],
                               capture_output=True, text=True)
        if "invalid system call" not in probe.stderr and probe.returncode == 0:
            known.append(name)
    return known

def fail(message):
    print("FAIL: %s" % message)
    sys.exit(1)


def skip(message):
    # the ctest entry carries SKIP_RETURN_CODE 77 (portable to the project's
    # CMake minimum, unlike SKIP_REGULAR_EXPRESSION): ctest records Skipped
    print("SKIP: %s" % message)
    sys.exit(77)


def kernel_at_least(major, minor):
    release = os.uname().release.split("-")[0]
    match = re.match(r"^(\d+)\.(\d+)", release)
    if not match:
        return False
    return (int(match.group(1)), int(match.group(2))) >= (major, minor)


def cwd_filesystem_type():
    """The filesystem type of the working directory, `stat -f -c %T` (the
    same detection the blktrace script uses; statvfs.f_fsid is zeroed on
    tmpfs and is useless here)."""
    try:
        probe = subprocess.run(["stat", "-f", "-c", "%T", os.getcwd()],
                               capture_output=True, text=True)
    except FileNotFoundError:
        return None  # stat(1) is unavailable: the caller skips
    if probe.returncode != 0:
        return "unknown"
    return probe.stdout.strip()


def cwd_fallocate_capable():
    """True when the working directory's filesystem can fallocate: the
    engine sizes the datafile through fallocate()+ftruncate
    (osal_fsetsize), and a filesystem without the support moves the counts
    (an extra ftruncate/EOPNOTSUPP fallback)."""
    scratch = os.path.join(os.getcwd(), ".io-budget-fallocate-probe")
    try:
        handle = os.open(scratch, os.O_CREAT | os.O_WRONLY | os.O_TRUNC, 0o600)
        try:
            os.posix_fallocate(handle, 0, 4096)
        finally:
            os.close(handle)
        return True
    except OSError:
        return False
    finally:
        # best-effort cleanup of the probe's own scratch file: an unlink
        # failure has nothing actionable (the file is recreated next run)
        try:
            os.unlink(scratch)
        except OSError:
            pass


def parse_strace_summary(text, known_names):
    """Parses `strace -c`'s summary into {syscall: calls}, strictly by the
    field count of each row:

      99,33    0,004308    13    326    msync            (5 fields, no
      errors column: the calls count is field [-2])
      0,00     0,000000     0     2      1  fdatasync    (6 fields, with an
      errors column - an EINTR-retried call: the calls count is field [-3])

    The last field is always the syscall name; anything that does not match
    one of the two shapes (or names a syscall outside `known_names`) is
    skipped, so the header/separator rows pass through harmlessly. The
    decimal separators follow the locale and live in the ignored fields;
    LC_ALL=C is set for the run anyway."""
    totals = {}
    for line in text.splitlines():
        parts = line.split()
        if len(parts) < 2:
            continue
        name = parts[-1]
        if name not in known_names:
            continue
        if len(parts) == 5 and parts[-2].isdigit():
            totals[name] = int(parts[-2])
        elif len(parts) == 6 and parts[-3].isdigit():
            totals[name] = int(parts[-3])
    return totals


# The crafted captures of --self-test: the two summary shapes and the
# EINTR'd row, with the totals the parser must answer.
SELF_TEST_CAPTURE = """% time     seconds  usecs/call     calls    errors syscall
------ ----------- ----------- --------- --------- ----------------
  99,33    0,004308          13       326           msync
   0,45    0,000019           3         6           ftruncate
   0,22    0,000009           2         4      1      fdatasync
   0,00    0,000000           0         2           sync_file_range
------ ----------- ----------- --------- --------- ----------------
100,00    0,004337          12       338    1      total
"""
SELF_TEST_EXPECTED = {"msync": 326, "ftruncate": 6, "fdatasync": 4,
                      "sync_file_range": 2}


# The growth-offset tier: a growth step of osal_fsetsize() allocates only the
# added space, so a fallocate() on a file this trace has already sized starts
# at that size; going back to offset 0 makes tmpfs walk every page of the file
# at each step. The full trace (not -c) names each call's arguments.
OFFSET_TRACE_CANDIDATES = ("open", "openat", "close", "fallocate", "ftruncate", "ftruncate64")
CALL_LINE = re.compile(r"^(\w+)\((.*)\)\s+= (-?\d+)")
UNFINISHED_LINE = re.compile(r"^(\w+)\((.*) <unfinished \.\.\.>$")
RESUMED_LINE = re.compile(r"^<\.\.\. (\w+) resumed>(.*)\)\s+= (-?\d+)")
QUOTED_PATH = re.compile(r'"((?:[^"\\]|\\.)*)"')


def check_growth_offsets(text):
    """Parses a `strace -f -o` trace into (checked, violations): a fallocate
    on a path whose size the trace knows from an earlier ftruncate on the
    same open must start at that size. The size is forgotten at every open
    of the path, so a re-created file starts unknown. Calls split by -f
    into <unfinished ...>/<... resumed> halves are joined per pid."""
    fd_path = {}
    path_size = {}
    pending = {}
    checked = 0
    violations = []
    for line in text.splitlines():
        head, _, rest = line.partition(" ")
        pid = head if head.isdigit() else ""
        if not pid:
            rest = line
        rest = rest.strip()
        match = UNFINISHED_LINE.match(rest)
        if match:
            pending[pid] = (match.group(1), match.group(2))
            continue
        match = RESUMED_LINE.match(rest)
        if match:
            name, args = pending.pop(pid, (match.group(1), ""))
            args, rc = args + match.group(2), int(match.group(3))
        else:
            match = CALL_LINE.match(rest)
            if not match:
                continue
            name, args, rc = match.group(1), match.group(2), int(match.group(3))
        if rc < 0:
            continue
        if name in ("open", "openat"):
            path = QUOTED_PATH.search(args)
            if path:
                fd_path[rc] = path.group(1)
                path_size.pop(path.group(1), None)
            continue
        fields = [field.strip() for field in args.split(",")]
        if not fields[0].isdigit():
            continue
        path = fd_path.get(int(fields[0]))
        if name == "close":
            fd_path.pop(int(fields[0]), None)
        elif path is None:
            continue
        elif name.startswith("ftruncate"):
            path_size[path] = int(fields[1])
        elif name == "fallocate" and len(fields) == 4:
            known = path_size.get(path)
            if known:
                checked += 1
                if int(fields[2]) != known:
                    violations.append(line)
    return checked, violations


SELF_TEST_GROWTH_TRACE = """101 openat(AT_FDCWD, "db/mdbx.dat", O_RDWR|O_CREAT, 0644) = 5
101 fallocate(5, 1, 0, 1048576) = 0
101 ftruncate(5, 1048576) = 0
102 fallocate(5, 1, 1048576, 1048576 <unfinished ...>
101 fallocate(5, 1, 0, 3145728) = 0
102 <... fallocate resumed>) = 0
101 close(5) = 0
101 openat(AT_FDCWD, "db/mdbx.dat", O_RDWR|O_CREAT, 0644) = 6
101 fallocate(6, 1, 0, 1048576) = 0
"""


def self_test(loud=True):
    # the caller passes only real syscall names, so the total row is
    # skipped by the name check itself (the parser's known-names contract)
    parsed = parse_strace_summary(SELF_TEST_CAPTURE, set(TRACE_CANDIDATES))
    ok = True
    for name, expected in SELF_TEST_EXPECTED.items():
        actual = parsed.get(name)
        if actual != expected:
            print("FAIL: %s parsed as %r, expected %d" % (name, actual, expected))
            ok = False
    if "total" in parsed:
        print("FAIL: the total row leaked into the per-call counts")
        ok = False
    checked, violations = check_growth_offsets(SELF_TEST_GROWTH_TRACE)
    if checked != 2 or violations != ["101 fallocate(5, 1, 0, 3145728) = 0"]:
        print("FAIL: the growth trace parsed as checked=%d, violations=%r" % (checked, violations))
        ok = False
    if not ok:
        sys.exit(1)
    if loud:
        print("self-test: the parser answers the crafted summaries correctly "
              "(the no-errors shape, the errors-column shape, the EINTR'd "
              "fdatasync row, the total row skipped) and the crafted growth "
              "trace (a resumed tail-only step, a step back at zero, a "
              "re-opened file)")
    return True


def main():
    # --self-test works in BOTH advertised forms: standalone (exit 0 after
    # the parser proof) and after the gtest-binary path (the proof runs,
    # then the trace proceeds)
    if "--self-test" in sys.argv[1:]:
        self_test()
        if len(sys.argv) == 2:
            sys.exit(0)
    if sys.platform != "linux":
        skip("the strace tier is Linux-scoped (the budget tables it answers "
             "are the Linux/Android columns); this host is %s" % sys.platform)
    # the parser preflight of every run: a parsing bug must fail loudly
    # here, not masquerade as a totals mismatch three steps later
    self_test(loud=False)
    if len(sys.argv) < 2:
        print("usage: io_budget_strace.py <gtest-binary> [--self-test]")
        return 2
    binary = sys.argv[1]
    if not os.path.isfile(binary) or not os.access(binary, os.X_OK):
        fail("the gtest binary is missing or not executable: %s" % binary)
    if shutil.which("strace") is None:
        skip("strace is not installed")
    if not kernel_at_least(5, 11):
        skip("kernel %s lacks the fdatasync-free fsetsize path (the ext4 "
             "workaround of osal_fsetsize() would add an off-budget "
             "fdatasync per size change)" % os.uname().release)
    fs_type = cwd_filesystem_type()
    if fs_type is None:
        skip("stat(1) is unavailable: the working directory's filesystem "
             "type cannot be checked, and an in-core/tmpfs cwd would void "
             "the budget")
    if fs_type in ("tmpfs", "ramfs", "overlayfs") or fs_type.startswith("overlay"):
        skip("the working directory sits on %s: the engine would keep the "
             "database in core and no file I/O budget would apply" % fs_type)
    if not cwd_fallocate_capable():
        skip("the working directory's filesystem (%s) cannot fallocate: "
             "the osal_fsetsize sizing counts would not apply" % fs_type)

    child_env = dict(os.environ)
    child_env["MDBX_IOBUDGET_COSTS"] = "0"  # strace distorts timing
    # the ctest entry gives this driver its own working directory (the
    # io-budget-strace-scratch dir), so the traced child's database files
    # cannot collide with the plain unit's - the child just inherits the cwd
    child_env["LC_ALL"] = "C"  # stable column shapes in the summary
    if not child_env.get("MDBX_TST_UNIT_NAME"):
        child_env["MDBX_TST_UNIT_NAME"] = "io-budget-strace"
    # the probes-build ctest entry exports MDBX_PROBES=1 for this driver;
    # with it the probe-class rows must be verified under strace - a
    # "(probes-skip)" in the unit's summary is a coverage-honesty violation
    expects_probes = child_env.get("MDBX_PROBES") == "1"
    trace_set = probe_trace_set()
    if not trace_set:
        skip("strace accepts none of the traced syscall names")
    # The sanitizer builds cannot ride this tier: LeakSanitizer (the ASan
    # builds' exit-time leak check) does not work under ptrace and dies at
    # the child's exit. Probe with a no-work run and skip with the reason -
    # the unit itself runs under ASan via its own ctest entry, only the
    # strace wrapper is incompatible.
    child_env_probe = dict(child_env)
    # merge, do not replace: the ctest chain may have exported its own
    # ASAN_OPTIONS (the APPEND-only chain of cmake/testing.cmake). The
    # probe's own log_path goes last - the sanitizer runtime keeps the last
    # occurrence of a flag - so the death report lands in THIS wrapper's
    # file: with the ctest chain's log_path=asan.log the report is routed
    # into a build-tree file, stderr stays empty and the signature check
    # below would miss the death (the traced unit then dies the same way at
    # its own exit and the skip never happens).
    probe_report = os.path.join(os.getcwd(), ".io-budget-lsan-probe.log")
    child_env_probe["ASAN_OPTIONS"] = (
        child_env.get("ASAN_OPTIONS", "").rstrip(":") +
        ":detect_leaks=1:log_path=" + probe_report).lstrip(":")
    # a leftover of a crashed previous probe: this run owns the name
    for stale in glob.glob(glob.escape(probe_report) + "*"):
        os.unlink(stale)
    probe = subprocess.run(["strace", "-c", "-f", "-e", "trace=%s" % (trace_set[0],),
                            binary, "--gtest_list_tests"],
                           env=child_env_probe, capture_output=True, text=True)
    # the runtime appends .<pid> (and may apply %p) to log_path: the glob
    # gathers whatever this probe wrote, and the files are this run's own
    # litter - read then remove, before any exit path
    reports = glob.glob(glob.escape(probe_report) + "*")
    report_text = ""
    for path in reports:
        try:
            with open(path, "r") as handle:
                report_text += handle.read()
        except OSError:
            # the reports are best-effort diagnostics: an unreadable file
            # loses its part of the signature, the skip decision works off
            # whatever was gathered and must not crash here
            pass
    for path in reports:
        try:
            os.unlink(path)
        except OSError:
            # the litter removal is best-effort: a leftover is harmless
            # (the next run's stale glob removes it), a cleanup failure
            # must not turn the tier red
            pass
    if probe.returncode != 0 and ("LeakSanitizer" in probe.stderr or
                                  "LeakSanitizer" in report_text):
        skip("the traced binary is LeakSanitizer-instrumented (an ASan "
             "build): the exit-time leak check does not work under ptrace, "
             "run the io-budget ctest entry without the strace wrapper "
             "there")
    if probe.returncode != 0:
        # a probe death without the LeakSanitizer signature is a sanitizer
        # or environment failure the traced run would repeat at its own
        # start: fail here with the probe's diagnostics, never proceed to a
        # doomed trace that would be reported as the unit's failure
        sys.stdout.write(probe.stdout[-4000:])
        sys.stderr.write(probe.stderr[-4000:] + report_text[-2000:])
        fail("the LeakSanitizer probe failed without the LeakSanitizer "
             "signature (rc=%d): %s" % (probe.returncode, probe.args))
    strace_output = "%s.strace-summary" % binary
    gtest_filter = "io_budget.*"
    excluded = leg_exclusions()
    if excluded:
        gtest_filter += ":-" + ":".join(sorted(excluded))
    command = ["strace", "-c", "-f",
               "-e", "trace=%s" % ",".join(trace_set),
               "-o", strace_output,
               binary, "--gtest_filter=%s" % gtest_filter]
    try:
        run = subprocess.run(command, env=child_env, capture_output=True, text=True)
        # a non-zero rc is a FAILURE, never a skip - evaluate it (and the
        # probes expectation) before the skipped-leg branch below, so a
        # failing unit run cannot exit 0 as SKIP with its diagnostics lost
        if run.returncode != 0:
            sys.stdout.write(run.stdout[-4000:])
            sys.stderr.write(run.stderr[-4000:])
            fail("the traced unit failed (rc=%d): %s" % (run.returncode, command))
        if expects_probes and "(probes-skip)" in run.stdout:
            fail("the probe channel came back skipped though the bus is "
                 "built in and activated (MDBX_PROBES=1): the probe-class "
                 "rows ran unverified under strace")
        skipped_legs = set(name for name in re.findall(r"\[  SKIPPED \] (\S+)", run.stdout)
                           if "." in name)
        unexpected = skipped_legs - set(excluded)
        if unexpected:
            # a leg outside the platform exclusions skipped at runtime (e.g.
            # the writemap leg on an MDBX_AVOID_MSYNC=1 build): the process
            # totals would be compared against the table that budgets that
            # leg - rescaling is overkill, so skip the driver honestly with
            # the legs named
            skip("the traced unit skipped legs outside this platform's "
                 "exclusions (%s): the totals table answers the legs that "
                 "ran" % ", ".join(sorted(unexpected)))
        with open(strace_output, "r") as handle:
            summary = parse_strace_summary(handle.read(), set(TRACE_CANDIDATES))
    finally:
        # best-effort cleanup of the driver's own temp summary file on EVERY
        # path (skip()/fail() included - they exit through SystemExit, the
        # finally still runs); an unlink failure has nothing actionable (the
        # verdict is printed)
        try:
            os.unlink(strace_output)
        except OSError:
            pass

    def counted(names):
        return sum(summary.get(name, 0) for name in names)

    print("%-22s %10s %10s  %s" % ("syscall class", "expected", "actual", "tier"))
    status = 0
    for name in SYNC_CLASSES + ("fallocate",):
        expected = EXACT_TOTALS[name]
        actual = summary.get(name, 0)
        mark = "" if expected == actual else "  <-- mismatch"
        if expected != actual:
            status = 1
        print("%-22s %10d %10d  exact%s" % (name, expected, actual, mark))
    ftruncate_total = counted(FTRUNCATE_CLASSES)
    expected_ftruncate = EXACT_TOTALS["ftruncate"]
    mark = "" if expected_ftruncate == ftruncate_total else "  <-- mismatch"
    if expected_ftruncate != ftruncate_total:
        status = 1
    print("%-22s %10d %10d  exact%s" % ("ftruncate(+64)", expected_ftruncate, ftruncate_total, mark))

    write_total = counted(WRITE_CLASSES)
    lower, upper = WRITE_CALL_RANGE
    mark = ""
    if not lower <= write_total <= upper:
        mark = "  <-- mismatch"
        status = 1
    print("%-22s %10d %10d  range %d..%d%s" % ("pwrite*(combined)", lower, write_total, lower, upper, mark))
    detail = ", ".join("%s=%d" % (name, summary.get(name, 0)) for name in WRITE_CLASSES if summary.get(name))
    if detail:
        print("  write-call split: %s" % detail)

    unaccounted = sorted(name for name in summary if name not in SYNC_CLASSES and
                         name not in WRITE_CLASSES and name not in FTRUNCATE_CLASSES and
                         name not in ("fallocate", "total"))
    if unaccounted:
        print("  traced but unaccounted: %s" % ", ".join(unaccounted))
    if status:
        fail("the strace totals do not match the reconciled budget table; "
             "compare the unit's record file (io-budget*.log) against the "
             "derivation comments of this driver")
    print("OK: the strace process totals match the reconciled io-budget table")

    trace_output = "%s.strace-growth" % binary
    command = ["strace", "-f",
               "-e", "trace=%s" % ",".join(probe_trace_set(OFFSET_TRACE_CANDIDATES)),
               "-o", trace_output,
               binary, "--gtest_filter=%s" % gtest_filter]
    try:
        run = subprocess.run(command, env=child_env, capture_output=True, text=True)
        if run.returncode != 0:
            sys.stdout.write(run.stdout[-4000:])
            sys.stderr.write(run.stderr[-4000:])
            fail("the traced unit failed (rc=%d): %s" % (run.returncode, command))
        with open(trace_output, "r") as handle:
            checked, violations = check_growth_offsets(handle.read())
    finally:
        try:
            os.unlink(trace_output)
        except OSError:
            pass
    # one growth step per workload run of every scenario (the growing commit
    # above): 8 scenarios x 2 repeats
    if checked != GROWTH_STEPS:
        fail("the trace shows %d growth fallocate() calls on sized files, "
             "expected %d" % (checked, GROWTH_STEPS))
    if violations:
        fail("a growth step allocated from below the current size:\n  %s" %
             "\n  ".join(violations[:8]))
    print("OK: every growth step allocates only the added space (%d steps)" % checked)
    return 0


if __name__ == "__main__":
    sys.exit(main())
