/// \copyright Copyright (c) 2015-2026 Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru>. All Rights Reserved.
///
/// Part of the libmdbx test suite and its supporting infrastructure, which is licensed under the non-free
/// Test Suite Proprietary License: the full license text is in the `tests/LICENCE` file of this repository.
/// The Apache-2.0 license that governs the libmdbx library sources does NOT apply to this file.
///
/// The software is provided "AS IS", without warranty of any kind, express or implied, including but not
/// limited to the warranties of merchantability, fitness for a particular purpose and non infringement.
/// In no event shall the authors or copyright holders be liable for any claim, damages or other
/// liability, whether in an action of contract, tort or otherwise, arising from, out of or in connection with
/// the software or the use or other dealings in the software.
///
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2026

/// The owners of the MDBX_LOCKING_POSIX2001 mutexes
/// (https://github.com/Mithril-mine/libmdbx-devel/issues/982): the mutex keeps the thread id of its owner, and
/// libmdbx takes it from a dead one (src/osal/posix/osal-ipclock.c). The deaths themselves are the subject of
/// dead-owner.c++ and of the crash units, here are the corners which a death cannot be staged for: a thread id is
/// given to another thread, the lock is of another kind, a live owner is robbed.
///
/// A lock left by a chosen thread is planted as the image of a mutex which that thread holds, so the unit does not
/// know the insides of a mutex.
///
/// `own_id_of_a_dead_owner`: the lock carries the id of the very thread which comes for it, but this thread does not
/// hold it: the id was of a dead one. The lock is taken at once, and a true recursion is still refused. Red when the
/// thread waits for itself, or gets EDEADLK.
///
/// `try_lock_does_not_wait_for_a_close`: the same leftover, but another thread is closing an environment right now, and
/// keeps the lock of the process which the rescuer needs. Red when the try-lock waits until the close ends.
///
/// `id_of_a_dead_owner_is_freed_at_the_open`: the id has come to a thread of a process that opens the database, to the
/// opening one or to another one, at the first attempt or after a failed one with the same handle. Red when the lock
/// survives the open: from then on everybody would take the opener for its live owner.
///
/// `namesake_of_a_dead_owner_is_waited_for`: the id has come to a thread of a process which works with the database
/// already. There is no way to tell it from a live owner, so the lock is waited for until that thread ends, and
/// not a moment longer. Red when the lock is given before that, or is not given after.
///
/// `owner_is_found_among_many`: one of several processes holds the lock, each in its turn. Red when a live owner is
/// not found among them and is robbed, or when a dead one is not replaced.
///
/// `owner_without_its_byte_is_not_robbed`: the process of the live owner has lost its file locks on the lock file, or
/// on the data file, as the classic locks are lost when any descriptor of the file is closed. The byte in the other
/// file still tells that the process is alive. Red when the lock is taken from it.
///
/// `only_one_rescuer_at_a_time`: somebody else is taking a lock from its dead owner, so the lock is not taken until it
/// has finished. Red when there may be two rescuers: one of them could rob the next owner of the lock.
///
/// `opener_waits_for_a_rescuer`: a process opens the database while another one is taking a lock from its dead owner.
/// It has to wait: the rescuer has already looked for the owner among the attached processes, and a thread which has
/// joined them later would be robbed. Red when the open does not wait for the byte of the rescuer.
///
/// `opener_in_a_sandbox_robs_nobody`: a process that is not allowed to ask about threads opens the database while the
/// lock is held by a live owner. Red when the refused question is taken for an answer, and the lock is taken away.
///
/// `robbed_owner_writes_nothing`: the lock is taken from a live owner in the middle of its transaction. This must not
/// happen, but if it does, the commit answers MDBX_PANIC, the environment is out of use after it, and after an abort
/// of the transaction as well, and the database stays as it was. Red when the commit goes through, or when the process
/// is aborted.
///
/// `robbed_transaction_stops_in_any_thread`: the same, but the transaction is served by another thread than the one
/// which has begun it (MDBX_NOSTICKYTHREADS). Red when that thread goes on with writing pages.
///
/// `robbed_owner_keeps_the_steady_point`: the same with MDBX_UTTERLY_NOSYNC, where a transaction that runs out of the
/// reclaimable pages wipes the steady mark from the meta-pages, long before its commit. Red when the robbed one does.
///
/// `robust_region_recovers`: the lock file was made by a build with the robust mutexes (MDBX_LOCKING_POSIX2008 shares
/// its format). Red when the death of an owner makes such a lock, or the environment, unusable.
///
/// `unknown_mutex_is_refused` and `false_capture_is_noticed` force the answer of the check "this thread is the owner"
/// through the probe bus (the site `ipclock_owned`), so they need a build with the probes. With the check which cannot
/// say "no", as for a C library that keeps the owner elsewhere, the environment is not opened, the answer is
/// MDBX_INCOMPATIBLE. A capture that turns out to be false is counted (the site `ipclock_false_capture`) and is not
/// taken for a success. Red when the open goes on, or when the capture is not counted.
///
/// `refused_rescue_is_reported`: the file lock of the rescuer fails (the site `lck_rescue_err`), or it is not released
/// after the rescue (the site `lck_rescue_end_err`). The caller gets the error of the file system, and keeps neither
/// the file lock nor the lock of the database. Red when it gets MDBX_BUSY, as if a live owner held the lock, or a
/// success, or when another process is not able to go on.

