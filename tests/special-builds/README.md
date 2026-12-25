# Tests with special libmdbx build options

Some bugs only manifest under specific libmdbx build configurations (for
example a non-default locking implementation). The default CI builds the
library once with the auto-detected options, so such defects need a separate
build of the library with the required options.

This directory holds one subdirectory per required option set:

```
tests/special-builds/
  locking-sysv/        # libmdbx built with MDBX_LOCKING=5 (System V IPC)
  c11-atomics-off/     # libmdbx built with C11 atomics disabled (__STDC_NO_ATOMICS__)
  locking-posix1988/   # libmdbx built with MDBX_LOCKING=1988 (POSIX semaphores)
  fallocate-range/     # libmdbx built with the probe-bus, raw fallocate() branch
```

Each subdirectory is a self-contained CMake project:

- `CMakeLists.txt` builds the libmdbx SDK from the repository root with the
  required options and registers the tests via CTest, and
- the test sources live next to it (`locking-posix1988` reuses
  `locking-sysv/eintr-restart-gh0323.c++`, which runs with both locking modes).

The tests are gtest units
(tests/AGENTS.md, "Converting a legacy unit to the gtest family"): a C++
compiler is required, and GoogleTest is provisioned per subproject by
[gtest-provision.cmake](gtest-provision.cmake) the same way the main tree's
cmake/testing.cmake provisions it (an installed GTest package, else the
googletest sources at the conventional locations, else the download). The
library's C++ API stays out of these builds (`MDBX_BUILD_CXX=OFF`): the
units call the public C API. The one exception to the C++ sources is the
subject translation unit of the publication unit
(`c11-atomics-off/publication-gh0361.c`): it compiles the seqlock pattern
through the library's own emulated atomic helpers, which src/atomics-ops.h
provides in C only; the verdict is owned by its gtest harness.

Run a special build locally, e.g.:

```sh
cmake -S tests/special-builds/locking-sysv -B @build-special \
      -DLIBMDBX_SOURCE_DIR="$PWD"
cmake --build @build-special
ctest --test-dir @build-special --output-on-failure
```

The `locking-sysv`, `locking-posix1988` and `fallocate-range` tests need the
probe-bus at run time (`MDBX_PROBES=1`), which `CMakeLists.txt` sets on the
affected CTest tests.
