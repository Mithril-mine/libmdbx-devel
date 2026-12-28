#!/usr/bin/env bash
#
# Copyright (c) 2026 Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru>. All Rights Reserved.
#
# THE CONTENTS OF THIS PROJECT ARE PROPRIETARY AND CONFIDENTIAL.
# UNAUTHORIZED COPYING, TRANSFERRING OR REPRODUCTION OF THE CONTENTS OF THIS PROJECT,
# VIA ANY MEDIUM IS STRICTLY PROHIBITED.
#
# The receipt or possession of the source code and/or any parts thereof does not convey or imply any right to use them
# for any purpose other than the purpose for which they were provided to you.
#
# The software is provided "AS IS", without warranty of any kind, express or implied, including but not limited to
# the warranties of merchantability, fitness for a particular purpose and non infringement.
# In no event shall the authors or copyright holders be liable for any claim, damages or other liability,
# whether in an action of contract, tort or otherwise, arising from, out of or in connection with the software
# or the use or other dealings in the software.
#
# The above copyright notice and this permission notice shall be included in all copies
# or substantial portions of the software.

if [ "${BASH_VERSION}" \< "4.3" ]; then
  echo "Bash-shell 4.3 or later is REQUIRED." >&2
  echo "Present Bash-shell version is '${BASH_VERSION}' (BASH_VERSION)" >&2
  exit 1
fi

LIST=basic
FROM=1
UPTO=9999999
MONITOR=
GDB=no
LOOPS=
SKIP_MAKE=no
GEOMETRY_JITTER=yes
BANNER="$(which banner 2>/dev/null || echo echo)"
UNAME="$(uname -s 2>/dev/null || echo Unknown)"
DB_UPTO_MB=17408
PAGESIZE=default
DONT_CHECK_RAM=no
EXTRA=no
TAILLOG=0
DELAY=0
REPORT_DEPTH=no
DISABLE_LOG_COMPRESSION=no
REPEAT=11
ROUNDS=1
DURATION_PROBE=
DURATION_WHOLE=
SMALL=no
NUMABIND=
SCRIPT_DIR=$(dirname "$0")
PREPARE_ONLY=no

