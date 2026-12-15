# The memory-model litmus probe

`memory-model-litmus.c++` measures which **hardware memory model** a CI
runner exposes: a relaxed, ARM64-like store order or an x86-like TSO one.
It measures the machine, not the library. It exists to test the registry
caveat of
[testing-infra-v3.md](../docs/engineering/testing-infra-v3.md)
("The memory order of the arm64 cells"): the arm64 runners
(`windows-11-vs2026-arm`, `ubuntu-26.04-arm`, the macOS cells) are
believed emulated on x86_64 hosts and therefore TSO-effective, so a green
arm64 cell is no evidence about the memory order. The probe runs via its
scoped `pull_request` trigger -- open a draft PR touching `probe/**` --
since dispatch alone cannot run a branch-only workflow file (GitHub
indexes `workflow_dispatch` only for workflows present on the default
branch, which a throwaway probe never has).

## The litmus

The primary pattern is the classic **Message-Passing (MP)** litmus:

- the writer thread repeatedly stores `data = r`, then `flag = r`, where
  `r` is an ever-increasing round counter;
- the reader thread repeatedly loads `f = flag`, then `d = data`;
- the **bad outcome** is `d < f`: the reader observed the flag of round
  `f` while the data of round `f` was still stale on its core.

The counters make every round's stores distinct, so nothing is reset
inside the measurement: both threads free-run through millions of trials
(8 rounds x 5,000,000 iterations, per-round counts and the total printed
as `MP bad: N of M iterations`). Under TSO a core's stores become visible
to every other core in program order, so `d < f` is impossible; on a real
ARM64 the two stores may propagate out of order and `d < f` occurs as a
rare event, which the trial volume is there to catch. The writer is
pinned to one core and the reader to another (`pthread_setaffinity_np` on
Linux, `SetThreadAffinityMask` on Windows); if a runner refuses affinity,
the probe says so in its output and relies on the scheduler, which
weakens it.

## The barrier trick

Both accesses are `std::atomic` with `memory_order_relaxed`, and a
**compiler-only barrier** sits between them: `asm volatile("" ::: "memory")`
(GCC/Clang) or `_ReadWriteBarrier()` (MSVC, the ARM64-supported
equivalent since ARM64 MSVC has no inline asm). This blocks the compiler
from reordering the accesses while emitting no instruction. The result is
bare `str`/`ldr` (and `mov`) pairs in the instruction stream with no
hardware fence at all -- on real hardware the outcome then depends on the
CPU's store propagation order alone.

`seq_cst` (or acquire/release) would defeat the probe: it makes the
compiler emit hardware fences (`mfence` on x86, `dmb ish`/`stlr`/`ldar`
on ARM64) that impose a TSO-like order in software and mask exactly the
difference being measured. Relaxed alone would also defeat it: the
compiler could reorder the two accesses and fake the hardware outcome.
This is why the instrument is verified fence-free: the aarch64 -O2
disassembly of the writer loop is two adjacent `str` instructions and of
the reader loop two adjacent `ldr` instructions, and no `dmb`/`dsb`/`isb`
occurs anywhere in the binary.

IRIW (Independent Reads of Independent Writes, the 4-thread inversion
pattern) was considered as a second, stronger pattern and dropped: it
needs four busy threads on the 4-vCPU runners plus a cross-reader pairing
scheme, and for the TSO-vs-relaxed question it adds nothing that MP does
not already show -- TSO forbids both the MP stale-data outcome and the
IRIW inversion, so MP discriminating is sufficient.

## The decision rule

Run the probe -- a draft PR touching `probe/**` triggers
[probe-memory-model.yml](../.github/workflows/probe-memory-model.yml) --
and read the `total: MP bad: ...` line and the `verdict:` line of each
job:

1. **`linux-x86-tso-control` (ubuntu-latest, g++ -O2) must show 0.**
   This is the control: a nonzero MP-bad count here means the instrument
   itself is broken (a hardware fence was emitted or the barrier was
   elided) and every other count of that dispatch is void.
2. **`linux-arm64-ubuntu-26.04` (`ubuntu-26.04-arm`, the registry's
   linux-arm label)** is both an arm64-positive control for the
   instrument and the linux-arm discriminator. MP-bad > 0 there (with
   the x86 control at 0) proves the litmus sees a relaxed model on
   arm64 hardware -- `ubuntu-26.04-arm` is a **native ARM64** runner
   and the linux-arm caveat lifts -- and it certifies that a zero on a
   windows arm leg belongs to that runner, not to the instrument.
   MP-bad = 0 is **inconclusive for linux-arm** (emulated/TSO-effective,
   or the rare event missed) and the caveat stays.
3. **A windows arm64 runner (`windows-11-arm`, `windows-11-vs2026-arm`)
   with MP-bad > 0** where the x86 control shows 0: the relaxed store
   order is observable there -- a **native ARM64 cpu**, and the
   emulation caveat can be lifted for that runner (the docs caveat
   updated in the same PR that lifts it).
4. **An arm64 runner with MP-bad = 0** (identical to the x86 control):
   **inconclusive** -- either the runner is emulated/TSO-effective (the
   expected outcome under the current caveat) or the rare event was
   missed in the finite trial volume. Zero is not proof of TSO. The
   caveat **stays**; a re-dispatch with a larger trial volume (edit
   `kRounds`/`kIterations` in the source) can narrow it, and a whole-run
   budget of 120 seconds keeps every job far under its 5-minute cap.

Note that a single zero result never proves anything: the decision rule
treats only a nonzero arm64 count as affirmative evidence, which is the
direction that matters for lifting the caveat. The matrix covers the two
windows arm labels and `ubuntu-26.04-arm`; the macOS labels the caveat
also names (`macos-latest`, `xcode-27`) stay out -- not asked for, and
each is one matrix row if ever needed.

## Running it by hand

```sh
g++ -O2 -std=c++17 -Wall -Wextra -Werror -pthread \
    memory-model-litmus.c++ -o memory-model-litmus
./memory-model-litmus
```

On Windows the workflow compiles it the repo's MSVC way -- CMake with the
Visual Studio generator (`cmake -S probe -B probe/build -A ARM64`,
`cmake --build probe/build --config Release`), which locates cl.exe
itself with no vcvars step, the same pattern the ci-windows registry
cells build with; `probe/CMakeLists.txt` exists only for that (it hands
cl.exe a `.cpp` copy of the source, since cl does not compile by the
`.c++` extension). The source is standalone by design: no project
includes, no library, C++17.
