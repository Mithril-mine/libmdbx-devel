/// \copyright Copyright (c) 2015-2026 Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru>. All Rights Reserved.
///
/// Part of the libmdbx test suite and its supporting infrastructure, which is licensed under the non-free
/// Test Suite Proprietary License: the full license text is in the `tests/LICENCE` file of this repository.
/// The Apache-2.0 license that governs the libmdbx library sources does NOT apply to this file.
///
/// The software is provided "AS IS", without warranty of any kind, express or implied, including but not
/// limited to the warranties of merchantability, fitness for a particular purpose and non infringement.
/// In no event shall the authors or copyright holders be liable for any claim, damages or other liability,
/// whether in an action of contract, tort or otherwise, arising from, out of or in connection with the
/// software or the use or other dealings in the software.
///
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2015-2026

#include "test.h++"

class testcase_copy : public testcase {
  const std::string copy_pathname;
  void copy_db(const bool with_compaction);

public:
  testcase_copy(const actor_config &config, const mdbx_pid_t pid)
      : testcase(config, pid), copy_pathname(config.params.pathname_db + "-copy") {
    assert(!config.params.pathname_db.empty());
  }
  bool run() override;
};
REGISTER_TESTCASE(copy);

void testcase_copy::copy_db(const bool with_compaction) {
  int err;
  assert(!copy_pathname.empty());
  const bool overwrite = flipcoin();
  if (!overwrite) {
    err = mdbx_env_delete(copy_pathname.c_str(), MDBX_ENV_JUST_DELETE);
    if (err != MDBX_SUCCESS && err != MDBX_RESULT_TRUE)
      failure_perror("mdbx_env_delete()", err);
  }

  if (flipcoin()) {
    const MDBX_copy_flags_t copy_flags =
        (with_compaction ? MDBX_CP_COMPACT : MDBX_CP_DEFAULTS) | (overwrite ? MDBX_CP_OVERWRITE : MDBX_CP_DEFAULTS);
    err = mdbx_env_copy(db_guard.get(), copy_pathname.c_str(), copy_flags);
    if (unlikely(err != MDBX_SUCCESS) && !(!overwrite && err == MDBX_EEXIST)) {
      log_error("mdbx_env_copy(%s, flags=0x%X, with_compaction=%s, overwrite=%s), err %d\n", copy_pathname.c_str(),
                copy_flags, with_compaction ? "true" : "false", overwrite ? "true" : "false", err);
      failure_perror(with_compaction ? "mdbx_env_copy(MDBX_CP_COMPACT)" : "mdbx_env_copy(MDBX_CP_ASIS)", err);
    } else {
      log_verbose("mdbx_env_copy(%s, flags=0x%X, with_compaction=%s, overwrite=%s), err %d\n", copy_pathname.c_str(),
                  copy_flags, with_compaction ? "true" : "false", overwrite ? "true" : "false", err);
    }
  } else {
    for (unsigned loop = 0;; ++loop) {
      const bool ro = mode_readonly() || flipcoin();
      const bool throttle = ro && flipcoin();
      const bool dynsize = flipcoin();
      const bool flush = flipcoin();
      const bool enable_renew = flipcoin();
      const MDBX_copy_flags_t copy_flags =
          (with_compaction ? MDBX_CP_COMPACT : MDBX_CP_DEFAULTS) |
          (dynsize ? MDBX_CP_FORCE_DYNAMIC_SIZE : MDBX_CP_DEFAULTS) |
          (throttle ? MDBX_CP_THROTTLE_MVCC : MDBX_CP_DEFAULTS) | (flush ? MDBX_CP_DEFAULTS : MDBX_CP_DONT_FLUSH) |
          (enable_renew ? MDBX_CP_RENEW_TXN : MDBX_CP_DEFAULTS) | (overwrite ? MDBX_CP_OVERWRITE : MDBX_CP_DEFAULTS);
      txn_begin(ro);
      err = mdbx_txn_copy2pathname(txn_guard.get(), copy_pathname.c_str(), copy_flags);
      txn_end(err != MDBX_SUCCESS || flipcoin());

      bool fail = true;
      switch (err) {
      case MDBX_SUCCESS:
        return;
      case MDBX_OUSTED:
        fail = !throttle;
        break;
      case MDBX_MVCC_RETARDED:
        fail = enable_renew;
        break;
      case MDBX_EINVAL:
        fail = ro || (copy_flags & (MDBX_CP_THROTTLE_MVCC | MDBX_CP_RENEW_TXN)) == 0;
        break;
      case MDBX_EEXIST:
        /* The destination already exists and overwrite was not requested —
         * acceptable, matching the single-shot branch above. */
        fail = false;
        break;
      }

      if (fail) {
        log_error("mdbx_txn_copy2pathname(%s, flags=0x%X), loop %u, err %d\n", copy_pathname.c_str(), copy_flags, loop,
                  err);
        failure_perror(
            with_compaction ? "mdbx_txn_copy2pathname(MDBX_CP_COMPACT)" : "mdbx_txn_copy2pathname(MDBX_CP_ASIS)", err);
      }
      log_verbose("mdbx_txn_copy2pathname(%s, flags=0x%X), loop %u, err %d\n", copy_pathname.c_str(), copy_flags, loop,
                  err);
    }
  }
}

bool testcase_copy::run() {
  jitter_delay();
  db_open();
  assert(!txn_guard);
  const bool order = flipcoin();
  jitter_delay();
  if (osal_termination_requested()) {
    /* The failfast drain: mdbx_txn_copy2pathname() is linear in the database
     * size and has no internal boundary, so a copy of a large table would
     * outlive the killall's window with the env open
     * (issue https://github.com/Mithril-mine/libmdbx-devel/issues/693);
     * verifying nothing, the actor just unwinds through the RAII close. */
    log_notice("copy: pass skipped, termination requested");
    return false;
  }
  copy_db(order);
  jitter_delay();
  if (osal_termination_requested()) {
    log_notice("copy: second pass skipped, termination requested");
    return false;
  }
  copy_db(!order);
  return true;
}
