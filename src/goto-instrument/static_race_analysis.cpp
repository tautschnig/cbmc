/*******************************************************************\

Module: Static data-race freedom analysis

Author: Kiro

\*******************************************************************/

/// \file
/// Static data-race freedom analysis (see the header and
/// doc/architectural/static-race-prepass.md).
///
/// Phases:
/// 1. A flow- and context-insensitive points-to analysis over the
///    program's functions (Andersen style). A target is an object (a
///    symbol, an allocation site, the string literals, a function) and a
///    byte offset in it, or an unknown offset; the contents of an object
///    are not divided by fields. An "unknown" object stands for targets
///    the analysis cannot name (pointers rebuilt from data). It is sound
///    for concurrent programs because it is flow-insensitive: every
///    assignment of every thread is applied until a fixpoint.
/// 2. Escape: locals (and thread-local and heap objects) are shared only
///    if reachable through points-to edges from globals, the arguments of
///    thread start routines, or the threads' return values.
/// 3. For each abstract thread (main, and each creation history of
///    pthread_create sites, Goblint style, with uniqueness), a forward,
///    context-sensitive (by the full entry state) dataflow analysis of
///    must-held locks, may-executed creation sites and must-joined
///    threads; every access of a shared object is recorded with its
///    thread, its byte range and its state.
/// 4. Two accesses of overlapping bytes of one object, at least one a write
///    and not both atomic, race unless: both are in one unique thread; one
///    thread is a descendant of the other's creation at a site not yet
///    executed; one thread was joined (closed over the joined threads' own
///    joins); or both hold a common reliable lock (one exclusively).
/// Anything the analysis cannot resolve makes the answer "unknown".

#include "static_race_analysis.h"

#include <util/arith_tools.h>
#include <util/byte_operators.h>
#include <util/c_types.h>
#include <util/cprover_prefix.h>
#include <util/expr_iterator.h>
#include <util/expr_util.h>
#include <util/message.h>
#include <util/namespace.h>
#include <util/pointer_expr.h>
#include <util/pointer_offset_size.h>
#include <util/simplify_expr.h>
#include <util/std_code.h>
#include <util/std_expr.h>
#include <util/std_types.h>
#include <util/string_constant.h>
#include <util/symbol.h>

#include <goto-programs/goto_model.h>

#include <ansi-c/ansi_c_parse_tree.h>

#include "static_race_library.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <tuple>
#include <vector>

namespace
{
using objsett = std::set<irep_idt>;
using instructiont = goto_programt::instructiont;

const irep_idt unknown_object = "$unknown";
const irep_idt string_object = "$string-literal";
const irep_idt thread_return_object = "$thread-return";
const irep_idt errno_object = "$errno";
const irep_idt atomic_object = "$atomic";

/// An offset that the analysis does not know (any byte of the object).
constexpr std::int64_t any_offset = -1;

bool starts_with(const irep_idt &id, const std::string &prefix)
{
  return id2string(id).rfind(prefix, 0) == 0;
}

/// \p n as a byte count or offset, if it is one (not negative, not huge).
std::optional<std::int64_t> to_int64(const mp_integer &n)
{
  if(n < 0 || n > mp_integer{std::int64_t{1} << 48})
    return {};
  return numeric_cast_v<std::int64_t>(n);
}

const exprt &strip_casts(const exprt &e)
{
  const exprt *p = &e;
  while(p->id() == ID_typecast)
    p = &to_typecast_expr(*p).op();
  return *p;
}

bool has_pointer(const typet &type, const namespacet &ns)
{
  return type.id() == ID_pointer || has_subtype(type, ID_pointer, ns);
}

/// A pointer's target: an object and a byte offset in it.
struct targett
{
  irep_idt object;
  std::int64_t offset = any_offset;

  bool operator<(const targett &o) const
  {
    return std::tie(object, offset) < std::tie(o.object, o.offset);
  }
  bool operator==(const targett &o) const
  {
    return object == o.object && offset == o.offset;
  }
};

using targetst = std::set<targett>;

/// The bytes that an lvalue denotes: an object, an offset and a size (the
/// whole object if either is not known).
struct locationt
{
  irep_idt object;
  std::int64_t offset = any_offset;
  std::int64_t size = any_offset;
};

/// A lock: the address (an object and a known offset) and the kind (part
/// of the name: a spin lock and a mutex at one address are two locks).
/// The atomic sections are one lock (atomic_object).
struct lock_idt
{
  irep_idt object;
  std::int64_t offset = 0;
  irep_idt kind;

  bool operator<(const lock_idt &o) const
  {
    return std::tie(object, offset, kind) <
           std::tie(o.object, o.offset, o.kind);
  }
  bool operator==(const lock_idt &o) const
  {
    return object == o.object && offset == o.offset && kind == o.kind;
  }
  bool same_address(const lock_idt &o) const
  {
    return object == o.object && offset == o.offset;
  }
};

const lock_idt atomic_lock{atomic_object, 0, "atomic"};

std::string to_string(const lock_idt &l)
{
  if(l.object == atomic_object)
    return "the atomic sections";
  return id2string(l.object) + "@" + std::to_string(l.offset) + " (" +
         id2string(l.kind) + ")";
}

/// The digest of an access: must-held locks (in any mode, and those held
/// exclusively), creation sites that may and that must have executed in
/// the thread (location numbers), must-joined threads.
struct statet
{
  bool reached = false;
  std::set<lock_idt> locks;
  std::set<lock_idt> exclusive;
  std::set<unsigned> created;
  std::set<unsigned> must_created;
  std::set<int> joined;

  bool operator<(const statet &o) const
  {
    return std::tie(reached, locks, exclusive, created, must_created, joined) <
           std::tie(
             o.reached,
             o.locks,
             o.exclusive,
             o.created,
             o.must_created,
             o.joined);
  }
};

template <typename T>
bool intersect(std::set<T> &dest, const std::set<T> &src)
{
  bool changed = false;
  for(auto it = dest.begin(); it != dest.end();)
  {
    if(src.count(*it) == 0)
    {
      it = dest.erase(it);
      changed = true;
    }
    else
      ++it;
  }
  return changed;
}

bool merge(statet &dest, const statet &src)
{
  if(!src.reached)
    return false;
  if(!dest.reached)
  {
    dest = src;
    return true;
  }
  bool changed = intersect(dest.locks, src.locks);
  changed |= intersect(dest.exclusive, src.exclusive);
  for(unsigned c : src.created)
    changed |= dest.created.insert(c).second;
  changed |= intersect(dest.must_created, src.must_created);
  changed |= intersect(dest.joined, src.joined);
  return changed;
}

/// An access of bytes [lo, hi) of an object (hi == any_offset: from lo to
/// the end; lo == any_offset: the whole object).
struct accesst
{
  irep_idt object;
  std::int64_t lo = any_offset;
  std::int64_t hi = any_offset;
  bool write = false;
  bool atomic = false;
  /// a lock operation's access of its lock (not a write that could break
  /// the lock's mutual exclusion)
  bool lock_op = false;
  /// the lock of a lock operation (none: not unique)
  std::optional<lock_idt> lock;
  /// a static initialisation or a lock's initialisation (see
  /// find_unreliable_locks)
  bool initialises = false;
  int tid = 0;
  statet state;
  const instructiont *instruction = nullptr;
  irep_idt function;

  bool operator<(const accesst &o) const
  {
    return std::tie(
             object,
             lo,
             hi,
             write,
             atomic,
             lock_op,
             lock,
             initialises,
             tid,
             instruction,
             state) <
           std::tie(
             o.object,
             o.lo,
             o.hi,
             o.write,
             o.atomic,
             o.lock_op,
             o.lock,
             o.initialises,
             o.tid,
             o.instruction,
             o.state);
  }
};

/// Whether two accesses of one object may touch a common byte.
bool overlap(const accesst &a, const accesst &b)
{
  if(a.lo == any_offset || b.lo == any_offset)
    return true;
  const bool a_open = a.hi == any_offset, b_open = b.hi == any_offset;
  return (b_open || a.lo < b.hi) && (a_open || b.lo < a.hi);
}

struct fn_infot
{
  std::vector<goto_programt::const_targett> instructions;
  std::vector<std::vector<std::size_t>> successors;
  std::vector<bool> in_loop;
};

struct fn_resultt
{
  std::vector<statet> in;
  statet exit;
};

/// An emulated lock (SV-COMP's __VERIFIER_atomic_acquire/release): an
/// atomic function whose body is [assume(x == a);] x = k, x a global
/// variable or *p for a pointer parameter p.
struct emulated_lockt
{
  bool acquire = false;
  bool has_check = false;
  std::optional<irep_idt> global;
  std::size_t parameter = 0;
  /// the lock variable's type (part of the lock's name: operations of
  /// different widths on one address are different locks)
  typet type;
};

struct lock_targett
{
  std::optional<lock_idt> unique;
  /// the objects the lock pointer may point into
  objsett bases;
};

using historyt = std::vector<std::pair<unsigned, irep_idt>>;

struct threadt
{
  historyt history;
  irep_idt start;
  bool unique = true;
  bool registered = false;
  std::set<int> initial_joined;
  bool has_exit = false;
  std::set<int> exit_joined;
};

/// The functions that a call may call: functions the program defines,
/// C library functions of the table, and whether there are others (a
/// function without body that the table does not list, or a target the
/// analysis does not know).
struct calleest
{
  std::vector<irep_idt> functions;
  bool unknown = false;
};

class static_race_analysist
{
public:
  static_race_analysist(const goto_modelt &model, message_handlert &mh)
    : functions(model.goto_functions.function_map),
      ns(model.symbol_table),
      log(mh)
  {
  }

  static_race_resultt operator()();

private:
  const goto_functionst::function_mapt &functions;
  namespacet ns;
  messaget log;

  // ---- unresolved constructs (make the answer "unknown")
  struct unresolvedt
  {
    irep_idt function;
    const instructiont *instruction;
    std::string text;
  };
  std::map<std::pair<const instructiont *, std::string>, unresolvedt>
    unresolved;
  void unresolved_at(
    const irep_idt &function,
    const instructiont &instruction,
    const std::string &text)
  {
    unresolved.emplace(
      std::make_pair(&instruction, text),
      unresolvedt{function, &instruction, text});
  }

  // ---- functions
  std::map<irep_idt, fn_infot> infos;
  const fn_infot &info(const irep_idt &function);
  bool is_program_function(const irep_idt &function) const;
  const static_race_summaryt *summary(const irep_idt &function) const;
  bool is_noreturn_library(const irep_idt &function) const;
  calleest
  callees(const irep_idt &function, const instructiont &i, bool report = false);
  std::map<irep_idt, emulated_lockt> emulated_locks;
  void find_emulated_locks();
  bool is_assume_function(const irep_idt &function) const;
  std::optional<emulated_lockt>
  match_emulated_lock(const goto_functionst::goto_functiont &f) const;
  std::map<irep_idt, std::map<irep_idt, int>> multiplicities;
  const std::map<irep_idt, int> &multiplicity(const irep_idt &start);

  // ---- points-to
  std::map<irep_idt, targetst> pts;
  bool pts_changed = false;
  void add_pts(const irep_idt &object, const targetst &values);
  void add_unknown(const irep_idt &object)
  {
    add_pts(object, {targett{unknown_object, any_offset}});
  }
  const targetst &pts_of(const irep_idt &object) const;
  targetst contents(const targetst &targets) const;
  static targetst any_offsets(const targetst &targets);
  targetst shift(
    const targetst &targets,
    const exprt &distance,
    const typet &base) const;
  void values_rec(
    const exprt &e,
    const irep_idt &function,
    const instructiont &i,
    targetst &dest) const;
  void locations_rec(
    const exprt &lvalue,
    const irep_idt &function,
    const instructiont &i,
    std::vector<locationt> &dest) const;
  targetst
  values(const exprt &e, const irep_idt &function, const instructiont &i) const
  {
    targetst r;
    values_rec(e, function, i, r);
    return r;
  }
  std::vector<locationt> locations(
    const exprt &lvalue,
    const irep_idt &function,
    const instructiont &i) const
  {
    std::vector<locationt> r;
    locations_rec(lvalue, function, i, r);
    return r;
  }
  objsett bases(
    const exprt &lvalue,
    const irep_idt &function,
    const instructiont &i) const
  {
    objsett r;
    for(const auto &l : locations(lvalue, function, i))
      r.insert(l.object);
    return r;
  }
  static objsett objects(const targetst &targets)
  {
    objsett r;
    for(const auto &t : targets)
      r.insert(t.object);
    return r;
  }
  irep_idt heap_object(const irep_idt &function, const instructiont &i) const
  {
    return "$heap@" + id2string(function) + ":" +
           std::to_string(i.location_number);
  }
  static irep_idt return_object(const irep_idt &function)
  {
    return id2string(function) + "#return";
  }
  /// The variadic arguments of a function: va_start makes the list point
  /// to f#va (the pointers to the arguments' copies), which points to
  /// f#vaarg (the copies).
  static irep_idt va_object(const irep_idt &function)
  {
    return id2string(function) + "#va";
  }
  static irep_idt va_arg_object(const irep_idt &function)
  {
    return id2string(function) + "#vaarg";
  }
  /// pseudo objects (return values, variadic arguments): per call
  static bool is_pseudo(const irep_idt &object)
  {
    const std::string &s = id2string(object);
    return s.find("#return") != std::string::npos ||
           s.find("#va") != std::string::npos;
  }
  objsett reachable(const objsett &objects) const;
  void points_to();
  void seed_unassigned();
  void points_to_instruction(const irep_idt &function, const instructiont &i);
  void points_to_assign(
    const irep_idt &function,
    const instructiont &i,
    const exprt &lhs,
    const exprt &rhs);
  void points_to_other(const irep_idt &function, const instructiont &i);
  void points_to_call(
    const irep_idt &function,
    const instructiont &i,
    const irep_idt &callee);
  void points_to_library(
    const irep_idt &function,
    const instructiont &i,
    const irep_idt &callee,
    const static_race_summaryt &s);
  void store(
    const targetst &destination,
    const static_race_argumentt &a,
    const exprt::operandst &args,
    const irep_idt &function,
    const instructiont &i);
  std::set<irep_idt> start_routines;

