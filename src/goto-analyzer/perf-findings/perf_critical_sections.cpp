/*******************************************************************\

Module: Performance findings: critical-section census

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings: critical-section census (see
/// perf_critical_sections.h)

#include "perf_critical_sections.h"

#include <util/arith_tools.h>
#include <util/expr_util.h>
#include <util/message.h>
#include <util/namespace.h>
#include <util/pointer_expr.h>
#include <util/prefix.h>
#include <util/simplify_expr.h>
#include <util/std_expr.h>
#include <util/std_types.h>
#include <util/suffix.h>
#include <util/symbol.h>

#include <goto-programs/goto_model.h>

#include <analyses/lock_primitives.h>
#include <analyses/natural_loops.h>
#include <bound-analysis/loop_bounds.h>
#include <langapi/language_util.h>

#include "perf_cache_tests.h"
#include "perf_library.h"
#include "perf_util.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <list>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <tuple>

namespace
{
using targett = goto_programt::const_targett;
using target_sett = std::set<targett, goto_programt::target_less_than>;

/// Kinds of expensive work in a critical section.
enum class workt
{
  /// The thread may block: sleep, poll, blocking network calls, a wait on a
  /// condition variable of another lock, a join.
  SLEEP,
  /// Input/output.
  IO,
  /// Submission of asynchronous I/O (the kernel's submit_bio, bh_submit,
  /// io_submit): the region does not wait for it, but a lock handed to the
  /// I/O (lock_operationt::HAND_OFF) stays held until it completes.
  IO_SUBMIT,
  /// A call into code of the caller's choosing: a function pointer that is
  /// a parameter (or read through one), a callback registered in a global,
  /// or a library function that calls such callbacks (g_signal_emit).
  CALLBACK,
  /// Other system calls.
  SYSCALL,
  /// A function of the C library that takes a lock of its own (random,
  /// localtime, setenv, dlopen, ...).
  LIBC_LOCK,
  /// Heap allocation or release.
  ALLOCATION,
  /// A copy or fill whose size is not a constant (memcpy, memset, ...).
  COPY,
  /// A string or array traversal (strlen, strcmp, ...).
  TRAVERSAL,
  /// The acquisition of another lock whose waiters sleep (a mutex, a
  /// semaphore): the region may block on that lock's holders.
  LOCK_WAIT
};

const char *as_string(workt work)
{
  switch(work)
  {
  case workt::SLEEP:
    return "sleep";
  case workt::IO:
    return "io";
  case workt::IO_SUBMIT:
    return "io-submit";
  case workt::CALLBACK:
    return "callback";
  case workt::SYSCALL:
    return "syscall";
  case workt::LIBC_LOCK:
    return "libc-lock";
  case workt::ALLOCATION:
    return "allocation";
  case workt::COPY:
    return "copy";
  case workt::TRAVERSAL:
    return "traversal";
  case workt::LOCK_WAIT:
    return "lock-wait";
  }
  UNREACHABLE;
}

/// The weight of each kind of work in the score.
double weight(workt work)
{
  switch(work)
  {
  case workt::SLEEP:
    return 5;
  case workt::IO:
    return 4;
  case workt::IO_SUBMIT:
    return 4;
  case workt::CALLBACK:
    return 2;
  case workt::SYSCALL:
    return 3;
  case workt::LIBC_LOCK:
    return 2;
  case workt::ALLOCATION:
    return 2;
  case workt::COPY:
    return 2;
  case workt::TRAVERSAL:
    return 0.5;
  case workt::LOCK_WAIT:
    return 1;
  }
  UNREACHABLE;
}

/// \return true if \p work makes a region a C1a finding (expensive work
///   under a lock)
bool is_c1a(workt work)
{
  return work != workt::TRAVERSAL && work != workt::LOCK_WAIT;
}

/// \return true if \p work blocks the thread (for regions of locks whose
///   holders must not sleep: spin locks, RCU read-side sections)
bool is_blocking(workt work)
{
  return work == workt::SLEEP || work == workt::LOCK_WAIT;
}

/// The kinds of work of library functions that perf_library.cpp does not
/// describe as input/output or allocation.
const std::map<irep_idt, std::set<workt>> &work_table()
{
  // (names separated by spaces, by kinds of work)
  static const std::pair<std::set<workt>, const char *> lists[] = {
    {{workt::SLEEP},
     "sleep usleep nanosleep clock_nanosleep pause sigsuspend sigwait "
     "sigwaitinfo sigtimedwait poll ppoll select pselect epoll_wait "
     "epoll_pwait epoll_pwait2 accept accept4 waitpid wait wait3 wait4 "
     "waitid pthread_join pthread_barrier_wait thrd_join thrd_sleep "
     "g_usleep g_thread_join g_main_context_iteration g_main_loop_run "
     "flock lockf system pclose msgrcv mq_receive uv_run apr_sleep "
     "pg_usleep WaitLatch msleep ssleep schedule schedule_timeout "
     "wait_for_completion wait_on_buffer __wait_on_buffer synchronize_rcu "
     // the Linux kernel's sleeping calls (also all functions of its .sched
     // section, see library_work)
     "msleep_interruptible usleep_range_state io_schedule "
     "io_schedule_timeout schedule_timeout_interruptible "
     "schedule_timeout_killable schedule_timeout_uninterruptible "
     "schedule_hrtimeout schedule_hrtimeout_range schedule_preempt_disabled "
     "wait_for_completion_interruptible wait_for_completion_killable "
     "wait_for_completion_timeout wait_for_completion_interruptible_timeout "
     "wait_for_completion_killable_timeout wait_for_completion_state "
     "synchronize_rcu_expedited synchronize_srcu synchronize_srcu_expedited "
     "synchronize_rcu_tasks rcu_barrier srcu_barrier flush_work __flush_work "
     "flush_delayed_work __flush_workqueue drain_workqueue cancel_work_sync "
     "cancel_delayed_work_sync destroy_workqueue kthread_stop kthread_park "
     "out_of_line_wait_on_bit out_of_line_wait_on_bit_lock "
     "out_of_line_wait_on_bit_timeout __wait_on_bit __wait_on_bit_lock "
     "folio_wait_bit folio_wait_bit_killable folio_wait_writeback "
     "folio_wait_writeback_killable folio_wait_stable wait_on_page_writeback "
     "jbd2_log_wait_commit jbd2_journal_force_commit "
     "jbd2_journal_force_commit_nested jbd2_complete_transaction yield"},
    {{workt::SLEEP, workt::IO},
     "connect recv recvfrom recvmsg send sendto sendmsg getaddrinfo "
     "getnameinfo gethostbyname gethostbyname_r gethostbyaddr popen fsync "
     "fdatasync sync syncfs msync sync_file_range submit_bh ll_rw_block "
     "bh_read sync_dirty_buffer submit_bio_wait "
     // libraries' network and blocking I/O calls
     "curl_easy_perform curl_multi_perform curl_multi_poll curl_multi_wait "
     "PQexec PQexecParams PQexecPrepared PQprepare PQdescribePrepared "
     "PQgetResult PQconnectdb PQconnectdbParams PQsetdbLogin PQfinish "
     "PQreset PQping PQpingParams PQcancel mysql_real_connect mysql_query "
     "mysql_real_query mysql_store_result mysql_ping redisCommand "
     "redisConnect redisGetReply ldap_search_s ldap_search_ext_s "
     "ldap_simple_bind_s ldap_sasl_bind_s res_query res_search res_nquery "
     "res_nsearch g_socket_connect g_socket_receive g_socket_send "
     "g_socket_accept g_socket_client_connect "
     "g_socket_client_connect_to_host g_resolver_lookup_by_name "
     "g_dbus_connection_call_sync "
     "g_dbus_connection_send_message_with_reply_sync "
     "g_dbus_proxy_call_sync g_dbus_proxy_new_sync "
     "g_dbus_proxy_new_for_bus_sync g_bus_get_sync g_input_stream_read "
     "g_input_stream_read_all g_output_stream_write "
     "g_output_stream_write_all g_file_load_contents g_file_query_info "
     "g_file_read g_file_replace_contents g_file_enumerate_children "
     "dbus_connection_send_with_reply_and_block sd_bus_call "
     "sd_bus_call_method SSL_shutdown "
     // the kernel's synchronous I/O
     "blkdev_issue_flush blkdev_issue_discard blkdev_issue_zeroout "
     "__bread_gfp __sync_dirty_buffer read_cache_folio read_cache_page "
     "filemap_read_folio filemap_write_and_wait_range "
     "filemap_fdatawait_range file_write_and_wait_range sync_blockdev "
     "sync_inode_metadata write_inode_now vfs_fsync vfs_fsync_range "
     "kernel_read kernel_write vfs_read vfs_write blk_execute_rq "
     "scsi_execute_cmd nvme_submit_sync_cmd mmc_wait_for_req i2c_transfer "
     "spi_sync usb_control_msg usb_bulk_msg kernel_sendmsg kernel_recvmsg "
     "sock_sendmsg sock_recvmsg request_firmware call_usermodehelper"},
    {{workt::IO_SUBMIT},
     "submit_bio submit_bio_noacct blk_crypto_submit_bio blk_mq_submit_bio "
     "blk_execute_rq_nowait __breadahead bh_readahead_batch "
     "write_dirty_buffer filemap_fdatawrite filemap_fdatawrite_range "
     "filemap_flush mpage_writepages io_submit io_uring_submit "
     "io_uring_enter aio_read aio_write lio_listio"},
    {{workt::SLEEP, workt::COPY},
     // user memory: the access may fault and sleep
     "_copy_from_user _copy_to_user __arch_copy_from_user "
     "__arch_copy_to_user copy_page_from_iter copy_page_to_iter "
     "_copy_to_iter _copy_from_iter copy_folio_to_iter strncpy_from_user"},
    {{workt::CALLBACK},
     // library functions that call functions of the caller's choosing
     "g_signal_emit g_signal_emit_by_name g_signal_emit_valist "
     "g_object_notify g_object_notify_by_pspec g_closure_invoke "
     "g_hash_table_foreach g_hash_table_foreach_remove "
     "g_hash_table_foreach_steal g_hash_table_find g_list_foreach "
     "g_slist_foreach g_ptr_array_foreach g_queue_foreach g_tree_foreach "
     "g_main_context_dispatch qsort qsort_r bsearch tsearch twalk ftw nftw "
     "uv_walk blocking_notifier_call_chain atomic_notifier_call_chain "
     "raw_notifier_call_chain srcu_notifier_call_chain"},
    {{workt::IO},
     "open open64 openat openat64 creat close read readv pread pread64 "
     "preadv write writev pwrite pwrite64 pwritev fopen fopen64 fdopen "
     "freopen fclose sendfile splice unlink unlinkat rename renameat mkdir "
     "mkdirat rmdir stat stat64 lstat lstat64 fstat fstat64 fstatat statx "
     "access faccessat readlink truncate ftruncate fallocate opendir "
     "fdopendir readdir readdir64 closedir scandir chmod fchmod chown "
     "fchown utimes futimens lseek lseek64 fseek fseeko ftell rewind "
     "remove tmpfile mkstemp mkostemp realpath fread fwrite fgets fputs "
     "fflush socket bind listen shutdown setsockopt getsockopt pipe pipe2 "
     "dup dup2 dup3 getline getdelim vfprintf fprintf printf puts perror "
     "syslog vsyslog __fprintf_chk __printf_chk __vfprintf_chk "
     "__syslog_chk __read_chk __pread_chk __pread64_chk __fread_chk "
     "__fgets_chk g_print g_printerr g_log g_file_get_contents "
     "g_file_set_contents BIO_read BIO_write BIO_puts BIO_printf SSL_read "
     "SSL_write SSL_do_handshake SSL_connect SSL_accept"},
    {{workt::SYSCALL},
     "syscall ioctl fcntl fcntl64 mmap mmap64 munmap mremap mprotect "
     "madvise mlock munlock brk sbrk prctl kill raise tgkill getrandom "
     "sched_yield sched_setaffinity setrlimit eventfd timerfd_create "
     "timerfd_settime signalfd epoll_create epoll_create1 epoll_ctl "
     "inotify_add_watch fork vfork execve execv execvp clone posix_spawn "
     "posix_spawnp sigaction sigprocmask pthread_sigmask pthread_create "
     "thrd_create g_thread_new g_thread_try_new"},
    {{workt::LIBC_LOCK},
     "random srandom rand srand initstate setstate localtime gmtime ctime "
     "asctime mktime tzset setlocale newlocale setenv putenv unsetenv "
     "clearenv getpwnam getpwuid getgrnam getgrgid getpwnam_r getpwuid_r "
     "getgrnam_r getgrgid_r dlopen dlclose dlsym dladdr atexit exit fork "
     "gethostbyname getaddrinfo freeaddrinfo strsignal g_random_int "
     "g_random_int_range g_random_double g_quark_from_string "
     "g_quark_from_static_string g_intern_string g_intern_static_string "
     "g_type_from_name g_type_register_static"},
    {{workt::ALLOCATION},
     "aligned_alloc posix_memalign memalign valloc pvalloc _Znwm _Znam "
     "_ZdlPv _ZdaPv _ZdlPvm _ZnwmRKSt9nothrow_t g_slice_alloc "
     "g_slice_alloc0 g_slice_free1 g_try_malloc g_try_malloc0 g_malloc_n "
     "g_malloc0_n sqlite3_realloc sqlite3_realloc64 sqlite3DbMallocRaw "
     "sqlite3DbMallocZero sqlite3DbFree sqlite3MallocZero palloc palloc0 "
     "pfree repalloc MemoryContextAlloc MemoryContextAllocZero kmalloc "
     "kzalloc kfree kmem_cache_alloc kmem_cache_free vmalloc vfree "
     "__kmalloc kvmalloc_node alloc_pages __get_free_pages "
     // the kernel's allocators with memory allocation profiling names
     "__kmalloc_noprof __kmalloc_node_noprof __kmalloc_cache_noprof "
     "__kmalloc_cache_node_noprof kmalloc_noprof kmem_cache_alloc_noprof "
     "kmem_cache_alloc_node_noprof kmem_cache_alloc_lru_noprof "
     "__kvmalloc_node_noprof kvfree kfree_sensitive vmalloc_noprof "
     "vzalloc_noprof __vmalloc_noprof alloc_pages_noprof "
     "__alloc_pages_noprof folio_alloc_noprof __folio_alloc_noprof "
     "__get_free_pages_noprof get_zeroed_page_noprof free_pages "
     "__free_pages kmemdup_noprof krealloc_noprof mempool_alloc_noprof "
     "mempool_free bio_alloc_bioset kvfree_call_rcu"},
  };
  static const std::map<irep_idt, std::set<workt>> table = []
  {
    std::map<irep_idt, std::set<workt>> t;
    for(const auto &list : lists)
    {
      std::istringstream names{list.second};
      std::string name;
      while(names >> name)
        t[name].insert(list.first.begin(), list.first.end());
    }
    return t;
  }();
  return table;
}

/// \return \p name without the suffix `$linkN` that goto-cc's linker adds
///   to clashing definitions and the prefix `.section$$` of functions with
///   a section attribute
irep_idt without_link_suffix(const irep_idt &name)
{
  return lock_primitive_base_name(name);
}

/// \return true if \p name is a function of the Linux kernel's `.sched`
///   section (`__sched`: functions that sleep) that blocks; the release
///   and set-up functions of that section do not
bool is_sched_sleep(const irep_idt &name)
{
  if(function_section(name) != ".sched")
    return false;
  const std::string base = id2string(without_link_suffix(name));
  static const std::set<std::string> no_sleep = {
    "__switch_to",
    "mark_wakeup_next_waiter",
    "remove_waiter",
    "rt_mutex_adjust_pi",
    "rt_mutex_postunlock",
    "rt_mutex_cleanup_proxy_lock",
    "rt_mutex_init_proxy_locked",
    "up",
    "try_to_take_rt_mutex",
    // preemption points: they do not block while a spin lock is held, and
    // preempt_enable() (in every spin_unlock) calls them
    "preempt_schedule",
    "preempt_schedule_notrace",
    "preempt_schedule_irq",
    "preempt_schedule_common",
    "schedule_idle"};
  return no_sleep.count(base) == 0 &&
         base.find("unlock") == std::string::npos &&
         base.find("trylock") == std::string::npos &&
         base.find("init") == std::string::npos;
}

/// \return true if the work table describes \p name (then its body, if
///   the model has one, is not searched)
bool in_work_table(const irep_idt &name);

/// \return the kinds of work of a call of the library function \p callee
///   with arguments \p arguments
std::set<workt> library_work(
  const irep_idt &callee,
  const exprt::operandst &arguments,
  const namespacet &ns)
{
  const irep_idt name = without_link_suffix(callee);
  std::set<workt> result;
  const auto &table = work_table();
  const auto entry = table.find(name);
  if(entry != table.end())
    result = entry->second;
  if(is_sched_sleep(callee))
    result.insert(workt::SLEEP);
  if(const auto effects = perf_library_effects(name))
  {
    if(effects->io)
      result.insert(workt::IO);
    if(effects->allocates)
      result.insert(workt::ALLOCATION);
  }
  if(const auto size = perf_library_linear_cost_argument(name))
  {
    if(*size < arguments.size())
    {
      const exprt value = simplify_expr(arguments[*size], ns);
      if(!value.is_constant())
        result.insert(workt::COPY);
    }
  }
  if(perf_library_traversal(name) != nullptr)
    result.insert(workt::TRAVERSAL);
  return result;
}

bool in_work_table(const irep_idt &name)
{
  const irep_idt base = without_link_suffix(name);
  return work_table().count(base) != 0 || is_sched_sleep(name) ||
         perf_library_effects(base).has_value() ||
         perf_library_linear_cost_argument(base).has_value() ||
         perf_library_traversal(base) != nullptr;
}

/// \return true if a call of \p name has no cost worth reporting and no
///   unknown effect (pure functions of the library tables)
bool is_known_cheap(const irep_idt &name)
{
  const auto effects = perf_library_effects(without_link_suffix(name));
  return effects.has_value() && !effects->unknown;
}

/// \return true if \p function is a constructor of the Linux kernel's
///   scope-based guards (DEFINE_GUARD, DEFINE_LOCK_GUARD_1:
///   class_mutex_constructor, class_spinlock_irqsave_constructor, ...)
bool is_guard_constructor(const irep_idt &function)
{
  const std::string name = id2string(without_link_suffix(function));
  return has_prefix(name, "class_") && has_suffix(name, "_constructor");
}

/// The scope of a lock: which threads share it.
enum class scopet
{
  /// A lock with static storage duration: one for all threads.
  GLOBAL,
  /// An element of a global array of locks, selected by a variable index
  /// (striped or hashed locks).
  GLOBAL_ARRAY,
  /// A lock that a global pointer (or a pointer in a global object) points
  /// to.
  GLOBAL_POINTER,
  /// A lock in an object reached through a pointer: one per object.
  PER_OBJECT,
  /// The lock is a parameter of the function (a wrapper's caller decides).
  PARAMETER,
  /// A lock in a local variable.
  LOCAL,
  UNKNOWN
};

const char *as_string(scopet scope)
{
  switch(scope)
  {
  case scopet::GLOBAL:
    return "global";
  case scopet::GLOBAL_ARRAY:
    return "global-array";
  case scopet::GLOBAL_POINTER:
    return "global-pointer";
  case scopet::PER_OBJECT:
    return "per-object";
  case scopet::PARAMETER:
    return "parameter";
  case scopet::LOCAL:
    return "local";
  case scopet::UNKNOWN:
    return "unknown";
  }
  UNREACHABLE;
}

/// The factor of the score for a lock of scope \p scope.
double scope_factor(scopet scope)
{
  switch(scope)
  {
  case scopet::GLOBAL:
    return 3;
  case scopet::GLOBAL_POINTER:
    return 2.5;
  case scopet::GLOBAL_ARRAY:
    return 2;
  case scopet::PARAMETER:
  case scopet::UNKNOWN:
    return 1.5;
  case scopet::PER_OBJECT:
    return 1;
  case scopet::LOCAL:
    return 0.25;
  }
  UNREACHABLE;
}

/// The name of the marker attribute of the symbols that stand for the
/// result of a call (see function_infot::definitions).
const irep_idt &call_result_attribute()
{
  static const irep_idt id{"perf_call_result"};
  return id;
}

/// What a call does with a lock.
struct lock_eventt
{
  lock_operationt operation = lock_operationt::NONE;
  lock_kindt kind = lock_kindt::MUTEX;
  /// The lock: its normalised argument expression; nil for an implicit lock
  /// (RCU).
  exprt key = nil_exprt{};
  /// The lock normalised without the values that local variables get on
  /// the straight-line code right before the call: a release pairs with an
  /// acquisition if either key is the same (lock(&q->l) after q = &a[i],
  /// and unlock(&q->l) after a branch).
  exprt raw_key = nil_exprt{};
  /// The lock as source text.
  std::string text;
  const char *domain = "";
  /// The primitive (for wrappers: the one the wrapper calls).
  irep_idt primitive;
  /// The lock wrapper called, if the event comes from a summary.
  irep_idt via;
  std::optional<mp_integer> success;
  bool may_sleep = true;
};

/// \return true if \p a and \p b are events of the same lock
bool same_lock(const lock_eventt &a, const lock_eventt &b)
{
  return a.key == b.key || (a.raw_key.is_not_nil() && a.raw_key == b.raw_key);
}

/// A condition on a parameter of a function: `parameter == value`, or
/// `parameter != value` if not \p equal.
struct guard_literalt
{
  irep_idt parameter;
  mp_integer value;
  bool equal;

  bool operator==(const guard_literalt &other) const
  {
    return parameter == other.parameter && value == other.value &&
           equal == other.equal;
  }
  bool operator<(const guard_literalt &other) const
  {
    return std::tie(parameter, value, equal) <
           std::tie(other.parameter, other.value, other.equal);
  }
};

/// A lock that a wrapper acquires or releases, over its parameters and
/// globals.
struct summary_lockt
{
  exprt key;
  lock_operationt operation;
  lock_kindt kind;
  const char *domain;
  irep_idt primitive;
  bool may_sleep;
  /// Conditions on constant arguments under which the wrapper does this
  /// (PostgreSQL's LockBuffer(buffer, mode) releases the buffer's lock if
  /// mode is BUFFER_LOCK_UNLOCK and acquires it otherwise); empty: always.
  std::vector<guard_literalt> guard = {};

  /// (two acquisitions of the same lock in one wrapper, by a trylock and
  /// by a lock, are one)
  bool operator==(const summary_lockt &other) const
  {
    return key == other.key && operation == other.operation &&
           guard == other.guard;
  }
};

/// The locks that a function acquires and leaves held, or releases without
/// acquiring them.
struct wrapper_summaryt
{
  std::vector<summary_lockt> acquires;
  std::vector<summary_lockt> releases;
  /// Locks the function waits on a condition variable with (nginx's
  /// ngx_thread_cond_wait(cond, mtx, log)): released while it waits.
  std::vector<summary_lockt> waits;

  bool empty() const
  {
    return acquires.empty() && releases.empty() && waits.empty();
  }

  /// Some operation depends on the arguments (see summary_lockt::guard).
  bool guarded() const
  {
    for(const auto *locks : {&acquires, &releases})
    {
      for(const auto &lock : *locks)
      {
        if(!lock.guard.empty())
          return true;
      }
    }
    return false;
  }

  bool operator==(const wrapper_summaryt &other) const
  {
    return acquires == other.acquires && releases == other.releases &&
           waits == other.waits;
  }
};

/// One critical section.
struct regiont
{
  targett acquire;
  lock_eventt event;
  /// The instructions reached from the acquisition with the lock held (not
  /// the acquisition and the releases).
  target_sett body;
  std::vector<targett> releases;
  /// Calls that hand the lock to an asynchronous completion (I/O), after
  /// which the region continues until a wait for the release.
  std::vector<targett> hand_offs;
  /// Waits for the release by the completion, which end the region.
  std::vector<targett> completion_waits;
  /// Some path reaches the end of the function with the lock handed off:
  /// the completion releases it.
  bool completes = false;
  /// Some path reaches the end of the function with the lock held.
  bool escapes = false;
  /// Some path reaches the acquisition again with the lock held.
  bool reacquired = false;
  /// The region waits on a condition variable with its lock.
  bool waits = false;
};

/// Per-function information for normalising lock expressions.
struct function_infot
{
  irep_idt id;
  const goto_functiont *function = nullptr;
  std::set<irep_idt> parameters;
  /// Parameters that the function assigns.
  std::set<irep_idt> assigned_parameters;
  /// Local variables assigned exactly once (and whose address is not
  /// taken), with their value: the right-hand side, or, for the result of a
  /// call, a symbol marked with call_result_attribute whose name is the
  /// call as text.
  std::map<irep_idt, exprt> definitions;
  /// Local variables whose address is not taken, which may have a
  /// definition on the straight-line code before an instruction (see
  /// censust::local_definition).
  std::set<irep_idt> plain_locals;
  /// The targets of the function's jumps.
  target_sett jump_targets;
};

/// Locks and regions of one function.
struct function_lockst
{
  std::map<targett, std::vector<lock_eventt>, goto_programt::target_less_than>
    events;
  std::vector<regiont> regions;
  /// Releases that close no region of the function.
  std::vector<std::pair<targett, lock_eventt>> unpaired_releases;
  /// Hand-offs of locks that the function does not acquire (of its
  /// callers' locks).
  std::vector<std::pair<targett, lock_eventt>> unpaired_hand_offs;
};

/// The bound class of a loop.
enum class loop_classt
{
  CONSTANT,
  SYMBOLIC,
  UNBOUNDED,
  UNKNOWN
};

const char *as_string(loop_classt c)
{
  switch(c)
  {
  case loop_classt::CONSTANT:
    return "constant";
  case loop_classt::SYMBOLIC:
    return "symbolic";
  case loop_classt::UNBOUNDED:
    return "unbounded";
  case loop_classt::UNKNOWN:
    return "unknown";
  }
  UNREACHABLE;
}

/// What one function does itself, not counting the functions it calls.
struct own_factst
{
  /// The first call of each kind of work, as text.
  std::map<workt, std::string> work;
  std::map<loop_classt, std::size_t> loops;
  /// Text of the first loops with a bound, e.g. "main.c:12: n".
  std::vector<std::string> loop_bounds;
  std::set<irep_idt> unknown_calls;
  /// The functions with a body that it calls (not lock primitives or lock
  /// wrappers, nor functions on error paths).
  std::vector<irep_idt> callees;
  /// Calls of functions that report errors or do not return.
  std::size_t cold_calls = 0;
  /// Cache tests whose miss side (lazy initialisation, cache fills) is not
  /// counted, as text.
  std::vector<std::string> lazy_tests;
  /// Calls on the miss sides of cache tests (not counted).
  std::size_t lazy_calls = 0;
  /// Locks it acquires, as text.
  std::vector<std::string> locks;
  /// The maximum number of locks its own regions hold at once.
  std::size_t lock_depth = 0;
  std::size_t instructions = 0;
  /// Locks over its parameters and globals that the function releases
  /// before acquiring them on some path (its caller's lock: work after
  /// such a release is not under that lock, as in __wait_on_freeing_inode
  /// and wait_event_lock_irq).
  std::vector<exprt> releases_global;
};

/// What a region does, with the functions it may call (to a bounded depth).
struct factst
{
  /// The first site of each kind of work, as text, and the call depth at
  /// which it is found (0: in the region's own function).
  std::map<workt, std::pair<std::string, std::size_t>> work;
  /// The first instruction (of the region's own function) that leads to
  /// expensive work (a C1a feature).
  std::optional<source_locationt> site;
  /// The loops of the region (in its own function).
  std::map<loop_classt, std::size_t> loops;
  /// Text of the first loops of the region with a bound.
  std::vector<std::string> loop_bounds;
  /// The loops of the functions it may call: number and least call depth.
  std::map<loop_classt, std::pair<std::size_t, std::size_t>> callee_loops;
  std::vector<std::string> callee_loop_bounds;
  std::set<irep_idt> unknown_calls;
  /// Instructions of the functions it may call, and those functions.
  std::size_t callee_instructions = 0;
  std::set<irep_idt> callees;
  /// The search for callees stopped at the depth or size limit.
  bool callees_truncated = false;
  /// Locks acquired in the region or the functions it may call, as text.
  std::vector<std::string> nested_locks;
  /// The maximum number of locks that a function it may call holds at once
  /// in its own regions.
  std::size_t callee_lock_depth = 0;
  /// Back-edge cost of the region's own loops plus one per call (the cost
  /// model of --cost-instrument), if they are all bounded.
  bound_exprt cost = bound_exprt::constant(0);
  bool cost_complete = true;
  /// Number of calls (function entries in the cost model).
  std::size_t calls = 0;
  /// Loops that wait on a condition variable with the region's lock (not
  /// counted in `loops`).
  std::size_t wait_loops = 0;
  /// Calls of functions that report errors or do not return (not counted).
  std::size_t cold_calls = 0;
  /// Cache tests of the functions it may call whose miss sides are not
  /// counted (with the call chain), and the calls there.
  std::vector<std::string> callee_lazy_tests;
  std::size_t lazy_calls = 0;
};

/// A critical section (or the acquisition path of a lock wrapper) with its
/// features and score.
struct recordt
{
  irep_idt function;
  const regiont *region = nullptr;
  /// The region is the code of a lock wrapper outside its critical
  /// sections, which runs while the thread acquires the lock.
  bool acquisition = false;
  factst facts;
  scopet scope = scopet::UNKNOWN;
  /// The maximum number of locks held at once in the region.
  std::size_t depth = 1;
  /// Regions of the same function that hold a lock at the acquisition.
  std::size_t enclosing = 0;
  /// The lock is acquired and released in every iteration of a loop.
  bool in_loop = false;
  /// The region only updates one shared object (an atomic would do).
  bool atomic_candidate = false;
  /// The function is only called during initialisation or finalisation.
  bool init_only = false;
  /// The function is only called on set-up paths (see setup_only).
  bool setup_only = false;
  /// The acquisition is behind a check of a global that the region sets
  /// (double-checked lazy initialisation).
  bool once_guard = false;
  /// A caller (within a few levels) that calls the region's function in a
  /// loop, as text.
  std::string called_in_loop;
  /// The function, or a caller within a few levels, is an entry point
  /// (address taken: a callback; exported), as text.
  std::string entry;
  /// The region's lock does not let its holder sleep (a spin lock, an RCU
  /// read-side section) and the region, or a function it calls directly,
  /// blocks.
  bool atomic_sleep = false;
  /// The region is a wait on a semaphore that counts events (initialised
  /// to 0, or never posted in the region's function), not a lock.
  bool signal_wait = false;
  /// The lock serialises logging: the lock or the function is named for
  /// logging and the region's only work is log output (see
  /// censust::is_logging).
  bool logging = false;
  /// A global lock on a path called per request or per item.
  bool global_hot = false;
  /// Client packages that call an exported function on a path to the
  /// region (within a few levels) in a loop (--perf-client-loops), and the
  /// first such function.
  std::set<std::string> client_packages;
  std::string client_entry;
  /// A region of a global lock that client packages run per item (adds
  /// to the work, sub-pattern C1c-client-loop).
  bool client_hot = false;
  /// For a region of a global lock that closes and that its function
  /// acquires on every path: the nearest exported function named for the
  /// end of an object's lifetime (free, unref, destroy, ...) on a path to
  /// it within three calls, as text (sub-pattern C1c-object-path). Such
  /// regions run once or more for every object that a client frees.
  std::string object_path;
  /// The client packages that call such lifetime functions in a loop.
  std::set<std::string> object_clients;
  /// For a region with an object path: a test of a looked-up pointer or of
  /// a shared pointer on whose null side the region does nothing more
  /// (perf_find_empty_test), as text; the lock is then taken for nothing
  /// whenever the object has no entries.
  std::string empty_test;
  /// A region with an object path that client packages run per item (adds
  /// to the work: C1h).
  bool object_hot = false;
  /// For the kernel: the region's function is called (within a few levels)
  /// from a data-path entry (a hot system call, a file, address space,
  /// socket or block operation), as text; or only from control entries
  /// (ioctl, sysfs, probe, suspend, netlink handlers, ...).
  std::string data_path;
  std::string control_path;
  double score = 0;
  /// The region has expensive work (a C1 finding).
  bool expensive = false;
  std::vector<std::string> sub_patterns;
  /// For a region with cache tests: the hit path, whose facts are scored
  /// (the region's work on miss paths runs once per object or key), the
  /// tests and the work of the whole region.
  const regiont *scored = nullptr;
  std::vector<std::string> lazy_tests;
  std::map<workt, std::pair<std::string, std::size_t>> miss_work;
  /// The acquisition lies only on miss sides of cache tests before it in
  /// its function (`if(zone->component) return; lock(); ...`), as text.
  std::string lazy_acquisition;
  json_objectt json;
};

/// Counts of the census.
struct census_countst
{
  std::size_t fragments = 0;
  std::size_t completed = 0;
  std::size_t atomic_sleep = 0;
  std::size_t global_hot = 0;
  std::size_t init_only = 0;
  std::size_t setup_only = 0;
  std::size_t once_guard = 0;
  std::size_t signal_wait = 0;
  std::size_t logging = 0;
  std::size_t client_hot = 0;
  std::size_t object_path = 0;
  std::size_t object_hot = 0;
  std::size_t empty_test = 0;
  std::size_t callback = 0;
  std::size_t unpaired = 0;
  std::size_t escaping = 0;
  std::size_t closed = 0;
  std::size_t acquisitions = 0;
  std::size_t reported = 0;
  std::map<std::string, std::size_t> by_scope;
  std::map<std::string, std::size_t> by_domain;
};

/// The census.
class censust
{
public:
  censust(
    const goto_modelt &goto_model,
    const perf_critical_section_optionst &options,
    message_handlert &message_handler)
    : goto_model{goto_model},
      ns{goto_model.symbol_table},
      options{options},
      log{message_handler}
  {
  }

  jsont operator()(std::vector<perf_findingt> &findings);

private:
  const goto_modelt &goto_model;
  const namespacet ns;
  const perf_critical_section_optionst &options;
  messaget log;
  null_message_handlert null_handler;

  std::map<irep_idt, function_infot> infos;
  /// Functions that only return an expression over their parameters and
  /// globals (PostgreSQL's BufferDescriptorGetContentLock(bdesc) returns
  /// &bdesc->content_lock): their parameters and the returned expression.
  std::map<irep_idt, std::pair<std::vector<irep_idt>, exprt>> accessors;
  std::map<irep_idt, wrapper_summaryt> summaries;
  std::map<irep_idt, function_lockst> locks;
  std::set<irep_idt> thread_functions;
  /// The call sites of each function: caller and call.
  std::map<irep_idt, std::vector<std::pair<irep_idt, targett>>> call_sites;
  /// Functions whose address is taken (callbacks, operation tables, the
  /// kernel's exported symbols through __ADDRESSABLE) and, in a library,
  /// functions with external linkage.
  std::set<irep_idt> entries;
  /// Functions only called during initialisation or finalisation.
  std::set<irep_idt> init_only;
  /// Functions only called on set-up paths: opening, loading, creating,
  /// registering or attaching an object (see is_setup_root).
  std::set<irep_idt> setup_only;
  /// The model is the Linux kernel (it has start_kernel).
  bool kernel = false;
  /// The model is a library (no main).
  bool library_model = false;
  /// The client packages that call each function in a loop (by name,
  /// without goto-cc's link suffixes), from --perf-client-loops.
  std::map<std::string, std::set<std::string>> client_loops;
  /// Read options.client_loops_file into client_loops.
  void read_client_loops();
  /// Write options.loop_callees_file: the functions without a body that
  /// the model calls in a loop (`loop` lines with the counts of call
  /// sites in a loop and in functions that a loop calls within two calls,
  /// and a `site` line per such call site: callee, `direct` or
  /// `indirect`, calling function, file, line, and the function, file and
  /// line of the call in a loop that it is reached from, the site itself
  /// for a direct one), all calls of functions without a body (`call`),
  /// the thread starts (`threads`) and the functions it exports
  /// (`export`).
  void write_loop_callees();
  /// The instructions of each function that are in a loop.
  std::map<irep_idt, target_sett> loop_instructions;
  /// The members of static objects (operation tables) that each function
  /// is stored in, e.g. ext4_file_write_iter: write_iter.
  std::map<irep_idt, std::set<irep_idt>> ops_members;
  /// Record the functions stored in members of the static value \p value.
  void note_members(const exprt &value);
  std::map<irep_idt, std::unique_ptr<natural_loopst>> loops_of;
  std::unique_ptr<loop_bound_analysist> bounds;
  double bound_seconds = 0;
  /// Why loops have no known bound, with counts.
  std::map<std::string, std::size_t> unknown_loop_reasons;
  std::size_t skipped_functions = 0;

  const function_lockst &locks_of(const irep_idt &id) const
  {
    static const function_lockst none;
    const auto entry = locks.find(id);
    return entry == locks.end() ? none : entry->second;
  }

  const goto_functiont *body_of(const irep_idt &id) const
  {
    const auto f = goto_model.goto_functions.function_map.find(id);
    if(f == goto_model.goto_functions.function_map.end())
      return nullptr;
    return f->second.body_available() ? &f->second : nullptr;
  }

  const lock_primitivet *primitive(const irep_idt &callee) const
  {
    const lock_primitivet *p = lock_primitive(callee);
    // (the kernel's own down() and up() are in its .sched section)
    if(
      p != nullptr && p->only_without_body && body_of(callee) != nullptr &&
      function_section(callee) != ".sched")
    {
      return nullptr;
    }
    return p;
  }

  static irep_idt callee_of(const goto_programt::instructiont &instruction)
  {
    if(!instruction.is_function_call())
      return {};
    const exprt &f = skip_typecast(instruction.call_function());
    if(f.id() != ID_symbol)
      return {};
    return to_symbol_expr(f).identifier();
  }

  void make_info(const irep_idt &id, const goto_functiont &function);
  /// Find the accessors (see censust::accessors).
  void find_accessors();
  /// \return the symbol that stands for the result of the call \p call in
  ///   function \p function (see function_infot::definitions)
  symbol_exprt call_marker(
    const irep_idt &function,
    const goto_programt::instructiont &call) const;
  /// \return the value of the call \p call in function \p function for
  ///   lock keys: the argument of a lock accessor (the kernel's
  ///   spinlock_check), the returned expression of an accessor with the
  ///   arguments for its parameters, else call_marker
  exprt call_value(
    const irep_idt &function,
    const goto_programt::instructiont &call) const;
  /// \return the value that the local variable \p symbol has at \p at, if
  ///   the straight-line code before \p at (without a jump target in
  ///   between) assigns it, and the instruction that does
  std::optional<std::pair<exprt, targett>> local_definition(
    const function_infot &info,
    targett at,
    const irep_idt &symbol) const;
  /// \return the lock key of \p expr at \p at in the function of \p info:
  ///   \p expr without typecasts, with the values of local variables that
  ///   are assigned once, or right before \p at, and with `&*p` folded
  exprt normalise(
    const exprt &expr,
    const function_infot &info,
    std::optional<targett> at,
    int depth = 0) const;
  std::string text(const exprt &expr, const irep_idt &function) const;
  bool expressible(const exprt &key, const function_infot &info) const;
  scopet scope_of(const exprt &key, const function_infot &info) const;
  std::string lock_class(const exprt &key, const function_infot &info) const;

  void collect_events(const irep_idt &id, function_lockst &result) const;
  /// Add the lock events of the call \p t of \p callee in function \p id
  void collect_call_events(
    const irep_idt &id,
    const function_infot &info,
    targett t,
    const irep_idt &callee,
    function_lockst &result) const;
  void find_regions(const irep_idt &id, function_lockst &result) const;
  /// \return the forward jumps over \p acquire in the straight-line code
  ///   before it (without a jump target in between)
  std::vector<targett>
  jumps_over(const function_infot &info, targett acquire) const;
  /// \return the conditional jumps of function \p id before \p acquire
  ///   that decide whether the acquisition runs: one successor can reach
  ///   it and the other cannot (`if(init) return; lock(&m);`)
  std::vector<targett> deciding_branches(const irep_idt &id, targett acquire);
  /// The predecessors of the instructions of each function.
  std::map<
    irep_idt,
    std::map<targett, std::vector<targett>, goto_programt::target_less_than>>
    predecessors_of;
  void traverse(
    const function_infot &info,
    regiont &region,
    function_lockst &fl) const;
  wrapper_summaryt
  summarise(const irep_idt &id, const function_lockst &fl) const;
  /// The summary of a function whose lock operations depend on constant
  /// arguments (see summary_lockt::guard), or an empty one.
  wrapper_summaryt summarise_guarded(
    const function_infot &info,
    const function_lockst &fl) const;
  /// \return for each instruction of the function of \p info, the
  ///   conditions on its unassigned parameters (compared with constants)
  ///   that hold on all paths from the entry to it
  std::map<targett, std::set<guard_literalt>, goto_programt::target_less_than>
  parameter_guards(const function_infot &info) const;
  /// \return true if a path from the entry of the function of \p info
  ///   hands the lock \p key off (lock_operationt::HAND_OFF) and reaches
  ///   the end without a release or a wait for the release
  bool ends_handed_off(
    const function_infot &info,
    const function_lockst &fl,
    const exprt &key) const;
  bool is_wrapper_fragment(const irep_idt &id, const regiont &region) const;

  void find_thread_functions();
  /// Find the semaphores that sem_init (or the kernel's sema_init)
  /// initialises to 0: counters of events, whose waits are no locks.
  void find_event_semaphores();
  /// The keys and lock classes of the semaphores of find_event_semaphores.
  std::set<exprt> event_semaphores;
  std::set<std::string> event_semaphore_classes;
  /// \return true if \p region of function \p id waits on a semaphore that
  ///   counts events rather than holding a lock: it is initialised to 0, or
  ///   the function never posts it
  bool is_signal_wait(const irep_idt &id, const regiont &region) const;
  /// \return true if \p record is a region of a logging lock: the lock's
  ///   text or the function's name has the word log, logs, logging or
  ///   logger, and each kind of work of the region is a callback, a copy,
  ///   an allocation, a traversal, a C library function with a lock (time
  ///   stamps), or I/O whose first site is a print, a write or a send
  ///   (librist's global_logs_lock around the log callback, fputs and a
  ///   send to a log server; sane-airscan's log_mutex around a write to its
  ///   log file); a write-ahead log lock held across write() and fsync() is
  ///   not (fsync is no output)
  bool is_logging(const recordt &record) const;
  /// Compute call_sites, entries, kernel and init_only.
  void compute_call_graph();
  /// \return true if \p function is an initialisation or finalisation
  ///   function by its section (the kernel's .init and .exit) or name
  bool is_init_root(const irep_idt &function) const;
  /// \return true if the name of \p function says that it sets an object
  ///   up: its last word, before qualifiers such as `internal` or `unix`,
  ///   is open, load, new, create, register, attach, setup or install
  ///   (snd_pcm_share_open, ebsql_new_internal, dotlock_create_unix), or it
  ///   installs signal handlers (freerdp_handle_signals)
  bool is_setup_root(const irep_idt &function) const;
  /// \return true if the name of \p function says that it ends the
  ///   lifetime of an object or of a part of it: a word of the name is
  ///   free, unref, destroy, finalize, finalise, dispose, release, delete,
  ///   del or disconnect, or ends in free or unref (g_object_unref,
  ///   g_signal_handlers_destroy, ippDelete, ldap_memfree)
  bool is_lifetime_root(const irep_idt &function) const;
  /// \return whether the jump with \p condition in the function of \p info
  ///   is taken when a parameter that the function does not assign, or a
  ///   pointer with static lifetime, is null (`p == NULL`, `!p`: true;
  ///   `p != NULL`, `p`: false), or nothing for other conditions
  std::optional<bool>
  null_guard_jump(const exprt &condition, const function_infot &info) const;
  /// \return true if every path from the entry of function \p id to its
  ///   end passes \p acquire, apart from paths that report an error (calls
  ///   of cold functions other than one-time initialisation, and the cold
  ///   blocks of cold_instructions) or that leave on a null test of a
  ///   parameter or of a global pointer (`if(!object) return;`, CUPS'
  ///   `if(!stringpool) return;` before the pool exists)
  bool acquired_on_every_path(const irep_idt &id, targett acquire);
  /// Set the per-object path of \p record (C1c-object-path): a region of a
  ///   global lock that closes, acquired on every path of its function,
  ///   that the function or a caller within three calls reaches as an
  ///   exported function named for the end of an object's lifetime
  ///   (is_lifetime_root); the client packages that call such functions
  ///   in loops; and the region's emptiness test, if it has one
  ///   (perf_find_empty_test).
  void object_path(recordt &record);
  /// \return true if \p t is in a loop of function \p id
  bool in_loop(const irep_idt &id, targett t);
  /// Set the frequency hints of \p record: init_only, once_guard,
  /// called_in_loop, entry.
  void frequency(recordt &record);

  const natural_loopst &natural_loops(const irep_idt &id);
  loop_classt classify_loop(
    const irep_idt &id,
    targett header,
    std::string &bound_text,
    bound_exprt &bound);
  /// \return true if a call of \p callee is on an error path (the callee
  ///   reports an error, asserts or does not return) or does one-time
  ///   initialisation (pthread_once, g_once_init_enter, GObject's
  ///   *_get_type)
  bool is_cold(const irep_idt &callee) const;
  /// \return true if \p callee does one-time initialisation
  ///   (pthread_once, g_once_init_enter, GObject's *_get_type): after the
  ///   first call, a check of a flag
  bool is_one_time(const irep_idt &callee) const;
  /// \return true if a call of \p callee does not return: abort, exit,
  ///   assertion failures, panics and functions declared noreturn
  bool is_noreturn(const irep_idt &callee) const;
  /// \return the instructions of function \p id from which every path
  ///   reaches a call of a function that does not return (or an
  ///   assumption of false): the blocks of an assertion failure or a fatal
  ///   error, as PulseAudio's pa_assert (a log call, then abort()), whose
  ///   calls and loops are cold
  const target_sett &cold_instructions(const irep_idt &id);
  /// The results of cold_instructions.
  std::map<irep_idt, target_sett> cold_of;
  /// \return how the indirect call \p t of function \p id calls code of
  ///   its caller's choosing ("parameter callback ...", "registered
  ///   callback ..."), or the empty string if the function pointer does
  ///   not come from a parameter or a modifiable global
  std::string callback_kind(const irep_idt &id, targett t) const;
  /// What the call \p t of function \p id does itself (lock events of
  ///   \p region's lock are not counted).
  void classify_call(
    const irep_idt &id,
    targett t,
    const regiont *region,
    own_factst &facts) const;
  const own_factst &own_facts(const irep_idt &id);
  /// \return the calls that cannot fill a cache (lock operations of the
  ///   function \p id, error reports)
  std::function<bool(targett)> no_fill(const irep_idt &id) const;
  /// \return the cache tests of the whole function \p id (none for
  ///   functions with more than max_lazy_instructions instructions)
  struct function_cache_testst
  {
    std::vector<perf_cache_testt> tests;
    /// The instructions reachable from the entry without a miss edge.
    perf_target_sett hit;
  };
  const function_cache_testst &function_cache_tests(const irep_idt &id);
  std::map<irep_idt, function_cache_testst> cache_tests_of;
  /// Functions larger than this are not searched for cache tests.
  static const std::size_t max_lazy_instructions = 3000;
  std::map<irep_idt, own_factst> function_facts;
  std::size_t region_depth(
    const irep_idt &id,
    const regiont &region,
    std::set<const regiont *> &visiting) const;
  /// The results of region_depth.
  mutable std::map<const regiont *, std::size_t> depths;
  factst region_facts(const irep_idt &id, const regiont &region);

  std::vector<recordt> records;
  /// The regions of the acquisition paths (stable addresses).
  std::list<regiont> acquisition_regions;
  /// The hit paths of regions with cache tests (stable addresses).
  std::list<regiont> hit_regions;
  census_countst counts;

  /// Find the lock events and regions of all functions, with the lock
  /// wrappers' summaries computed in rounds.
  void compute_locks();
  /// Add the record of \p region of function \p id.
  void add_record(const irep_idt &id, const regiont &region, bool acquisition);
  /// Set the shape of the region of \p record: depth, enclosing regions,
  /// acquisition in a loop, single update.
  void shape(recordt &record);
  /// Set the score, whether \p record has expensive work, and its
  /// sub-patterns.
  void score(recordt &record) const;
  /// Set the JSON description of \p record.
  void describe(recordt &record) const;
  /// Add the records of the regions of all functions.
  void add_region_records();
  /// Add the records of the acquisition paths of the lock wrappers.
  void add_acquisition_records();
  /// \return the C1 finding of \p record
  static perf_findingt finding(const recordt &record);
  /// \return the statistics of the census
  json_objectt statistics(double seconds) const;
};

void censust::make_info(const irep_idt &id, const goto_functiont &function)
{
  function_infot &info = infos[id];
  info.id = id;
  info.function = &function;
  for(const auto &p : function.parameter_identifiers)
  {
    if(!p.empty())
      info.parameters.insert(p);
  }
  std::map<irep_idt, std::size_t> assignments;
  std::set<irep_idt> address_taken;
  std::map<irep_idt, targett> definition;
  for(auto t = function.body.instructions.begin();
      t != function.body.instructions.end();
      ++t)
  {
    const exprt *lhs = nullptr;
    if(t->is_assign())
      lhs = &t->assign_lhs();
    else if(t->is_function_call())
      lhs = &t->call_lhs();
    if(lhs != nullptr && lhs->id() == ID_symbol)
    {
      const irep_idt &v = to_symbol_expr(*lhs).identifier();
      ++assignments[v];
      definition[v] = t;
    }
    else if(lhs != nullptr && lhs->is_not_nil())
    {
      const exprt &root = perf_lhs_root(*lhs);
      if(root.id() == ID_symbol)
        ++assignments[to_symbol_expr(root).identifier()];
    }
    for(const auto &e : perf_read_expressions(*t))
    {
      e.visit_pre(
        [&address_taken](const exprt &sub)
        {
          if(sub.id() == ID_address_of)
          {
            const exprt &root = perf_lhs_root(to_address_of_expr(sub).object());
            if(root.id() == ID_symbol)
              address_taken.insert(to_symbol_expr(root).identifier());
          }
        });
    }
  }
  for(auto t = function.body.instructions.begin();
      t != function.body.instructions.end();
      ++t)
  {
    if(t->is_goto())
      info.jump_targets.insert(t->get_target());
  }
  for(const auto &a : assignments)
  {
    if(info.parameters.count(a.first) != 0)
    {
      info.assigned_parameters.insert(a.first);
      continue;
    }
    const symbolt *symbol = goto_model.symbol_table.lookup(a.first);
    // (the kernel's lock guard constructors take the address of the guard
    // they initialise: class_spinlock_t _t = { .lock = l }, *_T = &_t;
    // spin_lock(_T->lock); return _t;)
    if(
      (address_taken.count(a.first) != 0 && !is_guard_constructor(id)) ||
      (symbol != nullptr && symbol->is_static_lifetime))
    {
      continue;
    }
    info.plain_locals.insert(a.first);
    const auto d = definition.find(a.first);
    if(a.second != 1 || d == definition.end())
      continue;
    const goto_programt::instructiont &instruction = *d->second;
    if(instruction.is_assign())
      info.definitions[a.first] = instruction.assign_rhs();
    else
      info.definitions[a.first] = call_value(id, instruction);
  }
}

void substitute(exprt &expr, const std::map<irep_idt, exprt> &map);

exprt censust::call_value(
  const irep_idt &id,
  const goto_programt::instructiont &instruction) const
{
  // (the Linux kernel's spin_lock_irqsave(lock, flags) is
  // flags = _raw_spin_lock_irqsave(spinlock_check(lock)), and
  // spin_unlock_irqrestore(lock, flags) releases lock: spinlock_check
  // returns its argument's raw lock, at the same address)
  if(
    without_link_suffix(callee_of(instruction)) == "spinlock_check" &&
    instruction.call_arguments().size() == 1)
  {
    return instruction.call_arguments().front();
  }
  const auto accessor = accessors.find(callee_of(instruction));
  if(
    accessor != accessors.end() &&
    accessor->second.first.size() == instruction.call_arguments().size())
  {
    std::map<irep_idt, exprt> map;
    for(std::size_t i = 0; i < accessor->second.first.size(); ++i)
      map[accessor->second.first[i]] = instruction.call_arguments()[i];
    exprt value = accessor->second.second;
    substitute(value, map);
    return value;
  }
  return call_marker(id, instruction);
}

void censust::find_accessors()
{
  for(const auto &f : goto_model.goto_functions.function_map)
  {
    if(!f.second.body_available() || primitive(f.first) != nullptr)
      continue;
    const goto_programt &body = f.second.body;
    if(body.instructions.size() > 12)
      continue;
    const std::set<irep_idt> parameters{
      f.second.parameter_identifiers.begin(),
      f.second.parameter_identifiers.end()};
    std::optional<exprt> value;
    bool ok = true;
    for(const auto &instruction : body.instructions)
    {
      if(instruction.is_set_return_value() && !value.has_value())
        value = instruction.return_value();
      else if(
        !instruction.is_decl() && !instruction.is_dead() &&
        !instruction.is_skip() && !instruction.is_location() &&
        !instruction.is_end_function() && !instruction.is_assert() &&
        !instruction.is_assume() &&
        !(instruction.is_goto() && instruction.condition().is_true()))
      {
        ok = false;
      }
    }
    if(!ok || !value.has_value())
      continue;
    // (an expression over the parameters, which the function does not
    // assign, globals and constants, without side effects)
    value->visit_pre(
      [&](const exprt &e)
      {
        if(e.id() == ID_side_effect || e.id() == ID_function_application)
          ok = false;
        else if(
          e.id() == ID_symbol &&
          parameters.count(to_symbol_expr(e).identifier()) == 0)
        {
          const symbolt *symbol =
            goto_model.symbol_table.lookup(to_symbol_expr(e).identifier());
          ok &= symbol != nullptr && symbol->is_static_lifetime;
        }
      });
    if(ok)
      accessors[f.first] = {f.second.parameter_identifiers, *value};
  }
}

symbol_exprt censust::call_marker(
  const irep_idt &id,
  const goto_programt::instructiont &instruction) const
{
  // the result of a call, as a symbol named by the call's text if all its
  // arguments are constants (the same lock for all calls, as SQLite's
  // sqlite3MutexAlloc(SQLITE_MUTEX_STATIC_MAIN)), else by the call site
  const irep_idt callee = callee_of(instruction);
  bool constant_arguments = !callee.empty();
  for(const auto &argument : instruction.call_arguments())
  {
    if(!skip_typecast(argument).is_constant())
      constant_arguments = false;
  }
  std::string call = id2string(callee) + "(";
  if(constant_arguments)
  {
    bool first = true;
    for(const auto &argument : instruction.call_arguments())
    {
      if(!first)
        call += ", ";
      first = false;
      call += from_expr(ns, id, argument);
    }
    call += ")";
  }
  else
  {
    std::ostringstream site;
    site << "...)#" << std::hex
         << reinterpret_cast<std::uintptr_t>(&instruction);
    call += site.str();
  }
  symbol_exprt marker{call, instruction.call_lhs().type()};
  marker.set(call_result_attribute(), constant_arguments ? 1 : 0);
  return marker;
}

std::optional<std::pair<exprt, targett>> censust::local_definition(
  const function_infot &info,
  targett at,
  const irep_idt &symbol) const
{
  if(info.plain_locals.count(symbol) == 0)
    return {};
  const auto begin = info.function->body.instructions.begin();
  for(targett t = at; t != begin && info.jump_targets.count(t) == 0;)
  {
    --t;
    if(t->is_goto() && t->condition().is_true())
      return {};
    if(t->is_assign() && t->assign_lhs().id() == ID_symbol)
    {
      if(to_symbol_expr(t->assign_lhs()).identifier() == symbol)
        return {{t->assign_rhs(), t}};
    }
    else if(t->is_function_call() && t->call_lhs().id() == ID_symbol)
    {
      if(to_symbol_expr(t->call_lhs()).identifier() == symbol)
        return {{call_value(info.id, *t), t}};
    }
    else if(
      (t->is_decl() && t->decl_symbol().identifier() == symbol) ||
      t->is_end_function())
    {
      return {};
    }
  }
  return {};
}

/// \p expr with all typecasts removed.
exprt without_casts(const exprt &expr)
{
  if(expr.id() == ID_typecast)
    return without_casts(to_typecast_expr(expr).op());
  exprt result = expr;
  for(auto &op : result.operands())
    op = without_casts(op);
  return result;
}

/// \p expr with `&*p` replaced by `p` and `*&x` by `x`, bottom-up.
exprt fold_address_of(const exprt &expr, const namespacet &ns)
{
  exprt result = expr;
  for(auto &op : result.operands())
    op = fold_address_of(op, ns);
  // (the Linux kernel's raw lock in a spinlock_t, s.rlock or s.$anon0.rlock,
  // is at the address of s)
  if(
    result.id() == ID_address_of &&
    to_address_of_expr(result).object().id() == ID_member &&
    to_member_expr(to_address_of_expr(result).object()).get_component_name() ==
      "rlock")
  {
    const exprt *object =
      &to_member_expr(to_address_of_expr(result).object()).struct_op();
    while(object->id() == ID_member &&
          has_prefix(
            id2string(to_member_expr(*object).get_component_name()), "$anon"))
    {
      object = &to_member_expr(*object).struct_op();
    }
    const typet &type = object->type();
    if(
      (type.id() == ID_struct_tag || type.id() == ID_union_tag) &&
      to_tag_type(type).get_identifier() == "tag-spinlock")
    {
      return fold_address_of(address_of_exprt{*object}, ns);
    }
  }
  if(
    result.id() == ID_address_of &&
    to_address_of_expr(result).object().id() == ID_dereference)
  {
    return to_dereference_expr(to_address_of_expr(result).object()).pointer();
  }
  if(
    result.id() == ID_dereference &&
    to_dereference_expr(result).pointer().id() == ID_address_of)
  {
    return to_address_of_expr(to_dereference_expr(result).pointer()).object();
  }
  // a member of a struct literal: { .lock = l }.lock is l
  if(
    result.id() == ID_member &&
    to_member_expr(result).struct_op().id() == ID_struct &&
    to_member_expr(result).struct_op().type().id() == ID_struct_tag)
  {
    const exprt &value = to_member_expr(result).struct_op();
    const auto &tag = to_struct_tag_type(value.type());
    const symbolt *symbol = nullptr;
    if(
      !ns.lookup(tag.get_identifier(), symbol) &&
      symbol->type.id() == ID_struct)
    {
      const auto &components = to_struct_type(symbol->type).components();
      for(std::size_t i = 0;
          i < components.size() && i < value.operands().size();
          ++i)
      {
        if(
          components[i].get_name() ==
          to_member_expr(result).get_component_name())
        {
          return value.operands()[i];
        }
      }
    }
  }
  // p[0] and *p are the same lvalue
  if(
    result.id() == ID_index && to_index_expr(result).index().is_zero() &&
    to_index_expr(result).array().id() == ID_dereference)
  {
    return to_index_expr(result).array();
  }
  return result;
}

/// Replace the symbols of \p expr that \p map has a value for; no type
/// checks (lock keys have no typecasts).
void substitute(exprt &expr, const std::map<irep_idt, exprt> &map)
{
  if(expr.id() == ID_symbol)
  {
    const auto entry = map.find(to_symbol_expr(expr).identifier());
    if(entry != map.end())
      expr = entry->second;
    return;
  }
  for(auto &op : expr.operands())
    substitute(op, map);
}

exprt censust::normalise(
  const exprt &expr,
  const function_infot &info,
  std::optional<targett> at,
  int depth) const
{
  exprt result = without_casts(expr);
  if(depth < 4)
  {
    std::map<irep_idt, exprt> map;
    result.visit_pre(
      [&](const exprt &e)
      {
        if(e.id() != ID_symbol || e.find(call_result_attribute()).is_not_nil())
          return;
        const irep_idt &id = to_symbol_expr(e).identifier();
        if(map.count(id) != 0)
          return;
        const auto d = info.definitions.find(id);
        if(d != info.definitions.end())
        {
          map[id] = normalise(d->second, info, {}, depth + 1);
          return;
        }
        if(!at.has_value())
          return;
        const auto local = local_definition(info, *at, id);
        if(local.has_value())
          map[id] = normalise(local->first, info, local->second, depth + 1);
      });
    if(!map.empty())
      substitute(result, map);
  }
  return fold_address_of(result, ns);
}

std::string censust::text(const exprt &expr, const irep_idt &function) const
{
  if(expr.is_nil())
    return "<implicit>";
  std::string result = from_expr(ns, function, expr);
  // (the call sites of call results)
  for(std::size_t hash = result.find(")#"); hash != std::string::npos;
      hash = result.find(")#", hash))
  {
    std::size_t end = hash + 2;
    while(end < result.size() &&
          std::isxdigit(static_cast<unsigned char>(result[end])))
      ++end;
    result.erase(hash + 1, end - hash - 1);
    ++hash;
  }
  return result;
}

bool censust::expressible(const exprt &key, const function_infot &info) const
{
  bool ok = true;
  key.visit_pre(
    [&](const exprt &e)
    {
      if(e.id() != ID_symbol)
        return;
      if(e.find(call_result_attribute()).is_not_nil())
      {
        if(e.get_int(call_result_attribute()) == 0)
          ok = false;
        return;
      }
      const irep_idt &id = to_symbol_expr(e).identifier();
      if(info.parameters.count(id) != 0)
      {
        if(info.assigned_parameters.count(id) != 0)
          ok = false;
        return;
      }
      const symbolt *symbol = goto_model.symbol_table.lookup(id);
      if(symbol == nullptr || !symbol->is_static_lifetime)
        ok = false;
    });
  return ok;
}

/// \return true if \p e is a constant, or an index that is one
bool constant_index(const exprt &e)
{
  return e.is_constant();
}

scopet censust::scope_of(const exprt &key, const function_infot &info) const
{
  if(key.is_nil() || key.is_constant())
    return scopet::GLOBAL;
  // walk to the root of an lvalue, noting variable indices
  auto root_of = [](const exprt &lvalue, bool &variable_index) -> const exprt &
  {
    const exprt *e = &lvalue;
    while(true)
    {
      if(e->id() == ID_member)
        e = &to_member_expr(*e).struct_op();
      else if(e->id() == ID_index)
      {
        if(!constant_index(to_index_expr(*e).index()))
          variable_index = true;
        e = &to_index_expr(*e).array();
      }
      else
        return *e;
    }
  };
  auto symbol_scope = [&](const exprt &symbol, bool variable_index, bool value)
  {
    if(symbol.find(call_result_attribute()).is_not_nil())
    {
      return symbol.get_int(call_result_attribute()) != 0 ? scopet::GLOBAL
                                                          : scopet::UNKNOWN;
    }
    const irep_idt &id = to_symbol_expr(symbol).identifier();
    const symbolt *s = goto_model.symbol_table.lookup(id);
    if(s != nullptr && s->is_static_lifetime)
    {
      if(variable_index)
        return scopet::GLOBAL_ARRAY;
      return value ? scopet::GLOBAL_POINTER : scopet::GLOBAL;
    }
    if(info.parameters.count(id) != 0)
      return value ? scopet::PARAMETER : scopet::LOCAL;
    return value ? scopet::UNKNOWN : scopet::LOCAL;
  };
  // a pointer to the lock: &lvalue, or a pointer value
  if(key.id() == ID_address_of)
  {
    bool variable_index = false;
    const exprt &root =
      root_of(to_address_of_expr(key).object(), variable_index);
    if(root.id() == ID_symbol)
      return symbol_scope(root, variable_index, false);
    if(root.id() == ID_dereference)
    {
      const exprt &pointer = to_dereference_expr(root).pointer();
      bool pointer_variable_index = false;
      const exprt &proot = root_of(pointer, pointer_variable_index);
      if(proot.id() == ID_symbol)
      {
        const scopet s = symbol_scope(proot, pointer_variable_index, true);
        if(s == scopet::GLOBAL_POINTER || s == scopet::GLOBAL)
          return variable_index ? scopet::GLOBAL_ARRAY : scopet::GLOBAL_POINTER;
        if(s == scopet::GLOBAL_ARRAY)
          return scopet::GLOBAL_ARRAY;
      }
      return scopet::PER_OBJECT;
    }
    return scopet::UNKNOWN;
  }
  bool variable_index = false;
  const exprt &root = root_of(key, variable_index);
  if(root.id() == ID_symbol)
  {
    // the lock pointer is a variable, or stored in a global object
    if(&root == &key)
      return symbol_scope(root, false, true);
    const scopet s = symbol_scope(root, variable_index, true);
    if(s == scopet::GLOBAL || s == scopet::GLOBAL_POINTER)
      return scopet::GLOBAL_POINTER;
    if(s == scopet::LOCAL || s == scopet::PARAMETER)
      return scopet::UNKNOWN;
    return s;
  }
  if(root.id() == ID_dereference)
  {
    // a pointer field of an object: p->mutex
    const exprt &pointer = to_dereference_expr(root).pointer();
    bool pointer_variable_index = false;
    const exprt &proot = root_of(pointer, pointer_variable_index);
    if(proot.id() == ID_symbol)
    {
      const scopet s = symbol_scope(proot, pointer_variable_index, true);
      if(s == scopet::GLOBAL || s == scopet::GLOBAL_POINTER)
        return scopet::GLOBAL_POINTER;
    }
    return &root == &key ? scopet::UNKNOWN : scopet::PER_OBJECT;
  }
  return scopet::UNKNOWN;
}

std::string
censust::lock_class(const exprt &key, const function_infot &info) const
{
  // the struct type and the member path of a lock in an object
  const exprt *e = &key;
  if(e->id() == ID_address_of)
    e = &to_address_of_expr(*e).object();
  std::vector<std::string> members;
  while(e->id() == ID_member || e->id() == ID_index)
  {
    if(e->id() == ID_member)
    {
      members.push_back(id2string(to_member_expr(*e).get_component_name()));
      e = &to_member_expr(*e).struct_op();
    }
    else
    {
      members.push_back("[]");
      e = &to_index_expr(*e).array();
    }
  }
  std::string result;
  const symbolt *variable =
    e->id() == ID_symbol
      ? goto_model.symbol_table.lookup(to_symbol_expr(*e).identifier())
      : nullptr;
  if(variable != nullptr && variable->is_static_lifetime)
    result = id2string(variable->base_name);
  else if(e->id() == ID_dereference || e->id() == ID_symbol)
  {
    const typet &type = e->type();
    if(type.id() == ID_struct_tag || type.id() == ID_union_tag)
    {
      const irep_idt &tag = to_tag_type(type).get_identifier();
      const symbolt *symbol = goto_model.symbol_table.lookup(tag);
      const irep_idt &name = symbol != nullptr && !symbol->base_name.empty()
                               ? symbol->base_name
                               : tag;
      const irep_idt &type_name = type.get(ID_C_typedef);
      if(!type_name.empty())
        result = id2string(type_name);
      else if(has_prefix(id2string(name), "#anon"))
        result = "struct <anonymous>";
      else
        result = "struct " + id2string(name);
    }
    else if(e->id() == ID_symbol)
      result = text(*e, info.id);
  }
  if(result.empty())
    result = text(*e, info.id);
  for(auto it = members.rbegin(); it != members.rend(); ++it)
    result += (*it == "[]" ? "" : ".") + *it;
  return result;
}

void censust::collect_events(const irep_idt &id, function_lockst &result) const
{
  const function_infot &info = infos.at(id);
  const goto_programt &body = info.function->body;
  // the variables that hold a guard of the kernel's scope-based locking
  // (guard(mutex)(&m), scoped_guard): the locks their constructor
  // acquired, which the destructor that __attribute__((cleanup)) names
  // releases when the variable goes out of scope; goto-cc does not call it
  std::map<irep_idt, std::vector<lock_eventt>> guards;
  for(auto t = body.instructions.begin(); t != body.instructions.end(); ++t)
  {
    if(t->is_dead())
    {
      const auto guard = guards.find(t->dead_symbol().identifier());
      if(guard != guards.end())
        result.events[t] = guard->second;
      continue;
    }
    if(
      t->is_assign() && t->assign_lhs().id() == ID_symbol &&
      skip_typecast(t->assign_rhs()).id() == ID_symbol)
    {
      const auto guard = guards.find(
        to_symbol_expr(skip_typecast(t->assign_rhs())).identifier());
      if(guard != guards.end())
      {
        std::vector<lock_eventt> moved = std::move(guard->second);
        guards.erase(guard);
        guards[to_symbol_expr(t->assign_lhs()).identifier()] = std::move(moved);
      }
      continue;
    }
    if(!t->is_function_call())
      continue;
    const irep_idt callee = callee_of(*t);
    if(callee.empty())
      continue;
    if(is_guard_constructor(callee) && t->call_lhs().id() == ID_symbol)
    {
      // (after the events of the call are known)
      const auto record_guard = [&result, &guards, t, &callee]()
      {
        const auto events = result.events.find(t);
        if(events == result.events.end())
          return;
        std::vector<lock_eventt> releases;
        for(const auto &event : events->second)
        {
          if(!is_acquire(event.operation))
            continue;
          lock_eventt release = event;
          release.operation = lock_operationt::RELEASE;
          std::string destructor = id2string(without_link_suffix(callee));
          destructor.replace(
            destructor.size() - std::string{"constructor"}.size(),
            std::string::npos,
            "destructor");
          release.primitive = destructor;
          release.via.clear();
          release.success.reset();
          releases.push_back(std::move(release));
        }
        if(!releases.empty())
          guards[to_symbol_expr(t->call_lhs()).identifier()] =
            std::move(releases);
      };
      collect_call_events(id, info, t, callee, result);
      record_guard();
      continue;
    }
    collect_call_events(id, info, t, callee, result);
  }
}

void censust::collect_call_events(
  const irep_idt &id,
  const function_infot &info,
  targett t,
  const irep_idt &callee,
  function_lockst &result) const
{
  {
    const auto &arguments = t->call_arguments();
    if(const lock_primitivet *p = primitive(callee))
    {
      lock_eventt event;
      event.operation = p->operation;
      event.kind = p->kind;
      event.domain = p->domain;
      event.primitive = callee;
      event.success = p->success;
      event.may_sleep = p->may_sleep;
      if(p->lock_argument.has_value())
      {
        if(*p->lock_argument >= arguments.size())
          return;
        event.key = normalise(arguments[*p->lock_argument], info, t);
        event.raw_key = normalise(arguments[*p->lock_argument], info, {});
        // (a temporary, as spinlock_check's result, shows as its value)
        const exprt &argument = skip_typecast(arguments[*p->lock_argument]);
        event.text =
          argument.id() == ID_symbol &&
              id2string(to_symbol_expr(argument).identifier()).find("$tmp::") !=
                std::string::npos
            ? text(event.key, id)
            : from_expr(ns, id, arguments[*p->lock_argument]);
      }
      else
        event.text = "<" + id2string(callee) + ">";
      result.events[t].push_back(std::move(event));
      return;
    }
    const auto summary = summaries.find(callee);
    if(summary == summaries.end())
      return;
    const auto callee_info = infos.find(callee);
    if(callee_info == infos.end())
      return;
    // substitute the arguments for the wrapper's parameters
    std::map<irep_idt, exprt> map;
    const auto &parameters =
      callee_info->second.function->parameter_identifiers;
    for(std::size_t i = 0; i < parameters.size() && i < arguments.size(); ++i)
      map[parameters[i]] = normalise(arguments[i], info, t);
    // (a guarded operation happens if the call's constant arguments
    // satisfy its conditions; with other arguments it is not known)
    auto holds = [&map](const std::vector<guard_literalt> &guard)
    {
      for(const auto &literal : guard)
      {
        const auto argument = map.find(literal.parameter);
        if(argument == map.end())
          return false;
        const exprt &value = skip_typecast(argument->second);
        if(!value.is_constant())
          return false;
        const auto number = numeric_cast<mp_integer>(to_constant_expr(value));
        if(!number.has_value() || (*number == literal.value) != literal.equal)
          return false;
      }
      return true;
    };
    auto add = [&](const summary_lockt &lock)
    {
      if(!holds(lock.guard))
        return;
      lock_eventt event;
      event.operation = lock.operation;
      event.kind = lock.kind;
      event.domain = lock.domain;
      event.primitive = lock.primitive;
      event.via = callee;
      event.may_sleep = lock.may_sleep;
      event.key = lock.key;
      substitute(event.key, map);
      event.key = fold_address_of(event.key, ns);
      event.raw_key = event.key;
      event.text = text(event.key, id);
      result.events[t].push_back(std::move(event));
    };
    // (releases first: a call that hands over from one lock to another)
    for(const auto &lock : summary->second.releases)
      add(lock);
    for(const auto &lock : summary->second.acquires)
      add(lock);
    for(const auto &lock : summary->second.waits)
      add(lock);
  }
}

/// \return the symbols that \p expr mentions
std::set<irep_idt> symbols_of(const exprt &expr)
{
  std::set<irep_idt> result;
  expr.visit_pre(
    [&result](const exprt &e)
    {
      if(e.id() == ID_symbol)
        result.insert(to_symbol_expr(e).identifier());
    });
  return result;
}

/// \return the value of \p condition if it compares the address of a
///   function with a null pointer (`if(pthread_mutex_lock != NULL)` in
///   libraries that declare the POSIX thread functions weak, as
///   libselinux's __pthread_mutex_lock()): the function is taken to
///   exist, as in a process that runs threads; nothing otherwise
std::optional<bool> function_address_test(const exprt &condition)
{
  const exprt &c = skip_typecast(condition);
  if(c.id() == ID_not)
  {
    const auto inner = function_address_test(to_not_expr(c).op());
    if(inner.has_value())
      return !*inner;
    return {};
  }
  if(c.id() != ID_equal && c.id() != ID_notequal)
    return {};
  const auto &relation = to_binary_relation_expr(c);
  auto is_function = [](const exprt &e)
  {
    const exprt &x = skip_typecast(e);
    const exprt &object = x.id() == ID_address_of
                            ? skip_typecast(to_address_of_expr(x).object())
                            : x;
    return object.id() == ID_symbol && object.type().id() == ID_code;
  };
  auto is_null = [](const exprt &e)
  {
    const exprt &x = skip_typecast(e);
    return x.is_constant() &&
           (x.is_zero() || to_constant_expr(x).is_null_pointer());
  };
  if(
    (is_function(relation.lhs()) && is_null(relation.rhs())) ||
    (is_function(relation.rhs()) && is_null(relation.lhs())))
  {
    return c.id() == ID_notequal;
  }
  return {};
}

std::vector<targett>
censust::jumps_over(const function_infot &info, targett acquire) const
{
  const goto_programt &body = info.function->body;
  std::vector<targett> result;
  std::map<targett, std::size_t, goto_programt::target_less_than> position;
  std::size_t index = 0;
  for(auto t = body.instructions.begin(); t != body.instructions.end(); ++t)
    position[t] = index++;
  const std::size_t acquire_position = position.at(acquire);
  for(targett t = acquire;
      t != body.instructions.begin() && info.jump_targets.count(t) == 0;)
  {
    --t;
    if(t->is_goto() && t->condition().is_true())
      break;
    if(
      t->is_goto() && !t->is_backwards_goto() &&
      position.at(t->get_target()) > acquire_position)
    {
      result.push_back(t);
    }
  }
  return result;
}

std::vector<targett>
censust::deciding_branches(const irep_idt &id, targett acquire)
{
  std::vector<targett> result;
  const goto_functiont *f = body_of(id);
  if(f == nullptr)
    return result;
  const auto &instructions = f->body.instructions;
  auto &predecessors = predecessors_of[id];
  if(predecessors.empty())
  {
    for(auto t = instructions.begin(); t != instructions.end(); ++t)
    {
      for(const auto &next : f->body.get_successors(t))
        predecessors[next].push_back(t);
    }
  }
  // the instructions from which the acquisition can be reached
  target_sett reaches{acquire};
  std::vector<targett> work{acquire};
  while(!work.empty())
  {
    const targett t = work.back();
    work.pop_back();
    const auto p = predecessors.find(t);
    if(p == predecessors.end())
      continue;
    for(const auto &before : p->second)
    {
      if(reaches.insert(before).second)
        work.push_back(before);
    }
  }
  for(const auto &t : reaches)
  {
    if(t == acquire || !t->is_goto() || t->condition().is_true())
      continue;
    const bool taken = reaches.count(t->get_target()) != 0;
    const bool fall_through =
      std::next(t) != instructions.end() && reaches.count(std::next(t)) != 0;
    if(taken != fall_through)
      result.push_back(t);
  }
  return result;
}

void censust::traverse(
  const function_infot &info,
  regiont &region,
  function_lockst &fl) const
{
  const goto_programt &body = info.function->body;
  // the variables that hold the result of the acquisition, for the
  // success edge
  std::map<irep_idt, typet> result_symbols;
  if(region.event.success.has_value())
  {
    const exprt &lhs = region.acquire->call_lhs();
    if(lhs.id() == ID_symbol)
      result_symbols[to_symbol_expr(lhs).identifier()] = lhs.type();
  }
  // the conditions of the jumps over the acquisition that the straight-line
  // code before it falls through: they are false in the region, if the
  // objects they read do not change (macros as Berkeley DB's MUTEX_LOCK and
  // MUTEX_UNLOCK test the same condition)
  std::vector<exprt> false_conditions;
  for(const auto &t : jumps_over(info, region.acquire))
    false_conditions.push_back(normalise(t->condition(), info, t));
  // (state false: the thread holds the lock; true: the lock was handed to
  // an asynchronous completion, which releases it)
  target_sett visited[2];
  std::vector<std::pair<targett, bool>> work{
    {std::next(region.acquire), false}};
  while(!work.empty())
  {
    const targett t = work.back().first;
    const bool handed_off = work.back().second;
    work.pop_back();
    if(t == body.instructions.end() || !visited[handed_off].insert(t).second)
      continue;
    if(t == region.acquire)
    {
      region.reacquired = true;
      continue;
    }
    const auto events = fl.events.find(t);
    bool released = false, hand_off = false, waited = false;
    if(events != fl.events.end())
    {
      for(const auto &event : events->second)
      {
        if(!same_lock(event, region.event))
          continue;
        if(event.operation == lock_operationt::RELEASE)
          released = true;
        else if(event.operation == lock_operationt::WAIT)
          region.waits = true;
        else if(event.operation == lock_operationt::HAND_OFF)
          hand_off = true;
        else if(event.operation == lock_operationt::WAIT_RELEASE && handed_off)
        {
          waited = true;
        }
      }
    }
    if(released)
    {
      if(
        std::find(region.releases.begin(), region.releases.end(), t) ==
        region.releases.end())
      {
        region.releases.push_back(t);
      }
      continue;
    }
    if(waited)
    {
      if(
        std::find(
          region.completion_waits.begin(), region.completion_waits.end(), t) ==
        region.completion_waits.end())
      {
        region.completion_waits.push_back(t);
      }
      continue;
    }
    if(t->is_end_function())
    {
      if(handed_off)
        region.completes = true;
      else
        region.escapes = true;
      continue;
    }
    if(
      hand_off &&
      std::find(region.hand_offs.begin(), region.hand_offs.end(), t) ==
        region.hand_offs.end())
    {
      region.hand_offs.push_back(t);
    }
    const bool next_state = handed_off || hand_off;
    region.body.insert(t);
    // copies of the result of a trylock
    if(
      !result_symbols.empty() && t->is_assign() &&
      t->assign_lhs().id() == ID_symbol)
    {
      const exprt rhs = skip_typecast(t->assign_rhs());
      if(
        rhs.id() == ID_symbol &&
        result_symbols.count(to_symbol_expr(rhs).identifier()) != 0)
      {
        result_symbols[to_symbol_expr(t->assign_lhs()).identifier()] =
          t->assign_lhs().type();
      }
    }
    if(
      t->is_goto() && !false_conditions.empty() &&
      std::find(
        false_conditions.begin(),
        false_conditions.end(),
        normalise(t->condition(), info, t)) != false_conditions.end())
    {
      work.emplace_back(std::next(t), next_state);
      continue;
    }
    // (a test whether a weak lock function exists, before the release)
    if(t->is_goto())
    {
      const auto exists = function_address_test(t->condition());
      if(exists.has_value())
      {
        work.emplace_back(*exists ? t->get_target() : std::next(t), next_state);
        continue;
      }
    }
    if(t->is_goto() && !result_symbols.empty())
    {
      std::map<irep_idt, exprt> map;
      for(const auto &s : symbols_of(t->condition()))
      {
        const auto r = result_symbols.find(s);
        if(r != result_symbols.end())
          map[s] = from_integer(*region.event.success, r->second);
      }
      if(!map.empty())
      {
        exprt condition = t->condition();
        substitute(condition, map);
        condition = simplify_expr(condition, ns);
        if(condition.is_true())
        {
          work.emplace_back(t->get_target(), next_state);
          continue;
        }
        if(condition.is_false())
        {
          work.emplace_back(std::next(t), next_state);
          continue;
        }
      }
    }
    for(const auto &next : body.get_successors(t))
      work.emplace_back(next, next_state);
  }
}

void censust::find_regions(const irep_idt &id, function_lockst &fl) const
{
  const function_infot &info = infos.at(id);
  // (in program order, so that reports do not depend on addresses)
  const goto_programt &body = info.function->body;
  for(auto t = body.instructions.begin(); t != body.instructions.end(); ++t)
  {
    const auto entry = fl.events.find(t);
    if(entry == fl.events.end())
      continue;
    for(const auto &event : entry->second)
    {
      if(!is_acquire(event.operation))
        continue;
      regiont region;
      region.acquire = t;
      region.event = event;
      traverse(info, region, fl);
      fl.regions.push_back(std::move(region));
    }
  }
  for(auto t = body.instructions.begin(); t != body.instructions.end(); ++t)
  {
    const auto entry = fl.events.find(t);
    if(entry == fl.events.end())
      continue;
    for(const auto &event : entry->second)
    {
      if(event.operation != lock_operationt::RELEASE)
        continue;
      bool closes = false;
      for(const auto &region : fl.regions)
      {
        if(
          same_lock(region.event, event) &&
          std::find(region.releases.begin(), region.releases.end(), t) !=
            region.releases.end())
        {
          closes = true;
        }
      }
      if(!closes)
        fl.unpaired_releases.emplace_back(t, event);
    }
  }
  for(auto t = body.instructions.begin(); t != body.instructions.end(); ++t)
  {
    const auto entry = fl.events.find(t);
    if(entry == fl.events.end())
      continue;
    for(const auto &event : entry->second)
    {
      if(event.operation != lock_operationt::HAND_OFF)
        continue;
      const bool own = std::any_of(
        fl.regions.begin(),
        fl.regions.end(),
        [&](const regiont &region)
        {
          return same_lock(region.event, event) &&
                 std::find(
                   region.hand_offs.begin(), region.hand_offs.end(), t) !=
                   region.hand_offs.end();
        });
      if(!own)
        fl.unpaired_hand_offs.emplace_back(t, event);
    }
  }
}

wrapper_summaryt
censust::summarise(const irep_idt &id, const function_lockst &fl) const
{
  wrapper_summaryt result;
  // a lock primitive's own implementation is described by the table;
  // wrappers are small (a large function that returns with a lock held,
  // or releases one it did not acquire, is reported, not summarised)
  const function_infot &info = infos.at(id);
  if(
    primitive(id) != nullptr ||
    info.function->body.instructions.size() > options.max_wrapper_instructions)
  {
    return result;
  }
  // (a function that returns with a lock held and also releases a lock
  // that closes none of its regions may release the same lock under
  // another name, as Berkeley DB's __lock_put through two pointers to one
  // region: neither is a wrapper)
  const bool unpaired = !fl.unpaired_releases.empty();
  const bool escaping = std::any_of(
    fl.regions.begin(),
    fl.regions.end(),
    [](const regiont &region) { return region.escapes; });
  // (a lock taken through another wrapper makes a wrapper only of a small
  // function: otherwise a function that misses one release would make all
  // its callers wrappers)
  const bool small = info.function->body.instructions.size() <=
                     options.max_indirect_wrapper_instructions;
  for(const auto &region : fl.regions)
  {
    // a wrapper acquires the lock and never releases it
    if(
      !region.escapes || !region.releases.empty() || unpaired ||
      (!region.event.via.empty() && !small))
    {
      continue;
    }
    if(!region.event.key.is_nil() && !expressible(region.event.key, info))
      continue;
    summary_lockt lock{
      region.event.key,
      region.event.operation,
      region.event.kind,
      region.event.domain,
      region.event.primitive,
      region.event.may_sleep};
    // (a try-acquisition is an acquisition for the caller: the wrapper
    // returned on the failure edge, or the caller tests it)
    if(is_try_acquire(lock.operation))
    {
      lock.operation = is_shared_acquire(lock.operation)
                         ? lock_operationt::ACQUIRE_READ
                         : lock_operationt::ACQUIRE;
    }
    if(
      std::find(result.acquires.begin(), result.acquires.end(), lock) ==
      result.acquires.end())
    {
      result.acquires.push_back(lock);
    }
  }
  // a function that hands its caller's lock to an asynchronous completion
  // on some path (and may release it on others, as ext4_read_bh_nowait,
  // which unlocks an up-to-date buffer and submits a read otherwise) hands
  // it off; if all paths that hand it off also wait for the release, it
  // releases it
  std::vector<exprt> handed_off;
  for(const auto &hand_off : fl.unpaired_hand_offs)
  {
    if(escaping)
      break;
    const lock_eventt &event = hand_off.second;
    if(!event.via.empty() && !small)
      continue;
    const bool own = std::any_of(
      fl.regions.begin(),
      fl.regions.end(),
      [&event](const regiont &region)
      { return region.event.key == event.key; });
    if(own || (!event.key.is_nil() && !expressible(event.key, info)))
      continue;
    if(
      std::find(handed_off.begin(), handed_off.end(), event.key) !=
      handed_off.end())
    {
      continue;
    }
    handed_off.push_back(event.key);
    summary_lockt lock{
      event.key,
      ends_handed_off(info, fl, event.key) ? lock_operationt::HAND_OFF
                                           : lock_operationt::RELEASE,
      event.kind,
      event.domain,
      event.primitive,
      event.may_sleep};
    if(
      std::find(result.releases.begin(), result.releases.end(), lock) ==
      result.releases.end())
    {
      result.releases.push_back(lock);
    }
  }
  for(const auto &release : fl.unpaired_releases)
  {
    if(escaping)
      break;
    const lock_eventt &event = release.second;
    if(
      std::find(handed_off.begin(), handed_off.end(), event.key) !=
      handed_off.end())
    {
      continue;
    }
    if(!event.via.empty() && !small)
      continue;
    // only if the function has no region of that lock
    bool own = false;
    for(const auto &region : fl.regions)
    {
      if(region.event.key == event.key)
        own = true;
    }
    if(own || (!event.key.is_nil() && !expressible(event.key, info)))
      continue;
    summary_lockt lock{
      event.key,
      event.operation,
      event.kind,
      event.domain,
      event.primitive,
      event.may_sleep};
    if(
      std::find(result.releases.begin(), result.releases.end(), lock) ==
      result.releases.end())
    {
      result.releases.push_back(lock);
    }
  }
  if(result.empty() && unpaired && escaping)
    return summarise_guarded(info, fl);
  // a function without regions that waits on a condition variable with a
  // lock of its caller (wrappers of pthread_cond_wait)
  if(fl.regions.empty() && fl.unpaired_releases.empty() && small)
  {
    for(const auto &entry : fl.events)
    {
      for(const auto &event : entry.second)
      {
        if(
          event.operation != lock_operationt::WAIT || event.key.is_nil() ||
          !expressible(event.key, info))
        {
          continue;
        }
        summary_lockt lock{
          event.key,
          event.operation,
          event.kind,
          event.domain,
          event.primitive,
          event.may_sleep};
        if(
          std::find(result.waits.begin(), result.waits.end(), lock) ==
          result.waits.end())
        {
          result.waits.push_back(std::move(lock));
        }
      }
    }
  }
  return result;
}

/// \return the condition on a parameter that \p condition is, if it
///   compares an unassigned parameter of \p info with a constant
static std::optional<guard_literalt>
guard_literal(const exprt &condition, const function_infot &info)
{
  bool equal = true;
  const exprt *c = &condition;
  while(c->id() == ID_not)
  {
    equal = !equal;
    c = &to_not_expr(*c).op();
  }
  if(c->id() != ID_equal && c->id() != ID_notequal)
    return {};
  if(c->id() == ID_notequal)
    equal = !equal;
  const auto &relation = to_binary_relation_expr(*c);
  const exprt *lhs = &skip_typecast(relation.lhs());
  const exprt *rhs = &skip_typecast(relation.rhs());
  if(lhs->is_constant())
    std::swap(lhs, rhs);
  if(lhs->id() != ID_symbol || !rhs->is_constant())
    return {};
  const irep_idt &p = to_symbol_expr(*lhs).identifier();
  if(info.parameters.count(p) == 0 || info.assigned_parameters.count(p) != 0)
    return {};
  const auto value = numeric_cast<mp_integer>(to_constant_expr(*rhs));
  if(!value.has_value())
    return {};
  return guard_literalt{p, *value, equal};
}

std::map<targett, std::set<guard_literalt>, goto_programt::target_less_than>
censust::parameter_guards(const function_infot &info) const
{
  // a forward analysis: the conditions that hold on all paths (the
  // intersection at joins), in program order until nothing changes
  using factst = std::set<guard_literalt>;
  std::map<targett, factst, goto_programt::target_less_than> in;
  const goto_programt &body = info.function->body;
  if(body.instructions.empty())
    return in;
  auto merge = [&in](targett t, const factst &facts)
  {
    const auto entry = in.find(t);
    if(entry == in.end())
    {
      in.emplace(t, facts);
      return true;
    }
    factst both;
    std::set_intersection(
      entry->second.begin(),
      entry->second.end(),
      facts.begin(),
      facts.end(),
      std::inserter(both, both.end()));
    if(both == entry->second)
      return false;
    entry->second = std::move(both);
    return true;
  };
  in.emplace(body.instructions.begin(), factst{});
  for(bool changed = true; changed;)
  {
    changed = false;
    for(auto t = body.instructions.begin(); t != body.instructions.end(); ++t)
    {
      const auto entry = in.find(t);
      if(entry == in.end() || t->is_end_function())
        continue;
      const factst facts = entry->second;
      if(t->is_goto())
      {
        const auto literal = guard_literal(t->condition(), info);
        factst taken = facts, fall = facts;
        if(literal.has_value())
        {
          taken.insert(*literal);
          guard_literalt negated = *literal;
          negated.equal = !negated.equal;
          fall.insert(negated);
        }
        changed |= merge(t->get_target(), taken);
        if(!t->condition().is_true())
          changed |= merge(std::next(t), fall);
      }
      else
        changed |= merge(std::next(t), facts);
    }
  }
  return in;
}

/// \return true if \p a and \p b cannot hold together
static bool contradict(
  const std::vector<guard_literalt> &a,
  const std::vector<guard_literalt> &b)
{
  for(const auto &x : a)
  {
    for(const auto &y : b)
    {
      if(x.parameter != y.parameter)
        continue;
      if(x.equal && y.equal && x.value != y.value)
        return true;
      if(x.equal != y.equal && x.value == y.value)
        return true;
    }
  }
  return false;
}

wrapper_summaryt censust::summarise_guarded(
  const function_infot &info,
  const function_lockst &fl) const
{
  // every lock operation that leaves the lock changed for the caller must
  // depend on the arguments, and an acquisition and a release of one lock
  // must exclude each other: LockBuffer(buffer, mode) is an acquisition
  // with a constant mode other than BUFFER_LOCK_UNLOCK, a release with it
  const bool small = info.function->body.instructions.size() <=
                     options.max_indirect_wrapper_instructions;
  const auto guards = parameter_guards(info);
  auto guard_at = [&guards](targett t)
  {
    const auto entry = guards.find(t);
    return entry == guards.end()
             ? std::vector<guard_literalt>{}
             : std::vector<guard_literalt>{
                 entry->second.begin(), entry->second.end()};
  };
  wrapper_summaryt result;
  for(const auto &region : fl.regions)
  {
    if(!region.escapes)
      continue;
    if(
      !region.releases.empty() || (!region.event.via.empty() && !small) ||
      region.event.key.is_nil() || !expressible(region.event.key, info))
    {
      return {};
    }
    summary_lockt lock{
      region.event.key,
      is_shared_acquire(region.event.operation) ? lock_operationt::ACQUIRE_READ
                                                : lock_operationt::ACQUIRE,
      region.event.kind,
      region.event.domain,
      region.event.primitive,
      region.event.may_sleep,
      guard_at(region.acquire)};
    if(lock.guard.empty())
      return {};
    if(
      std::find(result.acquires.begin(), result.acquires.end(), lock) ==
      result.acquires.end())
    {
      result.acquires.push_back(std::move(lock));
    }
  }
  for(const auto &release : fl.unpaired_releases)
  {
    const lock_eventt &event = release.second;
    if(
      event.operation != lock_operationt::RELEASE ||
      (!event.via.empty() && !small) || event.key.is_nil() ||
      !expressible(event.key, info))
    {
      return {};
    }
    summary_lockt lock{
      event.key,
      event.operation,
      event.kind,
      event.domain,
      event.primitive,
      event.may_sleep,
      guard_at(release.first)};
    if(lock.guard.empty())
      return {};
    if(
      std::find(result.releases.begin(), result.releases.end(), lock) ==
      result.releases.end())
    {
      result.releases.push_back(std::move(lock));
    }
  }
  for(const auto &a : result.acquires)
  {
    for(const auto &r : result.releases)
    {
      if(a.key == r.key && !contradict(a.guard, r.guard))
        return {};
    }
  }
  return result;
}

bool censust::ends_handed_off(
  const function_infot &info,
  const function_lockst &fl,
  const exprt &key) const
{
  // from the entry, with the caller's lock held: does a path reach the end
  // after handing the lock off, without a release or a wait for it?
  const goto_programt &body = info.function->body;
  target_sett visited[2];
  std::vector<std::pair<targett, bool>> work{
    {body.instructions.begin(), false}};
  while(!work.empty())
  {
    const targett t = work.back().first;
    const bool handed_off = work.back().second;
    work.pop_back();
    if(t == body.instructions.end() || !visited[handed_off].insert(t).second)
      continue;
    bool stop = false, hand_off = false;
    const auto events = fl.events.find(t);
    if(events != fl.events.end())
    {
      for(const auto &event : events->second)
      {
        if(event.key != key)
          continue;
        if(event.operation == lock_operationt::RELEASE)
          stop = true;
        else if(event.operation == lock_operationt::WAIT_RELEASE && handed_off)
          stop = true;
        else if(event.operation == lock_operationt::HAND_OFF)
          hand_off = true;
      }
    }
    if(stop)
      continue;
    if(t->is_end_function())
    {
      if(handed_off)
        return true;
      continue;
    }
    for(const auto &next : body.get_successors(t))
      work.emplace_back(next, handed_off || hand_off);
  }
  return false;
}

bool censust::is_wrapper_fragment(const irep_idt &id, const regiont &region)
  const
{
  const auto s = summaries.find(id);
  if(s == summaries.end() || !region.escapes || !region.releases.empty())
    return false;
  for(const auto &lock : s->second.acquires)
  {
    if(lock.key == region.event.key)
      return true;
  }
  return false;
}

void censust::find_event_semaphores()
{
  // (sem_init(sem, pshared, value); the kernel's sema_init(sem, value))
  static const std::map<irep_idt, std::size_t> initialisers = {
    {"sem_init", 2}, {"sema_init", 1}};
  for(const auto &entry : infos)
  {
    const auto &instructions = entry.second.function->body.instructions;
    for(auto t = instructions.begin(); t != instructions.end(); ++t)
    {
      const auto init = initialisers.find(without_link_suffix(callee_of(*t)));
      if(init == initialisers.end())
        continue;
      const auto &arguments = t->call_arguments();
      if(arguments.size() <= init->second)
        continue;
      const exprt value = simplify_expr(arguments[init->second], ns);
      if(!value.is_constant() || !value.is_zero())
        continue;
      const exprt key = normalise(arguments[0], entry.second, t);
      event_semaphores.insert(key);
      event_semaphore_classes.insert(lock_class(key, entry.second));
    }
  }
}

/// \return true if the identifier \p text has one of the words of
///   \p words (split at non-alphanumeric characters and lower-to-upper
///   case changes, compared in lower case)
static bool
has_word(const std::string &text, const std::set<std::string> &words)
{
  std::string word;
  auto ends_word = [&word, &words]()
  {
    const bool found = words.count(word) != 0;
    word.clear();
    return found;
  };
  for(std::size_t i = 0; i < text.size(); ++i)
  {
    const unsigned char c = static_cast<unsigned char>(text[i]);
    if(!std::isalnum(c))
    {
      if(ends_word())
        return true;
      continue;
    }
    if(
      std::isupper(c) && i > 0 &&
      std::islower(static_cast<unsigned char>(text[i - 1])) && ends_word())
    {
      return true;
    }
    word += static_cast<char>(std::tolower(c));
  }
  return ends_word();
}

bool censust::is_logging(const recordt &record) const
{
  static const std::set<std::string> log_words = {
    "log", "logs", "logging", "logger"};
  if(
    !has_word(record.region->event.text, log_words) &&
    !has_word(id2string(without_link_suffix(record.function)), log_words))
  {
    return false;
  }
  static const std::set<std::string> output = {
    "fprintf",
    "vfprintf",
    "__fprintf_chk",
    "__vfprintf_chk",
    "fputs",
    "fputc",
    "fwrite",
    "fflush",
    "printf",
    "vprintf",
    "__printf_chk",
    "__vprintf_chk",
    "puts",
    "putc",
    "putchar",
    "syslog",
    "vsyslog",
    "__syslog_chk",
    "__vsyslog_chk",
    "dprintf",
    "vdprintf",
    "__dprintf_chk",
    "perror",
    "g_print",
    "g_printerr",
    "g_log",
    "g_logv",
    "fputs_unlocked",
    "fwrite_unlocked",
    "write",
    "writev",
    "send",
    "sendto",
    "sendmsg"};
  // (the last callee of a work site "f -> g (file:line)")
  auto last_callee = [](const std::string &site)
  {
    const std::size_t arrow = site.rfind("-> ");
    std::string tail =
      arrow == std::string::npos ? site : site.substr(arrow + 3);
    const std::size_t end = tail.find_first_of(" :(");
    return end == std::string::npos ? tail : tail.substr(0, end);
  };
  bool output_found = false;
  for(const auto &w : record.facts.work)
  {
    switch(w.first)
    {
    case workt::CALLBACK:
    case workt::COPY:
    case workt::TRAVERSAL:
    case workt::ALLOCATION:
    case workt::LIBC_LOCK:
      break;
    case workt::IO:
    case workt::SLEEP:
    case workt::SYSCALL:
      if(output.count(last_callee(w.second.first)) == 0)
        return false;
      output_found = true;
      break;
    case workt::IO_SUBMIT:
    case workt::LOCK_WAIT:
      return false;
    }
  }
  return output_found || record.facts.work.count(workt::CALLBACK) != 0;
}

bool censust::is_signal_wait(const irep_idt &id, const regiont &region) const
{
  if(region.event.kind != lock_kindt::SEMAPHORE || region.event.key.is_nil())
    return false;
  if(
    event_semaphores.count(region.event.key) != 0 ||
    event_semaphore_classes.count(lock_class(region.event.key, infos.at(id))) !=
      0)
  {
    return true;
  }
  if(!region.releases.empty() || !region.hand_offs.empty())
    return false;
  for(const auto &events : locks_of(id).events)
  {
    for(const auto &event : events.second)
    {
      if(
        event.operation == lock_operationt::RELEASE &&
        same_lock(event, region.event))
      {
        return false;
      }
    }
  }
  return true;
}

void censust::find_thread_functions()
{
  // the start routines of the threads (as find_thread_functions of the
  // thread-modular pass on branch tautschnig/go), then their callees
  static const std::map<irep_idt, std::size_t> creators = {
    {"pthread_create", 2},
    {"thrd_create", 1},
    {"g_thread_new", 1},
    {"g_thread_try_new", 1},
    {"g_thread_create", 0},
    {"g_thread_pool_new", 0},
    {"uv_thread_create", 1},
    {"apr_thread_create", 2}};
  std::vector<irep_idt> work;
  for(const auto &f : goto_model.goto_functions.function_map)
  {
    for(const auto &instruction : f.second.body.instructions)
    {
      const auto creator = creators.find(callee_of(instruction));
      if(creator == creators.end())
        continue;
      const auto &arguments = instruction.call_arguments();
      if(creator->second >= arguments.size())
        continue;
      exprt start = skip_typecast(arguments[creator->second]);
      if(start.id() == ID_address_of)
        start = to_address_of_expr(start).object();
      if(start.id() == ID_symbol && start.type().id() == ID_code)
        work.push_back(to_symbol_expr(start).identifier());
    }
  }
  while(!work.empty())
  {
    const irep_idt id = work.back();
    work.pop_back();
    const goto_functiont *f = body_of(id);
    if(f == nullptr || !thread_functions.insert(id).second)
      continue;
    for(const auto &instruction : f->body.instructions)
    {
      const irep_idt callee = callee_of(instruction);
      if(!callee.empty())
        work.push_back(callee);
    }
  }
}

bool iterates(
  targett header,
  const natural_loopst::loopt &loop,
  const namespacet &ns);
std::string location_text(const source_locationt &location);

bool censust::is_init_root(const irep_idt &function) const
{
  const std::string section = function_section(function);
  if(section == ".init" || section == ".exit")
    return true;
  // (in the kernel, names say little: inode_init_always runs per inode)
  if(kernel)
    return false;
  // the words of the name, split at underscores and lower-to-upper case
  // changes: TclInitSubsystems, H5_term_library, Tcl_Finalize
  static const std::set<std::string> words = {
    "init",
    "initialize",
    "initialise",
    "initialization",
    "initialisation",
    "fini",
    "finalize",
    "finalise",
    "term",
    "terminate",
    "shutdown",
    "deinit",
    "uninit",
    "teardown",
    "atexit",
    "constructor",
    "destructor"};
  const std::string name = id2string(without_link_suffix(function));
  std::string word;
  auto ends_word = [&word]()
  {
    const bool found = words.count(word) != 0;
    word.clear();
    return found;
  };
  for(std::size_t i = 0; i < name.size(); ++i)
  {
    const unsigned char c = static_cast<unsigned char>(name[i]);
    if(!std::isalnum(c))
    {
      if(ends_word())
        return true;
      continue;
    }
    if(
      std::isupper(c) && i > 0 &&
      std::islower(static_cast<unsigned char>(name[i - 1])) && ends_word())
    {
      return true;
    }
    word += static_cast<char>(std::tolower(c));
  }
  return ends_word();
}

/// \return the words of the name of \p function in lower case, split at
///   characters that are not letters or digits and at changes from lower
///   to upper case (`ippDeleteAttribute`: ipp, delete, attribute), without
///   goto-cc's link suffixes
std::vector<std::string> name_words(const irep_idt &function)
{
  const std::string name = id2string(without_link_suffix(function));
  std::vector<std::string> words{std::string{}};
  for(std::size_t i = 0; i < name.size(); ++i)
  {
    const unsigned char c = static_cast<unsigned char>(name[i]);
    if(!std::isalnum(c))
    {
      if(!words.back().empty())
        words.emplace_back();
      continue;
    }
    if(
      std::isupper(c) && i > 0 &&
      std::islower(static_cast<unsigned char>(name[i - 1])) &&
      !words.back().empty())
    {
      words.emplace_back();
    }
    words.back() += static_cast<char>(std::tolower(c));
  }
  if(words.back().empty())
    words.pop_back();
  return words;
}

bool censust::is_setup_root(const irep_idt &function) const
{
  if(kernel)
    return false;
  static const std::set<std::string> setup = {
    "open", "load", "new", "create", "register", "attach", "setup", "install"};
  // (words after the verb that do not change what the function does)
  static const std::set<std::string> qualifiers = {
    "internal",
    "impl",
    "real",
    "common",
    "unix",
    "posix",
    "linux",
    "full",
    "ex",
    "sync",
    "locked",
    "unlocked",
    "priv",
    "private",
    "helper",
    "cb",
    "func",
    "fn"};
  std::vector<std::string> words = name_words(function);
  while(!words.empty() &&
        (words.back().empty() || qualifiers.count(words.back()) != 0 ||
         std::isdigit(static_cast<unsigned char>(words.back()[0]))))
  {
    words.pop_back();
  }
  if(words.empty())
    return false;
  if(setup.count(words.back()) != 0)
    return true;
  return words.size() >= 2 && words.back() == "signals" &&
         (words[words.size() - 2] == "handle" ||
          words[words.size() - 2] == "install");
}

bool censust::is_lifetime_root(const irep_idt &function) const
{
  if(kernel)
    return false;
  static const std::set<std::string> lifetime = {
    "free",
    "unref",
    "destroy",
    "finalize",
    "finalise",
    "dispose",
    "release",
    "delete",
    "del",
    "disconnect"};
  for(const auto &word : name_words(function))
  {
    // (also compounds such as ldap_memfree, ber_bvfree, xfree)
    if(
      lifetime.count(word) != 0 ||
      (word.size() > 4 &&
       (has_suffix(word, "free") || has_suffix(word, "unref"))))
    {
      return true;
    }
  }
  return false;
}

bool censust::in_loop(const irep_idt &id, targett t)
{
  auto entry = loop_instructions.find(id);
  if(entry == loop_instructions.end())
  {
    target_sett in;
    if(body_of(id) != nullptr)
    {
      for(const auto &loop : natural_loops(id).loop_map)
      {
        if(iterates(loop.first, loop.second, ns))
        {
          for(const auto &i : loop.second)
            in.insert(i);
        }
      }
    }
    entry = loop_instructions.emplace(id, std::move(in)).first;
  }
  return entry->second.count(t) != 0;
}

void censust::compute_call_graph()
{
  const auto &functions = goto_model.goto_functions.function_map;
  kernel = functions.count("start_kernel") != 0 ||
           functions.count(".init$$start_kernel") != 0;
  const auto main = functions.find("main");
  const bool library =
    !kernel && (main == functions.end() || !main->second.body_available());
  library_model = library;
  auto note_addresses = [this](const exprt &expr)
  {
    expr.visit_pre(
      [this](const exprt &e)
      {
        if(e.id() == ID_symbol && e.type().id() == ID_code)
          entries.insert(to_symbol_expr(e).identifier());
      });
  };
  for(const auto &f : functions)
  {
    if(!f.second.body_available())
      continue;
    const auto &instructions = f.second.body.instructions;
    for(auto t = instructions.begin(); t != instructions.end(); ++t)
    {
      if(t->is_function_call())
      {
        const irep_idt callee = callee_of(*t);
        if(!callee.empty())
          call_sites[callee].emplace_back(f.first, t);
        for(const auto &argument : t->call_arguments())
          note_addresses(argument);
        note_addresses(t->call_lhs());
      }
      else
        t->apply(note_addresses);
    }
    if(library)
    {
      const symbolt *symbol = goto_model.symbol_table.lookup(f.first);
      if(symbol != nullptr && !symbol->is_file_local)
        entries.insert(f.first);
    }
  }
  for(const auto &entry : goto_model.symbol_table.symbols)
  {
    const symbolt &symbol = entry.second;
    if(
      symbol.is_static_lifetime && !symbol.is_type &&
      symbol.type.id() != ID_code && symbol.value.is_not_nil())
    {
      note_addresses(symbol.value);
      if(kernel)
        note_members(symbol.value);
    }
  }
  // functions only called from initialisation or finalisation, or from
  // main outside its loops (a fixpoint)
  std::vector<irep_idt> candidates;
  for(const auto &f : functions)
  {
    if(!f.second.body_available())
      continue;
    if(is_init_root(f.first))
      init_only.insert(f.first);
    else if(entries.count(f.first) == 0 && call_sites.count(f.first) != 0)
      candidates.push_back(f.first);
  }
  for(bool changed = true; changed;)
  {
    changed = false;
    for(const auto &f : candidates)
    {
      if(init_only.count(f) != 0)
        continue;
      bool all = true;
      for(const auto &site : call_sites.at(f))
      {
        if(init_only.count(site.first) != 0)
          continue;
        if(site.first == "main" && !in_loop(site.first, site.second))
          continue;
        all = false;
        break;
      }
      if(all)
      {
        init_only.insert(f);
        changed = true;
      }
    }
  }
  // functions only called on set-up paths, the same way
  std::vector<irep_idt> setup_candidates;
  for(const auto &f : functions)
  {
    if(!f.second.body_available() || init_only.count(f.first) != 0)
      continue;
    if(is_setup_root(f.first))
      setup_only.insert(f.first);
    else if(entries.count(f.first) == 0 && call_sites.count(f.first) != 0)
      setup_candidates.push_back(f.first);
  }
  for(bool changed = !setup_only.empty(); changed;)
  {
    changed = false;
    for(const auto &f : setup_candidates)
    {
      if(setup_only.count(f) != 0)
        continue;
      bool all = true;
      for(const auto &site : call_sites.at(f))
      {
        if(
          setup_only.count(site.first) == 0 && init_only.count(site.first) == 0)
        {
          all = false;
          break;
        }
      }
      if(all)
      {
        setup_only.insert(f);
        changed = true;
      }
    }
  }
}

/// \return the function that \p e denotes (a function or its address)
irep_idt function_of(const exprt &e)
{
  const exprt *f = &skip_typecast(e);
  if(f->id() == ID_address_of)
    f = &skip_typecast(to_address_of_expr(*f).object());
  if(f->id() == ID_symbol && f->type().id() == ID_code)
    return to_symbol_expr(*f).identifier();
  return {};
}

void censust::note_members(const exprt &value)
{
  const exprt &e = skip_typecast(value);
  if(e.id() == ID_struct && e.type().id() == ID_struct_tag)
  {
    const struct_typet &type = ns.follow_tag(to_struct_tag_type(e.type()));
    const auto &components = type.components();
    for(std::size_t i = 0; i < components.size() && i < e.operands().size();
        ++i)
    {
      const irep_idt f = function_of(e.operands()[i]);
      if(!f.empty())
        ops_members[f].insert(components[i].get_name());
      else
        note_members(e.operands()[i]);
    }
  }
  else if(e.id() == ID_union && e.operands().size() == 1)
  {
    const irep_idt f = function_of(e.operands().front());
    if(!f.empty())
      ops_members[f].insert(to_union_expr(e).get_component_name());
    else
      note_members(e.operands().front());
  }
  else if(e.id() == ID_array)
  {
    for(const auto &op : e.operands())
      note_members(op);
  }
}

/// The kernel's entry points by system call name or by the member of an
/// operation table they are stored in: 1 data path, -1 control, 0 neither
int kernel_entry_class(const irep_idt &function, const std::set<irep_idt> &ops)
{
  // (the per-request operations: file and directory system calls, memory
  // mapping, futexes, polling, sockets; not set-up, process life cycle or
  // release paths)
  static const std::set<std::string> hot_syscalls = {
    "read",
    "write",
    "pread64",
    "pwrite64",
    "readv",
    "writev",
    "preadv",
    "pwritev",
    "preadv2",
    "pwritev2",
    "openat",
    "openat2",
    "close",
    "newfstatat",
    "newfstat",
    "fstat",
    "statx",
    "lseek",
    "getdents64",
    "mmap",
    "munmap",
    "mprotect",
    "brk",
    "madvise",
    "futex",
    "epoll_wait",
    "epoll_pwait",
    "epoll_pwait2",
    "epoll_ctl",
    "ppoll",
    "pselect6",
    "sendto",
    "recvfrom",
    "sendmsg",
    "recvmsg",
    "sendmmsg",
    "recvmmsg",
    "accept4",
    "fsync",
    "fdatasync",
    "unlinkat",
    "mkdirat",
    "renameat2",
    "linkat",
    "fchmodat",
    "fchownat",
    "utimensat",
    "faccessat",
    "faccessat2",
    "readlinkat",
    "io_uring_enter",
    "io_submit",
    "io_getevents",
    "splice",
    "sendfile64",
    "copy_file_range",
    "fallocate",
    "ftruncate",
    "getrandom",
    "fcntl",
    "getxattr",
    "fgetxattr"};
  static const std::set<std::string> hot_members = {
    "read_iter",   "write_iter",   "splice_read",    "splice_write",
    "llseek",      "fsync",        "create",         "lookup",
    "link",        "unlink",       "symlink",        "mkdir",
    "rmdir",       "rename",       "setattr",        "getattr",
    "permission",  "get_link",     "atomic_open",    "write_begin",
    "write_end",   "read_folio",   "readahead",      "writepages",
    "dirty_folio", "page_mkwrite", "fault",          "map_pages",
    "poll",        "sendmsg",      "recvmsg",        "ndo_start_xmit",
    "queue_rq",    "submit_bio",   "dirty_inode",    "d_revalidate",
    "d_hash",      "d_compare",    "iterate_shared", "update_time",
    "fallocate",   "uring_cmd",    "sendmsg_locked", "recvmsg_locked",
    "read_sock"};
  static const std::set<std::string> control_members = {
    "ioctl",
    "unlocked_ioctl",
    "compat_ioctl",
    "setsockopt",
    "getsockopt",
    "probe",
    "remove",
    "shutdown",
    "suspend",
    "resume",
    "freeze",
    "thaw",
    "restore",
    "poweroff",
    "runtime_suspend",
    "runtime_resume",
    "suspend_late",
    "resume_early",
    "suspend_noirq",
    "resume_noirq",
    "prepare",
    "show",
    "store",
    "init",
    "exit",
    "ndo_open",
    "ndo_stop",
    "ndo_set_rx_mode",
    "ndo_set_mac_address",
    "ndo_change_mtu",
    "ndo_eth_ioctl",
    "ndo_siocdevprivate",
    "doit",
    "dumpit",
    "notifier_call",
    "mount",
    "kill_sb",
    "fill_super",
    "get_tree",
    "reconfigure",
    "remount_fs",
    "put_super",
    "statfs",
    "show_options",
    "parse_param",
    "init_fs_context",
    "freeze_fs",
    "unfreeze_fs",
    "connect",
    "disconnect",
    "attach",
    "detach",
    "bind",
    "unbind",
    "set",
    "get",
    "write_raw",
    "read_raw",
    "pre_exit",
    "exit_batch",
    "exit_rtnl",
    "newlink",
    "dellink",
    "changelink",
    "setup",
    "validate",
    "cleanup",
    "start",
    "stop",
    "next",
    "open_device",
    "release_device",
    "config",
    "power_off"};
  std::string name = id2string(without_link_suffix(function));
  for(const char *prefix : {"__arm64_sys_", "__se_sys_", "__do_sys_"})
  {
    if(has_prefix(name, prefix))
      return hot_syscalls.count(name.substr(std::string{prefix}.size())) != 0
               ? 1
               : -1;
  }
  int result = 0;
  for(const auto &member : ops)
  {
    const std::string m = id2string(member);
    if(hot_members.count(m) != 0)
      return 1;
    if(control_members.count(m) != 0)
      result = -1;
  }
  return result;
}

void censust::frequency(recordt &record)
{
  const irep_idt &id = record.function;
  const regiont &region = *record.region;
  record.init_only = init_only.count(id) != 0;
  record.setup_only = !record.init_only && setup_only.count(id) != 0;
  if(!record.acquisition)
  {
    // the acquisition lies only on the miss sides of cache tests: the
    // per-object form of the once-guard (`if(zone->component) return;
    // lock(); ...`)
    const function_cache_testst &lazy = function_cache_tests(id);
    if(!lazy.tests.empty() && lazy.hit.count(region.acquire) == 0)
    {
      record.once_guard = true;
      record.lazy_acquisition =
        perf_cache_test_text(lazy.tests.front(), ns, id);
    }
    // a check of a global before the acquisition, which the region sets:
    // if(!cache) { lock(); if(!cache) cache = create(); unlock(); }, or
    // with an early return, also of a static local variable (rdma-core's
    // rs_configure: static int init; if(init) return; lock(&mut); ...)
    std::set<irep_idt> guards;
    std::vector<targett> tests = jumps_over(infos.at(id), region.acquire);
    for(const auto &t : deciding_branches(id, region.acquire))
      tests.push_back(t);
    for(const auto &t : tests)
    {
      for(const auto &v : symbols_of(t->condition()))
      {
        const symbolt *symbol = goto_model.symbol_table.lookup(v);
        if(symbol != nullptr && symbol->is_static_lifetime)
          guards.insert(v);
      }
    }
    for(const auto &t : region.body)
    {
      if(guards.empty() || record.once_guard)
        break;
      const exprt *lhs = t->is_assign()          ? &t->assign_lhs()
                         : t->is_function_call() ? &t->call_lhs()
                                                 : nullptr;
      if(lhs == nullptr || lhs->is_nil())
        continue;
      const exprt &root = perf_lhs_root(*lhs);
      record.once_guard |= root.id() == ID_symbol &&
                           guards.count(to_symbol_expr(root).identifier()) != 0;
    }
  }
  // callers, a few levels up: a call in a loop, an entry point (for the
  // kernel: whether a data-path or control entry calls it)
  const std::size_t max_depth = 3;
  const std::size_t max_seen = kernel ? 1000 : 200;
  std::set<irep_idt> seen{id};
  std::vector<std::pair<irep_idt, std::size_t>> queue{{id, 0}};
  for(std::size_t next = 0; next < queue.size() && seen.size() < max_seen;
      ++next)
  {
    const irep_idt f = queue[next].first;
    const std::size_t depth = queue[next].second;
    auto entry_text = [&f, depth](const std::string &what)
    {
      return what + id2string(without_link_suffix(f)) +
             (depth == 0 ? std::string{}
                         : " (" + std::to_string(depth) + " calls up)");
    };
    if(record.entry.empty() && entries.count(f) != 0 && depth <= 3)
      record.entry = entry_text("");
    if(!client_loops.empty() && entries.count(f) != 0 && depth <= 3)
    {
      const auto clients = client_loops.find(id2string(without_link_suffix(f)));
      if(clients != client_loops.end())
      {
        if(record.client_entry.empty())
          record.client_entry = entry_text("");
        record.client_packages.insert(
          clients->second.begin(), clients->second.end());
      }
    }
    if(kernel && depth <= 3)
    {
      static const std::set<irep_idt> none;
      const auto members = ops_members.find(f);
      const int c = kernel_entry_class(
        f, members == ops_members.end() ? none : members->second);
      std::string as;
      if(members != ops_members.end() && !members->second.empty())
        as = id2string(*members->second.begin()) + ": ";
      if(c > 0 && record.data_path.empty())
        record.data_path = entry_text(as);
      else if(c < 0 && record.control_path.empty())
        record.control_path = entry_text(as);
      if(!record.data_path.empty() && !record.called_in_loop.empty())
        break;
    }
    else if(
      !record.entry.empty() && !record.called_in_loop.empty() &&
      client_loops.empty())
    {
      break;
    }
    const auto sites = call_sites.find(f);
    if(depth >= max_depth || sites == call_sites.end())
      continue;
    for(const auto &site : sites->second)
    {
      if(init_only.count(site.first) != 0)
        continue;
      if(
        record.called_in_loop.empty() && depth < 3 &&
        in_loop(site.first, site.second))
      {
        record.called_in_loop = id2string(site.first) + " (" +
                                location_text(site.second->source_location()) +
                                ")";
      }
      if(seen.insert(site.first).second)
        queue.emplace_back(site.first, depth + 1);
    }
  }
}

std::optional<bool> censust::null_guard_jump(
  const exprt &condition,
  const function_infot &info) const
{
  const exprt &c = skip_typecast(condition);
  auto guard = [this, &info](const exprt &e)
  {
    const exprt &p = skip_typecast(e);
    if(p.id() != ID_symbol)
      return false;
    const irep_idt &name = to_symbol_expr(p).identifier();
    if(info.parameters.count(name) != 0)
      return info.assigned_parameters.count(name) == 0;
    // (a global table that exists once something was registered)
    const symbolt *symbol = goto_model.symbol_table.lookup(name);
    return symbol != nullptr && symbol->is_static_lifetime &&
           p.type().id() == ID_pointer;
  };
  auto null = [](const exprt &e)
  {
    const exprt &z = skip_typecast(e);
    return z.is_constant() &&
           (z.is_zero() || to_constant_expr(z).is_null_pointer());
  };
  if(c.id() == ID_not)
  {
    const auto inner = null_guard_jump(to_not_expr(c).op(), info);
    if(inner.has_value())
      return !*inner;
    return {};
  }
  if(c.id() == ID_equal || c.id() == ID_notequal)
  {
    const auto &b = to_binary_expr(c);
    if((guard(b.lhs()) && null(b.rhs())) || (guard(b.rhs()) && null(b.lhs())))
      return c.id() == ID_equal;
    return {};
  }
  if(guard(c))
    return false;
  return {};
}

bool censust::acquired_on_every_path(const irep_idt &id, targett acquire)
{
  const goto_functiont *f = body_of(id);
  const auto info = infos.find(id);
  if(f == nullptr || info == infos.end())
    return false;
  const auto &instructions = f->body.instructions;
  const target_sett &cold = cold_instructions(id);
  target_sett seen;
  std::vector<targett> work{instructions.begin()};
  while(!work.empty())
  {
    const targett t = work.back();
    work.pop_back();
    if(t == acquire || cold.count(t) != 0 || !seen.insert(t).second)
      continue;
    if(t->is_end_function())
      return false;
    if(t->is_function_call())
    {
      // (a path that reports an error, as g_return_if_fail's)
      const irep_idt callee = callee_of(*t);
      if(!callee.empty() && is_cold(callee) && !is_one_time(callee))
        continue;
    }
    // (the edge of an argument check, `if(!object) return;`, or of a check
    // that a global table exists)
    std::optional<targett> skip;
    if(t->is_goto() && !t->condition().is_true())
    {
      const auto taken = null_guard_jump(t->condition(), info->second);
      if(taken.has_value())
        skip = *taken ? t->get_target() : std::next(t);
    }
    for(const auto &next : f->body.get_successors(t))
    {
      if(next != instructions.end() && (!skip.has_value() || next != *skip))
        work.push_back(next);
    }
  }
  return true;
}

void censust::object_path(recordt &record)
{
  const regiont &region = *record.region;
  const bool global = record.scope == scopet::GLOBAL ||
                      record.scope == scopet::GLOBAL_POINTER ||
                      record.scope == scopet::GLOBAL_ARRAY;
  if(
    kernel || record.acquisition || !global || region.escapes ||
    region.releases.empty() || record.init_only || record.setup_only ||
    record.once_guard || record.signal_wait || is_cold(record.function) ||
    !acquired_on_every_path(record.function, region.acquire))
  {
    return;
  }
  // the function and its callers to three calls, nearest first (as in
  // frequency)
  const std::size_t max_depth = 3;
  const std::size_t max_seen = 200;
  std::set<irep_idt> seen{record.function};
  std::vector<std::pair<irep_idt, std::size_t>> queue{{record.function, 0}};
  for(std::size_t next = 0; next < queue.size() && seen.size() < max_seen;
      ++next)
  {
    const irep_idt f = queue[next].first;
    const std::size_t depth = queue[next].second;
    if(entries.count(f) != 0 && is_lifetime_root(f))
    {
      const std::string name = id2string(without_link_suffix(f));
      if(record.object_path.empty())
      {
        record.object_path =
          name + (depth == 0 ? std::string{}
                             : " (" + std::to_string(depth) + " calls up)");
      }
      const auto clients = client_loops.find(name);
      if(clients != client_loops.end())
      {
        record.object_clients.insert(
          clients->second.begin(), clients->second.end());
      }
    }
    const auto sites = call_sites.find(f);
    if(depth >= max_depth || sites == call_sites.end())
      continue;
    for(const auto &site : sites->second)
    {
      if(init_only.count(site.first) == 0 && seen.insert(site.first).second)
        queue.emplace_back(site.first, depth + 1);
    }
  }
  if(record.object_path.empty())
    return;
  const auto start = std::next(region.acquire);
  if(region.body.count(start) == 0)
    return;
  const auto test = perf_find_empty_test(
    body_of(record.function)->body,
    region.body,
    start,
    ns,
    no_fill(record.function));
  if(test.has_value())
    record.empty_test = perf_empty_test_text(*test, ns, record.function);
}

/// \return true if \p loop (with header \p header) can iterate: some
///   jump back to the header has a condition that does not simplify to
///   false (the `do { ... } while(0)` of macros, `IF 0 != 0 THEN GOTO`, is
///   no loop)
bool iterates(
  targett header,
  const natural_loopst::loopt &loop,
  const namespacet &ns)
{
  for(const auto &t : loop)
  {
    if(
      t->is_backwards_goto() && t->get_target() == header &&
      !simplify_expr(t->condition(), ns).is_false())
    {
      return true;
    }
  }
  return false;
}

const natural_loopst &censust::natural_loops(const irep_idt &id)
{
  auto &entry = loops_of[id];
  if(entry == nullptr)
  {
    entry = std::make_unique<natural_loopst>();
    (*entry)(body_of(id)->body);
  }
  return *entry;
}

loop_classt censust::classify_loop(
  const irep_idt &id,
  targett header,
  std::string &bound_text,
  bound_exprt &bound)
{
  bound = bound_exprt::infinity();
  auto unknown = [&](const std::string &reason)
  {
    bound_text = "unknown (" + reason + ")";
    ++unknown_loop_reasons[reason];
    return loop_classt::UNKNOWN;
  };
  if(!options.loop_bounds)
    return unknown("no bound analysis");
  if(bound_seconds > options.bound_total_budget)
    return unknown("time budget");
  if(body_of(id)->body.instructions.size() > options.bound_max_instructions)
    return unknown("function too large");
  if(bounds == nullptr)
  {
    loop_bound_optionst bound_options;
    bound_options.time_budget_seconds = options.bound_time_budget;
    bounds = std::make_unique<loop_bound_analysist>(
      goto_model, bound_options, null_handler);
  }
  const auto start = std::chrono::steady_clock::now();
  const loop_boundt *loop = nullptr;
  std::string failure;
  try
  {
    loop = bounds->loop_bound(id, header);
    if(loop == nullptr)
    {
      failure = bounds->analyse(id).error;
      if(failure.empty())
        failure = "loop not found";
    }
  }
  catch(const std::exception &e)
  {
    failure = std::string{"exception: "} + e.what();
  }
  catch(...)
  {
    failure = "exception";
  }
  bound_seconds +=
    std::chrono::duration<double>(std::chrono::steady_clock::now() - start)
      .count();
  if(loop == nullptr)
    return unknown(failure.substr(0, 60));
  std::ostringstream out;
  if(loop->is_bounded())
  {
    bound = loop->bound;
    out << loop->bound;
    bound_text = out.str();
    return loop->bound.is_constant() ? loop_classt::CONSTANT
                                     : loop_classt::SYMBOLIC;
  }
  if(loop->per_entry_bound.has_value() && !loop->per_entry_bound->is_infinity())
  {
    bound = *loop->per_entry_bound;
    out << *loop->per_entry_bound << " per entry";
    bound_text = out.str();
    return loop->per_entry_bound->is_constant() ? loop_classt::CONSTANT
                                                : loop_classt::SYMBOLIC;
  }
  bound_text = "unbounded";
  return loop_classt::UNBOUNDED;
}

std::string location_text(const source_locationt &location)
{
  std::string result = id2string(location.get_file());
  if(!location.get_line().empty())
    result += ":" + id2string(location.get_line());
  return result.empty() ? "<unknown>" : result;
}

bool censust::is_cold(const irep_idt &callee) const
{
  static const std::set<irep_idt> cold = []
  {
    std::set<irep_idt> result;
    std::istringstream names{
      "abort exit _exit _Exit quick_exit __assert_fail __assert_perror_fail "
      "__assert __stack_chk_fail __chk_fail __fortify_fail err errx verr "
      "verrx warn warnx vwarn vwarnx perror error error_at_line g_log g_logv "
      "g_log_structured g_log_structured_array g_log_structured_standard "
      "g_return_if_fail_warning g_warn_message g_assertion_message "
      "g_assertion_message_expr g_assertion_message_cmpstr "
      "g_assertion_message_cmpint g_assertion_message_cmpnum "
      "g_assertion_message_error g_critical g_error g_warning g_abort "
      "ERR_new ERR_set_debug ERR_set_error ERR_vset_error ERR_put_error "
      "ERR_raise ERR_raise_data ERR_add_error_data ERR_add_error_txt "
      "OPENSSL_die sqlite3_log sqlite3ErrorWithMsg sqlite3ReportError "
      "sqlite3CorruptError sqlite3MisuseError sqlite3CantopenError "
      "errstart errstart_cold errfinish elog_start elog_finish errmsg "
      "errmsg_internal errdetail errhint errcode ExceptionalCondition "
      "pg_re_throw Curl_failf Curl_infof Curl_trc_cf_infof ap_log_error_ "
      "ap_log_rerror_ ap_log_perror_ ap_log_cerror_ ap_log_cserror_ "
      "ngx_log_error_core ngx_log_debug_core "
      "Tcl_Panic Tcl_PanicVA panic BUG __warn_printk printk _printk"};
    std::string name;
    while(names >> name)
      result.insert(name);
    return result;
  }();
  if(cold.count(without_link_suffix(callee)) != 0 || is_one_time(callee))
    return true;
  // (the C front end records _Noreturn and __attribute__((noreturn)) on
  // the return type)
  const symbolt *symbol = goto_model.symbol_table.lookup(callee);
  return symbol != nullptr && symbol->type.id() == ID_code &&
         (symbol->type.get_bool(ID_C_noreturn) ||
          to_code_type(symbol->type).return_type().get_bool(ID_C_noreturn));
}

bool censust::is_one_time(const irep_idt &callee) const
{
  // (after the first call, a check of a flag)
  static const std::set<irep_idt> once = {
    "pthread_once",
    "call_once",
    "__pthread_once",
    "g_once_impl",
    "g_once_init_enter",
    "g_once_init_enter_impl",
    "g_once_init_enter_pointer",
    "g_once_init_leave",
    "g_once_init_leave_pointer",
    "CRYPTO_THREAD_run_once"};
  if(once.count(without_link_suffix(callee)) != 0)
    return true;
  // (GObject's type functions register the type once)
  return has_suffix(id2string(callee), "_get_type");
}

bool censust::is_noreturn(const irep_idt &callee) const
{
  static const std::set<irep_idt> names = []
  {
    std::set<irep_idt> result;
    std::istringstream list{
      "abort exit _exit _Exit quick_exit __assert_fail __assert_perror_fail "
      "__assert __stack_chk_fail __chk_fail __fortify_fail err errx verr "
      "verrx g_abort g_assertion_message_expr g_assertion_message_cmpstr "
      "g_assertion_message_cmpint g_assertion_message_cmpnum "
      "g_assertion_message_error OPENSSL_die ExceptionalCondition "
      "pg_re_throw Tcl_Panic Tcl_PanicVA panic BUG longjmp siglongjmp "
      "_longjmp __longjmp_chk pthread_exit __builtin_trap "
      "__builtin_unreachable"};
    std::string name;
    while(list >> name)
      result.insert(name);
    return result;
  }();
  if(names.count(without_link_suffix(callee)) != 0)
    return true;
  const symbolt *symbol = goto_model.symbol_table.lookup(callee);
  return symbol != nullptr && symbol->type.id() == ID_code &&
         (symbol->type.get_bool(ID_C_noreturn) ||
          to_code_type(symbol->type).return_type().get_bool(ID_C_noreturn));
}

const target_sett &censust::cold_instructions(const irep_idt &id)
{
  const auto known = cold_of.find(id);
  if(known != cold_of.end())
    return known->second;
  target_sett cold;
  const goto_functiont *f = body_of(id);
  if(f != nullptr)
  {
    // (the least fixpoint: a noreturn call, or an instruction all of whose
    // successors are cold; a loop without such a call is never cold)
    const auto &instructions = f->body.instructions;
    for(bool changed = true; changed;)
    {
      changed = false;
      for(auto it = instructions.end(); it != instructions.begin();)
      {
        --it;
        const targett t = it;
        if(cold.count(t) != 0)
          continue;
        bool is_cold_here = false;
        if(t->is_function_call())
        {
          const irep_idt callee = callee_of(*t);
          is_cold_here = !callee.empty() && is_noreturn(callee);
        }
        else if(t->is_assume())
          is_cold_here = simplify_expr(t->condition(), ns).is_false();
        if(!is_cold_here && !t->is_end_function())
        {
          const auto successors = f->body.get_successors(t);
          is_cold_here = !successors.empty();
          for(const auto &next : successors)
          {
            if(next == instructions.end() || cold.count(next) == 0)
            {
              is_cold_here = false;
              break;
            }
          }
        }
        if(is_cold_here)
        {
          cold.insert(t);
          changed = true;
        }
      }
    }
  }
  return cold_of[id] = std::move(cold);
}

std::string censust::callback_kind(const irep_idt &id, targett t) const
{
  const exprt &function = skip_typecast(t->call_function());
  if(function.id() != ID_dereference)
    return {};
  const auto info = infos.find(id);
  if(info == infos.end())
    return {};
  const exprt pointer =
    normalise(to_dereference_expr(function).pointer(), info->second, t);
  bool parameter = false, registered = false;
  pointer.visit_pre(
    [&](const exprt &e)
    {
      if(e.id() != ID_symbol || e.find(call_result_attribute()).is_not_nil())
        return;
      const irep_idt &name = to_symbol_expr(e).identifier();
      if(info->second.parameters.count(name) != 0)
      {
        parameter = true;
        return;
      }
      const symbolt *symbol = goto_model.symbol_table.lookup(name);
      if(
        symbol != nullptr && symbol->is_static_lifetime &&
        !symbol->type.get_bool(ID_C_constant))
      {
        registered = true;
      }
    });
  if(!parameter && !registered)
    return {};
  return std::string{parameter ? "parameter" : "registered"} +
         " callback: " + text(pointer, id);
}

void censust::classify_call(
  const irep_idt &id,
  targett t,
  const regiont *region,
  own_factst &facts) const
{
  const irep_idt callee = callee_of(*t);
  const source_locationt &location = t->source_location();
  const auto &fl = locks_of(id);
  const auto events = fl.events.find(t);
  auto add_work = [&facts](workt w, const std::string &text)
  {
    if(facts.work.count(w) == 0)
      facts.work[w] = text;
  };
  if(events != fl.events.end())
  {
    // (the lock operations of a wrapper whose operations depend on its
    // arguments are its callers' events: in its body, the branches for
    // other arguments are not other locks)
    const auto own = summaries.find(id);
    if(region == nullptr && own != summaries.end() && own->second.guarded())
      return;
    bool wrapper = false;
    for(const auto &event : events->second)
    {
      const std::string call = (event.via.empty() ? id2string(event.primitive)
                                                  : id2string(event.via)) +
                               " (" + location_text(location) + ")";
      // (a wrapper of a condition wait is the wait: its other code runs
      // on error paths)
      wrapper |= !event.via.empty() && event.operation != lock_operationt::WAIT;
      if(region != nullptr && event.key == region->event.key)
      {
        // (the region's own lock, given to I/O that releases it)
        if(event.operation == lock_operationt::HAND_OFF)
          add_work(workt::IO_SUBMIT, "hands the lock to I/O: " + call);
        continue;
      }
      if(is_acquire(event.operation))
      {
        if(facts.locks.size() < 5)
          facts.locks.push_back(
            event.text + " (" + location_text(location) + ")");
        if(event.may_sleep && !is_try_acquire(event.operation))
          add_work(workt::LOCK_WAIT, event.text + ": " + call);
      }
      else if(event.operation == lock_operationt::WAIT)
        add_work(
          workt::SLEEP,
          id2string(event.primitive) + " on another lock (" +
            location_text(location) + ")");
      else if(event.operation == lock_operationt::HAND_OFF)
        add_work(workt::IO_SUBMIT, call);
      else if(event.operation == lock_operationt::WAIT_RELEASE)
      {
        add_work(workt::SLEEP, "waits for I/O: " + call);
        add_work(workt::IO, "waits for I/O: " + call);
      }
    }
    // (the code of a lock wrapper runs with the region's lock held)
    if(wrapper && !callee.empty() && body_of(callee) != nullptr)
      facts.callees.push_back(callee);
    return;
  }
  if(callee.empty())
  {
    const std::string kind = callback_kind(id, t);
    if(!kind.empty())
      add_work(workt::CALLBACK, kind + " (" + location_text(location) + ")");
    else
      facts.unknown_calls.insert("<indirect>");
    return;
  }
  if(primitive(callee) != nullptr)
    return;
  if(is_cold(callee))
  {
    ++facts.cold_calls;
    return;
  }
  // (the work table takes precedence over a body: the Linux kernel's
  // schedule() or kmalloc() are in the model; a program's static function
  // of the same name is its own)
  const symbolt *callee_symbol = goto_model.symbol_table.lookup(callee);
  if(
    body_of(callee) != nullptr &&
    (!in_work_table(callee) ||
     (callee_symbol != nullptr && callee_symbol->is_file_local &&
      function_section(callee).empty())))
  {
    facts.callees.push_back(callee);
    return;
  }
  const std::set<workt> work = library_work(callee, t->call_arguments(), ns);
  for(const auto &w : work)
  {
    add_work(
      w,
      id2string(without_link_suffix(callee)) + " (" + location_text(location) +
        ")");
  }
  if(work.empty() && !is_known_cheap(callee))
    facts.unknown_calls.insert(callee);
}

std::function<bool(targett)> censust::no_fill(const irep_idt &id) const
{
  const function_lockst &fl = locks_of(id);
  return [this, &fl](targett t)
  {
    if(fl.events.count(t) != 0)
      return true;
    const irep_idt callee = callee_of(*t);
    return !callee.empty() && (primitive(callee) != nullptr || is_cold(callee));
  };
}

const censust::function_cache_testst &
censust::function_cache_tests(const irep_idt &id)
{
  const auto known = cache_tests_of.find(id);
  if(known != cache_tests_of.end())
    return known->second;
  function_cache_testst result;
  const goto_functiont *f = body_of(id);
  if(
    f != nullptr && !f->body.instructions.empty() &&
    f->body.instructions.size() <= max_lazy_instructions)
  {
    const auto start = f->body.instructions.begin();
    result.tests =
      perf_find_cache_tests(f->body, nullptr, start, ns, no_fill(id));
    if(!result.tests.empty())
      result.hit = perf_hit_path(f->body, nullptr, start, result.tests);
  }
  return cache_tests_of[id] = std::move(result);
}

const own_factst &censust::own_facts(const irep_idt &id)
{
  const auto found = function_facts.find(id);
  if(found != function_facts.end())
    return found->second;
  own_factst facts;
  const goto_functiont *f = body_of(id);
  if(f != nullptr)
  {
    facts.instructions = f->body.instructions.size();
    const target_sett &cold = cold_instructions(id);
    // (the miss sides of cache tests run once per object or key)
    const function_cache_testst &lazy = function_cache_tests(id);
    for(const auto &test : lazy.tests)
    {
      if(facts.lazy_tests.size() < 3)
        facts.lazy_tests.push_back(perf_cache_test_text(test, ns, id));
    }
    auto on_miss_side = [&lazy](targett t)
    { return !lazy.tests.empty() && lazy.hit.count(t) == 0; };
    for(auto t = f->body.instructions.begin(); t != f->body.instructions.end();
        ++t)
    {
      if(!t->is_function_call())
        continue;
      // (the calls of a block that ends in abort() are its error report)
      if(cold.count(t) != 0)
        ++facts.cold_calls;
      else if(on_miss_side(t))
        ++facts.lazy_calls;
      else
        classify_call(id, t, nullptr, facts);
    }
    for(const auto &loop : natural_loops(id).loop_map)
    {
      if(
        !iterates(loop.first, loop.second, ns) || cold.count(loop.first) != 0 ||
        on_miss_side(loop.first))
      {
        continue;
      }
      std::string bound_text;
      bound_exprt bound = bound_exprt::infinity();
      const loop_classt c = classify_loop(id, loop.first, bound_text, bound);
      ++facts.loops[c];
      if(
        (c == loop_classt::SYMBOLIC || c == loop_classt::UNBOUNDED) &&
        facts.loop_bounds.size() < 3)
      {
        facts.loop_bounds.push_back(
          location_text(loop.first->source_location()) + ": " + bound_text);
      }
    }
    for(const auto &region : locks_of(id).regions)
    {
      std::set<const regiont *> visiting;
      facts.lock_depth =
        std::max(facts.lock_depth, region_depth(id, region, visiting));
    }
    // global locks that a path from the entry releases before acquiring
    // them (the caller's lock: also wait_event_lock_irq(), which unlocks,
    // sleeps and locks again in a loop)
    const auto info = infos.find(id);
    const auto &events = locks_of(id).events;
    std::vector<exprt> keys;
    for(const auto &e : events)
    {
      for(const auto &event : e.second)
      {
        if(
          event.operation == lock_operationt::RELEASE && !event.key.is_nil() &&
          info != infos.end() && expressible(event.key, info->second) &&
          std::find(keys.begin(), keys.end(), event.key) == keys.end())
        {
          keys.push_back(event.key);
        }
      }
    }
    for(const auto &key : keys)
    {
      target_sett visited;
      std::vector<targett> work{f->body.instructions.begin()};
      bool released = false;
      while(!work.empty() && !released)
      {
        const targett t = work.back();
        work.pop_back();
        if(t == f->body.instructions.end() || !visited.insert(t).second)
          continue;
        const auto e = events.find(t);
        bool acquired = false;
        if(e != events.end())
        {
          for(const auto &event : e->second)
          {
            if(event.key != key)
              continue;
            released |= event.operation == lock_operationt::RELEASE;
            acquired |= is_acquire(event.operation);
          }
        }
        if(released || acquired)
          continue;
        for(const auto &next : f->body.get_successors(t))
          work.push_back(next);
      }
      if(released)
        facts.releases_global.push_back(key);
    }
  }
  return function_facts[id] = std::move(facts);
}

std::size_t censust::region_depth(
  const irep_idt &id,
  const regiont &region,
  std::set<const regiont *> &visiting) const
{
  // (memoised: may-extents of many locks in one function can contain each
  // other's acquisitions, and the paths through them are exponential; a
  // cycle counts once)
  const auto known = depths.find(&region);
  if(known != depths.end())
    return known->second;
  if(!visiting.insert(&region).second)
    return 0;
  std::size_t inner = 0;
  for(const auto &other : locks_of(id).regions)
  {
    if(&other != &region && region.body.count(other.acquire) != 0)
      inner = std::max(inner, region_depth(id, other, visiting));
  }
  visiting.erase(&region);
  depths[&region] = 1 + inner;
  return 1 + inner;
}

factst censust::region_facts(const irep_idt &id, const regiont &region)
{
  // what the region's own instructions do
  own_factst own;
  factst facts;
  const goto_programt &body = body_of(id)->body;
  const target_sett &cold = cold_instructions(id);
  std::vector<std::pair<irep_idt, std::string>> first_level;
  for(auto t = body.instructions.begin(); t != body.instructions.end(); ++t)
  {
    if(region.body.count(t) == 0 || !t->is_function_call())
      continue;
    ++facts.calls;
    if(cold.count(t) != 0)
    {
      ++own.cold_calls;
      continue;
    }
    const std::size_t callees_before = own.callees.size();
    const std::size_t work_before = own.work.size();
    classify_call(id, t, &region, own);
    if(own.work.size() != work_before && !facts.site.has_value())
      facts.site = t->source_location();
    if(own.callees.size() != callees_before)
    {
      // (a callee that drops this region's lock, with the arguments of
      // this call for its parameters, does its work without it)
      const irep_idt callee = own.callees.back();
      const auto callee_info = infos.find(callee);
      bool drops = false;
      if(callee_info != infos.end() && !region.event.key.is_nil())
      {
        std::map<irep_idt, exprt> map;
        const auto &parameters =
          callee_info->second.function->parameter_identifiers;
        const auto &arguments = t->call_arguments();
        for(std::size_t i = 0; i < parameters.size() && i < arguments.size();
            ++i)
        {
          map[parameters[i]] = normalise(arguments[i], infos.at(id), t);
        }
        for(exprt key : own_facts(callee).releases_global)
        {
          substitute(key, map);
          drops |= fold_address_of(key, ns) == region.event.key;
        }
      }
      if(drops)
        own.callees.pop_back();
      else
      {
        first_level.emplace_back(callee, location_text(t->source_location()));
      }
    }
  }
  // (a release wrapper runs with the lock held until it releases it, as
  // ext4_read_bh, which submits the read and waits for it)
  for(const auto &release : region.releases)
  {
    const auto events = locks_of(id).events.find(release);
    if(events == locks_of(id).events.end())
      continue;
    for(const auto &event : events->second)
    {
      if(
        event.key == region.event.key && !event.via.empty() &&
        body_of(event.via) != nullptr)
      {
        first_level.emplace_back(
          event.via, location_text(release->source_location()));
        break;
      }
    }
  }
  for(const auto &wait : region.completion_waits)
  {
    if(own.work.count(workt::SLEEP) == 0)
    {
      own.work[workt::SLEEP] =
        "waits for the I/O that holds the lock: " +
        id2string(without_link_suffix(callee_of(*wait))) + " (" +
        location_text(wait->source_location()) + ")";
    }
    if(!facts.site.has_value())
      facts.site = wait->source_location();
  }
  for(const auto &w : own.work)
    facts.work[w.first] = {w.second, 0};
  facts.unknown_calls = own.unknown_calls;
  facts.nested_locks = own.locks;
  facts.cold_calls = own.cold_calls;
  if(!facts.unknown_calls.empty())
    facts.cost_complete = false;

  // the region's loops
  const auto &events = locks_of(id).events;
  for(const auto &loop : natural_loops(id).loop_map)
  {
    if(
      region.body.count(loop.first) == 0 || cold.count(loop.first) != 0 ||
      !iterates(loop.first, loop.second, ns))
      continue;
    // a loop that waits on a condition variable with the region's lock
    // releases the lock while it waits
    bool waits = false;
    for(const auto &t : loop.second)
    {
      const auto e = events.find(t);
      if(e == events.end())
        continue;
      for(const auto &event : e->second)
      {
        waits |= event.operation == lock_operationt::WAIT &&
                 event.key == region.event.key;
      }
    }
    if(waits)
    {
      ++facts.wait_loops;
      continue;
    }
    std::string bound_text;
    bound_exprt bound = bound_exprt::infinity();
    const loop_classt c = classify_loop(id, loop.first, bound_text, bound);
    ++facts.loops[c];
    if(facts.loop_bounds.size() < 3)
    {
      facts.loop_bounds.push_back(
        location_text(loop.first->source_location()) + ": " + bound_text);
    }
    if(c == loop_classt::CONSTANT || c == loop_classt::SYMBOLIC)
      facts.cost += bound;
    else
      facts.cost_complete = false;
    if(c != loop_classt::CONSTANT && !facts.site.has_value())
      facts.site = loop.first->source_location();
  }

  // the functions it may call, breadth first
  struct itemt
  {
    irep_idt function;
    std::size_t depth;
    std::string chain;
  };
  std::vector<itemt> queue;
  for(const auto &f : first_level)
    queue.push_back({f.first, 1, id2string(f.first)});
  for(std::size_t next = 0; next < queue.size(); ++next)
  {
    const itemt item = queue[next];
    if(!facts.callees.insert(item.function).second)
      continue;
    if(facts.callees.size() > options.max_callees)
    {
      facts.callees_truncated = true;
      break;
    }
    const own_factst &callee = own_facts(item.function);
    // (a function that releases the region's global lock and takes it
    // again, as __wait_on_freeing_inode with inode_hash_lock, does its work
    // without it; the may-extent of its callers' regions is too coarse)
    if(
      !region.event.key.is_nil() &&
      std::find(
        callee.releases_global.begin(),
        callee.releases_global.end(),
        region.event.key) != callee.releases_global.end())
    {
      continue;
    }
    facts.callee_instructions += callee.instructions;
    for(const auto &w : callee.work)
    {
      if(facts.work.count(w.first) == 0)
        facts.work[w.first] = {item.chain + " -> " + w.second, item.depth};
    }
    for(const auto &l : callee.loops)
    {
      auto &entry = facts.callee_loops[l.first];
      if(entry.first == 0 || item.depth < entry.second)
        entry.second = item.depth;
      entry.first += l.second;
    }
    for(const auto &b : callee.loop_bounds)
    {
      if(facts.callee_loop_bounds.size() < 3)
        facts.callee_loop_bounds.push_back(item.chain + ": " + b);
    }
    facts.unknown_calls.insert(
      callee.unknown_calls.begin(), callee.unknown_calls.end());
    for(const auto &n : callee.locks)
    {
      if(facts.nested_locks.size() < 5)
        facts.nested_locks.push_back(item.chain + ": " + n);
    }
    facts.callee_lock_depth =
      std::max(facts.callee_lock_depth, callee.lock_depth);
    facts.cold_calls += callee.cold_calls;
    facts.lazy_calls += callee.lazy_calls;
    for(const auto &test : callee.lazy_tests)
    {
      if(facts.callee_lazy_tests.size() < 3)
        facts.callee_lazy_tests.push_back(item.chain + ": " + test);
    }
    if(item.depth >= options.max_call_depth)
    {
      if(!callee.callees.empty())
        facts.callees_truncated = true;
      continue;
    }
    for(const auto &c : callee.callees)
    {
      if(facts.callees.count(c) == 0)
        queue.push_back(
          {c, item.depth + 1, item.chain + " -> " + id2string(c)});
    }
  }
  if(!facts.callees.empty())
    facts.cost_complete = false;
  return facts;
}

json_objectt json_location(const source_locationt &location)
{
  json_objectt result;
  if(!location.get_file().empty())
    result["file"] = json_stringt{location.get_file()};
  if(!location.get_line().empty())
    result["line"] = json_numbert{id2string(location.get_line())};
  return result;
}

std::string format_score(double score)
{
  std::ostringstream out;
  out << std::fixed << std::setprecision(2) << score;
  return out.str();
}

void censust::compute_locks()
{
  find_accessors();
  for(const auto &f : goto_model.goto_functions.function_map)
  {
    if(!f.second.body_available())
      continue;
    if(f.second.body.instructions.size() > options.max_function_instructions)
    {
      ++skipped_functions;
      continue;
    }
    make_info(f.first, f.second);
  }

  // which functions call a lock primitive or a lock wrapper; wrappers of
  // wrappers are found in later rounds
  for(std::size_t round = 0; round <= options.wrapper_rounds; ++round)
  {
    locks.clear();
    for(const auto &info : infos)
    {
      function_lockst fl;
      collect_events(info.first, fl);
      if(fl.events.empty())
        continue;
      find_regions(info.first, fl);
      locks[info.first] = std::move(fl);
    }
    if(round == options.wrapper_rounds)
      break;
    std::map<irep_idt, wrapper_summaryt> next;
    for(const auto &fl : locks)
    {
      wrapper_summaryt s = summarise(fl.first, fl.second);
      if(!s.empty())
        next[fl.first] = std::move(s);
    }
    if(next == summaries)
      break;
    summaries = std::move(next);
  }
}

void censust::shape(recordt &record)
{
  const irep_idt &id = record.function;
  const regiont &region = *record.region;
  std::set<const regiont *> visiting;
  record.depth = std::max(
    region_depth(id, region, visiting), 1 + record.facts.callee_lock_depth);
  for(const auto &other : locks_of(id).regions)
  {
    if(&other != &region && other.body.count(region.acquire) != 0)
      ++record.enclosing;
  }
  for(const auto &loop : natural_loops(id).loop_map)
  {
    if(
      !loop.second.contains(region.acquire) || region.releases.empty() ||
      !iterates(loop.first, loop.second, ns))
    {
      continue;
    }
    bool all = true;
    for(const auto &r : region.releases)
      all &= loop.second.contains(r);
    record.in_loop |= all;
  }
  std::size_t assignments = 0, shared_assignments = 0, calls = 0;
  for(const auto &t : region.body)
  {
    if(t->is_function_call())
      ++calls;
    if(!t->is_assign())
      continue;
    ++assignments;
    const exprt &root = perf_lhs_root(t->assign_lhs());
    const symbolt *s =
      root.id() == ID_symbol
        ? goto_model.symbol_table.lookup(to_symbol_expr(root).identifier())
        : nullptr;
    if(root.id() != ID_symbol || (s != nullptr && s->is_static_lifetime))
      ++shared_assignments;
  }
  record.atomic_candidate = !record.acquisition && calls == 0 &&
                            !region.releases.empty() && !region.escapes &&
                            assignments <= 3 && shared_assignments == 1 &&
                            record.facts.loops.empty();
}

void censust::score(recordt &record) const
{
  const factst &facts = record.facts;
  const regiont &region = *record.region;
  // work found in called functions counts less with each call level
  auto decay = [](std::size_t depth) { return std::pow(0.7, depth); };
  double work = 0;
  bool expensive = false;
  for(const auto &w : facts.work)
  {
    // (in the kernel, calls through operation tables are everywhere: a
    // callback is no finding by itself there)
    const bool kernel_callback = kernel && w.first == workt::CALLBACK;
    work += (kernel_callback ? 0.5 : weight(w.first)) * decay(w.second.second);
    if(
      is_c1a(w.first) && !kernel_callback &&
      w.second.second <= options.max_finding_depth)
    {
      if(!record.acquisition)
        expensive = true;
      else
      {
        // (a wrapper's spinning or waiting is expected; work that takes
        // another lock or enters the kernel while spinning is not)
        expensive |= w.first == workt::LIBC_LOCK || w.first == workt::IO ||
                     w.first == workt::SYSCALL || w.first == workt::ALLOCATION;
      }
    }
  }
  auto count =
    [](const std::map<loop_classt, std::size_t> &loops, loop_classt c)
  {
    const auto l = loops.find(c);
    return l == loops.end() ? std::size_t{0} : l->second;
  };
  for(const auto c : {loop_classt::SYMBOLIC, loop_classt::UNBOUNDED})
  {
    if(count(facts.loops, c) != 0)
    {
      work += 3;
      expensive |= !record.acquisition;
    }
  }
  if(count(facts.loops, loop_classt::UNKNOWN) != 0)
  {
    work += 2;
    expensive |= !record.acquisition;
  }
  if(count(facts.loops, loop_classt::CONSTANT) != 0)
    work += 0.5;
  for(const auto &l : facts.callee_loops)
  {
    const std::size_t depth = l.second.second;
    if(l.first == loop_classt::SYMBOLIC || l.first == loop_classt::UNBOUNDED)
    {
      work += 3 * decay(depth);
      if(depth <= 2)
        expensive |= !record.acquisition;
    }
    else if(l.first == loop_classt::UNKNOWN)
      work += decay(depth);
  }
  if(record.depth > 1)
    work += std::min(3.0, 1.5 * static_cast<double>(record.depth - 1));
  work += std::min(1.0, 0.25 * static_cast<double>(facts.unknown_calls.size()));
  if(record.in_loop)
    work += 1;
  double factor = scope_factor(record.scope);
  if(is_shared_acquire(region.event.operation))
    factor *= 0.3;
  // (main runs once; its regions are initialisation)
  if(record.function == "main")
    factor *= 0.2;
  // frequency hints: initialisation, once-guards, per-request paths
  if(record.init_only)
    factor *= 0.3;
  if(record.setup_only)
    factor *= 0.3;
  if(record.once_guard)
    factor *= 0.3;
  // (the kernel's .init and .exit code runs once: no finding; nor is code
  // of a function that does not return, as panic())
  if(kernel && record.init_only)
    expensive = false;
  if(is_cold(record.function))
  {
    expensive = false;
    factor *= 0.1;
  }
  // (a wait for an event counted by a semaphore holds no lock)
  if(record.signal_wait)
  {
    expensive = false;
    factor = 0;
  }
  // (a logging lock exists to serialise the output it is held across)
  record.logging = !record.acquisition && is_logging(record);
  if(record.logging)
    factor *= 0.3;
  // frequency from clients: a region of a global lock (above all a short
  // one, which has no other work) that client packages run in loops
  record.client_hot =
    !record.acquisition && !record.client_packages.empty() &&
    (record.scope == scopet::GLOBAL || record.scope == scopet::GLOBAL_POINTER ||
     record.scope == scopet::GLOBAL_ARRAY) &&
    !record.init_only && !record.setup_only && !record.once_guard &&
    !record.signal_wait && !record.logging && !is_cold(record.function);
  if(record.client_hot)
    work +=
      2 * std::log2(1 + static_cast<double>(record.client_packages.size()));
  // a global lock on a per-object path (C1h): every object that a client
  // frees takes it, so the clients of the lifetime functions count once
  // more; a region that does nothing when the object has no entries takes
  // the lock for nothing then (GLib's signal lock in
  // g_signal_handlers_destroy for objects without handlers)
  record.object_hot = record.client_hot && !record.object_path.empty() &&
                      !record.object_clients.empty();
  if(record.object_hot)
  {
    work +=
      2 * std::log2(1 + static_cast<double>(record.object_clients.size())) +
      (record.empty_test.empty() ? 0 : 2);
  }
  const bool hot =
    record.in_loop || !record.called_in_loop.empty() || !record.entry.empty();
  const bool own_loops = count(facts.loops, loop_classt::SYMBOLIC) +
                           count(facts.loops, loop_classt::UNBOUNDED) +
                           count(facts.loops, loop_classt::UNKNOWN) !=
                         0;
  const std::size_t own_size =
    record.scored != nullptr ? record.scored->body.size() : region.body.size();
  const double size_estimate =
    static_cast<double>(own_size + facts.callee_instructions);
  record.global_hot =
    !record.acquisition && record.scope == scopet::GLOBAL &&
    region.event.kind != lock_kindt::RCU && !record.signal_wait &&
    !record.init_only && !record.setup_only && !record.logging &&
    !record.once_guard && hot &&
    (expensive || own_loops || size_estimate >= 64 || record.client_hot);
  // (the kernel's entries are nearly all address-taken: only data-path
  // entries make a path per request; control paths rank down)
  if(kernel)
  {
    record.global_hot = record.global_hot && !record.data_path.empty();
    if(!record.data_path.empty())
      factor *= 1.5;
    else if(!record.control_path.empty())
      factor *= 0.3;
  }
  if(record.global_hot)
    factor *= 1.5;
  // a lock whose holder must not sleep, held across a blocking call (a
  // correctness bug if the path is feasible, reported separately)
  for(const auto &w : facts.work)
  {
    record.atomic_sleep |= !record.acquisition && !region.event.may_sleep &&
                           is_blocking(w.first) && w.second.second <= 1;
  }
  const double size = static_cast<double>(own_size + facts.callee_instructions);
  record.score = factor * work * (1 + std::log2(1 + size) / 16);
  record.expensive = expensive;
  if(expensive)
    record.sub_patterns.push_back(record.acquisition ? "C1b-acquire" : "C1a");
  if(record.in_loop)
    record.sub_patterns.push_back("C1f-churn");
  if(record.atomic_candidate)
    record.sub_patterns.push_back("C1f-atomic");
  auto work_within = [&facts](workt w, std::size_t depth)
  {
    const auto entry = facts.work.find(w);
    return entry != facts.work.end() && entry->second.second <= depth;
  };
  if(
    expensive &&
    (work_within(workt::IO, 2) || work_within(workt::IO_SUBMIT, 2) ||
     !region.hand_offs.empty()))
  {
    record.sub_patterns.push_back("C1a-io");
  }
  if(expensive && work_within(workt::CALLBACK, 1))
    record.sub_patterns.push_back("C1a-callback");
  if(record.global_hot)
    record.sub_patterns.push_back("C1c-global-hot");
  if(record.client_hot)
    record.sub_patterns.push_back("C1c-client-loop");
  if(!record.object_path.empty() && !record.logging)
    record.sub_patterns.push_back("C1c-object-path");
  if(record.atomic_sleep)
    record.sub_patterns.push_back("sleep-in-atomic");
}

void censust::describe(recordt &record) const
{
  const irep_idt &id = record.function;
  const regiont &region = *record.region;
  const factst &facts = record.facts;
  const function_infot &info = infos.at(id);
  json_objectt &j = record.json;
  j["function"] = json_stringt{id};
  j["region"] =
    json_stringt{record.acquisition ? "acquisition" : "critical-section"};
  j["acquire"] = json_location(region.acquire->source_location());
  json_arrayt releases;
  for(const auto &r : region.releases)
    releases.push_back(json_location(r->source_location()));
  j["releases"] = std::move(releases);
  j["escapes"] = jsont::json_boolean(region.escapes);
  j["lock"] = json_stringt{region.event.text};
  j["lockClass"] = json_stringt{
    region.event.key.is_nil() ? region.event.text
                              : lock_class(region.event.key, info)};
  j["scope"] = json_stringt{as_string(record.scope)};
  j["kind"] = json_stringt{as_string(region.event.kind)};
  j["operation"] = json_stringt{as_string(region.event.operation)};
  j["domain"] = json_stringt{region.event.domain};
  j["primitive"] = json_stringt{without_link_suffix(region.event.primitive)};
  if(!region.event.via.empty())
    j["via"] = json_stringt{region.event.via};
  j["instructions"] = json_numbert{std::to_string(region.body.size())};
  j["calleeInstructions"] =
    json_numbert{std::to_string(facts.callee_instructions)};
  j["calleeFunctions"] = json_numbert{std::to_string(facts.callees.size())};
  json_objectt loops;
  for(const auto &l : facts.loops)
    loops[as_string(l.first)] = json_numbert{std::to_string(l.second)};
  j["loops"] = std::move(loops);
  json_arrayt loop_bounds;
  for(const auto &b : facts.loop_bounds)
    loop_bounds.push_back(json_stringt{b});
  j["loopBounds"] = std::move(loop_bounds);
  json_objectt callee_loops;
  for(const auto &l : facts.callee_loops)
  {
    json_objectt entry;
    entry["count"] = json_numbert{std::to_string(l.second.first)};
    entry["depth"] = json_numbert{std::to_string(l.second.second)};
    callee_loops[as_string(l.first)] = std::move(entry);
  }
  j["calleeLoops"] = std::move(callee_loops);
  json_arrayt callee_loop_bounds;
  for(const auto &b : facts.callee_loop_bounds)
    callee_loop_bounds.push_back(json_stringt{b});
  j["calleeLoopBounds"] = std::move(callee_loop_bounds);
  j["calleesTruncated"] = jsont::json_boolean(facts.callees_truncated);
  j["coldCalls"] = json_numbert{std::to_string(facts.cold_calls)};
  if(record.scored != nullptr)
  {
    json_objectt lazy;
    json_arrayt tests;
    for(const auto &t : record.lazy_tests)
      tests.push_back(json_stringt{t});
    lazy["tests"] = std::move(tests);
    lazy["hitInstructions"] =
      json_numbert{std::to_string(record.scored->body.size())};
    json_objectt miss;
    for(const auto &w : record.miss_work)
    {
      json_objectt entry;
      entry["site"] = json_stringt{w.second.first};
      entry["depth"] = json_numbert{std::to_string(w.second.second)};
      miss[as_string(w.first)] = std::move(entry);
    }
    lazy["missWork"] = std::move(miss);
    j["lazy"] = std::move(lazy);
  }
  if(!facts.callee_lazy_tests.empty())
  {
    json_arrayt tests;
    for(const auto &t : facts.callee_lazy_tests)
      tests.push_back(json_stringt{t});
    j["calleeLazyTests"] = std::move(tests);
    j["lazyCalls"] = json_numbert{std::to_string(facts.lazy_calls)};
  }
  if(!record.lazy_acquisition.empty())
    j["lazyAcquisition"] = json_stringt{record.lazy_acquisition};
  if(facts.cost_complete)
  {
    std::ostringstream out;
    out << (facts.cost + bound_exprt::constant(facts.calls));
    j["workBound"] = json_stringt{out.str()};
    j["workClass"] = json_stringt{complexity_class(facts.cost)};
  }
  else
  {
    j["workBound"] = json_stringt{"unknown"};
    j["workClass"] = json_stringt{"unknown"};
  }
  json_objectt expensive;
  for(const auto &w : facts.work)
  {
    json_objectt entry;
    entry["site"] = json_stringt{w.second.first};
    entry["depth"] = json_numbert{std::to_string(w.second.second)};
    expensive[as_string(w.first)] = std::move(entry);
  }
  j["work"] = std::move(expensive);
  json_arrayt unknown;
  for(const auto &u : facts.unknown_calls)
  {
    if(unknown.size() < 8)
      unknown.push_back(json_stringt{u});
  }
  j["unknownCalls"] = std::move(unknown);
  j["unknownCallCount"] =
    json_numbert{std::to_string(facts.unknown_calls.size())};
  json_arrayt nested;
  for(const auto &n : facts.nested_locks)
    nested.push_back(json_stringt{n});
  j["nestedLocks"] = std::move(nested);
  j["nesting"] = json_numbert{std::to_string(record.depth)};
  j["enclosing"] = json_numbert{std::to_string(record.enclosing)};
  j["acquiredInLoop"] = jsont::json_boolean(record.in_loop);
  j["atomicCandidate"] = jsont::json_boolean(record.atomic_candidate);
  j["waits"] = jsont::json_boolean(region.waits);
  j["waitLoops"] = json_numbert{std::to_string(facts.wait_loops)};
  j["threadEntry"] = jsont::json_boolean(thread_functions.count(id) != 0);
  json_arrayt hand_offs;
  for(const auto &h : region.hand_offs)
    hand_offs.push_back(json_location(h->source_location()));
  j["handOffs"] = std::move(hand_offs);
  json_arrayt completion_waits;
  for(const auto &w : region.completion_waits)
    completion_waits.push_back(json_location(w->source_location()));
  j["completionWaits"] = std::move(completion_waits);
  j["releasedByCompletion"] = jsont::json_boolean(region.completes);
  std::string frequency = "unknown";
  if(record.init_only)
    frequency = "init";
  else if(record.setup_only)
    frequency = "setup";
  else if(record.once_guard)
    frequency = "once";
  else if(record.in_loop || !record.called_in_loop.empty())
    frequency = "per-item";
  else if(!record.entry.empty())
    frequency = "entry";
  j["frequency"] = json_stringt{frequency};
  if(!record.called_in_loop.empty())
    j["calledInLoop"] = json_stringt{record.called_in_loop};
  if(!record.entry.empty())
    j["entry"] = json_stringt{record.entry};
  if(!record.client_packages.empty())
  {
    j["clientLoops"] =
      json_numbert{std::to_string(record.client_packages.size())};
    j["clientEntry"] = json_stringt{record.client_entry};
    json_arrayt packages;
    for(const auto &p : record.client_packages)
    {
      if(packages.size() < 10)
        packages.push_back(json_stringt{p});
    }
    j["clientPackages"] = std::move(packages);
  }
  if(!record.object_path.empty())
  {
    j["objectPath"] = json_stringt{record.object_path};
    j["objectClients"] =
      json_numbert{std::to_string(record.object_clients.size())};
    if(!record.empty_test.empty())
      j["objectEmptyTest"] = json_stringt{record.empty_test};
  }
  if(!record.data_path.empty())
    j["dataPath"] = json_stringt{record.data_path};
  if(!record.control_path.empty())
    j["controlPath"] = json_stringt{record.control_path};
  j["initOnly"] = jsont::json_boolean(record.init_only);
  j["setupOnly"] = jsont::json_boolean(record.setup_only);
  j["onceGuard"] = jsont::json_boolean(record.once_guard);
  j["signalWait"] = jsont::json_boolean(record.signal_wait);
  j["serialisesLogging"] = jsont::json_boolean(record.logging);
  j["globalHot"] = jsont::json_boolean(record.global_hot);
  j["atomicSleep"] = jsont::json_boolean(record.atomic_sleep);
  json_arrayt patterns;
  for(const auto &p : record.sub_patterns)
    patterns.push_back(json_stringt{p});
  j["subPatterns"] = std::move(patterns);
  j["score"] = json_numbert{format_score(record.score)};
}

void censust::add_record(
  const irep_idt &id,
  const regiont &region,
  bool acquisition)
{
  recordt record;
  record.function = id;
  record.region = &region;
  record.acquisition = acquisition;
  // a region with cache tests is scored by its hit path: what runs when
  // the object, key or flag is present
  const auto start = std::next(region.acquire);
  if(!acquisition && region.body.count(start) != 0)
  {
    const goto_programt &body = body_of(id)->body;
    const auto tests =
      perf_find_cache_tests(body, &region.body, start, ns, no_fill(id));
    if(!tests.empty())
    {
      const perf_target_sett hit =
        perf_hit_path(body, &region.body, start, tests);
      if(hit.size() < region.body.size())
      {
        regiont scored = region;
        scored.body = hit;
        hit_regions.push_back(std::move(scored));
        record.scored = &hit_regions.back();
        for(const auto &test : tests)
          record.lazy_tests.push_back(perf_cache_test_text(test, ns, id));
      }
    }
  }
  record.facts = region_facts(id, record.scored ? *record.scored : region);
  if(record.scored != nullptr)
  {
    // (only if the miss sides have work of their own)
    const factst full = region_facts(id, region);
    for(const auto &w : full.work)
    {
      if(record.facts.work.count(w.first) == 0)
        record.miss_work[w.first] = w.second;
    }
    if(
      record.miss_work.empty() && full.loops == record.facts.loops &&
      full.callee_loops.size() == record.facts.callee_loops.size())
    {
      record.scored = nullptr;
      record.lazy_tests.clear();
      record.facts = full;
    }
  }
  record.scope = scope_of(region.event.key, infos.at(id));
  record.signal_wait = !acquisition && is_signal_wait(id, region);
  if(!acquisition)
  {
    ++counts.by_scope[as_string(record.scope)];
    ++counts.by_domain[region.event.domain];
  }
  shape(record);
  frequency(record);
  object_path(record);
  score(record);
  if(!acquisition)
  {
    counts.completed += region.completes ? 1 : 0;
    counts.atomic_sleep += record.atomic_sleep ? 1 : 0;
    counts.global_hot += record.global_hot ? 1 : 0;
    counts.init_only += record.init_only ? 1 : 0;
    counts.setup_only += record.setup_only ? 1 : 0;
    counts.once_guard += record.once_guard ? 1 : 0;
    counts.signal_wait += record.signal_wait ? 1 : 0;
    counts.logging += record.logging ? 1 : 0;
    counts.client_hot += record.client_hot ? 1 : 0;
    counts.object_path += std::count(
      record.sub_patterns.begin(),
      record.sub_patterns.end(),
      "C1c-object-path");
    counts.object_hot += record.object_hot ? 1 : 0;
    counts.empty_test += record.empty_test.empty() ? 0 : 1;
    counts.callback += std::count(
      record.sub_patterns.begin(), record.sub_patterns.end(), "C1a-callback");
  }
  describe(record);
  records.push_back(std::move(record));
}

void censust::add_region_records()
{
  for(const auto &entry : locks)
  {
    const irep_idt &id = entry.first;
    const auto summary = summaries.find(id);
    for(const auto &release : entry.second.unpaired_releases)
    {
      // (a release wrapper's release is paired in its callers)
      const bool wrapped = summary != summaries.end() &&
                           std::any_of(
                             summary->second.releases.begin(),
                             summary->second.releases.end(),
                             [&release](const summary_lockt &lock)
                             { return lock.key == release.second.key; });
      if(!wrapped)
        ++counts.unpaired;
    }
    for(const auto &region : entry.second.regions)
    {
      if(is_wrapper_fragment(id, region))
      {
        ++counts.fragments;
        continue;
      }
      if(region.escapes)
        ++counts.escaping;
      if(!region.releases.empty() && !region.escapes)
        ++counts.closed;
      add_record(id, region, false);
    }
  }
}

void censust::add_acquisition_records()
{
  // the code of lock wrappers that runs while the lock is acquired (a spin
  // loop with a back-off, as MySQL's my_pthread_fastmutex_lock)
  for(const auto &summary : summaries)
  {
    if(summary.second.acquires.empty())
      continue;
    const function_lockst &fl = locks_of(summary.first);
    const regiont *acquire = nullptr;
    target_sett held;
    for(const auto &region : fl.regions)
    {
      held.insert(region.body.begin(), region.body.end());
      if(acquire == nullptr && is_wrapper_fragment(summary.first, region))
        acquire = &region;
    }
    if(acquire == nullptr)
      continue;
    regiont acquisition;
    acquisition.acquire = acquire->acquire;
    acquisition.event = acquire->event;
    const goto_programt &body = body_of(summary.first)->body;
    for(auto t = body.instructions.begin(); t != body.instructions.end(); ++t)
    {
      if(held.count(t) == 0 && fl.events.count(t) == 0)
        acquisition.body.insert(t);
    }
    acquisition_regions.push_back(std::move(acquisition));
    ++counts.acquisitions;
    add_record(summary.first, acquisition_regions.back(), true);
  }
}

perf_findingt censust::finding(const recordt &record)
{
  const regiont &region = *record.region;
  perf_findingt finding;
  finding.finding_class = "C1";
  finding.function = record.function;
  finding.loop_location = region.acquire->source_location();
  finding.site_location =
    record.facts.site.value_or(region.acquire->source_location());
  finding.callee = region.event.primitive;
  const std::string call =
    id2string(region.event.primitive) + "(" + region.event.text + ")";
  finding.operation = region.event.via.empty()
                        ? call
                        : id2string(region.event.via) + " -> " + call;
  std::string work;
  for(const auto &w : record.facts.work)
  {
    if(is_c1a(w.first))
    {
      work += (work.empty() ? "" : "; ") + std::string{as_string(w.first)} +
              ": " + w.second.first;
    }
  }
  for(const auto &b : record.facts.loop_bounds)
    work += (work.empty() ? "loop " : "; loop ") + b;
  for(const auto &b : record.facts.callee_loop_bounds)
    work += (work.empty() ? "loop in " : "; loop in ") + b;
  const std::string scope = as_string(record.scope);
  if(record.acquisition)
  {
    finding.size_expression =
      "acquiring " + scope + " lock in a lock wrapper calls " + work;
    finding.fix =
      "do not call functions that take locks or enter the "
      "kernel while spinning for the lock";
  }
  else if(!record.expensive)
  {
    // (C1h: a short region on a per-object path)
    finding.size_expression = scope + " lock taken on every call of " +
                              record.object_path + ", per object";
    finding.fix =
      "skip the lock when the object has nothing under it (a per-object "
      "flag, a check before the lock), or make the lock per object";
  }
  else
  {
    finding.size_expression = scope + " lock held across " + work;
    finding.fix =
      "move the expensive work out of the critical section, or use a "
      "finer-grained lock";
  }
  finding.evidence = perf_evidencet::PROVEN;
  finding.score = record.score;
  finding.notes.push_back(
    "the region is the may-extent of the lock in " +
    id2string(record.function) + " (" + std::to_string(region.body.size()) +
    " instructions, " + std::to_string(record.facts.callee_instructions) +
    " in called functions); releases pair by lock expression");
  if(region.escapes)
    finding.notes.push_back("some paths return with the lock held");
  if(!region.hand_offs.empty())
  {
    finding.notes.push_back(
      "the lock is handed to I/O whose completion releases it" +
      std::string{
        region.completion_waits.empty() ? "" : "; the region waits for it"});
  }
  if(record.global_hot)
  {
    finding.notes.push_back(
      "global lock on a path " +
      (record.called_in_loop.empty()
         ? "from the entry point " + record.entry
         : "called in a loop by " + record.called_in_loop));
  }
  if(record.init_only)
    finding.notes.push_back("only called during initialisation");
  if(record.setup_only)
    finding.notes.push_back(
      "only called when an object is opened, loaded, created or registered");
  if(record.logging)
    finding.notes.push_back("a logging lock held across log output");
  if(record.client_hot)
  {
    finding.notes.push_back(
      std::to_string(record.client_packages.size()) + " client packages call " +
      record.client_entry + " in a loop");
  }
  if(record.object_hot)
  {
    finding.notes.push_back(
      "per-object path: the lock is taken on every call of " +
      record.object_path + "; " + std::to_string(record.object_clients.size()) +
      " client packages call such lifetime functions in a loop");
  }
  if(!record.empty_test.empty())
  {
    finding.notes.push_back(
      "the region does nothing more on the zero side of " + record.empty_test);
  }
  if(record.once_guard)
    finding.notes.push_back("behind a check of a global that the region sets");
  if(!record.facts.unknown_calls.empty())
  {
    finding.notes.push_back(
      std::to_string(record.facts.unknown_calls.size()) +
      " called functions without a body are not counted");
  }
  finding.details = record.json;
  return finding;
}

json_objectt censust::statistics(double seconds) const
{
  auto number = [](std::size_t n) { return json_numbert{std::to_string(n)}; };
  json_objectt result;
  result["regions"] = number(records.size() - counts.acquisitions);
  result["closed"] = number(counts.closed);
  result["escaping"] = number(counts.escaping);
  result["wrapperFragments"] = number(counts.fragments);
  result["unpairedReleases"] = number(counts.unpaired);
  result["wrappers"] = number(summaries.size());
  std::size_t guarded = 0, waiting = 0;
  for(const auto &s : summaries)
  {
    guarded += s.second.guarded() ? 1 : 0;
    waiting += s.second.waits.empty() ? 0 : 1;
  }
  result["guardedWrappers"] = number(guarded);
  result["waitWrappers"] = number(waiting);
  result["accessors"] = number(accessors.size());
  result["acquisitionPaths"] = number(counts.acquisitions);
  result["findings"] = number(counts.reported);
  result["skippedFunctions"] = number(skipped_functions);
  result["releasedByCompletion"] = number(counts.completed);
  result["atomicSleep"] = number(counts.atomic_sleep);
  result["globalHot"] = number(counts.global_hot);
  result["initOnly"] = number(counts.init_only);
  result["setupOnly"] = number(counts.setup_only);
  result["onceGuarded"] = number(counts.once_guard);
  result["signalWaits"] = number(counts.signal_wait);
  result["loggingLocks"] = number(counts.logging);
  result["clientLoopRegions"] = number(counts.client_hot);
  result["objectPathRegions"] = number(counts.object_path);
  result["objectPathClientRegions"] = number(counts.object_hot);
  result["objectPathEmptyTests"] = number(counts.empty_test);
  result["clientLoopFunctions"] = number(client_loops.size());
  result["callbackRegions"] = number(counts.callback);
  result["entryFunctions"] = number(entries.size());
  result["initOnlyFunctions"] = number(init_only.size());
  result["setupOnlyFunctions"] = number(setup_only.size());
  result["threadFunctions"] = number(thread_functions.size());
  json_objectt scopes;
  for(const auto &s : counts.by_scope)
    scopes[s.first] = number(s.second);
  result["byScope"] = std::move(scopes);
  json_objectt domains;
  for(const auto &d : counts.by_domain)
    domains[d.first] = number(d.second);
  result["byDomain"] = std::move(domains);
  json_arrayt wrappers;
  for(const auto &s : summaries)
  {
    if(wrappers.size() < 50)
      wrappers.push_back(json_stringt{s.first});
  }
  result["wrapperFunctions"] = std::move(wrappers);
  result["boundSeconds"] = json_numbert{std::to_string(bound_seconds)};
  json_objectt reasons;
  for(const auto &r : unknown_loop_reasons)
    reasons[r.first] = json_numbert{std::to_string(r.second)};
  result["unknownLoopReasons"] = std::move(reasons);
  result["seconds"] = json_numbert{std::to_string(seconds)};
  return result;
}

void censust::read_client_loops()
{
  if(options.client_loops_file.empty())
    return;
  std::ifstream in{options.client_loops_file};
  if(!in)
  {
    log.warning() << "perf-findings: cannot read client loops from '"
                  << options.client_loops_file << "'" << messaget::eom;
    return;
  }
  std::string line;
  while(std::getline(in, line))
  {
    std::istringstream fields{line};
    std::string function, count, packages;
    if(!std::getline(fields, function, '\t') || function.empty())
      continue;
    std::getline(fields, count, '\t');
    std::getline(fields, packages, '\t');
    auto &set = client_loops[function];
    std::istringstream names{packages};
    std::string name;
    while(std::getline(names, name, ','))
    {
      if(!name.empty())
        set.insert(name);
    }
    // (a count without names: anonymous clients)
    if(set.empty())
    {
      const long n = std::strtol(count.c_str(), nullptr, 10);
      for(long i = 0; i < n; ++i)
        set.insert("#" + std::to_string(i + 1));
    }
    if(set.empty())
      client_loops.erase(function);
  }
}

/// \return the file and line columns of \p location in a site line of the
///   loop-callee list (empty where unknown)
static std::string loop_callee_location(const source_locationt &location)
{
  return id2string(location.get_file()) + '\t' + id2string(location.get_line());
}

void censust::write_loop_callees()
{
  if(options.loop_callees_file.empty())
    return;
  const auto &functions = goto_model.goto_functions.function_map;
  // functions that the model calls in a loop, and their callees to two
  // levels, each with the call in a loop that it is reached from (the
  // first one found)
  using loop_sitet = std::pair<irep_idt, targett>;
  struct queuedt
  {
    irep_idt function;
    std::size_t depth;
    loop_sitet loop;
  };
  std::map<irep_idt, loop_sitet> looped;
  std::vector<queuedt> queue;
  for(const auto &sites : call_sites)
  {
    if(body_of(sites.first) == nullptr)
      continue;
    for(const auto &site : sites.second)
    {
      if(init_only.count(site.first) == 0 && in_loop(site.first, site.second))
      {
        queue.push_back(queuedt{sites.first, 0, site});
        break;
      }
    }
  }
  for(std::size_t next = 0; next < queue.size(); ++next)
  {
    // (a copy: the queue grows below)
    const queuedt q = queue[next];
    if(!looped.emplace(q.function, q.loop).second || q.depth >= 2)
      continue;
    for(const auto &instruction : body_of(q.function)->body.instructions)
    {
      const irep_idt callee = callee_of(instruction);
      if(!callee.empty() && body_of(callee) != nullptr)
        queue.push_back(queuedt{callee, q.depth + 1, q.loop});
    }
  }
  // (functions that start threads, or run work on other threads)
  static const std::set<irep_idt> thread_starters = {
    "pthread_create",
    "thrd_create",
    "g_thread_new",
    "g_thread_try_new",
    "g_thread_create",
    "g_thread_create_full",
    "g_thread_pool_new",
    "g_thread_pool_push",
    "g_task_run_in_thread",
    "g_task_run_in_thread_sync",
    "uv_thread_create",
    "uv_thread_create_ex",
    "uv_queue_work",
    "apr_thread_create",
    "apr_thread_pool_push",
    "PR_CreateThread"};
  std::map<std::string, std::pair<std::size_t, std::size_t>> calls;
  // the call sites that the loop lines count, one site line each
  std::vector<std::string> sites;
  std::map<std::string, std::size_t> all_calls;
  std::set<std::string> starters;
  for(const auto &f : functions)
  {
    if(!f.second.body_available())
      continue;
    const auto &instructions = f.second.body.instructions;
    for(auto t = instructions.begin(); t != instructions.end(); ++t)
    {
      const irep_idt callee = callee_of(*t);
      if(callee.empty())
        continue;
      const irep_idt base = without_link_suffix(callee);
      if(
        thread_starters.count(base) != 0 ||
        has_prefix(id2string(base), "_ZNSt6thread15_M_start_thread"))
      {
        starters.insert(id2string(base));
      }
      if(
        init_only.count(f.first) != 0 || body_of(callee) != nullptr ||
        primitive(callee) != nullptr || is_cold(callee))
      {
        continue;
      }
      ++all_calls[id2string(base)];
      const bool direct = in_loop(f.first, t);
      const auto loop = looped.find(f.first);
      if(!direct && loop == looped.end())
        continue;
      auto &entry = calls[id2string(base)];
      ++(direct ? entry.first : entry.second);
      const loop_sitet &reached_from =
        direct ? loop_sitet{f.first, t} : loop->second;
      sites.push_back(
        "site\t" + id2string(base) + (direct ? "\tdirect\t" : "\tindirect\t") +
        id2string(without_link_suffix(f.first)) + '\t' +
        loop_callee_location(t->source_location()) + '\t' +
        id2string(without_link_suffix(reached_from.first)) + '\t' +
        loop_callee_location(reached_from.second->source_location()));
    }
  }
  std::sort(sites.begin(), sites.end());
  std::ofstream file;
  if(options.loop_callees_file != "-")
  {
    file.open(options.loop_callees_file);
    if(!file)
    {
      log.warning() << "perf-findings: cannot write loop callees to '"
                    << options.loop_callees_file << "'" << messaget::eom;
      return;
    }
  }
  std::ostream &out = options.loop_callees_file == "-" ? std::cout : file;
  for(const auto &c : calls)
    out << "loop\t" << c.first << '\t' << c.second.first << '\t'
        << c.second.second << '\n';
  for(const auto &site : sites)
    out << site << '\n';
  for(const auto &c : all_calls)
    out << "call\t" << c.first << '\t' << c.second << '\n';
  for(const auto &t : starters)
    out << "threads\t" << t << '\n';
  if(library_model)
  {
    std::set<std::string> exported;
    for(const auto &e : entries)
    {
      const symbolt *symbol = goto_model.symbol_table.lookup(e);
      if(body_of(e) != nullptr && symbol != nullptr && !symbol->is_file_local)
        exported.insert(id2string(without_link_suffix(e)));
    }
    for(const auto &e : exported)
      out << "export\t" << e << '\n';
  }
  out << std::flush;
}

jsont censust::operator()(std::vector<perf_findingt> &findings)
{
  const auto start = std::chrono::steady_clock::now();
  read_client_loops();
  compute_locks();
  find_event_semaphores();
  find_thread_functions();
  compute_call_graph();
  write_loop_callees();
  add_region_records();
  add_acquisition_records();

  std::stable_sort(
    records.begin(),
    records.end(),
    [](const recordt &a, const recordt &b)
    {
      if(a.score != b.score)
        return a.score > b.score;
      if(a.function != b.function)
        return id2string(a.function) < id2string(b.function);
      return a.region->acquire->source_location().get_line() <
             b.region->acquire->source_location().get_line();
    });

  json_arrayt regions;
  for(auto &record : records)
  {
    if(record.expensive || record.object_hot)
    {
      ++counts.reported;
      findings.push_back(finding(record));
    }
    regions.push_back(record.json);
  }

  const double seconds =
    std::chrono::duration<double>(std::chrono::steady_clock::now() - start)
      .count();
  log.status() << "perf-findings: " << records.size() - counts.acquisitions
               << " critical sections, " << counts.reported
               << " with expensive work, " << summaries.size()
               << " lock wrappers" << messaget::eom;

  json_objectt result;
  result["regions"] = std::move(regions);
  result["statistics"] = statistics(seconds);
  return std::move(result);
}
} // namespace

jsont perf_critical_sections(
  const goto_modelt &goto_model,
  const perf_critical_section_optionst &options,
  message_handlert &message_handler,
  std::vector<perf_findingt> &findings)
{
  censust census{goto_model, options, message_handler};
  return census(findings);
}
