#!/usr/bin/env bash
# Enable the crash core dumps on a CI runner and PROVE the capture with a
# tiny crash probe (the owner's directive, 2026-12-28: the confidence that a
# core is really obtained is worth a step, not a hope).
#
# Usage: tests/ci/enable-core-dumps.sh <coredir> <probe-stage-dir>
#
# Per platform:
#   Linux    kernel.core_pattern is pointed at <coredir>/core.%p.%t - the
#            hosted ubuntu images pipe cores into apport, which never leaves
#            a core file a collection step could upload (the direct write is
#            tried first, then sudo; a failure fails the step loudly). The
#            GNUmakefile layer never does this to a user's machine - see the
#            CORE_DUMP_ENV comment there;
#   Darwin   no core_pattern: kern.corefile is pointed at the fresh
#            <coredir>/core.%P (direct write, then sudo, a failure fails
#            the step) - no scan of the image's /cores - and
#            MDBX_TEST_COREDIR names it;
#   Windows  the WER LocalDumps key is created (full dumps of every crashing
#            user process into <coredir>, at most 20 kept) and WER itself is
#            re-enabled in case the image disabled it.
# The effective dump directory is exported as MDBX_TEST_COREDIR (into
# GITHUB_ENV inside a workflow, printed otherwise) - the collection side
# (tests/ci/collect-core-dumps.sh) and the GNUmakefile test targets read it.
#
# The probe: a three-line null-dereference crasher (compiled with cc; on
# Windows Environment.FailFast in powershell.exe - a hard CLR crash no
# managed handler can catch), run under the same capture
# the tests will use; the core file is awaited, sized, gzipped into the stage
# dir for the proof-of-concept artifact with a metadata sidecar, then removed
# together with the crasher. A probe that ends without a core fails the step:
# a runner that stopped honouring cores makes every red cell undiagnosable,
# and a green-but-silent capture is exactly the "green but skipped"
# non-evidence the house rules forbid (AGENTS.md, build & CI hygiene).
#
# The step is skipped for the cells that run nothing on the runner itself
# (build-only) and for the Android emulator cells (the tests run inside the
# emulator image, where the runner's core settings do not reach).

set -euo pipefail

if [ "$#" -ne 2 ]; then
  echo "usage: $0 <coredir> <probe-stage-dir>" >&2
  exit 2
fi
COREDIR="$1"
STAGE="$2"

OS="$(uname -s)"
say() { echo "==> core dumps: $*"; }
die() { echo "==> core dumps FAILED: $*" >&2; exit 1; }

snapshot_dir() { # list the core-like files of a directory (name only)
  ls -1 "$1" 2>/dev/null | grep -E '^core\.|\.dmp$' || true
}

# A fresh dir per run. On the hosted runners this only clears the step's
# own scratch; on a stateful (self-hosted) runner it also discards the
# cores an earlier job left uncollected - the bounded collection step is
# where the cap is enforced, this reset is what keeps a red run's dump
# directory holding exactly its own cores.
rm -rf "$COREDIR"
mkdir -p "$COREDIR"
case "$OS" in
  Linux)
    PATTERN="$COREDIR/core.%p.%t"
    if grep -q '^|' /proc/sys/kernel/core_pattern; then
      say "core_pattern is a pipe ($(cat /proc/sys/kernel/core_pattern)) - switching to a file pattern"
    fi
    if ! (echo "$PATTERN" > /proc/sys/kernel/core_pattern 2>/dev/null); then
      # The hosted runners carry passwordless sudo; a bare container or a
      # locked-down image fails here and the step stops: silently running
      # on with the apport pattern would collect nothing.
      sudo sh -c "echo '$PATTERN' > /proc/sys/kernel/core_pattern" \
        || die "cannot write kernel.core_pattern (no direct write, no sudo) - cores would follow the system handler"
    fi
    say "core_pattern=$(cat /proc/sys/kernel/core_pattern)"
    ;;
  Darwin)
    # macOS has no core_pattern: kern.corefile is pointed at the fresh dump
    # directory (created above). Leaving the image's default template would
    # scatter the cores into the shared /cores, where a stateful runner's
    # stale foreign dumps eat the collection cap - and the collection step
    # would scan the whole /cores instead of this run's own directory. Same
    # ladder as the Linux branch: the direct write, then sudo; a failure
    # dies, for a capture silently running past the directory is
    # undiagnosable.
    COREFILE="$COREDIR/core.%P"
    if ! (sysctl -w kern.corefile="$COREFILE" 2>/dev/null); then
      sudo sysctl -w kern.corefile="$COREFILE" || die "cannot set kern.corefile (no direct write, no sudo) - cores would follow the image default, not the fresh dump dir"
    fi
    [ -w "$COREDIR" ] || sudo chmod 1777 "$COREDIR"
    say "kern.corefile=$(sysctl -n kern.corefile) (dump dir $COREDIR)"
    ;;
  MINGW*|MSYS*|CYGWIN*)
    WINDIR="$COREDIR"
    command -v cygpath >/dev/null 2>&1 && WINDIR="$(cygpath -w "$COREDIR")"
    # reg.exe is unusable from this bash: MSYS rewrites the /v /t /d /f
    # switches into POSIX-looking paths and reg answers "ERROR: Invalid
    # syntax." (the 2026-12-28 windows cell). The key is written through
    # powershell instead - its arguments carry no slash-switches to mangle.
    # The dump folder travels in an environment variable (env values are
    # never path-mangled), so the single-quoted PS script below needs no
    # quoting games with the backslashes of a Windows path, and
    # $ErrorActionPreference = Stop turns any registry write failure into
    # the nonzero exit the die below catches.
    MDBX_WER_DIR="$WINDIR" powershell.exe -NoProfile -Command '
      $ErrorActionPreference = "Stop"
      $key = "HKLM:\SOFTWARE\Microsoft\Windows\Windows Error Reporting\LocalDumps"
      New-Item -Path $key -Force | Out-Null
      # Disabled is a WER-wide value living on the parent key: LocalDumps has
      # no such value, a write there would be ignored and a WER the image
      # disabled would dump nothing - re-enable it explicitly (idempotent
      # also when the value is absent).
      $wer = Split-Path $key
      Set-ItemProperty -Path $wer -Name Disabled -Value 0 -Type DWord
      Set-ItemProperty -Path $key -Name DumpFolder -Value $env:MDBX_WER_DIR -Type ExpandString
      Set-ItemProperty -Path $key -Name DumpType -Value 2 -Type DWord
      Set-ItemProperty -Path $key -Name DumpCount -Value 20 -Type DWord
    ' || die "cannot configure WER LocalDumps (powershell failed)"
    say "WER LocalDumps: full dumps of every crashing process into $WINDIR (at most 20 kept)"
    ;;
  *)
    die "unsupported platform ($OS): core capture not implemented"
    ;;