#include "mdbx.h++"
#include <gtest/gtest.h>

#include "../../support/check.h++"
#include "../../support/env-guard.h++"
#include "../../support/exit-code.h++"
#include "../../support/fd-guard.h++"
#include "../../support/sigpipe-guard.h++"
#include "../../support/thread-guard.h++"
#include "../test-env.h++"

#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#if defined(__linux__)
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#endif /* Linux */

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace {

const char *const kDb = "posix2001-owner.mdbx";
const char *const kLck = "posix2001-owner.mdbx" MDBX_LOCK_SUFFIX;
/* LCK_RESCUE_BYTE of src/lck.h: the one who takes a lock from a dead owner locks this byte of the lock file. */
constexpr off_t kRescueByte = 0x40000000;

/* Elsewhere the flavor knows nothing about the insides of a mutex, and goes without the check and the recovery. */
#define SKIP_WITHOUT_RECOVERY()                                                                                        \
  do {                                                                                                                 \
    MDBX_TST_FLAVOR_SKIP(MDBX_TST_LOCKING_POSIX2001, "the mutexes of the POSIX-2001 locking are the subject");         \
    if (!mdbx_tst_recovers_dead_owner())                                                                               \
      GTEST_SKIP() << "SKIPPED: the owner of a mutex is not known on this system";                                     \
  } while (0)

/* The C library of the build marks a dead owner by itself, i.e. it is musl: its mutex never carries the id of a dead
 * thread, and is linked to a list of its owner, so it cannot be replaced behind the owner's back. */
#if defined(__linux__) && !defined(__GLIBC__) && !defined(__BIONIC__)
constexpr bool kOwnerIsMarkedByKernel = true;
#else
constexpr bool kOwnerIsMarkedByKernel = false;
#endif
#define SKIP_WITHOUT_ID_OF_THE_DEAD()                                                                                  \
  do {                                                                                                                 \
    if (kOwnerIsMarkedByKernel)                                                                                        \
      GTEST_SKIP() << "SKIPPED: a mutex of this C library never carries the id of a dead thread";                      \
  } while (0)

using lock_image = std::vector<uint8_t>;

/* The attributes of the locks of this flavor. */
void lock_attributes(pthread_mutexattr_t *ma) {
  EXPECT_EQ(pthread_mutexattr_init(ma), 0);
  EXPECT_EQ(pthread_mutexattr_setpshared(ma, PTHREAD_PROCESS_SHARED), 0);
  EXPECT_EQ(pthread_mutexattr_settype(ma, PTHREAD_MUTEX_ERRORCHECK), 0);
}

/* The image of a lock which the calling thread holds. */
lock_image held_by_me() {
  pthread_mutexattr_t ma;
  lock_attributes(&ma);
  pthread_mutex_t mutex;
  EXPECT_EQ(pthread_mutex_init(&mutex, &ma), 0);
  EXPECT_EQ(pthread_mutex_lock(&mutex), 0);
  const uint8_t *const bytes = reinterpret_cast<const uint8_t *>(&mutex);
  const lock_image image(bytes, bytes + sizeof(mutex));
  EXPECT_EQ(pthread_mutex_unlock(&mutex), 0);
  EXPECT_EQ(pthread_mutex_destroy(&mutex), 0);
  EXPECT_EQ(pthread_mutexattr_destroy(&ma), 0);
  return image;
}

/* The probe bus: forces the code of the site while the scope lasts. */
class forced_fault {
  const std::string request_;

public:
  /* the bus is built in and is switched on by the environment, as the CTest entry does */
  static bool available() { return mdbx_tst_probes_active() && mdbx_tst_getenv("MDBX_PROBES"); }
  forced_fault(const char *const site, const int code) : request_(std::string("fault ").append(site)) {
    char reply[256];
    const std::string arm = std::string(request_).append(" ").append(std::to_string(code));
    EXPECT_EQ(mdbx_tst_probe_ctl(arm.c_str(), reply, sizeof(reply)), 0) << reply;
  }
  forced_fault(const forced_fault &) = delete;
  ~forced_fault() {
    char reply[256];
    const std::string disarm = std::string(request_).append(" none");
    EXPECT_EQ(mdbx_tst_probe_ctl(disarm.c_str(), reply, sizeof(reply)), 0) << reply;
  }
};

/* How many times the site of the probe bus has been passed. */
size_t seen(const char *const site) {
  char reply[1024], request[64];
  snprintf(request, sizeof(request), "query %s", site);
  EXPECT_EQ(mdbx_tst_probe_ctl(request, reply, sizeof(reply)), 0) << reply;
  const char *const line = strstr(reply, "site ");
  size_t count = 0;
  /* a site that has not been passed yet has no record */
  return (line && sscanf(line, "site %*s %*u %*u %zu", &count) == 1) ? count : 0;
}

::testing::AssertionResult planted(mdbx::env_managed &env, const bool reader_table, const lock_image &image) {
  const int rc = mdbx_tst_lck_poke_lock_bytes(env.handle(), reader_table, image.data(), image.size());
  return (rc == MDBX_SUCCESS) ? ::testing::AssertionSuccess() : ::testing::AssertionFailure() << mdbx_strerror(rc);
}

/* Without the sticky threads every read transaction takes the lock of the reader table. */
mdbx::env_managed open_db(const bool writemap = false) {
  const mdbx::env::mode mode = writemap ? mdbx::env::mode::write_mapped_io : mdbx::env::mode::write_file_io;
  return mdbx::env_managed(
      kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
      mdbx::operate_parameters().set_mode(mode).lazy_weak_tail().no_sticky_threads().set_max_maps(2), true);
}

/* Puts the calling process into a sandbox where it is not allowed to ask about threads. */
int forbid_tgkill() {
#if defined(__linux__)
  sock_filter code[] = {BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(seccomp_data, nr)),
                        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_tgkill, 0, 1),
                        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | EPERM),
                        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW)};
  const sock_fprog program = {sizeof(code) / sizeof(code[0]), code};
  if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) || prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &program))
    return errno;
  return (syscall(SYS_tgkill, getpid(), getpid(), 0) == -1 && errno == EPERM) ? MDBX_SUCCESS : MDBX_ENOSYS;
