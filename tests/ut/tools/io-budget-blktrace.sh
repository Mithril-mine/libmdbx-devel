#!/usr/bin/env bash
# The opt-in level-3 device observer of the io-budget methodology
# (docs/engineering/io-durability.md, `@anchor:io-budget-media` and
# `@anchor:io-budget-tools`; the issue 1015 measurements at the device
# level). NOT registered in CTest: it needs root, a quiet machine and real
# block-device traffic - a shared CI runner would only produce noise, so it
# is a local, opt-in tool by design.
#
# Runs a gtest filter of the io-budget unit under blktrace/blkparse on the
# device backing the current directory, counts the flush-tagged bios and the
# FUA-flagged writes of the window, prints them together with the doc's
# inequality verdicts: a window of K storage-sync calls carries
# 1 <= flush commands <= K (the kernel merges flush requests, so a test
# asserts the inequality over the window, never equality per call).
#
# Usage:
#   io-budget-blktrace.sh <gtest-binary> [gtest-filter]
#     gtest-filter defaults to io_budget.* ; one window per given filter.
#
# Refuses (with the reason) when not root, when blktrace/blkparse are
# missing, or when the device cannot be resolved (an overlay/memory-backed
# filesystem - nothing to trace there; the engine also keeps the database
# in core on memory-backed storage, so no budget would apply).
#
# Note on the RWBS letters of blkparse: both REQ_PREFLUSH and REQ_FUA
# contribute the letter 'F', so the flush count here counts every
# F-flagged bio and the FUA column is the F-flagged writes' subset
# visible as W...F shapes; the full RWBS distribution is printed so both
# are interpretable (the doc's own rule: FUA is a per-stack property, a
# budget item only as "consistent with the measured pattern").

set -u

if [ "$#" -lt 1 ]; then
  echo "usage: $0 <gtest-binary> [gtest-filter]" >&2
  exit 2
fi

BINARY="$1"
FILTER="${2:-io_budget.*}"

if [ "$(id -u)" -ne 0 ]; then
  echo "REFUSED: needs root (blktrace reads the block layer's trace pipes)." >&2
  exit 1
fi
if [ ! -x "$BINARY" ]; then
  echo "REFUSED: the gtest binary is missing or not executable: $BINARY" >&2
  exit 1
fi
for tool in blktrace blkparse stat; do
  command -v "$tool" >/dev/null 2>&1 || { echo "REFUSED: $tool is not installed" >&2; exit 1; }
done

# The whole disk behind the current directory (the same resolution as the
# unit's device channel: st_dev -> /sys/dev/block/maj:min -> the '..'
# sysfs link of a partition's directory).
dev=$(stat -c '%Hd:%Ld' . 2>/dev/null) || { echo "REFUSED: cannot stat the working directory" >&2; exit 1; }
maj="${dev%%:*}"
min="${dev##*:}"
sysnode="/sys/dev/block/$maj:$min"
[ -e "$sysnode" ] || { echo "REFUSED: no /sys/dev/block node for $maj:$min (overlayfs or bdev alias)" >&2; exit 1; }
resolved=$(readlink -f "$sysnode")
diskdev="/dev/$(basename "$resolved")"
if [ -e "$sysnode/partition" ]; then
  diskdev="/dev/$(basename "$(readlink -f "$sysnode/..")")"
fi
[ -b "$diskdev" ] || { echo "REFUSED: $diskdev is not a block device" >&2; exit 1; }

fstype=$(stat -f -c '%T' .)
case "$fstype" in
  *tmpfs*|*ramfs*|*overlay*)
    echo "REFUSED: the working directory sits on $fstype - nothing durable to trace" >&2
    exit 1
    ;;
esac

# Quiesce the volume before the window (the noise control of
# `@anchor:io-budget-tools`: sync past the writeback, then start).
sync
sleep 1

workdir="$(mktemp -d "${TMPDIR:-/tmp}/io-budget-blktrace.XXXXXX")"
trap 'rm -rf "$workdir"' EXIT

echo "window: device=$diskdev fs=$fstype filter=$FILTER"
blktrace -d "$diskdev" -o "$workdir/trace" -w 60 & # hard cap: 60 s
tracer=$!
# blktrace starts asynchronously; wait until the trace files appear
for _ in $(seq 1 50); do
  [ -e "$workdir/trace.blktrace.0" ] && break
  sleep 0.1
done

MDBX_IOBUDGET_COSTS=0 MDBX_TST_UNIT_NAME=io-budget-blktrace \
  "$BINARY" "--gtest_filter=$FILTER"
rc=$?

kill -INT "$tracer" 2>/dev/null
wait "$tracer" 2>/dev/null
if [ "$rc" -ne 0 ]; then
  echo "REFUSED: the traced unit failed (rc=$rc); the window's counts would be meaningless" >&2
  exit 1
fi

blkparse -i "$workdir/trace" -d "$workdir/binary.dump" -q -f "%a %4W" -o "$workdir/actions.txt" >/dev/null 2>&1
# The action letter: D = dispatched to the device, C = completed. The
# second field is the RWBS letters (R/W/D + S/M/P/F/A modifiers).
counted="$(awk '$1 == "D" { total++
  rwbs = $2
  count[rwbs]++
  if (rwbs ~ /F/) flush++
  if (rwbs ~ /^W.*F/) fua++
}
END { printf "%d %d %d", total, flush+0, fua+0 }' "$workdir/actions.txt")"
total=$(echo "$counted" | cut -d' ' -f1)
flushes=$(echo "$counted" | cut -d' ' -f2)
fua=$(echo "$counted" | cut -d' ' -f3)

echo "dispatched bios: $total, F-flagged (flush/FUA): $flushes, of which write+FUA shapes: $fua"
awk '$1 == "D" { count[$2]++ } END { for (rwbs in count) printf "  RWBS %-6s %d\n", rwbs, count[rwbs] }' \
  "$workdir/actions.txt" | sort

# The doc's inequality verdict over the window: every storage-sync request
# reaches the medium as >= 1 flush command, and the kernel merges flush
# requests, so K sync calls yield 1 <= flushes <= K. The window's K: the
# strace-tier totals of the same filter (tests/ut/tools/io_budget_strace.py
# carries the per-scenario derivations; K = fdatasync + fsync + msync of
# its table for the filter: the full suite 116+28+334, the writemap leg
# 0+14+326, the file-io leg 116+14+8).
case "$FILTER" in
  *writemap_leg*) k=340 ;;
  *file_io_leg*) k=138 ;;
  *) k=478 ;;
esac
echo "window sync-call budget K=$k (the storage-sync calls of this filter: see io_budget_strace.py)"
if [ "$flushes" -lt 1 ]; then
  echo "VERDICT: FAIL - a window carrying storage-sync requests saw no flush commands"
  exit 1
fi
if [ "$flushes" -gt "$k" ]; then
  echo "VERDICT: FAIL - flushes ($flushes) exceed the window's sync-call budget ($k)"
  exit 1
fi
echo "VERDICT: OK - 1 <= flushes ($flushes) <= K ($k) over the window"
exit 0
