# This makefile is for GNU Make 3.81 or above, and nowadays provided
# just for compatibility and preservation of traditions.
#
# Please use CMake in case of any difficulties or
# problems with this old-school's magic.
#
################################################################################
#
# Basic internal definitions. For a customizable variables and options see below.
#
$(info // The GNU Make $(MAKE_VERSION))
SHELL         := $(shell env bash -c 'echo $$BASH')
MAKE_VERx3    := $(shell printf "%3s%3s%3s" $(subst ., ,$(MAKE_VERSION)))
BASH_VERx2    := $(shell printf "%3s%3s" $$(echo $${BASH_VERSION} | cut -d . -f 1,2 | tr . ' '))
make_lt_3_81  := $(shell expr "$(MAKE_VERx3)" "<" "  3 81")
ifneq ($(make_lt_3_81),0)
$(error Please use GNU Make 3.81 or above)
endif
make_ge_4_1   := $(shell expr "$(MAKE_VERx3)" ">=" "  4  1")
make_ge_4_4   := $(shell expr "$(MAKE_VERx3)" ">=" "  4  4")
bash_ge_4_3   := $(shell expr "$(BASH_VERx2)" ">=" "  4  3")
SRC_PROBE_C   := $(shell [ -f mdbx.c ] && echo mdbx.c || echo src/osal/details.c)
SRC_PROBE_CXX := $(shell [ -f mdbx.c++ ] && echo mdbx.c++ || echo src/mdbx.c++)
UNAME         := $(shell uname -s 2>/dev/null || echo Unknown)

define cxx_filesystem_probe
  int main(int argc, const char*argv[]) {
    mdbx::filesystem::path probe(argv[0]);
    if (argc != 1) throw mdbx::filesystem::filesystem_error(std::string("fake"), std::error_code());
    return mdbx::filesystem::is_directory(probe.relative_path());
  }
endef
#
################################################################################
#
# Use `make options` to list the available libmdbx build options.
#
# Note that the defaults should already be correct for most platforms;
# you should not need to change any of these. Read their descriptions
# in the README and source code (see src/options.h) if you do.
#

# install sandbox
DESTDIR ?=
INSTALL ?= install
# install prefixes (inside sandbox)
prefix  ?= /usr/local
mandir  ?= $(prefix)/man
# lib/bin suffix for multiarch/biarch, e.g. '.x86_64'
suffix  ?=

# toolchain
CC      ?= gcc
CXX     ?= g++
CFLAGS_EXTRA ?=
LD      ?= ld
CMAKE	?= "$(shell which cmake 2>&-)"
CMAKE_OPT ?= $(MDBX_BUILD_OPTIONS)
# The extra cmake options a caller appends to every configure the `make
# check` chain and the sanitizer/assertion flavors run - the scheduled
# no-skip legs' gate pin (the ci-linux `check`/`ci-linux-control` jobs pass
# -DMDBX_TEST_GTEST_RUNTIME_LIMITS=OFF through it,
# `@anchor:make-check-no-runtime-limits`; the composite MDBX_BUILD_OPTIONS
# below carries it to the Makefile-path compiles the smoke path runs).
GNUMAKE_EXTRA_CMAKE ?=
CTEST	?= ctest
CTEST_OPT ?=
# The number of parallel ctest jobs (the house -j4).
CTEST_JOBS	?= 4
# The flavor of the CMake build tree: empty for the default @cmake-ninja-build,
# or a suffix like "asan"/"ubsan"/"memcheck"/"assertions" to configure and build
# a dedicated @cmake-ninja-<flavor> tree (see the sanitizer/memcheck flavors).
FLAVOR	?=
FLAVOR_DIR = $(if $(FLAVOR),@cmake-ninja-$(FLAVOR),@cmake-ninja-build)
# target directory for `make dist`
DIST_DIR ?= dist
# sanitizers
# abort_on_error=1: a sanitizer failure abort()s instead of exit(1), so the
# core dump machinery of the test targets below (and of the CI capture,
# tests/ci/enable-core-dumps.sh) gets the core - the report still goes to
# its log/stderr, and the run fails either way. The ASan-only
# disable_coredump=0 fights ASan's own default disable_coredump=1, which
# lowers RLIMIT_CORE itself (to 1 on Linux, 0 elsewhere) and would silence
# the core even after abort() (the standalone UBSan has no such option, so
# it is not set there).
ASAN_OPTIONS	?=log_path=asan.log:poison_history_size=42:abort_on_error=1:disable_coredump=0
UBSAN_OPTIONS	?=log_path=ubsan.log:print_stacktrace=1:abort_on_error=1

# Core dumps for the crash-prone test targets (the owner's directive,
# 2026-12-28): the recipe line's shell gets RLIMIT_CORE raised and, when the
# caller has not provided a dump directory, a fresh MDBX_TEST_COREDIR -
# @tmp/cores/<flavor>/<target>, the stale cores wiped before the run. The
# guard keeps one source of truth: on CI the job-level MDBX_TEST_COREDIR of
# tests/ci/enable-core-dumps.sh wins - it is the dump dir, that step has
# pointed the system core_pattern at it - and tests/stochastic.sh honours
# the preset variable the same way, not rewriting the pattern mid-run.
# This make layer itself never touches the core_pattern: where a local core
# actually lands is decided by the system core_pattern alone - a relative
# pattern puts it into the test process's cwd, a pipe handler (apport,
# systemd-coredump) into its own storage - so to collect into the prepared
# directory locally, point the system core_pattern at the exported
# directory yourself.
# The dead children of the test framework are recorded as the `coredump`
# status either way (tests/framework/osal-unix.c++). The flavors prefix
# their subdirectories with $(FLAVOR), so `make test test-asan -j` does not
# race over one dir, and the stale cores of a previous run are wiped before
# the run - a red run's dump directory holds exactly its own cores.
CORE_DUMP_ENV = ulimit -c unlimited 2>/dev/null || echo '  WARN: RLIMIT_CORE raise failed - core dumps stay off' >&2; \
	if [ -z "$${MDBX_TEST_COREDIR:-}" ]; then \
		rm -rf '@tmp/cores/$(if $(FLAVOR),$(FLAVOR)/)$@'; mkdir -p '@tmp/cores/$(if $(FLAVOR),$(FLAVOR)/)$@'; \
		export MDBX_TEST_COREDIR='@tmp/cores/$(if $(FLAVOR),$(FLAVOR)/)$@'; \
	fi;

# build options
MDBX_DEBUG           ?=
MDBX_CHECKING        ?=
MDBX_BUILD_OPTIONS   ?=$(if $(MDBX_DEBUG),-DMDBX_DEBUG=$(MDBX_DEBUG) ,)$(if $(MDBX_CHECKING),-DMDBX_CHECKING=$(MDBX_CHECKING) ,)$(GNUMAKE_EXTRA_CMAKE)
MDBX_BUILD_TIMESTAMP ?=$(if $(SOURCE_DATE_EPOCH),$(SOURCE_DATE_EPOCH),$(shell date +%Y-%m-%dT%H:%M:%S%z))
MDBX_BUILD_CXX       ?=YES
MDBX_BUILD_METADATA  ?=

# probe and compose common compiler flags with variable expansion trick (seems this work two times per session for GNU Make 3.81)
CFLAGS       ?= $(strip $(eval CFLAGS := -std=gnu11 -O2 -g -Wall -Werror -Wextra -Wpedantic -ffunction-sections -fPIC -fvisibility=hidden -pthread -Wno-error=attributes $$(shell for opt in -fno-semantic-interposition -Wno-unused-command-line-argument -Wno-tautological-compare; do [ -z "$$$$($(CC) '-DMDBX_BUILD_FLAGS="probe"' $$$${opt} -c $(SRC_PROBE_C) -o /dev/null >/dev/null 2>&1 || echo failed)" ] && echo "$$$${opt} "; done)$(CFLAGS_EXTRA))$(CFLAGS))

# choosing C++ standard with variable expansion trick (seems this work two times per session for GNU Make 3.81)
CXXSTD       ?= $(eval CXXSTD := $$(shell for std in gnu++23 c++23 gnu++2b c++2b gnu++20 c++20 gnu++2a c++2a gnu++17 c++17 gnu++1z c++1z gnu++14 c++14 gnu++1y c++1y gnu+11 c++11 gnu++0x c++0x; do $(CXX) -std=$$$${std} -DMDBX_BUILD_CXX=1 -c $(SRC_PROBE_CXX) -o /dev/null 2>probe4std-$$$${std}.err >/dev/null && echo "-std=$$$${std}" && exit; done))$(CXXSTD)
CXXFLAGS     ?= $(strip $(CXXSTD) $(filter-out -std=gnu11,$(CFLAGS)))

# libraries and options for linking
EXE_LDFLAGS  ?= -pthread
ifneq ($(make_ge_4_1),1)
# don't use variable expansion trick as workaround for bugs of GNU Make before 4.1
LIBS         ?= $(shell $(uname2libs))
LDFLAGS      ?= $(shell $(uname2ldflags))
LIB_STDCXXFS ?= $(shell echo '$(cxx_filesystem_probe)' | cat mdbx.h++ - | sed $$'1s/\xef\xbb\xbf//' | grep -v 'pragma once' | $(CXX) -x c++ $(CXXFLAGS) -Wno-error - -Wl,--allow-multiple-definition -lstdc++fs $(LIBS) $(LDFLAGS) $(EXE_LDFLAGS) -o /dev/null 2>probe4lstdfs.err >/dev/null && echo '-Wl,--allow-multiple-definition -lstdc++fs')
else
# using variable expansion trick to avoid repeaded probes
LIBS         ?= $(eval LIBS := $$(shell $$(uname2libs)))$(LIBS)
LDFLAGS      ?= $(eval LDFLAGS := $$(shell $$(uname2ldflags)))$(LDFLAGS)
LIB_STDCXXFS ?= $(eval LIB_STDCXXFS := $$(shell echo '$$(cxx_filesystem_probe)' | cat mdbx.h++ - | sed $$$$'1s/\xef\xbb\xbf//' | grep -v '#pragma once' | $(CXX) -x c++ $(CXXFLAGS) -Wno-error - -Wl,--allow-multiple-definition -lstdc++fs $(LIBS) $(LDFLAGS) $(EXE_LDFLAGS) -o /dev/null 2>probe4lstdfs.err >/dev/null && echo '-Wl,--allow-multiple-definition -lstdc++fs'))$(LIB_STDCXXFS)
endif

ifneq ($(make_ge_4_4),1)
.NOTPARALLEL:
WAIT         =
else
WAIT         = .WAIT
endif

ifeq ($(bash_ge_4_3),1)
STOCHASTIC   = ./tests/stochastic.sh
else
STOCHASTIC   = echo "Skip running stochastic script since Bash < 4.3"
endif

################################################################################

define uname2sosuffix
  case "$(UNAME)" in
    Darwin*|Mach*) echo dylib;;
    CYGWIN*|MINGW*|MSYS*|Windows*) echo dll;;
    *) echo so;;
  esac
endef

define uname2ldflags
  case "$(UNAME)" in
    CYGWIN*|MINGW*|MSYS*|Windows*)
      echo '-Wl,--gc-sections,-O1,--as-needed';
      ;;
    *)
      $(LD) --help 2>/dev/null | grep -q -- --gc-sections && echo '-Wl,--gc-sections,-z,relro,-O1';
      $(LD) --help 2>/dev/null | grep -q -- -dead_strip && echo '-Wl,-dead_strip';
      $(LD) --help 2>/dev/null | grep -q -- --as-needed && echo '-Wl,--as-needed';
      ;;
  esac
endef

# TIP: try adding '-Wl,--no-as-needed,-lrt' for the ability to build with modern glibc, and then use with the old.
define uname2libs
  case "$(UNAME)" in
    CYGWIN*|MINGW*|MSYS*|Windows*)
      echo '-lntdll -lwinmm';
      ;;
    *SunOS*|*Solaris*)
      echo '-lkstat -lrt';
      ;;
    *Darwin*|OpenBSD*)
      echo '';
      ;;
    *)
      echo '-lrt -latomic';
      ;;
  esac
endef

