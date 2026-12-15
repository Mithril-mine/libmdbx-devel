// memory-model-litmus.c++ -- a hardware memory-model discrimination probe
// for the CI runners: does this runner expose a relaxed (ARM64-like) store
// order or an x86-like TSO one?
//
// Context: the arm64 runners of the CI registry are believed emulated on
// x86_64 hosts, i.e. TSO-effective (docs/engineering/testing-infra-v3.md,
// "The memory order of the arm64 cells"). This probe measures the machine,
// not the library: a dispatch showing nonzero MP-bad counts on an arm64
// runner where the x86 control shows zero confirms a native ARM64 CPU;
// identical zero behavior keeps the documented caveat in force.
//
// The instrument is the Message-Passing (MP) litmus, the primary pattern:
//   writer: data = r;  flag = r;        (r increments every round)
//   reader: f = flag;  d = data;
//   bad outcome: f is observed while d is still stale, i.e. d < f.
// On x86-64 TSO stores become visible in program order, so d < f is
// impossible; on a real ARM64 the two stores may propagate out of order
// and d < f occurs (a rare event, hence millions of trials). The round
// counter makes every round's stores distinct, so no resetting between
// rounds is needed and neither loop carries a handshake inside the
// measured window. IRIW (the 4-thread inversion pattern) was considered
// and dropped: it needs four busy threads on the 4-vCPU runners plus a
// cross-reader recording scheme, while for TSO-vs-relaxed discrimination
// it adds nothing MP does not already show (probe/README.md).
//
// Why `memory_order_relaxed` + a compiler-only barrier, not seq_cst:
// seq_cst (or acquire/release) makes the compiler emit hardware fences
// (mfence on x86, dmb/stlr/ldar on ARM64) that would impose TSO-like
// order by software and mask the very difference being measured. Relaxed
// alone emits bare loads/stores, but lets the COMPILER reorder them --
// which would fake the hardware outcome as well. The barrier between the
// two accesses blocks only the compiler's reordering while emitting no
// instruction, so the observed outcome reflects the HARDWARE model alone:
//
//   x86-64:  mov [data], r ; mov [flag], r   (no fence -- TSO orders them)
//   ARM64:   str [data], r ; str [flag], r   (no dmb -- hardware may
//                                             propagate them out of order)
//
// A compiler that violated this is caught by the x86 control showing
// nonzero bad counts; the verdict line names that as an invalid run.
//
// Standalone by design: no project includes, no build system required.
//   Linux:   g++ -O2 -std=c++17 -Wall -Wextra -Werror -pthread
//            (source and -o as the two operands)
//   Windows: cmake -S probe -B probe/build -A ARM64 (the repo's
//            ci-windows pattern; cl.exe /O2 via --config Release)
// LLVM style, 2-space indent (the repo's .clang-format).

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <thread>

#if defined(__linux__)
#define _GNU_SOURCE 1
#include <pthread.h>
#include <sched.h>
#elif defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