shopt -s extglob
while [ -n "$1" ]
do
  case "$1" in
  --help)
    echo "--dlc                  Disable logs compression"
    echo "--multi                Engage multi-process test scenario (default)"
    echo "--single               Execute series of single-process tests (for QEMU, etc)"
    echo "--nested               Execute only 'nested' testcase"
    echo "--hill                 Execute only 'hill' testcase"
    echo "--append               Execute only 'append' testcase"
    echo "--ttl                  Execute only 'ttl' testcase"
    echo "--with-valgrind        Run tests under Valgrind's memcheck tool"
    echo "--with-gdb             Run tests under GDB"
    echo "--skip-make            Don't (re)build libmdbx and test's executable"
    echo "--from NN              Start iterating from the NN ops per test case"
    echo "--upto NN              Don't run tests with more than NN ops per test case"
    echo "--repeat NN            Repeat each testcase NN times within test run"
    echo "--rounds NN            Cycle each n-ops/wbatch case NN times"
    echo "--loops NN             Stop after the NN loops"
    echo "--probe-duration NN    Limit duration of each probe"
    echo "--whole-duration NN    Limit duration of whole running"
    echo "--dir PATH             Specifies directory for test DB and other files (it will be cleared)"
    echo "--db-upto-mb NN        Limits upper size of test DB to the NN megabytes"
    echo "--db-upto-gb NN        --''--''--''--''--''--''--''--''--  NN gigabytes"
    echo "--no-geometry-jitter   Disable jitter for geometry upper-size"
    echo "--pagesize NN          Use specified page size (by default system page size will be used)"
    echo "--numa NODE            Bind to the specified NUMA node"
    echo "--dont-check-ram-size  Don't check available RAM"
    echo "--extra                Iterate extra modes/flags"
    echo "--prepare-only         Prepare environment only"
    echo "--taillog              Dump tail of test log on failure"
    echo "--delay NN             Delay NN seconds before run test"
    echo "--report-depth         Report tree depth (tee+grep log)"
    echo "--small                Small transactions/batch/nops pattern"
    echo "--help                 Print this usage help and exit"
    exit -2
  ;;
  --taillog)
    TAILLOG=3333
  ;;
  --multi)
    LIST=basic
  ;;
  --single)
    LIST="--nested --hill --append --ttl --copy"
  ;;
  --nested)
    LIST="--nested"
  ;;
  --hill)
    LIST="--hill"
  ;;
  --append)
    LIST="--append"
  ;;
  --ttl)
    LIST="--ttl"
  ;;
  --with-valgrind)
    echo " NOTE: Valgrind could produce some false-positive warnings"
    echo "       in multi-process environment with shared memory."
    echo "       For instance, when the process 'A' explicitly marks a memory"
    echo "       region as 'undefined', the process 'B' fill it,"
    echo "       and after this process 'A' read such region, etc."
    MONITOR="valgrind --trace-children=yes --log-file=valgrind-%p.log --leak-check=full --track-origins=yes --read-var-info=yes --error-exitcode=42 --suppressions=valgrind.supp"
    rm -f valgrind-*.log
  ;;
  --with-gdb)
     MONITOR="gdb --init-command=${SCRIPT_DIR}/.gdbinit --command=${SCRIPT_DIR}/with.gdb --return-child-result"
     GDB=yes
  ;;
  --skip-make)
    SKIP_MAKE=yes
  ;;
  --from)
    FROM=$(($2))
    if [ -z "$FROM" -o "$FROM" -lt 1 ]; then
      echo "Invalid value '$FROM' for --from option"
      exit -2
    fi
    shift
  ;;
  --upto)
    UPTO=$(($2))
    if [ -z "$UPTO" -o "$UPTO" -lt 1 ]; then
      echo "Invalid value '$UPTO' for --upto option"
      exit -2
    fi
    shift
  ;;
  --repeat|--reps|--rep)
    REPEAT=$(($2))
    if [ -z "$REPEAT" -o "$REPEAT" -lt 1 -o "$REPEAT" -gt 99 ]; then
      echo "Invalid value '$REPEAT' for --repeat option"
      exit -2
    fi
    shift
  ;;
  --rounds)
    ROUNDS=$(($2))
    if [ -z "$ROUNDS" -o "$ROUNDS" -lt 1 -o "$ROUNDS" -gt 99 ]; then
      echo "Invalid value '$ROUNDS' for --rounds option"
      exit -2
    fi
    shift
  ;;
  --loops)
    LOOPS=$(($2))
    if [ -z "$LOOPS" -o "$LOOPS" -lt 1 -o "$LOOPS" -gt 99 ]; then
      echo "Invalid value '$LOOPS' for --loops option"
      exit -2
    fi
    shift
  ;;
  --dir)
    TESTDB_DIR="$2"
    if [ -z "$TESTDB_DIR" ]; then
      echo "Invalid value '$TESTDB_DIR' for --dir option"
      exit -2
    fi
    shift
  ;;
  --db-upto-mb)
    DB_UPTO_MB=$(($2))
    if [ -z "$DB_UPTO_MB" -o "$DB_UPTO_MB" -lt 1 -o "$DB_UPTO_MB" -gt 4194304 ]; then
      echo "Invalid value '$DB_UPTO_MB' for --db-upto-mb option"
      exit -2
    fi
    shift
  ;;
  --db-upto-gb)
    DB_UPTO_MB=$(($2 * 1024))
    if [ -z "$DB_UPTO_MB" -o "$DB_UPTO_MB" -lt 1 -o "$DB_UPTO_MB" -gt 4194304 ]; then
      echo "Invalid value '$2' for --db-upto-gb option"
      exit -2
    fi
    shift
  ;;
  --no-geometry-jitter)
    GEOMETRY_JITTER=no
  ;;
  --pagesize|--page-size)
    case "$2" in
      min|max|256|512|1024|2048|4096|8192|16384|32768|65536)
        PAGESIZE=$2
      ;;
      1|1k|1K|k|K)
        PAGESIZE=$((1024*1))
      ;;
      2|2k|2K)
        PAGESIZE=$((1024*2))
      ;;
      4|4k|4K)
        PAGESIZE=$((1024*4))
      ;;
      8|8k|8K)
        PAGESIZE=$((1024*8))
      ;;
      16|16k|16K)
        PAGESIZE=$((1024*16))
      ;;
      32|32k|32K)
        PAGESIZE=$((1024*32))
      ;;
      64|64k|64K)
        PAGESIZE=$((1024*64))
      ;;
      "default"|"min"|"max")
        PAGESIZE=$2
      ;;
      *)
        echo "Invalid page size '$2'"
        exit -2
      ;;
    esac
    shift
  ;;
  --probe-duration)
    case "$2" in
      +([0-9]))
        DURATION_PROBE=$(($2))
      ;;
      +([0-9])s)
        DURATION_PROBE=$((${2::-1}))
      ;;
      +([0-9])m)
        DURATION_PROBE=$((${2::-1}*60))
      ;;
      +([0-9])h)
        DURATION_PROBE=$((${2::-1}*3600))
      ;;
      *)
        DURATION_PROBE=$((2))
        echo "Invalid value '$2' for --probe-duration option"
        exit -2
      ;;
    esac
    if [ -z "$DURATION_PROBE" -o "$DURATION_PROBE" -lt 1 -o "$DURATION_PROBE" -gt 999999 ]; then
      echo "Invalid value '$2' for --probe-duration option"
      exit -2
    fi
    shift
    probe_duration="--duration=${DURATION_PROBE}s"
  ;;
  --whole-duration)
    case "$2" in
      +([0-9]))
        DURATION_WHOLE=$(($2))
      ;;
      +([0-9])s)
        DURATION_WHOLE=$((${2::-1}))
      ;;
      +([0-9])m)
        DURATION_WHOLE=$((${2::-1}*60))
      ;;
      +([0-9])h)
        DURATION_WHOLE=$((${2::-1}*3600))
      ;;
      +([0-9])d)
        DURATION_WHOLE=$((${2::-1}*3600*24))
      ;;
      *)
        DURATION_WHOLE=$((2))
        echo "Invalid value '$2' for --whole-duration option"
        exit -2
      ;;
    esac
    if [ -z "$DURATION_WHOLE" -o "$DURATION_WHOLE" -lt 1 -o "$DURATION_WHOLE" -gt 999999 ]; then
      echo "Invalid value '$2' for --whole-duration option"
      exit -2
    fi
    shift
  ;;
  --dont-check-ram-size)
    DONT_CHECK_RAM=yes
  ;;
  --extra)
    EXTRA=yes
  ;;
  --delay)
    DELAY=$(($2))
    shift
  ;;
  --report-depth)
    REPORT_DEPTH=yes
  ;;
  --small)
    SMALL=yes
  ;;
  --numa)
    NUMANODE=$2
    if [[ ! $NUMANODE =~ ^[0-9]+$ ]]; then
      echo "Invalid value '$NUMANODE' for --numa option, expect an integer of NUMA-node"
      exit -2
    fi
    NUMABIND="numactl --membind ${NUMANODE} --cpunodebind ${NUMANODE}"
    shift
  ;;
  --dlc)
    DISABLE_LOG_COMPRESSION=yes
  ;;
  --prepare-only)
    PREPARE_ONLY=yes
  ;;
  *)
    echo "Unknown option '$1'"
    exit -2
  ;;
  esac
 shift
done

set -euo pipefail
if [ -z "$MONITOR" ]; then
  export MALLOC_CHECK_=7 MALLOC_PERTURB_=42
fi

if ! which $([ "$SKIP_MAKE" == "no" ] && echo make cc c++) tee >/dev/null; then
  echo "Please install the following prerequisites: make cc c++ tee banner" >&2
  exit 1
fi