esac
if [ -n "${GITHUB_ENV:-}" ]; then
  echo "MDBX_TEST_COREDIR=$COREDIR" >> "$GITHUB_ENV"
else
  say "export MDBX_TEST_COREDIR=$COREDIR  (no GITHUB_ENV: not inside a workflow)"
fi

# --- the capture probe ------------------------------------------------------
# The dump location the probe watches: the fresh dump directory itself, on
# every platform - the Linux core_pattern is written there, the Darwin
# kern.corefile is pointed there, the WER DumpFolder is set there; a bash
# variable is what this shell can actually read.
PROBE_DIR="$COREDIR"
BEFORE="$(snapshot_dir "$PROBE_DIR")"
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT
mkdir -p "$STAGE"

say "probe: crashing a throwaway process to prove the capture"
case "$OS" in
  MINGW*|MSYS*|CYGWIN*)
    # No compiler is guaranteed on the Windows cells (the MSVC ones carry
    # none in the PATH of this bash): the probe crashes powershell.exe
    # through Environment.FailFast - the immediate hard CLR termination no
    # managed handler can catch (the first attempt's managed null-read was
    # caught by the host and printed as a mere error: no native crash, no
    # WER event, no dump - observed 2026-12-28, the windows cell), and WER
    # writes the dump the key above asks for. The dump folder is created
    # before the crash: WER usually makes it itself, the belt costs one
    # mkdir (Git-Bash mkdir takes the Windows form cygpath -w produced).
    mkdir -p "$WINDIR"
    powershell.exe -NoProfile -Command "[Environment]::FailFast('gh1303-probe')" \
      || true
    ;;
  *)
    cat > "$WORK/crash.c" <<'EOF'
/* The capture probe: a minimal null dereference, nothing else. */
int main(void) { volatile int *p = 0; return *p; }
EOF
    cc -O0 -o "$WORK/crash" "$WORK/crash.c" || die "probe crasher did not compile (no cc on the runner?)"
    ( ulimit -c unlimited 2>/dev/null || true; "$WORK/crash" ) || true
    ;;
esac

# The WER dump appears asynchronously, hence the bounded wait; the POSIX
# cores are written by the kernel before the crashed process is reaped and
# the loop exits on the first iteration.
CORE=""
for _ in $(seq 1 90); do
  CORE="$(comm -13 <(echo "$BEFORE" | LC_ALL=C sort) <(snapshot_dir "$PROBE_DIR" | LC_ALL=C sort) | head -1)"
  [ -n "$CORE" ] && break
  sleep 1
done
[ -n "$CORE" ] || die "the probe crash left no core file in $PROBE_DIR ($(echo "$BEFORE" | grep -c . || true) core-like files there before) - the capture does not work on this runner"
SIZE="$(stat -c '%s' "$PROBE_DIR/$CORE" 2>/dev/null || stat -f '%z' "$PROBE_DIR/$CORE")"
[ "$SIZE" -gt 0 ] || die "the probe core $PROBE_DIR/$CORE is empty"

gzip -c "$PROBE_DIR/$CORE" > "$STAGE/core-probe.gz"
{
  echo "os=$OS"
  echo "dump_dir=$PROBE_DIR"
  echo "file=$CORE"
  echo "bytes=$SIZE"
  echo "pattern=$(cat /proc/sys/kernel/core_pattern 2>/dev/null || echo '(n/a)')"
  echo "date=$(date -u +%Y-%m-%dT%H:%M:%SZ)"
} > "$STAGE/core-probe.txt"
# The proof is in the artifact and the log; the runner copy is debris.
rm -f "$PROBE_DIR/$CORE"
say "probe OK: $PROBE_DIR/$CORE ($SIZE bytes) captured, staged and removed"
