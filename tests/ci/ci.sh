#!/usr/bin/env bash
#
# This script intended to simplify CI for the libmdbx project,
# with minimal ties to Github nor any other platforms.
#
# The libmdbx project home is at https://libmdbx.dqdkfa.ru
# Origin upstream of source code is at https://sourcecraft.dev/dqdkfa/libmdbx
#
#######################################################################################

function failure() {
	echo "Oops, $* failed ;(" >&2
	df
	exit 2
}

export ci_script_recursion="$((++ci_script_recursion))"
if [ $ci_script_recursion -gt 3 ]; then
     failure "WTF: ci_script_recursion = $ci_script_recursion ?"
fi

IFS='|' read -r -a config_args <<< "${1:-}"
IFS='|' read -r -a build_args <<< "${2:-}"
IFS='|' read -r -a test_args <<< "${3:-}"
set -euxo pipefail

function provide_toolchain {
	set +ex
	# The Docker-image ENV may not reach the cube runtime: the images ship
	# their LLVM toolchains in /usr/lib/llvm-*/bin via PATH (e.g.
	# cpp-devbox:forky-latest with LLVM_VERSION=22), and without it the
	# requested clang is "unavailable" while /usr/bin/gcc is found - so a
	# clang-intended workflow silently builds with gcc (SourceCraft run 596).
	for llvm_bin in /usr/lib/llvm-*/bin; do
		if [ -x "${llvm_bin}/clang" -o -x "${llvm_bin}/clang++" ]; then
			export PATH="${llvm_bin}:${PATH}"
		fi
	done
	unset llvm_bin
	# Resolves the requested compiler to an absolute path, falling back to
	# the well-known alternatives with a LOUD warning: a silent substitution
	# (e.g. gcc instead of the requested clang) makes a workflow build with
	# the wrong toolchain and hides the image drift. Gives up (via `failure`)
	# when nothing usable is found - the ancient `|| which true` tail made
	# CC resolve to /usr/bin/true, which is absurd.
	if [[ "${CC:=cc}" =~ [\ /] ]]; then
		true
	elif CC_BIN="$(which "$CC" 2>/dev/null)"; then
		export CC="$CC_BIN"
	elif CC_BIN="$(which gcc 2>/dev/null)"; then
		echo "WARNING: the requested CC='${CC}' is unavailable, falling back to gcc (${CC_BIN})" >&2
		export CC="$CC_BIN"
	elif CC_BIN="$(which clang 2>/dev/null)"; then
		echo "WARNING: the requested CC='${CC}' is unavailable, falling back to clang (${CC_BIN})" >&2
		export CC="$CC_BIN"
	else
		failure "neither the requested CC='${CC}' nor gcc nor clang are available in PATH"
	fi
	if [[ "${CXX:=c++}" =~ [\ /] ]]; then
		true
	elif CXX_BIN="$(which "$CXX" 2>/dev/null)"; then
		export CXX="$CXX_BIN"
	elif CXX_BIN="$(which g++ 2>/dev/null)"; then
		echo "WARNING: the requested CXX='${CXX}' is unavailable, falling back to g++ (${CXX_BIN})" >&2
		export CXX="$CXX_BIN"
	elif CXX_BIN="$(which clang++ 2>/dev/null)"; then
		echo "WARNING: the requested CXX='${CXX}' is unavailable, falling back to clang++ (${CXX_BIN})" >&2
		export CXX="$CXX_BIN"
	else
		failure "neither the requested CXX='${CXX}' nor g++ nor clang++ are available in PATH"
	fi
	CC_INFO=$("$CC" --version | head -1)
	echo "CC: ${CC} => ${CC_INFO}"
	CXX_INFO=$("$CXX" --version | head -1)
	echo "CXX: ${CXX} => ${CXX_INFO}"
	CMAKE="$(which cmake 2>/dev/null)"
	if [ -z "${CMAKE}" -o -z "$(which ninja 2>/dev/null)" ]; then
		SUDO=$(which sudo 2>&-)
		if [ -n "$(which apt 2>/dev/null)" ]; then
			df && ${SUDO} apt update && sudo apt install -y cmake ninja-build libgtest-dev
		elif [ -n "$(which dnf 2>/dev/null)" ]; then
			df && ${SUDO} dnf install -y cmake ninja-build gtest-devel
		elif [ -n "$(which yum 2>/dev/null)" ]; then
			df && ${SUDO} yum install -y cmake ninja-build gtest-devel
		fi
		CMAKE="$(which cmake 2>/dev/null) | echo false"
	fi
	CMAKE_VERSION_RAW=$("${CMAKE}" --version | head -1)
	CMAKE_VERSION=$(eval expr $("${CMAKE}" --version | sed -n 's/cmake version \([0-9]\{1,\}\)\.\([0-9]\{1,\}\)\.\([0-9]\{1,\}\)/\10000 + \200 + \3/p' || echo '00000'))
	echo "CMAKE: |${CMAKE}| => |${CMAKE_VERSION_RAW}| => $CMAKE_VERSION"
	set -euxo pipefail
}

