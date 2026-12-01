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

#include "perf_library.h"
#include "perf_util.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <list>
#include <map>
#include <memory>
#include <set>
#include <sstream>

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
  TRAVERSAL
};

const char *as_string(workt work)
{
  switch(work)
  {
  case workt::SLEEP:
    return "sleep";
  case workt::IO:
    return "io";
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
  }
  UNREACHABLE;
}

/// \return true if \p work makes a region a C1a finding (expensive work
///   under a lock)
bool is_c1a(workt work)
{
  return work != workt::TRAVERSAL;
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
     "wait_for_completion wait_on_buffer __wait_on_buffer synchronize_rcu"},
    {{workt::SLEEP, workt::IO},
     "connect recv recvfrom recvmsg send sendto sendmsg getaddrinfo "
     "getnameinfo gethostbyname gethostbyname_r gethostbyaddr popen fsync "
     "fdatasync sync syncfs msync submit_bh ll_rw_block bh_read "
     "sync_dirty_buffer submit_bio_wait"},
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
     "__kmalloc kvmalloc_node alloc_pages __get_free_pages"},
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
///   to clashing definitions
irep_idt without_link_suffix(const irep_idt &name)
{
  const std::string &s = id2string(name);
  const std::size_t link = s.find("$link");
  return link == std::string::npos ? name : irep_idt{s.substr(0, link)};
}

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

/// \return true if a call of \p name has no cost worth reporting and no
///   unknown effect (pure functions of the library tables)
bool is_known_cheap(const irep_idt &name)
{
  const auto effects = perf_library_effects(without_link_suffix(name));
  return effects.has_value() && !effects->unknown;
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

  /// (two acquisitions of the same lock in one wrapper, by a trylock and
  /// by a lock, are one)
  bool operator==(const summary_lockt &other) const
  {
    return key == other.key && operation == other.operation;
  }
};

/// The locks that a function acquires and leaves held, or releases without
/// acquiring them.
struct wrapper_summaryt
{
  std::vector<summary_lockt> acquires;
  std::vector<summary_lockt> releases;

  bool empty() const
  {
    return acquires.empty() && releases.empty();
  }