#else
  return MDBX_ENOSYS;
#endif /* Linux */
}

int try_write(mdbx::env_managed &env) {
  mdbx::txn_managed txn;
  const int rc = mdbx_tst_rc_of([&] { txn = env.start_write(true); });
  if (txn) {
    EXPECT_NO_THROW(txn.abort());
  }
  return rc;
}

/* A thread which is alive until it is released, with the image of a lock it holds. */
class namesake {
  std::atomic<bool> release_{false};
  std::atomic<bool> ready_{false};
  lock_image image_;
  std::thread thread_;
  mdbx_tst::thread_releaser releaser_;

public:
  namesake()
      : thread_([this] {
          image_ = held_by_me();
          ready_.store(true, std::memory_order_release);
          while (!release_.load(std::memory_order_acquire))
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }),
        releaser_(thread_, release_) {
    while (!ready_.load(std::memory_order_acquire))
      std::this_thread::yield();
  }
  const lock_image &image() const { return image_; }
  void end() { releaser_.release_and_join(); }
};

/* Locks or unlocks the byte of the rescuer for this process. */
bool rescuer_byte(const int lck_fd, const short type) {
  struct flock lock = {};
  lock.l_type = type;
  lock.l_whence = SEEK_SET;
  lock.l_start = kRescueByte;
  lock.l_len = 1;
  return fcntl(lck_fd, F_SETLK, &lock) == 0;
}

/* A forked process that works with the database by the commands of the test, a byte each, and answers with a byte:
 * 'i' and 'I' - sends the image of a lock which its main thread, or another one, holds, 'r' and 'u' - locks and unlocks
 * the byte of the rescuer, 'k' - chooses the classic file locks, 's' - goes into the sandbox,
 * 'f' - fails to open the database with the others and keeps the handle, 'o' - opens it, 'b' - begins a write
 * transaction, 'c' - commits it, 'L' and 'D' - lose the classic locks on the lock file and on the data file. The end
 * of the commands ends the process. */
class companion {
  mdbx_tst::pipes_guard<2> pipes_;
  pid_t pid_ = -1;