###############################################################################
# 1. clean data from prev runs and examine available RAM

# Is the owner of a leftover test-directory gone, so the directory is a
# leftover of a dead run? On Linux the owning run names its directory after
# its own pid (`mdbx-test.<pid>`, the Linux leg below); a name whose pid is
# not a plain number keeps its directory - never risk a live run for an
# unknown leftover.
#
# The verdict of every probe, with its source; the sweep may only miss a
# stale leftover, never kill a live run, and keeps everything whenever no
# verdict is provable:
# - proc(5), "/proc/<pid>": "There is a numerical subdirectory for each
#   running process; the subdirectory is named by the process id" - within
#   the pid namespace we observe, an absent /proc/<pid> proves the owner
#   gone (the only "stale" verdict), a present one proves it alive.
# - $$ == 1 - keep all: /proc/1 is ourselves then and always visible, so
#   the /proc/1 probe proves nothing and hidepid below is the only signal.
# - No /proc/self - procfs is not mounted or unavailable - keep all.
# - /proc/1 absent while /proc/self is present - the view is not the plain
#   procfs, proc(5)'s semantics above do not hold (under them the pid
#   namespace's init is visible to every observer; hidepid=2|4 hides it
#   from an unprivileged caller too) - keep all.
# - hidepid=<nonzero> on a procfs mount of /proc/mounts - keep all, an
#   explicit fail-safe: the kernel prints the option symbolically there,
#   hidepid=noaccess|invisible|ptraceable for 1|2|4 (fs/proc/inode.c,
#   hidepid2str() of proc_show_options()), the numeric spell is kept for
#   other procfs implementations. proc(5): with hidepid=1 (noaccess) the
#   other users' /proc/<pid> directories stay visible, only their contents
#   are inaccessible - the existence probe answers "alive" on its own;
#   with hidepid=2 (invisible) "all /proc/<pid>/ will be fully invisible
#   to other users" (docs.kernel.org/filesystems/proc.html) and hidepid=4
#   (ptraceable) hides likewise but keeps the ptraceable ones visible, so
#   an absent /proc/<pid> of a foreign live owner proves nothing. A user
#   exempt by the mount's gid= option could reap safely; not distinguished
#   here - the guard stays fail-safe.
# Known residual limit: between the /proc/<pid> probe and the `rm -rf` the
# kernel may hand the same pid to a fresh process, and the directory of
# that fresh run would be reaped (pid reuse). The window is tiny and no
# probe closes it; a unique per-run name would, and is deliberately not
# introduced here.
#
# The FreeBSD, Darwin and MSYS legs below keep the master's unconditional
# sweep of their own leftovers with its known limit - a foreign concurrent
# run loses its directory there (issue
# https://github.com/Mithril-mine/libmdbx-devel/issues/988); the pid guard
# is Linux-only.
function stale_testdir {
  local pid="${1##*.}"
  case "$pid" in
    ''|*[!0-9]*) return 1 ;;        # pid unreadable - keep
  esac
  [ "$$" -ne 1 ] || return 1         # we are pid 1 - keep all
  [ -d /proc/self ] || return 1      # no procfs - keep all
  [ -e /proc/1 ] || return 1         # restricted procfs - keep all
  if grep -Eq '/proc proc [^ ]*hidepid=(noaccess|invisible|ptraceable|[1-9])' \
       /proc/mounts 2>/dev/null; then
    return 1                         # hidepid on the procfs mount - keep all
  fi
  [ -e "/proc/$pid" ] && return 1    # the owner lives - keep
  return 0                           # the owner is gone - stale
}