  bool operator==(const wrapper_summaryt &other) const
  {
    return acquires == other.acquires && releases == other.releases;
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
  /// Locks it acquires, as text.
  std::vector<std::string> locks;
  /// The maximum number of locks its own regions hold at once.
  std::size_t lock_depth = 0;
  std::size_t instructions = 0;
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
  double score = 0;
  /// The region has expensive work (a C1 finding).
  bool expensive = false;
  std::vector<std::string> sub_patterns;
  json_objectt json;
};

/// Counts of the census.
struct census_countst
{
  std::size_t fragments = 0;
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
  std::map<irep_idt, wrapper_summaryt> summaries;
  std::map<irep_idt, function_lockst> locks;
  std::set<irep_idt> thread_functions;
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
    if(p != nullptr && p->only_without_body && body_of(callee) != nullptr)
      return nullptr;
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
  /// \return the symbol that stands for the result of the call \p call in
  ///   function \p function (see function_infot::definitions)
  symbol_exprt call_marker(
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
  void find_regions(const irep_idt &id, function_lockst &result) const;
  void traverse(
    const function_infot &info,
    regiont &region,
    function_lockst &fl) const;
  wrapper_summaryt
  summarise(const irep_idt &id, const function_lockst &fl) const;
  bool is_wrapper_fragment(const irep_idt &id, const regiont &region) const;

  void find_thread_functions();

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
  /// What the call \p t of function \p id does itself (lock events of
  ///   \p region's lock are not counted).
  void classify_call(
    const irep_idt &id,
    targett t,
    const regiont *region,
    own_factst &facts) const;
  const own_factst &own_facts(const irep_idt &id);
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
    if(
      address_taken.count(a.first) != 0 ||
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
      info.definitions[a.first] = call_marker(id, instruction);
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
        return {{call_marker(info.id, *t), t}};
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
exprt fold_address_of(const exprt &expr)
{
  exprt result = expr;
  for(auto &op : result.operands())
    op = fold_address_of(op);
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
  return fold_address_of(result);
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
  for(auto t = body.instructions.begin(); t != body.instructions.end(); ++t)
  {
    if(!t->is_function_call())
      continue;
    const irep_idt callee = callee_of(*t);
    if(callee.empty())
      continue;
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
          continue;
        event.key = normalise(arguments[*p->lock_argument], info, t);
        event.text = from_expr(ns, id, arguments[*p->lock_argument]);
      }
      else
        event.text = "<" + id2string(callee) + ">";
      result.events[t].push_back(std::move(event));
      continue;
    }
    const auto summary = summaries.find(callee);
    if(summary == summaries.end())
      continue;
    const auto callee_info = infos.find(callee);
    if(callee_info == infos.end())
      continue;
    // substitute the arguments for the wrapper's parameters
    std::map<irep_idt, exprt> map;
    const auto &parameters =
      callee_info->second.function->parameter_identifiers;
    for(std::size_t i = 0; i < parameters.size() && i < arguments.size(); ++i)
      map[parameters[i]] = normalise(arguments[i], info, t);
    auto add = [&](const summary_lockt &lock)
    {
      lock_eventt event;
      event.operation = lock.operation;
      event.kind = lock.kind;
      event.domain = lock.domain;
      event.primitive = lock.primitive;
      event.via = callee;
      event.may_sleep = lock.may_sleep;
      event.key = lock.key;
      substitute(event.key, map);
      event.key = fold_address_of(event.key);
      event.text = text(event.key, id);
      result.events[t].push_back(std::move(event));
    };
    // (releases first: a call that hands over from one lock to another)
    for(const auto &lock : summary->second.releases)
      add(lock);
    for(const auto &lock : summary->second.acquires)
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
  {
    std::map<targett, std::size_t, goto_programt::target_less_than> position;
    std::size_t index = 0;
    for(auto t = body.instructions.begin(); t != body.instructions.end(); ++t)
      position[t] = index++;
    const std::size_t acquire_position = position.at(region.acquire);
    for(targett t = region.acquire;
        t != body.instructions.begin() && info.jump_targets.count(t) == 0;)
    {
      --t;
      if(t->is_goto() && t->condition().is_true())
        break;
      if(
        t->is_goto() && !t->is_backwards_goto() &&
        position.at(t->get_target()) > acquire_position)
      {
        false_conditions.push_back(normalise(t->condition(), info, t));
      }
    }
  }
  target_sett visited;
  std::vector<targett> work{std::next(region.acquire)};
  while(!work.empty())
  {
    const targett t = work.back();
    work.pop_back();
    if(t == body.instructions.end() || !visited.insert(t).second)
      continue;
    if(t == region.acquire)
    {
      region.reacquired = true;
      continue;
    }
    const auto events = fl.events.find(t);
    bool released = false;
    if(events != fl.events.end())
    {
      for(const auto &event : events->second)
      {
        if(event.key != region.event.key)
          continue;
        if(event.operation == lock_operationt::RELEASE)
          released = true;
        else if(event.operation == lock_operationt::WAIT)
          region.waits = true;
      }
    }
    if(released)
    {
      region.releases.push_back(t);
      continue;
    }
    if(t->is_end_function())
    {
      region.escapes = true;
      continue;
    }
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
      work.push_back(std::next(t));
      continue;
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
          work.push_back(t->get_target());
          continue;
        }
        if(condition.is_false())
        {
          work.push_back(std::next(t));
          continue;
        }
      }
    }
    for(const auto &next : body.get_successors(t))
      work.push_back(next);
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
          region.event.key == event.key &&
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
  for(const auto &release : fl.unpaired_releases)
  {
    if(escaping)
      break;
    const lock_eventt &event = release.second;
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
  return result;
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
      "Tcl_Panic Tcl_PanicVA panic BUG __warn_printk printk _printk "
      // one-time initialisation: after the first call, a check of a flag
      "pthread_once call_once __pthread_once g_once_impl g_once_init_enter "
      "g_once_init_enter_impl g_once_init_enter_pointer g_once_init_leave "
      "g_once_init_leave_pointer CRYPTO_THREAD_run_once"};
    std::string name;
    while(names >> name)
      result.insert(name);
    return result;
  }();
  if(cold.count(without_link_suffix(callee)) != 0)
    return true;
  // (GObject's type functions register the type once)
  const std::string &name = id2string(callee);
  if(has_suffix(name, "_get_type"))
    return true;
  // (the C front end records _Noreturn and __attribute__((noreturn)) on
  // the return type)
  const symbolt *symbol = goto_model.symbol_table.lookup(callee);
  return symbol != nullptr && symbol->type.id() == ID_code &&
         (symbol->type.get_bool(ID_C_noreturn) ||
          to_code_type(symbol->type).return_type().get_bool(ID_C_noreturn));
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
  if(events != fl.events.end())
  {
    for(const auto &event : events->second)
    {
      if(region != nullptr && event.key == region->event.key)
        continue;
      if(is_acquire(event.operation))
      {
        if(facts.locks.size() < 5)
          facts.locks.push_back(
            event.text + " (" + location_text(location) + ")");
      }
      else if(event.operation == lock_operationt::WAIT)
      {
        if(facts.work.count(workt::SLEEP) == 0)
        {
          facts.work[workt::SLEEP] = id2string(event.primitive) +
                                     " on another lock (" +
                                     location_text(location) + ")";
        }
      }
    }
    return;
  }
  if(callee.empty())
  {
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
  if(body_of(callee) != nullptr)
  {
    facts.callees.push_back(callee);
    return;
  }
  const std::set<workt> work = library_work(callee, t->call_arguments(), ns);
  for(const auto &w : work)
  {
    if(facts.work.count(w) == 0)
      facts.work[w] = id2string(callee) + " (" + location_text(location) + ")";
  }
  if(work.empty() && !is_known_cheap(callee))
    facts.unknown_calls.insert(callee);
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
    for(auto t = f->body.instructions.begin(); t != f->body.instructions.end();
        ++t)
    {
      if(t->is_function_call())
        classify_call(id, t, nullptr, facts);
    }
    for(const auto &loop : natural_loops(id).loop_map)
    {
      if(!iterates(loop.first, loop.second, ns))
        continue;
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
  std::vector<std::pair<irep_idt, std::string>> first_level;
  for(auto t = body.instructions.begin(); t != body.instructions.end(); ++t)
  {
    if(region.body.count(t) == 0 || !t->is_function_call())
      continue;
    ++facts.calls;
    const std::size_t callees_before = own.callees.size();
    const std::size_t work_before = own.work.size();
    classify_call(id, t, &region, own);
    if(own.work.size() != work_before && !facts.site.has_value())
      facts.site = t->source_location();
    if(own.callees.size() != callees_before)
    {
      first_level.emplace_back(
        own.callees.back(), location_text(t->source_location()));
    }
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
      region.body.count(loop.first) == 0 ||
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
    work += weight(w.first) * decay(w.second.second);
    if(is_c1a(w.first) && w.second.second <= options.max_finding_depth)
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
  const double size =
    static_cast<double>(region.body.size() + facts.callee_instructions);
  record.score = factor * work * (1 + std::log2(1 + size) / 16);
  record.expensive = expensive;
  if(expensive)
    record.sub_patterns.push_back(record.acquisition ? "C1b-acquire" : "C1a");
  if(record.in_loop)
    record.sub_patterns.push_back("C1f-churn");
  if(record.atomic_candidate)
    record.sub_patterns.push_back("C1f-atomic");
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
  j["primitive"] = json_stringt{region.event.primitive};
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
  record.facts = region_facts(id, region);
  record.scope = scope_of(region.event.key, infos.at(id));
  if(!acquisition)
  {
    ++counts.by_scope[as_string(record.scope)];
    ++counts.by_domain[region.event.domain];
  }
  shape(record);
  score(record);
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
  result["acquisitionPaths"] = number(counts.acquisitions);
  result["findings"] = number(counts.reported);
  result["skippedFunctions"] = number(skipped_functions);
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

jsont censust::operator()(std::vector<perf_findingt> &findings)
{
  const auto start = std::chrono::steady_clock::now();
  compute_locks();
  find_thread_functions();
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
    if(record.expensive)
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