  [[noreturn]] static void serve(const int commands, const int answers) {
    alarm(mdbx_tst_scaled_wait_seconds(30)); /* not to outlive a killed test */
    /* a forked child before _exit(): the C calls stay raw, an exception here would not exit with the code */
    MDBX_env *env = nullptr;
    MDBX_txn *txn = nullptr;
    std::unique_ptr<namesake> other;
    int lck = -1;
    char command = 0;
    while (mdbx_tst::xread(commands, &command, 1) == 1) {
      int rc = MDBX_SUCCESS;
      switch (command) {
      case 'i':
      case 'I': {
        if (command == 'I')
          other.reset(new namesake);
        const lock_image image = other ? other->image() : held_by_me();
        rc = (mdbx_tst::xwrite(answers, image.data(), image.size()) == ssize_t(image.size())) ? MDBX_SUCCESS : MDBX_EIO;
        break;
      }
      case 'k':
        rc = mdbx_tst_lck_fcntl_ops_downgrade();
        if (rc == MDBX_NOTFOUND || rc == MDBX_ENOSYS)
          rc = MDBX_SUCCESS /* they are the classic ones already */;
        break;
      case 'r':
        lck = open(kLck, O_RDWR | O_CLOEXEC);
        rc = rescuer_byte(lck, F_WRLCK) ? MDBX_SUCCESS : MDBX_EIO;
        break;
      case 'u':
        rc = rescuer_byte(lck, F_UNLCK) ? MDBX_SUCCESS : MDBX_EIO;
        break;
      case 's':
        rc = forbid_tgkill();
        break;
      case 'L':
      case 'D': {
        const int fd = open((command == 'L') ? kLck : kDb, O_RDWR | O_CLOEXEC);
        rc = (fd >= 0 && close(fd) == 0) ? MDBX_SUCCESS : MDBX_EIO;
        break;
      }
      case 'f':
        rc = mdbx_env_create(&env);
        /* the modes are different, and without MDBX_ACCEDE this is an error, found when the lock file is set up */
        if (rc == MDBX_SUCCESS && mdbx_env_open(env, kDb, MDBX_NOSUBDIR | MDBX_WRITEMAP, 0644) != MDBX_INCOMPATIBLE)
          rc = MDBX_PROBLEM;
        break;
      case 'o':
        rc = env ? MDBX_SUCCESS : mdbx_env_create(&env);
        if (rc == MDBX_SUCCESS)
          rc = mdbx_env_open(env, kDb, MDBX_NOSUBDIR | MDBX_ACCEDE, 0644);
        break;
      case 'b':
        rc = mdbx_txn_begin(env, nullptr, MDBX_TXN_READWRITE, &txn);
        break;
      case 'c':
        rc = mdbx_txn_commit(txn);
        break;
      }
      const char answer = (rc == MDBX_SUCCESS) ? 'y' : 'n';
      if (mdbx_tst::xwrite(answers, &answer, 1) != 1)
        break;
    }
    if (env)
      mdbx_env_close(env);
    _exit(0);
  }

public:
  explicit companion(mdbx::env_managed &inherited) {
    if (!pipes_.make())
      return;
    pid_ = fork();
    if (pid_ == 0) {
      close(pipes_.ends[0][1]);
      close(pipes_.ends[1][0]);
      mdbx_tst_rc_of([&] { inherited.close(); }) /* the inherited (atfork-drowned) handle: free it */;
      serve(pipes_.ends[0][0], pipes_.ends[1][1]);
    }
    mdbx_tst::drop_fd(pipes_.ends[0][0]);
    mdbx_tst::drop_fd(pipes_.ends[1][1]);
  }
  companion(const companion &) = delete;
  ~companion() {
    if (pid_ > 0)
      kill_and_reap();
  }
  bool ready() const { return pid_ > 0; }
  bool does(const char command) { return tell(command) && answered(); }
  bool tell(const char command) { return mdbx_tst::xwrite(pipes_.ends[0][1], &command, 1) == 1; }
  bool answered() {
    char answer = 0;
    return mdbx_tst::xread(pipes_.ends[1][0], &answer, 1) == 1 && answer == 'y';
  }
  bool silent_for(const double seconds) {
    char answer = 0;
    return mdbx_tst::xread_within(pipes_.ends[1][0], &answer, 1, seconds) != 1;
  }
  lock_image image(const char command = 'i') {
    lock_image bytes(sizeof(pthread_mutex_t));
    const bool ok = tell(command) &&
                    mdbx_tst::xread(pipes_.ends[1][0], bytes.data(), bytes.size()) == ssize_t(bytes.size()) &&
                    answered();
    EXPECT_TRUE(ok) << "the companion has not sent its image";
    return bytes;
  }
  void kill_and_reap() {
    int status = 0;
    EXPECT_EQ(kill(pid_, SIGKILL), 0);
    EXPECT_TRUE(mdbx_tst::waited_status(pid_, &status));
    pid_ = -1;
  }
};

} // namespace

TEST(posix2001_owner, own_id_of_a_dead_owner) {
  const env_files_guard files({kDb});
  SKIP_WITHOUT_RECOVERY();
  SKIP_WITHOUT_ID_OF_THE_DEAD();
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
  }
  mdbx::env_managed env = open_db();
  const lock_image mine = held_by_me();

  const size_t before = forced_fault::available() ? seen("ipclock_takeover") : 0;
  ASSERT_TRUE(planted(env, false, mine));
  ASSERT_EQ(try_write(env), MDBX_SUCCESS) << "the try-lock waits for its own thread";
  if (forced_fault::available()) {
    EXPECT_EQ(seen("ipclock_takeover"), before + 1) << "the takeover is not counted";
  }
  ASSERT_TRUE(planted(env, false, mine));
  {
    mdbx::txn_managed txn;
    ASSERT_NO_THROW(txn = env.start_write()) << "the blocking lock takes the leftover for a recursion";
    ASSERT_NO_THROW(txn.commit());
  }
  ASSERT_TRUE(planted(env, true, mine));
  {
    mdbx::txn_managed txn;
    ASSERT_NO_THROW(txn = env.start_read()) << "the lock of the reader table is waited for from its own thread";
    ASSERT_NO_THROW(txn.abort());
  }

  /* the recursion of the same thread is still what it was */
  ASSERT_EQ(mdbx_txn_lock(env.handle(), false), MDBX_SUCCESS);
  EXPECT_EQ(mdbx_txn_lock(env.handle(), true), MDBX_BUSY);
  EXPECT_EQ(mdbx_txn_lock(env.handle(), false), EDEADLK);
  EXPECT_EQ(mdbx_txn_unlock(env.handle()), MDBX_SUCCESS);
  EXPECT_EQ(try_write(env), MDBX_SUCCESS);
}