  // ---- objects
  objsett escaped;
  void compute_escaped();
  bool is_internal(const irep_idt &object) const;
  bool is_shared(const irep_idt &object) const;
  bool is_undefined_extern(const irep_idt &object) const;
  bool is_unique_static(const irep_idt &object) const;
  bool is_atomic_lvalue(const exprt &lvalue) const;
  bool holds_only_pointers(const irep_idt &object) const;
  bool may_hold_pointers(const irep_idt &object) const;
  std::optional<std::int64_t> size_of(const typet &type) const;

  // ---- locks
  /// the size of each lock (from the operations' types)
  std::map<lock_idt, std::int64_t> lock_sizes;
  std::set<lock_idt> unreliable;
  std::vector<std::pair<objsett, std::set<lock_idt>>> ambiguous_releases;
  lock_targett lock_target(
    const exprt &pointer,
    const irep_idt &function,
    const instructiont &i,
    const irep_idt &kind,
    const typet &lock_type);
  lock_targett library_lock_target(
    const static_race_summaryt &s,
    const irep_idt &callee,
    const exprt::operandst &args,
    std::size_t index,
    const irep_idt &function,
    const instructiont &i);
  lock_targett emulated_target(
    const emulated_lockt &lock,
    const exprt::operandst &args,
    const irep_idt &function,
    const instructiont &i);
  void acquire(statet &s, const lock_targett &t, bool exclusive_mode) const;
  void release(statet &s, const lock_targett &t) const;
  void check_release(const statet &s, const lock_targett &t);

  // ---- handles of pthread_create
  std::map<irep_idt, unsigned> handle_site;
  void find_handles();
  void note_writes(
    const irep_idt &function,
    const instructiont &i,
    std::map<irep_idt, std::set<unsigned>> &create_writes,
    std::set<irep_idt> &other_writes,
    bool &unknown_write);

  // ---- threads
  std::vector<threadt> threads;
  std::map<historyt, int> tid_of;
  std::map<unsigned, std::set<int>> site_threads, prev_site_threads;
  std::vector<bool> prev_unique;
  /// By allocation site: the threads that execute it, and whether each
  /// executes it at most once (and is unique).
  std::map<irep_idt, std::pair<std::set<int>, bool>> allocators;
  /// The allocation sites that the program executes at most once: their
  /// object is a single object (from the previous round).
  std::set<irep_idt> unique_heap, prev_unique_heap;
  void
  note_allocation(int tid, const irep_idt &function, const instructiont &i);
  std::vector<int> thread_work;
  int make_child(int parent, unsigned site, const irep_idt &start, bool &u);
  void register_child(int child, bool u, const std::set<int> &joined);
  std::optional<int>
  joined_thread(int tid, const statet &s, const exprt &handle) const;
  int site_count(int tid, const irep_idt &function, const instructiont &site);
  void note_exit(int tid, const statet &s);

  // ---- dataflow
  using keyt = std::tuple<int, irep_idt, statet>;
  std::map<keyt, fn_resultt> memo;
  std::set<std::pair<int, irep_idt>> in_progress;
  std::set<irep_idt> recursive;
  bool has_destructors = false;
  /// whether the program may detach threads (joins of them return EINVAL
  /// at once)
  bool detaches = false;
  void find_detached();
  std::set<keyt> recorded;
  const fn_resultt &
  analyse(int tid, const irep_idt &function, const statet &entry);
  statet transfer(
    int tid,
    const irep_idt &function,
    const instructiont &i,
    const statet &s);
  statet transfer_call(
    int tid,
    const irep_idt &function,
    const instructiont &i,
    const irep_idt &callee,
    const statet &s);
  void transfer_library(
    int tid,
    const irep_idt &function,
    const instructiont &i,
    const irep_idt &callee,
    const static_race_summaryt &summary,
    statet &out);
  void record(int tid, const irep_idt &function, const statet &entry);
  void record_instruction(
    int tid,
    const irep_idt &function,
    const instructiont &i,
    const statet &s);
  void record_other(
    int tid,
    const irep_idt &function,
    const instructiont &i,
    const statet &s);
  void check_format(
    const irep_idt &function,
    const instructiont &i,
    const irep_idt &callee,
    const exprt &format);
  void record_call(
    int tid,
    const irep_idt &function,
    const instructiont &i,
    const statet &s);
  void record_callee(
    int tid,
    const irep_idt &function,
    const instructiont &i,
    const irep_idt &callee,
    const statet &s);
  void record_emulated(
    int tid,
    const irep_idt &function,
    const instructiont &i,
    const emulated_lockt &lock,
    const statet &s);
  void record_library(
    int tid,
    const irep_idt &function,
    const instructiont &i,
    const irep_idt &callee,
    const static_race_summaryt &summary,
    const statet &s);
  void record_create(
    int tid,
    const irep_idt &function,
    const instructiont &i,
    const statet &s);

  // ---- accesses
  std::map<int, std::set<accesst>> accesses;
  struct contextt
  {
    int tid;
    irep_idt function;
    const instructiont *instruction;
    const statet *state;
    /// a lock's initialisation (pthread_mutex_init and the like)
    bool initialises = false;
  };
  void add_access(
    const contextt &c,
    const locationt &l,
    bool write,
    bool atomic,
    bool lock_op = false,
    const std::optional<lock_idt> &lock = {});
  void add_target_accesses(
    const contextt &c,
    const targetst &targets,
    std::optional<std::int64_t> size,
    bool write,
    bool atomic = false,
    bool lock_op = false,
    const std::optional<lock_idt> &lock = {});
  void argument_accesses(
    const contextt &c,
    const contextt &pc,
    const irep_idt &callee,
    const static_race_summaryt &summary,
    const exprt::operandst &args);
  std::optional<std::int64_t> extent(
    const static_race_argumentt &a,
    const irep_idt &callee,
    const exprt::operandst &args) const;
  /// The targets of a pointer whose pointees are accessed: none (unless
  /// it is a constant) makes the access unresolved.
  targetst targets(
    const irep_idt &function,
    const instructiont &i,
    const exprt &pointer);
  void reads(const contextt &c, const exprt &e);
  void check_targets(const contextt &c, const exprt &lvalue);
  void address_reads(const contextt &c, const exprt &lvalue);
  void write(const contextt &c, const exprt &lvalue);
  void lvalue_access(const contextt &c, const exprt &lvalue, bool is_write);
  bool is_lvalue(const exprt &e) const;