namespace {

/// Compiler-only barrier: no hardware instruction, no reordering by the
/// compiler across this point. MSVC has no GNU-style inline asm on ARM64;
/// `_ReadWriteBarrier()` is its documented equivalent (a pure compiler
/// constraint, available on ARM/ARM64). clang-cl defines _MSC_VER but
/// supports GNU inline asm, so it takes the asm branch.
#if defined(_MSC_VER) && !defined(__clang__)
#include <intrin.h>
#pragma intrinsic(_ReadWriteBarrier)
#define LITMUS_COMPILER_BARRIER() _ReadWriteBarrier()
#else
#define LITMUS_COMPILER_BARRIER() asm volatile("" ::: "memory")
#endif

/// The two litmus locations live on separate cache lines: their stores must
/// be free to propagate independently, with no same-line interactions
/// between the writer's and the reader's cores.
alignas(64) std::atomic<uint64_t> litmus_data{0};
alignas(64) std::atomic<uint64_t> litmus_flag{0};

constexpr unsigned kRounds = 8;
constexpr uint64_t kIterations = 5000000; // millions of trials per round
constexpr int kBudgetSeconds = 120;       // the whole run stays far below the
                                          // 5-minute job cap

/// The writer free-runs through the trials.
void writer_thread() {
  for (uint64_t r = 1; r <= kIterations; ++r) {
    litmus_data.store(r, std::memory_order_relaxed);
    LITMUS_COMPILER_BARRIER();
    litmus_flag.store(r, std::memory_order_relaxed);
  }
}

/// The reader samples flag-then-data as fast as it can. `d < f` means the
/// reader observed the flag of round f while the data of round f had not
/// become visible -- a store-store reordering made visible to this core.
/// Under TSO a core's stores reach every other core in program order, so
/// d < f cannot happen; the check doubles as the instrument's own alarm on
/// the x86 control. The deadline guards against a lost final store (the
/// C++ progress guarantee for lock-free atomics makes it a formality; a
/// hung CI job is worse than a cheap amortized check).
void reader_thread(uint64_t &bad) {
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(kBudgetSeconds);
  uint64_t n = 0;
  for (;;) {
    uint64_t f = litmus_flag.load(std::memory_order_relaxed);
    LITMUS_COMPILER_BARRIER();
    uint64_t d = litmus_data.load(std::memory_order_relaxed);
    ++n;
    if (d < f)
      ++bad;
    if (f >= kIterations)
      break;
    if ((n & 0xFFFF) == 0 && std::chrono::steady_clock::now() > deadline) {
      std::fprintf(stderr,
                   "warning: the reader hit its %d-second budget before "
                   "seeing the final round\n",
                   kBudgetSeconds);
      break;
    }
  }
}

/// Pin a thread to one CPU so the writer's and the reader's accesses cross
/// cores by construction rather than by the scheduler's luck. Returns
/// false where affinity is unavailable: the pair then shares the
/// scheduler's placement, which weakens the probe (fewer observed
/// reorderings) -- stated in the output, not hidden.
bool pin_to_cpu(std::thread &t, unsigned cpu) {
#if defined(_WIN32)
  DWORD_PTR mask = static_cast<DWORD_PTR>(1) << (cpu & 63);
  return SetThreadAffinityMask(t.native_handle(), mask) != 0;
#elif defined(__linux__)
  cpu_set_t set;
  CPU_ZERO(&set);
  CPU_SET(static_cast<int>(cpu % CPU_SETSIZE), &set);
  return pthread_setaffinity_np(t.native_handle(), sizeof(set), &set) == 0;
#else
  (void)t;
  (void)cpu;
  return false;
#endif
}

/// The target's name and whether its hardware store order is expected to
/// be relaxed (the ARM64 family) or TSO (x86 and everything else here).
struct target_arch {
  const char *name;
  bool relaxed_expected;
};

target_arch detect_arch() {
#if defined(__aarch64__) || defined(_M_ARM64) || defined(_M_ARM64EC)
  return {"arm64", true};
#elif defined(__x86_64__) || defined(_M_X64) || defined(__i386__) || defined(_M_IX86)
  return {"x86", false};
#else
  return {"unknown", false};
#endif
}

} // namespace

int main() {
  const target_arch arch = detect_arch();
  const unsigned cpus = std::thread::hardware_concurrency();
  std::printf("memory-model litmus: Message-Passing (MP), compiler-only "
              "barriers, arch: %s\n",
              arch.name);
  std::printf("rounds: %u, iterations per round: %llu, cpus: %u\n", kRounds,
              static_cast<unsigned long long>(kIterations), cpus);

  const bool separable = cpus >= 2;
  if (!separable)
    std::printf("affinity: UNAVAILABLE (hardware_concurrency() reports one "
                "cpu) -- cores not separable, the result is weak\n");

  uint64_t total_bad = 0;
  for (unsigned round = 1; round <= kRounds; ++round) {
    // Reset while no thread runs: both threads of the previous round are
    // joined before the next round starts.
    litmus_data.store(0, std::memory_order_relaxed);
    litmus_flag.store(0, std::memory_order_relaxed);

    uint64_t bad = 0;
    std::thread writer(writer_thread);
    std::thread reader(reader_thread, std::ref(bad));
    bool pinned_writer = false;
    bool pinned_reader = false;
    if (separable) {
      pinned_writer = pin_to_cpu(writer, 0);
      pinned_reader = pin_to_cpu(reader, cpus - 1);
    }
    writer.join();
    reader.join();

    total_bad += bad;
    std::printf("round %u/%u: MP bad: %llu of %llu iterations", round, kRounds, static_cast<unsigned long long>(bad),
                static_cast<unsigned long long>(kIterations));
    if (separable)
      std::printf("  (writer->cpu 0: %s, reader->cpu %u: %s)", pinned_writer ? "pinned" : "pin failed", cpus - 1,
                  pinned_reader ? "pinned" : "pin failed");
    std::printf("\n");
  }

  std::printf("total: MP bad: %llu of %llu iterations\n", static_cast<unsigned long long>(total_bad),
              static_cast<unsigned long long>(kIterations * kRounds));

  if (arch.relaxed_expected) {
    if (total_bad > 0)
      std::printf("verdict: reorderings OBSERVED -- the cpu exposes a "
                  "relaxed (non-TSO) store order: native ARM64 confirmed, "
                  "the emulation caveat can be lifted for this runner\n");
    else
      std::printf("verdict: no reorderings observed -- INCONCLUSIVE: the "
                  "runner is emulated/TSO-effective or the rare event was "
                  "missed; the documented caveat stands\n");
  } else {
    if (total_bad > 0)
      std::printf("verdict: UNEXPECTED reorderings on a TSO-expected build "
                  "-- the instrument is broken (a hardware fence was "
                  "emitted or the barrier was elided); treat this run as "
                  "invalid\n");
    else
      std::printf("verdict: no reorderings -- consistent with TSO, the "
                  "control is green\n");
  }
  return 0;
}