function default_cmake_test {
	# CI_CTEST_SCOPE / CI_CTEST_EXCLUDE_SCOPE are optional label-regex
	# filters (e.g. 'smoke-t1|ut\.' minus 'ut\.heavy'); the '|' separator is
	# safe here because these come from env, not the '|'-split ci.sh args.
	# GTEST_RUNTIME_DEADLINE (absolute UTC-epoch deadline) is passed through
	# when set by the caller, so a whole parallel run can share one stop
	# instant; the in-test limiter picks the earliest of it and the LIMIT below.
	# `export` of an unset name is a no-op, so this does not invent an empty var.
	export GTEST_RUNTIME_DEADLINE
	# The in-test budget rides the push/PR-like runs alone: a scheduled scope
	# (CI_SCHEDULED=1 - the .sourcecraft ci-linux-nightly-full entry sets it)
	# exports none, the units run to conclusion, and
	# MDBX_TEST_EXPECT_NO_RUNTIME_SKIP=1 fails a residual firing limiter
	# instead of a silent green skip (issues
	# https://github.com/Mithril-mine/libmdbx-devel/issues/1160 and
	# https://github.com/Mithril-mine/libmdbx-devel/issues/1279; the
	# configure-side gate is pinned OFF by the caller's
	# -DMDBX_TEST_GTEST_RUNTIME_LIMITS=OFF cmake arg). The deadline
	# passthrough above is a budget too - a scheduled run drops it.
	# GTEST_SHUFFLE stays on: nights shuffle.
	# @anchor: sourcecraft-nightly-no-runtime-limits
	if [ "${CI_SCHEDULED:-}" = "1" ]; then
		unset GTEST_RUNTIME_DEADLINE
		unset GTEST_RUNTIME_LIMIT
		# The two ctest lines are literal duplicates on purpose: an env
		# prefix is recognized only as a literal assignment word, so a
		# parameter-expanded budget ("GTEST_RUNTIME_LIMIT=99" from a
		# variable) would be run as a COMMAND NAME, not an assignment
		# (bash -n cannot see it; set -e kills the function at the call).
		GTEST_SHUFFLE=1 MDBX_TEST_EXPECT_NO_RUNTIME_SKIP=1 MALLOC_CHECK_=7 MALLOC_PERTURB_=42 \
		ctest --output-on-failure --parallel 3 --schedule-random --no-tests=error \
		${CI_CTEST_SCOPE:+-L "${CI_CTEST_SCOPE}"} ${CI_CTEST_EXCLUDE_SCOPE:+-LE "${CI_CTEST_EXCLUDE_SCOPE}"} \
		"${test_args[@]+"${test_args[@]}"}"
	else
		GTEST_SHUFFLE=1 GTEST_RUNTIME_LIMIT=99 MALLOC_CHECK_=7 MALLOC_PERTURB_=42 \
		ctest --output-on-failure --parallel 3 --schedule-random --no-tests=error \
		${CI_CTEST_SCOPE:+-L "${CI_CTEST_SCOPE}"} ${CI_CTEST_EXCLUDE_SCOPE:+-LE "${CI_CTEST_EXCLUDE_SCOPE}"} \
		"${test_args[@]+"${test_args[@]}"}"
	fi
}