  // ---- races
  std::set<int> closure(const std::set<int> &joined) const;
  bool not_started(const accesst &a, int other) const;
  bool may_happen_in_parallel(const accesst &a, const accesst &b) const;
  bool protected_by_lock(const accesst &a, const accesst &b) const;
  std::string describe(const accesst &a) const;
  std::string thread_name(int tid) const;
  bool run_threads();
  void find_unreliable_locks(
    const std::map<irep_idt, std::vector<const accesst *>> &by_object);
  void check_program();
  std::size_t rounds_used = 0;
  static_race_resultt
  report(const std::map<irep_idt, std::vector<const accesst *>> &by_object);
};

// ------------------------------------------------------------- objects

bool static_race_analysist::is_internal(const irep_idt &object) const
{
  return starts_with(object, CPROVER_PREFIX) ||
         starts_with(object, "symex::") || starts_with(object, "go::$");
}

bool static_race_analysist::is_unique_static(const irep_idt &object) const
{
  const symbolt *symbol;
  return !ns.lookup(object, symbol) && symbol->is_static_lifetime &&
         !symbol->is_thread_local && symbol->type.id() != ID_code;
}

bool static_race_analysist::is_shared(const irep_idt &object) const
{
  if(object == unknown_object)
    return true;
  if(object == thread_return_object)
    return false;
  // the errno of each thread (thread-local)
  if(object == errno_object)
    return escaped.count(object) != 0;
  // CBMC's own state: its bookkeeping (allocation tracking, the thread
  // model's ids) is no program memory; its other static objects are, as
  // are those the program published
  if(is_internal(object))
  {
    static const std::set<std::string> bookkeeping = {
      "dead_object",
      "deallocated",
      "new_object",
      "memory_leak",
      "alloca_object",
      "malloc_is_new_array",
      "max_malloc_size",
      "malloc_failure_mode",
      "malloc_failure_mode_return_null",
      "malloc_failure_mode_assert_then_assume",
      "malloc_may_fail",
      "next_thread_id",
      "threads_exited",
      "next_thread_key",
      "thread_key_dtors",
      "thread_keys",
      "thread_id",
      "rounding_mode"};
    const std::string name =
      id2string(object).substr(std::string{CPROVER_PREFIX}.size());
    if(escaped.count(object) != 0)
      return true;
    return is_unique_static(object) && bookkeeping.count(name) == 0 &&
           name.rfind("architecture_", 0) != 0;
  }
  if(object == string_object)
    return true;
  if(starts_with(object, "$heap@"))
    return escaped.count(object) != 0;
  const symbolt *symbol;
  if(ns.lookup(object, symbol))
  {
    // a pseudo object (a return value, variadic arguments) or a symbol the
    // analysis does not know: shared, to be safe
    return !is_pseudo(object);
  }
  if(symbol->type.id() == ID_code)
    return false;
  if(symbol->is_static_lifetime && !symbol->is_thread_local)
    return true;
  return escaped.count(object) != 0;
}

/// Whether \p object is an object that the program declares but does not
/// define, other than the C library's streams (stdin, stdout, stderr, which
/// the stdio functions read, see static_race_library.h).
bool static_race_analysist::is_undefined_extern(const irep_idt &object) const
{
  const symbolt *symbol;
  if(
    ns.lookup(object, symbol) || !symbol->is_extern || symbol->is_type ||
    symbol->type.id() == ID_code || symbol->value.is_not_nil() ||
    is_internal(object))
  {
    return false;
  }
  static const std::set<irep_idt> streams = {"stdin", "stdout", "stderr"};
  return streams.count(object) == 0;
}

bool static_race_analysist::is_atomic_lvalue(const exprt &lvalue) const
{
  for(const exprt *e = &lvalue;;)
  {
    if(e->type().get_bool(ID_C_atomic))
      return true;
    if(
      e->type().id() == ID_struct_tag &&
      ns.follow_tag(to_struct_tag_type(e->type())).get_bool(ID_C_atomic))
    {
      return true;
    }
    if(
      e->type().id() == ID_union_tag &&
      ns.follow_tag(to_union_tag_type(e->type())).get_bool(ID_C_atomic))
    {
      return true;
    }
    if(e->id() == ID_symbol)
    {
      const symbolt *symbol;
      return !ns.lookup(to_symbol_expr(*e).identifier(), symbol) &&
             symbol->type.get_bool(ID_C_atomic);
    }
    if(e->id() != ID_member && e->id() != ID_index && e->id() != ID_typecast)
      return false;
    e = &e->operands().front();
  }
}

/// Whether the object may hold pointers (data copied into it could then
/// make up a pointer that the analysis does not follow).
bool static_race_analysist::may_hold_pointers(const irep_idt &object) const
{
  const symbolt *symbol;
  if(ns.lookup(object, symbol))
    return true;
  return has_pointer(symbol->type, ns);
}

/// Whether the object holds pointers only (no data from which a copy could
/// build a pointer that the analysis does not follow).
bool static_race_analysist::holds_only_pointers(const irep_idt &object) const
{
  const symbolt *symbol;
  if(ns.lookup(object, symbol))
    return false;
  const typet *t = &symbol->type;
  while(t->id() == ID_array)
    t = &to_array_type(*t).element_type();
  return t->id() == ID_pointer;
}

std::optional<std::int64_t>
static_race_analysist::size_of(const typet &type) const
{
  if(type.id() == ID_empty || type.id() == ID_code)
    return {};
  auto size = pointer_offset_size(type, ns);
  if(!size.has_value())
    return {};
  return to_int64(size->get());
}

// ------------------------------------------------------------- functions

bool static_race_analysist::is_program_function(const irep_idt &f) const
{
  auto found = functions.find(f);
  if(found == functions.end() || !found->second.body_available())
    return false;
  // (a body of CBMC's library models in the input, which the analysis
  // does not trust: unknown, as is a program body claiming to be one)
  for(const auto &instruction : found->second.body.instructions)
  {
    const irep_idt &file = instruction.source_location().get_file();
    if(!file.empty())
      return !starts_with(file, "<builtin-library-");
  }
  return true;
}

const static_race_summaryt *
static_race_analysist::summary(const irep_idt &f) const
{
  auto found = functions.find(f);
  if(found != functions.end() && found->second.body_available())
    return nullptr;
  return static_race_library_summary(f);
}

bool static_race_analysist::is_noreturn_library(const irep_idt &f) const
{
  const auto *s = summary(f);
  return s != nullptr && (s->sync == static_race_synct::NORETURN ||
                          s->sync == static_race_synct::EXIT);
}

/// The functions that a call may call, by its function expression: a
/// function symbol, or the targets of a function pointer. With \p report,
/// a target that is neither the program's function nor in the table is
/// reported as unresolved.
calleest static_race_analysist::callees(
  const irep_idt &function,
  const instructiont &i,
  bool report)
{
  calleest r;
  const exprt &f = strip_casts(i.call_function());
  if(f.id() == ID_symbol)
    r.functions.push_back(to_symbol_expr(f).identifier());
  else
  {
    const exprt &pointer =
      f.id() == ID_dereference ? to_dereference_expr(f).pointer() : f;
    for(const auto &t : values(pointer, function, i))
    {
      const symbolt *symbol;
      if(
        t.object != unknown_object && !ns.lookup(t.object, symbol) &&
        symbol->type.id() == ID_code)
      {
        r.functions.push_back(t.object);
      }
      else
        r.unknown = true;
    }
    if(r.functions.empty())
      r.unknown = true;
    if(report && r.unknown)
      unresolved_at(function, i, "call through a pointer with unknown targets");
  }
  for(const auto &c : r.functions)
  {
    if(!is_program_function(c) && summary(c) == nullptr)
    {
      r.unknown = true;
      if(!report)
        continue;
      auto found = functions.find(c);
      if(found != functions.end() && found->second.body_available())
        unresolved_at(
          function, i, "call of " + id2string(c) + ", a C library model");
      else
      {
        unresolved_at(
          function,
          i,
          "call of " + id2string(c) +
            ", which the program does not define and the library table does "
            "not list");
      }
    }
  }
  return r;
}

const fn_infot &static_race_analysist::info(const irep_idt &function)
{
  auto found = infos.find(function);
  if(found != infos.end())
    return found->second;
  fn_infot &fi = infos[function];
  const auto &body = functions.at(function).body;
  std::map<const instructiont *, std::size_t> index;
  for(auto it = body.instructions.begin(); it != body.instructions.end(); ++it)
  {
    index[&*it] = fi.instructions.size();
    fi.instructions.push_back(it);
  }
  const std::size_t n = fi.instructions.size();
  fi.successors.resize(n);
  for(std::size_t k = 0; k < n; ++k)
  {
    for(const auto &t : body.get_successors(fi.instructions[k]))
    {
      if(t != body.instructions.end())
        fi.successors[k].push_back(index.at(&*t));
    }
  }
  // in a loop: on a cycle of the control-flow graph (reaches itself)
  fi.in_loop.assign(n, false);
  for(std::size_t k = 0; k < n; ++k)
  {
    std::vector<bool> seen(n, false);
    std::vector<std::size_t> stack = fi.successors[k];
    while(!stack.empty() && !fi.in_loop[k])
    {
      std::size_t j = stack.back();
      stack.pop_back();
      if(j == k)
        fi.in_loop[k] = true;
      else if(!seen[j])
      {
        seen[j] = true;
        for(std::size_t s : fi.successors[j])
          stack.push_back(s);
      }
    }
  }
  return fi;
}

static bool is_trivial(const instructiont &instruction)
{
  return instruction.is_decl() || instruction.is_dead() ||
         instruction.is_skip() || instruction.is_location();
}

/// Whether \p id aborts unless its argument holds (SV-COMP's
/// assume_abort_if_not): exactly `if(c != 0) goto end; abort(); end:`,
/// where abort is the C library's.
bool static_race_analysist::is_assume_function(const irep_idt &id) const
{
  const auto f = functions.find(id);
  if(
    f == functions.end() || !is_program_function(id) ||
    f->second.parameter_identifiers.size() != 1)
  {
    return false;
  }
  const irep_idt &param = f->second.parameter_identifiers.front();
  std::vector<goto_programt::const_targett> steps;
  const auto &body = f->second.body;
  for(auto it = body.instructions.begin(); it != body.instructions.end(); ++it)
  {
    if(!is_trivial(*it))
      steps.push_back(it);
  }
  if(
    steps.size() != 3 || !steps[0]->is_goto() ||
    !steps[1]->is_function_call() || !steps[2]->is_end_function())
  {
    return false;
  }
  const exprt &callee = steps[1]->call_function();
  if(
    callee.id() != ID_symbol ||
    to_symbol_expr(callee).identifier() != "abort" ||
    !is_noreturn_library("abort"))
  {
    return false;
  }
  auto target = steps[0]->get_target();
  while(target != body.instructions.end() && is_trivial(*target))
    ++target;
  if(target != steps[2])
    return false;
  // the jump over abort() is taken iff the parameter is not zero: c,
  // c != 0 or !(c == 0)
  const exprt &cond = steps[0]->condition();
  const exprt *x = nullptr;
  if(cond.id() == ID_notequal && to_notequal_expr(cond).rhs().is_zero())
    x = &to_notequal_expr(cond).lhs();
  else if(
    cond.id() == ID_not && to_not_expr(cond).op().id() == ID_equal &&
    to_equal_expr(to_not_expr(cond).op()).rhs().is_zero())
  {
    x = &to_equal_expr(to_not_expr(cond).op()).lhs();
  }
  else
    x = &cond;
  const exprt &v = strip_casts(*x);
  return v.id() == ID_symbol && to_symbol_expr(v).identifier() == param;
}

/// Whether \p e is \p target under casts that keep whether it is zero.
static bool keeps_zero(const exprt &e, const exprt &target)
{
  auto integer = [](const typet &x)
  {
    return x.id() == ID_signedbv || x.id() == ID_unsignedbv ||
           x.id() == ID_c_bool;
  };
  const exprt *p = &e;
  while(p->id() == ID_typecast)
  {
    const exprt &op = to_typecast_expr(*p).op();
    const typet &t = p->type();
    const typet &ot = op.type();
    if(t.id() == ID_bool)
    {
    }
    else if(
      integer(t) && (ot.id() == ID_bool ||
                     (integer(ot) && to_bitvector_type(t).get_width() >=
                                       to_bitvector_type(ot).get_width())))
    {
    }
    else
      return false;
    p = &op;
  }
  return *p == target;
}

/// The emulated lock that \p f is, if any: an atomic function whose body
/// is [assume(x == a);] x = k (an acquisition if a == 0 != k, a release if
/// k == 0 != a or there is no check), x a global variable or *p for a
/// pointer parameter p, k and a constants in x's type.
std::optional<emulated_lockt> static_race_analysist::match_emulated_lock(
  const goto_functionst::goto_functiont &f) const
{
  std::vector<const instructiont *> steps;
  for(const auto &instruction : f.body.instructions)
  {
    if(!is_trivial(instruction) && !instruction.is_end_function())
      steps.push_back(&instruction);
  }
  if(
    steps.size() < 3 || steps.size() > 4 || !steps.front()->is_atomic_begin() ||
    !steps.back()->is_atomic_end())
  {
    return {};
  }
  const auto &w = *steps[steps.size() - 2];
  if(!w.is_assign())
    return {};
  const exprt &lhs = w.assign_lhs();
  // (an integer or _Bool lock variable: no float, whose conversions of the
  // constants are not exact)
  if(
    lhs.type().id() != ID_signedbv && lhs.type().id() != ID_unsignedbv &&
    lhs.type().id() != ID_c_bool)
  {
    return {};
  }
  // (the value stored, in the variable's type)
  const exprt k = simplify_expr(
    typecast_exprt::conditional_cast(w.assign_rhs(), lhs.type()), ns);
  if(!k.is_constant())
    return {};
  emulated_lockt lock;
  const auto &params = f.parameter_identifiers;
  if(
    lhs.id() == ID_symbol && is_unique_static(to_symbol_expr(lhs).identifier()))
  {
    lock.global = to_symbol_expr(lhs).identifier();
  }
  else if(
    lhs.id() == ID_dereference &&
    strip_casts(to_dereference_expr(lhs).pointer()).id() == ID_symbol)
  {
    const irep_idt &p =
      to_symbol_expr(strip_casts(to_dereference_expr(lhs).pointer()))
        .identifier();
    auto pos = std::find(params.begin(), params.end(), p);
    if(pos == params.end())
      return {};
    lock.parameter = pos - params.begin();
  }
  else
    return {};
  std::optional<exprt> condition;
  if(steps.size() == 4)
  {
    const auto &check = *steps[1];
    if(check.is_assume())
      condition = check.condition();
    else if(
      check.is_function_call() && check.call_arguments().size() == 1 &&
      check.call_function().id() == ID_symbol &&
      is_assume_function(to_symbol_expr(check.call_function()).identifier()))
    {
      condition = check.call_arguments()[0];
    }
    else
      return {};
  }
  std::optional<exprt> a;
  if(condition.has_value())
  {
    const exprt &cond = strip_casts(*condition);
    if(cond.id() != ID_equal)
      return {};
    const exprt &l = to_equal_expr(cond).lhs();
    const exprt r = simplify_expr(
      typecast_exprt::conditional_cast(to_equal_expr(cond).rhs(), lhs.type()),
      ns);
    const exprt lc =
      simplify_expr(typecast_exprt::conditional_cast(l, lhs.type()), ns);
    if(keeps_zero(l, lhs) && r.is_constant())
      a = r;
    else if(keeps_zero(to_equal_expr(cond).rhs(), lhs) && lc.is_constant())
      a = lc;
    else
      return {};
  }
  lock.has_check = condition.has_value();
  lock.type = lhs.type();
  if(a.has_value() && a->is_zero() && !k.is_zero())
    lock.acquire = true;
  else if(k.is_zero() && (!a.has_value() || !a->is_zero()))
    lock.acquire = false;
  else
    return {};
  return lock;
}

void static_race_analysist::find_emulated_locks()
{
  for(const auto &f : functions)
  {
    if(
      !is_program_function(f.first) ||
      !starts_with(f.first, "__VERIFIER_atomic_"))
    {
      continue;
    }
    if(auto lock = match_emulated_lock(f.second))
    {
      emulated_locks[f.first] = *lock;
      log.debug() << "static race analysis: " << f.first << " is an emulated "
                  << (lock->acquire ? "acquisition" : "release")
                  << messaget::eom;
    }
  }
}

/// How often each function that thread start routine \p start may call
/// runs in one run of the thread: 0, 1, or 2 (more than once).
const std::map<irep_idt, int> &
static_race_analysist::multiplicity(const irep_idt &start)
{
  auto found = multiplicities.find(start);
  if(found != multiplicities.end())
    return found->second;
  std::map<irep_idt, int> m;
  // the functions that the thread may call, and the calls
  std::set<irep_idt> reachable{start};
  std::vector<irep_idt> work{start};
  // call sites: caller, in a loop, callee
  std::vector<std::tuple<irep_idt, bool, irep_idt>> calls;
  while(!work.empty())
  {
    irep_idt f = work.back();
    work.pop_back();
    const fn_infot &fi = info(f);
    for(std::size_t k = 0; k < fi.instructions.size(); ++k)
    {
      if(!fi.instructions[k]->is_function_call())
        continue;
      for(const auto &c : callees(f, *fi.instructions[k]).functions)
      {
        if(!is_program_function(c) || emulated_locks.count(c) != 0)
          continue;
        calls.emplace_back(f, fi.in_loop[k], c);
        if(reachable.insert(c).second)
          work.push_back(c);
      }
    }
  }
  for(const auto &f : reachable)
    m[f] = f == start ? 1 : 0;
  bool changed = true;
  while(changed)
  {
    changed = false;
    std::map<irep_idt, int> n;
    for(const auto &f : reachable)
      n[f] = f == start ? 1 : 0;
    for(const auto &call : calls)
    {
      int &x = n[std::get<2>(call)];
      x = std::min(2, x + (std::get<1>(call) ? 2 : m[std::get<0>(call)]));
    }
    for(const auto &f : reachable)
    {
      if(n[f] != m[f])
      {
        m[f] = n[f];
        changed = true;
      }
    }
  }
  return multiplicities.emplace(start, std::move(m)).first->second;
}

// ------------------------------------------------------------- points-to

const targetst &static_race_analysist::pts_of(const irep_idt &object) const
{
  static const targetst empty;
  auto it = pts.find(object);
  return it == pts.end() ? empty : it->second;
}

void static_race_analysist::add_pts(
  const irep_idt &object,
  const targetst &values)
{
  if(object == unknown_object || values.empty())
    return;
  auto &dest = pts[object];
  for(const auto &v : values)
  {
    // (offsets of one object beyond a few are not told apart: an offset
    // that pointer arithmetic changes in a loop would grow for ever)
    if(v.offset != any_offset)
    {
      if(dest.count(targett{v.object, any_offset}) != 0)
        continue;
      std::size_t n = 0;
      for(auto it = dest.lower_bound(targett{v.object, any_offset});
          it != dest.end() && it->object == v.object;
          ++it)
      {
        ++n;
      }
      if(n >= 8 && dest.count(v) == 0)
      {
        for(auto it = dest.lower_bound(targett{v.object, any_offset});
            it != dest.end() && it->object == v.object;)
        {
          it = dest.erase(it);
        }
        dest.insert(targett{v.object, any_offset});
        pts_changed = true;
        continue;
      }
    }
    pts_changed |= dest.insert(v).second;
  }
}

objsett static_race_analysist::reachable(const objsett &objects) const
{
  objsett r = objects;
  std::vector<irep_idt> work(objects.begin(), objects.end());
  while(!work.empty())
  {
    irep_idt o = work.back();
    work.pop_back();
    if(o == unknown_object)
      continue;
    for(const auto &v : pts_of(o))
    {
      if(r.insert(v.object).second)
        work.push_back(v.object);
    }
  }
  return r;
}

/// The pointers that the objects of \p targets hold (anywhere in them).
targetst static_race_analysist::contents(const targetst &targets) const
{
  targetst r;
  for(const auto &t : targets)
  {
    if(t.object == unknown_object)
      r.insert(targett{unknown_object, any_offset});
    else
    {
      const auto &p = pts_of(t.object);
      r.insert(p.begin(), p.end());
    }
  }
  return r;
}

targetst static_race_analysist::any_offsets(const targetst &targets)
{
  targetst r;
  for(const auto &t : targets)
    r.insert(targett{t.object, any_offset});
  return r;
}

/// \p targets moved by \p distance elements of type \p base (unknown
/// offsets unless both are known).
targetst static_race_analysist::shift(
  const targetst &targets,
  const exprt &distance,
  const typet &base) const
{
  // (arithmetic on bytes, through a char or void pointer, depends on the
  // layout of the object, which CBMC's may not match: unknown offsets;
  // arithmetic on other types stays in an array of that type)
  auto d = numeric_cast<mp_integer>(simplify_expr(distance, ns));
  auto size = size_of(base);
  if(!d.has_value() || !size.has_value() || *size <= 1)
    return any_offsets(targets);
  targetst r;
  for(const auto &t : targets)
  {
    if(t.offset == any_offset)
    {
      r.insert(t);
      continue;
    }
    const mp_integer o = mp_integer{t.offset} + *d * *size;
    // (outside the object: undefined, but the object stays the same)
    const symbolt *symbol;
    std::optional<std::int64_t> object_size;
    if(!ns.lookup(t.object, symbol))
      object_size = size_of(symbol->type);
    const auto offset = to_int64(o);
    if(
      !offset.has_value() ||
      (object_size.has_value() && *offset > *object_size))
      r.insert(targett{t.object, any_offset});
    else
      r.insert(targett{t.object, *offset});
  }
  return r;
}

void static_race_analysist::values_rec(
  const exprt &e,
  const irep_idt &function,
  const instructiont &i,
  targetst &dest) const
{
  // (truth values carry no pointers)
  if(e.type().id() == ID_bool)
    return;
  const irep_idt &id = e.id();
  const bool pointer_typed = e.type().id() == ID_pointer;
  if(id == ID_symbol)
  {
    const irep_idt &s = to_symbol_expr(e).identifier();
    if(e.type().id() == ID_code)
      dest.insert(targett{s, 0});
    else
    {
      const auto &p = pts_of(s);
      dest.insert(p.begin(), p.end());
    }
  }
  else if(id == ID_address_of)
  {
    for(const auto &l : locations(to_address_of_expr(e).object(), function, i))
      dest.insert(targett{l.object, l.offset});
  }
  else if(id == ID_dereference)
  {
    targetst pointers;
    values_rec(to_dereference_expr(e).pointer(), function, i, pointers);
    targetst c = contents(pointers);
    dest.insert(c.begin(), c.end());
    // (a pointer loaded from an object that holds no pointers: its bits
    // came from data that the analysis does not follow)
    if(has_pointer(e.type(), ns))
    {
      for(const auto &o : pointers)
      {
        const symbolt *symbol;
        if(
          !ns.lookup(o.object, symbol) && symbol->type.id() != ID_code &&
          !may_hold_pointers(o.object))
        {
          dest.insert(targett{unknown_object, any_offset});
        }
      }
    }
  }
  else if(id == ID_member)
  {
    const exprt &op = to_member_expr(e).struct_op();
    if(
      (op.type().id() == ID_union_tag || op.type().id() == ID_union) &&
      has_pointer(e.type(), ns))
    {
      // (a pointer read from a union that holds other data too)
      const union_typet &u = op.type().id() == ID_union_tag
                               ? ns.follow_tag(to_union_tag_type(op.type()))
                               : to_union_type(op.type());
      for(const auto &component : u.components())
      {
        if(component.type() != e.type())
          dest.insert(targett{unknown_object, any_offset});
      }
    }
    values_rec(op, function, i, dest);
  }
  else if(
    (id == ID_byte_extract_little_endian || id == ID_byte_extract_big_endian) &&
    has_pointer(e.type(), ns))
  {
    dest.insert(targett{unknown_object, any_offset});
    for(const auto &op : e.operands())
      values_rec(op, function, i, dest);
  }
  else if(id == ID_index)
    values_rec(to_index_expr(e).array(), function, i, dest);
  else if(id == ID_typecast)
  {
    const exprt &op = to_typecast_expr(e).op();
    targetst v;
    values_rec(op, function, i, v);
    if(pointer_typed && op.type().id() != ID_pointer)
    {
      // an integer made a pointer: only the null pointer is known
      if(!(op.is_constant() && op.is_zero()))
        dest.insert(targett{unknown_object, any_offset});
      v = any_offsets(v);
    }
    else if(!pointer_typed)
      v = any_offsets(v);
    dest.insert(v.begin(), v.end());
  }
  else if((id == ID_plus || id == ID_minus) && pointer_typed)
  {
    // pointer arithmetic: the pointer operand, moved
    const exprt *pointer = nullptr, *distance = nullptr;
    for(const auto &op : e.operands())
    {
      if(op.type().id() == ID_pointer && pointer == nullptr)
        pointer = &op;
      else
        distance = &op;
    }
    targetst v;
    if(pointer != nullptr)
      values_rec(*pointer, function, i, v);
    if(pointer != nullptr && distance != nullptr && e.operands().size() == 2)
    {
      const exprt d =
        id == ID_minus ? exprt{unary_minus_exprt{*distance}} : *distance;
      v = shift(v, d, to_pointer_type(e.type()).base_type());
    }
    else
      v = any_offsets(v);
    dest.insert(v.begin(), v.end());
    for(const auto &op : e.operands())
    {
      if(&op != pointer)
      {
        targetst w;
        values_rec(op, function, i, w);
        w = any_offsets(w);
        dest.insert(w.begin(), w.end());
      }
    }
  }
  else if(id == ID_constant)
  {
    if(pointer_typed && !to_constant_expr(e).is_null_pointer() && !e.is_zero())
    {
      dest.insert(targett{unknown_object, any_offset});
    }
  }
  else if(id == ID_string_constant)
  {
  }
  else if(id == ID_side_effect)
  {
    const irep_idt &statement = to_side_effect_expr(e).get_statement();
    if(statement == ID_allocate)
      dest.insert(targett{heap_object(function, i), 0});
    else if(statement == ID_va_start)
      dest.insert(targett{va_object(function), 0});
    else if(statement == ID_nondet)
    {
      if(has_pointer(e.type(), ns))
        dest.insert(targett{unknown_object, any_offset});
    }
    else
      dest.insert(targett{unknown_object, any_offset});
  }
  else if(id == ID_nondet_symbol)
  {
    if(has_pointer(e.type(), ns))
      dest.insert(targett{unknown_object, any_offset});
  }
  else if(id == ID_object_address)
    dest.insert(targett{to_object_address_expr(e).object_identifier(), 0});
  else if(
    id == ID_if || id == ID_struct || id == ID_array || id == ID_union ||
    id == ID_with || id == ID_array_list || id == ID_vector)
  {
    // (selections and aggregates pass pointers on unchanged)
    for(const auto &op : e.operands())
      values_rec(op, function, i, dest);
  }
  else
  {
    // (other operations: the pointers they may be computed from, at
    // unknown offsets)
    targetst v;
    for(const auto &op : e.operands())
      values_rec(op, function, i, v);
    v = any_offsets(v);
    dest.insert(v.begin(), v.end());
  }
}

void static_race_analysist::locations_rec(
  const exprt &e,
  const irep_idt &function,
  const instructiont &i,
  std::vector<locationt> &dest) const
{
  const irep_idt &id = e.id();
  const auto size = size_of(e.type());
  const std::int64_t n = size.value_or(any_offset);
  if(id == ID_symbol)
    dest.push_back(locationt{to_symbol_expr(e).identifier(), 0, n});
  else if(id == ID_dereference)
  {
    for(const auto &t : values(to_dereference_expr(e).pointer(), function, i))
      dest.push_back(locationt{t.object, t.offset, n});
  }
  else if(id == ID_member)
  {
    const member_exprt &m = to_member_expr(e);
    std::vector<locationt> inner;
    locations_rec(m.struct_op(), function, i, inner);
    const typet &type = m.struct_op().type();
    // (a member of a union: the whole object, as the members' layouts are
    // the compiler's, which CBMC's may not match; the offsets of members
    // of structs only tell members apart)
    std::optional<mp_integer> offset;
    if(type.id() == ID_struct_tag || type.id() == ID_struct)
    {
      const struct_typet &st = type.id() == ID_struct_tag
                                 ? ns.follow_tag(to_struct_tag_type(type))
                                 : to_struct_type(type);
      // (bit-fields: the member's offset is no byte offset)
      const auto &component = st.get_component(m.get_component_name());
      if(component.is_not_nil() && component.type().id() != ID_c_bit_field)
      {
        if(auto o = member_offset(st, m.get_component_name(), ns))
          offset = o->get();
      }
    }
    for(auto l : inner)
    {
      const auto o = offset.has_value() ? to_int64(*offset) : std::nullopt;
      if(l.offset != any_offset && o.has_value())
        l.offset += *o;
      else
        l.offset = any_offset;
      l.size = offset.has_value() ? n : any_offset;
      dest.push_back(l);
    }
  }
  else if(id == ID_index)
  {
    const index_exprt &ix = to_index_expr(e);
    std::vector<locationt> inner;
    locations_rec(ix.array(), function, i, inner);
    auto index = numeric_cast<mp_integer>(simplify_expr(ix.index(), ns));
    for(auto l : inner)
    {
      const auto o = index.has_value() && size.has_value()
                       ? to_int64(*index * *size)
                       : std::nullopt;
      if(l.offset != any_offset && o.has_value())
      {
        l.offset += *o;
        l.size = n;
      }
      else
      {
        l.offset = any_offset;
        l.size = any_offset;
      }
      dest.push_back(l);
    }
  }
  else if(id == ID_typecast)
  {
    std::vector<locationt> inner;
    locations_rec(to_typecast_expr(e).op(), function, i, inner);
    for(auto l : inner)
    {
      l.size = n;
      dest.push_back(l);
    }
  }
  else if(
    id == ID_byte_extract_little_endian || id == ID_byte_extract_big_endian)
  {
    // (bytes of an object of another type: the whole object, as a byte
    // offset depends on the layout)
    std::vector<locationt> inner;
    locations_rec(to_byte_extract_expr(e).op(), function, i, inner);
    for(auto l : inner)
    {
      l.offset = any_offset;
      l.size = any_offset;
      dest.push_back(l);
    }
  }
  else if(id == ID_if)
  {
    locations_rec(to_if_expr(e).true_case(), function, i, dest);
    locations_rec(to_if_expr(e).false_case(), function, i, dest);
  }
  else if(id == ID_string_constant)
    dest.push_back(locationt{string_object, any_offset, any_offset});
  else if(id == ID_object_address)
  {
    dest.push_back(
      locationt{to_object_address_expr(e).object_identifier(), 0, n});
  }
  else if(id == ID_array || id == ID_struct || id == ID_constant)
  {
    // a temporary
  }
  else
    dest.push_back(locationt{unknown_object, any_offset, any_offset});
}

/// Objects whose pointers CBMC never assigns (envp's strings, extern
/// objects without definition) point anywhere.
void static_race_analysist::seed_unassigned()
{
  for(const auto &entry : ns.get_symbol_table().symbols)
  {
    const symbolt &symbol = entry.second;
    if(
      !symbol.is_static_lifetime || symbol.type.id() == ID_code ||
      symbol.is_type || !has_pointer(symbol.type, ns))
    {
      continue;
    }
    if(
      symbol.name == "envp'" || symbol.value.id() == ID_nondet ||
      (symbol.is_extern && symbol.value.is_nil()))
    {
      add_unknown(symbol.name);
    }
  }
}

void static_race_analysist::points_to_assign(
  const irep_idt &function,
  const instructiont &i,
  const exprt &lhs,
  const exprt &rhs)
{
  targetst v = values(rhs, function, i);
  // A store of data into an object that may hold pointers may make up a
  // pointer that the analysis does not follow: a store of a type that is
  // not a pointer (a byte, an integer, a float, a bit-field, also a
  // constant other than 0, which may be an address), through a
  // dereference, into a member of a union (whose other members may be
  // pointers, read by any route) or into bytes.
  const exprt *root = &lhs;
  bool overlaid = false;
  while(root->id() == ID_member || root->id() == ID_index ||
        root->id() == ID_byte_extract_little_endian ||
        root->id() == ID_byte_extract_big_endian || root->id() == ID_typecast)
  {
    const exprt &op = root->operands().front();
    if(
      root->id() == ID_byte_extract_little_endian ||
      root->id() == ID_byte_extract_big_endian ||
      (root->id() == ID_member &&
       (op.type().id() == ID_union_tag || op.type().id() == ID_union)))
    {
      overlaid = true;
    }
    root = &op;
  }
  const bool data_store =
    !(rhs.is_constant() && rhs.is_zero()) && !has_pointer(lhs.type(), ns);
  const bool punning_store = data_store && root->id() == ID_dereference;
  for(const auto &o : bases(lhs, function, i))
  {
    if(data_store && overlaid && may_hold_pointers(o))
      add_unknown(o);
    else if(punning_store && may_hold_pointers(o))
    {
      const symbolt *symbol;
      const bool typed = ns.lookup(o, symbol)
                           ? (root->type().id() == ID_struct_tag ||
                              root->type().id() == ID_union_tag) &&
                               root != &lhs
                           : symbol->type == root->type();
      if(!typed)
        add_unknown(o);
    }
    add_pts(o, v);
  }
}

void static_race_analysist::points_to_other(
  const irep_idt &function,
  const instructiont &i)
{
  const codet &code = i.get_other();
  const irep_idt &statement = code.get_statement();
  if(code.operands().size() >= 2 && statement == ID_array_set)
  {
    targetst v = values(code.op1(), function, i);
    if(!code.op1().is_constant())
      v.insert(targett{unknown_object, any_offset});
    for(const auto &o : objects(values(code.op0(), function, i)))
      add_pts(o, v);
  }
  else if(
    code.operands().size() >= 2 &&
    (statement == ID_array_copy || statement == ID_array_replace))
  {
    // (copying data that is no pointer into pointers: unknown)
    targetst sources = values(code.op1(), function, i);
    targetst v = contents(sources);
    for(const auto &o : objects(sources))
    {
      if(!holds_only_pointers(o))
        v.insert(targett{unknown_object, any_offset});
    }
    for(const auto &o : objects(values(code.op0(), function, i)))
      add_pts(o, v);
  }
  else if(code.operands().size() >= 1 && statement == ID_havoc_object)
  {
    for(const auto &o : objects(values(code.op0(), function, i)))
      add_unknown(o);
  }
}

void static_race_analysist::points_to_instruction(
  const irep_idt &function,
  const instructiont &i)
{
  if(i.is_assign())
    points_to_assign(function, i, i.assign_lhs(), i.assign_rhs());
  else if(i.is_set_return_value())
    add_pts(return_object(function), values(i.return_value(), function, i));
  else if(i.is_other())
    points_to_other(function, i);
  else if(i.is_function_call())
  {
    for(const auto &callee : callees(function, i).functions)
      points_to_call(function, i, callee);
  }
}

void static_race_analysist::points_to_call(
  const irep_idt &function,
  const instructiont &i,
  const irep_idt &callee)
{
  const auto &args = i.call_arguments();
  const exprt &lhs = i.call_lhs();
  if(emulated_locks.count(callee) != 0)
    return;
  if(is_program_function(callee))
  {
    const auto &params = functions.at(callee).parameter_identifiers;
    for(std::size_t k = 0; k < params.size() && k < args.size(); ++k)
      add_pts(params[k], values(args[k], function, i));
    for(std::size_t k = params.size(); k < args.size(); ++k)
    {
      add_pts(va_object(callee), {targett{va_arg_object(callee), any_offset}});
      add_pts(va_arg_object(callee), values(args[k], function, i));
    }
    if(lhs.is_not_nil())
    {
      for(const auto &o : bases(lhs, function, i))
        add_pts(o, pts_of(return_object(callee)));
    }
  }
  else if(const auto *s = summary(callee))
    points_to_library(function, i, callee, *s);
  else if(lhs.is_not_nil() && has_pointer(lhs.type(), ns))
  {
    for(const auto &o : bases(lhs, function, i))
      add_unknown(o);
  }
}

/// What a library function \p callee does to pointers: its results, what
/// it stores through its arguments, the threads' arguments and results.
void static_race_analysist::points_to_library(
  const irep_idt &function,
  const instructiont &i,
  const irep_idt &callee,
  const static_race_summaryt &s)
{
  using st = static_race_synct;
  const auto &args = i.call_arguments();
  const exprt &lhs = i.call_lhs();
  if(s.sync == st::CREATE && args.size() >= 4)
  {
    for(const auto &t : values(args[2], function, i))
    {
      if(!is_program_function(t.object))
        continue;
      start_routines.insert(t.object);
      const auto &params = functions.at(t.object).parameter_identifiers;
      if(!params.empty())
        add_pts(params.front(), values(args[3], function, i));
      add_pts(thread_return_object, pts_of(return_object(t.object)));
    }
  }
  else if(s.sync == st::EXIT_THREAD && !args.empty())
    add_pts(thread_return_object, values(args[0], function, i));
  // the result
  targetst result;
  switch(s.returns)
  {
  case static_race_returnt::NONE:
    // (a pointer the table does not expect)
    if(lhs.is_not_nil() && has_pointer(lhs.type(), ns))
      result.insert(targett{unknown_object, any_offset});
    break;
  case static_race_returnt::ARGUMENT:
    if(s.returned_argument < args.size())
      result = any_offsets(values(args[s.returned_argument], function, i));
    break;
  case static_race_returnt::FRESH:
  {
    const irep_idt heap = heap_object(function, i);
    result.insert(targett{heap, 0});
    if(s.copies_argument && !args.empty())
      add_pts(heap, contents(values(args[0], function, i)));
    break;
  }
  case static_race_returnt::ERRNO:
    result.insert(targett{errno_object, 0});
    break;
  case static_race_returnt::UNKNOWN:
    result.insert(targett{unknown_object, any_offset});
    break;
  }
  if(lhs.is_not_nil())
  {
    for(const auto &o : bases(lhs, function, i))
      add_pts(o, result);
  }
  // the stores through the arguments
  for(const auto &a : s.arguments)
  {
    if(a.write && a.index < args.size())
      store(values(args[a.index], function, i), a, args, function, i);
  }
  if(s.varargs == static_race_varargst::WRITE)
  {
    const auto &params = to_code_type(ns.lookup(callee).type).parameters();
    for(std::size_t k = params.size(); k < args.size(); ++k)
    {
      for(const auto &o : objects(values(args[k], function, i)))
      {
        if(may_hold_pointers(o))
          add_unknown(o);
      }
    }
  }
}

/// A library function's write through an argument, \p a, of the objects
/// \p destination: what it stores, as far as pointers are concerned.
void static_race_analysist::store(
  const targetst &destination,
  const static_race_argumentt &a,
  const exprt::operandst &args,
  const irep_idt &function,
  const instructiont &i)
{
  using ct = static_race_contentt;
  const bool has_value = a.value_argument < args.size();
  for(const auto &o : objects(destination))
  {
    switch(a.content)
    {
    case ct::NONE:
      break;
    case ct::FILL:
      if(has_value && simplify_expr(args[a.value_argument], ns).is_zero())
      {
        break;
      }
      if(may_hold_pointers(o))
        add_unknown(o);
      break;
    case ct::DATA:
      if(may_hold_pointers(o))
        add_unknown(o);
      break;
    case ct::COPY:
    {
      if(!has_value)
      {
        add_unknown(o);
        break;
      }
      // (copying data that is no pointer into pointers: unknown)
      targetst sources = values(args[a.value_argument], function, i);
      add_pts(o, contents(sources));
      if(may_hold_pointers(o))
      {
        for(const auto &source : objects(sources))
        {
          if(!holds_only_pointers(source))
            add_unknown(o);
        }
      }
      break;
    }
    case ct::POINTER_INTO:
      if(has_value)
        add_pts(o, any_offsets(values(args[a.value_argument], function, i)));
      break;
    case ct::FRESH:
      add_pts(o, {targett{heap_object(function, i), 0}});
      break;
    case ct::THREAD_RESULT:
      add_pts(o, pts_of(thread_return_object));
      break;
    }
  }
}

void static_race_analysist::points_to()
{
  seed_unassigned();
  do
  {
    pts_changed = false;
    for(const auto &f : functions)
    {
      if(!is_program_function(f.first))
        continue;
      for(const auto &i : f.second.body.instructions)
        points_to_instruction(f.first, i);
    }
  } while(pts_changed);
}

void static_race_analysist::compute_escaped()
{
  std::vector<irep_idt> work;
  auto add = [&](const targetst &values)
  {
    for(const auto &v : values)
    {
      if(escaped.insert(v.object).second)
        work.push_back(v.object);
    }
  };
  for(const auto &entry : pts)
  {
    const irep_idt &o = entry.first;
    // (CBMC's pointer-tracking globals are no program memory)
    static const std::set<irep_idt> tracking = {
      CPROVER_PREFIX "dead_object",
      CPROVER_PREFIX "deallocated",
      CPROVER_PREFIX "new_object",
      CPROVER_PREFIX "memory_leak",
      CPROVER_PREFIX "alloca_object"};
    bool root = o == thread_return_object ||
                (is_unique_static(o) && tracking.count(o) == 0);
    if(!root)
    {
      // thread-local statics and locals are no roots; unknown symbols are
      const symbolt *symbol;
      if(ns.lookup(o, symbol))
        root = !starts_with(o, "$heap@") && !is_pseudo(o) && o != errno_object;
    }
    if(root)
      add(entry.second);
  }
  for(const auto &f : start_routines)
  {
    const auto &params = functions.at(f).parameter_identifiers;
    if(!params.empty())
      add(pts_of(params.front()));
  }
  while(!work.empty())
  {
    irep_idt o = work.back();
    work.pop_back();
    add(pts_of(o));
  }
}

// ------------------------------------------------------------- locks

/// The lock that \p pointer points to: unique if it points to one known
/// byte offset of one object that exists once (a static object, or a
/// heap object of an allocation site that runs at most once), so that
/// every spelling of one lock (through casts, unions or pointers) gives
/// the same lock.
lock_targett static_race_analysist::lock_target(
  const exprt &pointer,
  const irep_idt &function,
  const instructiont &i,
  const irep_idt &kind,
  const typet &lock_type)
{
  lock_targett t;
  const targetst v = values(pointer, function, i);
  t.bases = objects(v);
  if(v.size() != 1)
    return t;
  const targett &target = *v.begin();
  if(
    target.offset == any_offset ||
    !(is_unique_static(target.object) ||
      prev_unique_heap.count(target.object) != 0))
  {
    return t;
  }
  lock_idt id{target.object, target.offset, kind};
  t.unique = id;
  const auto size = size_of(lock_type);
  auto &s = lock_sizes[id];
  if(!size.has_value())
    s = any_offset;
  else if(s != any_offset)
    s = std::max(s, *size);
  return t;
}

/// The lock that argument \p index of a call of library lock operation
/// \p callee points to.
lock_targett static_race_analysist::library_lock_target(
  const static_race_summaryt &s,
  const irep_idt &callee,
  const exprt::operandst &args,
  std::size_t index,
  const irep_idt &function,
  const instructiont &i)
{
  if(index >= args.size())
    return lock_targett{};
  static const std::map<static_race_lock_kindt, irep_idt> names = {
    {static_race_lock_kindt::NONE, "lock"},
    {static_race_lock_kindt::MUTEX, "mutex"},
    {static_race_lock_kindt::SPIN, "spin"},
    {static_race_lock_kindt::RWLOCK, "rwlock"}};
  // (the lock's size: the parameter's pointee type)
  typet lock_type = empty_typet{};
  const auto &params = to_code_type(ns.lookup(callee).type).parameters();
  if(index < params.size() && params[index].type().id() == ID_pointer)
    lock_type = to_pointer_type(params[index].type()).base_type();
  return lock_target(
    args[index], function, i, names.at(s.lock_kind), lock_type);
}

lock_targett static_race_analysist::emulated_target(
  const emulated_lockt &lock,
  const exprt::operandst &args,
  const irep_idt &function,
  const instructiont &i)
{
  auto size = pointer_offset_bits(lock.type, ns);
  const irep_idt kind = "emulated" +
                        (size.has_value() ? integer2string(size->get()) : "?") +
                        (lock.type.id() == ID_signedbv ? "s" : "u");
  if(lock.global.has_value())
  {
    return lock_target(
      address_of_exprt{ns.lookup(*lock.global).symbol_expr()},
      function,
      i,
      kind,
      lock.type);
  }
  if(lock.parameter < args.size())
    return lock_target(args[lock.parameter], function, i, kind, lock.type);
  return lock_targett{};
}

void static_race_analysist::acquire(
  statet &s,
  const lock_targett &t,
  bool exclusive_mode) const
{
  if(!t.unique.has_value())
    return;
  // (a write lock while holding the read lock may fail: EDEADLK)
  if(
    exclusive_mode && s.locks.count(*t.unique) != 0 &&
    s.exclusive.count(*t.unique) == 0)
  {
    return;
  }
  s.locks.insert(*t.unique);
  if(exclusive_mode)
    s.exclusive.insert(*t.unique);
}

/// A release of the lock(s) that \p t names: every lock at the address
/// (of any kind), or, if not unique, every lock in the objects that the
/// pointer may point into.
void static_race_analysist::release(statet &s, const lock_targett &t) const
{
  const bool anything = t.bases.empty() || t.bases.count(unknown_object) != 0;
  auto released = [&](const lock_idt &l)
  {
    if(l == atomic_lock)
      return false;
    if(t.unique.has_value())
      return l.same_address(*t.unique);
    return anything || t.bases.count(l.object) != 0;
  };
  for(auto *set : {&s.locks, &s.exclusive})
  {
    for(auto it = set->begin(); it != set->end();)
    {
      if(released(*it))
        it = set->erase(it);
      else
        ++it;
    }
  }
}

void static_race_analysist::check_release(
  const statet &s,
  const lock_targett &t)
{
  if(t.unique.has_value())
  {
    if(s.locks.count(*t.unique) == 0)
      unreliable.insert(*t.unique);
  }
  else
    ambiguous_releases.emplace_back(t.bases, s.locks);
}

// ------------------------------------------------------------- handles

/// The objects that \p i writes, other than those that pthread_create
/// writes as handles (\p create_writes, by site).
void static_race_analysist::note_writes(
  const irep_idt &function,
  const instructiont &i,
  std::map<irep_idt, std::set<unsigned>> &create_writes,
  std::set<irep_idt> &other_writes,
  bool &unknown_write)
{
  auto other = [&](const objsett &objects)
  {
    for(const auto &o : objects)
    {
      if(o == unknown_object)
        unknown_write = true;
      other_writes.insert(o);
    }
  };
  if(i.is_assign())
    other(bases(i.assign_lhs(), function, i));
  else if(i.is_other())
  {
    const codet &code = i.get_other();
    if(!code.operands().empty())
      other(objects(values(code.op0(), function, i)));
  }
  else if(i.is_function_call())
  {
    if(i.call_lhs().is_not_nil())
      other(bases(i.call_lhs(), function, i));
    const auto &args = i.call_arguments();
    for(const auto &c : callees(function, i).functions)
    {
      const auto *s = summary(c);
      if(s != nullptr && s->sync == static_race_synct::CREATE && !args.empty())
      {
        // (a handle that the site may write or not is no handle)
        const objsett targets = objects(values(args[0], function, i));
        for(const auto &o : targets)
        {
          create_writes[o].insert(i.location_number);
          if(targets.size() != 1)
            other_writes.insert(o);
        }
      }
      else if(!is_program_function(c) || emulated_locks.count(c) != 0)
      {
        // (writes through pointer arguments)
        for(const auto &a : args)
          other(objects(values(a, function, i)));
      }
    }
  }
}

/// The handle variables: integer variables that exactly one
/// pthread_create site writes and nothing else.
void static_race_analysist::find_handles()
{
  std::map<irep_idt, std::set<unsigned>> create_writes;
  std::set<irep_idt> other_writes;
  bool unknown_write = false;
  for(const auto &f : functions)
  {
    if(!is_program_function(f.first) || f.first == CPROVER_PREFIX "initialize")
      continue;
    for(const auto &i : f.second.body.instructions)
      note_writes(f.first, i, create_writes, other_writes, unknown_write);
  }
  if(unknown_write)
    return;
  for(const auto &w : create_writes)
  {
    const symbolt *symbol;
    if(
      w.second.size() == 1 && other_writes.count(w.first) == 0 &&
      !ns.lookup(w.first, symbol) &&
      (symbol->type.id() == ID_unsignedbv || symbol->type.id() == ID_signedbv))
    {
      handle_site[w.first] = *w.second.begin();
    }
  }
}

void static_race_analysist::find_detached()
{
  for(const auto &f : functions)
  {
    if(!is_program_function(f.first))
      continue;
    for(const auto &i : f.second.body.instructions)
    {
      if(!i.is_function_call())
        continue;
      for(const auto &c : callees(f.first, i).functions)
      {
        const auto *s = summary(c);
        if(s != nullptr && s->sync == static_race_synct::DETACH)
          detaches = true;
      }
    }
  }
}

// ------------------------------------------------------------- threads

int static_race_analysist::site_count(
  int tid,
  const irep_idt &function,
  const instructiont &site)
{
  const fn_infot &fi = info(function);
  for(std::size_t k = 0; k < fi.instructions.size(); ++k)
  {
    if(&*fi.instructions[k] == &site && fi.in_loop[k])
      return 2;
  }
  const auto &m = multiplicity(threads[tid].start);
  auto found = m.find(function);
  return found == m.end() ? 2 : found->second;
}

void static_race_analysist::note_allocation(
  int tid,
  const irep_idt &function,
  const instructiont &i)
{
  auto &a = allocators[heap_object(function, i)];
  if(a.first.empty())
    a.second = true;
  a.first.insert(tid);
  if(!threads[tid].unique || site_count(tid, function, i) > 1)
    a.second = false;
}

int static_race_analysist::make_child(
  int parent,
  unsigned site,
  const irep_idt &start,
  bool &collapsed)
{
  historyt h = threads[parent].history;
  const std::pair<unsigned, irep_idt> element{site, start};
  auto pos = std::find(h.begin(), h.end(), element);
  collapsed = pos != h.end();
  if(collapsed)
    h.erase(pos + 1, h.end());
  else
    h.push_back(element);
  auto found = tid_of.find(h);
  if(found != tid_of.end())
    return found->second;
  int tid = static_cast<int>(threads.size());
  tid_of[h] = tid;
  threadt t;
  t.history = h;
  t.start = start;
  threads.push_back(t);
  return tid;
}

void static_race_analysist::register_child(
  int child,
  bool u,
  const std::set<int> &joined)
{
  threadt &t = threads[child];
  if(!t.registered)
  {
    t.registered = true;
    t.unique = u;
    t.initial_joined = joined;
    thread_work.push_back(child);
    return;
  }
  bool changed = false;
  if(t.unique && !u)
  {
    t.unique = false;
    changed = true;
  }
  changed |= intersect(t.initial_joined, joined);
  if(
    changed && std::find(thread_work.begin(), thread_work.end(), child) ==
                 thread_work.end())
  {
    thread_work.push_back(child);
  }
}

/// The thread that a join of \p handle in thread \p tid in state \p s must
/// join, if one: the handle holds the id of the one thread of a creation
/// site of \p tid that must have run, as no other instruction writes it.
std::optional<int> static_race_analysist::joined_thread(
  int tid,
  const statet &s,
  const exprt &handle) const
{
  const exprt &h = strip_casts(handle);
  if(h.id() != ID_symbol || detaches)
    return {};
  auto site = handle_site.find(to_symbol_expr(h).identifier());
  if(site == handle_site.end() || s.must_created.count(site->second) == 0)
    return {};
  auto created = prev_site_threads.find(site->second);
  if(created == prev_site_threads.end() || created->second.size() != 1)
    return {};
  int b = *created->second.begin();
  if(
    static_cast<std::size_t>(b) >= prev_unique.size() || !prev_unique[b] ||
    static_cast<std::size_t>(tid) >= prev_unique.size() || !prev_unique[tid])
  {
    return {};
  }
  const historyt &hb = threads[b].history;
  const historyt &ht = threads[tid].history;
  if(
    hb.size() != ht.size() + 1 || !std::equal(ht.begin(), ht.end(), hb.begin()))
  {
    return {};
  }
  return b;
}

/// Thread \p tid may end in state \p s: its joins so far are those that it
/// has at its end.
void static_race_analysist::note_exit(int tid, const statet &s)
{
  threadt &t = threads[tid];
  if(!t.has_exit)
  {
    t.has_exit = true;
    t.exit_joined = s.joined;
  }
  else
    intersect(t.exit_joined, s.joined);
}

// ------------------------------------------------------------- dataflow

const fn_resultt &static_race_analysist::analyse(
  int tid,
  const irep_idt &function,
  const statet &entry)
{
  keyt key{tid, function, entry};
  auto found = memo.find(key);
  if(found != memo.end())
    return found->second;
  in_progress.insert({tid, function});
  const fn_infot &fi = info(function);
  fn_resultt result;
  result.in.resize(fi.instructions.size());
  if(!fi.instructions.empty())
  {
    result.in[0] = entry;
    std::set<std::size_t> work{0};
    while(!work.empty())
    {
      std::size_t k = *work.begin();
      work.erase(work.begin());
      const instructiont &i = *fi.instructions[k];
      if(i.is_end_function())
      {
        merge(result.exit, result.in[k]);
        continue;
      }
      statet out = transfer(tid, function, i, result.in[k]);
      if(!out.reached)
        continue;
      for(std::size_t j : fi.successors[k])
      {
        if(merge(result.in[j], out))
          work.insert(j);
      }
    }
  }
  in_progress.erase({tid, function});
  return memo.emplace(key, std::move(result)).first->second;
}

statet static_race_analysist::transfer(
  int tid,
  const irep_idt &function,
  const instructiont &i,
  const statet &s)
{
  statet out = s;
  // (abort, exit: no execution continues)
  if(i.is_assume() && simplify_expr(i.condition(), ns).is_false())
    out.reached = false;
  else if(i.is_atomic_begin())
  {
    out.locks.insert(atomic_lock);
    out.exclusive.insert(atomic_lock);
  }
  else if(i.is_atomic_end())
  {
    out.locks.erase(atomic_lock);
    out.exclusive.erase(atomic_lock);
  }
  else if(i.is_function_call())
  {
    const calleest c = callees(function, i);
    statet merged;
    for(const auto &callee : c.functions)
      merge(merged, transfer_call(tid, function, i, callee, s));
    // (a call the analysis does not resolve is reported; its effect is
    // taken as none)
    if(c.unknown)
      merge(merged, s);
    out = merged;
  }
  return out;
}

statet static_race_analysist::transfer_call(
  int tid,
  const irep_idt &function,
  const instructiont &i,
  const irep_idt &callee,
  const statet &s)
{
  statet out = s;
  const auto &args = i.call_arguments();
  auto emulated = emulated_locks.find(callee);
  if(emulated != emulated_locks.end())
  {
    const emulated_lockt &lock = emulated->second;
    lock_targett t = emulated_target(lock, args, function, i);
    if(lock.acquire)
      acquire(out, t, true);
    else
      release(out, t);
  }
  else if(is_program_function(callee))
  {
    if(in_progress.count({tid, callee}) != 0)
    {
      unresolved_at(function, i, "recursive call of " + id2string(callee));
      recursive.insert(callee);
      out.reached = false;
    }
    else
      out = analyse(tid, callee, s).exit;
  }
  else if(const auto *summary_of = summary(callee))
    transfer_library(tid, function, i, callee, *summary_of, out);
  return out;
}

void static_race_analysist::transfer_library(
  int tid,
  const irep_idt &function,
  const instructiont &i,
  const irep_idt &callee,
  const static_race_summaryt &summary_of,
  statet &out)
{
  using st = static_race_synct;
  const auto &args = i.call_arguments();
  switch(summary_of.sync)
  {
  case st::CREATE:
    out.created.insert(i.location_number);
    out.must_created.insert(i.location_number);
    break;
  case st::JOIN:
    if(!args.empty())
    {
      if(auto b = joined_thread(tid, out, args[0]))
        out.joined.insert(*b);
    }
    break;
  case st::EXIT_THREAD:
  case st::NORETURN:
  case st::EXIT:
    out.reached = false;
    break;
  case st::ACQUIRE:
  case st::ACQUIRE_SHARED:
    acquire(
      out,
      library_lock_target(summary_of, callee, args, 0, function, i),
      summary_of.sync == st::ACQUIRE);
    break;
  case st::RELEASE:
    release(out, library_lock_target(summary_of, callee, args, 0, function, i));
    break;
  case st::WAIT:
  case st::NONE:
  case st::TRY_ACQUIRE:
  case st::LOCK_INIT:
  case st::LOCK_DESTROY:
  case st::DETACH:
  case st::ALLOCATE:
    // (pthread_cond_wait returns holding the mutex again)
    break;
  }
}

void static_race_analysist::record(
  int tid,
  const irep_idt &function,
  const statet &entry)
{
  if(!recorded.insert(keyt{tid, function, entry}).second)
    return;
  const fn_resultt &r = analyse(tid, function, entry);
  const fn_infot &fi = info(function);
  for(std::size_t k = 0; k < fi.instructions.size(); ++k)
  {
    if(r.in[k].reached)
      record_instruction(tid, function, *fi.instructions[k], r.in[k]);
  }
}

bool static_race_analysist::is_lvalue(const exprt &e) const
{
  const irep_idt &id = e.id();
  if(id == ID_symbol)
    return e.type().id() != ID_code;
  if(id == ID_dereference || id == ID_string_constant)
    return true;
  if(id == ID_member)
    return is_lvalue(to_member_expr(e).struct_op());
  if(id == ID_index)
    return is_lvalue(to_index_expr(e).array());
  if(id == ID_byte_extract_little_endian || id == ID_byte_extract_big_endian)
    return is_lvalue(e.operands().front());
  return false;
}

void static_race_analysist::add_access(
  const contextt &c,
  const locationt &l,
  bool write,
  bool atomic,
  bool lock_op,
  const std::optional<lock_idt> &lock)
{
  if(!is_shared(l.object))
    return;
  if(l.object == unknown_object)
  {
    unresolved_at(
      c.function,
      *c.instruction,
      "access through a pointer with unknown targets");
    return;
  }
  if(is_undefined_extern(l.object))
  {
    unresolved_at(
      c.function,
      *c.instruction,
      "access of " + id2string(l.object) +
        ", which the program declares but does not define (it may be "
        "another object, as linker symbols are)");
    return;
  }
  accesst a;
  a.object = l.object;
  if(l.offset != any_offset)
  {
    a.lo = l.offset;
    a.hi = l.size == any_offset ? any_offset : l.offset + l.size;
  }
  a.write = write;
  a.atomic = atomic || c.state->locks.count(atomic_lock) != 0;
  a.lock_op = lock_op;
  a.initialises = c.initialises || c.function == CPROVER_PREFIX "initialize";
  a.lock = lock;
  a.tid = c.tid;
  a.state = *c.state;
  a.instruction = c.instruction;
  a.function = c.function;
  accesses[c.tid].insert(std::move(a));
}

/// Accesses of \p size bytes (the rest of the object if not known) at
/// each of \p targets.
void static_race_analysist::add_target_accesses(
  const contextt &c,
  const targetst &targets,
  std::optional<std::int64_t> size,
  bool write,
  bool atomic,
  bool lock_op,
  const std::optional<lock_idt> &lock)
{
  for(const auto &t : targets)
  {
    add_access(
      c,
      locationt{t.object, t.offset, size.value_or(any_offset)},
      write,
      atomic,
      lock_op,
      lock);
  }
}

void static_race_analysist::address_reads(
  const contextt &c,
  const exprt &lvalue)
{
  const irep_idt &id = lvalue.id();
  if(id == ID_symbol || id == ID_string_constant)
    return;
  if(id == ID_dereference)
    reads(c, to_dereference_expr(lvalue).pointer());
  else if(id == ID_member)
    address_reads(c, to_member_expr(lvalue).struct_op());
  else if(id == ID_index)
  {
    address_reads(c, to_index_expr(lvalue).array());
    reads(c, to_index_expr(lvalue).index());
  }
  else if(id == ID_typecast)
    address_reads(c, to_typecast_expr(lvalue).op());
  else if(
    id == ID_byte_extract_little_endian || id == ID_byte_extract_big_endian)
  {
    address_reads(c, lvalue.operands()[0]);
    for(std::size_t k = 1; k < lvalue.operands().size(); ++k)
      reads(c, lvalue.operands()[k]);
  }
  else if(id == ID_if)
  {
    reads(c, to_if_expr(lvalue).cond());
    address_reads(c, to_if_expr(lvalue).true_case());
    address_reads(c, to_if_expr(lvalue).false_case());
  }
  else
  {
    for(const auto &op : lvalue.operands())
      reads(c, op);
  }
}

targetst static_race_analysist::targets(
  const irep_idt &function,
  const instructiont &i,
  const exprt &pointer)
{
  targetst v = values(pointer, function, i);
  if(
    v.empty() && pointer.type().id() == ID_pointer &&
    !strip_casts(pointer).is_constant())
  {
    unresolved_at(function, i, "pointer argument without targets");
  }
  return v;
}

/// A dereference whose pointer has no known target (a pointer laundered
/// through data that the points-to analysis does not follow) is
/// unresolved, unless the pointer is the null constant.
void static_race_analysist::check_targets(
  const contextt &c,
  const exprt &lvalue)
{
  const exprt *e = &lvalue;
  while(e->id() == ID_member || e->id() == ID_index || e->id() == ID_typecast ||
        e->id() == ID_byte_extract_little_endian ||
        e->id() == ID_byte_extract_big_endian)
  {
    e = &e->operands().front();
  }
  if(e->id() != ID_dereference)
    return;
  const exprt &pointer = strip_casts(to_dereference_expr(*e).pointer());
  if(pointer.is_constant())
    return;
  if(values(pointer, c.function, *c.instruction).empty())
  {
    unresolved_at(
      c.function, *c.instruction, "dereference of a pointer without targets");
  }
}

void static_race_analysist::lvalue_access(
  const contextt &c,
  const exprt &lvalue,
  bool is_write)
{
  check_targets(c, lvalue);
  const bool atomic = is_atomic_lvalue(lvalue);
  for(const auto &l : locations(lvalue, c.function, *c.instruction))
    add_access(c, l, is_write, atomic);
  address_reads(c, lvalue);
}

void static_race_analysist::reads(const contextt &c, const exprt &e)
{
  if(e.id() == ID_array_equal)
  {
    // (reads the arrays that its pointer operands point to)
    for(const auto &op : e.operands())
    {
      reads(c, op);
      add_target_accesses(c, values(op, c.function, *c.instruction), {}, false);
    }
    return;
  }
  if(is_lvalue(e))
  {
    lvalue_access(c, e, false);
    return;
  }
  if(e.id() == ID_address_of)
  {
    address_reads(c, to_address_of_expr(e).object());
    return;
  }
  for(const auto &op : e.operands())
    reads(c, op);
}

void static_race_analysist::write(const contextt &c, const exprt &lvalue)
{
  lvalue_access(c, lvalue, true);
}

void static_race_analysist::record_other(
  int tid,
  const irep_idt &function,
  const instructiont &i,
  const statet &s)
{
  contextt c{tid, function, &i, &s};
  const codet &code = i.get_other();
  const irep_idt &statement = code.get_statement();
  if(statement == ID_array_set && code.operands().size() >= 2)
  {
    reads(c, code.op0());
    reads(c, code.op1());
    add_target_accesses(c, targets(function, i, code.op0()), {}, true);
  }
  else if(
    (statement == ID_array_copy || statement == ID_array_replace) &&
    code.operands().size() >= 2)
  {
    reads(c, code.op0());
    reads(c, code.op1());
    add_target_accesses(c, targets(function, i, code.op0()), {}, true);
    add_target_accesses(c, targets(function, i, code.op1()), {}, false);
  }
  else if(statement == ID_array_equal && code.operands().size() >= 2)
  {
    reads(c, code.op0());
    reads(c, code.op1());
    add_target_accesses(c, targets(function, i, code.op0()), {}, false);
    add_target_accesses(c, targets(function, i, code.op1()), {}, false);
    if(code.operands().size() >= 3 && code.op2().is_not_nil())
      write(c, code.op2());
  }
  else if(statement == ID_havoc_object && code.operands().size() >= 1)
  {
    reads(c, code.op0());
    add_target_accesses(c, targets(function, i, code.op0()), {}, true);
  }
  else if(statement == ID_expression)
  {
    for(const auto &op : code.operands())
      reads(c, op);
  }
  else if(
    statement == ID_printf || statement == ID_input || statement == ID_output)
  {
    // (these read what their pointers reach)
    for(const auto &op : code.operands())
    {
      reads(c, op);
      for(const auto &o : reachable(objects(values(op, function, i))))
        add_access(c, locationt{o, any_offset, any_offset}, false, false);
    }
  }
  else if(statement == ID_fence)
  {
  }
  else if(statement == ID_asm)
    unresolved_at(function, i, "inline assembly");
  else
    unresolved_at(function, i, "statement " + id2string(statement));
}

void static_race_analysist::record_instruction(
  int tid,
  const irep_idt &function,
  const instructiont &i,
  const statet &s)
{
  contextt c{tid, function, &i, &s};
  switch(i.type())
  {
  case ASSIGN:
    reads(c, i.assign_rhs());
    write(c, i.assign_lhs());
    break;
  case ASSERT:
    reads(c, i.condition());
    // (a failing assert() calls __assert_fail, which writes to stderr: it
    // reads the C library's variable stderr, if the program declares it)
    if(const symbolt *stream = ns.get_symbol_table().lookup("stderr"))
    {
      add_access(
        c, locationt{stream->name, any_offset, any_offset}, false, false);
    }
    break;
  case GOTO:
    reads(c, i.condition());
    break;
  case ASSUME:
    reads(c, i.condition());
    // (a path that ends here: the thread's joins so far are those it has
    // at its end)
    if(simplify_expr(i.condition(), ns).is_false())
      note_exit(tid, s);
    break;
  case SET_RETURN_VALUE:
    reads(c, i.return_value());
    break;
  case OTHER:
    record_other(tid, function, i, s);
    break;
  case FUNCTION_CALL:
    record_call(tid, function, i, s);
    break;
  case START_THREAD:
  case END_THREAD:
    unresolved_at(function, i, "thread created by START_THREAD");
    break;
  case THROW:
  case CATCH:
    unresolved_at(function, i, "exceptions");
    break;
  case NO_INSTRUCTION_TYPE:
  case SKIP:
  case LOCATION:
  case END_FUNCTION:
  case ATOMIC_BEGIN:
  case ATOMIC_END:
  case DECL:
  case DEAD:
  case INCOMPLETE_GOTO:
    break;
  }
}

/// Whether \p text is a printf format whose conversions only read their
/// arguments: each is %[n$][flags][width][.precision][length]conversion
/// with a conversion among diouxXeEfFgGaAcsp% (no %n, which writes, nor
/// glibc's extensions such as %m, the I flag or the Z and w lengths).
static bool reading_printf_format(const std::string &text)
{
  auto digits = [&text](std::size_t &j)
  {
    while(j < text.size() && isdigit(text[j]))
      ++j;
  };
  // a width or precision: digits, or * with an optional position
  auto amount = [&](std::size_t &j)
  {
    if(j < text.size() && text[j] == '*')
    {
      ++j;
      std::size_t k = j;
      digits(k);
      if(k > j && k < text.size() && text[k] == '$')
        j = k + 1;
    }
    else
      digits(j);
  };
  for(std::size_t k = 0; k < text.size(); ++k)
  {
    if(text[k] != '%')
      continue;
    std::size_t j = k + 1;
    // a position
    std::size_t p = j;
    digits(p);
    if(p > j && p < text.size() && text[p] == '$')
      j = p + 1;
    while(j < text.size() &&
          std::string{"-+ #0'"}.find(text[j]) != std::string::npos)
    {
      ++j;
    }
    amount(j);
    if(j < text.size() && text[j] == '.')
    {
      ++j;
      amount(j);
    }
    for(const char *length : {"hh", "ll", "h", "l", "L", "q", "j", "z", "t"})
    {
      const std::string l = length;
      if(text.compare(j, l.size(), l) == 0)
      {
        j += l.size();
        break;
      }
    }
    if(
      j >= text.size() ||
      std::string{"diouxXeEfFgGaAcsp%"}.find(text[j]) == std::string::npos)
    {
      return false;
    }
    k = j;
  }
  return true;
}

/// The printf family writes through %n: the format must be a string
/// literal whose conversions only read (reading_printf_format).
void static_race_analysist::check_format(
  const irep_idt &function,
  const instructiont &i,
  const irep_idt &callee,
  const exprt &format)
{
  bool ok = false;
  const exprt *e = &strip_casts(format);
  if(e->id() == ID_address_of)
  {
    e = &to_address_of_expr(*e).object();
    if(e->id() == ID_index && to_index_expr(*e).index().is_zero())
      e = &to_index_expr(*e).array();
    if(e->id() == ID_string_constant)
      ok = reading_printf_format(id2string(to_string_constant(*e).value()));
  }
  if(!ok)
    unresolved_at(function, i, "format of " + id2string(callee));
}

/// How many bytes access \p a of a call of \p callee covers, if known.
std::optional<std::int64_t> static_race_analysist::extent(
  const static_race_argumentt &a,
  const irep_idt &callee,
  const exprt::operandst &args) const
{
  switch(a.extent)
  {
  case static_race_extentt::POINTEE:
  {
    const auto &params = to_code_type(ns.lookup(callee).type).parameters();
    if(a.index < params.size() && params[a.index].type().id() == ID_pointer)
      return size_of(to_pointer_type(params[a.index].type()).base_type());
    return {};
  }
  case static_race_extentt::BYTES:
  {
    if(a.size_argument >= args.size())
      return {};
    exprt size = args[a.size_argument];
    if(a.has_size_factor)
    {
      if(a.size_factor >= args.size())
        return {};
      size = mult_exprt{
        size,
        typecast_exprt::conditional_cast(args[a.size_factor], size.type())};
    }
    auto n = numeric_cast<mp_integer>(simplify_expr(size, ns));
    if(!n.has_value())
      return {};
    return to_int64(*n);
  }
  case static_race_extentt::OBJECT:
    return {};
  }
  UNREACHABLE;
}

/// The accesses of a call of library function \p callee: those of its
/// arguments' objects (\p c: before the call, \p pc: after it), of the
/// variadic arguments' objects, and of errno.
void static_race_analysist::argument_accesses(
  const contextt &c,
  const contextt &pc,
  const irep_idt &callee,
  const static_race_summaryt &summary_of,
  const exprt::operandst &args)
{
  using st = static_race_synct;
  const contextt &at =
    summary_of.sync == st::ACQUIRE || summary_of.sync == st::ACQUIRE_SHARED ||
        summary_of.sync == st::CREATE || summary_of.sync == st::JOIN
      ? pc
      : c;
  const bool lock_family = summary_of.lock_kind != static_race_lock_kindt::NONE;
  for(const auto &a : summary_of.arguments)
  {
    if(a.index >= args.size() || args[a.index].type().id() != ID_pointer)
      continue;
    const targetst t = targets(c.function, *c.instruction, args[a.index]);
    // the lock operations' accesses of their locks
    std::optional<lock_idt> lock;
    const bool lock_op =
      lock_family && ((a.index == 0 && summary_of.sync != st::WAIT) ||
                      (a.index == 1 && summary_of.sync == st::WAIT));
    if(lock_op)
    {
      lock = library_lock_target(
               summary_of, callee, args, a.index, c.function, *c.instruction)
               .unique;
    }
    const auto size = extent(a, callee, args);
    // (a lock's initialisation and destruction are plain writes that may
    // break its mutual exclusion, see find_unreliable_locks)
    const bool plain_lock_write =
      summary_of.sync == st::LOCK_INIT || summary_of.sync == st::LOCK_DESTROY;
    if(a.read)
      add_target_accesses(at, t, size, false, a.atomic, lock_op, lock);
    if(a.write)
    {
      contextt init = at;
      init.initialises = summary_of.sync == st::LOCK_INIT;
      add_target_accesses(
        init, t, size, true, a.atomic, lock_op && !plain_lock_write, lock);
    }
  }
  if(summary_of.varargs != static_race_varargst::NONE)
  {
    const auto &params = to_code_type(ns.lookup(callee).type).parameters();
    for(std::size_t k = params.size(); k < args.size(); ++k)
    {
      // (a variadic argument that is no pointer may still carry one: its
      // targets, if any, are accessed; none is no error here)
      const targetst t = values(args[k], c.function, *c.instruction);
      if(
        t.empty() && args[k].type().id() == ID_pointer &&
        !strip_casts(args[k]).is_constant())
      {
        unresolved_at(
          c.function, *c.instruction, "pointer argument without targets");
      }
      if(summary_of.varargs == static_race_varargst::READ)
      {
        for(const auto &o : reachable(objects(t)))
          add_access(c, locationt{o, any_offset, any_offset}, false, false);
      }
      else
        add_target_accesses(c, t, {}, true);
    }
  }
  // (the C library's global variables that it reads, if the program
  // declares them)
  for(const auto &name : summary_of.reads_globals)
  {
    const symbolt *symbol;
    if(!ns.lookup(name, symbol))
      add_access(c, locationt{name, any_offset, any_offset}, false, false);
  }
  if(summary_of.sets_errno)
    add_access(c, locationt{errno_object, any_offset, any_offset}, true, false);
}

void static_race_analysist::record_create(
  int tid,
  const irep_idt &function,
  const instructiont &i,
  const statet &s)
{
  const auto &args = i.call_arguments();
  if(args.size() < 4)
  {
    unresolved_at(function, i, "pthread_create without its arguments");
    return;
  }
  const targetst starts = values(args[2], function, i);
  if(starts.empty())
    unresolved_at(function, i, "start routine not resolved");
  for(const auto &t : starts)
  {
    if(!is_program_function(t.object) || emulated_locks.count(t.object) != 0)
    {
      unresolved_at(
        function,
        i,
        "start routine " + id2string(t.object) +
          " is no function that the program defines");
      continue;
    }
    bool collapsed;
    int child = make_child(tid, i.location_number, t.object, collapsed);
    bool u =
      !collapsed && threads[tid].unique && site_count(tid, function, i) <= 1;
    site_threads[i.location_number].insert(child);
    register_child(child, u, s.joined);
  }
}

void static_race_analysist::record_library(
  int tid,
  const irep_idt &function,
  const instructiont &i,
  const irep_idt &callee,
  const static_race_summaryt &summary_of,
  const statet &s)
{
  using st = static_race_synct;
  const auto &args = i.call_arguments();
  statet post = s;
  transfer_library(tid, function, i, callee, summary_of, post);
  contextt c{tid, function, &i, &s};
  contextt pc{tid, function, &i, &post};
  if(summary_of.has_format)
  {
    if(summary_of.format_argument < args.size())
      check_format(function, i, callee, args[summary_of.format_argument]);
    else
      unresolved_at(function, i, "format of " + id2string(callee));
  }
  argument_accesses(c, pc, callee, summary_of, args);
  switch(summary_of.sync)
  {
  case st::CREATE:
    record_create(tid, function, i, s);
    break;
  case st::EXIT_THREAD:
    note_exit(tid, s);
    // (if main ends so, the process ends with the last thread, as if it
    // called exit: the destructors run then, which the analysis does not
    // follow)
    if(tid == 0 && has_destructors)
    {
      unresolved_at(
        function, i, "pthread_exit of main with destructor functions");
    }
    break;
  case st::RELEASE:
    check_release(
      s, library_lock_target(summary_of, callee, args, 0, function, i));
    break;
  case st::WAIT:
    check_release(
      s, library_lock_target(summary_of, callee, args, 1, function, i));
    break;
  case st::ALLOCATE:
    note_allocation(tid, function, i);
    break;
  case st::EXIT:
    // (exit runs the destructors, in the calling thread)
    if(has_destructors)
      unresolved_at(function, i, "exit with destructor functions");
    break;
  case st::NONE:
  case st::ACQUIRE:
  case st::ACQUIRE_SHARED:
  case st::TRY_ACQUIRE:
  case st::LOCK_INIT:
  case st::LOCK_DESTROY:
  case st::JOIN:
  case st::DETACH:
  case st::NORETURN:
    break;
  }
  if(i.call_lhs().is_not_nil() && post.reached)
    write(pc, i.call_lhs());
}

void static_race_analysist::record_emulated(
  int tid,
  const irep_idt &function,
  const instructiont &i,
  const emulated_lockt &lock,
  const statet &s)
{
  const auto &args = i.call_arguments();
  statet post = s;
  lock_targett t = emulated_target(lock, args, function, i);
  if(lock.acquire)
    acquire(post, t, true);
  else
    release(post, t);
  contextt c{tid, function, &i, &s};
  contextt pc{tid, function, &i, &post};
  targetst objects;
  if(lock.global.has_value())
    objects = {targett{*lock.global, 0}};
  else if(lock.parameter < args.size())
    objects = targets(function, i, args[lock.parameter]);
  const auto size = size_of(lock.type);
  if(lock.has_check)
    add_target_accesses(c, objects, size, false, true, true, t.unique);
  if(lock.acquire)
    add_target_accesses(pc, objects, size, true, true, true, t.unique);
  else
  {
    check_release(s, t);
    add_target_accesses(c, objects, size, true, true, true, t.unique);
  }
}

void static_race_analysist::record_callee(
  int tid,
  const irep_idt &function,
  const instructiont &i,
  const irep_idt &callee,
  const statet &s)
{
  auto emulated = emulated_locks.find(callee);
  if(emulated != emulated_locks.end())
  {
    record_emulated(tid, function, i, emulated->second, s);
    return;
  }
  if(is_program_function(callee))
  {
    // (recursion makes the answer unknown, see transfer_call)
    if(recursive.count(callee) != 0)
      return;
    record(tid, callee, s);
    const statet &post = analyse(tid, callee, s).exit;
    if(i.call_lhs().is_not_nil() && post.reached)
      write(contextt{tid, function, &i, &post}, i.call_lhs());
    return;
  }
  if(const auto *summary_of = summary(callee))
    record_library(tid, function, i, callee, *summary_of, s);
}

void static_race_analysist::record_call(
  int tid,
  const irep_idt &function,
  const instructiont &i,
  const statet &s)
{
  contextt c{tid, function, &i, &s};
  // (the function pointer and the arguments are read)
  if(strip_casts(i.call_function()).id() != ID_symbol)
    reads(c, i.call_function());
  for(const auto &a : i.call_arguments())
    reads(c, a);
  for(const auto &callee : callees(function, i, true).functions)
    record_callee(tid, function, i, callee, s);
}

// ------------------------------------------------------------- races

std::set<int> static_race_analysist::closure(const std::set<int> &joined) const
{
  std::set<int> r = joined;
  std::vector<int> work(joined.begin(), joined.end());
  while(!work.empty())
  {
    int t = work.back();
    work.pop_back();
    if(!threads[t].has_exit)
      continue;
    for(int u : threads[t].exit_joined)
    {
      if(r.insert(u).second)
        work.push_back(u);
    }
  }
  return r;
}

bool static_race_analysist::not_started(const accesst &a, int other) const
{
  if(!threads[a.tid].unique)
    return false;
  const historyt &ha = threads[a.tid].history;
  const historyt &hb = threads[other].history;
  if(hb.size() <= ha.size() || !std::equal(ha.begin(), ha.end(), hb.begin()))
    return false;
  return a.state.created.count(hb[ha.size()].first) == 0;
}

bool static_race_analysist::may_happen_in_parallel(
  const accesst &a,
  const accesst &b) const
{
  if(a.tid == b.tid && threads[a.tid].unique)
    return false;
  if(not_started(a, b.tid) || not_started(b, a.tid))
    return false;
  if(threads[b.tid].unique && closure(a.state.joined).count(b.tid))
    return false;
  if(threads[a.tid].unique && closure(b.state.joined).count(a.tid))
    return false;
  return true;
}

bool static_race_analysist::protected_by_lock(
  const accesst &a,
  const accesst &b) const
{
  for(const auto &l : a.state.locks)
  {
    if(!(l == atomic_lock) && unreliable.count(l) != 0)
      continue;
    if(
      b.state.locks.count(l) != 0 &&
      (a.state.exclusive.count(l) != 0 || b.state.exclusive.count(l) != 0))
    {
      return true;
    }
  }
  return false;
}

std::string static_race_analysist::thread_name(int tid) const
{
  if(tid == 0)
    return "main";
  std::ostringstream s;
  s << "thread " << threads[tid].start << "@";
  bool first = true;
  for(const auto &e : threads[tid].history)
  {
    s << (first ? "" : ".") << e.first;
    first = false;
  }
  s << (threads[tid].unique ? " (unique)" : " (not unique)");
  return s.str();
}

std::string static_race_analysist::describe(const accesst &a) const
{
  std::ostringstream s;
  s << (a.atomic ? "atomic " : "") << (a.write ? "write" : "read") << " in "
    << a.function << " line " << a.instruction->source_location().get_line()
    << " (" << thread_name(a.tid) << ", bytes ";
  if(a.lo == any_offset)
    s << "all";
  else if(a.hi == any_offset)
    s << a.lo << "-";
  else
    s << a.lo << "-" << a.hi - 1;
  s << ", locks {";
  bool first = true;
  for(const auto &l : a.state.locks)
  {
    s << (first ? "" : ", ") << to_string(l);
    first = false;
  }
  s << "})";
  return s.str();
}

/// Writes that may break a lock's mutual exclusion: a write of bytes of
/// the lock other than the lock's own operations, unless it is an
/// initialisation (static, or pthread_mutex_init and the like) that main
/// makes before it creates any thread and without holding the lock; and a
/// release through a pointer that may point to the lock while the lock is
/// not held.
void static_race_analysist::find_unreliable_locks(
  const std::map<irep_idt, std::vector<const accesst *>> &by_object)
{
  for(const auto &r : ambiguous_releases)
  {
    for(const auto &l : lock_sizes)
    {
      if(
        (r.first.count(l.first.object) != 0 ||
         r.first.count(unknown_object) != 0 || r.first.empty()) &&
        r.second.count(l.first) == 0)
      {
        unreliable.insert(l.first);
      }
    }
  }
  for(const auto &l : lock_sizes)
  {
    auto found = by_object.find(l.first.object);
    if(found == by_object.end())
      continue;
    accesst lock_bytes;
    lock_bytes.lo = l.first.offset;
    lock_bytes.hi =
      l.second == any_offset ? any_offset : l.first.offset + l.second;
    for(const accesst *w : found->second)
    {
      if(!w->write || !overlap(*w, lock_bytes))
        continue;
      // (an operation of this lock, or one that does not name a single
      // lock, whose releases check_release examines)
      if(w->lock_op && (!w->lock.has_value() || *w->lock == l.first))
        continue;
      // (an initialisation by main before any thread exists; a write that
      // destroys or overwrites the lock then makes its operations fail)
      if(
        w->initialises && w->tid == 0 && w->state.created.empty() &&
        w->state.locks.count(l.first) == 0)
      {
        continue;
      }
      unreliable.insert(l.first);
    }
  }
}

/// The constructs of the whole program that make the answer "unknown":
/// constructs the C front end dropped, functions in other languages (whose
/// front ends do not record what they drop), constructors and destructors
/// with parameters (which CBMC never calls).
void static_race_analysist::check_program()
{
  const irep_idt entry = goto_functionst::entry_point();
  const auto &first = functions.at(entry).body.instructions.front();
  for(const auto &entry_symbol : ns.get_symbol_table().symbols)
  {
    const symbolt &symbol = entry_symbol.second;
    if(starts_with(symbol.name, CPROVER_DROPPED_CONSTRUCT_PREFIX))
    {
      unresolved_at(
        entry,
        first,
        "the C front end does not translate " + id2string(symbol.pretty_name) +
          " (" + symbol.location.as_string() + ")");
      continue;
    }
    if(symbol.type.id() != ID_code)
      continue;
    auto f = functions.find(symbol.name);
    // (CBMC's hooks of memory-mapped I/O, which a later pass calls at each
    // access through a pointer, mm_io.h)
    if(
      f != functions.end() && f->second.body_available() &&
      (symbol.name == CPROVER_PREFIX "mm_io_r" || symbol.name == CPROVER_PREFIX
                                                    "mm_io_w"))
    {
      unresolved_at(
        entry,
        first,
        "the program defines " + id2string(symbol.name) +
          ", which CBMC calls at each access through a pointer");
    }
    if(
      f != functions.end() && f->second.body_available() && symbol.mode != ID_C)
    {
      unresolved_at(
        entry,
        first,
        "function " + id2string(symbol.name) + " in language " +
          id2string(symbol.mode));
    }
    const code_typet &type = to_code_type(symbol.type);
    const irep_idt &r = type.return_type().id();
    if(r != ID_constructor && r != ID_destructor)
      continue;
    if(r == ID_destructor)
      has_destructors = true;
    if(!type.parameters().empty())
    {
      unresolved_at(
        entry,
        first,
        "constructor or destructor " + id2string(symbol.name) +
          " with parameters");
    }
  }
}

/// The fixpoint over the threads: analyse each thread from its start with
/// the facts of the previous round (which threads are unique, which
/// sites create which threads, which allocation sites are unique) until
/// they do not change. \return false if there is no fixpoint
bool static_race_analysist::run_threads()
{
  threadt main_thread;
  main_thread.start = goto_functionst::entry_point();
  main_thread.registered = true;
  threads.push_back(main_thread);
  tid_of[historyt{}] = 0;
  for(std::size_t rounds = 0; rounds < 20; ++rounds)
  {
    accesses.clear();
    recorded.clear();
    site_threads.clear();
    allocators.clear();
    unreliable.clear();
    ambiguous_releases.clear();
    for(std::size_t t = 1; t < threads.size(); ++t)
    {
      threads[t].registered = false;
      threads[t].unique = true;
      threads[t].initial_joined.clear();
    }
    for(auto &t : threads)
    {
      t.has_exit = false;
      t.exit_joined.clear();
    }
    thread_work = {0};
    while(!thread_work.empty())
    {
      int tid = thread_work.front();
      thread_work.erase(thread_work.begin());
      // (re-analysis with a new entry state or uniqueness)
      accesses.erase(tid);
      for(auto it = recorded.begin(); it != recorded.end();)
      {
        if(std::get<0>(*it) == tid)
          it = recorded.erase(it);
        else
          ++it;
      }
      threads[tid].has_exit = false;
      threads[tid].exit_joined.clear();
      statet entry_state;
      entry_state.reached = true;
      entry_state.joined = threads[tid].initial_joined;
      // (a copy: recording may add threads)
      const irep_idt start = threads[tid].start;
      record(tid, start, entry_state);
      const statet &exit = analyse(tid, start, entry_state).exit;
      if(exit.reached)
        note_exit(tid, exit);
    }
    std::vector<bool> now_unique;
    for(const auto &t : threads)
      now_unique.push_back(t.registered && t.unique);
    now_unique[0] = true;
    unique_heap.clear();
    for(const auto &a : allocators)
    {
      if(
        a.second.first.size() == 1 && a.second.second &&
        now_unique[*a.second.first.begin()])
      {
        unique_heap.insert(a.first);
      }
    }
    if(
      site_threads == prev_site_threads && now_unique == prev_unique &&
      unique_heap == prev_unique_heap)
    {
      rounds_used = rounds + 1;
      return true;
    }
    prev_site_threads = site_threads;
    prev_unique = now_unique;
    prev_unique_heap = unique_heap;
    // (the memo depends on the joins that the handles resolve to)
    memo.clear();
  }
  return false;
}

static_race_resultt static_race_analysist::report(
  const std::map<irep_idt, std::vector<const accesst *>> &by_object)
{
  // the pairs
  std::map<
    std::tuple<const instructiont *, const instructiont *, irep_idt>,
    std::pair<const accesst *, const accesst *>>
    races;
  std::size_t n_accesses = 0;
  for(const auto &o : by_object)
  {
    const auto &list = o.second;
    n_accesses += list.size();
    for(std::size_t x = 0; x < list.size(); ++x)
    {
      for(std::size_t y = x; y < list.size(); ++y)
      {
        const accesst &a = *list[x];
        const accesst &b = *list[y];
        if(
          (!a.write && !b.write) || (a.atomic && b.atomic) || !overlap(a, b) ||
          !may_happen_in_parallel(a, b) || protected_by_lock(a, b))
        {
          continue;
        }
        const instructiont *ia = a.instruction, *ib = b.instruction;
        if(ib < ia)
          std::swap(ia, ib);
        races.emplace(std::make_tuple(ia, ib, o.first), std::make_pair(&a, &b));
      }
    }
  }
  std::size_t n_unique = 0;
  for(const auto &t : threads)
    n_unique += t.registered && t.unique ? 1 : 0;
  static_race_resultt result;
  for(const auto &u : unresolved)
  {
    const auto &loc = u.second.instruction->source_location();
    std::string where;
    if(!loc.get_file().empty())
      where += "file " + id2string(loc.get_file()) + " ";
    if(!loc.get_line().empty())
      where += "line " + id2string(loc.get_line()) + " ";
    result.reasons.push_back(
      where + "function " + id2string(u.second.function) + ": " +
      u.second.text);
  }
  for(const auto &r : races)
  {
    const accesst &a = *r.second.first;
    const accesst &b = *r.second.second;
    result.reasons.push_back(
      "unprotected " + describe(a) + " and " + describe(b) + " of " +
      id2string(std::get<2>(r.first)));
  }
  result.race_free = result.reasons.empty();
  log.status() << "static race analysis: " << threads.size() << " threads ("
               << n_unique << " unique), " << n_accesses
               << " accesses of shared objects (" << by_object.size()
               << " objects), " << unreliable.size() << " unreliable locks, "
               << races.size() << " unprotected pairs, " << unresolved.size()
               << " unresolved constructs, " << rounds_used << " rounds"
               << messaget::eom;
  for(std::size_t t = 0; t < threads.size(); ++t)
  {
    if(threads[t].registered)
      log.debug() << "static race analysis: "
                  << thread_name(static_cast<int>(t)) << messaget::eom;
  }
  for(const auto &l : unreliable)
  {
    log.debug() << "static race analysis: lock " << to_string(l)
                << " is unreliable" << messaget::eom;
  }
  return result;
}

static_race_resultt static_race_analysist::operator()()
{
  const irep_idt entry = goto_functionst::entry_point();
  static_race_resultt result;
  if(!is_program_function(entry))
  {
    result.reasons.push_back("no entry point");
    return result;
  }
  check_program();
  find_emulated_locks();
  points_to();
  compute_escaped();
  find_handles();
  find_detached();
  if(!run_threads())
  {
    result.reasons.push_back("no fixpoint over the threads");
    return result;
  }
  // all accesses, by object
  std::map<irep_idt, std::vector<const accesst *>> by_object;
  for(const auto &t : accesses)
  {
    for(const auto &a : t.second)
      by_object[a.object].push_back(&a);
  }
  find_unreliable_locks(by_object);
  return report(by_object);
}
} // namespace

static_race_resultt static_race_analysis(
  const goto_modelt &goto_model,
  message_handlert &message_handler)
{
  static_race_analysist analysis{goto_model, message_handler};
  static_race_resultt result = analysis();
  messaget log{message_handler};
  if(result.race_free)
  {
    log.status() << "static race analysis: race freedom proved"
                 << messaget::eom;
    return result;
  }
  log.status() << "static race analysis: race freedom not proved ("
               << result.reasons.size() << " reasons)" << messaget::eom;
  const std::size_t shown = 20;
  for(std::size_t k = 0; k < result.reasons.size(); ++k)
  {
    auto &m = k < shown ? log.status() : log.debug();
    m << "static race analysis: " << result.reasons[k] << messaget::eom;
  }
  if(result.reasons.size() > shown)
  {
    log.status() << "static race analysis: (" << result.reasons.size() - shown
                 << " more at --verbosity 10)" << messaget::eom;
  }
  return result;
}