TEST(posix2001_owner, try_lock_does_not_wait_for_a_close) {
  const env_files_guard files({kDb, "posix2001-owner-other.mdbx"});
  SKIP_WITHOUT_RECOVERY();
  SKIP_WITHOUT_ID_OF_THE_DEAD();
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
  }
  mdbx::env_managed env = open_db();
  mdbx::env_managed another("posix2001-owner-other.mdbx",
                            mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                            mdbx::operate_parameters().write_file_io().lazy_weak_tail(), true);
  ASSERT_TRUE(planted(env, false, held_by_me()));

  /* the close stops at its first file lock, i.e. in the middle of its work under the lock of the process */
  if (mdbx_tst_lck_op_hold_arm() != MDBX_SUCCESS) {
    GTEST_SKIP() << "SKIPPED: the build has no hold of the file locks";
  }
  std::thread closer([&another] { mdbx_tst_rc_of([&another] { another.close(); }); });
  while (mdbx_tst_lck_op_hold_hit() == MDBX_RESULT_FALSE)
    std::this_thread::yield();
  std::atomic<bool> answered{false};
  std::thread releaser([&answered] {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(mdbx_tst_scaled_wait_seconds(2));
    while (!answered.load(std::memory_order_acquire) && std::chrono::steady_clock::now() < deadline)
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    mdbx_tst_lck_op_hold_release();
  });
  EXPECT_EQ(try_write(env), MDBX_BUSY) << "the try-lock has waited for the close of another environment";
  answered.store(true, std::memory_order_release);
  releaser.join();
  closer.join();
  EXPECT_EQ(try_write(env), MDBX_SUCCESS);
}

TEST(posix2001_owner, id_of_a_dead_owner_is_freed_at_the_open) {
  const env_files_guard files({kDb});
  SKIP_WITHOUT_RECOVERY();
  SKIP_WITHOUT_ID_OF_THE_DEAD();
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
  }
  const sigpipe_guard sigpipe;
  ASSERT_TRUE(sigpipe.armed) << "sigaction(SIGPIPE) failed, errno " << errno;
  mdbx::env_managed env = open_db();
  for (const unsigned leg : {0u, 1u, 2u, 3u}) {
    const bool again = (leg & 1) != 0, by_another_thread = (leg & 2) != 0;
    SCOPED_TRACE(std::string(again ? "the second" : "the first")
                     .append(" attempt to open, the id is of ")
                     .append(by_another_thread ? "another thread" : "the opening thread"));
    companion opener(env);
    ASSERT_TRUE(opener.ready());
    ASSERT_TRUE(!again || opener.does('f')) << "the open has not failed as it should";

    const lock_image leftover = opener.image(by_another_thread ? 'I' : 'i');
    ASSERT_TRUE(planted(env, false, leftover) && planted(env, true, leftover));
    ASSERT_TRUE(opener.does('o')) << "the namesake of the dead owner has not opened the database";
    ASSERT_EQ(try_write(env), MDBX_SUCCESS) << "the lock has survived the open of the process with the id of its owner";
    mdbx::txn_managed reader;
    EXPECT_NO_THROW(reader = env.start_read());
  }
}

TEST(posix2001_owner, namesake_of_a_dead_owner_is_waited_for) {
  const env_files_guard files({kDb});
  SKIP_WITHOUT_RECOVERY();
  SKIP_WITHOUT_ID_OF_THE_DEAD();
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
  }
  mdbx::env_managed env = open_db();
  namesake thread;
  ASSERT_TRUE(planted(env, false, thread.image()));
  for (unsigned i = 0; i < 50; ++i) {
    ASSERT_EQ(try_write(env), MDBX_BUSY) << "the lock is taken from a live thread, attempt " << i;
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  thread.end();
  /* the kernel forgets a thread a little later than it is joined */
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(mdbx_tst_scaled_wait_seconds(3));
  int rc;
  do
    rc = try_write(env);
  while (rc == MDBX_BUSY && std::chrono::steady_clock::now() < deadline);
  EXPECT_EQ(rc, MDBX_SUCCESS) << "the thread has ended, but its lock is still waited for";
}

TEST(posix2001_owner, owner_is_found_among_many) {
  const env_files_guard files({kDb});
  SKIP_WITHOUT_RECOVERY();
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
  }
  const sigpipe_guard sigpipe;
  ASSERT_TRUE(sigpipe.armed) << "sigaction(SIGPIPE) failed, errno " << errno;
  mdbx::env_managed env = open_db();
  std::vector<std::unique_ptr<companion>> many;
  for (unsigned i = 0; i < 7; ++i) {
    many.emplace_back(new companion(env));
    ASSERT_TRUE(many.back()->ready() && many.back()->does('o')) << "companion " << i;
  }
  for (unsigned round = 0; round < 2; ++round)
    for (size_t i = 0; i < many.size(); ++i) {
      SCOPED_TRACE("round " + std::to_string(round) + ", the owner is " + std::to_string(i));
      ASSERT_TRUE(many[i]->does('b'));
      for (unsigned attempt = 0; attempt < 3; ++attempt)
        ASSERT_EQ(try_write(env), MDBX_BUSY) << "the live owner is robbed";
      ASSERT_TRUE(many[i]->does('c'));
      ASSERT_EQ(try_write(env), MDBX_SUCCESS);
    }
  /* from the middle to the edges: the dead are not the first and not the last ones of the attached */
  while (!many.empty()) {
    const auto middle = many.begin() + std::ptrdiff_t(many.size() / 2);
    ASSERT_TRUE((*middle)->does('b'));
    (*middle)->kill_and_reap();
    ASSERT_EQ(try_write(env), MDBX_SUCCESS) << "the dead owner is not replaced, left " << many.size() - 1;
    many.erase(middle);
  }
}

