// > dist-cutoff-begin
#pragma once
#include "decl-cursor.h++"
#include "decl-env.h++"
#include "decl-txn.h++"
namespace mdbx {
// < dist-cutoff-end

MDBX_CXX11_CONSTEXPR env::env(MDBX_env *ptr) noexcept : handle_(ptr) {}

inline env &env::operator=(env &&other) noexcept {
  if (this != &other) {
    handle_ = other.handle_;
    other.handle_ = nullptr;
  }
  return *this;
}

inline env::env(env &&other) noexcept : handle_(other.handle_) { other.handle_ = nullptr; }

inline env::~env() noexcept {
#if (defined(MDBX_CHECKING) && MDBX_CHECKING > 0) || (defined(MDBX_DEBUG) && MDBX_DEBUG > 0)
  handle_ = reinterpret_cast<MDBX_env *>(uintptr_t(0xDeadBeef));
#endif
}

MDBX_CXX14_CONSTEXPR
env::geometry &env::geometry::make_fixed(intptr_t size) noexcept {
  size_lower = size_now = size_upper = size;
  growth_step = shrink_threshold = 0;
  return *this;
}

MDBX_CXX14_CONSTEXPR
env::geometry &env::geometry::make_dynamic(intptr_t lower, intptr_t upper) noexcept {
  size_now = size_lower = lower;
  size_upper = upper;
  growth_step = shrink_threshold = default_value;
  return *this;
}

MDBX_CXX14_CONSTEXPR
env::geometry &env::geometry::set_size_lower(intptr_t size) noexcept {
  size_lower = size;
  return *this;
}

MDBX_CXX14_CONSTEXPR
env::geometry &env::geometry::set_size_now(intptr_t size) noexcept {
  size_now = size;
  return *this;
}

MDBX_CXX14_CONSTEXPR
env::geometry &env::geometry::set_size_upper(intptr_t size) noexcept {
  size_upper = size;
  return *this;
}

MDBX_CXX14_CONSTEXPR
env::geometry &env::geometry::set_growth_step(intptr_t step) noexcept {
  growth_step = step;
  return *this;
}

MDBX_CXX14_CONSTEXPR
env::geometry &env::geometry::set_shrink_threshold(intptr_t threshold) noexcept {
  shrink_threshold = threshold;
  return *this;
}

MDBX_CXX14_CONSTEXPR
env::geometry &env::geometry::set_pagesize(intptr_t size) noexcept {
  pagesize = size;
  return *this;
}

inline env::reclaiming_options env::operate_parameters::reclaiming_from_flags(MDBX_env_flags_t flags) noexcept {
  return reclaiming_options(flags);
}

inline env::operate_options env::operate_parameters::options_from_flags(MDBX_env_flags_t flags) noexcept {
  return operate_options(flags);
}

MDBX_CXX14_CONSTEXPR
env_managed::create_parameters &env_managed::create_parameters::set_geometry(const env::geometry &value) noexcept {
  geometry = value;
  return *this;
}

MDBX_CXX14_CONSTEXPR
env_managed::create_parameters &env_managed::create_parameters::set_file_mode_bits(mdbx_mode_t value) noexcept {
  file_mode_bits = value;
  return *this;
}

MDBX_CXX14_CONSTEXPR
env_managed::create_parameters &env_managed::create_parameters::set_use_subdirectory(bool value) noexcept {
  use_subdirectory = value;
  return *this;
}

MDBX_CXX14_CONSTEXPR
env::operate_parameters &env::operate_parameters::set_max_maps(unsigned value) noexcept {
  max_maps = value;
  return *this;
}

MDBX_CXX14_CONSTEXPR
env::operate_parameters &env::operate_parameters::set_max_readers(unsigned value) noexcept {
  max_readers = value;
  return *this;
}

MDBX_CXX14_CONSTEXPR
env::operate_parameters &env::operate_parameters::set_mode(env::mode value) noexcept {
  mode = value;
  return *this;
}

MDBX_CXX14_CONSTEXPR
env::operate_parameters &env::operate_parameters::set_durability(env::durability value) noexcept {
  durability = value;
  return *this;
}

MDBX_CXX14_CONSTEXPR
env::operate_parameters &env::operate_parameters::set_reclaiming(const env::reclaiming_options &value) noexcept {
  reclaiming = value;
  return *this;
}

MDBX_CXX14_CONSTEXPR
env::operate_parameters &env::operate_parameters::set_options(const env::operate_options &value) noexcept {
  options = value;
  return *this;
}

MDBX_CXX14_CONSTEXPR
env::operate_parameters &env::operate_parameters::readonly() noexcept {
  mode = env::mode::readonly;
  return *this;
}

MDBX_CXX14_CONSTEXPR
env::operate_parameters &env::operate_parameters::write_file_io() noexcept {
  mode = env::mode::write_file_io;
  return *this;
}

MDBX_CXX14_CONSTEXPR
env::operate_parameters &env::operate_parameters::write_mapped_io() noexcept {
  mode = env::mode::write_mapped_io;
  return *this;
}

MDBX_CXX14_CONSTEXPR
env::operate_parameters &env::operate_parameters::robust_synchronous() noexcept {
  durability = env::durability::robust_synchronous;
  return *this;
}

MDBX_CXX14_CONSTEXPR
env::operate_parameters &env::operate_parameters::half_synchronous_weak_last() noexcept {
  durability = env::durability::half_synchronous_weak_last;
  return *this;
}

MDBX_CXX14_CONSTEXPR
env::operate_parameters &env::operate_parameters::lazy_weak_tail() noexcept {
  durability = env::durability::lazy_weak_tail;
  return *this;
}

MDBX_CXX14_CONSTEXPR
env::operate_parameters &env::operate_parameters::whole_fragile() noexcept {
  durability = env::durability::whole_fragile;
  return *this;
}

MDBX_CXX14_CONSTEXPR
env::operate_parameters &env::operate_parameters::nested_transactions(bool value) noexcept {
  options.nested_transactions = value;
  return *this;
}

MDBX_CXX14_CONSTEXPR
env::operate_parameters &env::operate_parameters::lifo(bool value) noexcept {
  reclaiming.lifo = value;
  return *this;
}

MDBX_CXX14_CONSTEXPR
env::operate_parameters &env::operate_parameters::no_sticky_threads(bool value) noexcept {
  options.no_sticky_threads = value;
  return *this;
}

MDBX_CXX14_CONSTEXPR
env::operate_parameters &env::operate_parameters::exclusive(bool value) noexcept {
  options.exclusive = value;
  return *this;
}

MDBX_CXX14_CONSTEXPR
env::operate_parameters &env::operate_parameters::disable_readahead(bool value) noexcept {
  options.disable_readahead = value;
  return *this;
}

MDBX_CXX14_CONSTEXPR
env::operate_parameters &env::operate_parameters::disable_clear_memory(bool value) noexcept {
  options.disable_clear_memory = value;
  return *this;
}

MDBX_CXX14_CONSTEXPR
env::operate_parameters &env::operate_parameters::enable_validation(bool value) noexcept {
  options.enable_validation = value;
  return *this;
}

MDBX_CXX14_CONSTEXPR
env::operate_parameters env::operate_parameters::read_only() noexcept {
  operate_parameters op;
  op.set_mode(env::mode::readonly);
  return op;
}

MDBX_CXX14_CONSTEXPR
env::operate_parameters env::operate_parameters::safe_write() noexcept {
  operate_parameters op;
  op.write_mapped_io().robust_synchronous();
  return op;
}

MDBX_CXX14_CONSTEXPR
env::operate_parameters env::operate_parameters::lazy_write() noexcept {
  operate_parameters op;
  op.write_mapped_io().lazy_weak_tail();
  return op;
}

MDBX_CXX14_CONSTEXPR
env::operate_parameters env::operate_parameters::fragile_write() noexcept {
  operate_parameters op;
  op.write_mapped_io().whole_fragile();
  return op;
}

MDBX_CXX14_CONSTEXPR
env::reclaiming_options &env::reclaiming_options::set_lifo(bool value) noexcept {
  lifo = value;
  return *this;
}

MDBX_CXX14_CONSTEXPR
env::operate_options &env::operate_options::set_no_sticky_threads(bool value) noexcept {
  no_sticky_threads = value;
  return *this;
}

MDBX_CXX14_CONSTEXPR
env::operate_options &env::operate_options::set_nested_transactions(bool value) noexcept {
  nested_transactions = value;
  return *this;
}

MDBX_CXX14_CONSTEXPR
env::operate_options &env::operate_options::set_exclusive(bool value) noexcept {
  exclusive = value;
  return *this;
}

MDBX_CXX14_CONSTEXPR
env::operate_options &env::operate_options::set_disable_readahead(bool value) noexcept {
  disable_readahead = value;
  return *this;
}

MDBX_CXX14_CONSTEXPR
env::operate_options &env::operate_options::set_disable_clear_memory(bool value) noexcept {
  disable_clear_memory = value;
  return *this;
}

MDBX_CXX14_CONSTEXPR
env::operate_options &env::operate_options::set_enable_validation(bool value) noexcept {
  enable_validation = value;
  return *this;
}

inline size_t env::limits::pagesize_min() noexcept { return MDBX_MIN_PAGESIZE; }

inline size_t env::limits::pagesize_max() noexcept { return MDBX_MAX_PAGESIZE; }

inline size_t env::limits::dbsize_min(intptr_t pagesize) {
  const intptr_t result = mdbx_limits_dbsize_min(pagesize);
  if (result < 0)
    MDBX_CXX20_UNLIKELY error::throw_exception(MDBX_EINVAL);
  return static_cast<size_t>(result);
}

inline size_t env::limits::dbsize_max(intptr_t pagesize) {
  const intptr_t result = mdbx_limits_dbsize_max(pagesize);
  if (result < 0)
    MDBX_CXX20_UNLIKELY error::throw_exception(MDBX_EINVAL);
  return static_cast<size_t>(result);
}

inline size_t env::limits::key_min(MDBX_db_flags_t flags) noexcept { return (flags & MDBX_INTEGERKEY) ? 4 : 0; }

inline size_t env::limits::key_min(key_mode mode) noexcept { return key_min(MDBX_db_flags_t(mode)); }

inline size_t env::limits::key_max(intptr_t pagesize, MDBX_db_flags_t flags) {
  const intptr_t result = mdbx_limits_keysize_max(pagesize, flags);
  if (result < 0)
    MDBX_CXX20_UNLIKELY error::throw_exception(MDBX_EINVAL);
  return static_cast<size_t>(result);
}

inline size_t env::limits::key_max(intptr_t pagesize, key_mode mode) {
  return key_max(pagesize, MDBX_db_flags_t(mode));
}

inline size_t env::limits::key_max(const env &env, MDBX_db_flags_t flags) {
  const intptr_t result = mdbx_env_get_maxkeysize_ex(env, flags);
  if (result < 0)
    MDBX_CXX20_UNLIKELY error::throw_exception(MDBX_EINVAL);
  return static_cast<size_t>(result);
}

inline size_t env::limits::key_max(const env &env, key_mode mode) { return key_max(env, MDBX_db_flags_t(mode)); }

inline size_t env::limits::value_min(MDBX_db_flags_t flags) noexcept { return (flags & MDBX_INTEGERDUP) ? 4 : 0; }

inline size_t env::limits::value_min(value_mode mode) noexcept { return value_min(MDBX_db_flags_t(mode)); }

inline size_t env::limits::value_max(intptr_t pagesize, MDBX_db_flags_t flags) {
  const intptr_t result = mdbx_limits_valsize_max(pagesize, flags);
  if (result < 0)
    MDBX_CXX20_UNLIKELY error::throw_exception(MDBX_EINVAL);
  return static_cast<size_t>(result);
}

inline size_t env::limits::value_max(intptr_t pagesize, value_mode mode) {
  return value_max(pagesize, MDBX_db_flags_t(mode));
}

inline size_t env::limits::value_max(const env &env, MDBX_db_flags_t flags) {
  const intptr_t result = mdbx_env_get_maxvalsize_ex(env, flags);
  if (result < 0)
    MDBX_CXX20_UNLIKELY error::throw_exception(MDBX_EINVAL);
  return static_cast<size_t>(result);
}

inline size_t env::limits::value_max(const env &env, value_mode mode) { return value_max(env, MDBX_db_flags_t(mode)); }

inline size_t env::limits::pairsize4page_max(intptr_t pagesize, MDBX_db_flags_t flags) {
  const intptr_t result = mdbx_limits_pairsize4page_max(pagesize, flags);
  if (result < 0)
    MDBX_CXX20_UNLIKELY error::throw_exception(MDBX_EINVAL);
  return static_cast<size_t>(result);
}

inline size_t env::limits::pairsize4page_max(intptr_t pagesize, value_mode mode) {
  return pairsize4page_max(pagesize, MDBX_db_flags_t(mode));
}

inline size_t env::limits::pairsize4page_max(const env &env, MDBX_db_flags_t flags) {
  const intptr_t result = mdbx_env_get_pairsize4page_max(env, flags);
  if (result < 0)
    MDBX_CXX20_UNLIKELY error::throw_exception(MDBX_EINVAL);
  return static_cast<size_t>(result);
}

inline size_t env::limits::pairsize4page_max(const env &env, value_mode mode) {
  return pairsize4page_max(env, MDBX_db_flags_t(mode));
}

inline size_t env::limits::valsize4page_max(intptr_t pagesize, MDBX_db_flags_t flags) {
  const intptr_t result = mdbx_limits_valsize4page_max(pagesize, flags);
  if (result < 0)
    MDBX_CXX20_UNLIKELY error::throw_exception(MDBX_EINVAL);
  return static_cast<size_t>(result);
}

inline size_t env::limits::valsize4page_max(intptr_t pagesize, value_mode mode) {
  return valsize4page_max(pagesize, MDBX_db_flags_t(mode));
}

inline size_t env::limits::valsize4page_max(const env &env, MDBX_db_flags_t flags) {
  const intptr_t result = mdbx_env_get_valsize4page_max(env, flags);
  if (result < 0)
    MDBX_CXX20_UNLIKELY error::throw_exception(MDBX_EINVAL);
  return static_cast<size_t>(result);
}

inline size_t env::limits::valsize4page_max(const env &env, value_mode mode) {
  return valsize4page_max(env, MDBX_db_flags_t(mode));
}

inline size_t env::limits::transaction_size_max(intptr_t pagesize) {
  const intptr_t result = mdbx_limits_txnsize_max(pagesize);
  if (result < 0)
    MDBX_CXX20_UNLIKELY error::throw_exception(MDBX_EINVAL);
  return static_cast<size_t>(result);
}

inline size_t env::limits::max_map_handles(void) { return MDBX_MAX_DBI; }

inline env::operate_parameters env::get_operation_parameters() const {
  const auto flags = get_flags();
  return operate_parameters(max_maps(), max_readers(), operate_parameters::mode_from_flags(flags),
                            operate_parameters::durability_from_flags(flags),
                            operate_parameters::reclaiming_from_flags(flags),
                            operate_parameters::options_from_flags(flags));
}

inline env::mode env::get_mode() const { return operate_parameters::mode_from_flags(get_flags()); }

inline env::durability env::get_durability() const {
  return env::operate_parameters::durability_from_flags(get_flags());
}

inline env::reclaiming_options env::get_reclaiming() const {
  return env::operate_parameters::reclaiming_from_flags(get_flags());
}

inline env::operate_options env::get_options() const {
  return env::operate_parameters::options_from_flags(get_flags());
}

inline env::stat env::get_stat() const {
  env::stat r;
  error::success_or_throw(::mdbx_env_stat_ex(handle_, nullptr, &r, sizeof(r)));
  return r;
}

inline env::stat env::get_stat(const txn &txn) const {
  env::stat r;
  error::success_or_throw(::mdbx_env_stat_ex(handle_, txn, &r, sizeof(r)));
  return r;
}

inline env::info env::get_info() const {
  env::info r;
  error::success_or_throw(::mdbx_env_info_ex(handle_, nullptr, &r, sizeof(r)));
  return r;
}

inline env::info env::get_info(const txn &txn) const {
  env::info r;
  error::success_or_throw(::mdbx_env_info_ex(handle_, txn, &r, sizeof(r)));
  return r;
}

inline filehandle env::get_filehandle() const {
  filehandle fd;
  error::success_or_throw(::mdbx_env_get_fd(handle_, &fd));
  return fd;
}

inline MDBX_env_flags_t env::get_flags() const {
  unsigned bits = 0;
  error::success_or_throw(::mdbx_env_get_flags(handle_, &bits));
  return MDBX_env_flags_t(bits);
}

inline unsigned env::max_readers() const {
  unsigned r;
  error::success_or_throw(::mdbx_env_get_maxreaders(handle_, &r));
  return r;
}

inline unsigned env::max_maps() const {
  unsigned r;
  error::success_or_throw(::mdbx_env_get_maxdbs(handle_, &r));
  return r;
}

inline void *env::get_context() const noexcept { return mdbx_env_get_userctx(handle_); }

inline env &env::set_context(void *ptr) {
  error::success_or_throw(::mdbx_env_set_userctx(handle_, ptr));
  return *this;
}

inline env &env::set_sync_threshold(size_t bytes) {
  error::success_or_throw(::mdbx_env_set_syncbytes(handle_, bytes));
  return *this;
}

inline size_t env::sync_threshold() const {
  size_t bytes;
  error::success_or_throw(::mdbx_env_get_syncbytes(handle_, &bytes));
  return bytes;
}

inline env &env::set_sync_period__seconds_16dot16(unsigned seconds_16dot16) {
  error::success_or_throw(::mdbx_env_set_syncperiod(handle_, seconds_16dot16));
  return *this;
}

inline unsigned env::sync_period__seconds_16dot16() const {
  unsigned seconds_16dot16;
  error::success_or_throw(::mdbx_env_get_syncperiod(handle_, &seconds_16dot16));
  return seconds_16dot16;
}

inline env &env::set_sync_period__seconds_double(double seconds) {
  if (MDBX_UNLIKELY(!(seconds >= 0 && seconds * 65536 <= double(UINT_MAX))))
    MDBX_CXX20_UNLIKELY error::throw_exception(MDBX_EINVAL);
  return set_sync_period__seconds_16dot16(unsigned(seconds * 65536));
}

inline double env::sync_period__seconds_double() const { return sync_period__seconds_16dot16() / 65536.0; }

#if __cplusplus >= 201103L
inline env &env::set_sync_period(const duration &period) { return set_sync_period__seconds_16dot16(period.count()); }

inline duration env::sync_period() const { return duration(sync_period__seconds_16dot16()); }
#endif

inline env &env::set_extra_option(enum env::extra_runtime_option option, uint64_t value) {
  error::success_or_throw(::mdbx_env_set_option(handle_, ::MDBX_option_t(option), value));
  return *this;
}

inline uint64_t env::extra_option(enum env::extra_runtime_option option) const {
  uint64_t value;
  error::success_or_throw(::mdbx_env_get_option(handle_, ::MDBX_option_t(option), &value));
  return value;
}

inline env &env::alter_flags(MDBX_env_flags_t flags, bool on_off) {
  error::success_or_throw(::mdbx_env_set_flags(handle_, flags, on_off));
  return *this;
}

inline env &env::set_geometry(const geometry &geo) {
  error::success_or_throw(::mdbx_env_set_geometry(handle_, geo.size_lower, geo.size_now, geo.size_upper,
                                                  geo.growth_step, geo.shrink_threshold, geo.pagesize));
  return *this;
}

inline bool env::sync_to_disk(bool force, bool nonblock) {
  const int err = ::mdbx_env_sync_ex(handle_, force, nonblock);
  switch (err) {
  case MDBX_SUCCESS /* flush done */:
  case MDBX_RESULT_TRUE /* no data pending for flush to disk */:
    return true;
  case MDBX_BUSY /* the environment is used by other thread */:
    return false;
  default:
    MDBX_CXX20_UNLIKELY error::throw_exception(err);
  }
}

inline void env::close_map(const map_handle &handle) { error::success_or_throw(::mdbx_dbi_close(*this, handle.dbi)); }

MDBX_CXX11_CONSTEXPR
env::reader_info::reader_info(int slot, mdbx_pid_t pid, mdbx_tid_t tid, mdbx_thread_t thread, uint64_t txnid,
                              uint64_t lag, size_t used, size_t retained) noexcept
    : slot(slot), pid(pid), tid(tid), thread(thread), transaction_id(txnid), transaction_lag(lag), bytes_used(used),
      bytes_retained(retained) {}

template <typename VISITOR> inline int env::enumerate_readers(VISITOR &visitor) {
  struct reader_visitor_thunk : public exception_thunk {
    VISITOR &visitor_;
    static int cb(void *ctx, int number, int slot, mdbx_pid_t pid, mdbx_tid_t tid, mdbx_thread_t thread, uint64_t txnid,
                  uint64_t lag, size_t used, size_t retained) noexcept {
      reader_visitor_thunk *thunk = static_cast<reader_visitor_thunk *>(ctx);
      assert(thunk->is_clean());
      try {
        const reader_info info(slot, pid, tid, thread, txnid, lag, used, retained);
        return loop_control(thunk->visitor_(info, number));
      } catch (... /* capture any exception to rethrow it over C code */) {
        thunk->capture();
        return loop_control::exit_loop;
      }
    }
    MDBX_CXX11_CONSTEXPR reader_visitor_thunk(VISITOR &visitor) noexcept : visitor_(visitor) {}
  };
  reader_visitor_thunk thunk(visitor);
  const auto rc = ::mdbx_reader_list(*this, thunk.cb, &thunk);
  thunk.rethrow_captured();
  return rc;
}

inline unsigned env::check_readers() {
  int dead_count;
  error::throw_on_failure(::mdbx_reader_check(*this, &dead_count));
  MDBX_INLINE_API_ASSERT(dead_count >= 0);
  return static_cast<unsigned>(dead_count);
}

/** Zeroed set of check callbacks for a "silent" integrity check. */
static const MDBX_chk_callbacks_t silent_chk_callbacks = {};

inline MDBX_chk_context_t &env::chk(MDBX_chk_context_t &ctx, const MDBX_chk_callbacks_t *cb, MDBX_chk_flags_t flags,
                                    MDBX_chk_severity_t verbosity, unsigned timeout_seconds_16dot16) const {
  if (!cb)
    cb = &silent_chk_callbacks;
  const int err = ::mdbx_env_chk(handle_, cb, &ctx, flags, verbosity, timeout_seconds_16dot16);
  /* MDBX_PROBLEM with counted problems is a check result reported in `ctx`, not a failure of the check itself */
  if (err != MDBX_SUCCESS && !(err == MDBX_PROBLEM && ctx.result.total_problems))
    error::throw_exception(err);
  return ctx;
}

inline env::sysraminfo env::get_sysraminfo() {
  sysraminfo result;
  error::success_or_throw(::mdbx_get_sysraminfo(&result.page_size, &result.total_pages, &result.avail_pages));
  return result;
}

inline env::info env::get_preopen_snapinfo(const ::std::string &pathname, MDBX_preopen_flags mode) {
  return get_preopen_snapinfo(pathname.c_str(), mode);
}

inline env::info env::get_preopen_snapinfo(const char *pathname, MDBX_preopen_flags mode) {
  env::info result;
  error::success_or_throw(::mdbx_preopen_snapinfo_ex(pathname, mode, &result, sizeof(result)));
  return result;
}

#ifdef MDBX_STD_FILESYSTEM_PATH
inline env::info env::get_preopen_snapinfo(const MDBX_STD_FILESYSTEM_PATH &pathname, MDBX_preopen_flags mode) {
  return get_preopen_snapinfo(pathname.native().c_str(), mode);
}
#endif /* MDBX_STD_FILESYSTEM_PATH */

#if defined(_WIN32) || defined(_WIN64)
inline env::info env::get_preopen_snapinfo(const ::std::wstring &pathname, MDBX_preopen_flags mode) {
  return get_preopen_snapinfo(pathname.c_str(), mode);
}

inline env::info env::get_preopen_snapinfo(const wchar_t *pathname, MDBX_preopen_flags mode) {
  env::info result;
  error::success_or_throw(::mdbx_preopen_snapinfo_exW(pathname, mode, &result, sizeof(result)));
  return result;
}
#endif /* Windows */

inline bool env::thread_register() { return !error::boolean_or_throw(::mdbx_thread_register(handle_)); }

inline bool env::thread_unregister() { return !error::boolean_or_throw(::mdbx_thread_unregister(handle_)); }

inline int env::warmup(MDBX_warmup_flags_t flags, unsigned timeout_seconds_16dot16, const MDBX_txn *txn) const {
  return ::mdbx_env_warmup(handle_, txn, flags, timeout_seconds_16dot16);
}

#if !defined(_WIN32) && !defined(_WIN64)
inline void env::resurrect_after_fork() { error::success_or_throw(::mdbx_env_resurrect_after_fork(handle_)); }
#endif /* !Windows */

inline void env::turn_for_recovery(unsigned target_meta) {
  error::success_or_throw(::mdbx_env_turn_for_recovery(handle_, target_meta));
}

inline env &env::set_HandleSlowReaders(MDBX_hsr_func cb) {
  error::success_or_throw(::mdbx_env_set_hsr(handle_, cb));
  return *this;
}

inline MDBX_hsr_func env::get_HandleSlowReaders() const noexcept { return ::mdbx_env_get_hsr(handle_); }

inline txn_managed env::start_read() const {
  ::MDBX_txn *ptr;
  error::success_or_throw(::mdbx_txn_begin(handle_, nullptr, MDBX_TXN_RDONLY, &ptr));
  MDBX_INLINE_API_ASSERT(ptr != nullptr);
  return txn_managed(ptr);
}

inline txn_managed env::prepare_read() const {
  ::MDBX_txn *ptr;
  error::success_or_throw(::mdbx_txn_begin(handle_, nullptr, MDBX_TXN_RDONLY_PREPARE, &ptr));
  MDBX_INLINE_API_ASSERT(ptr != nullptr);
  return txn_managed(ptr);
}

inline txn_managed env::start_write(bool dont_wait) {
  ::MDBX_txn *ptr;
  error::success_or_throw(
      ::mdbx_txn_begin(handle_, nullptr, dont_wait ? MDBX_TXN_READWRITE | MDBX_TXN_TRY : MDBX_TXN_READWRITE, &ptr));
  MDBX_INLINE_API_ASSERT(ptr != nullptr || dont_wait);
  return txn_managed(ptr);
}

inline txn_managed env::start_write(txn &parent) {
  ::MDBX_txn *ptr;
  error::success_or_throw(::mdbx_txn_begin(handle_, parent, MDBX_TXN_READWRITE, &ptr));
  MDBX_INLINE_API_ASSERT(ptr != nullptr);
  return txn_managed(ptr);
}

inline txn_managed env::try_start_write() {
  ::MDBX_txn *ptr;
  const int err = ::mdbx_txn_begin(handle_, nullptr, MDBX_TXN_READWRITE | MDBX_TXN_TRY, &ptr);
  if (err == MDBX_BUSY)
    return txn_managed();
  error::success_or_throw(err);
  return txn_managed(ptr);
}

inline bool env::txn_lock(bool dont_wait) {
  const int err = ::mdbx_txn_lock(handle_, dont_wait);
  switch (err) {
  case MDBX_SUCCESS:
    MDBX_CXX20_LIKELY return true;
  case MDBX_BUSY:
    return false;
  default:
    MDBX_CXX20_UNLIKELY error::throw_exception(err);
  }
}

inline void env::txn_unlock() { error::success_or_throw(::mdbx_txn_unlock(handle_)); }

template <typename VISITOR>
inline env::defrag_result env::defrag(VISITOR &visitor, size_t defrag_atleast, size_t time_atleast_dot16,
                                      size_t defrag_enough, size_t time_limit_dot16, intptr_t acceptable_backlash,
                                      intptr_t preferred_batch) {
  struct defrag_thunk : public exception_thunk {
    VISITOR &visitor_;
    static int cb(void *ctx, const MDBX_defrag_result_t *progress) noexcept {
      defrag_thunk *thunk = static_cast<defrag_thunk *>(ctx);
      if (MDBX_UNLIKELY(!thunk->is_clean()))
        /* the C side notifies once more (final milestone) after the visitor has thrown */
        return static_cast<int>(defrag_control::abort);
      try {
        return static_cast<int>(thunk->visitor_(*progress));
      } catch (... /* capture any exception to rethrow it over C code */) {
        thunk->capture();
        return static_cast<int>(defrag_control::abort);
      }
    }
    MDBX_CXX11_CONSTEXPR defrag_thunk(VISITOR &visitor) noexcept : visitor_(visitor) {}
  };
  defrag_thunk thunk(visitor);
  defrag_result result;
  const int rc = ::mdbx_env_defrag(handle_, defrag_atleast, time_atleast_dot16, defrag_enough, time_limit_dot16,
                                   acceptable_backlash, preferred_batch, thunk.cb, &thunk, &result);
  thunk.rethrow_captured();
  if (rc != MDBX_SUCCESS && rc != MDBX_RESULT_TRUE && rc != MDBX_LAGGARD_READER)
    error::success_or_throw(rc);
  return result;
}

inline env::defrag_result env::defrag(size_t defrag_atleast, size_t time_atleast_dot16, size_t defrag_enough,
                                      size_t time_limit_dot16, intptr_t acceptable_backlash, intptr_t preferred_batch) {
  struct noop_visitor {
    defrag_control operator()(const defrag_result &) { return defrag_control::proceed; }
  } visitor;
  return defrag(visitor, defrag_atleast, time_atleast_dot16, defrag_enough, time_limit_dot16, acceptable_backlash,
                preferred_batch);
}

// > dist-cutoff-begin
} // namespace mdbx
// < dist-cutoff-end