function default_cmake_build {
	local cmake_use_ninja=""
	if "${CMAKE}" --help | grep -iq ninja && [ -n "$(which ninja 2>/dev/null)" ] && echo " ${config_args[@]+"${config_args[@]}"}" | grep -qv -e ' -[GTA] '; then
		echo "NINJA: $(which ninja 2>/dev/null) => $(ninja --version | head -1)"
		cmake_use_ninja="-G Ninja"
	fi
	"${CMAKE}" ${cmake_use_ninja} "${config_args[@]+"${config_args[@]}"}" .. && "${CMAKE}" --build . --verbose "${build_args[@]+"${build_args[@]}"}"
}

# cmake-only CI action: configure+build+ctest via CMake (ninja) without the
# second `make all && make <target>` round, so a SourceCraft workflow fits
# well inside the platform's cube duration limit. ctest scope is controlled
# by CI_CTEST_SCOPE / CI_CTEST_EXCLUDE_SCOPE env (label regexes).
# When configured with ENABLE_GCOV, prints an lcov coverage summary.
function sourcecraft_ci {
	provide_toolchain
	local ok=true
	if [ -e CMakeLists.txt -a $CMAKE_VERSION -ge 30002 ]; then
		mkdir @ci-cmake-build && (cd @ci-cmake-build && "${CI_CMAKE_BUILD_COMMAND=default_cmake_build}" && "${CI_CMAKE_TEST_COMMAND=default_cmake_test}" && echo "Done (cmake)") || ok=false
	fi
	[ "$ok" = "true" ] || return 1
	if command -v ccache >/dev/null 2>&1; then
		echo "== ccache stats:"; ccache -s | head -8 || true
	fi
	if echo " ${config_args[*]} " | grep -q 'ENABLE_GCOV'; then
		if ! command -v lcov >/dev/null 2>&1; then
			which apt-get >/dev/null 2>&1 && sudo apt-get update -qq && sudo apt-get install -y -qq lcov || true
		fi
		if command -v lcov >/dev/null 2>&1; then
			echo "== coverage (lcov):"
			lcov --capture --directory @ci-cmake-build --output-file @ci-cmake-build/lcov.info \
				--quiet --ignore-errors negative,mismatch --include "$(pwd)/src/*" || true
			lcov --summary @ci-cmake-build/lcov.info 2>&1 | tail -6 || true
		else
			echo "== lcov not available on this image, skipping coverage report"
		fi
	fi
	return 0
}

function default_ci {
	provide_toolchain
	local skipped=true
	local ok=true
	if [ -e CMakeLists.txt -a $CMAKE_VERSION -ge 30002 ]; then
		skipped=false
		mkdir @ci-cmake-build && (cd @ci-cmake-build && "${CI_CMAKE_BUILD_COMMAND=default_cmake_build}" && "${CI_CMAKE_TEST_COMMAND=default_cmake_test}" && echo "Done (cmake)") || ok=false
	fi
	if [ -n "$CC" -a -n "${CI_MAKE_TARGET=test}" ] && [ -e GNUmakefile -o -e Makefile -o -e makefile ]; then
		skipped=false
		make V=1 -j2 all && make V=1 ${CI_MAKE_TARGET} && echo "Done (make)" || ok=false
	fi
	if [ $skipped = "true" ]; then
		echo "Skipped since CMAKE_VERSION ($CMAKE_VERSION) < 3.0.2 and no Makefile"
	elif [ $ok != "true" ]; then
		return 1
	fi
	return 0
}

if [ ! -e mdbx.h -o ! -e NOTICE ]; then
	git submodule add --force --branch $(git branch --show-current) -- $(git remote get-url $(git remote | head -1) | sed s/-CI//) libmdbx
	git submodule update --init --recursive --force --depth 1 libmdbx
	cd libmdbx
fi

git clean -x -f -d || echo "ignore 'git clean' error"
git describe --tags || true; git show --oneline -s

if [ -z "${CI_ACTION:-}" ]; then
	CI_ACTION=default_ci
fi

df
$CI_ACTION || failure $CI_ACTION
df