TEST(posix2001_owner, owner_without_its_byte_is_not_robbed) {
  const env_files_guard files({kDb});
  SKIP_WITHOUT_RECOVERY();
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
  }
  const sigpipe_guard sigpipe;
  ASSERT_TRUE(sigpipe.armed) << "sigaction(SIGPIPE) failed, errno " << errno;
  mdbx::env_managed env = open_db();
  for (const char lost : {'L', 'D'}) {
    SCOPED_TRACE((lost == 'L') ? "the locks of the lock file are lost" : "the locks of the data file are lost");
    companion owner(env);
    ASSERT_TRUE(owner.ready() && owner.does('k') && owner.does('o') && owner.does('b'));
    ASSERT_TRUE(owner.does(lost));
    for (unsigned attempt = 0; attempt < 3; ++attempt)
      ASSERT_EQ(try_write(env), MDBX_BUSY) << "the live owner is robbed";
    ASSERT_TRUE(owner.does('c')) << "the owner has lost its lock";
    ASSERT_EQ(try_write(env), MDBX_SUCCESS);
  }
}

TEST(posix2001_owner, only_one_rescuer_at_a_time) {
  const env_files_guard files({kDb});
  SKIP_WITHOUT_RECOVERY();
  SKIP_WITHOUT_ID_OF_THE_DEAD();
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
  }
  const sigpipe_guard sigpipe;
  ASSERT_TRUE(sigpipe.armed) << "sigaction(SIGPIPE) failed, errno " << errno;
  mdbx::env_managed env = open_db();
  companion rescuer(env);
  ASSERT_TRUE(rescuer.ready() && rescuer.does('r'));
  ASSERT_TRUE(planted(env, false, held_by_me()));
  for (unsigned attempt = 0; attempt < 3; ++attempt)
    ASSERT_EQ(try_write(env), MDBX_BUSY) << "two rescuers at once";
  ASSERT_TRUE(rescuer.does('u'));
  EXPECT_EQ(try_write(env), MDBX_SUCCESS) << "the lock of the dead owner is not taken";
}

TEST(posix2001_owner, opener_waits_for_a_rescuer) {
  const env_files_guard files({kDb});
  SKIP_WITHOUT_RECOVERY();
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
  }
  const sigpipe_guard sigpipe;
  ASSERT_TRUE(sigpipe.armed) << "sigaction(SIGPIPE) failed, errno " << errno;
  mdbx::env_managed env = open_db();
  companion rescuer(env), opener(env);
  ASSERT_TRUE(rescuer.ready() && opener.ready());

  ASSERT_TRUE(rescuer.does('r'));
  ASSERT_TRUE(opener.tell('o'));
  ASSERT_TRUE(opener.silent_for(0.05)) << "the process has joined in the middle of a takeover";
  ASSERT_TRUE(rescuer.does('u'));
  EXPECT_TRUE(opener.answered()) << "the takeover is over, but the database is not opened";
}

TEST(posix2001_owner, opener_in_a_sandbox_robs_nobody) {
  const env_files_guard files({kDb});
  SKIP_WITHOUT_RECOVERY();
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
  }
  const sigpipe_guard sigpipe;
  ASSERT_TRUE(sigpipe.armed) << "sigaction(SIGPIPE) failed, errno " << errno;
  mdbx::env_managed env = open_db();
  companion opener(env);
  ASSERT_TRUE(opener.ready());
  if (!opener.does('s')) {
    GTEST_SKIP() << "SKIPPED: there are no system call filters here";
  }
  /* the raw C calls: MDBX_PANIC is a fatal exception of the C++ API which ends the process */
  MDBX_txn *txn = nullptr;
  ASSERT_EQ(mdbx_txn_begin(env.handle(), nullptr, MDBX_TXN_READWRITE, &txn), MDBX_SUCCESS);
  MDBX_dbi dbi = 0;
  EXPECT_EQ(mdbx_dbi_open(txn, "map", MDBX_CREATE, &dbi), MDBX_SUCCESS);
  EXPECT_TRUE(opener.does('o'));
  EXPECT_EQ(mdbx_txn_commit(txn), MDBX_SUCCESS) << "the live owner is robbed by the opener";
  EXPECT_TRUE(opener.does('b') && opener.does('c'));
}

TEST(posix2001_owner, robbed_owner_writes_nothing) {
  const env_files_guard files({kDb});
  SKIP_WITHOUT_RECOVERY();
  SKIP_WITHOUT_ID_OF_THE_DEAD();
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
  }
  for (const unsigned leg : {0u, 1u, 2u, 3u}) {
    const bool writemap = (leg & 1) != 0, abort = (leg & 2) != 0;
    SCOPED_TRACE(std::string(writemap ? "write_mapped_io" : "write_file_io").append(abort ? ", abort" : ", commit"));
    {
      mdbx::env_managed env = open_db(writemap);
      mdbx::txn_managed baseline = env.start_write();
      const mdbx::map_handle map = baseline.create_map("map");
      baseline.upsert(map, "key", "the first");
      ASSERT_NO_THROW(baseline.commit());

      /* the raw C calls: the commit answers MDBX_PANIC, a fatal exception of the C++ API which ends the process */
      MDBX_txn *txn = nullptr;
      ASSERT_EQ(mdbx_txn_begin(env.handle(), nullptr, MDBX_TXN_READWRITE, &txn), MDBX_SUCCESS);
      const mdbx::slice key("key"), value("the second");
      MDBX_val k = key, v = value;
      ASSERT_EQ(mdbx_put(txn, map.dbi, &k, &v, MDBX_UPSERT), MDBX_SUCCESS);
      namesake thief;
      ASSERT_TRUE(planted(env, false, thief.image()));
      if (abort)
        EXPECT_EQ(mdbx_txn_abort(txn), MDBX_SUCCESS);
      else
        EXPECT_EQ(mdbx_txn_commit(txn), MDBX_PANIC) << "the lock is lost, but the commit has not noticed it";
      EXPECT_EQ(mdbx_txn_begin(env.handle(), nullptr, MDBX_TXN_READWRITE, &txn), MDBX_PANIC);
      EXPECT_NO_THROW(env.close());
    }
    mdbx::env_managed env = open_db(writemap);
    mdbx::txn_managed txn = env.start_read();
    EXPECT_EQ(txn.get(txn.open_map("map"), "key"), mdbx::slice("the first"))
        << "the robbed owner has spoiled the database";
  }
}

