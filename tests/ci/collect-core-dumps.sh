#!/usr/bin/env bash
# Collect the crash core dumps a red run has left in the dump directories and
# stage them for an upload-artifact step (tests/ci/enable-core-dumps.sh sets
# the directories up and exports MDBX_TEST_COREDIR).
#
# Usage: tests/ci/collect-core-dumps.sh <stage-dir> <dump-dir>...
#
# Two roots are scanned: the dump dirs given on the command line, flat (the
# kernel and WER write there one level deep), and - as the second root,
# searched recursively - the make-layer dump tree of GNUmakefile's
# CORE_DUMP_ENV, $GITHUB_WORKSPACE/@tmp/cores: a defense against a leg that
# wrote its cores into the make-layer directory beside the CI one.
#
# The house size discipline (AGENTS.md, "Build & CI hygiene": a diagnostic
# artifact must not eat the runner's disk or the storage), because a core of
# an ASAN-instrumented process can weigh gigabytes:
#   - at most 5 newest cores (by mtime), the oldest ones left behind first;
#   - a single core over MAX_FILE_MB is skipped with a note (a core that
#     large is past diagnosing by upload anyway - the logs carry the
#     sanitizer report), and the walk goes on to the smaller ones;
#   - the total of the staged cores is bounded by MAX_TOTAL_MB: a candidate
#     that would overshoot it is skipped with a note, and smaller cores
#     further down the list are still staged;
#   - the walk stops only when the file-count cap is reached;
#   - every core is gzipped (an order of magnitude on typical cores), and a
#     failed gzip leaves no partial file behind.
# The step exits 0 whatever it found: it runs on a failed job and must not
# mask the test failure with a collection hiccup - what it found is reported.

set -uo pipefail

MAX_FILES=5
MAX_FILE_MB=256
MAX_TOTAL_MB=1024

say() { echo "==> core dumps collection: $*"; }

if [ "$#" -lt 2 ]; then
  echo "usage: $0 <stage-dir> <dump-dir>..." >&2
  exit 2
fi

STAGE="$1"
shift
mkdir -p "$STAGE"

WORKSPACE_CORES="${GITHUB_WORKSPACE:-}/@tmp/cores"
# The flat roots are walked with a glob - shell primitives only, zero
# external calls: any failure of an external binary under `2>/dev/null ||
# true` yields zero candidates silently, so the walk drops the dependency
# on find and its option support altogether. A non-matching glob just
# yields the literal pattern for [ -f ] to filter out; an unreadable root
# does the same - zero candidates again, silently, exactly as the old find
# would have. The core names carry no newlines (the kernel and WER write
# them), and the newline-separated list format below is unchanged.
CANDIDATES=""
for arg in "$@"; do
  for CORE in "$arg"/*; do
    [ -f "$CORE" ] || continue
    case "${CORE##*/}" in core.*|*.dmp) CANDIDATES="$CANDIDATES
$CORE" ;; esac
  done
done
if [ -d "$WORKSPACE_CORES" ]; then
  CANDIDATES="$CANDIDATES
$(find "$WORKSPACE_CORES" -type f \( -name 'core.*' -o -name '*.dmp' \) -print 2>/dev/null || true)"
fi
if [ -z "$(printf '%s' "$CANDIDATES" | tr -d '[:space:]')" ]; then
  say "no core files in $*${WORKSPACE_CORES:+ (nor in $WORKSPACE_CORES)} - nothing to stage"
  exit 0
fi

# mtime_of: GNU stat, BSD stat, else 0 (such a file just loses the ordering
# tie - the bound, not the exact age, is what matters).
mtime_of() { stat -c '%Y' "$1" 2>/dev/null || stat -f '%m' "$1" 2>/dev/null || echo 0; }

# Newest first by mtime: the lexicographic order of the core.<pid> names
# runs against their own epoch suffix (core.3000 sorts ahead of core.2999).
CANDIDATES="$(while IFS= read -r CORE; do
  [ -n "$CORE" ] || continue
  printf '%s\t%s\n' "$(mtime_of "$CORE")" "$CORE"
done <<< "$CANDIDATES" | LC_ALL=C sort -t $'\t' -k1,1nr | cut -f2-)"

COUNT=0
TOTAL=0
while IFS= read -r CORE; do
  [ -n "$CORE" ] || continue
  SIZE="$(stat -c '%s' "$CORE" 2>/dev/null || stat -f '%z' "$CORE" 2>/dev/null || echo 0)"
  # The count cap is the only walk-stop: an oversized or over-budget file
  # is skipped, and the smaller ones further down the newest-first list are
  # still staged (a fresh multi-GiB core must not shadow the smaller older
  # ones by ending the walk at its own budget check).
  if [ "$COUNT" -ge "$MAX_FILES" ]; then
    break
  fi
  # The cumulative bound counts the candidate itself: checked against the
  # already-staged total alone, the cap would spill over onto one file's
  # size (five 230MiB cores would pass a 1GiB cap before the fifth).
  if [ "$SIZE" -gt $(( MAX_FILE_MB * 1024 * 1024 )) ]; then
    say "skipped (over ${MAX_FILE_MB}MB): $CORE ($SIZE bytes)"
    continue
  fi
  if [ $((TOTAL + SIZE)) -gt $(( MAX_TOTAL_MB * 1024 * 1024 )) ]; then
    say "skipped (total over ${MAX_TOTAL_MB}MB): $CORE ($SIZE bytes)"
    continue
  fi
  # printf '%s' keeps the trailing newline of basename out of tr, or the
  # translation would end every staged name with a stray underscore.
  NAME="$(printf '%s' "$(basename "$CORE")" | tr -c 'A-Za-z0-9._-' '_')"
  # The index salt keeps two same-named cores - one truncated to the same
  # 115 bytes as another, or the same name in the two roots - both staged
  # instead of the second one silently overwriting the first.
  NAME="$(printf '%02d-%s' "$COUNT" "${NAME:0:115}")"
  if gzip -c "$CORE" > "$STAGE/$NAME.gz" 2>/dev/null; then
    COUNT=$((COUNT + 1))
    TOTAL=$((TOTAL + SIZE))
    say "staged: $CORE ($SIZE bytes)"
  else
    # The redirection above has already created the file: a failed gzip
    # leaves an empty or truncated archive that upload-artifact would
    # publish as a core dump - remove it before walking on.
    rm -f "$STAGE/$NAME.gz"
    say "gzip failed, skipped: $CORE"
  fi
done <<< "$CANDIDATES"

say "staged $COUNT core(s), $TOTAL bytes before gzip - artifacts side reads $STAGE"
exit 0
