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

/* REGRESSION PIN (registered as the probe-ctl-self-deadlock-gh0960 ctest
 * entry) of issue https://github.com/Mithril-mine/libmdbx-devel/issues/960.
 *
 * The probe-bus lazy activation copied the MDBX_PROBE_CTL directory with
 * osal_strdup() while holding mprobe_reg_lock: on the Windows CRT-free leg
 * osal_strdup() is a fallback function calling osal_malloc(), which under
 * MDBX_PROBES redirects to mprobe_alloc() -> mprobe_is_active() ->
 * mprobe_lazy_init() -> mprobe_lock() - a single-threaded self-deadlock at
 * the process's first allocation. The fix copies the directory through the
 * probe-bus's own raw allocator (the osal.h "probe-bus allocation
 * interception" block), as the registry's osal_calloc_raw() already did.
 *
 * Plain-C on purpose: the CRT-free cells (MDBX_WITHOUT_MSVC_CRT) cannot
 * build C++ at all, and they are exactly the legs where the deadlock lived.
 * The ctest registration exports MDBX_PROBES=1 and MDBX_PROBE_CTL=<this
 * unit's binary directory>, so the first library allocation below runs the
 * lazy activation with a non-empty ctl directory. On the unfixed CRT-free
 * code the process spins forever and the ctest TIMEOUT kills it - the red
 * leg of the proof lives in the win-gate CRT-free cells (the POSIX and the
 * Windows-CRT legs are immune: their osal_strdup() is a macro of
 * strdup/_strdup, so no runtime red is reachable elsewhere). Everywhere the
 * unit pins that the ctl directory is consumed (mdbx_tst_probe_ipc_active(),
 * the testing-API introspection guarding against a vacuous green when the
 * export is lost) and the bus keeps answering around ordinary allocations.
 */

#include "mdbx.h"
#include <stdio.h>
#include <string.h>

int main(void) {
  if (mdbx_tst_probes_active() != 1) {
    /* A builds-without-probes cannot run the scenario at all; the probes
     * cells carry the coverage (tests/AGENTS.md, "Coverage honesty"). */
    printf("SKIPPED: probe-ctl-self-deadlock-gh0960: the probe-bus is not compiled in\n");
    return 0;
  }

  /* The first library allocation under the active probe redirect:
   * mdbx_env_create() -> osal_calloc() -> mprobe_calloc() -> mprobe_is_active()
   * -> mprobe_lazy_init(), which consumes the non-empty MDBX_PROBE_CTL here.
   * On the unfixed CRT-free code this is a hang point. */
  MDBX_env *env;
  int rc = mdbx_env_create(&env);
  if (rc != MDBX_SUCCESS) {
    fprintf(stderr, "FAIL: mdbx_env_create -> %d (%s)\n", rc, mdbx_strerror(rc));
    return 1;
  }

  char reply[256];
  rc = mdbx_tst_probe_ctl("sync", reply, sizeof(reply));
  if (rc != 0 || strcmp(reply, "ok\n") != 0) {
    fprintf(stderr, "FAIL: probe ctl \"sync\" -> rc=%d reply=\"%.64s\" (expected \"ok\\n\")\n", rc, reply);
    mdbx_env_close(env);
    return 1;
  }

  if (mdbx_tst_probe_ipc_active() != 1) {
    fprintf(stderr, "FAIL: the file-IPC leg is off - MDBX_PROBE_CTL was not consumed "
                    "(is the variable exported to the unit's environment?)\n");
    mdbx_env_close(env);
    return 1;
  }

  mdbx_env_close(env);
  printf("OK: the ctl directory consumed, the bus answers around ordinary allocations\n");
  return 0;
}