TEST(posix2001_owner, robbed_transaction_stops_in_any_thread) {
  const env_files_guard files({kDb});
  SKIP_WITHOUT_RECOVERY();
  SKIP_WITHOUT_ID_OF_THE_DEAD();
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
  }
  const sigpipe_guard sigpipe;
  ASSERT_TRUE(sigpipe.armed) << "sigaction(SIGPIPE) failed, errno " << errno;
  mdbx::env_managed env = open_db();
  companion thief(env);
  ASSERT_TRUE(thief.ready());
  const lock_image image = thief.image();
  /* the transaction writes far more pages than it may keep in memory, i.e. a part of them before the commit */
  ASSERT_EQ(mdbx_env_set_option(env.handle(), MDBX_opt_txn_dp_limit, 128), MDBX_SUCCESS);
  for (const bool robbed : {false, true}) {
    SCOPED_TRACE(robbed ? "the lock is taken away" : "the lock is held");
    MDBX_txn *txn = nullptr;
    ASSERT_EQ(mdbx_txn_begin(env.handle(), nullptr, MDBX_TXN_READWRITE, &txn), MDBX_SUCCESS);
    MDBX_dbi dbi = 0;
    EXPECT_EQ(mdbx_dbi_open(txn, "map", MDBX_CREATE, &dbi), MDBX_SUCCESS);
    if (robbed) {
      EXPECT_TRUE(planted(env, false, image));
    }
    int rc = MDBX_SUCCESS;
    std::thread([&] {
      const std::string big(3000, 'x');
      for (uint32_t i = 0; i < 1000 && rc == MDBX_SUCCESS; ++i) {
        MDBX_val key = {&i, sizeof(i)}, value = {const_cast<char *>(big.data()), big.size()};
        rc = mdbx_put(txn, dbi, &key, &value, MDBX_UPSERT);
      }
    }).join();
    EXPECT_EQ(rc, robbed ? MDBX_PANIC : MDBX_SUCCESS);
    EXPECT_EQ(mdbx_txn_abort(txn), robbed ? MDBX_PANIC : MDBX_SUCCESS);
  }
}

TEST(posix2001_owner, robbed_owner_keeps_the_steady_point) {
  const env_files_guard files({kDb});
  SKIP_WITHOUT_RECOVERY();
  SKIP_WITHOUT_ID_OF_THE_DEAD();
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
  }
  mdbx::env_managed env(
      kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
      mdbx::operate_parameters().set_mode(mdbx::env::mode::write_file_io).whole_fragile().no_sticky_threads(), false);
  const auto overwrite = [](MDBX_txn *const txn, const char filler) {
    const std::string big(1000, filler);
    int rc = MDBX_SUCCESS;
    for (uint32_t i = 0; i < 100 && rc == MDBX_SUCCESS; ++i) {
      MDBX_val key = {&i, sizeof(i)}, value = {const_cast<char *>(big.data()), big.size()};
      rc = mdbx_put(txn, 1 /* the main table */, &key, &value, MDBX_UPSERT);
    }
    return rc;
  };
  /* the pages retired by the second transaction are not reclaimable while the steady point after the first one stands
   */
  MDBX_txn *txn = nullptr;
  for (unsigned i = 0; i < 2; ++i) {
    ASSERT_EQ(mdbx_txn_begin(env.handle(), nullptr, MDBX_TXN_READWRITE, &txn), MDBX_SUCCESS);
    MDBX_dbi dbi = 0;
    EXPECT_EQ(mdbx_dbi_open(txn, nullptr, MDBX_CREATE, &dbi), MDBX_SUCCESS);
    EXPECT_EQ(overwrite(txn, char('a' + i)), MDBX_SUCCESS);
    ASSERT_EQ(mdbx_txn_commit(txn), MDBX_SUCCESS);
    if (i == 0) {
      ASSERT_NO_THROW(env.sync_to_disk());
    }
  }
  ASSERT_EQ(mdbx_txn_begin(env.handle(), nullptr, MDBX_TXN_READWRITE, &txn), MDBX_SUCCESS);
  namesake thief;
  EXPECT_TRUE(planted(env, false, thief.image()));
  EXPECT_EQ(overwrite(txn, 'z'), MDBX_PANIC) << "the robbed owner has changed the meta-pages";
  EXPECT_EQ(mdbx_txn_abort(txn), MDBX_PANIC);
}