SO_SUFFIX  := $(shell $(uname2sosuffix))
HEADERS    := mdbx.h mdbx.h++
#> dist-cutoff-begin
HEADERS	   += $(wildcard src/*.h) $(wildcard mdbx++/*.h++)
#< dist-cutoff-end
LIBRARIES  := libmdbx.a libmdbx.$(SO_SUFFIX)
TOOLS      := chk copy defrag drop dump load stat
MDBX_TOOLS := $(addprefix mdbx_,$(TOOLS))
MANPAGES   := mdbx_stat.1 mdbx_copy.1 mdbx_dump.1 mdbx_load.1 mdbx_chk.1 mdbx_drop.1 mdbx_defrag.1
TIP        := // TIP:

.PHONY: all help options lib libs tools clean install uninstall check_buildflags_tag tools-static run-ut
.PHONY: install-strip install-no-strip strip libmdbx mdbx show-options lib-static lib-shared cmake-build ninja

boolean = $(if $(findstring $(strip $($1)),YES Yes yes y ON On on 1 true True TRUE),1,$(if $(findstring $(strip $($1)),NO No no n OFF Off off 0 false False FALSE),,$(error Wrong value `$($1)` of $1 for YES/NO option)))
select_by = $(if $(call boolean,$(1)),$(2),$(3))

ifeq ("$(origin V)", "command line")
  MDBX_BUILD_VERBOSE := $(V)
endif
ifndef MDBX_BUILD_VERBOSE
  MDBX_BUILD_VERBOSE := 0
endif

ifeq ($(call boolean,MDBX_BUILD_VERBOSE),1)
  QUIET :=
  HUSH :=
  $(info $(TIP) Use `make V=0` for quiet.)
else
  QUIET := @
  HUSH := >/dev/null
  $(info $(TIP) Use `make V=1` for verbose.)
endif

ifeq ($(UNAME),Darwin)
  $(info $(TIP) Use `brew install gnu-sed gnu-tar` and add ones to the beginning of the PATH.)
endif

all: show-options $(LIBRARIES) $(MDBX_TOOLS)

help:
	@echo "  make all                 - build libraries and tools"
	@echo "  make help                - print this help"
	@echo "  make options             - list build options"
	@echo "  make lib                 - build libraries, also lib-static and lib-shared"
	@echo "  make tools               - build the tools"
	@echo "  make tools-static        - build the tools with statically linking with system libraries and compiler runtime"
	@echo "  make clean               "
	@echo "  make install             "
	@echo "  make uninstall           "
	@echo "  make cmake-build | ninja - build by CMake & Ninja"
	@echo ""
	@echo "  make strip               - strip debug symbols from binaries"
	@echo "  make install-no-strip    - install explicitly without strip"
	@echo "  make install-strip       - install explicitly with strip"
	@echo ""
	@echo "  make bench               - run ioarena-benchmark"
	@echo "  make bench-couple        - run ioarena-benchmark for mdbx and lmdb"
	@echo "  make bench-triplet       - run ioarena-benchmark for mdbx, lmdb, sqlite3"
	@echo "  make bench-quartet       - run ioarena-benchmark for mdbx, lmdb, rocksdb, wiredtiger"
	@echo "  make bench-clean         - remove temp database(s) after benchmark"
	@echo "  make test                - basic test(s)"
	@echo "  make build-test          - build test(s) executable(s)"
	@echo "  make test-asan           - build with AddressSanitizer and run basic test"
	@echo "  make test-leak           - build with LeakSanitizer and run basic test"
	@echo "  make test-assertions     - the whole test suite with MDBX_CHECKING=2 assertions"
	@echo "  make test-ubsan          - build with UndefinedBehaviourSanitizer and run basic test"
	@echo "  make test-memcheck       - build with Valgrind support and run basic test under memcheck tool"
#> dist-cutoff-begin
	@echo ""
	@echo "  make build-stochastic    - build framework for stochastic test"
	@echo "  make check               - smoke test with amalgamation and installation checking"
	@echo "  make smoke               - fast smoke test"
	@echo "  make smoke-t1            - T1 fast deterministic smoke (seconds, fixed seeds)"
	@echo "  make smoke-t2            - T2 medium smoke (quick-smoke family)"
	@echo "  make smoke-t3            - T3 long/full stochastic runs (milestone/nightly)"
	@echo "  make select-tests        - impact-based CTest selection for changed paths"
	@echo "  make smoke-memcheck      - build with Valgrind support and run smoke test under memcheck tool"
	@echo "  make smoke-fault         - execute transaction owner failure smoke testcase"
	@echo "  make smoke-singleprocess - execute single-process smoke test"
	@echo "  make test-long           - execute long test which runs for several weeks, or until interruption"
	@echo "  make test-singleprocess  - execute single-process basic test (also used by make cross-qemu)"
	@echo "  make cross-gcc           - check cross-compilation without test execution"
	@echo "  make cross-qemu          - run cross-compilation and execution basic test with QEMU"
	@echo "  make gcc-analyzer        - run gcc-analyzer (mostly useless for now)"
	@echo ""
	@echo "  make dist                - build amalgamated source code"
	@echo "  make docsite             - build the unified documentation site (build/docsite/{en,ru}, incl. textbook PDFs)"
	@echo "  make test-doxygen        - strict audit of the doxygen comments completeness in the public headers"
	@echo "  make books               - build the textbook (HTML + PDF, build/textbook/{ru,en})"
	@echo "  make check-links-live  - verify the libmdbx.dqdkfa.ru links over the network"
	@echo "  make release-assets      - build release assets"
	@echo "  make reformat            - reformat source code with clang-format"
#< dist-cutoff-end

show-options:
	@echo "  MDBX_BUILD_OPTIONS   = $(MDBX_BUILD_OPTIONS)"
	@echo "  MDBX_BUILD_CXX       = $(MDBX_BUILD_CXX)"
	@echo "  MDBX_BUILD_TIMESTAMP = $(MDBX_BUILD_TIMESTAMP)"
	@echo "  MDBX_BUILD_METADATA  = $(MDBX_BUILD_METADATA)"
	@echo '$(TIP) Use `make options` to listing available build options.'
	@echo $(call select_by,MDBX_BUILD_CXX,"  CXX      =`which $(CXX)` | `$(CXX) --version | head -1`","  CC       =`which $(CC)` | `$(CC) --version | head -1`")
	@echo $(call select_by,MDBX_BUILD_CXX,"  CXXFLAGS =$(CXXFLAGS)","  CFLAGS   =$(CFLAGS)")
	@echo $(call select_by,MDBX_BUILD_CXX,"  LDFLAGS  =$(LDFLAGS) $(LIB_STDCXXFS) $(LIBS) $(EXE_LDFLAGS)","  LDFLAGS  =$(LDFLAGS) $(LIBS) $(EXE_LDFLAGS)")
	@echo '$(TIP) Use `make help` to listing available targets.'

options:
	@echo "  INSTALL      =$(INSTALL)"
	@echo "  DESTDIR      =$(DESTDIR)"
	@echo "  prefix       =$(prefix)"
	@echo "  mandir       =$(mandir)"
	@echo "  suffix       =$(suffix)"
	@echo ""
	@echo "  CC           =$(CC)"
	@echo "  CFLAGS_EXTRA =$(CFLAGS_EXTRA)"
	@echo "  CFLAGS       =$(CFLAGS)"
	@echo "  CXX          =$(CXX)"
	@echo "  CXXSTD       =$(CXXSTD)"
	@echo "  CXXFLAGS     =$(CXXFLAGS)"
	@echo ""
	@echo "  LD           =$(LD)"
	@echo "  LDFLAGS      =$(LDFLAGS)"
	@echo "  EXE_LDFLAGS  =$(EXE_LDFLAGS)"
	@echo "  LIBS         =$(LIBS)"
	@echo ""
	@echo "  MDBX_BUILD_OPTIONS   = $(MDBX_BUILD_OPTIONS)"
	@echo "  MDBX_BUILD_TIMESTAMP = $(MDBX_BUILD_TIMESTAMP)"
	@echo "  MDBX_BUILD_METADATA  = $(MDBX_BUILD_METADATA)"
	@echo ""
	@echo "## Assortment items for MDBX_BUILD_OPTIONS:"
	@echo "##   Note that the defaults should already be correct for most platforms;"
	@echo "##   you should not need to change any of these. Read their descriptions"
#> dist-cutoff-begin
ifeq ($(wildcard mdbx.c),mdbx.c)
#< dist-cutoff-end
	@echo "##   in the README and source code (see mdbx.c) if you do."
	@grep -h '#ifndef MDBX_' mdbx.c | grep -v BUILD | sort -u | sed 's/#ifndef /  /'
#> dist-cutoff-begin
else
	@echo "##   in the README and source code (see src/options.h) if you do."
	@grep -h '#ifndef MDBX_' src/*.h | grep -v BUILD | sort -u | sed 's/#ifndef /  /'
endif
#< dist-cutoff-end

lib libs libmdbx mdbx: libmdbx.a libmdbx.$(SO_SUFFIX)

tools: $(MDBX_TOOLS)
tools-static: $(addsuffix .static,$(MDBX_TOOLS)) $(addsuffix .static-lto,$(MDBX_TOOLS))

strip: all
	@echo '  STRIP libmdbx.$(SO_SUFFIX) $(MDBX_TOOLS)'
	$(TRACE )strip libmdbx.$(SO_SUFFIX) $(MDBX_TOOLS)

clean:
	@echo '  CLEANING...'
	$(QUIET)rm -rf $(MDBX_TOOLS) mdbx_test @* *.[ao] *.[ls]o *.$(SO_SUFFIX) *.dSYM *~ tmp.db/* \
		*.gcov *.log *.err src/*.o tests/*.o tests/framework/*.o tests/ut/*.o tests/issues/*.o \
		mdbx_legacy_example mdbx_modern_example dist @dist-check \
		config-gnumake.h src/config-gnumake.h *.tar* @buildflags.tag @dist-checked.tag \
		mdbx_*.static mdbx_*.static-lto CMakeFiles build/docsite build/textbook build/tmp

MDBX_BUILD_FLAGS =$(strip MDBX_BUILD_CXX=$(MDBX_BUILD_CXX) $(MDBX_BUILD_OPTIONS) $(call select_by,MDBX_BUILD_CXX,$(CXXFLAGS) $(LDFLAGS) $(LIB_STDCXXFS) $(LIBS),$(CFLAGS) $(LDFLAGS) $(LIBS)))
check_buildflags_tag:
	$(QUIET)if [ "$(MDBX_BUILD_FLAGS)" != "$$(cat @buildflags.tag 2>&1)" ]; then \
		echo "  TOUCH @buildflags.tag to force re-build with the (new) specified flags..." && \
		echo '$(MDBX_BUILD_FLAGS)' > @buildflags.tag; \
	fi

@buildflags.tag: check_buildflags_tag $(WAIT)

lib-static libmdbx.a: mdbx-static.o $(call select_by,MDBX_BUILD_CXX,mdbx++-static.o)
	@echo '  AR $@'
	$(QUIET)$(AR) rcs $@ $? $(HUSH)

lib-shared libmdbx.$(SO_SUFFIX): mdbx-dylib.o $(call select_by,MDBX_BUILD_CXX,mdbx++-dylib.o)
	@echo '  LD $@'
	$(QUIET)$(call select_by,MDBX_BUILD_CXX,$(CXX) $(CXXFLAGS),$(CC) $(CFLAGS)) $^ -pthread -shared $(LDFLAGS) $(call select_by,MDBX_BUILD_CXX,$(LIB_STDCXXFS)) $(LIBS) -o $@

# The assertions flavor: a dedicated @cmake-ninja-assertions tree, so the
# MDBX_CHECKING=2 build neither re-configures the shared @cmake-ninja-build
# nor races with it under `make -j`.
ninja-assertions:
	$(QUIET)$(MAKE) --no-print-directory IOARENA=false FLAVOR=assertions MDBX_CHECKING=2 \
		MDBX_BUILD_OPTIONS='$(MDBX_BUILD_OPTIONS) -DMDBX_CHECKING=2' ninja
ninja-debug: CMAKE_OPT += -DCMAKE_BUILD_TYPE=Debug
ninja-debug: cmake-build
ninja: cmake-build
cmake-build:
	@echo "  RUN: cmake -G Ninja && cmake --build in $(FLAVOR_DIR)"
	$(QUIET)mkdir -p $(FLAVOR_DIR) && ASAN_OPTIONS=$(ASAN_OPTIONS) UBSAN_OPTIONS=$(UBSAN_OPTIONS) $(CMAKE) $(CMAKE_OPT) -G Ninja -S . -B $(FLAVOR_DIR) && $(CMAKE) --build $(FLAVOR_DIR)

ctest: cmake-build
	@echo "  RUN: ctest .. in $(FLAVOR_DIR)"
	$(QUIET)$(CORE_DUMP_ENV) ASAN_OPTIONS=$(ASAN_OPTIONS) UBSAN_OPTIONS=$(UBSAN_OPTIONS) $(CTEST) --test-dir $(FLAVOR_DIR) --parallel $(CTEST_JOBS) --schedule-random $(CTEST_OPT)

run-ut: mdbx_legacy_example $(call select_by,MDBX_BUILD_CXX,mdbx_modern_example,)
	$(QUIET)$(CORE_DUMP_ENV) for UT in $^; do echo "  Running $$UT" && ASAN_OPTIONS=$(ASAN_OPTIONS) UBSAN_OPTIONS=$(UBSAN_OPTIONS) ./$${UT} || exit -1; done

TEST_TARGETS :=
TEST_BUILD_TARGETS :=
ifneq ($(CMAKE),"")
TEST_TARGETS += ctest
TEST_BUILD_TARGETS += cmake-build
endif
TEST_TARGETS += mdbx_legacy_example $(call select_by,MDBX_BUILD_CXX,mdbx_modern_example,)
#> dist-cutoff-begin
TEST_TARGETS += test-stochastic
TEST_BUILD_TARGETS += build-stochastic
#< dist-cutoff-end

.PHONY: ninja-assertions ninja-debug ninja $(TEST_TARGETS) $(TEST_BUILD_TARGETS) test-ubsan test-asan test-memcheck test-leak test-assertion test-assertions test build-test smoke check

# glibc heap hardening for the test runs (Linux/glibc only; the vars are
# no-ops elsewhere): freed chunks are filled with the inverted perturbation
# byte and allocation inconsistencies abort, so use-after-free fails fast
# instead of leaking through allocator reuse luck. Target-specific exports
# propagate to the recursive make invocations, and stay local to the test
# targets - benchmarks and third-party tools (ioarena) are not affected.
test: export MALLOC_CHECK_ := 7
test: export MALLOC_PERTURB_ := 42
test-ci: export MALLOC_CHECK_ := 7
test-ci: export MALLOC_PERTURB_ := 42
test: $(TEST_TARGETS)
build-test: $(TEST_BUILD_TARGETS)

test-valgrind: test-memcheck
smoke-valgrind: smoke-memcheck

# The sanitizer/memcheck/assertions test flavors run as recursive makes:
# each configures and builds its own @cmake-ninja-<flavor> tree (see FLAVOR)
# instead of re-configuring the shared @cmake-ninja-build back and forth,
# so the flavors neither thrash nor race under `make test-asan test-memcheck -j`.

smoke-ubsan: CFLAGS_EXTRA += -DENABLE_UBSAN -Ofast -fsanitize=undefined -fsanitize-undefined-trap-on-error -fno-sanitize-recover=all
smoke-ubsan: MDBX_CHECKING=2
smoke-ubsan: smoke
test-ubsan:
	$(QUIET)$(CORE_DUMP_ENV) $(MAKE) --no-print-directory IOARENA=false FLAVOR=ubsan MDBX_CHECKING=2 \
		CMAKE_OPT='$(CMAKE_OPT) -DMDBX_CHECKING=2 -DENABLE_UBSAN:BOOL=ON -DENABLE_ASAN:BOOL=OFF -DENABLE_MEMCHECK:BOOL=OFF $(GNUMAKE_EXTRA_CMAKE)' \
		CFLAGS_EXTRA='$(CFLAGS_EXTRA) -DENABLE_UBSAN -Ofast -fsanitize=undefined -fsanitize-undefined-trap-on-error -fno-sanitize-recover=all' \
		test

smoke-asan: CFLAGS_EXTRA += -Os -fsanitize=address
smoke-asan: MDBX_CHECKING=2
smoke-asan: smoke
test-asan:
	$(QUIET)$(CORE_DUMP_ENV) $(MAKE) --no-print-directory IOARENA=false FLAVOR=asan MDBX_CHECKING=2 \
		CMAKE_OPT='$(CMAKE_OPT) -DMDBX_CHECKING=2 -DENABLE_UBSAN:BOOL=OFF -DENABLE_ASAN:BOOL=ON -DENABLE_MEMCHECK:BOOL=OFF $(GNUMAKE_EXTRA_CMAKE)' \
		CFLAGS_EXTRA='$(CFLAGS_EXTRA) -Os -fsanitize=address' \
		test

smoke-memcheck: CFLAGS_EXTRA += -Ofast -DENABLE_MEMCHECK
smoke-memcheck: MDBX_CHECKING=1
smoke-memcheck: smoke
test-memcheck:
	$(QUIET)$(MAKE) --no-print-directory IOARENA=false FLAVOR=memcheck MDBX_CHECKING=1 \
		CMAKE_OPT='$(CMAKE_OPT) -DMDBX_CHECKING=1 -DENABLE_UBSAN:BOOL=OFF -DENABLE_ASAN:BOOL=OFF -DENABLE_MEMCHECK:BOOL=ON' \
		CFLAGS_EXTRA='$(CFLAGS_EXTRA) -Ofast -DENABLE_MEMCHECK' \
		CTEST_OPT='$(CTEST_OPT) -T memcheck' build-test build-stochastic ctest
# The Valgrind wall-time red line (tests/AGENTS.md, "Test timeouts",
# issue https://github.com/Mithril-mine/libmdbx-devel/issues/1074): a unit
# over 1800 s under memcheck fails the make; the ctest step above has just
# written the DynamicAnalysis logs the checker reads.
	@echo '  CHECK `tests/ci/check-valgrind-walltime.py @cmake-ninja-memcheck`...'
	$(QUIET)python3 tests/ci/check-valgrind-walltime.py @cmake-ninja-memcheck
	@echo '  RUNNING `tests/stochastic.sh --with-valgrind --loops 2`...'
	$(QUIET)$(STOCHASTIC) --with-valgrind --loops 2 --pagesize min --db-upto-mb 256 --skip-make >$(TEST_LOG) || (cat $(TEST_LOG) && false)

test-assertions: test-assertion
test-assertion:
	$(QUIET)$(CORE_DUMP_ENV) $(MAKE) --no-print-directory IOARENA=false FLAVOR=assertions \
		MDBX_BUILD_OPTIONS='$(MDBX_BUILD_OPTIONS) -DMDBX_CHECKING=2' test

test-leak:
	@echo '  RE-TEST with `-fsanitize=leak` option...'
	$(QUIET)$(CORE_DUMP_ENV) $(MAKE) IOARENA=false CXXSTD=$(CXXSTD) CFLAGS_EXTRA="-fsanitize=leak" test-stochastic

mdbx_legacy_example: mdbx.h examples/example-mdbx.c libmdbx.$(SO_SUFFIX)
	@echo '  CC+LD $@'
	$(QUIET)$(CC) $(CFLAGS) -I. examples/example-mdbx.c ./libmdbx.$(SO_SUFFIX) -o $@

mdbx_modern_example: mdbx.h examples/example-mdbx.c++ libmdbx.$(SO_SUFFIX)
	@echo '  CC+LD $@'
	$(QUIET)$(CXX) $(CXXFLAGS) -I. examples/example-mdbx.c++ ./libmdbx.$(SO_SUFFIX) -o $@

#> dist-cutoff-begin
ifeq ($(wildcard mdbx.c),mdbx.c)
#< dist-cutoff-end

################################################################################
# Amalgamated source code, i.e. distributed after `make dist`
MAN_SRCDIR := man1/

dist:
	@echo '  Starting 2026 libmdbx is distributed in an amalgamated source code form.'
	@echo '  So amalgamation is no longer required. Please update your build scripts.'

config-gnumake.h: @buildflags.tag mdbx.c $(lastword $(MAKEFILE_LIST)) LICENSE NOTICE COPYRIGHT
	@echo '  MAKE $@'
	$(QUIET)(echo '#define MDBX_BUILD_TIMESTAMP "$(MDBX_BUILD_TIMESTAMP)"' \
	&& echo "#define MDBX_BUILD_FLAGS \"$$(cat @buildflags.tag)\"" \
	&& echo '#define MDBX_BUILD_COMPILER "$(shell (LC_ALL=C $(CC) --version || echo 'Please use GCC or CLANG compatible compiler') | head -1)"' \
	&& echo '#define MDBX_BUILD_TARGET "$(shell set -o pipefail; (LC_ALL=C $(CC) -v 2>&1 | grep -i '^Target:' | cut -d ' ' -f 2- || (LC_ALL=C $(CC) --version | grep -qi e2k && echo E2K) || echo 'Please use GCC or CLANG compatible compiler') | head -1)"' \
	&& echo '#define MDBX_BUILD_CXX $(call select_by,MDBX_BUILD_CXX,1,0)' \
	&& echo '#define MDBX_BUILD_METADATA "$(MDBX_BUILD_METADATA)"' \
	) >$@

mdbx-dylib.o: config-gnumake.h mdbx.c mdbx.h mdbx-internals.h $(lastword $(MAKEFILE_LIST)) LICENSE NOTICE COPYRIGHT
	@echo '  CC $@'
	$(QUIET)$(CC) $(CFLAGS) $(MDBX_BUILD_OPTIONS) '-DMDBX_CONFIG_H="config-gnumake.h"' -DLIBMDBX_EXPORTS=1 -c mdbx.c -o $@

mdbx-static.o: config-gnumake.h mdbx.c mdbx.h mdbx-internals.h $(lastword $(MAKEFILE_LIST)) LICENSE NOTICE COPYRIGHT
	@echo '  CC $@'
	$(QUIET)$(CC) $(CFLAGS) $(MDBX_BUILD_OPTIONS) '-DMDBX_CONFIG_H="config-gnumake.h"' -ULIBMDBX_EXPORTS -c mdbx.c -o $@

mdbx++-dylib.o: config-gnumake.h mdbx.c++ $(HEADERS) mdbx-internals.h $(lastword $(MAKEFILE_LIST)) LICENSE NOTICE COPYRIGHT
	@echo '  CC $@'
	$(QUIET)$(CXX) $(CXXFLAGS) $(MDBX_BUILD_OPTIONS) '-DMDBX_CONFIG_H="config-gnumake.h"' -DLIBMDBX_EXPORTS=1 -c mdbx.c++ -o $@

mdbx++-static.o: config-gnumake.h mdbx.c++ $(HEADERS) mdbx-internals.h $(lastword $(MAKEFILE_LIST)) LICENSE NOTICE COPYRIGHT
	@echo '  CC $@'
	$(QUIET)$(CXX) $(CXXFLAGS) $(MDBX_BUILD_OPTIONS) '-DMDBX_CONFIG_H="config-gnumake.h"' -ULIBMDBX_EXPORTS -c mdbx.c++ -o $@

mdbx_%:	mdbx_%.c mdbx-static.o mdbx-wingetopt.h
	@echo '  CC+LD $@'
	$(QUIET)$(CC) $(CFLAGS) $(MDBX_BUILD_OPTIONS) '-DMDBX_CONFIG_H="config-gnumake.h"' $< mdbx-static.o $(LDFLAGS) $(EXE_LDFLAGS) $(LIBS) -o $@

mdbx_%.static: mdbx_%.c mdbx-static.o
	@echo '  CC+LD $@'
	$(QUIET)$(CC) $(CFLAGS) $(MDBX_BUILD_OPTIONS) '-DMDBX_CONFIG_H="config-gnumake.h"' $^ $(LDFLAGS) $(EXE_LDFLAGS) -static -Wl,--strip-all -o $@

mdbx_%.static-lto: mdbx_%.c config-gnumake.h mdbx.c mdbx.h
	@echo '  CC+LD $@'
	$(QUIET)$(CC) $(CFLAGS) -Os -flto $(MDBX_BUILD_OPTIONS) '-DLIBMDBX_API=' '-DMDBX_CONFIG_H="config-gnumake.h"' \
		$< mdbx.c $(LDFLAGS) $(EXE_LDFLAGS) $(LIBS) -static -Wl,--strip-all -o $@

check smoke: test

#> dist-cutoff-begin
else
################################################################################
# Non-amalgamated sources with test framework

.PHONY: build-stochastic build-test-with-valgrind check cross-gcc cross-qemu dist gcc-analyzer long-test books
.PHONY: reformat release-assets tags smoke smoke-fault cmake-stochastic-build cmake-probes-build
.PHONY: smoke-singleprocess test-singleprocess test-valgrind test-memcheck memcheck smoke-memcheck
.PHONY: smoke-t1 smoke-t2 smoke-t3 select-tests
.PHONY: smoke-assertion long-test-assertion test-ci test-ci-extra test-ci-config check-posix-locking

# The memcheck and qemu-cross recipes stay outside the CORE_DUMP_ENV set:
# under Valgrind a crashed guest dies inside the synthetic CPU, Valgrind
# itself reports the error and turns it into the --error-exitcode status,
# and a core of the Valgrind process would be the launcher's memory, not
# the guest's - no usable core to collect (test-valgrind, smoke-valgrind
# and memcheck route into those recipes; test-ci-extra adds the qemu cross
# cells, whose core of an emulated process is qemu's own). The exclusion is
# per-recipe, not per-flavor: the ctest leg inside the test-memcheck flavor
# still goes through the shared ctest target above and raises the limit -
# harmless, Valgrind never dumps its guest.

test-ci-extra: test-ci cross-gcc cross-qemu

# Local, fast validation of the CI registry consistency and axis coverage, and
# of the Python tests of tests/ci (the same checks run in the ci-dispatch
# `validate-config` job). The tests need pytest.
test-ci-config:
	$(QUIET)python3 tests/ci/validate-config.py check-structure
	$(QUIET)python3 tests/ci/validate-config.py check-coverage
	$(QUIET)python3 -m pytest tests/ci -q

# The local emulation of the CI: the gate validation above, then the classic
# targets.
test-ci: test-ci-config
	$(QUIET)$(CORE_DUMP_ENV) status=0; for T in check \
		smoke-singleprocess smoke-fault smoke-memcheck \
		test-leak test-asan test-ubsan test-singleprocess test-memcheck; \
	do $(MAKE) $$T || { status=$$?; break; }; done; exit $$status

define uname2osal
  case "$(UNAME)" in
    CYGWIN*|MINGW*|MSYS*|Windows*) echo windows;;
    *) echo unix;;
  esac
endef

define uname2titer
  case "$(UNAME)" in
    CYGWIN*|MINGW*|MSYS*|Windows*) echo 2;;
    Darwin*|Mach*) echo 2;;
    *) if [ -z "${CI}" ]; then echo 7; else echo 3; fi;;
  esac
endef

DIST_EXTRA := AGENTS.md LICENSE NOTICE COPYRIGHT README.md SECURITY.md CMakeLists.txt GNUmakefile Makefile ChangeLog.md VERSION.json config.h.in ntdll.def \
	$(addprefix man1/, $(MANPAGES)) cmake/compiler.cmake cmake/profile.cmake cmake/utils.cmake cmake/pch.cmake cmake/mdbx-config.cmake.in windows-safeseh-masm.asm windows-safeseh-yasm.asm \
	windows-safeseh.obj valgrind.supp conanfile.py FUNDING.json CONTRIBUTING.md \
	$(sort $(shell git ls-files examples docs/ru docs/en))

DIST_SRC   := mdbx.h mdbx.h++ mdbx.c mdbx.c++ $(addsuffix .c, $(MDBX_TOOLS)) mdbx-internals.h mdbx-wingetopt.h

TEST_DB    ?= $(shell if [ -n "$CI" ]; then pwd; else [ -d /dev/shm ] && echo /dev/shm || echo /tmp; fi)/mdbx-test.db
TEST_LOG   ?= $(shell if [ -n "$CI" ]; then pwd; else [ -d /dev/shm ] && echo /dev/shm || echo /tmp; fi)/mdbx-test.log
TEST_OSAL  := $(shell $(uname2osal))
TEST_ITER  := $(shell $(uname2titer))
TEST_SRC   := tests/framework/osal-$(TEST_OSAL).c++ $(filter-out $(wildcard tests/framework/osal-*.c++),$(wildcard tests/framework/*.c++))
TEST_INC   := $(wildcard tests/framework/*.h++)
TEST_OBJ   := $(patsubst %.c++,%.o,$(TEST_SRC)) $(call select_by,MDBX_BUILD_CXX,,tests/mdbx.c++.o)
ifndef SED
SED        := $(shell which gnu-sed 2>&- || echo sed)
endif
TAR        ?= $(shell which gnu-tar 2>&- || echo tar)
ZIP        ?= $(shell which zip || echo "echo 'Please install zip'")
CLANG_FORMAT ?= $(shell (which clang-format-19 || which clang-format) 2>/dev/null)

reformat:
	@echo '  RUNNING clang-format...'
	$(QUIET)if [ -n "$(CLANG_FORMAT)" ]; then \
		git ls-files --deduplicate | grep -E '\.(c|c++|h|h++)(\.in)?$$' | xargs -r $(CLANG_FORMAT) -i --style=file; \
	else \
		echo "clang-format version 19 not found for 'reformat'"; \
	fi

MAN_SRCDIR := src/man1/
ALLOY_DEPS := $(shell git ls-files --deduplicate src/ | grep -e /tools -e /man -v)
MDBX_GIT_DIR := $(shell if [ -d .git ]; then echo .git; elif [ -s .git -a -f .git ]; then git rev-parse --git-common-dir; else echo git_directory_is_absent; fi)
MDBX_GIT_LASTVTAG := $(shell git describe --tags --dirty=-DIRTY --abbrev=0 '--match=v[0-9]*' 2>&- || echo 'Please fetch tags and/or install non-obsolete git version')
MDBX_GIT_3DOT := $(shell set -o pipefail; echo "$(MDBX_GIT_LASTVTAG)" | $(SED) -n 's|^v*\([0-9]\{1,\}\.[0-9]\{1,\}\.[0-9]\{1,\}\)\(.*\)|\1|p' || echo 'Please fetch tags and/or use non-obsolete git version')
MDBX_GIT_TWEAK := $(shell set -o pipefail; git rev-list $(shell git describe --tags --abbrev=0 '--match=v[0-9]*')..HEAD --count 2>&- || echo 'Please fetch tags and/or use non-obsolete git version')
MDBX_GIT_TIMESTAMP := $(shell git show --no-patch --format=%cI HEAD 2>&- || echo 'Please install latest git version')
MDBX_GIT_DESCRIBE := $(shell git describe --tags --long --dirty '--match=v[0-9]*' 2>&- || echo 'Please fetch tags and/or install non-obsolete git version')
MDBX_GIT_PRERELEASE := $(shell echo "$(MDBX_GIT_LASTVTAG)" | $(SED) -n 's|^v*\([0-9]\{1,\}\.[0-9]\{1,\}\.[0-9]\{1,\}\)\(.*\)-\([-.0-1a-zA-Z]\+\)|\3|p')
MDBX_VERSION_PURE = $(MDBX_GIT_3DOT)$(if $(filter-out 0,$(MDBX_GIT_TWEAK)),.$(MDBX_GIT_TWEAK),)$(if $(MDBX_GIT_PRERELEASE),-$(MDBX_GIT_PRERELEASE),)
MDBX_VERSION_IDENT = $(shell set -o pipefail; echo -n '$(MDBX_GIT_DESCRIBE)' | tr -c -s '[a-zA-Z0-9.]' _)
MDBX_VERSION_NODOT = $(subst .,_,$(MDBX_VERSION_IDENT))
MDBX_BUILD_SOURCERY = $(shell set -o pipefail; $(MAKE) IOARENA=false CXXSTD= -s src/version.c >/dev/null && (openssl dgst -r -sha256 src/version.c || sha256sum src/version.c || shasum -a 256 src/version.c) 2>/dev/null | cut -d ' ' -f 1 || (echo 'Please install openssl or sha256sum or shasum' >&2 && echo sha256sum_is_no_available))_$(MDBX_VERSION_NODOT)
MDBX_DIST_DIR = libmdbx-$(MDBX_VERSION_NODOT)

# Extra options mdbx_test utility
MDBX_SMOKE_EXTRA ?=

# The whole check sequence runs as a recursive make, strictly sequentially:
# `clean` first (it must not race with the builds under `make -j`), then the
# steps in their order. The DESTDIR/CMAKE_OPT overrides are inherited by
# every step.
check: export MALLOC_CHECK_ := 7
check: export MALLOC_PERTURB_ := 42
# The -Werror=dev keeps the developer warnings fatal; the
# -Wno-error=non-target-directive tail tolerates the add_definitions/
# include_directories style of our own CMake code and of the googletest
# submodule - without it the configure step of the `check` legs fails
# before anything runs (the nightly ci-linux `check` job, 2026-11-23).
check:
	@echo '  CHECK: clean, smoke+assertions, dist, install, tests, ctest, doxygen...'
	$(QUIET)$(MAKE) --no-print-directory IOARENA=false clean
	$(QUIET)$(CORE_DUMP_ENV) $(MAKE) --no-print-directory IOARENA=false DESTDIR=$(shell pwd)/@check-install \
		CMAKE_OPT='$(MDBX_BUILD_OPTIONS) -Werror=dev -Wno-error=non-target-directive $(GNUMAKE_EXTRA_CMAKE)' \
		smoke-assertion ninja-assertions dist install test ctest test-doxygen
smoke-assertion: MDBX_CHECKING=2
smoke-assertion: smoke
long-test-assertion: MDBX_CHECKING=2
long-test-assertion: smoke

.PHONY: check-posix-locking-sysv check-posix-locking-1988 check-posix-locking-2001 check-posix-locking-2008
check-posix-locking-sysv: MDBX_BUILD_OPTIONS += -DMDBX_LOCKING=5
check-posix-locking-1988: MDBX_BUILD_OPTIONS += -DMDBX_LOCKING=1988
check-posix-locking-2001: MDBX_BUILD_OPTIONS += -DMDBX_LOCKING=2001
check-posix-locking-2008: MDBX_BUILD_OPTIONS += -DMDBX_LOCKING=2008
check-posix-locking-sysv: check
check-posix-locking-1988: check
check-posix-locking-2001: check
check-posix-locking-2008: check
# The status of the loop is the status of its last command: a bare `|| break`
# ends it with the zero of `break` and reports a failed leg green. The
# failing leg's status is carried out instead; the legs keep their order and
# stop at the first failure, as before (issue
# https://github.com/Mithril-mine/libmdbx-devel/issues/988). The same shape
# is in `test-ci`.
check-posix-locking:
	$(QUIET)status=0; for LCK in sysv 1988 2001 2008; do $(MAKE) check-posix-locking-$${LCK} || { status=$$?; break; }; done; exit $$status

smoke: export MALLOC_CHECK_ := 7
smoke: export MALLOC_PERTURB_ := 42
smoke: build-stochastic
	@echo '  SMOKE `mdbx_test basic`...'
	$(QUIET)$(CORE_DUMP_ENV) rm -f $(TEST_DB) $(TEST_DB)-copy $(TEST_LOG).gz && (set -o pipefail; export ASAN_OPTIONS=$(ASAN_OPTIONS) UBSAN_OPTIONS=$(UBSAN_OPTIONS); \
		(./mdbx_test --duration 100 --table=+data.integer --keygen.split=29 --datalen.min=min --datalen.max=max --progress --console=no --repeat=$(TEST_ITER) --pathname=$(TEST_DB) --dont-cleanup-after $(MDBX_SMOKE_EXTRA) basic && \
		./mdbx_test --duration 100 --mode=-writemap,-nosync-safe,-lifo --progress --console=no --repeat=$(TEST_ITER) --pathname=$(TEST_DB) --dont-cleanup-after $(MDBX_SMOKE_EXTRA) basic) \
		| tee >(gzip --stdout >$(TEST_LOG).gz) | tail -n 99) \
	&& ./mdbx_chk -vvn $(TEST_DB) && ./mdbx_chk -vvn $(TEST_DB)-copy

smoke-singleprocess: build-stochastic
	@echo '  SMOKE `mdbx_test --nested`...'
	$(QUIET)$(CORE_DUMP_ENV) rm -f $(TEST_DB) $(TEST_DB)-copy $(TEST_LOG).gz && (set -o pipefail; export ASAN_OPTIONS=$(ASAN_OPTIONS) UBSAN_OPTIONS=$(UBSAN_OPTIONS); \
		(./mdbx_test --duration 100 --table=+data.integer --keygen.split=29 --datalen.min=min --datalen.max=max --progress --console=no --repeat=42 --pathname=$(TEST_DB) --dont-cleanup-after $(MDBX_SMOKE_EXTRA) --hill && \
		./mdbx_test --duration 100 --progress --console=no --repeat=2 --pathname=$(TEST_DB) --dont-cleanup-before --dont-cleanup-after --copy && \
		./mdbx_test --duration 100 --mode=-writemap,-nosync-safe,-lifo --progress --console=no --repeat=42 --pathname=$(TEST_DB) --dont-cleanup-after $(MDBX_SMOKE_EXTRA) --nested) \
		| tee >(gzip --stdout >$(TEST_LOG).gz) | tail -n 99) \
	&& ./mdbx_chk -vvn $(TEST_DB) && ./mdbx_chk -vvn $(TEST_DB)-copy

smoke-fault: build-stochastic
	@echo '  SMOKE `mdbx_test --inject-writefault=42 basic`...'
	$(QUIET)$(CORE_DUMP_ENV) rm -f $(TEST_DB) $(TEST_DB)-copy $(TEST_LOG).gz && (set -o pipefail; export ASAN_OPTIONS=$(ASAN_OPTIONS) UBSAN_OPTIONS=$(UBSAN_OPTIONS); \
		./mdbx_test --duration 300 --progress --console=no --pathname=$(TEST_DB) --inject-writefault=42 --dump-config --dont-cleanup-after $(MDBX_SMOKE_EXTRA) basic \
		| tee >(gzip --stdout >$(TEST_LOG).gz) | tail -n 99) || echo "Expect fault" \
	; ./mdbx_chk -vvnw $(TEST_DB) && ([ ! -e $(TEST_DB)-copy ] || ./mdbx_chk -vvn $(TEST_DB)-copy || echo "May fault due invalid-database-signature")

# $(1) = build directory, $(2) = ctest label regular expression, $(3) = extra ctest options
define ctest-scenario-run
	@echo '  RUN: ctest --label-regex $(2) in $(1)'
	$(QUIET)$(CORE_DUMP_ENV) ASAN_OPTIONS=$(ASAN_OPTIONS) UBSAN_OPTIONS=$(UBSAN_OPTIONS) $(CTEST) --test-dir $(1) \
		--label-regex '$(2)' --output-on-failure --parallel $(CTEST_JOBS) --schedule-random $(3) $(CTEST_OPT)
endef

cmake-stochastic-build:
	@echo '  RUN: cmake -G Ninja -DMDBX_ENABLE_LONG_TESTS=ON && cmake --build @cmake-stochastic-build'
	$(QUIET)mkdir -p @cmake-stochastic-build && ASAN_OPTIONS=$(ASAN_OPTIONS) UBSAN_OPTIONS=$(UBSAN_OPTIONS) \
		$(CMAKE) $(CMAKE_OPT) -DMDBX_ENABLE_LONG_TESTS=ON -G Ninja -S . -B @cmake-stochastic-build && \
		$(CMAKE) --build @cmake-stochastic-build

cmake-probes-build:
	@echo '  RUN: cmake -G Ninja -DENABLE_SYSTEMTAP=ON && cmake --build @cmake-probes-build'
	$(QUIET)mkdir -p @cmake-probes-build && \
		$(CMAKE) $(CMAKE_OPT) -DENABLE_SYSTEMTAP:BOOL=ON -G Ninja -S . -B @cmake-probes-build && \
		$(CMAKE) --build @cmake-probes-build && \
		readelf -n @cmake-probes-build/libmdbx.so | grep -c 'Provider: mdbx' | \
		sed 's/^/  USDT probes in libmdbx.so: /'

smoke-t1: cmake-build
	$(call ctest-scenario-run,@cmake-ninja-build,^smoke-t1$$,)

smoke-t2: cmake-build
	$(call ctest-scenario-run,@cmake-ninja-build,^smoke-t2$$,)

smoke-t3: cmake-stochastic-build
	$(call ctest-scenario-run,@cmake-stochastic-build,^smoke-t3$$,)

select-tests:
	$(QUIET)tests/select-tests.sh $(SELECT_TESTS_ARGS)

test-stochastic: build-stochastic
	@echo '  RUNNING `tests/stochastic.sh --loops 2`...'
	$(QUIET)$(CORE_DUMP_ENV) $(STOCHASTIC) --whole-duration 600 --probe-duration 60 --pagesize min --dont-check-ram-size --loops 2 --db-upto-mb 256 --skip-make --taillog >$(TEST_LOG) || (cat $(TEST_LOG) && false)

long-test: test-long
test-long: build-stochastic
	@echo '  RUNNING `tests/stochastic.sh --loops 42`...'
	$(QUIET)$(CORE_DUMP_ENV) $(STOCHASTIC) --loops 42 --db-upto-mb 1024 --pagesize min --extra --skip-make --taillog

test-singleprocess: build-stochastic
	@echo '  RUNNING `tests/stochastic.sh --single --loops 2`...'
	$(QUIET)$(CORE_DUMP_ENV) $(STOCHASTIC) --whole-duration 600 --probe-duration 60 --pagesize min --dont-check-ram-size --single --loops 2 --db-upto-mb 256 --skip-make --taillog >$(TEST_LOG) || (cat $(TEST_LOG) && false)

memcheck: smoke-memcheck
smoke-memcheck: VALGRIND=valgrind --trace-children=yes --log-file=valgrind-%p.log --leak-check=full --track-origins=yes --read-var-info=yes --error-exitcode=42 --suppressions=valgrind.supp
smoke-memcheck: CFLAGS_EXTRA=-Ofast -DENABLE_MEMCHECK
smoke-memcheck: build-stochastic
	@echo "  SMOKE \`mdbx_test basic\` under Valgrind's memcheck..."
	$(QUIET)rm -f valgrind-*.log $(TEST_DB) $(TEST_DB)-copy $(TEST_LOG).gz && (set -o pipefail; export ASAN_OPTIONS=$(ASAN_OPTIONS) UBSAN_OPTIONS=$(UBSAN_OPTIONS); ( \
		$(VALGRIND) ./mdbx_test --duration 100 --pagesize=min --table=+data.fixed --keygen.split=29 --datalen=35 --progress --console=no --repeat=2 --pathname=$(TEST_DB) --dont-cleanup-after $(MDBX_SMOKE_EXTRA) basic && \
		$(VALGRIND) ./mdbx_test --duration 100 --pagesize=min --progress --console=no --pathname=$(TEST_DB) --dont-cleanup-before --dont-cleanup-after --copy && \
		$(VALGRIND) ./mdbx_test --duration 100 --pagesize=min --mode=-writemap,-nosync-safe,-lifo --progress --console=no --repeat=4 --pathname=$(TEST_DB) --dont-cleanup-after $(MDBX_SMOKE_EXTRA) basic && \
		$(VALGRIND) ./mdbx_chk -vvn $(TEST_DB) && \
		$(VALGRIND) ./mdbx_chk -vvn $(TEST_DB)-copy \
	) | tee >(gzip --stdout >$(TEST_LOG).gz) | tail -n 99)

gcc-analyzer:
	@echo '  RE-BUILD with `-fanalyzer` option...'
	@echo "NOTE: There a lot of false-positive warnings at 2020-05-01 by pre-release GCC-10 (20200328, Red Hat 10.0.1-0.11)"
	$(QUIET)$(MAKE) IOARENA=false CXXSTD=$(CXXSTD) CFLAGS_EXTRA="-Og -fanalyzer -Wno-error" build-test

build-stochastic: all mdbx_test

define test-rule
$(patsubst %.c++,%.o,$(1)): $(1) $(TEST_INC) $(HEADERS) $(lastword $(MAKEFILE_LIST))
	@echo '  CC $$@'
	$(QUIET)$$(CXX) $$(CXXFLAGS) $$(MDBX_BUILD_OPTIONS) -DMDBX_BUILD_CXX=1 -DMDBX_WITHOUT_MSVC_CRT=0 -c $(1) -o $$@

endef
$(foreach file,$(TEST_SRC),$(eval $(call test-rule,$(file))))

define tool-rule
mdbx_$(1):	src/tools/$(1).c src/tools/common.h libmdbx.a
	@echo '  CC+LD $$@'
	$(QUIET)$$(CC) $$(CFLAGS) $$(MDBX_BUILD_OPTIONS) -Isrc '-DMDBX_CONFIG_H="config-gnumake.h"' $$(filter-out src/tools/common.h,$$^) $$(LDFLAGS) $$(EXE_LDFLAGS) $$(LIBS) -o $$@

mdbx_$(1).static:	src/tools/$(1).c src/tools/common.h mdbx-static.o
	@echo '  CC+LD $$@'
	$(QUIET)$$(CC) $$(CFLAGS) $$(MDBX_BUILD_OPTIONS) -Isrc '-DMDBX_CONFIG_H="config-gnumake.h"' $$(filter-out src/tools/common.h,$$^) $$(LDFLAGS) $$(EXE_LDFLAGS) $$(LIBS) -static -Wl,--strip-all -o $$@

mdbx_$(1).static-lto: src/tools/$(1).c src/tools/common.h src/config-gnumake.h src/version.c src/alloy.c $(ALLOY_DEPS)
	@echo '  CC+LD $$@'
	$(QUIET)$$(CC) $$(CFLAGS) -Os -flto $$(MDBX_BUILD_OPTIONS) -Isrc '-DLIBMDBX_API=' '-DMDBX_CONFIG_H="config-gnumake.h"' \
		$$< src/alloy.c $$(LDFLAGS) $$(EXE_LDFLAGS) $$(LIBS) -static -Wl,--strip-all -o $$@

endef
$(foreach file,$(TOOLS),$(eval $(call tool-rule,$(file))))

tests/mdbx.c++.o: src/mdbx.c++ $(HEADERS) $(lastword $(MAKEFILE_LIST))
	@echo '  CC $@'
	$(QUIET)$(CXX) $(CXXFLAGS) $(MDBX_BUILD_OPTIONS) -DMDBX_BUILD_CXX=1 -DMDBX_WITHOUT_MSVC_CRT=0 -c src/mdbx.c++ -o $@

comma:= ,

mdbx_test: $(TEST_OBJ) $(call select_by,MDBX_BUILD_CXX,libmdbx.$(SO_SUFFIX),libmdbx.a)
	@echo '  LD $@'
	$(QUIET)$(CXX) $(CXXFLAGS) $(TEST_OBJ) -Wl,-rpath . -L . $(call select_by,MDBX_BUILD_CXX,-l mdbx,-Wl$(comma)--push-state$(comma)-Bstatic -l mdbx -Wl$(comma)--pop-state) $(EXE_LDFLAGS) $(LIBS) -lm -o $@

$(MDBX_GIT_DIR)/HEAD $(MDBX_GIT_DIR)/index $(MDBX_GIT_DIR)/refs/tags:
	@echo '*** ' >&2
	@echo '*** Please don''t use tarballs nor zips which are automatically provided by GitHub !' >&2
	@echo '*** These archives do not contain version information and thus are unfit to build libmdbx.' >&2
	@echo '*** ' >&2
	@echo '*** Instead just follow the https://libmdbx.dqdkfa.ru/docs/en/getting-started/install-build.html' >&2
	@echo '*** PLEASE, AVOID USING ANY OTHER TECHNIQUES.' >&2
	@echo '*** ' >&2
	@false

define version-rule
$(1): $(2) $(lastword $(MAKEFILE_LIST)) $(MDBX_GIT_DIR)/HEAD $(MDBX_GIT_DIR)/index $(MDBX_GIT_DIR)/refs/tags LICENSE NOTICE COPYRIGHT
	@echo '  MAKE $$@'
	$(QUIET)mkdir -p $$(dir $$@) && $$(SED) \
		-e "s|@MDBX_GIT_TIMESTAMP@|$$(MDBX_GIT_TIMESTAMP)|" \
		-e "s|@MDBX_GIT_TREE@|$$(shell git show --no-patch --format=%T HEAD || echo 'Please install latest git version')|" \
		-e "s|@MDBX_GIT_COMMIT@|$$(shell git show --no-patch --format=%H HEAD || echo 'Please install latest git version')|" \
		-e "s|@MDBX_GIT_DESCRIBE@|$$(MDBX_GIT_DESCRIBE)|" \
		-e "s|\$$$${MDBX_VERSION_MAJOR}|$$(shell echo '$$(MDBX_GIT_3DOT)' | cut -d . -f 1)|" \
		-e "s|\$$$${MDBX_VERSION_MINOR}|$$(shell echo '$$(MDBX_GIT_3DOT)' | cut -d . -f 2)|" \
		-e "s|\$$$${MDBX_VERSION_PATCH}|$$(shell echo '$$(MDBX_GIT_3DOT)' | cut -d . -f 3)|" \
		-e "s|\$$$${MDBX_VERSION_TWEAK}|$$(MDBX_GIT_TWEAK)|" \
		-e "s|@MDBX_VERSION_PRERELEASE@|$$(MDBX_GIT_PRERELEASE)|" \
		-e "s|@MDBX_VERSION_PURE@|$$(MDBX_VERSION_PURE)|" \
	$(2) >$$@

endef

$(eval $(call version-rule, src/version.c, src/version.c.in))

$(eval $(call version-rule, $(DIST_DIR)/@tmp-amalgam.h, src/amalgam.in))

src/config-gnumake.h: @buildflags.tag src/version.c $(lastword $(MAKEFILE_LIST)) LICENSE NOTICE COPYRIGHT
	@echo '  MAKE $@'
	$(QUIET)(echo '#define MDBX_BUILD_TIMESTAMP "$(MDBX_BUILD_TIMESTAMP)"' \
	&& echo "#define MDBX_BUILD_FLAGS \"$$(cat @buildflags.tag)\"" \
	&& echo '#define MDBX_BUILD_COMPILER "$(shell (LC_ALL=C $(CC) --version || echo 'Please use GCC or CLANG compatible compiler') | head -1)"' \
	&& echo '#define MDBX_BUILD_TARGET "$(shell set -o pipefail; (LC_ALL=C $(CC) -v 2>&1 | grep -i '^Target:' | cut -d ' ' -f 2- || (LC_ALL=C $(CC) --version | grep -qi e2k && echo E2K) || echo 'Please use GCC or CLANG compatible compiler') | head -1)"' \
	&& echo '#define MDBX_BUILD_SOURCERY $(MDBX_BUILD_SOURCERY)' \
	&& echo '#define MDBX_BUILD_CXX $(call select_by,MDBX_BUILD_CXX,1,0)' \
	&& echo '#define MDBX_BUILD_METADATA "$(MDBX_BUILD_METADATA)"' \
	) >$@

mdbx-dylib.o: src/config-gnumake.h src/version.c src/alloy.c $(ALLOY_DEPS) $(lastword $(MAKEFILE_LIST)) LICENSE NOTICE COPYRIGHT
	@echo '  CC $@'
	$(QUIET)$(CC) $(CFLAGS) $(MDBX_BUILD_OPTIONS) '-DMDBX_CONFIG_H="config-gnumake.h"' -DLIBMDBX_EXPORTS=1 -c src/alloy.c -o $@

mdbx-static.o: src/config-gnumake.h src/version.c src/alloy.c $(ALLOY_DEPS) $(lastword $(MAKEFILE_LIST)) LICENSE NOTICE COPYRIGHT
	@echo '  CC $@'
	$(QUIET)$(CC) $(CFLAGS) $(MDBX_BUILD_OPTIONS) '-DMDBX_CONFIG_H="config-gnumake.h"' -ULIBMDBX_EXPORTS -c src/alloy.c -o $@

build/tmp/docsite-inputs/Doxyfile: docs/Doxyfile.in src/version.c $(lastword $(MAKEFILE_LIST))
	@echo '  MAKE $@'
	$(QUIET)mkdir -p $(@D)
	$(QUIET)$(SED) \
		-e "s|@MDBX_GIT_TIMESTAMP@|$(MDBX_GIT_TIMESTAMP)|" \
		-e "s|@MDBX_GIT_TREE@|$(shell git show --no-patch --format=%T HEAD || echo 'Please install latest git version')|" \
		-e "s|@MDBX_GIT_COMMIT@|$(shell git show --no-patch --format=%H HEAD || echo 'Please install latest git version')|" \
		-e "s|@MDBX_GIT_DESCRIBE@|$(MDBX_GIT_DESCRIBE)|" \
		-e "s|\$${MDBX_VERSION_MAJOR}|$(shell echo '$(MDBX_GIT_3DOT)' | cut -d . -f 1)|" \
		-e "s|\$${MDBX_VERSION_MINOR}|$(shell echo '$(MDBX_GIT_3DOT)' | cut -d . -f 2)|" \
		-e "s|\$${MDBX_VERSION_PATCH}|$(shell echo '$(MDBX_GIT_3DOT)' | cut -d . -f 3)|" \
		-e "s|\$${MDBX_VERSION_TWEAK}|$(MDBX_GIT_TWEAK)|" \
		-e "s|@MDBX_VERSION_PRERELEASE@|$(MDBX_GIT_PRERELEASE)|" \
		-e "s|@MDBX_VERSION_PURE@|$(MDBX_VERSION_PURE)|" \
	docs/Doxyfile.in >$@

define md-extract-section
build/tmp/docsite-inputs/__$(1).md: $(2) $(lastword $(MAKEFILE_LIST))
	@echo '  EXTRACT $1'
	$(QUIET)mkdir -p $$(@D)
	$(QUIET)$(SED) -n '/<!-- section-begin $(1) -->/,/<!-- section-end -->/p' $(2) >$$@ && test -s $$@

endef

docs/contrib.fame: src/version.c $(lastword $(MAKEFILE_LIST))
	@echo '  MAKE $@'
	$(QUIET)echo "" > $@ && git fame --show-email --format=md --silent-progress -w -M -C | grep '^|' >> $@

build/tmp/docsite-inputs/mdbx.h: $(DIST_DIR)/mdbx.h $(lastword $(MAKEFILE_LIST))
	@echo '  MAKE $@'
	$(QUIET)mkdir -p $(@D)
	$(QUIET)cat $< | tr '\n' '\r' | $(SED) -e 's/LIBMDBX_INLINE_API\s*(\s*\([^,]\+\),\s*\([^,]\+\),\s*(\s*\([^)]\+\)\s*)\s*)\s*{/inline \1 \2(\3) {/g' | tr '\r' '\n' >$@

build/tmp/docsite-inputs/mdbx.h++: $(DIST_DIR)/mdbx.h++ $(lastword $(MAKEFILE_LIST))
	@echo '  MAKE $@'
	$(QUIET)mkdir -p $(@D) && cp $< $@

build/tmp/docsite-inputs/options.h: src/options.h $(lastword $(MAKEFILE_LIST))
	@echo '  MAKE $@'
	$(QUIET)mkdir -p $(@D) && cp $< $@

# the change log is published in the EN reference tree only (English-only)
docs/en/reference/changelog.md: ChangeLog.md $(lastword $(MAKEFILE_LIST))
	@echo '  MAKE $@'
	$(QUIET)mkdir -p $(dir $@) && cp $< $@

MDBX_BOOK_VERSION ?= $(MDBX_GIT_DESCRIBE)
MDBX_BOOK_DATE ?= $(shell date +%F)

# Builds both localizations of the textbook (docs/textbook/{ru,en} configs) as
# static HTML sites plus PDFs via MkDocs. Output: build/textbook/{ru,en}/ with
# per-locale libmdbx-textbook-{ru,en}.pdf next to the HTML — the layout
# mirrors https://libmdbx.dqdkfa.ru/docs/textbook/{ru,en}/.
# The textbook/docsite trees embed a per-locale copy of the canonical
# examples/ - the only tracked copy lives at the repo root (it is what CI
# builds and tests); the per-locale copies are generated, not tracked (see
# .gitignore), both for the standalone books and for the unified docsite.
# localize_examples.py makes each copy locale-pure: it drops comment lines
# marked with the other language ('// EN:' in the 'ru' copy and '// RU:' in
# the 'en' copy), strips the language marker from the kept comments, and
# substitutes the per-locale prose translations (README.<locale>.md,
# sample-bdb.ru.txt) tracked next to the canonical files.
define sync-examples
	$(QUIET)rm -rf docs/ru/textbook/examples docs/en/textbook/examples
	$(QUIET)python3 docs/docsite/localize_examples.py ru examples docs/ru/textbook/examples
	$(QUIET)python3 docs/docsite/localize_examples.py en examples docs/en/textbook/examples
endef

# Everything the docsite build consumes: the tracked sources of both locale
# trees plus examples/, the docsite build tooling, and the doxygen
# intermediates (which carry their own dependency chains). A content change
# or a file add/remove invalidates the stamp and triggers a full rebuild;
# otherwise `make docsite` is a no-op. In a dist tree (no .git) the source
# list is empty - drop build/tmp/.stamp to force a rebuild.
DOCSITE_SRCS := $(sort $(shell git ls-files --cached --others --exclude-standard docs/ru docs/en docs/textbook examples) \
	docs/docsite/en/mkdocs.yml docs/docsite/ru/mkdocs.yml docs/docsite/base.yml \
	docs/docsite/hooks/docsite_hooks.py docs/docsite/localize_examples.py \
	docs/docsite/normalize_site.py docs/docsite/check_links.py \
	$(wildcard docs/docsite/mkdoxy-templates/*.jinja2) \
	docs/docsite/verify_contract.py docs/docsite/doc_audit.py docs/docsite/contract-amendment.md)

build/tmp/.stamp: $(DOCSITE_SRCS) build/tmp/docsite-inputs/Doxyfile build/tmp/docsite-inputs/mdbx.h build/tmp/docsite-inputs/mdbx.h++ build/tmp/docsite-inputs/options.h docs/en/reference/changelog.md $(lastword $(MAKEFILE_LIST))
	@mkdir -p build/tmp
	@command -v mkdocs >/dev/null 2>&1 || { \
		echo '  ERROR: mkdocs is not available. Install the toolchain:'; \
		echo '    pip install mkdocs mkdocs-material mkdoxy'; exit 1; }
	@command -v doxygen >/dev/null 2>&1 || { \
		echo '  ERROR: doxygen is not available (required by the mkdoxy plugin).'; exit 1; }
	@echo '  SYNC examples -> docs/{ru,en}/textbook/'
	$(QUIET)$(sync-examples)
	@echo '  BOOKS {ru,en}: MkDocs HTML + PDF (staged into build/tmp/textbook)...'
	$(QUIET)rm -rf build/textbook
	$(QUIET)MDBX_BOOK_VERSION="$(MDBX_BOOK_VERSION)" MDBX_BOOK_DATE="$(MDBX_BOOK_DATE)" \
		mkdocs build --site-dir $(abspath build/tmp/textbook/ru) -f docs/textbook/ru/mkdocs.yml $(HUSH)
	$(QUIET)MDBX_BOOK_VERSION="$(MDBX_BOOK_VERSION)" MDBX_BOOK_DATE="$(MDBX_BOOK_DATE)" \
		mkdocs build --site-dir $(abspath build/tmp/textbook/en) -f docs/textbook/en/mkdocs.yml $(HUSH)
	@echo '  DOCSITE pdf: stage textbook PDFs into docs/{en,ru}/textbook/'
	$(QUIET)cp build/tmp/textbook/ru/libmdbx-textbook-ru.pdf docs/ru/textbook/
	$(QUIET)cp build/tmp/textbook/en/libmdbx-textbook-en.pdf docs/en/textbook/
	$(QUIET)rm -rf build/tmp/textbook
	@echo '  DOCSITE en: MkDocs (guides + textbook + engineering + API)...'
	$(QUIET)mkdocs build --strict -f docs/docsite/en/mkdocs.yml $(HUSH)
	@echo '  DOCSITE ru: MkDocs (гайды + учебник + engineering + API)...'
	$(QUIET)mkdocs build --strict -f docs/docsite/ru/mkdocs.yml $(HUSH)
	$(QUIET)cp LICENSE build/docsite/en/ && cp LICENSE build/docsite/ru/
	@echo '  DOCSITE normalize: shared assets, flat pages, S3-safe links...'
	$(QUIET)python3 docs/docsite/normalize_site.py
	@echo '  DOCSITE verify: docs-integration-contract checklist (section 6)...'
	$(QUIET)python3 docs/docsite/verify_contract.py
	@echo '  DOCSITE audit: published-docs integrity (dist-cutoff + refs)...'
	$(QUIET)python3 docs/docsite/doc_audit.py
	@echo '  DOCSITE links: mechanical libmdbx.dqdkfa.ru link audit (offline)...'
	$(QUIET)python3 docs/docsite/check_links.py
	$(QUIET)touch $@
	@echo '  DOCSITE done: build/docsite/{en,ru}/ (incl. textbook PDFs)'

.PHONY: docsite
docsite: build/tmp/.stamp

# Strict doxygen-comment audit: verifies the completeness and correctness of
# the doxygen comments in the public headers (the same prepared inputs the
# docsite consumes). Unlike `make docsite` — where the mkdoxy plugin runs
# doxygen with QUIET and discards its output — this target runs doxygen
# directly in the strict mode (EXTRACT_ALL=NO, WARN_NO_PARAMDOC=YES,
# WARN_AS_ERROR=FAIL_ON_WARNINGS, see docs/Doxyfile-check.in) and fails on
# any warning, so a missing \param/\return or a broken \ref is caught early.
build/tmp/docsite-inputs/Doxyfile-audit: build/tmp/docsite-inputs/Doxyfile docs/Doxyfile-check.in $(lastword $(MAKEFILE_LIST))
	@echo '  MAKE $@'
	$(QUIET)cat build/tmp/docsite-inputs/Doxyfile docs/Doxyfile-check.in >$@

.PHONY: test-doxygen
test-doxygen: build/tmp/docsite-inputs/Doxyfile-audit build/tmp/docsite-inputs/mdbx.h build/tmp/docsite-inputs/mdbx.h++ build/tmp/docsite-inputs/options.h
	@command -v doxygen >/dev/null 2>&1 || { \
		echo '  ERROR: doxygen is not available.'; exit 1; }
	@# doxygen < 1.18 mis-attaches \param/\returns that follow a \file block and
	@# would report thousands of false "not documented" findings, so require it
	@# (the docsite/mkdoxy also expects doxygen>=1.18, see docs/docsite/en/mkdocs.yml).
	@v=$$(doxygen --version 2>/dev/null | sed -n 's/^\([0-9]*\.[0-9]*\).*/\1/p'); \
		[ -n "$$v" ] && [ $$(printf '%s\n1.18\n' "$$v" | sort -V | head -1) = "1.18" ] || { \
		echo "  ERROR: doxygen >= 1.18 is required for 'test-doxygen' (found '$${v:-unknown}')."; \
		echo '         Older releases mis-attach \\param/\\returns after a \\file block'; \
		echo '         and report false "not documented" findings.'; exit 1; }
	@echo '  TEST-DOXYGEN: strict audit of the public-header doxygen comments...'
	$(QUIET)rm -rf build/tmp/docsite-check && mkdir -p build/tmp/docsite-check
	$(QUIET)if doxygen build/tmp/docsite-inputs/Doxyfile-audit >build/tmp/docsite-check/audit.log 2>&1; then \
		echo '  TEST-DOXYGEN: OK, the doxygen comments are complete and correct'; \
	else \
		cat build/tmp/docsite-check/audit.log; \
		echo '  TEST-DOXYGEN: FAILED, see the doxygen warnings/errors above'; \
		exit 1; \
	fi

.PHONY: check-links-live
check-links-live: docsite
	@echo '  LINKS live: verify the non-/docs/ libmdbx.dqdkfa.ru URLs over the network...'
	$(QUIET)python3 docs/docsite/check_links.py --online

books:
	@command -v mkdocs >/dev/null 2>&1 || { \
		echo '  ERROR: mkdocs is not available. Install the toolchain:'; \
		echo '    pip install mkdocs mkdocs-material mkdocs-with-pdf'; exit 1; }
	@python3 -c "import weasyprint" 2>/dev/null || { \
		echo '  ERROR: weasyprint (PDF engine) is not usable. Install it and its'; \
		echo '    system deps, e.g. on Debian/Ubuntu: libpangoft2-1.0-0'; exit 1; }
	@echo '  SYNC examples -> docs/{ru,en}/textbook/'
	$(QUIET)$(sync-examples)
	@echo '  BOOKS ru: MkDocs HTML + PDF...'
	$(QUIET)MDBX_BOOK_VERSION="$(MDBX_BOOK_VERSION)" MDBX_BOOK_DATE="$(MDBX_BOOK_DATE)" \
		mkdocs build -f docs/textbook/ru/mkdocs.yml $(HUSH)
	@echo '  BOOKS en: MkDocs HTML + PDF...'
	$(QUIET)MDBX_BOOK_VERSION="$(MDBX_BOOK_VERSION)" MDBX_BOOK_DATE="$(MDBX_BOOK_DATE)" \
		mkdocs build -f docs/textbook/en/mkdocs.yml $(HUSH)
	@echo '  BOOKS normalize: shared assets/examples, flat pages, S3-safe links...'
	$(QUIET)python3 docs/textbook/normalize_site.py
	@echo '  BOOKS done: build/textbook/{ru,en}/ (HTML + libmdbx-textbook-{ru,en}.pdf)'

mdbx++-dylib.o: src/config-gnumake.h src/mdbx.c++ $(HEADERS) $(lastword $(MAKEFILE_LIST))
	@echo '  CC $@'
	$(QUIET)$(CXX) $(CXXFLAGS) $(MDBX_BUILD_OPTIONS) '-DMDBX_CONFIG_H="config-gnumake.h"' -DLIBMDBX_EXPORTS=1 -c src/mdbx.c++ -o $@

mdbx++-static.o: src/config-gnumake.h src/mdbx.c++ $(HEADERS) $(lastword $(MAKEFILE_LIST))
	@echo '  CC $@'
	$(QUIET)$(CXX) $(CXXFLAGS) $(MDBX_BUILD_OPTIONS) '-DMDBX_CONFIG_H="config-gnumake.h"' -ULIBMDBX_EXPORTS -c src/mdbx.c++ -o $@

dist: tags $(WAIT) @dist-checked.tag libmdbx-sources-$(MDBX_VERSION_IDENT).tar.gz $(lastword $(MAKEFILE_LIST))
	@echo '  AMALGAMATION is done'

tags:
	@echo '  FETCH git tags...'
	$(QUIET)git fetch --tags --force

release-assets: libmdbx-amalgamated-$(MDBX_GIT_3DOT).zpaq \
	libmdbx-amalgamated-$(MDBX_GIT_3DOT).tar.xz \
	libmdbx-amalgamated-$(MDBX_GIT_3DOT).tar.bz2 \
	libmdbx-amalgamated-$(MDBX_GIT_3DOT).tar.gz \
	libmdbx-amalgamated-$(subst .,_,$(MDBX_GIT_3DOT)).zip
	$(QUIET)([ \
		"$$(set -o pipefail; git describe | $(SED) -n '/^v[0-9]\{1,\}\.[0-9]\{1,\}\.[0-9]\{1,\}$$/p' || echo fail-left)" \
	== \
		"$$(git describe --tags --dirty=-dirty || echo fail-right)" ] \
		|| (echo 'ERROR: Is not a valid release because not in the clean state with a suitable annotated tag!!!' >&2 && false)) \
	&& echo '  RELEASE ASSETS are done'

@dist-checked.tag: $(addprefix $(DIST_DIR)/, $(DIST_SRC) $(DIST_EXTRA))
	@echo -n '  VERIFY amalgamated sources...'
	$(QUIET)rm -rf $@ $(DIST_DIR)/@tmp-*.h \
	&& if grep -R "define xMDBX_ALLOY" dist | grep -q MDBX_BUILD_SOURCERY; then echo "sed output is WRONG!" >&2; exit 2; fi \
	&& if grep -RniE "mdbx_tst_|_tst_" $(DIST_DIR); then echo "dev-only tst identifiers leaked into the amalgamated sources (see the listing above)!" >&2; exit 2; fi \
	&& rm -rf @dist-check && cp -r -p $(DIST_DIR) @dist-check && ($(MAKE) -j IOARENA=false CXXSTD=$(CXXSTD) -C @dist-check all check ninja-assertions >@dist-check.log 2>@dist-check.err || (cat @dist-check.err && exit 1)) \
	&& touch $@ || (echo " FAILED! See @dist-check.log and @dist-check.err" >&2; exit 2) && echo " Ok"

%.tar.gz: @dist-checked.tag
	@echo '  CREATE $@'
	$(QUIET)$(TAR) -c $(shell LC_ALL=C $(TAR) --help | grep -q -- '--owner' && echo '--owner=0 --group=0') -f - -C dist $(DIST_SRC) $(DIST_EXTRA) | gzip -c -9 >$@

%.tar.xz: @dist-checked.tag
	@echo '  CREATE $@'
	$(QUIET)$(TAR) -c $(shell LC_ALL=C $(TAR) --help | grep -q -- '--owner' && echo '--owner=0 --group=0') -f - -C dist $(DIST_SRC) $(DIST_EXTRA) | xz -9 -z >$@

%.tar.bz2: @dist-checked.tag
	@echo '  CREATE $@'
	$(QUIET)$(TAR) -c $(shell LC_ALL=C $(TAR) --help | grep -q -- '--owner' && echo '--owner=0 --group=0') -f - -C dist $(DIST_SRC) $(DIST_EXTRA) | bzip2 -9 -z >$@

%.zip: @dist-checked.tag
	@echo '  CREATE $@'
	$(QUIET)rm -rf $@ && (cd dist && $(ZIP) -9 ../$@ $(DIST_SRC) $(DIST_EXTRA)) &>@zip.log

%.zpaq: @dist-checked.tag
	@echo '  CREATE $@'
	$(QUIET)rm -rf $@ && (cd dist && zpaq a ../$@ $(DIST_SRC) $(DIST_EXTRA) -m59) &>@zpaq.log

$(DIST_DIR)/mdbx-internals.h: src/version.c $(DIST_DIR)/@tmp-amalgam.h $(ALLOY_DEPS) $(lastword $(MAKEFILE_LIST))
	@echo '  ALLOYING...'
	$(QUIET)mkdir -p dist \
	&& (grep -v '#include ' src/alloy.c | $(SED) -e '/dist-cutoff-begin/,/dist-cutoff-end/d' \
	&& echo '#define MDBX_BUILD_SOURCERY $(MDBX_BUILD_SOURCERY)' \
	&& $(SED) \
		-e '/#include "preface.h"/r src/preface.h' \
		-e '/#include "osal\/osal.h"/r src/osal/osal.h' \
		-e '/#include "options.h"/r src/options.h' \
		-e '/#include "atomics-types.h"/r src/atomics-types.h' \
		-e '/#include "layout-dxb.h"/r src/layout-dxb.h' \
		-e '/#include "layout-lck.h"/r src/layout-lck.h' \
		-e '/#include "logging_and_debug.h"/r src/logging_and_debug.h' \
		-e '/#include "utils.h"/r src/utils.h' \
		-e '/#include "pnl.h"/r src/pnl.h' \
		src/essentials.h \
	| $(SED) \
		-e '/#include "osal\/platform-gate.h"/r src/osal/platform-gate.h' \
		-e '/#include ".*windows\/public.h"/r src/osal/windows/public.h' \
		-e '/#include ".*posix\/public.h"/r src/osal/posix/public.h' \
	| $(SED) \
		-e 's|#include "../mdbx.h"|@INCLUDE "mdbx.h"|' \
		-e '/dist-cutoff-begin/,/dist-cutoff-end/d' \
		-e '/#include "debug-begin.h"/r src/debug-begin.h' \
		-e '/#include "debug-end.h"/r src/debug-end.h' \
		-e '/#pragma once/d' \
		-e '/#include "/d' \
		-e 's|@INCLUDE|#include|' \
		-e '/ clang-format o/d;/ \*INDENT-O/d' \
	) \
	| grep -v '^///' | cat -s $(DIST_DIR)/@tmp-amalgam.h - >$@

$(DIST_DIR)/@tmp-headers.h: $(DIST_DIR)/mdbx-internals.h $(DIST_DIR)/@tmp-amalgam.h $(ALLOY_DEPS) $(lastword $(MAKEFILE_LIST))
	$(QUIET)($(SED) \
		-e 's|#include "essentials.h"|@INCLUDE "mdbx-internals.h"|' \
		-e '/#include "atomics-ops.h"/r src/atomics-ops.h' \
		-e '/#include "proto.h"/r src/proto.h' \
		-e '/#include "rkl.h"/r src/rkl.h' \
		-e '/#include "txl.h"/r src/txl.h' \
		-e '/#include "unaligned.h"/r src/unaligned.h' \
		-e '/#include "comparators.h"/r src/comparators.h' \
		-e '/#include "cogs.h"/r src/cogs.h' \
		-e '/#include "cursor.h"/r src/cursor.h' \
		-e '/#include "dbi.h"/r src/dbi.h' \
		-e '/#include "dml.h"/r src/dml.h' \
		-e '/#include "dpl.h"/r src/dpl.h' \
		-e '/#include "gc.h"/r src/gc.h' \
		-e '/#include "lck.h"/r src/lck.h' \
		-e '/#include "meta.h"/r src/meta.h' \
		-e '/#include "node.h"/r src/node.h' \
		-e '/#include "page-iov.h"/r src/page-iov.h' \
		-e '/#include "page-ops.h"/r src/page-ops.h' \
		-e '/#include "spill.h"/r src/spill.h' \
		-e '/#include "sort.h"/r src/sort.h' \
		-e '/#include "rthc.h"/r src/rthc.h' \
		-e '/#include "walk.h"/r src/walk.h' \
		-e '/#include "chk-internal.h"/r src/chk-internal.h' \
		src/internals.h \
	| $(SED) \
		-e '/dist-cutoff-begin/,/dist-cutoff-end/d' \
		-e '/#pragma once/d' \
		-e '/#include "/d' \
		-e '/ clang-format o/d;/ \*INDENT-O/d' \
	| grep -v '^///') >$@

$(DIST_DIR)/mdbx.c: $(DIST_DIR)/@tmp-headers.h $(DIST_DIR)/@tmp-amalgam.h src/version.c $(lastword $(MAKEFILE_LIST))
	@echo '  MAKE $@'
	$(QUIET)( \
		cat $(DIST_DIR)/@tmp-headers.h && \
		cat $(shell git ls-files --deduplicate src/osal/*.h | sort -u | grep -v osal.h) && \
		echo '#if IS_WINDOWS' && \
		cat src/osal/windows/private.h $(shell git ls-files --deduplicate src/osal/windows/ | sort -u | grep '?*.c$$' | grep -v public.h) && \
		echo '#else /* IS_WINDOWS */' && \
		cat src/osal/posix/private.h $(shell git ls-files --deduplicate src/osal/posix/ | sort -u | grep '?*.c$$' | grep -v public.h) && \
		echo '#endif /* IS_WINDOWS */' && \
		cat $(shell git ls-files --deduplicate src/osal/*.c | sort -u) && \
		cat $(shell git ls-files --deduplicate src/*.c | sort -u | grep -v alloy) src/version.c \
	) | $(SED) \
		-e '/#include "gc-scan4seq.h"/r src/gc-scan4seq.h' \
		-e '/#include "gc-store-retired.h"/r src/gc-store-retired.h' \
		-e '/#include "debug-begin.h"/r src/debug-begin.h' \
		-e '/#include "debug-end.h"/r src/debug-end.h' \
	| $(SED) \
		-e '/#include "/d;/#pragma once/d' \
		-e '/dist-cutoff-begin/,/dist-cutoff-end/d' \
		-e 's|@INCLUDE|#include|' \
		-e '/ clang-format o/d;/ \*INDENT-O/d' \
	| grep -v '^///' | cat -s $(DIST_DIR)/@tmp-amalgam.h - >$@

$(DIST_DIR)/mdbx.h++: $(filter %h++, $(HEADERS)) $(lastword $(MAKEFILE_LIST))
	@echo '  MAKE $@'
	$(QUIET)mkdir -p $(DIST_DIR)/ && cat mdbx.h++ | $(SED) \
		-e '/#include "mdbx++\/begin.h++"/r mdbx++/begin.h++' \
		-e '/#include "mdbx++\/decl-exceptions.h++"/r mdbx++/decl-exceptions.h++' \
		-e '/#include "mdbx++\/decl-slice.h++"/r mdbx++/decl-slice.h++' \
		-e '/#include "mdbx++\/decl-transcoders.h++"/r mdbx++/decl-transcoders.h++' \
		-e '/#include "mdbx++\/decl-buffer.h++"/r mdbx++/decl-buffer.h++' \
		-e '/#include "mdbx++\/decl-core.h++"/r mdbx++/decl-core.h++' \
		-e '/#include "mdbx++\/decl-env.h++"/r mdbx++/decl-env.h++' \
		-e '/#include "mdbx++\/decl-txn.h++"/r mdbx++/decl-txn.h++' \
		-e '/#include "mdbx++\/decl-cursor.h++"/r mdbx++/decl-cursor.h++' \
		-e '/#include "mdbx++\/impl-slice.h++"/r mdbx++/impl-slice.h++' \
		-e '/#include "mdbx++\/impl-buffer.h++"/r mdbx++/impl-buffer.h++' \
		-e '/#include "mdbx++\/impl-core.h++"/r mdbx++/impl-core.h++' \
		-e '/#include "mdbx++\/impl-exceptions.h++"/r mdbx++/impl-exceptions.h++' \
		-e '/#include "mdbx++\/impl-env.h++"/r mdbx++/impl-env.h++' \
		-e '/#include "mdbx++\/impl-txn.h++"/r mdbx++/impl-txn.h++' \
		-e '/#include "mdbx++\/impl-cursor.h++"/r mdbx++/impl-cursor.h++' \
		-e '/#include "mdbx++\/end.h++"/r mdbx++/end.h++' \
		-e '/#include "xyz"/r xyz' \
	| $(SED) \
		-e '/dist-cutoff-begin/,/dist-cutoff-end/d' \
		-e 's|#include "../mdbx.h"|@INCLUDE "mdbx.h"|' \
	| $(SED) \
		-e "s|@MDBX_GIT_TIMESTAMP@|$(MDBX_GIT_TIMESTAMP)|" \
		-e "s|@MDBX_GIT_DESCRIBE@|$(MDBX_GIT_DESCRIBE)|" \
		-e '/#include "/d' \
		-e '/ clang-format o/d;/ \*INDENT-O/d' \
		-e 's|@INCLUDE|#include|' \
	| cat -s >$@

$(DIST_DIR)/mdbx.c++: $(DIST_DIR)/@tmp-headers.h $(DIST_DIR)/@tmp-amalgam.h src/mdbx.c++ $(lastword $(MAKEFILE_LIST))
	@echo '  MAKE $@'
	$(QUIET)$(SED) -e '/#ifndef __cplusplus/,/#endif \/\* !__cplusplus \*\//d' $(DIST_DIR)/@tmp-headers.h | \
	cat - src/mdbx.c++ | \
	$(SED) \
		-e 's|#include "../mdbx.h++"|@INCLUDE "mdbx.h++"|' \
		-e '/#include "/d' \
		-e 's|@INCLUDE|#include|' \
		-e '/ clang-format o/d;/ \*INDENT-O/d' \
	| grep -v '^///' | cat -s $(DIST_DIR)/@tmp-amalgam.h - >$@

$(DIST_DIR)/mdbx-wingetopt.h: src/tools/wingetopt.h src/tools/wingetopt.c
	@echo '  MAKE $@'
	$(QUIET)mkdir -p dist && cat $^ | \
	$(SED) \
		-e '/#include "/d' \
		-e '/#pragma once/d' \
		-e '/ clang-format o/d;/ \*INDENT-O/d' \
	| grep -v '^///' | cat -s >$@

define dist-tool-rule
$(DIST_DIR)/mdbx_$(1).c: src/tools/$(1).c src/tools/common.h \
		$(DIST_DIR)/mdbx-internals.h $(lastword $(MAKEFILE_LIST)) $(DIST_DIR)/@tmp-amalgam.h
	@echo '  MAKE $$@'
	$(QUIET)mkdir -p dist && \
	$(SED) \
		-e 's|#include "essentials.h"|@INCLUDE "mdbx-internals.h"|' \
		-e 's|#include "wingetopt.h"|@INCLUDE "mdbx-wingetopt.h"|' \
		-e '/#include "tools\/common.h"/r src/tools/common.h' \
		-e '/#include "/d;/#pragma once/d;/#define xMDBX_ALLOY/d' \
		-e 's|@INCLUDE|#include|' \
		src/tools/$(1).c \
	| $(SED) \
		-e "s|@MDBX_GIT_TIMESTAMP@|$$(MDBX_GIT_TIMESTAMP)|" \
		-e "s|@MDBX_GIT_DESCRIBE@|$$(MDBX_GIT_DESCRIBE)|" \
		-e '/ clang-format o/d;/ \*INDENT-O/d' \
	| grep -v '^///' | cat -s $(DIST_DIR)/@tmp-amalgam.h - >$$@

endef
$(foreach file,$(TOOLS),$(eval $(call dist-tool-rule,$(file))))

define dist-extra-rule
$(1): $(2) src/version.c $(lastword $(MAKEFILE_LIST))
	@echo '  REFINE $$@'
	$(QUIET)mkdir -p $$(dir $$@) && $(SED) \
		-e '/^\s*#> dist-cutoff-begin/,/^\s*#< dist-cutoff-end/d' \
		-e '/^\s*\/\/\s*> dist-cutoff-begin/,/^\s*\/\/\s*< dist-cutoff-end/d' \
		-e '/^\s*\/\*\s*> dist-cutoff-begin/,/^\s*\/\*\s*< dist-cutoff-end/d' \
		-e '/^\s*<!-- dist-cutoff-begin -->/,/^\s*<!-- dist-cutoff-end -->/d' \
		-e '/^\s*<!-- section-begin/d' \
		-e '/^\s*<!-- section-end/d' \
		-e "s|@MDBX_GIT_TIMESTAMP@|$$(MDBX_GIT_TIMESTAMP)|" \
		-e "s|@MDBX_GIT_DESCRIBE@|$$(MDBX_GIT_DESCRIBE)|" \
	$$< | cat -s >$$@

endef
$(foreach file,mdbx.h $(filter-out man1/% VERSION.json AGENTS.md CONTRIBUTING.md .clang-format-ignore %.in ntdll.def windows-safeseh%, $(DIST_EXTRA)), $(eval $(call dist-extra-rule, $(DIST_DIR)/$(file), $(file))))

$(DIST_DIR)/VERSION.json: src/version.c
	@echo '  MAKE $@'
	$(QUIET)mkdir -p $(DIST_DIR)/ && echo "{ \"git_describe\": \"$(MDBX_GIT_DESCRIBE)\", \"git_timestamp\": \"$(MDBX_GIT_TIMESTAMP)\", \"git_tree\": \"$(shell git show --no-patch --format=%T HEAD 2>&1)\", \"git_commit\": \"$(shell git show --no-patch --format=%H HEAD 2>&1)\", \"semver\": \"$(MDBX_VERSION_PURE)\" }" >$@

$(DIST_DIR)/.clang-format-ignore: $(lastword $(MAKEFILE_LIST))
	@echo '  MAKE $@'
	$(QUIET)echo "$(filter-out %.h %h++,$(DIST_SRC))" | tr ' ' \\n > $@

define dist-copy-rule
$(DIST_DIR)/$(1): $(2) $(lastword $(MAKEFILE_LIST))
	@echo '  COPY $$@'
	$(QUIET)mkdir -p $(DIST_DIR)/ && cp $$< $$@

endef
$(foreach file,$(addprefix src/,ntdll.def windows-safeseh-masm.asm windows-safeseh-yasm.asm windows-safeseh.obj), $(eval $(call dist-copy-rule,$(notdir $(file)),$(file))))

$(eval $(call dist-extra-rule, $(DIST_DIR)/CONTRIBUTING.md, CONTRIBUTING-for-amalgama.md))
$(eval $(call dist-extra-rule, $(DIST_DIR)/AGENTS.md, AGENTS-for-amalgama.md))
$(eval $(call dist-extra-rule, $(DIST_DIR)/config.h.in, src/config.h.in))
$(eval $(call dist-extra-rule, $(DIST_DIR)/cmake/mdbx-config.cmake.in, cmake/mdbx-config.cmake.in))
$(eval $(call dist-extra-rule, $(DIST_DIR)/man1/mdbx_%.1, src/man1/mdbx_%.1))

endif

################################################################################
# Cross-compilation simple test

CROSS_LIST = \
	aarch64-linux-gnu-gcc \
	arm-linux-gnueabihf-gcc \
	hppa-linux-gnu-gcc \
	powerpc64-linux-gnu-gcc\
	riscv64-linux-gnu-gcc \
	s390x-linux-gnu-gcc \
	sh4-linux-gnu-gcc

## On Ubuntu Noble (24.04.2) with QEMU 8.2 (8.2.2+ds-0ubuntu1.7) & GCC 13.3.0 (Ubuntu 13.3.0-6ubuntu2~24.04)
# sparc64-linux-gnu-gcc       - fails mmap/BAD_ADDRESS (previously: qemu-coredump since mmap-troubles, qemu fails fcntl for F_SETLK/F_GETLK)
# alpha-linux-gnu-gcc         - qemu-coredump (qemu mmap-troubles)
# powerpc-linux-gnu-gcc       - fails mmap/BAD_ADDRESS (previously: qemu-coredump since mmap-troubles, qemu fails fcntl for F_SETLK/F_GETLK)
# mips*-linux-gnuabi*-gcc     - unavailable since 2026
CROSS_LIST_NOQEMU = sparc64-linux-gnu-gcc alpha-linux-gnu-gcc powerpc-linux-gnu-gcc

cross-gcc:
	@echo '  Re-building by cross-compiler for: $(CROSS_LIST_NOQEMU) $(CROSS_LIST)'
	@echo "CORRESPONDING CROSS-COMPILERs ARE REQUIRED."
	@echo "FOR INSTANCE: sudo apt install \$$(apt list 'g++-*' | grep 'g++-[a-z0-9]\+-linux-gnu/' | cut -f 1 -d / | sort -u)"
	$(QUIET)for CC in $(CROSS_LIST_NOQEMU) $(CROSS_LIST); do \
		echo "===================== $$CC"; \
		$(MAKE) IOARENA=false CXXSTD= clean && CC=$$CC CXX=$$(echo $$CC | $(SED) 's/-gcc/-g++/') EXE_LDFLAGS=-static $(MAKE) IOARENA=false all || exit $$?; \
	done

# Unfortunately qemu don't provide robust support for futexes.
# Therefore it is impossible to run full multi-process tests.
cross-qemu:
	@echo '  Re-building by cross-compiler and re-check by QEMU for: $(CROSS_LIST)'
	@echo "CORRESPONDING CROSS-COMPILERs AND QEMUs ARE REQUIRED."
	@echo "FOR INSTANCE: "
	@echo "	1) sudo apt install \$$(apt list 'g++-*' | grep 'g++-[a-z0-9]\+-linux-gnu/' | cut -f 1 -d / | sort -u)"
	@echo "	2) sudo apt install binfmt-support qemu-user-static qemu-user \$$(apt list 'qemu-system-*' | grep 'qemu-system-[a-z0-9]\+/' | cut -f 1 -d / | sort -u)"
	$(QUIET)for CC in $(CROSS_LIST); do \
		echo "===================== $$CC + qemu"; \
		$(MAKE) IOARENA=false CXXSTD= clean && \
			CC=$$CC CXX=$$(echo $$CC | $(SED) 's/-gcc/-g++/') EXE_LDFLAGS=-static MDBX_BUILD_OPTIONS="-DMDBX_LOCKING=5 -DMDBX_SAFE4QEMU $(MDBX_BUILD_OPTIONS)" \
			$(MAKE) IOARENA=false smoke-singleprocess test-singleprocess || exit $$?; \
	done

#< dist-cutoff-end

install: $(LIBRARIES) $(MDBX_TOOLS) $(HEADERS)
	@echo '  INSTALLING...'
	$(QUIET)mkdir -p $(DESTDIR)$(prefix)/bin$(suffix) && \
		$(INSTALL) -p $(EXE_INSTALL_FLAGS) $(MDBX_TOOLS) $(DESTDIR)$(prefix)/bin$(suffix)/ && \
	mkdir -p $(DESTDIR)$(prefix)/lib$(suffix)/ && \
		$(INSTALL) -p $(EXE_INSTALL_FLAGS) $(filter-out libmdbx.a,$(LIBRARIES)) $(DESTDIR)$(prefix)/lib$(suffix)/ && \
	mkdir -p $(DESTDIR)$(prefix)/lib$(suffix)/ && \
		$(INSTALL) -p libmdbx.a $(DESTDIR)$(prefix)/lib$(suffix)/ && \
	mkdir -p $(DESTDIR)$(prefix)/include/ && \
		$(INSTALL) -p -m 444 $(HEADERS) $(DESTDIR)$(prefix)/include/ && \
	mkdir -p $(DESTDIR)$(mandir)/man1/ && \
		$(INSTALL) -p -m 444 $(addprefix $(MAN_SRCDIR), $(MANPAGES)) $(DESTDIR)$(mandir)/man1/

install-strip: EXE_INSTALL_FLAGS = -s
install-strip: install

install-no-strip: EXE_INSTALL_FLAGS =
install-no-strip: install

uninstall:
	@echo '  UNINSTALLING/REMOVE...'
	$(QUIET)rm -f $(addprefix $(DESTDIR)$(prefix)/bin$(suffix)/,$(MDBX_TOOLS)) \
		$(addprefix $(DESTDIR)$(prefix)/lib$(suffix)/,$(LIBRARIES)) \
		$(addprefix $(DESTDIR)$(prefix)/include/,$(HEADERS)) \
		$(addprefix $(DESTDIR)$(mandir)/man1/,$(MANPAGES))

################################################################################
# Benchmarking by ioarena

ifeq ($(origin IOARENA),undefined)
IOARENA := $(shell \
  (test -x ../ioarena/@BUILD/src/ioarena && echo ../ioarena/@BUILD/src/ioarena) || \
  (test -x ../../@BUILD/src/ioarena && echo ../../@BUILD/src/ioarena) || \
  (test -x ../../src/ioarena && echo ../../src/ioarena) || which ioarena 2>&- || \
  (echo false && echo '$(TIP) Clone and build the https://sourcecraft.dev/dqdkfa/ioarena within a neighbouring directory for availability of benchmarking.' >&2))
endif
NN	?= 25000000
BENCH_CRUD_MODE ?= nosync

bench-clean:
	@echo '  REMOVE bench-*.txt _ioarena/*'
	$(QUIET)rm -rf bench-*.txt _ioarena/*

re-bench: bench-clean bench

ifeq ($(or $(IOARENA),false),false)
bench bench-quartet bench-triplet bench-couple:
	$(QUIET)echo 'The `ioarena` benchmark is required.' >&2 && \
	echo 'Please clone and build the https://abf.io/erthink/ioarena.git within a neighbouring `ioarena` directory.' >&2 && \
	false

else

.PHONY: bench bench-clean bench-couple re-bench bench-quartet bench-triplet

define bench-rule
bench-$(1)_$(2).txt: $(3) $(IOARENA) $(lastword $(MAKEFILE_LIST))
	@echo '  RUNNING ioarena for $1/$2...'
	$(QUIET)(export LD_LIBRARY_PATH="./:$$$${LD_LIBRARY_PATH}"; \
		ldd $(IOARENA) | grep -i $(1) && \
		$(IOARENA) -D $(1) -B batch -m $(BENCH_CRUD_MODE) -n $(2) \
			| tee $$@ | grep throughput | $(SED) 's/throughput/batch×N/' && \
		$(IOARENA) -D $(1) -B crud -m $(BENCH_CRUD_MODE) -n $(2) \
			| tee -a $$@ | grep throughput | $(SED) 's/throughput/   crud/' && \
		$(IOARENA) -D $(1) -B iterate,get,iterate,get,iterate -m $(BENCH_CRUD_MODE) -r 4 -n $(2) \
			| tee -a $$@ | grep throughput | $(SED) '0,/throughput/{s/throughput/iterate/};s/throughput/    get/' && \
		$(IOARENA) -D $(1) -B delete -m $(BENCH_CRUD_MODE) -n $(2) \
			| tee -a $$@ | grep throughput | $(SED) 's/throughput/ delete/' && \
	true) || mv -f $$@ $$@.error

endef


$(eval $(call bench-rule,mdbx,$(NN),libmdbx.$(SO_SUFFIX)))

$(eval $(call bench-rule,sophia,$(NN)))
$(eval $(call bench-rule,leveldb,$(NN)))
$(eval $(call bench-rule,rocksdb,$(NN)))
$(eval $(call bench-rule,wiredtiger,$(NN)))
$(eval $(call bench-rule,forestdb,$(NN)))
$(eval $(call bench-rule,lmdb,$(NN)))
$(eval $(call bench-rule,nessdb,$(NN)))
$(eval $(call bench-rule,sqlite3,$(NN)))
$(eval $(call bench-rule,ejdb,$(NN)))
$(eval $(call bench-rule,vedisdb,$(NN)))
$(eval $(call bench-rule,dummy,$(NN)))
bench: bench-mdbx_$(NN).txt
bench-quartet: bench-mdbx_$(NN).txt bench-lmdb_$(NN).txt bench-rocksdb_$(NN).txt bench-wiredtiger_$(NN).txt
bench-triplet: bench-mdbx_$(NN).txt bench-lmdb_$(NN).txt bench-sqlite3_$(NN).txt
bench-couple: bench-mdbx_$(NN).txt bench-lmdb_$(NN).txt

# $(eval $(call bench-rule,debug,10))
# .PHONY: bench-debug
# bench-debug: bench-debug_10.txt

endif