WANNA_MOUNT=0
case ${UNAME} in
  Linux)
    MAKE=make
    if [ -z "${TESTDB_DIR:-}" ]; then
      for old_test_dir in $(ls -d /dev/shm/mdbx-test.[0-9]* 2>/dev/null); do
        if stale_testdir "$old_test_dir"; then
          rm -rf "$old_test_dir"
        fi
      done
      TESTDB_DIR="/dev/shm/mdbx-test.$$"
    fi
    mkdir -p $TESTDB_DIR && rm -f $TESTDB_DIR/*

    if LC_ALL=C free | grep -q -i available; then
      ram_avail_mb=$(($(LC_ALL=C free | grep -i Mem: | tr -s '[:blank:]' ' ' | cut -d ' ' -f 7) / 1024))
    else
      ram_avail_mb=$(($(LC_ALL=C free | grep -i Mem: | tr -s '[:blank:]' ' ' | cut -d ' ' -f 4) / 1024))
    fi
  ;;

  FreeBSD)
    MAKE=gmake
    if [ -z "${TESTDB_DIR:-}" ]; then
      for old_test_dir in $(ls -d /tmp/mdbx-test.[0-9]* 2>/dev/null); do
        umount $old_test_dir && rm -r $old_test_dir
      done
      TESTDB_DIR="/tmp/mdbx-test.$$"
      rm -rf $TESTDB_DIR && mkdir -p $TESTDB_DIR
      WANNA_MOUNT=1
    else
      mkdir -p $TESTDB_DIR && rm -f $TESTDB_DIR/*
    fi
    ram_avail_mb=$(($(LC_ALL=C vmstat -s | grep -ie '[0-9] pages free$' | cut -d p -f 1) * ($(LC_ALL=C vmstat -s | grep -ie '[0-9] bytes per page$' | cut -d b -f 1) / 1024) / 1024))
  ;;

  Darwin)
    MAKE=make
    if [ -z "${TESTDB_DIR:-}" ]; then
      for vol in $(ls -d /Volumes/mdx[0-9]*[0-9]tst 2>/dev/null); do
        disk=$(mount | grep $vol | cut -d ' ' -f 1)
        echo "umount: volume $vol disk $disk"
        hdiutil unmount $vol -force
        hdiutil detach $disk
      done
      TESTDB_DIR="/Volumes/mdx$$tst"
      WANNA_MOUNT=1
    else
      mkdir -p $TESTDB_DIR && rm -f $TESTDB_DIR/*
    fi
    # vm_stat names the free pages "Pages free: N." before macOS 14 (Sonoma)
    # and "Free page count: N" from Sonoma on; both spellings are parsed,
    # the sysctl probes are the fallback. A failed measurement is reported
    # loudly below (or silently tolerated with --dont-check-ram-size):
    # never a zeroed/garbage RAM estimate, which would silently shrink or
    # blow the test-db geometry.
    vmstat_out=$(LC_ALL=C vm_stat 2>/dev/null || true)
    pagesize=$(printf '%s\n' "${vmstat_out}" | grep -o 'page size of [0-9]\+ bytes' | cut -d' ' -f 4 || true)
    freepages=$(printf '%s\n' "${vmstat_out}" | grep '^Pages free:' | grep -o '[0-9]\+\.$' | cut -d'.' -f 1 || true)
    [ -n "${freepages:-}" ] || freepages=$(printf '%s\n' "${vmstat_out}" | grep '^Free page count:' | grep -o '[0-9]\+$' || true)
    [ -n "${pagesize:-}" ] || pagesize=$(sysctl -n hw.pagesize 2>/dev/null || true)
    [ -n "${freepages:-}" ] || freepages=$(sysctl -n vm.page_free_count 2>/dev/null || true)
    if [ -n "${pagesize:-}" ] && [ -n "${freepages:-}" ]; then
      pagesize=$((pagesize / 1024))
      ram_avail_mb=$((pagesize * freepages / 1024))
      echo "pagesize ${pagesize}K, freepages ${freepages}, ram_avail_mb ${ram_avail_mb}"
    elif [ "$DONT_CHECK_RAM" = yes ]; then
      echo "WARNING: the Darwin RAM probe (vm_stat/sysctl) measured nothing, going on (--dont-check-ram-size)" >&2
      ram_avail_mb=0
    else
      echo "=== ERROR: failed to measure the available RAM on Darwin (vm_stat and sysctl probes)" >&2
      echo "--- raw vm_stat:" >&2
      printf '%s\n' "${vmstat_out}" | head -n 20 >&2
      echo "--- sysctl -n hw.pagesize:" >&2
      probe_out=$(sysctl -n hw.pagesize 2>&1 || true)
      printf '%s\n' "${probe_out}" >&2
      echo "--- sysctl -n vm.page_free_count:" >&2
      probe_out=$(sysctl -n vm.page_free_count 2>&1 || true)
      printf '%s\n' "${probe_out}" >&2
      exit 4
    fi
  ;;

  MSYS*|MINGW*)
    if [ -z "${TESTDB_DIR:-}" ]; then
      for old_test_dir in $(ls -d /tmp/mdbx-test.[0-9]* 2>/dev/null); do
        rm -rf $old_test_dir
      done
      TESTDB_DIR="/tmp/mdbx-test.$$"
    fi
    mkdir -p $TESTDB_DIR && rm -f $TESTDB_DIR/*

    echo "FIXME: Fake support for ${UNAME}"
    ram_avail_mb=$(($(powershell -Command "Get-CimInstance -ClassName Win32_OperatingSystem | Select-Object -ExpandProperty FreeVirtualMemory") / 1024))
  ;;

  *)
    echo "FIXME: ${UNAME} not supported by this script"
    exit 2
  ;;
esac

ulimit -c unlimited || echo "failed set unlimited core-dump size" >&2
rm -f ${TESTDB_DIR}/*

###############################################################################
# 2. estimate reasonable RAM space for test-db

echo "=== ${ram_avail_mb}M RAM available"
if [ $DONT_CHECK_RAM = yes ]; then
  db_size_mb=$DB_UPTO_MB
  ram_reserve4logs_mb=64
else
  ram_reserve4logs_mb=1234
  if [ $ram_avail_mb -lt $ram_reserve4logs_mb ]; then
    echo "=== At least ${ram_reserve4logs_mb}Mb RAM required"
    exit 3
  fi

#
# В режимах отличных от MDBX_WRITEMAP изменения до записи в файл
# будут накапливаться в памяти, что может потребовать свободной
# памяти размером с БД. Кроме этого, в тест входит сценарий
# создания копия БД на ходу. Поэтому БД не может быть больше 1/3
# от доступной памяти. Однако, следует учесть что malloc() будет
# не сразу возвращать выделенную память системе, а также
# предусмотреть места для логов.
#
# In non-MDBX_WRITEMAP modes, updates (dirty pages) will
# accumulate in memory before writing to the disk, which may
# require a free memory up to the size of a whole database. In
# addition, the test includes a script create a copy of the
# database on the go. Therefore, the database cannot be more 1/3
# of available memory. Moreover, should be taken into account
# that malloc() will not return the allocated memory to the
# system immediately, as well some space is required for logs.
#
  db_size_mb=$(((ram_avail_mb - ram_reserve4logs_mb) / 4))
  if [ $db_size_mb -gt $DB_UPTO_MB ]; then
    db_size_mb=$DB_UPTO_MB
  fi
fi
echo "=== use ${db_size_mb}M for DB"

###############################################################################
# 3. Create test-directory in ramfs/tmpfs, i.e. create/format/mount if required
case ${UNAME} in
  Linux)
    ulimit -c unlimited
    if [ -n "${MDBX_TEST_COREDIR:-}" ]; then
      # The CI capture owns both the dump directory and the kernel pattern
      # (tests/ci/enable-core-dumps.sh pointed core_pattern there before the
      # tests started): honour the preset variable and touch nothing - a
      # rewrite here would steer the kernel away from the collect-visible
      # directory mid-job and silently lose the later legs' cores.
      echo "=== core dumps: capture is MDBX_TEST_COREDIR=${MDBX_TEST_COREDIR} (owned by the CI enable step, the pattern is not touched)"
    else
      # A local machine without the CI capture: this script's classic
      # relative pattern, and only here the (attempted) system rewrite -
      # where a pipe handler (apport, systemd-coredump) owns the pattern,
      # the write fails or is a no-op and the cores follow the handler.
      CORE_PATTERN="core.%E.%s.%p"
      if [ "$(cat /proc/sys/kernel/core_pattern)" != "$CORE_PATTERN" ]; then
        echo "$CORE_PATTERN > /proc/sys/kernel/core_pattern" >&2
        if [ $(id -u) -ne 0 -a -n "$(which sudo 2>/dev/null)" ]; then
          echo "$CORE_PATTERN" | sudo tee /proc/sys/kernel/core_pattern || true
        else
          (echo "$CORE_PATTERN" > /proc/sys/kernel/core_pattern) || true
        fi
      fi
    fi
  ;;

  FreeBSD)
    if [[ WANNA_MOUNT ]]; then
      mount -t tmpfs tmpfs $TESTDB_DIR
    fi
  ;;

  Darwin)
    if [[ WANNA_MOUNT ]]; then
      ramdisk_size_mb=$((42 + db_size_mb * 2 + ram_reserve4logs_mb))
      number_of_sectors=$((ramdisk_size_mb * 2048))
      ramdev=$(hdiutil attach -nomount ram://${number_of_sectors})
      diskutil erasevolume ExFAT "mdx$$tst" ${ramdev}
    fi
  ;;

  MSYS*|MINGW*)
    echo "FIXME: Fake support for ${UNAME}"
  ;;

  *)
    echo "FIXME: ${UNAME} not supported by this script"
    exit 2
  ;;
esac

###############################################################################
# 4. build the test executables

if [ "$SKIP_MAKE" != "yes" ]; then
  ${MAKE} -j$(which nproc  >/dev/null 2>/dev/null && nproc || echo 2) mdbx_test mdbx_chk
fi

###############################################################################
# 5. internal preparations

if which setsid >/dev/null 2>/dev/null; then
  SETSID=$(which setsid)
else
  SETSID=""
fi

if [[ ${DISABLE_LOG_COMPRESSION} = 'no' ]] && which lz4 >/dev/null; then
  LOG_FILE=${TESTDB_DIR}/long.log.lz4
  function logger {
    ${SETSID} lz4 -z -c > ${TESTDB_DIR}/long.log.lz4 || echo "FAILED 'lz4 -z -c > ${TESTDB_DIR}/long.log.lz4'" >&2
  }
  function taillog {
    if [ -s ${TESTDB_DIR}/long.log.lz4 ]; then
      echo "=============================================== last ${TAILLOG} lines"
      lz4 -d -c ${TESTDB_DIR}/long.log.lz4 | tail -n ${TAILLOG}
    else
      echo "=============================================== no test log"
    fi
  }
elif [[ ${DISABLE_LOG_COMPRESSION} = 'no' ]] && which gzip >/dev/null; then
  LOG_FILE=${TESTDB_DIR}/long.log.gz
  function logger {
    ${SETSID} gzip -c -k > ${TESTDB_DIR}/long.log.gz || echo "FAILED 'gzip -c -k > ${TESTDB_DIR}/long.log.gz'" >&2
  }
  function taillog {
    if [ -s ${TESTDB_DIR}/long.log.gz ]; then
      echo "=============================================== last ${TAILLOG} lines"
      gzip -d -c ${TESTDB_DIR}/long.log.gz | tail -n ${TAILLOG}
    else
      echo "=============================================== no test log"
   fi
  }
else
  LOG_FILE=${TESTDB_DIR}/long.log
  function logger {
    cat > ${TESTDB_DIR}/long.log || echo "FAILED 'cat > ${TESTDB_DIR}/long.log'" >&2
  }
  function taillog {
    if [ -s ${TESTDB_DIR}/long.log ]; then
      echo "=============================================== last ${TAILLOG} lines"
      tail -n ${TAILLOG} ${TESTDB_DIR}/long.log
    else
      echo "=============================================== no test log"
    fi
  }
fi

if [ "$EXTRA" != "no" ]; then
  options=(perturb nomeminit nordahead writemap lifo nostickythreads validation)
else
  options=(writemap lifo nostickythreads)
fi
syncmodes=("" ,+nosync-safe ,+nosync-utterly ,+nometasync)
function join { local IFS="$1"; shift; echo "$*"; }

function bits2options {
  local bits=$1
  local i
  local list=()
  for ((i = 0; i < ${#options[@]}; ++i)); do
    list[$i]=$( (( (bits & (1 << i)) != 0 )) && echo -n '+' || echo -n '-'; echo ${options[$i]})
  done
  join , ${list[@]}
}

LFD=0
trap "echo 'SIGPIPE(ignored)'" SIGPIPE
if [ -z "${TEE4PIPE:-}" ]; then
  TEE4PIPE=$(tee --help | grep -q ' -p' && echo "tee -i -p" || echo "tee -i")
fi
# abort_on_error=1: a sanitizer failure abort()s instead of exit(1), so the
# core dump capture of the caller (GNUmakefile's CORE_DUMP_ENV, the CI
# tests/ci/enable-core-dumps.sh) gets the core - same default as the
# GNUmakefile's ASAN_OPTIONS/UBSAN_OPTIONS above it. The ASan-only
# disable_coredump=0 overrides ASan's own disable_coredump=1 default, which
# lowers RLIMIT_CORE itself (to 1 on Linux, 0 elsewhere) and would silence
# the core even after abort().
export ASAN_OPTIONS="log_path=${TESTDB_DIR}/asan.log:poison_history_size=42:abort_on_error=1:disable_coredump=0"
export UBSAN_OPTIONS="log_path=${TESTDB_DIR}/ubsan.log:print_stacktrace=1:abort_on_error=1"

if [[ ${PREPARE_ONLY} == yes ]]; then
  echo "PREPARATION DONE"
  exit 0
fi

function failed {
  set +euo pipefail
  echo "FAILED" >&2
  if [ ${LFD} -ne 0 ]; then
    sleep 0.05
    echo "@@@ END-OF-LOG/FAILED" >&${LFD}
    sleep 0.05
    exec {LFD}>&-
    LFD=0
  fi
  if [ ${TAILLOG} -gt 0 ]; then
    # The logger drains the pipe in a separate process, and its last
    # flush races with the tail below - on an aborted run the compressor
    # had not written even its file header by the time the tail was
    # taken, so a failed run was reported as "no test log". Wait until
    # the log file stops growing (bounded by the cap) before the tail.
    # The pid of the process substitution is no good here: with the
    # setsid(1) of the logger the subshell forks and dies at once.
    local drain_until=$((SECONDS + 5))
    local last_size=-1
    local size
    while [ ${SECONDS} -lt ${drain_until} ]; do
      size=$(wc -c < ${LOG_FILE} 2>/dev/null || echo 0)
      [ ${size} = ${last_size} ] && break
      last_size=${size}
      sleep 0.1
    done
    taillog
  fi
  exit 1
}

function on_exit {
  set +euo pipefail
  if [ ${LFD} -ne 0 ]; then
    sleep 0.05
    echo "@@@ END-OF-LOG/EXIT" >&${LFD}
    sleep 0.05
    exec {LFD}>&-
    LFD=0
  fi
  echo "--- EXIT" >&2
}
trap on_exit EXIT

function probe {
  echo "----------------------------------------------- $(date)"
  echo "PROBE №${caption}"
  rm -f ${TESTDB_DIR}/* || failed
  for case in $LIST
  do
    echo "${speculum} --random-writemap=no --ignore-dbfull --repeat=${REPEAT} --pathname=${TESTDB_DIR}/long.db --cleanup-after=no --geometry-jitter=${GEOMETRY_JITTER} $@ $case"
    if [[ ${GDB} = "yes" ]]; then
        touch ${TESTDB_DIR}/test.log \
          && ${NUMABIND} ${MONITOR} --tty=${TESTDB_DIR}/test.log --args ./mdbx_test ${probe_duration} ${speculum} --random-writemap=no --ignore-dbfull --repeat=${REPEAT} --pathname=${TESTDB_DIR}/long.db --cleanup-after=no --geometry-jitter=${GEOMETRY_JITTER} "$@" $case \
        && touch ${TESTDB_DIR}/chk-db.log \
          && ${NUMABIND} ${MONITOR} --tty=${TESTDB_DIR}/chk-db.log --args ./mdbx_chk ${TESTDB_DIR}/long.db \
        && ([ ! -e ${TESTDB_DIR}/long.db-copy ] || (touch ${TESTDB_DIR}/chk-db-copy.log && ${NUMABIND} ${MONITOR} --tty=${TESTDB_DIR}/chk-db-copy.log --args ./mdbx_chk ${TESTDB_DIR}/long.db-copy)) \
        || failed
    else
      if [[ ${REPORT_DEPTH} = "yes" && ($case = "basic" || $case = "--hill") ]]; then
        exec {LFD}> >(${TEE4PIPE} >(logger) | grep -e reach -e achieve)
      else
        exec {LFD}> >(logger)
      fi
      ${NUMABIND} ${MONITOR} ./mdbx_test ${probe_duration} ${speculum} --random-writemap=no --ignore-dbfull --repeat=${REPEAT} --pathname=${TESTDB_DIR}/long.db --cleanup-after=no --geometry-jitter=${GEOMETRY_JITTER} "$@" $case >&${LFD} \
        && ${NUMABIND} ${MONITOR} ./mdbx_chk ${TESTDB_DIR}/long.db | ${TEE4PIPE} ${TESTDB_DIR}/long-chk.log \
        && ([ ! -e ${TESTDB_DIR}/long.db-copy ] || ${NUMABIND} ${MONITOR} ./mdbx_chk ${TESTDB_DIR}/long.db-copy | ${TEE4PIPE} ${TESTDB_DIR}/long-chk-copy.log) \
        || failed
    fi
    if [ ${LFD} -ne 0 ]; then
      echo "@@@ END-OF-LOG/ITERATION" >&${LFD}
      exec {LFD}>&-
      LFD=0
    fi
  done
}

# generate caseset
declare -A caseset_id2caption
declare -A caseset_id2args
cases=0
for ((bits=2**${#options[@]}; --bits >= 0; )); do

  split=30
  cases=$((++cases))
  caseset_id2caption[${cases}]="int-key,with-dups, split=${split}"
  caseset_id2args[${cases}]="--table=+key.integer,+data.multi --keygen.split=${split} --keylen.min=min --keylen.max=max --datalen.min=min --datalen.max=max --mode=$(bits2options $bits)${syncmodes[cases%4]}"
  cases=$((++cases))
  caseset_id2caption[${cases}]="int-key,int-data, split=${split}"
  caseset_id2args[${cases}]="--table=+key.integer,+data.integer --keygen.split=${split} --keylen.min=min --keylen.max=max --datalen.min=min --datalen.max=max --mode=$(bits2options $bits)${syncmodes[cases%4]}"
  cases=$((++cases))
  caseset_id2caption[${cases}]="with-dups, split=${split}"
  caseset_id2args[${cases}]="--table=+data.multi --keygen.split=${split} --keylen.min=min --keylen.max=max --datalen.min=min --datalen.max=max --mode=$(bits2options $bits)${syncmodes[cases%4]}"
  cases=$((++cases))
  caseset_id2caption[${cases}]="int-key,fixdups, split=${split}"
  caseset_id2args[${cases}]="--table=+key.integer,+data.fixed --keygen.split=${split} --keylen.min=min --keylen.max=max --datalen=rnd --mode=$(bits2options $bits)${syncmodes[cases%4]}"
  cases=$((++cases))
  caseset_id2caption[${cases}]="fixdups, split=${split}"
  caseset_id2args[${cases}]="--table=+data.fixed --keygen.split=${split} --keylen.min=min --keylen.max=max --datalen=rnd --mode=$(bits2options $bits)${syncmodes[cases%4]}"

  split=24
  cases=$((++cases))
  caseset_id2caption[${cases}]="int-key,with-dups, split=${split}"
  caseset_id2args[${cases}]="--table=+key.integer,+data.multi --keygen.split=${split} --keylen.min=min --keylen.max=max --datalen.min=min --datalen.max=max --mode=$(bits2options $bits)${syncmodes[cases%4]}"
  cases=$((++cases))
  caseset_id2caption[${cases}]="int-key,int-data, split=${split}"
  caseset_id2args[${cases}]="--table=+key.integer,+data.integer --keygen.split=${split} --keylen.min=min --keylen.max=max --datalen.min=min --datalen.max=max --mode=$(bits2options $bits)${syncmodes[cases%4]}"
  cases=$((++cases))
  caseset_id2caption[${cases}]="with-dups, split=${split}"
  caseset_id2args[${cases}]="--table=+data.multi --keygen.split=${split} --keylen.min=min --keylen.max=max --datalen.min=min --datalen.max=max --mode=$(bits2options $bits)${syncmodes[cases%4]}"
  cases=$((++cases))
  caseset_id2caption[${cases}]="int-key,fixdups, split=${split}"
  caseset_id2args[${cases}]="--table=+key.integer,+data.fixed --keygen.split=${split} --keylen.min=min --keylen.max=max --datalen=rnd --mode=$(bits2options $bits)${syncmodes[cases%4]}"
  cases=$((++cases))
  caseset_id2caption[${cases}]="fixdups, split=${split}"
  caseset_id2args[${cases}]="--table=+data.fixed --keygen.split=${split} --keylen.min=min --keylen.max=max --datalen=rnd --mode=$(bits2options $bits)${syncmodes[cases%4]}"

  split=16
  cases=$((++cases))
  caseset_id2caption[${cases}]="int-key,w/o-dups, split=${split}"
  caseset_id2args[${cases}]="--table=+key.integer,-data.multi --keygen.split=${split} --keylen.min=min --keylen.max=max --datalen.min=min --datalen.max=1111 --mode=$(bits2options $bits)${syncmodes[cases%4]}"
  cases=$((++cases))
  caseset_id2caption[${cases}]="int-key,with-dups, split=${split}"
  caseset_id2args[${cases}]="--table=+key.integer,+data.multi --keygen.split=${split} --keylen.min=min --keylen.max=max --datalen.min=min --datalen.max=max --mode=$(bits2options $bits)${syncmodes[cases%4]}"
  cases=$((++cases))
  caseset_id2caption[${cases}]="int-key,int-data, split=${split}"
  caseset_id2args[${cases}]="--table=+key.integer,+data.integer --keygen.split=${split} --keylen.min=min --keylen.max=max --datalen.min=min --datalen.max=max --mode=$(bits2options $bits)${syncmodes[cases%4]}"
  cases=$((++cases))
  caseset_id2caption[${cases}]="w/o-dups, split=${split}"
  caseset_id2args[${cases}]="--table=-data.multi --keygen.split=${split} --keylen.min=min --keylen.max=max --datalen.min=min --datalen.max=1111 --mode=$(bits2options $bits)${syncmodes[cases%4]}"
  cases=$((++cases))
  caseset_id2caption[${cases}]="with-dups, split=${split}"
  caseset_id2args[${cases}]="--table=+data.multi --keygen.split=${split} --keylen.min=min --keylen.max=max --datalen.min=min --datalen.max=max --mode=$(bits2options $bits)${syncmodes[cases%4]}"
  cases=$((++cases))
  caseset_id2caption[${cases}]="int-key,fixdups, split=${split}"
  caseset_id2args[${cases}]="--table=+key.integer,+data.fixed --keygen.split=${split} --keylen.min=min --keylen.max=max --datalen=rnd --mode=$(bits2options $bits)${syncmodes[cases%4]}"
  cases=$((++cases))
  caseset_id2caption[${cases}]="fixdups, split=${split}"
  caseset_id2args[${cases}]="--table=+data.fixed --keygen.split=${split} --keylen.min=min --keylen.max=max --datalen=rnd --mode=$(bits2options $bits)${syncmodes[cases%4]}"

  if [ "$EXTRA" != "no" ]; then
    split=10
    cases=$((++cases))
    caseset_id2caption[${cases}]="int-key,w/o-dups, split=${split}"
    caseset_id2args[${cases}]="--table=+key.integer,-data.multi --keygen.split=${split} --keylen.min=min --keylen.max=max --datalen.min=min --datalen.max=1111 --mode=$(bits2options $bits)${syncmodes[cases%4]}"
    cases=$((++cases))
    caseset_id2caption[${cases}]="int-key,with-dups, split=${split}"
    caseset_id2args[${cases}]="--table=+key.integer,+data.multi --keygen.split=${split} --keylen.min=min --keylen.max=max --datalen.min=min --datalen.max=max --mode=$(bits2options $bits)${syncmodes[cases%4]}"
    cases=$((++cases))
    caseset_id2caption[${cases}]="int-key,int-data, split=${split}"
    caseset_id2args[${cases}]="--table=+key.integer,+data.integer --keygen.split=${split} --keylen.min=min --keylen.max=max --datalen.min=min --datalen.max=max --mode=$(bits2options $bits)${syncmodes[cases%4]}"
    cases=$((++cases))
    caseset_id2caption[${cases}]="w/o-dups, split=${split}"
    caseset_id2args[${cases}]="--table=-data.multi --keygen.split=${split} --keylen.min=min --keylen.max=max --datalen.min=min --datalen.max=1111 --mode=$(bits2options $bits)${syncmodes[cases%4]}"
    cases=$((++cases))
    caseset_id2caption[${cases}]="with-dups, split=${split}"
    caseset_id2args[${cases}]="--table=+data.multi --keygen.split=${split} --keylen.min=min --keylen.max=max --datalen.min=min --datalen.max=max --mode=$(bits2options $bits)${syncmodes[cases%4]}"
    cases=$((++cases))
    caseset_id2caption[${cases}]="int-key,fixdups, split=${split}"
    caseset_id2args[${cases}]="--table=+key.integer,+data.fixed --keygen.split=${split} --keylen.min=min --keylen.max=max --datalen=rnd --mode=$(bits2options $bits)${syncmodes[cases%4]}"
    cases=$((++cases))
    caseset_id2caption[${cases}]="fixdups, split=${split}"
    caseset_id2args[${cases}]="--table=+data.fixed --keygen.split=${split} --keylen.min=min --keylen.max=max --datalen=rnd --mode=$(bits2options $bits)${syncmodes[cases%4]}"
  fi

  split=4
  cases=$((++cases))
  caseset_id2caption[${cases}]="int-key,w/o-dups, split=${split}"
  caseset_id2args[${cases}]="--table=+key.integer,-data.multi --keygen.split=${split} --keylen.min=min --keylen.max=max --datalen.min=min --datalen.max=1111 --mode=$(bits2options $bits)${syncmodes[cases%4]}"
  cases=$((++cases))
  caseset_id2caption[${cases}]="int-key,int-data, split=${split}"
  caseset_id2args[${cases}]="--table=+key.integer,+data.integer --keygen.split=${split} --keylen.min=min --keylen.max=max --datalen.min=min --datalen.max=max --mode=$(bits2options $bits)${syncmodes[cases%4]}"
  cases=$((++cases))
  caseset_id2caption[${cases}]="w/o-dups, split=${split}"
  caseset_id2args[${cases}]="--table=-data.multi --keygen.split=${split} --keylen.min=min --keylen.max=max --datalen.min=min --datalen.max=1111 --mode=$(bits2options $bits)${syncmodes[cases%4]}"
  cases=$((++cases))
  caseset_id2caption[${cases}]="int-key,fixdups, split=${split}"
  caseset_id2args[${cases}]="--table=+key.integer,+data.fixed --keygen.split=${split} --keylen.min=min --keylen.max=max --datalen=rnd --mode=$(bits2options $bits)${syncmodes[cases%4]}"
  cases=$((++cases))
  caseset_id2caption[${cases}]="fixdups, split=${split}"
  caseset_id2args[${cases}]="--table=+data.fixed --keygen.split=${split} --keylen.min=min --keylen.max=max --datalen=rnd --mode=$(bits2options $bits)${syncmodes[cases%4]}"
done

###############################################################################
# 6. run stochastic iterations

function pass {
  for ((round=1; round <= ROUNDS; ++round)); do
    echo "======================================================================="
    if [[ $ROUNDS > 1 ]]; then
      ${BANNER} "$nops / $wbatch / round $round of $ROUNDS"
    else
      ${BANNER} "$nops / $wbatch"
    fi

    seed=$(($(date +%s) + RANDOM))
    subcase=0
    # Fisher-Yates over the ids 1..cases, $RANDOM only: the previous
    # `seq | shuf` needed the GNU coreutils that a stock macOS lacks, and
    # their absence silently ran zero probes under the green "ALL DONE".
    ids=()
    for ((i = 1; i <= cases; ++i)); do
      ids[i-1]=$i
    done
    for ((i = cases - 1; i > 0; --i)); do
      j=$((RANDOM % (i + 1)))
      tmp=${ids[i]}
      ids[i]=${ids[j]}
      ids[j]=$tmp
    done
    for id in "${ids[@]}"; do
      caption="$((++count)) ${caseset_id2caption[${id}]}, case $((++subcase))/${id} of ${cases}" probe \
        --prng-seed=${seed} --pagesize=${PAGESIZE} --size-upper-upto=${db_size_mb}M ${caseset_id2args[${id}]} --nops=$nops --batch.write=$wbatch
      if [[ ${whole_timeout} != "" && $(date +%s) > ${whole_timeout} ]]; then
        echo "=== WHOLE DURATION LIMIT ========== $(date)"
	exit 0
      fi
    done
  done
}

if [ "$DELAY" != "0" ]; then
  sleep $DELAY
fi

whole_timeout=
if [[ $DURATION_WHOLE != "" && $DURATION_WHOLE > 0 ]]; then
  whole_timeout=$(($(date +%s) + ${DURATION_WHOLE}))
fi
probe_duration=
if [[ $DURATION_PROBE != "" && $DURATION_PROBE > 0 ]]; then
  probe_duration="--duration=${DURATION_PROBE}s"
fi

count=0
loop=0
if [[ $SMALL != "yes" ]]; then
  for nops in 10 33 100 333 1000 3333 10000 33333 100000 333333 1000000 3333333 10000000 33333333 100000000 333333333 1000000000; do
    if [ $nops -lt $FROM ]; then continue; fi
    if [ $nops -gt $UPTO ]; then echo "The '--upto $UPTO' limit reached"; break; fi
    if [ -n "$LOOPS" ] && [ $loop -ge "$LOOPS" ]; then echo "The '--loops $LOOPS' limit reached"; break; fi
    echo "======================================================================="
    wbatch=$((nops / 7 + 1))
    speculum=$([ $nops -le 1000 ] && echo '--speculum' || true)
    while true; do
      pass
      loop=$((loop + 1))
      if [ -n "$LOOPS" ] && [ $loop -ge "$LOOPS" ]; then break; fi
      wbatch=$(((wbatch > 7) ? wbatch / 7 : 1))
      if [ $wbatch -eq 1 -o $((nops / wbatch)) -gt 1000 ]; then break; fi
    done # batch (write-ops per txn)
  done # n-ops
else
  for ((wbatch=FROM; wbatch<=UPTO; ++wbatch)); do
    if [ -n "$LOOPS" ] && [ $loop -ge "$LOOPS" ]; then echo "The '--loops $LOOPS' limit reached"; break; fi
    echo "======================================================================="
    speculum=$([ $wbatch -le 1000 ] && echo '--speculum' || true)
    nops=$((wbatch / 7 + 1))
    pass
    loop=$((loop + 1))
  done # wbatch
fi

echo "=== ALL DONE ====================== $(date)"