TEST(posix2001_owner, unknown_mutex_is_refused) {
  const env_files_guard files({kDb});
  SKIP_WITHOUT_RECOVERY();
  if (!forced_fault::available()) {
    GTEST_SKIP() << "SKIPPED: the probe bus is not active";
  }
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
  }
  {
    const forced_fault always("ipclock_owned", 1);
    mdbx::env_managed env;
    EXPECT_EQ(mdbx_tst_rc_of([&] { env = open_db(); }), MDBX_INCOMPATIBLE);
  }
  mdbx::env_managed env = open_db();
  EXPECT_EQ(try_write(env), MDBX_SUCCESS);
}

TEST(posix2001_owner, false_capture_is_noticed) {
  const env_files_guard files({kDb});
  SKIP_WITHOUT_RECOVERY();
  SKIP_WITHOUT_ID_OF_THE_DEAD();
  if (!forced_fault::available()) {
    GTEST_SKIP() << "SKIPPED: the probe bus is not active";
  }
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
  }
  mdbx::env_managed env = open_db();
  ASSERT_EQ(try_write(env), MDBX_SUCCESS);
  const size_t before = seen("ipclock_false_capture");
  mdbx::txn_managed txn;
  {
    const forced_fault never("ipclock_owned", -1);
    /* nobody else holds the lock in fact, so it is got after the doubt */
    ASSERT_NO_THROW(txn = env.start_write());
  }
  EXPECT_EQ(seen("ipclock_false_capture"), before + 1);
  ASSERT_NO_THROW(txn.commit());
  EXPECT_EQ(try_write(env), MDBX_SUCCESS);
}

TEST(posix2001_owner, refused_rescue_is_reported) {
  const env_files_guard files({kDb});
  SKIP_WITHOUT_RECOVERY();
  SKIP_WITHOUT_ID_OF_THE_DEAD();
  if (!forced_fault::available()) {
    GTEST_SKIP() << "SKIPPED: the probe bus is not active";
  }
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
  }
  for (const bool dont_wait : {true, false}) {
    SCOPED_TRACE(dont_wait ? "the try-lock" : "the blocking lock");
    for (const char *const site : {"lck_rescue_err", "lck_rescue_end_err"}) {
      SCOPED_TRACE(site);
      mdbx::env_managed env = open_db();
      companion other(env);
      ASSERT_TRUE(other.ready() && other.does('o'));
      ASSERT_TRUE(planted(env, false, held_by_me()));
      const forced_fault refusal(site, ENOLCK);
      MDBX_txn *txn = nullptr;
      ASSERT_EQ(mdbx_txn_begin(env.handle(), nullptr, dont_wait ? MDBX_TXN_TRY : MDBX_TXN_READWRITE, &txn), ENOLCK);
      EXPECT_TRUE(other.does('r')) << "the byte of the rescuer is left locked";
      EXPECT_TRUE(other.does('u'));
      if (strcmp(site, "lck_rescue_end_err") == 0) {
        EXPECT_TRUE(other.does('b') && other.does('c')) << "the lock is taken from the dead owner, but is not released";
      }
    }
  }
}

TEST(posix2001_owner, robust_region_recovers) {
  const env_files_guard files({kDb});
  SKIP_WITHOUT_RECOVERY();
#if !defined(__linux__) || defined(__BIONIC__)
  GTEST_SKIP() << "SKIPPED: the C library may have no robust mutexes";
#else
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
  }
  const sigpipe_guard sigpipe;
  ASSERT_TRUE(sigpipe.armed) << "sigaction(SIGPIPE) failed, errno " << errno;
  mdbx::env_managed env = open_db();

  pthread_mutexattr_t ma;
  lock_attributes(&ma);
  ASSERT_EQ(pthread_mutexattr_setrobust(&ma, PTHREAD_MUTEX_ROBUST), 0);
  ASSERT_EQ(pthread_mutexattr_setprotocol(&ma, PTHREAD_PRIO_INHERIT), 0);
  pthread_mutex_t mutex;
  ASSERT_EQ(pthread_mutex_init(&mutex, &ma), 0);
  const uint8_t *const bytes = reinterpret_cast<const uint8_t *>(&mutex);
  ASSERT_TRUE(planted(env, false, lock_image(bytes, bytes + sizeof(mutex))));
  EXPECT_EQ(pthread_mutex_destroy(&mutex), 0);
  EXPECT_EQ(pthread_mutexattr_destroy(&ma), 0);

  for (const bool dont_wait : {true, false}) {
    SCOPED_TRACE(dont_wait ? "the try-lock" : "the blocking lock");
    companion victim(env);
    ASSERT_TRUE(victim.ready() && victim.does('o') && victim.does('b'));
    EXPECT_EQ(try_write(env), MDBX_BUSY);
    victim.kill_and_reap();
    /* the first acquisition recovers the lock, the second one proves that it is a usual one again */
    for (unsigned i = 0; i < 2; ++i) {
      mdbx::txn_managed txn;
      ASSERT_NO_THROW(txn = env.start_write(dont_wait)) << "acquisition " << i;
      ASSERT_NO_THROW(txn.commit());
    }
  }
#endif /* the robust mutexes */
}
