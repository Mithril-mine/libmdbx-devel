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

registry *registry::instance() {
  static std::unique_ptr<registry> singleton;
  if (!singleton)
    singleton.reset(new registry());
  return singleton.get();
}

bool registry::add(const record *item) {
  auto const singleton = instance();
  assert(singleton->name2id.count(std::string(item->name)) == 0);
  assert(singleton->id2record.count(item->id) == 0);
  if (singleton->name2id.count(std::string(item->name)) + singleton->id2record.count(item->id) == 0) {
    singleton->name2id[std::string(item->name)] = item;
    singleton->id2record[item->id] = item;
    return true;
  }
  return false;
}

testcase *registry::create_actor(const actor_config &config, const mdbx_pid_t pid) {
  return instance()->id2record.at(config.testcase)->constructor(config, pid);
}

bool registry::review_actor_params(const actor_testcase id, actor_params &params, const unsigned space_id) {
  return instance()->id2record.at(id)->review_params(params, space_id);
}

//-----------------------------------------------------------------------------

void configure_actor(unsigned &last_space_id, const actor_testcase testcase, const char *space_id_cstr,
                     actor_params params) {
  unsigned wait4id = 0;
  if (params.waitfor_nops) {
    for (auto i = global::actors.rbegin(); i != global::actors.rend(); ++i) {
      if (i->is_waitable(params.waitfor_nops)) {
        if (i->signal_nops && i->signal_nops != params.waitfor_nops)
          failure("Previous waitable actor (id=%u) already linked on %u-ops\n", i->actor_id, i->signal_nops);
        wait4id = i->actor_id;
        i->signal_nops = params.waitfor_nops;
        break;
      }
    }
    if (!wait4id)
      failure("No previous waitable actor for %u-ops\n", params.waitfor_nops);
  }

  unsigned long space_id = 0;
  if (!space_id_cstr || strcmp(space_id_cstr, "auto") == 0)
    space_id = last_space_id + 1;
  else {
    char *end = nullptr;
    errno = 0;
    space_id = strtoul(space_id_cstr, &end, 0);
    if (errno)
      failure_perror("Expects an integer value for space-id\n", errno);
    if (end && *end)
      failure("The '%s' is unexpected for space-id\n", end);
  }

  if (space_id > ACTOR_ID_MAX)
    failure("Invalid space-id %lu\n", space_id);

  /* serial_mask(width) + base переполняется при 64-битном serial-пространстве,
   * поэтому добавка base не помещается в него и размерная арифметика молча
   * теряет ее - отказываемся громко. */
  if (params.keygen.base && params.keygen.width == 64)
    failure("The --keygen.base %" PRIu64 " doesn't fit into the serial space of the width 64, "
            "reduce --keygen.width\n",
            params.keygen.base);

  if (!registry::review_actor_params(testcase, params, unsigned(space_id)))
    failure("Actor config-review failed for space-id %lu\n", space_id);

  last_space_id = unsigned(space_id);
  log_trace("configure_actor: space %lu for %s", space_id, testcase2str(testcase));
  /* The per-space seed derivation must land in the STORED actor config:
   * params is a by-value copy and actor_config copies it again, so the
   * diversification goes before the actor is emplaced. The actor applies
   * the carried seed at its start, in execute_thunk()'s prng_seed(). */
  /* @anchor: cases-per-space-seed-derive */
  params.prng_seed += unsigned(bleach64(space_id));
  global::actors.emplace_back(actor_config(testcase, params, unsigned(space_id), wait4id));
  global::databases.insert(params.pathname_db);
}

void testcase_setup(const char *casename, const actor_params &params, unsigned &last_space_id) {
  if (strcmp(casename, "basic") == 0) {
    log_notice(">>> testcase_setup(%s)", casename);
    configure_actor(last_space_id, ac_nested, nullptr, params);
    configure_actor(last_space_id, ac_hill, nullptr, params);
    configure_actor(last_space_id, ac_ttl, nullptr, params);
    configure_actor(last_space_id, ac_copy, nullptr, params);
    configure_actor(last_space_id, ac_append, nullptr, params);
    configure_actor(last_space_id, ac_jitter, nullptr, params);
    configure_actor(last_space_id, ac_try, nullptr, params);
    configure_actor(last_space_id, ac_jitter, nullptr, params);
    configure_actor(last_space_id, ac_try, nullptr, params);
#if !defined(_WIN32) && !defined(_WIN64)
    /* The POSIX-2001 flavor's process-shared ERRORCHECK mutexes are not
     * robust: a dead owner is never recovered (the recovery protocol is
     * issue https://github.com/Mithril-mine/libmdbx-devel/issues/982). The
     * fork actors call mdbx_env_resurrect_after_fork() mid-run - a full
     * env_close(true) + env_open() cycle - which re-runs lck_init_flavor()
     * and so may re-initialize a mutex a sibling still holds (the
     * uniqueness window, the inventory of issue
     * https://github.com/Mithril-mine/libmdbx-devel/issues/986, problems
     * 3 and 4). Until that recovery protocol exists the fork actors are
     * banned for this flavor: they are the only element that re-runs the
     * opener's initialization during a live run. The CLI --fork.reader and
     * --fork.writer options are refused at their parse site
     * (tests/framework/main.c++) under the same ban (a parse-time failure(),
     * not the scenario's skip-with-notice). The POSIX-1988 semaphore
     * flavor shares the no-recovery property but is outside the inventoried
     * class of issue https://github.com/Mithril-mine/libmdbx-devel/issues/986
     * - deliberately left alone here. */
    /* @anchor: cases-basic-fork-actors-nonrobust-flavor-ban */
    if (mdbx_tst_config_locking_scheme() == MDBX_TST_LOCKING_POSIX2001)
      log_notice("fork actors are banned for the POSIX-2001 locking flavor "
                 "(issue https://github.com/Mithril-mine/libmdbx-devel/issues/986)");
    else {
      configure_actor(last_space_id, ac_forkread, nullptr, params);
      configure_actor(last_space_id, ac_forkwrite, nullptr, params);
    }
#endif /* Windows */
    log_notice("<<< testcase_setup(%s): done", casename);
  } else {
    failure("unknown testcase `%s`", casename);
  }
}

void keycase_setup(const char *casename, actor_params &params) {
  if (strcmp(casename, "random") == 0 || strcmp(casename, "prng") == 0) {
    log_notice(">>> keycase_setup(%s)", casename);
    params.keygen.keycase = kc_random;
    // TODO
    log_notice("<<< keycase_setup(%s): done", casename);
  } else if (strcmp(casename, "dashes") == 0 || strcmp(casename, "aside") == 0) {
    log_notice(">>> keycase_setup(%s)", casename);
    params.keygen.keycase = kc_dashes;
    // TODO
    log_notice("<<< keycase_setup(%s): done", casename);
  } else if (strcmp(casename, "custom") == 0) {
    log_notice("=== keycase_setup(%s): skip", casename);
    params.keygen.keycase = kc_custom;
  } else {
    failure("unknown keycase `%s`", casename);
  }
}

/* TODO */
