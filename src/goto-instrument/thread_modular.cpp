/*******************************************************************\

Module: Lock invariants and thread-modular verification of programs
        with POSIX threads

Author: Kiro

\*******************************************************************/

/// \file
/// Lock invariants and thread-modular verification of programs with POSIX
/// threads (see thread_modular.h).

#include "thread_modular.h"

#include <util/arith_tools.h>
#include <util/bitvector_types.h>
#include <util/c_types.h>
#include <util/cprover_prefix.h>
#include <util/expr_initializer.h>
#include <util/fresh_symbol.h>
#include <util/message.h>
#include <util/mp_arith.h>
#include <util/pointer_expr.h>
#include <util/pointer_offset_size.h>
#include <util/prefix.h>
#include <util/replace_expr.h>
#include <util/replace_symbol.h>
#include <util/simplify_expr.h>
#include <util/std_code.h>
#include <util/std_expr.h>
#include <util/suffix.h>

#include <goto-programs/goto_model.h>

#include <ansi-c/c_expr.h>
#include <langapi/language_util.h>
#include <linking/static_lifetime_init.h>

#include "lock_operations.h"
#include "thread_modular_heap.h"

#include <algorithm>
#include <functional>
#include <map>
#include <set>
#include <tuple>

namespace
{
/// The function a call calls directly, or empty.
irep_idt called_function(const goto_programt::instructiont &instruction)
{
  if(!instruction.is_function_call())
    return {};
  const exprt &function = instruction.call_function();
  if(function.id() != ID_symbol)
    return {};
  return to_symbol_expr(function).identifier();
}

bool is_program_function(const irep_idt &id)
{
  return !has_prefix(id2string(id), CPROVER_PREFIX);
}

/// The function that \p start (an argument of pthread_create) is, or
/// empty if it is not a constant.
irep_idt start_routine(const exprt &start)
{
  const exprt *e = &start;
  while(e->id() == ID_typecast)
    e = &to_typecast_expr(*e).op();
  if(e->id() == ID_address_of)
    e = &to_address_of_expr(*e).object();
  if(e->id() == ID_symbol && e->type().id() == ID_code)
    return to_symbol_expr(*e).identifier();
  return {};
}

/// The targets of pointers other than global variables: the heap, the
/// thread's own variables, and unknown objects.
const irep_idt heap_target = "$heap";
const irep_idt local_target = "$local";
const irep_idt unknown_target = "$unknown";

/// The key of a field of a struct variable, as a location that a lock
/// invariant protects (apart from the variable's other fields), or as a
/// mutex: "<variable>@<field>". The key of a whole variable is its
/// identifier.
irep_idt field_key(const irep_idt &variable, const irep_idt &field)
{
  return id2string(variable) + "@" + id2string(field);
}

/// The variable and the field (or empty) of \p key.
std::pair<irep_idt, irep_idt> split_key(const irep_idt &key)
{
  const std::string &k = id2string(key);
  const auto at = k.rfind('@');
  if(at == std::string::npos)
    return {key, irep_idt{}};
  return {k.substr(0, at), k.substr(at + 1)};
}

/// \p location for ghost code, which the program's checks leave alone.
static source_locationt ghost_location(source_locationt location);

/// The flag of the source locations of the pass's own instructions (ghost
/// code): instructions that it generates for its reasoning, such as
/// candidates, ghost counters and the ticket locks' ghost state. Race mode
/// checks only the program's accesses, not theirs (see
/// thread-modular-race-check.md, section 11). An unmarked one is checked
/// like the program's: at worst a false alarm.
static const irep_idt &ghost_flag()
{
  static const irep_idt flag{"#thread_modular_ghost"};
  return flag;
}

/// \p location, marked as that of ghost code (see ghost_flag).
static source_locationt ghost(source_locationt location)
{
  location.set(ghost_flag(), true);
  return location;
}

/// Marks the instructions of \p block as ghost code (see ghost_flag).
static void mark_ghost(goto_programt &block)
{
  for(auto &instruction : block.instructions)
    instruction.source_location_nonconst().set(ghost_flag(), true);
}

static bool is_ghost(const goto_programt::instructiont &instruction)
{
  return instruction.source_location().get_bool(ghost_flag());
}

/// The flag of the source locations of the instructions that an
/// initialisation phase may run (race mode, see thread_modulart::gatet):
/// the gate's flag variable.
static const irep_idt &phase_flag()
{
  static const irep_idt flag{"#thread_modular_phase"};
  return flag;
}

/// Whether \p expr mentions one of the variables \p ids.
static bool mentions(const exprt &expr, const std::set<irep_idt> &ids)
{
  bool found = false;
  expr.visit_pre(
    [&](const exprt &e)
    {
      if(e.id() == ID_symbol && ids.count(to_symbol_expr(e).identifier()))
        found = true;
    });
  return found;
}

/// Whether \p cond is flag == value (true) or flag != value (false), up to
/// typecasts and negation, else nothing.
static std::optional<bool> tests_value(
  const exprt &cond,
  const irep_idt &flag,
  const exprt &value,
  const namespacet &ns)
{
  const exprt *e = &cond;
  bool negated = false;
  while(e->id() == ID_not || e->id() == ID_typecast)
  {
    if(e->id() == ID_not)
      negated = !negated;
    e = &e->operands().front();
  }
  if(e->id() != ID_equal && e->id() != ID_notequal)
    return {};
  const exprt *lhs = &to_binary_expr(*e).lhs();
  const exprt *rhs = &to_binary_expr(*e).rhs();
  auto strip = [](const exprt *x)
  {
    while(x->id() == ID_typecast)
      x = &to_typecast_expr(*x).op();
    return x;
  };
  if(strip(rhs)->id() == ID_symbol && strip(lhs)->id() != ID_symbol)
    std::swap(lhs, rhs);
  lhs = strip(lhs);
  if(lhs->id() != ID_symbol || to_symbol_expr(*lhs).identifier() != flag)
    return {};
  const exprt constant =
    simplify_expr(typecast_exprt::conditional_cast(*rhs, value.type()), ns);
  if(!constant.is_constant() || constant != value)
    return {};
  return (e->id() == ID_equal) != negated;
}

/// The prefix of the ghost counts' variables (see thread_modulart::totalt),
/// which are no variables of the program's.
const std::string ghost_count_prefix = "thread_modular$ghost_count$";

/// An access of a global variable (or of unknown_target or heap_target:
/// through a pointer to objects that are not global variables).
struct accesst
{
  irep_idt variable;
  bool write;
  /// Whether through a pointer (or by a library function).
  bool via_pointer = false;
  /// For an access of a field of a struct variable: the field's address
  /// (a lock invariant may protect it apart from the rest).
  exprt address = nil_exprt{};
  /// Whether by a library function (through the pointers it gets).
  bool library = false;
  /// Whether through an lvalue of an atomic type (C11's _Atomic): an
  /// atomic access, which races with no other atomic one; then the
  /// lvalue, as the program writes it.
  bool atomic = false;
  exprt lvalue = nil_exprt{};
};

/// Whether every part of an object of type \p type is of an atomic type
/// (the type itself, or all members of a struct, or the elements of an
/// array, recursively).
static bool is_all_atomic(const typet &type, const namespacet &ns)
{
  if(type.get_bool(ID_C_atomic))
    return true;
  if(type.id() == ID_struct_tag || type.id() == ID_struct)
  {
    const struct_typet &struct_type =
      type.id() == ID_struct_tag ? ns.follow_tag(to_struct_tag_type(type))
                                 : to_struct_type(type);
    if(struct_type.components().empty())
      return false;
    for(const auto &component : struct_type.components())
    {
      if(!is_all_atomic(component.type(), ns))
        return false;
    }
    return true;
  }
  if(type.id() == ID_array)
    return is_all_atomic(to_array_type(type).element_type(), ns);
  return false;
}

/// \p access, as one of the given kind: a read within an lvalue that the
/// caller accesses (\p write: see collect_lvalue).
static accesst as_access(accesst access, bool write)
{
  access.write = write;
  return access;
}

class thread_modulart
{
public:
  thread_modulart(
    goto_modelt &goto_model,
    message_handlert &message_handler,
    bool loop_contracts,
    bool race_mode)
    : goto_model(goto_model),
      ns(goto_model.symbol_table),
      log(message_handler),
      heap(goto_model, message_handler),
      loop_contracts(loop_contracts),
      race_mode(race_mode)
  {
  }

  void operator()(bool modular, bool infer);

private:
  goto_modelt &goto_model;
  const namespacet ns;
  messaget log;
  /// The protection of the objects that threads reach through pointers
  /// (with --thread-modular-infer).
  heap_protectiont heap;
  /// Whether the loops get contracts (see thread_modular).
  bool loop_contracts;
  /// Race mode (see thread_modular): the accesses' checks without
  /// exceptions, as data-race properties.
  bool race_mode;

  /// The functions whose address the program takes.
  std::set<irep_idt> address_taken;
  /// The functions that threads may run (from their start routines).
  std::set<irep_idt> thread_functions;
  /// The global variables that threads write, and those they read.
  std::set<irep_idt> thread_writes, thread_reads;
  /// The global variables that the other functions (main) write while
  /// threads may run (see before_threads).
  std::set<irep_idt> other_writes;
  /// The instructions (by location number) of the functions that no
  /// thread runs that run only before the program starts its first
  /// thread: main's writes there are no other thread's writes, as the
  /// threads see the values that their creator saw when it started them
  /// (find_thread_accesses), and need no atomic sections.
  std::set<unsigned> before_threads;
  void find_before_threads();
  /// The global pointers that no thread changes while threads run (see
  /// before_threads) whose objects (of a scalar or array type) the threads
  /// access, through them, only in atomic sections: those sections
  /// protect the object, from the first pthread_create on (when the
  /// pointer has its value; see declare_pointee_invariants).
  std::set<irep_idt> atomic_pointees;
  void find_atomic_pointees(const std::set<irep_idt> &shared);
  /// The declarations of the lock invariants of atomic_pointees, at the
  /// first pthread_create, and their havoc functions.
  void declare_pointee_invariants(const source_locationt &location);
  /// Whether threads write through pointers (which is not checked).
  bool writes_through_pointers = false;
  /// The start routines of the threads.
  std::set<irep_idt> starts;

  /// Inference (--thread-modular-infer): the mutex (a global variable, or
  /// atomic_mutex for atomic sections) that protects each variable that
  /// threads share, and the candidate invariants of each mutex.
  std::map<irep_idt, irep_idt> protected_by;
  /// Race mode: per key of protected_by, the other mutexes that all writes
  /// of the location hold (the writes' must-lockset without the protecting
  /// mutex): a read that holds one of them races with no write (each write
  /// asserts that it holds them all).
  std::map<irep_idt, std::set<irep_idt>> write_guards;
  /// Race mode: per emulated lock that only its acquisitions and releases
  /// write (see owned_locks), the lock itself: its holder's reads of the
  /// lock's variable race with no write (acquisitions wait until it is
  /// free, and only the holder releases it, which lock-ownership asserts).
  std::map<irep_idt, std::set<irep_idt>> holder_guards;
  /// Race mode (P1 of thread-modular-race-check.md): the gates of the
  /// initialisation phases of global variables. A gate is a flag F that a
  /// lock L protects (F's mutex, whose acquisitions give F arbitrary
  /// values), whose writes are assignments, of constants other than c0
  /// once threads may run. A thread that reads c0 while it holds L is
  /// initialising: it must write F before it releases L (asserted), so
  /// that a single critical section of L reads c0 while threads run, and
  /// F is never c0 after it. A thread has passed the gate once its view
  /// of F is not c0 (after a read or a write of F): its accesses come
  /// after that critical section. Each access of a variable of the gate
  /// is allowed while no other thread runs, or if the thread is
  /// initialising (and holds L), or if it has passed the gate and its
  /// own check allows it. This ghost state alone makes the accesses safe;
  /// the static analysis only finds the gates' variables and the phase's
  /// instructions (see phase_flag), whose accesses of them count for
  /// their locksets no more (a wrong mark: at worst a false alarm).
  struct gatet
  {
    irep_idt flag;
    irep_idt lock;
    exprt initial;
    symbol_exprt initialising;
    symbol_exprt passed;
    std::set<irep_idt> variables;
    /// Whether a write of the flag while threads may run is not of a
    /// constant: then it asserts that the flag does not get c0 again.
    bool runtime_value = false;
    /// P5: whether the flag itself is written only while initialising
    /// (each write asserts it), so that a thread that passed the gate may
    /// read it without the lock (see find_write_once).
    bool write_once = false;
  };
  /// Whether the gate \p gate's flag is written only right after a read
  /// of it under the gate's lock, in the same critical section, and read
  /// without the locks of its writes too (P5, see gatet::write_once).
  bool find_write_once(
    const gatet &gate,
    const std::map<irep_idt, std::set<irep_idt>> &locksets);
  std::map<irep_idt, gatet> gates;
  /// The gate of each variable of a gate (by the gate's flag).
  std::map<irep_idt, irep_idt> gate_of;
  void find_phases();
  /// Before each release of a gate's lock (see gatet): the thread is not
  /// initialising.
  void assert_gate_releases(const irep_idt &function_id, goto_programt &body);
  /// The gate whose phase's code \p instruction may be in, if any.
  const gatet *phase_of(const goto_programt::instructiont &instruction) const;
  /// The ghost code of the gates before \p instruction (an access check
  /// of the variables of gates, \p allowed, see gatet; the reads of the
  /// gates' flags) and after it (its writes of the flags).
  void gate_code(
    const irep_idt &function_id,
    const goto_programt::instructiont &instruction,
    const std::vector<accesst> &found,
    goto_programt &before,
    goto_programt &after);
  /// Asserts \p condition unless no other thread runs (property class
  /// data-race, with \p comment).
  void assert_unless_untracked(
    const irep_idt &function_id,
    const exprt &condition,
    const std::string &comment,
    const source_locationt &location,
    goto_programt &dest);
  /// The code that lets the variable \p id's access (a write if \p write)
  /// be \p allowed by its gate (see gatet), if it has one, or, for a read
  /// of a write-once flag, by the flag's own gate, and the description of
  /// that.
  std::string gate_allows(
    const irep_idt &function_id,
    const irep_idt &id,
    bool write,
    const symbol_exprt &allowed,
    const source_locationt &location,
    goto_programt &dest);
  struct candidatet
  {
    std::string text;
    symbol_exprt on;
    exprt condition;
  };
  std::map<irep_idt, std::vector<candidatet>> candidates;
  /// Ghost progress state (--thread-modular-infer): for each thread that
  /// the program starts once (a pthread_create in main, outside its loops,
  /// of a known start routine), a counter of each constant increment
  /// x = x + k (of a variable or field that threads share), and of each
  /// assignment x = y + k (k > 0) of another such location y, that only
  /// this thread runs. The counter, a program variable that the
  /// increment's critical section increments too, lets lock invariants
  /// relate x to the threads' progress (x == c + k1*count1 + ..., and
  /// x <= c + k1*count1 + ... for the assignments); only its thread changes
  /// it (the other threads' havocs leave it alone, see
  /// declare_invariants), and once pthread_join gave back its thread, it
  /// keeps the values that the thread's end candidates give.
  struct countert
  {
    symbol_exprt count;
    /// The key of the location that it counts the increments of.
    irep_idt location;
    mp_integer step;
    /// The start routine of its thread.
    irep_idt owner;
    /// The values it may have at the end of its thread (the constants
    /// of the thread's conditions, 0 and 1): candidates of its bounds.
    std::set<mp_integer> values;
    /// For an assignment x = y + step of another location y (rather than
    /// an increment of x): the key of y (see growth_candidates).
    irep_idt source = irep_idt{};
  };
  std::vector<countert> counters;
  /// The locations that an assignment writes other than by the counted
  /// steps and assignments x = y + step (see add_progress_counters), and
  /// the copies x = y - d (d >= 0) of a location y, which no counter
  /// counts: they keep the bounds of growth_candidates.
  std::set<irep_idt> uncounted_writes;
  std::map<irep_idt, std::set<irep_idt>> bounded_copies;
  /// The start routines that the program starts once, and the variables
  /// (pthread_t) of the threads that pthread_join gives back.
  std::set<irep_idt> single_starts;
  std::map<irep_idt, irep_idt> thread_of_handle;
  /// The candidates of the counters' values at the end of each thread
  /// (that does not call pthread_exit), which pthread_join assumes.
  std::map<irep_idt, std::vector<candidatet>> end_candidates;
  void add_progress_counters();
  /// The ghost variable \p kind ("is": whether the thread runs \p start;
  /// "joined": whether pthread_join gave back its thread) of \p start.
  symbol_exprt progress_ghost(const std::string &kind, const irep_idt &start);
  const countert *counter_of(const irep_idt &id) const;
  /// Guarded two-state candidates, "x never decreases while y is c" (and
  /// never increases, never becomes d), for the variables y (of any
  /// mutex) that the program assigns only constants, such as flags that a
  /// thread sets before it decreases x, or a state that tells whether the
  /// object is initialised.
  void add_guarded_candidates();

  /// Ghost counts (--thread-modular-infer, see go-verification-roadmap.md,
  /// E.6 (f)): of the threads that the program starts many times (a
  /// pool's workers), which item 5's progress counters do not count. Each
  /// counted site (an increment x = x + k of a protected global location
  /// x that no progress counter counts), and each pthread_create of a
  /// known start routine, has a total, a ghost global incremented with x
  /// (where the thread starts, for pthread_create), and the thread's
  /// contribution to it, a thread-local ghost (1 in the new thread, for
  /// pthread_create): the total is the sum of all threads' contributions.
  /// A thread's view of a total is exact while it holds the mutex of x,
  /// and if only main runs the sites and the thread is main; the view
  /// changes with the mutex's objects (see havoc_totals), so that lock
  /// invariants see the objects and the totals of one moment. The facts
  /// are assumed over a snapshot (see snapshot_facts), whose values are
  /// the views where they are exact, else arbitrary. Houdini's
  /// candidates over them: thread invariants "a_i >= a_j" over the
  /// thread's contributions, asserted after each of their updates, whose
  /// sums over the other threads (A_i - A_j >= a_i - a_j) are facts;
  /// global invariants over the totals ("A_i <= A_j", "A_i <= c"),
  /// asserted (over the snapshot) after each update of their totals, and
  /// facts; and lock invariants "x == c + k*A + ..." (see add_candidates).
  struct totalt
  {
    symbol_exprt total;
    symbol_exprt own;
    /// Its value in the snapshot (a thread-local ghost).
    symbol_exprt snapshot;
    /// The key of x, or the start routine (for pthread_create), or, of a
    /// field of a pool object (see tracked), the field.
    irep_idt location;
    mp_integer step;
    /// The mutex of x (its key, see protected_by; of a field of a pool
    /// object, the mutex field), if any.
    irep_idt mutex;
    /// Whether only main runs its sites.
    bool main_only = false;
    std::string name;
    /// Of a field of a pool object: the struct tag.
    irep_idt tag = irep_idt{};
    /// The roots (main, start routines) that run its sites.
    std::set<irep_idt> runners = {};
    /// Whether its sites may run without the mutex (main's updates of a
    /// field with a phase, before the phase's flag is set): its view is
    /// not exact where the thread holds the mutex.
    bool unlocked = false;
    /// Of a field of a pool object whose sites wrap around a size (p->x =
    /// (p->x + k) % p->n, a ring buffer's index): the field n. Its total
    /// counts the sites' runs, which x is not a multiple of.
    irep_idt modulus = irep_idt{};
  };
  std::vector<totalt> totals;
  /// The counted assignments have the index of their total in their
  /// source location, under this name; the totals of the starts of
  /// threads, by start routine.
  static constexpr const char *total_site_mark = "#thread_modular_total";
  std::map<irep_idt, std::size_t> start_totals;
  struct ghost_candidatet
  {
    std::string text;
    symbol_exprt on;
    /// Of a thread invariant, over the contributions; of a global one,
    /// over the totals.
    exprt condition;
    /// Of a thread invariant: the sum of the other threads'.
    exprt sum = nil_exprt{};
    /// The totals that it mentions.
    std::set<std::size_t> mentions;
  };
  std::vector<ghost_candidatet> thread_invariants, global_invariants;
  /// The end invariants "at its end, own(i) == own(j)" of the threads,
  /// asserted where they end, and whether only main starts threads: then,
  /// once main is alone (it joined all the threads it started), all other
  /// threads have ended, and the sums of their contributions are equal
  /// (total(i) - own(i) == total(j) - own(j), the end rule).
  std::vector<ghost_candidatet> end_invariants;
  bool ghost_end_rule = false;
  /// The assertions of the end invariants (where a thread ends).
  void assert_end_invariants(
    const source_locationt &location,
    goto_programt &dest) const;
  static constexpr std::size_t max_totals = 10;
  /// The global sites' totals (before the lock invariants' candidates of
  /// the global mutexes, which relate them).
  void add_ghost_counts();
  /// The totals of the fields of pool objects (after heap.infer): of one
  /// object of each struct tag, the tracked one (the first that
  /// pthread_create publishes before threads run: their totals do not mix
  /// the objects'), with the candidates of its mutex that relate them.
  void add_heap_ghost_counts();
  /// The totals of the starts of threads, and the candidates.
  void add_ghost_count_candidates();
  /// Whether the ghost counts apply (all acquisitions of the totals'
  /// mutexes are known), which roots (main, start routines) run each
  /// function, the bounds of the totals, and the totals' width.
  bool ghost_counts_apply = false;
  /// Whether only main runs \p function.
  bool main_only(const irep_idt &function) const;
  std::map<irep_idt, std::set<irep_idt>> ghost_runners;
  std::set<mp_integer> ghost_bounds;
  std::size_t ghost_width = 66;
  std::size_t new_total(
    const std::string &name,
    const irep_idt &location,
    const mp_integer &step,
    const irep_idt &mutex,
    const irep_idt &tag);
  /// The tracked object of each struct tag with totals (a ghost global).
  std::map<irep_idt, symbol_exprt> tracked;
  /// The address of the mutex of total \p t (of the tracked object, for a
  /// field of a pool object), as void *.
  exprt total_mutex(const totalt &t, const source_locationt &location) const;
  /// Whether the thread is main (a thread-local ghost, 0 where a thread
  /// starts).
  symbol_exprt main_flag();
  /// The views of the totals of \p mutex (of all mutexes, if empty) get
  /// arbitrary values, but main's in main: with the mutex's objects, where
  /// the thread acquires it (or joins a thread).
  void havoc_totals(
    const irep_idt &mutex,
    const source_locationt &location,
    goto_programt &dest);
  /// The havoc of the view of total \p t: a value that the total had, at
  /// least the view before (as the total never decreases), with its bounds.
  void havoc_total(
    const totalt &t,
    const source_locationt &location,
    goto_programt &dest) const;
  /// The bounds "total(i) <= c" of total \p t, over its view: any value
  /// that it had keeps them (after its havoc, which gives the view a value
  /// that the total had).
  void assume_total_bounds(
    const totalt &t,
    const source_locationt &location,
    goto_programt &dest) const;
  /// The views of the totals of the pool objects' mutex at \p mutex (the
  /// argument of an acquisition, as void *) get arbitrary values, if it is
  /// the tracked object's.
  void havoc_heap_totals(
    const exprt &mutex,
    const source_locationt &location,
    goto_programt &dest);
  /// The snapshot (see totalt), and the assumptions of the facts over it:
  /// the contributions are at most the totals, and the candidates' sums
  /// and global invariants hold.
  void snapshot_facts(
    const irep_idt &function_id,
    const source_locationt &location,
    goto_programt &dest);
  /// Before (the snapshot, the facts) and after (the updates, the
  /// candidates' assertions) the counted sites of \p body.
  void
  instrument_ghost_counts(const irep_idt &function_id, goto_programt &body);
  /// The update of total \p i (and of the thread's contribution, if \p
  /// own) at \p location, with the facts before and the assertions of the
  /// candidates that mention it after.
  void update_total(
    std::size_t i,
    bool own,
    const irep_idt &function_id,
    const source_locationt &location,
    goto_programt &before,
    goto_programt &after);
  /// Whether the program assigns \p id only constants.
  bool assigns_constants_only(const irep_idt &id) const;

  /// Two-state candidates of the protected variables (by variable): an
  /// integer (or field) that never decreases, or never increases, which
  /// each write while threads may run asserts and each havoc (after Lock,
  /// a read without the mutex, a join) assumes, from the value the thread
  /// saw last (as Go's cprover.AtomicInvariant).
  struct monotonict
  {
    std::string text;
    symbol_exprt on;
    exprt leaf;
    irep_idt relation; // ID_ge: never decreases, ID_le: never increases,
                       // ID_equal: only becomes value, ID_notequal: never
                       // becomes value (unless it is value)
    exprt value = nil_exprt{};
    /// Of a guarded candidate ("x never decreases while y is c": each
    /// write of x while y is c keeps the order): the variable y, the value
    /// c, and the candidate "y never becomes c" that its havocs need (once
    /// y is not c, it stays so; so if y is c after other threads ran, it
    /// was c all the while).
    exprt guard = nil_exprt{};
    exprt guard_value = nil_exprt{};
    exprt guard_on = nil_exprt{};
    /// The relation of that candidate of y: ID_notequal, or ID_equal for
    /// "y only becomes c" ("x never decreases once y is c": once y is c,
    /// it stays so; so if y was c before other threads ran, it was c all
    /// the while).
    irep_idt guard_relation;
    /// The candidate for the new and the old value, but its guard.
    exprt unguarded(const exprt &new_value, const exprt &old_value) const
    {
      if(relation == ID_notequal)
      {
        return or_exprt{
          equal_exprt{old_value, value}, notequal_exprt{new_value, value}};
      }
      return binary_relation_exprt{new_value, relation, old_value};
    }
    /// The candidate for the new and the old value.
    exprt condition(const exprt &new_value, const exprt &old_value) const
    {
      if(guard.is_not_nil())
      {
        return or_exprt{
          notequal_exprt{guard, guard_value}, unguarded(new_value, old_value)};
      }
      if(relation == ID_equal)
      {
        return or_exprt{
          equal_exprt{new_value, old_value}, equal_exprt{new_value, value}};
      }
      if(relation == ID_notequal)
      {
        return or_exprt{
          equal_exprt{old_value, value}, notequal_exprt{new_value, value}};
      }
      return binary_relation_exprt{new_value, relation, old_value};
    }
  };
  std::map<irep_idt, std::vector<monotonict>> monotonic;
  /// The variables that the program writes through pointers (or library
  /// functions), whose writes the two-state candidates cannot see.
  std::set<irep_idt> written_through_pointers;
  symbol_exprt candidate_symbol(const irep_idt &mutex, const std::string &text);
  void assert_monotonic(const irep_idt &function_id, goto_programt &body);
  /// The variable whose address stands for the atomic sections.
  const irep_idt atomic_mutex = CPROVER_PREFIX "thread_modular_atomic_section";
  bool atomic_used = false;

  std::optional<irep_idt> mutex_of(const exprt &argument) const;
  std::optional<irep_idt> pointer_mutex(const irep_idt &pointer) const;
  /// The declarations of the lock invariants of mutexes that global
  /// pointers point to (see pointer_mutex), which the first pthread_create
  /// makes, once the pointers have their values.
  goto_programt pointer_mutex_declarations;
  /// Locks that the program implements itself (SV-COMP's
  /// __VERIFIER_atomic_acquire: atomically, assume(m == 0); m = 1; and
  /// the release: assume(m == 1); m = 0): by function, the operation and
  /// the variable, which serves as the mutex.
  std::map<irep_idt, std::pair<lock_operationt, irep_idt>> emulated_locks;
  void find_emulated_locks();
  /// What an instruction does with a lock (see lock_operations.h): a call
  /// of a POSIX threads' lock function, or of an emulated lock's function
  /// (an acquisition or a release), or an end of an atomic section (an
  /// acquisition or a release of the atomic sections, as a mutex of their
  /// own, at any nesting depth). The one classification of the pass's.
  struct lock_sitet
  {
    lock_operationt operation = lock_operationt::NONE;
    /// The lock's address (void *), if the pass has the symbol of the
    /// atomic sections' mutex for them (see atomic_used); else nil.
    exprt mutex = nil_exprt{};
    /// A POSIX call's lock argument, as the program passes it; else nil.
    exprt argument = nil_exprt{};
    /// The lock's key (see mutex_of), if the pass knows it.
    std::optional<irep_idt> key;
    bool emulated = false;
    bool atomic = false;
  };
  lock_sitet lock_site(const goto_programt::instructiont &instruction) const;
  /// Ticket locks (doc/architectural/thread-modular-ticket-locks.md): a
  /// counter t of the next ticket and a counter s of the ticket served,
  /// recognised by their accesses or declared by
  /// `__CPROVER_ticket_lock(&t, &s)`. Its takes, waits and releases get
  /// the assertions of the design's lemma, and the waits' exits and the
  /// releases acquire and release a ghost emulated lock (two generated
  /// functions that find_emulated_locks then recognises). Before
  /// find_emulated_locks.
  void find_ticket_locks();
  /// The calls of `__CPROVER_ticket_lock` (removed by find_ticket_locks,
  /// or without --thread-modular by this).
  void remove_ticket_lock_declarations();
  /// Before find_emulated_locks: the locks that the program implements
  /// through a pointer parameter (26_stack_cas's
  /// __VERIFIER_atomic_acquire(int *m): atomically, assume(*m == 0); *m =
  /// 1): an atomic function of at most two steps between the atomic
  /// section's ends, whose only pointer parameter it only dereferences,
  /// gets a copy for each global variable g whose address a call passes
  /// (with g for the dereference), which these calls call instead.
  void specialise_pointer_locks();
  /// Parts of arrays handed out by a counter (under its mutex, i = next;
  /// next = next + k, the only write of next): the thread that takes i
  /// owns the elements i to i + k - 1 of the arrays that no mutex
  /// protects (each part is handed out once, as the counter only grows
  /// under its mutex; with a single such counter, no other thread owns
  /// these elements).
  void own_counted_parts();
  /// The arrays of which own_counted_parts hands out parts.
  std::set<irep_idt> counted_arrays;
  /// pthread_create(&t, attr, f, arg) right before pthread_join(t, ret):
  /// the thread runs alone to its end while its creator waits, which is a
  /// call of f (if f calls no pthread_exit and the program has no
  /// thread-local variables of its own).
  void sequentialise_create_join();
  /// The variables of emulated locks that only their acquisitions and
  /// releases write: while a thread holds such a lock, the variable keeps
  /// the value its acquisition gave it (ghost ownership: only the thread
  /// that holds the lock releases it, which the releases assert, and an
  /// acquisition needs the lock free), so the other threads' havocs leave
  /// the thread's view of it alone.
  std::set<irep_idt> owned_locks;
  void find_owned_locks();
  /// The functions that cannot run: not the entry point, and no code
  /// that may run (nor an initial value) calls them or takes their
  /// addresses (none without an entry point; functions that the pass adds
  /// later may run). Code that cannot run writes nothing: the originals of
  /// specialise_pointer_locks' copies, say, whose parameters, which the
  /// copies share, point to all the locks that their calls pass.
  std::set<irep_idt> dead_functions;
  void find_dead_functions();
  bool is_live(const irep_idt &function) const
  {
    return dead_functions.count(function) == 0;
  }
  /// The value that each emulated lock's acquisition stores.
  std::map<irep_idt, exprt> locked_value;
  /// An instruction with a single access of a shared variable (one load
  /// or one store) is atomic: for the variables that the program accesses
  /// in atomic sections too, such instructions outside atomic sections
  /// become atomic sections of their own (so that the atomic sections
  /// protect, say, a seed that a compare-and-swap writes and a constructor
  /// stores).
  void add_implicit_atomic_sections();
  /// The lvalue of \p key (see field_key), and its name.
  exprt key_lvalue(const irep_idt &key) const;
  std::string key_name(const irep_idt &key) const;
  /// The key of the location that \p access accesses: the field's, for an
  /// access of a field of a struct variable.
  irep_idt key_of(const accesst &access) const;
  std::map<irep_idt, std::set<irep_idt>> access_locksets();
  /// The mutexes held at each instruction of the threads' functions (by
  /// location number), from access_locksets.
  std::map<unsigned, std::set<irep_idt>> held_at;
  void add_loop_lock_invariants();
  /// With loop contracts, the candidates of the loops whose iterations
  /// update the ghost counts' totals (their sites in the loop or in the
  /// functions it calls): the totals and the thread's contributions never
  /// decrease, the differences of the contributions stay as on entry
  /// (each iteration updates them alike), the contributions grow as the
  /// loop's integers, and those of main as main's totals.
  void add_loop_ghost_invariants();
  void infer_invariants();
  void
  add_candidates(const irep_idt &mutex, const std::vector<irep_idt> &variables);
  /// The bound of the conditional candidates of a mutex ("while f is v,
  /// x == c").
  static constexpr std::size_t max_conditional_candidates = 48;
  /// The candidates of \p mutex from the program's conditions over the
  /// \p variables it protects (with \p add, as add_candidates).
  void add_condition_candidates(
    const irep_idt &mutex,
    const std::vector<irep_idt> &variables,
    const std::function<void(const std::string &, exprt)> &add);
  void declare_invariants();
  /// Whether a thread was started (the inferred invariants hold from the
  /// first pthread_create on: before, the program's thread alone may
  /// break them, as while it initialises the objects).
  symbol_exprt started_flag();
  void assert_candidates(
    const irep_idt &mutex,
    const source_locationt &location,
    goto_programt &dest,
    bool once_started = false);

  /// Candidates of the elements of the integer arrays that a mutex
  /// protects (by mutex), arrays that are variables or fields of struct
  /// variables (their locations, by key, see field_key): "every element
  /// of a is <= c" (<, >=, >), for the constants of the values that the
  /// program writes into a (and its initial value), and "every element of
  /// a == b's at the same index", for two such arrays of one type. They
  /// hold at a thread-local witness index of the mutex, which the havocs
  /// of its objects choose (arbitrarily) and assume them at, and which
  /// each release of the mutex asserts them at: so they hold at every
  /// index while the mutex is free; the loops in which the thread holds
  /// the mutex keep them at the witness. pthread_create asserts them at an
  /// arbitrary index. The reads of a under the mutex, in the functions of
  /// threads that never write the arrays of a candidate, assume it at the
  /// index read.
  struct element_candidatet
  {
    std::string text;
    symbol_exprt on;
    /// Its arrays (one or two), whose elements at one index it is about.
    std::vector<irep_idt> arrays;
    /// Over the element_placeholder of each array.
    exprt condition;
    /// The key (of protected_by) whose havoc havocs the last of its arrays
    /// (where the havoc assumes it).
    irep_idt last_key;
  };
  std::map<irep_idt, std::vector<element_candidatet>> element_candidates;
  /// By mutex: the key (of protected_by) whose havoc, the first of the
  /// mutex's with arrays of candidates, chooses the witness.
  std::map<irep_idt, irep_idt> witness_key;
  symbol_exprt element_placeholder(const irep_idt &array) const;
  /// Whether the havoc is for a read without the mutex (the runtime's
  /// flag, see __CPROVER_thread_modular_check).
  symbol_exprt racy_read_flag(const source_locationt &location);
  symbol_exprt element_witness(const irep_idt &mutex);
  /// The array of the location \p array (see element_candidatet).
  exprt
  array_lvalue(const irep_idt &array, const source_locationt &location) const;
  /// The condition of \p candidate at \p index, with \p element for the
  /// element of \p read (if not empty).
  exprt element_condition(
    const element_candidatet &candidate,
    const exprt &index,
    const source_locationt &location,
    const irep_idt &read = {},
    const exprt &element = nil_exprt{}) const;
  /// Whether \p index is within the array \p array.
  exprt within_array(const irep_idt &array, const exprt &index) const;
  /// The location of the array that \p array (an lvalue) is, if it is one
  /// of the candidates' (directly, or through a pointer that may point
  /// only to its variable).
  irep_idt array_location_of(const exprt &array) const;
  /// Whether \p instruction writes the array at the location \p array
  /// (directly, through a pointer that may point to it, or by a call of a
  /// function without a body that gets such a pointer).
  bool writes_array(
    const goto_programt::instructiont &instruction,
    const irep_idt &array) const;
  void add_element_candidates(
    const irep_idt &mutex,
    const std::vector<irep_idt> &variables);
  /// Asserts the element candidates of \p mutex at \p index (at the
  /// witness if nil).
  void assert_element_candidates(
    const irep_idt &mutex,
    const exprt &index,
    bool once_started,
    const source_locationt &location,
    goto_programt &dest);
  /// The functions whose reads of each array (location) may assume the
  /// candidates over it: those of the threads that never write the array
  /// (and call no function through a pointer), which main does not call.
  std::map<irep_idt, std::set<irep_idt>> element_readers;
  void find_element_readers();
  void
  instantiate_element_reads(const irep_idt &function_id, goto_programt &body);

  bool is_global(const irep_idt &id) const;
  void collect_reads(const exprt &expr, std::vector<accesst> &dest) const;
  /// \p access, through the lvalue \p lvalue (see accesst::atomic).
  accesst through(accesst access, const exprt &lvalue) const;
  void collect_lvalue(
    const exprt &lvalue,
    bool write,
    std::vector<accesst> &dest,
    bool &through_pointer,
    bool accessed = true) const;

  /// A flow- and field-insensitive analysis of what the program's
  /// pointer variables (and functions' results) may point to: global
  /// variables, heap, the thread's own variables (local) or unknown.
  std::map<irep_idt, std::set<irep_idt>> points_to;
  std::set<irep_idt> pointer_targets(const exprt &pointer) const;
  void compute_points_to();
  std::vector<accesst> accesses(
    const goto_programt::instructiont &instruction,
    bool &through_pointer) const;
  void find_thread_functions();
  void find_thread_accesses();
  void find_private_variables();

  symbol_exprt runtime_function(
    const std::string &name,
    const typet &return_type,
    const code_typet::parameterst &parameters,
    const source_locationt &location);
  void
  hook_locks(const irep_idt &function_id, goto_programt &body, bool modular);
  goto_programt::targett after_acquisition(
    const irep_idt &function_id,
    goto_programt &body,
    goto_programt::targett it,
    const exprt &mutex,
    bool modular,
    bool read,
    bool attempt,
    const std::optional<irep_idt> &mutex_id = {},
    bool emulated = false);
  /// Whether the locks call the havocs and invariants of their mutexes
  /// directly (with inferred invariants only: see static_acquisition).
  bool static_dispatch = false;
  /// Whether the program declares lock invariants of its own.
  bool program_invariants = false;
  /// With loop contracts, the calls of the havoc functions that the runtime
  /// may call through its tables where it acquires \p mutex_id (all if
  /// none) or where a thread is joined: of the globals that the mutex
  /// protects, and of the objects whose mutex fields \p heap_mutexes are
  /// (addresses), on a path that never runs. The loop assigns inference of
  /// DFCC does not follow the tables, but counts the writes of these calls
  /// as the loops' (and DFCC checks the runtime's writes).
  /// The runtime's count of the threads that the thread started and has
  /// not joined (library/thread_modular.c).
  symbol_exprt children_count();
  /// With loop contracts, a write of children_count on a path that never
  /// runs, where pthread_create or pthread_join changes the count (in the
  /// runtime, which the loop assigns inference of DFCC does not count):
  /// the contracts of the loops that start or join threads then havoc it
  /// (see dfcc_add_loop_target_symbol and add_loop_ghost_invariants).
  void
  inference_children(const source_locationt &location, goto_programt &dest);
  void inference_havocs(
    const irep_idt &function_id,
    const std::optional<irep_idt> &mutex_id,
    const std::vector<exprt> &heap_mutexes,
    const source_locationt &location,
    goto_programt &dest);

  /// The acquisition of \p mutex (of the global mutex \p mutex_id, or a
  /// mutex field of an object, see heap_protectiont): the thread holds it,
  /// its objects get arbitrary values (if other threads may run) and its
  /// invariants hold, with calls of their functions rather than through
  /// the runtime's table of all invariants; \return false if the mutex
  /// is not known.
  bool static_acquisition(
    const irep_idt &function_id,
    const exprt &mutex,
    const std::optional<irep_idt> &mutex_id,
    bool read,
    const source_locationt &location,
    goto_programt &dest);
  /// Before the release of \p mutex (see static_acquisition): whether its
  /// invariants hold, and the release; \return the former, or nothing if
  /// the mutex is not known.
  std::optional<exprt> static_release(
    const irep_idt &function_id,
    const exprt &mutex,
    const std::optional<irep_idt> &mutex_id,
    const source_locationt &location,
    goto_programt &dest);
  void fork_threads(const irep_idt &function_id, goto_programt &body);
  void check_accesses(const irep_idt &function_id, goto_programt &body);
  /// Whether a mutex protects the location of \p access: a global
  /// variable's (or a field's of one, see protected_by), or a field of an
  /// object that threads reach through pointers (see heap_protectiont).
  bool protected_location(const accesst &access);
  /// The location of the property of an access's check at \p location,
  /// with \p text: of class thread-modular, or, in race mode, data-race
  /// (a failure means that the access is unprotected, not that a race was
  /// found).
  source_locationt
  access_property(source_locationt location, const std::string &text) const
  {
    location.set_property_class(race_mode ? "data-race" : "thread-modular");
    location.set_comment(race_mode ? "no data race at the " + text : text);
    return location;
  }
  void own_allocations(goto_programt &body);
};

bool thread_modulart::is_global(const irep_idt &id) const
{
  const symbolt *symbol = goto_model.symbol_table.lookup(id);
  return symbol != nullptr && symbol->is_static_lifetime &&
         !symbol->is_thread_local && !symbol->is_type && !symbol->is_macro &&
         symbol->type.id() != ID_code &&
         !has_prefix(id2string(id), CPROVER_PREFIX) &&
         !has_prefix(id2string(id), ghost_count_prefix);
}

/// Whether \p type is that of a stdio stream (C's FILE, as the C libraries
/// of glibc, BSD/macOS and Windows declare it).
static bool is_stdio_stream(const typet &type)
{
  if(type.get(ID_C_typedef) == "FILE")
    return true;
  if(type.id() != ID_struct_tag)
    return false;
  static const std::set<irep_idt> tags{
    "tag-_IO_FILE", "tag-__sFILE", "tag-_iobuf"};
  return tags.count(to_struct_tag_type(type).get_identifier()) != 0;
}

/// The address of the lvalue \p lvalue for the checks of its accesses
/// (of the struct that holds it, for a bit-field).
static exprt access_address(const exprt &lvalue)
{
  const exprt *e = &lvalue;
  while(e->id() == ID_member && e->type().id() == ID_c_bit_field)
    e = &to_member_expr(*e).struct_op();
  return address_of_exprt{*e};
}

/// The dereference at the root of \p lvalue (through its members, indices
/// and casts), if any.
static const dereference_exprt *dereference_root(const exprt &lvalue)
{
  const exprt *e = &lvalue;
  while(e->id() == ID_member || e->id() == ID_index || e->id() == ID_typecast)
    e = &e->operands().front();
  if(e->id() == ID_dereference)
    return &to_dereference_expr(*e);
  return nullptr;
}

accesst thread_modulart::through(accesst access, const exprt &lvalue) const
{
  if(!lvalue.type().get_bool(ID_C_atomic))
    return access;
  // An atomic lvalue accesses an object atomically only where the object's
  // part is of an atomic type too (C11 6.2.5p27 lets an atomic type differ
  // in size, representation and alignment, and C has no atomic operations
  // on objects that are not atomic), or where the object has no declared
  // type: a heap object's effective type is that of the lvalue that stores
  // into it (6.5p6). Elsewhere, such as `*(_Atomic int *)&x` of `int x`, or
  // an object that the analysis does not know, the access is plain.
  bool atomic = access.variable == heap_target;
  if(!atomic && is_global(access.variable))
  {
    const exprt *root = &lvalue;
    while(root->id() == ID_member || root->id() == ID_index)
      root = &root->operands().front();
    if(root->id() == ID_symbol)
    {
      // (by name: the lvalue's types are those that the program declares;
      // a part of an atomic struct or array is atomic too)
      for(const exprt *e = &lvalue; !atomic; e = &e->operands().front())
      {
        atomic = e->type().get_bool(ID_C_atomic);
        if(e == root)
          break;
      }
    }
    else
    {
      // (through a pointer or a cast, to a part of the object that the
      // analysis does not know: atomic if all its parts are)
      atomic = is_all_atomic(ns.lookup(access.variable).type, ns);
    }
  }
  if(atomic)
  {
    access.atomic = true;
    access.lvalue = lvalue;
  }
  return access;
}

/// The global variables that \p expr reads (not those whose address it
/// takes).
void thread_modulart::collect_reads(
  const exprt &expr,
  std::vector<accesst> &dest) const
{
  if(expr.id() == ID_symbol)
  {
    const irep_idt &id = to_symbol_expr(expr).identifier();
    if(is_global(id))
      dest.push_back(through({id, false}, expr));
    return;
  }
  if(
    expr.id() == ID_member &&
    to_member_expr(expr).struct_op().id() == ID_symbol &&
    is_global(to_symbol_expr(to_member_expr(expr).struct_op()).identifier()))
  {
    dest.push_back(through(
      {to_symbol_expr(to_member_expr(expr).struct_op()).identifier(),
       false,
       false,
       address_of_exprt{expr}},
      expr));
    return;
  }
  if(
    expr.id() == ID_index && to_index_expr(expr).array().id() == ID_symbol &&
    is_global(to_symbol_expr(to_index_expr(expr).array()).identifier()))
  {
    dest.push_back(through(
      {to_symbol_expr(to_index_expr(expr).array()).identifier(),
       false,
       false,
       address_of_exprt{expr}},
      expr));
    collect_reads(to_index_expr(expr).index(), dest);
    return;
  }
  // (a field or an element of an object that a pointer points to: at its
  // own address, as its owner may be that of the field, see
  // heap_protectiont)
  if(expr.id() == ID_member || expr.id() == ID_index)
  {
    if(const dereference_exprt *root = dereference_root(expr))
    {
      const exprt address = access_address(expr);
      for(const auto &target : pointer_targets(root->pointer()))
      {
        if(target == heap_target || target == unknown_target)
          dest.push_back(through({target, false, true, address}, expr));
        else if(target != local_target)
          dest.push_back(through({target, false, true}, expr));
      }
      collect_reads(root->pointer(), dest);
      for(const exprt *e = &expr; e != root; e = &e->operands().front())
      {
        if(e->id() == ID_index)
          collect_reads(to_index_expr(*e).index(), dest);
      }
      return;
    }
  }
  if(expr.id() == ID_dereference)
  {
    for(const auto &target :
        pointer_targets(to_dereference_expr(expr).pointer()))
    {
      if(target == heap_target || target == unknown_target)
      {
        dest.push_back(through(
          {target, false, true, to_dereference_expr(expr).pointer()}, expr));
      }
      else if(target != local_target)
        dest.push_back(through({target, false, true}, expr));
    }
    collect_reads(to_dereference_expr(expr).pointer(), dest);
    return;
  }
  if(expr.id() == ID_address_of)
  {
    bool through_pointer = false;
    std::vector<accesst> ignored;
    collect_lvalue(
      to_address_of_expr(expr).object(),
      false,
      ignored,
      through_pointer,
      false);
    // (the reads within the lvalue, such as of indices, are reads)
    for(const auto &access : ignored)
    {
      if(access.write)
        dest.push_back(as_access(access, false));
    }
    return;
  }
  for(const auto &op : expr.operands())
    collect_reads(op, dest);
}

/// The accesses of the lvalue \p lvalue: of its root variable (a write if
/// \p write; none if it is under a dereference, which sets
/// \p through_pointer, or within an address-of, for which the reads
/// within it are reported as writes so that the caller can tell them),
/// and the reads of its indices and pointers.
void thread_modulart::collect_lvalue(
  const exprt &lvalue,
  bool write,
  std::vector<accesst> &dest,
  bool &through_pointer,
  bool accessed) const
{
  if(lvalue.id() == ID_symbol)
  {
    const irep_idt &id = to_symbol_expr(lvalue).identifier();
    if(write && is_global(id))
      dest.push_back(through({id, true}, lvalue));
    return;
  }
  if(
    lvalue.id() == ID_member &&
    to_member_expr(lvalue).struct_op().id() == ID_symbol &&
    is_global(to_symbol_expr(to_member_expr(lvalue).struct_op()).identifier()))
  {
    if(write && accessed)
    {
      dest.push_back(through(
        {to_symbol_expr(to_member_expr(lvalue).struct_op()).identifier(),
         true,
         false,
         address_of_exprt{lvalue}},
        lvalue));
    }
    return;
  }
  // (a field or an element of an object that a pointer points to: at its
  // own address, see collect_reads)
  if(lvalue.id() == ID_member || lvalue.id() == ID_index)
  {
    if(const dereference_exprt *root = dereference_root(lvalue))
    {
      through_pointer = true;
      if(accessed)
      {
        const exprt address = access_address(lvalue);
        for(const auto &target : pointer_targets(root->pointer()))
        {
          if(target == heap_target || target == unknown_target)
            dest.push_back(through({target, write, true, address}, lvalue));
          else if(target != local_target)
            dest.push_back(through({target, write, true}, lvalue));
        }
      }
      std::vector<accesst> reads;
      collect_reads(root->pointer(), reads);
      for(const exprt *e = &lvalue; e != root; e = &e->operands().front())
      {
        if(e->id() == ID_index)
          collect_reads(to_index_expr(*e).index(), reads);
      }
      for(const auto &read : reads)
        dest.push_back(as_access(read, !write));
      return;
    }
  }
  if(lvalue.id() == ID_member)
  {
    collect_lvalue(
      to_member_expr(lvalue).struct_op(),
      write,
      dest,
      through_pointer,
      accessed);
    return;
  }
  if(lvalue.id() == ID_index)
  {
    const index_exprt &index = to_index_expr(lvalue);
    std::vector<accesst> reads;
    collect_reads(index.index(), reads);
    for(const auto &read : reads)
      dest.push_back(as_access(read, !write));
    // (an element of a global array: at its address, which a thread may
    // own apart from the rest, see own_counted_parts)
    if(
      index.array().id() == ID_symbol &&
      is_global(to_symbol_expr(index.array()).identifier()))
    {
      if(write && accessed)
      {
        dest.push_back(through(
          {to_symbol_expr(index.array()).identifier(),
           true,
           false,
           address_of_exprt{lvalue}},
          lvalue));
      }
      return;
    }
    collect_lvalue(index.array(), write, dest, through_pointer, accessed);
    return;
  }
  if(lvalue.id() == ID_typecast)
  {
    collect_lvalue(
      to_typecast_expr(lvalue).op(), write, dest, through_pointer, accessed);
    return;
  }
  if(lvalue.id() == ID_dereference)
  {
    through_pointer = true;
    // the objects it may access
    if(accessed)
    {
      for(const auto &target :
          pointer_targets(to_dereference_expr(lvalue).pointer()))
      {
        if(target == heap_target || target == unknown_target)
        {
          dest.push_back(through(
            {target, write, true, to_dereference_expr(lvalue).pointer()},
            lvalue));
        }
        else if(target != local_target)
          dest.push_back(through({target, write, true}, lvalue));
      }
    }
    std::vector<accesst> reads;
    collect_reads(to_dereference_expr(lvalue).pointer(), reads);
    for(const auto &read : reads)
      dest.push_back(as_access(read, !write));
    return;
  }
  // other lvalues (such as string constants): their reads
  std::vector<accesst> reads;
  collect_reads(lvalue, reads);
  for(const auto &read : reads)
    dest.push_back(as_access(read, !write));
}

std::vector<accesst> thread_modulart::accesses(
  const goto_programt::instructiont &instruction,
  bool &through_pointer) const
{
  std::vector<accesst> result;
  auto lhs = [&](const exprt &lvalue)
  {
    std::vector<accesst> found;
    collect_lvalue(lvalue, true, found, through_pointer);
    for(auto &access : found)
      result.push_back(access);
  };
  if(instruction.is_assign())
  {
    lhs(instruction.assign_lhs());
    collect_reads(instruction.assign_rhs(), result);
  }
  else if(instruction.is_function_call())
  {
    if(instruction.call_lhs().is_not_nil())
      lhs(instruction.call_lhs());
    // (a call through a function pointer reads the pointer, not the code
    // that it points to)
    const exprt &function = instruction.call_function();
    if(function.id() == ID_dereference)
      collect_reads(to_dereference_expr(function).pointer(), result);
    else if(function.id() != ID_symbol)
      collect_reads(function, result);
    // A function without a body (of the library, such as memset) may
    // write the variables whose addresses it gets; the program's
    // functions write through pointers (see writes_through_pointers).
    const irep_idt callee = called_function(instruction);
    const auto f = goto_model.goto_functions.function_map.find(callee);
    const bool library = !callee.empty() && is_program_function(callee) &&
                         (f == goto_model.goto_functions.function_map.end() ||
                          !f->second.body_available()) &&
                         !has_prefix(id2string(callee), "pthread_");
    for(const auto &arg : instruction.call_arguments())
    {
      collect_reads(arg, result);
      if(!library)
        continue;
      const exprt *e = &arg;
      while(e->id() == ID_typecast)
        e = &to_typecast_expr(*e).op();
      if(e->id() == ID_address_of)
      {
        std::vector<accesst> found;
        bool ignored = false;
        collect_lvalue(to_address_of_expr(*e).object(), true, found, ignored);
        for(const auto &access : found)
        {
          if(access.write)
            result.push_back({access.variable, true, true, nil_exprt{}, true});
        }
      }
      else if(e->type().id() == ID_pointer)
      {
        // (the stream of a function of stdio: POSIX has them lock it, see
        // flockfile, except those whose names end in _unlocked, so that
        // their accesses of it race with no other such access)
        if(
          is_stdio_stream(to_pointer_type(e->type()).base_type()) &&
          !has_suffix(id2string(callee), "_unlocked"))
        {
          continue;
        }
        // (a pointer, which the function may write through, as memset:
        // the objects that it may point to; through it, for an object
        // that threads reach through pointers)
        for(const auto &target : pointer_targets(*e))
        {
          if(target == local_target)
            continue;
          if(is_global(target))
            result.push_back({target, true, true, nil_exprt{}, true});
          else
            result.push_back({target, true, true, *e, true});
        }
      }
    }
    // (pthread_create writes the new thread's identity where its first
    // argument points, such as into an array of an object that the threads
    // get)
    if(callee == "pthread_create" && !instruction.call_arguments().empty())
    {
      const exprt *e = &instruction.call_arguments().front();
      while(e->id() == ID_typecast)
        e = &to_typecast_expr(*e).op();
      if(e->id() == ID_address_of)
        lhs(to_address_of_expr(*e).object());
      else if(
        e->type().id() == ID_pointer &&
        to_pointer_type(e->type()).base_type().id() != ID_empty)
      {
        lhs(dereference_exprt{*e});
      }
    }
  }
  else if(instruction.is_set_return_value())
    collect_reads(instruction.return_value(), result);
  else if(
    instruction.is_goto() || instruction.is_assume() || instruction.is_assert())
  {
    collect_reads(instruction.condition(), result);
  }
  return result;
}

/// The objects that \p pointer may point to (see points_to).
std::set<irep_idt> thread_modulart::pointer_targets(const exprt &pointer) const
{
  const exprt *e = &pointer;
  while(e->id() == ID_typecast)
    e = &to_typecast_expr(*e).op();
  if(e->id() == ID_address_of)
  {
    // the root of the object
    const exprt *object = &to_address_of_expr(*e).object();
    while(object->id() == ID_member || object->id() == ID_index ||
          object->id() == ID_typecast)
    {
      object = &object->operands().front();
    }
    if(object->id() == ID_dereference)
      return pointer_targets(to_dereference_expr(*object).pointer());
    if(object->id() == ID_symbol)
    {
      const irep_idt &id = to_symbol_expr(*object).identifier();
      if(is_global(id))
        return {id};
      const symbolt *symbol = goto_model.symbol_table.lookup(id);
      if(symbol != nullptr && symbol->type.id() == ID_code)
        return {};
      if(has_prefix(id2string(id), CPROVER_PREFIX))
        return {};
      return {local_target};
    }
    if(object->id() == ID_string_constant || object->id() == ID_array)
      return {};
    return {unknown_target};
  }
  if(e->id() == ID_symbol)
  {
    const irep_idt &id = to_symbol_expr(*e).identifier();
    const auto found = points_to.find(id);
    if(found != points_to.end())
      return found->second;
    // Nothing assigns the symbol a pointer: a global variable keeps its
    // initial value (compute_points_to follows the initialisers), which is
    // null. A pointer from an integer (whose assignments the analysis does
    // not follow) or an uninitialised local variable may point anywhere.
    const symbolt *symbol = goto_model.symbol_table.lookup(id);
    if(
      symbol != nullptr && symbol->is_static_lifetime &&
      e->type().id() == ID_pointer)
    {
      return {};
    }
    return {unknown_target};
  }
  if(e->id() == ID_member || e->id() == ID_index)
  {
    // a pointer in a variable of a struct or array type
    const exprt *root = e;
    while(root->id() == ID_member || root->id() == ID_index ||
          root->id() == ID_typecast)
    {
      root = &root->operands().front();
    }
    if(root->id() == ID_symbol)
    {
      const irep_idt &id = to_symbol_expr(*root).identifier();
      const auto found = points_to.find(id);
      if(found != points_to.end())
        return found->second;
      // (as for a symbol, see above: the global variable's initial value,
      // which compute_points_to follows, has no pointers)
      const symbolt *symbol = goto_model.symbol_table.lookup(id);
      if(
        symbol != nullptr && symbol->is_static_lifetime &&
        e->type().id() == ID_pointer)
      {
        return {};
      }
    }
    return {unknown_target};
  }
  if(e->id() == ID_plus || e->id() == ID_minus)
  {
    for(const auto &op : e->operands())
    {
      if(op.type().id() == ID_pointer)
        return pointer_targets(op);
    }
    return {unknown_target};
  }
  if(e->id() == ID_if)
  {
    std::set<irep_idt> result = pointer_targets(to_if_expr(*e).true_case());
    const auto other = pointer_targets(to_if_expr(*e).false_case());
    result.insert(other.begin(), other.end());
    return result;
  }
  if(e->is_constant())
    return {};
  return {unknown_target};
}

void thread_modulart::compute_points_to()
{
  const auto &functions = goto_model.goto_functions.function_map;
  // the root variable of an lvalue (none under a dereference)
  auto root = [](const exprt &lvalue) -> irep_idt
  {
    const exprt *e = &lvalue;
    while(e->id() == ID_member || e->id() == ID_index || e->id() == ID_typecast)
    {
      e = &e->operands().front();
    }
    if(e->id() == ID_symbol)
      return to_symbol_expr(*e).identifier();
    return {};
  };
  auto has_pointer = [](const typet &type)
  {
    return type.id() == ID_pointer || type.id() == ID_struct_tag ||
           type.id() == ID_union_tag || type.id() == ID_struct ||
           type.id() == ID_union || type.id() == ID_array;
  };
  // A variable with pointers in it whose address the program takes may get
  // any value through that address (*pp = q, or a library function such as
  // pthread_join(t, &result) or memcpy, whose writes the analysis does not
  // follow): it may point anywhere.
  for(const auto &f : functions)
  {
    for(const auto &instruction : f.second.body.instructions)
    {
      instruction.apply(
        [&](const exprt &operand)
        {
          operand.visit_pre(
            [&](const exprt &e)
            {
              if(e.id() != ID_address_of)
                return;
              const exprt *object = &to_address_of_expr(e).object();
              while(object->id() == ID_member || object->id() == ID_index ||
                    object->id() == ID_typecast)
              {
                object = &object->operands().front();
              }
              if(
                object->id() == ID_symbol && has_pointer(object->type()) &&
                !has_prefix(
                  id2string(to_symbol_expr(*object).identifier()),
                  CPROVER_PREFIX))
              {
                points_to[to_symbol_expr(*object).identifier()].insert(
                  unknown_target);
              }
            });
        });
    }
  }
  for(bool changed = true; changed;)
  {
    changed = false;
    auto add = [&](const irep_idt &id, const std::set<irep_idt> &targets)
    {
      if(id.empty())
        return;
      // (a variable of a thread that a pointer of static lifetime points
      // to may be any thread's, as other threads may read that pointer:
      // an object that the analysis does not know)
      const symbolt *symbol = goto_model.symbol_table.lookup(id);
      const bool escapes = symbol != nullptr && symbol->is_static_lifetime;
      auto &into = points_to[id];
      for(const auto &t : targets)
      {
        const irep_idt &target =
          escapes && t == local_target ? unknown_target : t;
        changed |= into.insert(target).second;
      }
    };
    auto pass_arguments =
      [&](
        const irep_idt &callee, const exprt::operandst &arguments, bool escapes)
    {
      const auto f = functions.find(callee);
      if(f == functions.end())
        return;
      const auto &parameters = f->second.parameter_identifiers;
      for(std::size_t i = 0; i < parameters.size() && i < arguments.size(); ++i)
      {
        auto targets = pointer_targets(arguments[i]);
        // (the variables of the creating thread, which the new thread
        // shares)
        if(escapes && targets.erase(local_target) != 0)
          targets.insert(unknown_target);
        add(parameters[i], targets);
      }
    };
    for(const auto &f : functions)
    {
      // (and the initial values of the global variables)
      if(!is_program_function(f.first) && f.first != INITIALIZE_FUNCTION)
        continue;
      for(const auto &instruction : f.second.body.instructions)
      {
        if(instruction.is_assign())
        {
          if(has_pointer(instruction.assign_lhs().type()))
          {
            const irep_idt lhs = root(instruction.assign_lhs());
            add(lhs, pointer_targets(instruction.assign_rhs()));
          }
          else
          {
            // (a write of a member of a union that is no pointer may make
            // up a pointer of another member: unknown)
            for(const exprt *e = &instruction.assign_lhs();
                e->id() == ID_member || e->id() == ID_index ||
                e->id() == ID_typecast;
                e = &e->operands().front())
            {
              if(
                e->id() == ID_member &&
                (to_member_expr(*e).struct_op().type().id() == ID_union ||
                 to_member_expr(*e).struct_op().type().id() ==
                   ID_union_tag))
              {
                add(root(instruction.assign_lhs()), {unknown_target});
                break;
              }
            }
          }
        }
        else if(instruction.is_set_return_value())
          add(
            "$return$" + id2string(f.first),
            pointer_targets(instruction.return_value()));
        else if(instruction.is_function_call())
        {
          const irep_idt callee = called_function(instruction);
          const auto &args = instruction.call_arguments();
          if(callee == "pthread_create" && args.size() == 4)
          {
            const irep_idt start = start_routine(args[2]);
            const exprt::operandst start_args{args[3]};
            if(!start.empty())
              pass_arguments(start, start_args, true);
            else
            {
              for(const auto &id : address_taken)
                pass_arguments(id, start_args, true);
            }
          }
          else if(!callee.empty())
            pass_arguments(callee, args, false);
          else
          {
            for(const auto &id : address_taken)
              pass_arguments(id, args, false);
          }
          const exprt &lhs = instruction.call_lhs();
          if(lhs.is_nil() || !has_pointer(lhs.type()))
            continue;
          const auto body = functions.find(callee);
          if(
            callee == "malloc" || callee == "calloc" || callee == "realloc" ||
            callee == "alloca" || callee == CPROVER_PREFIX "allocate")
          {
            add(root(lhs), {heap_target});
          }
          else if(
            !callee.empty() && body != functions.end() &&
            body->second.body_available())
          {
            const auto found = points_to.find("$return$" + id2string(callee));
            if(found != points_to.end())
              add(root(lhs), std::set<irep_idt>{found->second});
          }
          else
            add(root(lhs), {unknown_target});
        }
      }
    }
  }
}

/// Whether \p target is within a loop of \p body (between a backward
/// goto and its target).
static bool
in_loop(const goto_programt &body, goto_programt::const_targett target)
{
  for(const auto &instruction : body.instructions)
  {
    if(
      instruction.is_backwards_goto() &&
      instruction.get_target()->location_number <= target->location_number &&
      target->location_number <= instruction.location_number)
    {
      return true;
    }
  }
  return false;
}

/// The variables that only one thread accesses, which main starts once
/// (outside loops), and that no other function accesses: they are the
/// thread's own, and not checked (removed from thread_writes and
/// thread_reads).
void thread_modulart::find_private_variables()
{
  const auto &functions = goto_model.goto_functions.function_map;
  std::map<irep_idt, int> sites;
  for(const auto &f : functions)
  {
    if(!is_program_function(f.first))
      continue;
    const goto_programt &body = f.second.body;
    for(auto it = body.instructions.begin(); it != body.instructions.end();
        ++it)
    {
      if(
        called_function(*it) != "pthread_create" ||
        it->call_arguments().size() != 4)
      {
        continue;
      }
      const irep_idt start = start_routine(it->call_arguments()[2]);
      if(start.empty())
        return;
      sites[start] += f.first == "main" && !in_loop(body, it) ? 1 : 2;
    }
  }
  // the functions that each thread may run
  std::map<irep_idt, std::set<irep_idt>> runs;
  for(const auto &site : sites)
  {
    std::vector<irep_idt> work{site.first};
    auto &reached = runs[site.first];
    while(!work.empty())
    {
      const irep_idt id = work.back();
      work.pop_back();
      if(!reached.insert(id).second)
        continue;
      const auto f = functions.find(id);
      if(f == functions.end())
        continue;
      for(const auto &instruction : f->second.body.instructions)
      {
        if(!instruction.is_function_call())
          continue;
        const irep_idt callee = called_function(instruction);
        if(callee.empty())
          return; // (an indirect call: any function)
        work.push_back(callee);
      }
    }
  }
  std::map<irep_idt, std::set<irep_idt>> users;
  std::set<irep_idt> others;
  // the functions that main runs itself (by calls, not as threads): a
  // thread's function that main also calls accesses its variables in main
  // too, so that they are not the thread's own
  std::set<irep_idt> main_runs;
  {
    std::vector<irep_idt> work{"main"};
    while(!work.empty())
    {
      const irep_idt id = work.back();
      work.pop_back();
      if(!main_runs.insert(id).second)
        continue;
      const auto f = functions.find(id);
      if(f == functions.end())
        continue;
      for(const auto &instruction : f->second.body.instructions)
      {
        if(!instruction.is_function_call())
          continue;
        const irep_idt callee = called_function(instruction);
        if(callee.empty())
          return; // (an indirect call: any function)
        if(callee != "pthread_create")
          work.push_back(callee);
      }
    }
  }
  for(const auto &f : functions)
  {
    if(!is_program_function(f.first))
      continue;
    for(const auto &instruction : f.second.body.instructions)
    {
      bool through_pointer = false;
      for(const auto &access : accesses(instruction, through_pointer))
      {
        if(
          thread_functions.count(f.first) == 0 || main_runs.count(f.first) != 0)
        {
          others.insert(access.variable);
          if(thread_functions.count(f.first) == 0)
            continue;
        }
        for(const auto &run : runs)
        {
          if(run.second.count(f.first) != 0)
            users[access.variable].insert(run.first);
        }
      }
    }
  }
  for(const auto &user : users)
  {
    // (a progress counter is shared: the other threads' lock invariants
    // read it)
    if(
      !is_global(user.first) || others.count(user.first) != 0 ||
      user.second.size() != 1 || sites[*user.second.begin()] != 1 ||
      counter_of(user.first) != nullptr)
    {
      continue;
    }
    thread_writes.erase(user.first);
    thread_reads.erase(user.first);
    log.status() << "--thread-modular: only the thread of "
                 << ns.lookup(*user.second.begin()).base_name << " accesses "
                 << ns.lookup(user.first).base_name << messaget::eom;
  }
  // (the progress counters of a thread's own variables are its own too)
  for(const auto &counter : counters)
  {
    const irep_idt variable = split_key(counter.location).first;
    if(thread_writes.count(variable) == 0 && thread_reads.count(variable) == 0)
    {
      thread_writes.erase(counter.count.identifier());
      thread_reads.erase(counter.count.identifier());
    }
  }
}

void thread_modulart::find_thread_functions()
{
  std::vector<irep_idt> work;
  bool indirect = false;
  for(const auto &f : goto_model.goto_functions.function_map)
  {
    for(const auto &instruction : f.second.body.instructions)
    {
      for(const auto &op : instruction.code().operands())
      {
        op.visit_pre(
          [this](const exprt &e)
          {
            if(e.id() == ID_address_of)
            {
              const exprt &object = to_address_of_expr(e).object();
              if(object.id() == ID_symbol && object.type().id() == ID_code)
                address_taken.insert(to_symbol_expr(object).identifier());
            }
          });
      }
      if(called_function(instruction) != "pthread_create")
        continue;
      const auto &args = instruction.call_arguments();
      if(args.size() != 4)
        continue;
      const irep_idt start = start_routine(args[2]);
      if(start.empty())
        indirect = true;
      else
      {
        work.push_back(start);
        starts.insert(start);
      }
    }
  }
  auto add_indirect = [&]()
  {
    for(const auto &id : address_taken)
      work.push_back(id);
  };
  if(indirect)
  {
    add_indirect();
    starts.insert(address_taken.begin(), address_taken.end());
  }
  bool added_indirect = indirect;
  while(!work.empty())
  {
    const irep_idt id = work.back();
    work.pop_back();
    if(!thread_functions.insert(id).second)
      continue;
    const auto f = goto_model.goto_functions.function_map.find(id);
    if(f == goto_model.goto_functions.function_map.end())
      continue;
    for(const auto &instruction : f->second.body.instructions)
    {
      if(!instruction.is_function_call())
        continue;
      const irep_idt callee = called_function(instruction);
      if(!callee.empty())
        work.push_back(callee);
      else if(!added_indirect)
      {
        added_indirect = true;
        add_indirect();
      }
    }
  }
}

void thread_modulart::find_before_threads()
{
  const auto &functions = goto_model.goto_functions.function_map;
  if(functions.count("main") == 0 || starts.count("main") != 0)
    return;
  // the functions that may start a thread (that call pthread_create, call
  // a function through a pointer, or call such a function)
  std::set<irep_idt> may_start;
  for(bool changed = true; changed;)
  {
    changed = false;
    for(const auto &f : functions)
    {
      if(may_start.count(f.first) != 0)
        continue;
      for(const auto &instruction : f.second.body.instructions)
      {
        if(instruction.is_start_thread())
        {
          may_start.insert(f.first);
          changed = true;
          break;
        }
        if(!instruction.is_function_call())
          continue;
        const irep_idt callee = called_function(instruction);
        if(
          callee.empty() || callee == "pthread_create" ||
          may_start.count(callee) != 0)
        {
          may_start.insert(f.first);
          changed = true;
          break;
        }
      }
    }
  }
  // whether a thread may have started at the entry of each function that
  // main reaches (but those that threads run)
  std::map<irep_idt, bool> started_at_entry{{"main", false}};
  std::vector<irep_idt> work{"main"};
  std::map<unsigned, bool> started_at;
  while(!work.empty())
  {
    const irep_idt id = work.back();
    work.pop_back();
    const auto f = functions.find(id);
    if(f == functions.end() || !f->second.body_available())
      continue;
    const goto_programt &body = f->second.body;
    const bool entry = started_at_entry.at(id);
    // (forward: started once a thread may have started on some path)
    std::map<unsigned, bool> in;
    std::vector<goto_programt::const_targett> todo{body.instructions.begin()};
    in[body.instructions.begin()->location_number] = entry;
    while(!todo.empty())
    {
      const auto it = todo.back();
      todo.pop_back();
      bool started = in.at(it->location_number);
      if(it->is_function_call())
      {
        const irep_idt callee = called_function(*it);
        if(
          !callee.empty() && is_program_function(callee) &&
          thread_functions.count(callee) == 0)
        {
          auto e = started_at_entry.emplace(callee, started);
          if(e.second || (started && !e.first->second))
          {
            e.first->second = e.first->second || started;
            work.push_back(callee);
          }
        }
        if(
          callee.empty() || callee == "pthread_create" ||
          may_start.count(callee) != 0)
        {
          started = true;
        }
      }
      else if(it->is_start_thread())
        started = true;
      for(const auto &next : body.get_successors(it))
      {
        auto n = in.emplace(next->location_number, started);
        if(n.second)
          todo.push_back(next);
        else if(started && !n.first->second)
        {
          n.first->second = true;
          todo.push_back(next);
        }
      }
    }
    for(const auto &entry_in : in)
      started_at[entry_in.first] = entry_in.second;
  }
  // (a function whose entry state changed since its instructions were
  // recorded was analysed again, last with its final entry state)
  for(const auto &entry_of : started_at_entry)
  {
    if(thread_functions.count(entry_of.first) != 0)
      continue;
    const auto f = functions.find(entry_of.first);
    if(f == functions.end())
      continue;
    for(const auto &instruction : f->second.body.instructions)
    {
      const auto at = started_at.find(instruction.location_number);
      if(at != started_at.end() && !at->second)
        before_threads.insert(instruction.location_number);
    }
  }
}

void thread_modulart::find_thread_accesses()
{
  for(const auto &f : goto_model.goto_functions.function_map)
  {
    if(!is_program_function(f.first))
      continue;
    const bool in_thread = thread_functions.count(f.first) != 0;
    for(const auto &instruction : f.second.body.instructions)
    {
      bool through_pointer = false;
      for(const auto &access : accesses(instruction, through_pointer))
      {
        // (a write *p = e of the whole variable: the two-state candidates
        // are checked there too, see assert_monotonic)
        const bool whole_through_pointer =
          !access.library && instruction.is_assign() &&
          instruction.assign_lhs().id() == ID_dereference &&
          is_global(access.variable) &&
          instruction.assign_lhs().type() == ns.lookup(access.variable).type;
        if(access.write && access.via_pointer && !whole_through_pointer)
          written_through_pointers.insert(access.variable);
        if(
          access.write && !in_thread &&
          before_threads.count(instruction.location_number) == 0)
        {
          other_writes.insert(access.variable);
        }
      }
    }
  }
  for(const auto &id : thread_functions)
  {
    const auto f = goto_model.goto_functions.function_map.find(id);
    if(f == goto_model.goto_functions.function_map.end())
      continue;
    for(const auto &instruction : f->second.body.instructions)
    {
      bool through_pointer = false;
      for(const auto &access : accesses(instruction, through_pointer))
      {
        if(access.write)
          thread_writes.insert(access.variable);
        else
          thread_reads.insert(access.variable);
      }
      writes_through_pointers |= through_pointer;
    }
  }
}

/// The symbol of the library function \p name (of
/// library/thread_modular.c), declared if need be (link_to_library adds
/// its body).
symbol_exprt thread_modulart::runtime_function(
  const std::string &name,
  const typet &return_type,
  const code_typet::parameterst &parameters,
  const source_locationt &location)
{
  const irep_idt id = CPROVER_PREFIX + name;
  const code_typet type{parameters, return_type};
  if(!goto_model.symbol_table.has_symbol(id))
  {
    symbolt symbol{id, type, ID_C};
    symbol.base_name = id;
    symbol.pretty_name = id;
    goto_model.symbol_table.add(symbol);
  }
  symbol_exprt result{id, type};
  result.add_source_location() = location;
  return result;
}

void thread_modulart::hook_locks(
  const irep_idt &function_id,
  goto_programt &body,
  bool modular)
{
  const typet void_pointer = pointer_type(empty_typet{});
  int atomic = 0;
  for(auto it = body.instructions.begin(); it != body.instructions.end(); ++it)
  {
    const source_locationt location = it->source_location();
    const lock_sitet site = lock_site(*it);
    const exprt &mutex = site.mutex;
    const std::optional<irep_idt> &mutex_id = site.key;
    bool lock = false, unlock = false;
    if(site.atomic)
    {
      // (the atomic sections, as a mutex of their own: at their outermost
      // ends)
      if(atomic_used && site.operation == lock_operationt::ACQUIRE)
        lock = atomic++ == 0;
      else if(atomic_used)
        unlock = --atomic == 0;
    }
    else
    {
      lock = is_acquisition(site.operation);
      unlock = is_release(site.operation);
    }
    const bool read = is_read_acquisition(site.operation);
    const bool attempt = is_attempt(site.operation);
    const bool wait = site.operation == lock_operationt::WAIT;
    if(lock)
    {
      // after it (if it succeeded): the invariants hold
      it = after_acquisition(
        function_id,
        body,
        it,
        mutex,
        modular,
        read,
        attempt,
        mutex_id,
        site.emulated);
      continue;
    }
    if(!unlock)
      continue;
    // before pthread_mutex_unlock: the invariants hold (asserted here, at
    // the program's call), and the candidates (Houdini)
    goto_programt before;
    // (an emulated lock that the thread owns: only it releases it)
    if(
      mutex_id.has_value() && site.emulated &&
      owned_locks.count(*mutex_id) != 0)
    {
      const symbolt &owner = get_fresh_aux_symbol(
        c_bool_type(),
        id2string(function_id),
        "lock_owner",
        location,
        ID_C,
        goto_model.symbol_table);
      before.add(goto_programt::make_decl(owner.symbol_expr(), location));
      before.add(goto_programt::make_function_call(
        code_function_callt{
          owner.symbol_expr(),
          runtime_function(
            "thread_modular_holds",
            c_bool_type(),
            {code_typet::parametert{void_pointer}},
            location),
          {mutex}},
        location));
      source_locationt property = location;
      property.set_property_class("lock-ownership");
      property.set_comment("the thread holds the lock that it releases");
      before.add(goto_programt::make_assertion(
        typecast_exprt{owner.symbol_expr(), bool_typet{}}, property));
      before.add(goto_programt::make_dead(owner.symbol_expr(), location));
    }
    if(mutex_id.has_value())
    {
      assert_candidates(*mutex_id, location, before, true);
      assert_element_candidates(*mutex_id, nil_exprt{}, true, location, before);
    }
    // (of a mutex field of an object that threads reach through pointers)
    else if(is_release(site.operation))
    {
      heap.assert_candidates(function_id, site.argument, location, before);
      heap.release_code(function_id, site.argument, location, before);
    }
    const symbol_exprt check = runtime_function(
      "lock_release_check",
      c_bool_type(),
      {code_typet::parametert{void_pointer}},
      location);
    const symbolt &holds = get_fresh_aux_symbol(
      c_bool_type(),
      id2string(function_id),
      "lock_invariant_holds",
      location,
      ID_C,
      goto_model.symbol_table);
    before.add(goto_programt::make_decl(holds.symbol_expr(), location));
    const std::optional<exprt> static_holds =
      modular && !site.emulated
        ? static_release(function_id, mutex, mutex_id, location, before)
        : std::optional<exprt>{};
    if(static_holds.has_value())
    {
      before.add(goto_programt::make_assignment(
        holds.symbol_expr(),
        typecast_exprt::conditional_cast(*static_holds, c_bool_type()),
        location));
    }
    else
    {
      before.add(goto_programt::make_function_call(
        code_function_callt{holds.symbol_expr(), check, {mutex}}, location));
    }
    source_locationt property = location;
    property.set_property_class("lock-invariant");
    property.set_comment(
      mutex_id == atomic_mutex
        ? "the lock invariant of the atomic sections holds at their end"
        : "the lock invariant holds at pthread_mutex_unlock");
    before.add(goto_programt::make_assertion(
      typecast_exprt{holds.symbol_expr(), bool_typet{}}, property));
    before.add(goto_programt::make_dead(holds.symbol_expr(), location));
    const std::size_t n = before.instructions.size();
    body.insert_before_swap(it, before);
    std::advance(it, n);
    if(wait)
    {
      it = after_acquisition(
        function_id, body, it, mutex, modular, false, false, mutex_id);
    }
  }
}

/// After the acquisition of \p mutex by the call at \p it (if \p attempt,
/// only if the call returns 0): lock_acquired; \return the last instruction
/// inserted.
goto_programt::targett thread_modulart::after_acquisition(
  const irep_idt &function_id,
  goto_programt &body,
  goto_programt::targett it,
  const exprt &mutex,
  bool modular,
  bool read,
  bool attempt,
  const std::optional<irep_idt> &mutex_id,
  bool emulated)
{
  const typet void_pointer = pointer_type(empty_typet{});
  const source_locationt location = it->source_location();
  const symbol_exprt acquired = runtime_function(
    "lock_acquired",
    empty_typet{},
    {code_typet::parametert{void_pointer},
     code_typet::parametert{c_bool_type()},
     code_typet::parametert{c_bool_type()}},
    location);
  goto_programt after;
  goto_programt::targett skip;
  if(attempt)
  {
    // (the result, in a variable of its own if the program ignores it)
    if(it->call_lhs().is_nil())
    {
      const typet &result_type =
        to_code_type(it->call_function().type()).return_type();
      const symbolt &result = get_fresh_aux_symbol(
        result_type,
        id2string(function_id),
        "lock_result",
        location,
        ID_C,
        goto_model.symbol_table);
      it->call_lhs() = result.symbol_expr();
    }
    after.add(goto_programt::make_incomplete_goto(
      notequal_exprt{it->call_lhs(), from_integer(0, it->call_lhs().type())},
      location));
  }
  if(
    !modular || emulated ||
    !static_acquisition(function_id, mutex, mutex_id, read, location, after))
  {
    after.add(goto_programt::make_function_call(
      code_function_callt{
        acquired,
        {mutex,
         from_integer(modular ? 1 : 0, c_bool_type()),
         from_integer(read ? 1 : 0, c_bool_type())}},
      location));
    if(modular)
      inference_havocs(function_id, mutex_id, {mutex}, location, after);
  }
  skip = after.add(goto_programt::make_skip(location));
  if(attempt)
    after.instructions.front().complete_goto(skip);
  const auto next = std::next(it);
  body.destructive_insert(next, after);
  return std::prev(next);
}

symbol_exprt thread_modulart::children_count()
{
  const irep_idt id = CPROVER_PREFIX "thread_modular_children";
  if(!goto_model.symbol_table.has_symbol(id))
  {
    symbolt symbol{id, unsigned_int_type(), ID_C};
    symbol.base_name = id;
    symbol.pretty_name = id;
    symbol.is_static_lifetime = true;
    symbol.is_thread_local = true;
    symbol.is_lvalue = true;
    symbol.value = from_integer(0, unsigned_int_type());
    goto_model.symbol_table.add(symbol);
  }
  return goto_model.symbol_table.lookup_ref(id).symbol_expr();
}

void thread_modulart::inference_children(
  const source_locationt &location,
  goto_programt &dest)
{
  if(!loop_contracts)
    return;
  const symbol_exprt children = children_count();
  // (never: the runtime does it)
  auto skip = dest.add(goto_programt::make_incomplete_goto(location));
  dest.add(goto_programt::make_assignment(
    children, side_effect_expr_nondett{children.type(), location}, location));
  skip->complete_goto(dest.add(goto_programt::make_skip(location)));
}

void thread_modulart::inference_havocs(
  const irep_idt &function_id,
  const std::optional<irep_idt> &mutex_id,
  const std::vector<exprt> &heap_mutexes,
  const source_locationt &location,
  goto_programt &dest)
{
  if(!loop_contracts)
    return;
  goto_programt havocs;
  const code_typet havoc_type{{}, empty_typet{}};
  for(const auto &entry : protected_by)
  {
    const irep_idt id =
      CPROVER_PREFIX "thread_modular_havoc$" + id2string(entry.first);
    if(
      (!mutex_id.has_value() || entry.second == *mutex_id) &&
      goto_model.symbol_table.has_symbol(id))
    {
      symbol_exprt havoc{id, havoc_type};
      havoc.add_source_location() = location;
      havocs.add(goto_programt::make_function_call(
        code_function_callt{havoc, {}}, location));
    }
  }
  if(!mutex_id.has_value() || *mutex_id == atomic_mutex)
  {
    for(const auto &id : atomic_pointees)
    {
      const irep_idt havoc_id =
        CPROVER_PREFIX "thread_modular_havoc$*" + id2string(id);
      if(!goto_model.symbol_table.has_symbol(havoc_id))
        continue;
      symbol_exprt havoc{havoc_id, havoc_type};
      havoc.add_source_location() = location;
      havocs.add(goto_programt::make_function_call(
        code_function_callt{havoc, {}}, location));
    }
  }
  for(const auto &mutex : heap_mutexes)
    heap.havoc_code(function_id, mutex, location, havocs);
  if(havocs.empty())
    return;
  // (never: the runtime does them)
  auto skip = dest.add(goto_programt::make_incomplete_goto(location));
  dest.destructive_append(havocs);
  skip->complete_goto(dest.add(goto_programt::make_skip(location)));
}

bool thread_modulart::static_acquisition(
  const irep_idt &function_id,
  const exprt &mutex,
  const std::optional<irep_idt> &mutex_id,
  bool read,
  const source_locationt &location,
  goto_programt &dest)
{
  if(!static_dispatch || mutex_id == atomic_mutex)
    return false;
  // the functions of the mutex: of a global one, the havocs of the objects
  // it protects and its invariant; of a mutex field of an object, the
  // heap's
  std::vector<symbol_exprt> havocs;
  std::optional<symbol_exprt> invariant;
  const code_typet havoc_type{{}, empty_typet{}};
  const code_typet inv_type{{}, c_bool_type()};
  if(mutex_id.has_value())
  {
    for(const auto &entry : protected_by)
    {
      const irep_idt id =
        CPROVER_PREFIX "thread_modular_havoc$" + id2string(entry.first);
      if(entry.second == *mutex_id && goto_model.symbol_table.has_symbol(id))
        havocs.push_back(symbol_exprt{id, havoc_type});
    }
    const irep_idt id =
      CPROVER_PREFIX "thread_modular_invariant$" + key_name(*mutex_id);
    if(
      candidates.count(*mutex_id) != 0 &&
      goto_model.symbol_table.has_symbol(id))
      invariant = symbol_exprt{id, inv_type};
  }
  else if(!heap.lock_functions(mutex))
    return false;
  for(auto &h : havocs)
    h.add_source_location() = location;
  if(invariant.has_value())
    invariant->add_source_location() = location;
  const typet void_pointer = pointer_type(empty_typet{});
  const symbol_exprt lock_static = runtime_function(
    "lock_static",
    c_bool_type(),
    {code_typet::parametert{void_pointer},
     code_typet::parametert{signed_int_type()}},
    location);
  const symbolt &others = get_fresh_aux_symbol(
    c_bool_type(),
    id2string(function_id),
    "others",
    location,
    ID_C,
    goto_model.symbol_table);
  dest.add(goto_programt::make_decl(others.symbol_expr(), location));
  dest.add(goto_programt::make_function_call(
    code_function_callt{
      others.symbol_expr(),
      lock_static,
      {mutex, from_integer(read ? 1 : 0, signed_int_type())}},
    location));
  const exprt others_true = typecast_exprt{others.symbol_expr(), bool_typet{}};
  // (other threads may have changed its objects meanwhile: they get
  // arbitrary values, all of them before any invariant is assumed)
  {
    goto_programt havoc;
    for(const auto &h : havocs)
    {
      havoc.add(goto_programt::make_function_call(
        code_function_callt{h, {}}, location));
    }
    heap.havoc_code(function_id, mutex, location, havoc);
    // (the views of the ghost counts' totals of the mutex)
    if(mutex_id.has_value())
      havoc_totals(*mutex_id, ghost_location(location), havoc);
    else
      havoc_heap_totals(mutex, ghost_location(location), havoc);
    if(!havoc.empty())
    {
      auto skip = dest.add(
        goto_programt::make_incomplete_goto(not_exprt{others_true}, location));
      dest.destructive_append(havoc);
      skip->complete_goto(dest.add(goto_programt::make_skip(location)));
    }
  }
  dest.add(goto_programt::make_function_call(
    code_function_callt{
      lock_static, {mutex, from_integer(2, signed_int_type())}},
    location));
  // the invariants hold
  goto_programt assume;
  if(invariant.has_value())
  {
    const symbolt &holds = get_fresh_aux_symbol(
      c_bool_type(),
      id2string(function_id),
      "invariant_holds",
      location,
      ID_C,
      goto_model.symbol_table);
    assume.add(goto_programt::make_decl(holds.symbol_expr(), location));
    assume.add(goto_programt::make_function_call(
      code_function_callt{holds.symbol_expr(), *invariant, {}}, location));
    assume.add(goto_programt::make_assumption(
      typecast_exprt{holds.symbol_expr(), bool_typet{}}, location));
    assume.add(goto_programt::make_dead(holds.symbol_expr(), location));
  }
  const std::optional<exprt> heap_holds =
    heap.invariant_code(function_id, mutex, location, assume);
  if(heap_holds.has_value())
    assume.add(goto_programt::make_assumption(*heap_holds, location));
  if(!assume.empty())
  {
    auto skip = dest.add(
      goto_programt::make_incomplete_goto(not_exprt{others_true}, location));
    dest.destructive_append(assume);
    skip->complete_goto(dest.add(goto_programt::make_skip(location)));
  }
  // (and the ghost counts' facts, also where no other thread runs: then
  // those of the end rule, which the loops' contracts that join threads
  // do not keep)
  snapshot_facts(function_id, ghost_location(location), dest);
  dest.add(goto_programt::make_dead(others.symbol_expr(), location));
  return true;
}

std::optional<exprt> thread_modulart::static_release(
  const irep_idt &function_id,
  const exprt &mutex,
  const std::optional<irep_idt> &mutex_id,
  const source_locationt &location,
  goto_programt &dest)
{
  if(!static_dispatch || mutex_id == atomic_mutex)
    return {};
  exprt holds = true_exprt{};
  if(mutex_id.has_value())
  {
    const irep_idt id =
      CPROVER_PREFIX "thread_modular_invariant$" + key_name(*mutex_id);
    if(
      candidates.count(*mutex_id) != 0 &&
      goto_model.symbol_table.has_symbol(id))
    {
      symbol_exprt invariant{id, code_typet{{}, c_bool_type()}};
      invariant.add_source_location() = location;
      const symbolt &result = get_fresh_aux_symbol(
        c_bool_type(),
        id2string(function_id),
        "invariant_holds",
        location,
        ID_C,
        goto_model.symbol_table);
      dest.add(goto_programt::make_decl(result.symbol_expr(), location));
      dest.add(goto_programt::make_function_call(
        code_function_callt{result.symbol_expr(), invariant, {}}, location));
      holds = typecast_exprt{result.symbol_expr(), bool_typet{}};
    }
  }
  else if(!heap.lock_functions(mutex))
    return {};
  else
  {
    const auto heap_holds =
      heap.invariant_code(function_id, mutex, location, dest);
    if(heap_holds.has_value())
      holds = *heap_holds;
  }
  dest.add(goto_programt::make_function_call(
    code_function_callt{
      runtime_function(
        "lock_static",
        c_bool_type(),
        {code_typet::parametert{pointer_type(empty_typet{})},
         code_typet::parametert{signed_int_type()}},
        location),
      {mutex, from_integer(3, signed_int_type())}},
    location));
  return holds;
}

void thread_modulart::fork_threads(
  const irep_idt &function_id,
  goto_programt &body)
{
  const typet void_pointer = pointer_type(empty_typet{});
  for(auto it = body.instructions.begin(); it != body.instructions.end(); ++it)
  {
    const irep_idt callee = called_function(*it);
    const source_locationt location = it->source_location();
    if(callee == "pthread_join" && it->call_arguments().size() == 2)
    {
      if(!it->call_arguments()[1].is_zero())
      {
        log.warning() << location
                      << ": --thread-modular: the value that pthread_join "
                         "gives back is arbitrary"
                      << messaget::eom;
      }
      // the variables that threads write get arbitrary values (those
      // that lock invariants protect satisfy them, see
      // __CPROVER_thread_modular_join)
      goto_programt before;
      for(const auto &id : thread_writes)
      {
        if(!is_global(id))
          continue;
        const symbolt &symbol = ns.lookup(id);
        if(symbol.type.get_bool(ID_C_constant))
          continue;
        // (a progress counter of a thread that was given back keeps its
        // value)
        const countert *counter = counter_of(id);
        goto_programt::targett skip;
        if(counter != nullptr)
        {
          skip = before.add(goto_programt::make_incomplete_goto(
            typecast_exprt{
              progress_ghost("joined", counter->owner), bool_typet{}},
            location));
        }
        before.add(goto_programt::make_assignment(
          symbol.symbol_expr(),
          side_effect_expr_nondett{symbol.type, location},
          location));
        if(counter != nullptr)
          skip->complete_goto(before.add(goto_programt::make_skip(location)));
      }
      if(it->call_arguments()[1].is_not_nil())
      {
        // *value_ptr, if value_ptr is not null: arbitrary
        const exprt &value_ptr = it->call_arguments()[1];
        if(value_ptr.type().id() == ID_pointer && !value_ptr.is_zero())
        {
          const typet &target = to_pointer_type(value_ptr.type()).base_type();
          goto_programt havoc;
          auto skip = havoc.add(goto_programt::make_skip(location));
          before.add(goto_programt::make_goto(
            skip,
            equal_exprt{
              value_ptr, null_pointer_exprt{to_pointer_type(value_ptr.type())}},
            location));
          before.add(goto_programt::make_assignment(
            dereference_exprt{value_ptr},
            side_effect_expr_nondett{target, location},
            location));
          before.destructive_append(havoc);
        }
      }
      const symbol_exprt join = runtime_function(
        "thread_modular_join", signed_int_type(), {}, location);
      // the thread given back (one that the program starts once): its
      // progress counters have the values at its end
      irep_idt joined;
      {
        const exprt *handle = &it->call_arguments()[0];
        while(handle->id() == ID_typecast)
          handle = &to_typecast_expr(*handle).op();
        if(handle->id() == ID_symbol)
        {
          const auto found =
            thread_of_handle.find(to_symbol_expr(*handle).identifier());
          if(found != thread_of_handle.end())
            joined = found->second;
        }
      }
      it->call_function() = join;
      it->call_arguments().clear();
      // (the ghost counts' totals, with the objects)
      havoc_totals(irep_idt{}, ghost_location(location), before);
      // (the objects that the function's pointer parameters point to, of
      // those that the runtime's join havocs, see inference_havocs)
      {
        std::vector<exprt> heap_mutexes;
        const auto &function =
          goto_model.goto_functions.function_map.at(function_id);
        for(const auto &parameter : function.parameter_identifiers)
        {
          const symbol_exprt pointer = ns.lookup(parameter).symbol_expr();
          if(
            pointer.type().id() != ID_pointer ||
            to_pointer_type(pointer.type()).base_type().id() != ID_struct_tag)
          {
            continue;
          }
          const dereference_exprt object{pointer};
          for(const auto &component :
              ns.follow_tag(to_struct_tag_type(object.type())).components())
          {
            heap_mutexes.push_back(address_of_exprt{
              member_exprt{object, component.get_name(), component.type()}});
          }
        }
        inference_havocs(
          function_id, {}, heap_mutexes, ghost_location(location), before);
        inference_children(ghost_location(location), before);
      }
      const std::size_t n = before.instructions.size();
      body.insert_before_swap(it, before);
      std::advance(it, n);
      {
        goto_programt facts;
        snapshot_facts(function_id, ghost_location(location), facts);
        const std::size_t m = facts.instructions.size();
        body.destructive_insert(std::next(it), facts);
        std::advance(it, m);
      }
      if(!joined.empty())
      {
        goto_programt after;
        const auto ends = end_candidates.find(joined);
        if(ends != end_candidates.end())
        {
          for(const auto &candidate : ends->second)
          {
            after.add(goto_programt::make_assumption(
              or_exprt{not_exprt{candidate.on}, candidate.condition},
              location));
          }
        }
        after.add(goto_programt::make_assignment(
          progress_ghost("joined", joined),
          from_integer(1, c_bool_type()),
          location));
        const std::size_t m = after.instructions.size();
        body.destructive_insert(std::next(it), after);
        std::advance(it, m);
      }
      continue;
    }
    if(callee != "pthread_create" || it->call_arguments().size() != 4)
      continue;
    const exprt::operandst args = it->call_arguments();
    // the objects that the thread gets (through its argument): their
    // protected fields are their lock invariants', and their read-only
    // fields read-only (see heap_protectiont)
    goto_programt prologue;
    // (the lock invariants of the mutexes that global pointers point to,
    // at the first pthread_create)
    if(!pointer_mutex_declarations.instructions.empty())
    {
      goto_programt declarations;
      declarations.copy_from(pointer_mutex_declarations);
      for(auto &instruction : declarations.instructions)
      {
        source_locationt here = location;
        if(instruction.is_assert())
        {
          here.set_property_class(
            instruction.source_location().get_property_class());
          here.set_comment(instruction.source_location().get_comment());
        }
        instruction.source_location_nonconst() = here;
      }
      prologue.destructive_append(declarations);
    }
    // (the ghost counts' tracked objects: the first that pthread_create
    // publishes before threads run, before its invariants are asserted)
    {
      const exprt *argument = &args[3];
      while(argument->id() == ID_typecast)
        argument = &to_typecast_expr(*argument).op();
      for(const auto &entry : tracked)
      {
        if(argument->type() != entry.second.type())
          continue;
        const source_locationt ghost = ghost_location(location);
        auto skip = prologue.add(goto_programt::make_incomplete_goto(
          or_exprt{
            notequal_exprt{
              entry.second,
              null_pointer_exprt{to_pointer_type(entry.second.type())}},
            typecast_exprt{started_flag(), bool_typet{}}},
          ghost));
        prologue.add(
          goto_programt::make_assignment(entry.second, *argument, ghost));
        skip->complete_goto(prologue.add(goto_programt::make_skip(ghost)));
      }
    }
    {
      goto_programt publication =
        heap.publish(function_id, args[3], start_routine(args[2]), location);
      prologue.destructive_append(publication);
    }
    // the invariants hold where the thread starts (the creating thread
    // may have changed the objects without holding their mutexes before)
    for(const auto &entry : candidates)
      assert_candidates(entry.first, location, prologue);
    // (and those of the arrays' elements, at an arbitrary index)
    for(const auto &entry : element_candidates)
    {
      const symbolt &index = get_fresh_aux_symbol(
        c_index_type(),
        id2string(function_id),
        "element_index",
        location,
        ID_C,
        goto_model.symbol_table);
      prologue.add(goto_programt::make_decl(index.symbol_expr(), location));
      assert_element_candidates(
        entry.first, index.symbol_expr(), false, location, prologue);
      prologue.add(goto_programt::make_dead(index.symbol_expr(), location));
    }
    {
      const symbolt &holds = get_fresh_aux_symbol(
        c_bool_type(),
        id2string(function_id),
        "lock_invariants_hold",
        location,
        ID_C,
        goto_model.symbol_table);
      prologue.add(goto_programt::make_decl(holds.symbol_expr(), location));
      prologue.add(goto_programt::make_function_call(
        code_function_callt{
          holds.symbol_expr(),
          runtime_function("lock_invariants_hold", c_bool_type(), {}, location),
          {}},
        location));
      source_locationt property = location;
      property.set_property_class("lock-invariant");
      property.set_comment(
        "the lock invariants hold where pthread_create starts a thread");
      prologue.add(goto_programt::make_assertion(
        typecast_exprt{holds.symbol_expr(), bool_typet{}}, property));
      prologue.add(goto_programt::make_dead(holds.symbol_expr(), location));
    }
    prologue.add(goto_programt::make_assignment(
      started_flag(), from_integer(1, c_bool_type()), location));
    // (the ghost counts' total of the starts of the thread's start routine)
    const auto start_total = start_totals.find(start_routine(args[2]));
    if(start_total != start_totals.end())
    {
      goto_programt before, after;
      update_total(
        start_total->second,
        false,
        function_id,
        ghost_location(location),
        before,
        after);
      prologue.destructive_append(before);
      prologue.destructive_append(after);
    }
    // the thread, in a branch of its own:
    //   if(nondet) { fork(); <thread-locals>; start(arg); assume(false); }
    goto_programt thread;
    thread.add(goto_programt::make_incomplete_goto(
      not_exprt{side_effect_expr_nondett{bool_typet{}, location}}, location));
    thread.add(goto_programt::make_function_call(
      code_function_callt{
        runtime_function("thread_modular_fork", empty_typet{}, {}, location),
        {}},
      location));
    for(const auto &entry : goto_model.symbol_table.symbols)
    {
      const symbolt &symbol = entry.second;
      if(
        !symbol.is_thread_local || !symbol.is_static_lifetime ||
        symbol.is_type || symbol.type.id() == ID_code ||
        has_prefix(id2string(symbol.name), CPROVER_PREFIX) ||
        symbol.type.get_bool(ID_C_constant))
      {
        continue;
      }
      exprt value = symbol.value;
      if(value.is_nil())
      {
        const auto zero = zero_initializer(symbol.type, location, ns);
        if(!zero.has_value())
          continue;
        value = *zero;
      }
      thread.add(
        goto_programt::make_assignment(symbol.symbol_expr(), value, location));
    }
    const irep_idt start = start_routine(args[2]);
    // (the ghost progress state: which thread runs; its counters start at
    // 0, as it starts once)
    for(const auto &single : single_starts)
    {
      thread.add(goto_programt::make_assignment(
        progress_ghost("is", single),
        from_integer(single == start ? 1 : 0, c_bool_type()),
        location));
    }
    for(const auto &counter : counters)
    {
      if(counter.owner == start)
      {
        thread.add(goto_programt::make_assignment(
          counter.count, from_integer(0, counter.count.type()), location));
      }
    }
    // (the thread is not main, see main_flag)
    thread.add(goto_programt::make_assignment(
      main_flag(), from_integer(0, c_bool_type()), ghost_location(location)));
    // (the ghost counts: its contributions are 0, but 1 to the starts of
    // its start routine, which its thread invariants hold for)
    if(!totals.empty())
    {
      const source_locationt ghost = ghost_location(location);
      for(const auto &t : totals)
      {
        thread.add(goto_programt::make_assignment(
          t.own, from_integer(0, t.own.type()), ghost));
      }
      if(start_total != start_totals.end())
      {
        const totalt &t = totals[start_total->second];
        thread.add(goto_programt::make_assignment(
          t.own, from_integer(1, t.own.type()), ghost));
        for(const auto &c : thread_invariants)
        {
          if(c.mentions.count(start_total->second) == 0)
            continue;
          source_locationt property = location;
          property.set_property_class("candidate");
          property.set_comment("candidate invariant: " + c.text);
          thread.add(goto_programt::make_assertion(
            or_exprt{not_exprt{c.on}, c.condition}, property));
        }
      }
    }
    const code_typet start_type{
      {code_typet::parametert{void_pointer}}, void_pointer};
    exprt function;
    if(!start.empty())
    {
      function = ns.lookup(start).symbol_expr();
      function.add_source_location() = location;
    }
    else
    {
      function = dereference_exprt{
        typecast_exprt::conditional_cast(args[2], pointer_type(start_type))};
    }
    const code_typet &function_type = to_code_type(function.type());
    exprt::operandst start_args;
    if(function_type.parameters().size() == 1)
    {
      start_args.push_back(typecast_exprt::conditional_cast(
        args[3], function_type.parameters()[0].type()));
    }
    thread.add(goto_programt::make_function_call(
      code_function_callt{function, start_args}, location));
    // (the ghost counts' end invariants, where the thread ends)
    assert_end_invariants(location, thread);
    // (the candidates of the counters' values at the thread's end)
    const auto ends = end_candidates.find(start);
    if(ends != end_candidates.end())
    {
      for(const auto &candidate : ends->second)
      {
        source_locationt property = location;
        property.set_property_class("candidate");
        property.set_comment("candidate invariant: " + candidate.text);
        thread.add(goto_programt::make_assertion(
          or_exprt{not_exprt{candidate.on}, candidate.condition}, property));
      }
    }
    thread.add(goto_programt::make_assumption(false_exprt{}, location));
    // the creating thread: the new thread's identity, which pthread_create
    // writes into *args[0] (here, in the program's function, rather than
    // in the runtime's: DFCC's loop contracts infer the write sets of
    // loops from such writes), and 0
    const symbol_exprt create = runtime_function(
      "thread_modular_create", unsigned_long_int_type(), {}, location);
    const exprt result = it->call_lhs();
    const typet &handle =
      args[0].type().id() == ID_pointer &&
          to_pointer_type(args[0].type()).base_type().id() != ID_empty
        ? to_pointer_type(args[0].type()).base_type()
        : typet{unsigned_long_int_type()};
    const dereference_exprt handle_lvalue{
      typecast_exprt::conditional_cast(args[0], pointer_type(handle))};
    it->call_function() = create;
    it->call_arguments().clear();
    {
      goto_programt after;
      const source_locationt ghost = ghost_location(location);
      // (into the handle directly, if of the identity's type)
      if(handle == unsigned_long_int_type())
        it->call_lhs() = handle_lvalue;
      else
      {
        const symbolt &id = get_fresh_aux_symbol(
          unsigned_long_int_type(),
          id2string(function_id),
          "thread_id",
          location,
          ID_C,
          goto_model.symbol_table);
        it->call_lhs() = id.symbol_expr();
        after.add(goto_programt::make_assignment(
          handle_lvalue,
          typecast_exprt::conditional_cast(id.symbol_expr(), handle),
          ghost));
      }
      if(result.is_not_nil())
      {
        after.add(goto_programt::make_assignment(
          result, from_integer(0, result.type()), ghost));
      }
      inference_children(ghost, after);
      body.destructive_insert(std::next(it), after);
    }
    const std::size_t n = thread.instructions.size();
    body.insert_before_swap(it, thread);
    // (it is the branch now)
    auto parent = std::next(it, n);
    it->complete_goto(parent);
    body.insert_before_swap(it, prologue);
    it = parent;
  }
}

/// After each allocation of the program (malloc, calloc, realloc): the
/// thread owns the new object.
void thread_modulart::own_allocations(goto_programt &body)
{
  const typet void_pointer = pointer_type(empty_typet{});
  for(auto it = body.instructions.begin(); it != body.instructions.end(); ++it)
  {
    const irep_idt callee = called_function(*it);
    if(
      (callee != "malloc" && callee != "calloc" && callee != "realloc") ||
      it->call_lhs().is_nil())
    {
      continue;
    }
    it = body.insert_after(
      it,
      goto_programt::make_function_call(
        code_function_callt{
          runtime_function(
            "thread_modular_own",
            empty_typet{},
            {code_typet::parametert{void_pointer}},
            it->source_location()),
          {typecast_exprt::conditional_cast(it->call_lhs(), void_pointer)}},
        ghost(it->source_location())));
  }
}

bool thread_modulart::protected_location(const accesst &access)
{
  if(is_global(access.variable))
  {
    return protected_by.count(access.variable) != 0 ||
           protected_by.count(key_of(access)) != 0;
  }
  return access.address.is_not_nil() &&
         heap.field_check(access.address, source_locationt{}).has_value();
}

void thread_modulart::check_accesses(
  const irep_idt &function_id,
  goto_programt &body)
{
  const typet void_pointer = pointer_type(empty_typet{});
  for(auto it = body.instructions.begin(); it != body.instructions.end(); ++it)
  {
    // (race mode: the pass's own instructions are no program accesses;
    // its assertions are all marked, see ghost_flag)
    if(race_mode && is_ghost(*it))
      continue;
    INVARIANT(
      !race_mode || !it->is_assert() ||
        (it->source_location().get_property_class() != "candidate" &&
         it->source_location().get_property_class() != "ticket-lock"),
      "the pass's assertions are ghost code");
    bool through_pointer = false;
    std::vector<accesst> found = accesses(*it, through_pointer);
    // per variable: whether it is written
    // per variable (and field): whether it is written
    struct checkt
    {
      irep_idt first;
      bool second;
      exprt address;
    };
    std::vector<checkt> checked;
    // (the lvalues of atomic types of locations that nothing protects
    // which the instruction reads: see below)
    std::set<exprt> atomic_reads;
    for(const auto &access : found)
    {
      // (an object that a pointer points to: also if only main writes it,
      // as a thread that reads it without its owner's consent races with
      // main)
      const bool shared =
        thread_writes.count(access.variable) != 0 ||
        (access.write && thread_reads.count(access.variable) != 0) ||
        (!is_global(access.variable) &&
         other_writes.count(access.variable) != 0 &&
         thread_functions.count(function_id) != 0) ||
        (race_mode && other_writes.count(access.variable) != 0 &&
         thread_functions.count(function_id) != 0) ||
        // (an object that the analysis does not know may be any: a global
        // variable, a heap object, or a variable of another thread, whose
        // accesses by name the analysis does not see as accesses of
        // unknown_target)
        access.variable == unknown_target;
      if(!shared)
        continue;
      // An access through an lvalue of an atomic type is atomic, and races
      // with no other atomic access (C11 5.1.2.4): of a location that no
      // mutex protects, it is not checked, and a read sees an arbitrary
      // value, as other threads may write it at any time (a havoc of the
      // lvalue before the instruction). An access of the same object
      // through an lvalue of another type is a plain one: checked.
      if(access.atomic && !protected_location(access))
      {
        if(!access.write)
          atomic_reads.insert(access.lvalue);
        continue;
      }
      // (an element of an array: at its own address only where a thread
      // may own the element, see own_counted_parts; elsewhere, as the
      // whole array, whose checks are cheaper: a global variable's, or,
      // in an object that a pointer points to, at the array's address,
      // whose owner is the field's, see heap_protectiont)
      exprt address = access.address;
      if(
        address.id() == ID_address_of &&
        to_address_of_expr(address).object().id() == ID_index &&
        counted_arrays.count(access.variable) == 0)
      {
        if(is_global(access.variable))
          address = nil_exprt{};
        else
        {
          address = address_of_exprt{
            to_index_expr(to_address_of_expr(address).object()).array()};
        }
      }
      bool merged = false;
      for(auto &c : checked)
      {
        if(c.first == access.variable && c.address == address)
        {
          c.second |= access.write;
          merged = true;
        }
      }
      if(!merged)
        checked.push_back({access.variable, access.write, address});
    }
    if(!atomic_reads.empty())
    {
      goto_programt havocs;
      for(const auto &lvalue : atomic_reads)
      {
        havocs.add(goto_programt::make_assignment(
          lvalue,
          side_effect_expr_nondett{lvalue.type(), it->source_location()},
          it->source_location()));
      }
      mark_ghost(havocs);
      const std::size_t n = havocs.instructions.size();
      body.insert_before_swap(it, havocs);
      std::advance(it, n);
    }
    // (race mode: the ghost state of the gates' flags, see gatet)
    goto_programt gate_before, gate_after;
    if(!gates.empty())
      gate_code(function_id, *it, found, gate_before, gate_after);
    if(checked.empty() && gate_before.instructions.empty())
    {
      if(!gate_after.instructions.empty())
      {
        const std::size_t n = gate_after.instructions.size();
        body.destructive_insert(std::next(it), gate_after);
        std::advance(it, n);
      }
      continue;
    }
    const symbol_exprt check = runtime_function(
      "thread_modular_check",
      c_bool_type(),
      {code_typet::parametert{void_pointer},
       code_typet::parametert{c_bool_type()},
       code_typet::parametert{size_type()}},
      it->source_location());
    // (the size of what an address points to: the bytes that a read
    // without the mutex sees arbitrary, see __CPROVER_thread_modular_check)
    auto access_size = [this](const exprt &address) -> exprt
    {
      std::optional<exprt> size;
      if(
        address.type().id() == ID_pointer &&
        to_pointer_type(address.type()).base_type().id() != ID_empty)
      {
        size = size_of_expr(to_pointer_type(address.type()).base_type(), ns);
      }
      return typecast_exprt::conditional_cast(
        size.value_or(from_integer(1, size_type())), size_type());
    };
    goto_programt before;
    for(const auto &entry : checked)
    {
      if(!is_global(entry.first) && entry.address.is_not_nil())
      {
        // through a pointer to a heap object (or unknown): its owner (the
        // thread that allocated it) or a lock invariant's
        const symbolt &allowed = get_fresh_aux_symbol(
          c_bool_type(),
          id2string(function_id),
          "access_allowed",
          it->source_location(),
          ID_C,
          goto_model.symbol_table);
        before.add(goto_programt::make_decl(
          allowed.symbol_expr(), it->source_location()));
        exprt::operandst arguments{
          typecast_exprt::conditional_cast(entry.address, void_pointer),
          from_integer(entry.second ? 1 : 0, c_bool_type()),
          from_integer(entry.first == unknown_target ? 1 : 0, c_bool_type())};
        // (of a field that a mutex of its object protects: the pass knows
        // the lock invariant, see __CPROVER_thread_modular_check_field)
        const auto field =
          static_dispatch
            ? heap.field_check(entry.address, it->source_location())
            : std::optional<heap_protectiont::field_checkt>{};
        code_typet::parameterst parameters{
          code_typet::parametert{void_pointer},
          code_typet::parametert{c_bool_type()},
          code_typet::parametert{c_bool_type()}};
        if(field.has_value())
        {
          parameters.push_back(code_typet::parametert{void_pointer});
          parameters.push_back(code_typet::parametert{void_pointer});
          parameters.push_back(code_typet::parametert{signed_int_type()});
          arguments.push_back(typecast_exprt{field->mutex, void_pointer});
          arguments.push_back(typecast_exprt{field->anchor, void_pointer});
          arguments.push_back(field->kind);
        }
        else
        {
          parameters.push_back(code_typet::parametert{size_type()});
          arguments.push_back(access_size(entry.address));
        }
        before.add(goto_programt::make_function_call(
          code_function_callt{
            allowed.symbol_expr(),
            runtime_function(
              field.has_value() ? "thread_modular_check_field"
                                : "thread_modular_check_pointer",
              c_bool_type(),
              parameters,
              it->source_location()),
            arguments},
          it->source_location()));
        // (of the lvalue whose address it is, or of what the pointer
        // points to)
        const std::string accessed =
          entry.address.id() == ID_address_of
            ? from_expr(
                ns, function_id, to_address_of_expr(entry.address).object())
            : "*" + from_expr(ns, function_id, entry.address);
        const source_locationt property = access_property(
          it->source_location(),
          std::string{entry.second ? "write" : "read"} + " of " + accessed +
            ": the thread owns the object (it allocated it), or a lock "
            "invariant protects it, whose mutex the thread holds, while "
            "other threads may run");
        before.add(goto_programt::make_assertion(
          typecast_exprt{allowed.symbol_expr(), bool_typet{}}, property));
        before.add(goto_programt::make_dead(
          allowed.symbol_expr(), it->source_location()));
        continue;
      }
      if(!is_global(entry.first))
      {
        // through a pointer to an object that is not a global variable:
        // not tracked, so not while other threads may run
        const symbol_exprt untracked = runtime_function(
          "thread_modular_untracked", c_bool_type(), {}, it->source_location());
        const symbolt &allowed = get_fresh_aux_symbol(
          c_bool_type(),
          id2string(function_id),
          "access_allowed",
          it->source_location(),
          ID_C,
          goto_model.symbol_table);
        before.add(goto_programt::make_decl(
          allowed.symbol_expr(), it->source_location()));
        before.add(goto_programt::make_function_call(
          code_function_callt{allowed.symbol_expr(), untracked, {}},
          it->source_location()));
        const source_locationt property = access_property(
          it->source_location(),
          std::string{entry.second ? "write" : "read"} +
            " through a pointer to an object that is not a global variable "
            "(" +
            (entry.first == heap_target ? "on the heap" : "unknown") +
            "), which --thread-modular does not track, while other threads "
            "may run");
        before.add(goto_programt::make_assertion(
          typecast_exprt{allowed.symbol_expr(), bool_typet{}}, property));
        before.add(goto_programt::make_dead(
          allowed.symbol_expr(), it->source_location()));
        continue;
      }
      const symbolt &symbol = ns.lookup(entry.first);
      symbol_exprt variable = symbol.symbol_expr();
      variable.add_source_location() = it->source_location();
      const symbolt &allowed = get_fresh_aux_symbol(
        c_bool_type(),
        id2string(function_id),
        "access_allowed",
        it->source_location(),
        ID_C,
        goto_model.symbol_table);
      before.add(
        goto_programt::make_decl(allowed.symbol_expr(), it->source_location()));
      before.add(goto_programt::make_function_call(
        code_function_callt{
          allowed.symbol_expr(),
          check,
          {typecast_exprt{
             entry.address.is_nil() ? exprt{address_of_exprt{variable}}
                                    : entry.address,
             void_pointer},
           from_integer(entry.second ? 1 : 0, c_bool_type()),
           access_size(
             entry.address.is_nil() ? exprt{address_of_exprt{variable}}
                                    : entry.address)}},
        it->source_location()));
      // (race mode: a read that holds a guard of the location, see
      // write_guards and holder_guards, is allowed; a write must hold the
      // write guards)
      std::string guarded;
      if(race_mode)
      {
        const exprt address = entry.address.is_nil()
                                ? exprt{address_of_exprt{variable}}
                                : entry.address;
        const irep_idt key =
          key_of({entry.first, entry.second, false, entry.address});
        // (with whether a guarded read sees arbitrary values: not the
        // holder of an emulated lock reading the lock, which nobody else
        // writes meanwhile)
        std::map<irep_idt, bool> guards;
        const auto w = write_guards.find(key);
        if(w != write_guards.end())
        {
          for(const auto &g : w->second)
            guards[g] = true;
        }
        const auto h = holder_guards.find(key);
        if(!entry.second && h != holder_guards.end())
        {
          for(const auto &g : h->second)
            guards[g] = false;
        }
        for(const auto &[g, havoc] : guards)
        {
          exprt guard_mutex = key_lvalue(g);
          guard_mutex.add_source_location() = it->source_location();
          const exprt guard_address =
            typecast_exprt{address_of_exprt{guard_mutex}, void_pointer};
          if(entry.second)
          {
            // allowed = allowed && holds(guard)
            const symbolt &holds = get_fresh_aux_symbol(
              c_bool_type(),
              id2string(function_id),
              "guard_held",
              it->source_location(),
              ID_C,
              goto_model.symbol_table);
            before.add(goto_programt::make_decl(
              holds.symbol_expr(), it->source_location()));
            before.add(goto_programt::make_function_call(
              code_function_callt{
                holds.symbol_expr(),
                runtime_function(
                  "thread_modular_holds",
                  c_bool_type(),
                  {code_typet::parametert{void_pointer}},
                  it->source_location()),
                {guard_address}},
              it->source_location()));
            before.add(goto_programt::make_assignment(
              allowed.symbol_expr(),
              typecast_exprt{
                and_exprt{
                  typecast_exprt{allowed.symbol_expr(), bool_typet{}},
                  typecast_exprt{holds.symbol_expr(), bool_typet{}}},
                c_bool_type()},
              it->source_location()));
            before.add(goto_programt::make_dead(
              holds.symbol_expr(), it->source_location()));
          }
          else
          {
            // if(!allowed) allowed = guard(address, size, guard)
            auto skip = before.add(goto_programt::make_incomplete_goto(
              typecast_exprt{allowed.symbol_expr(), bool_typet{}},
              it->source_location()));
            before.add(goto_programt::make_function_call(
              code_function_callt{
                allowed.symbol_expr(),
                runtime_function(
                  "thread_modular_guard",
                  c_bool_type(),
                  {code_typet::parametert{void_pointer},
                   code_typet::parametert{size_type()},
                   code_typet::parametert{void_pointer},
                   code_typet::parametert{c_bool_type()}},
                  it->source_location()),
                {typecast_exprt{address, void_pointer},
                 access_size(address),
                 guard_address,
                 from_integer(havoc ? 1 : 0, c_bool_type())}},
              it->source_location()));
            skip->complete_goto(
              before.add(goto_programt::make_skip(it->source_location())));
          }
          guarded += (guarded.empty() ? "" : ", ") + key_name(g);
        }
      }
      // (race mode: the variable of a gate, see gatet)
      std::string gated;
      if(race_mode)
      {
        gated = gate_allows(
          function_id,
          entry.first,
          entry.second,
          allowed.symbol_expr(),
          it->source_location(),
          before);
      }
      const source_locationt property = access_property(
        it->source_location(),
        std::string{entry.second ? "write" : "read"} + " of " +
          (entry.address.is_nil()
             ? id2string(symbol.base_name)
             : from_expr(
                 ns, function_id, to_address_of_expr(entry.address).object())) +
          (guarded.empty()
             ? std::string{}
             : std::string{entry.second ? " (holding " : " (or holding "} +
                 guarded + ")") +
          ": " + gated +
          (race_mode ? "a lock invariant protects it, whose mutex the "
                       "thread holds, while other threads may run"
                     : "a lock invariant protects it, whose mutex the "
                       "thread holds (or whose invariant reads it), while "
                       "other threads may run"));
      before.add(goto_programt::make_assertion(
        typecast_exprt{allowed.symbol_expr(), bool_typet{}}, property));
      before.add(
        goto_programt::make_dead(allowed.symbol_expr(), it->source_location()));
    }
    // (the gates' ghost code: with the views after the checks' havocs)
    before.destructive_append(gate_before);
    const std::size_t n = before.instructions.size();
    body.insert_before_swap(it, before);
    std::advance(it, n);
    if(!gate_after.instructions.empty())
    {
      const std::size_t n_after = gate_after.instructions.size();
      body.destructive_insert(std::next(it), gate_after);
      std::advance(it, n_after);
    }
  }
}

/// The mutex that \p argument (of pthread_mutex_lock) points to, if it is
/// constant: a global variable (or a field of one), or the object that a
/// global pointer that the threads do not change points to (its key
/// "*<pointer>", see pointer_mutex).
std::optional<irep_idt> thread_modulart::mutex_of(const exprt &argument) const
{
  const exprt *e = &argument;
  while(e->id() == ID_typecast)
    e = &to_typecast_expr(*e).op();
  if(e->id() == ID_symbol)
    return pointer_mutex(to_symbol_expr(*e).identifier());
  if(e->id() != ID_address_of)
    return {};
  const exprt &object = to_address_of_expr(*e).object();
  // (a mutex that is a field of a struct variable)
  const exprt &root =
    object.id() == ID_member ? to_member_expr(object).struct_op() : object;
  if(root.id() != ID_symbol)
    return {};
  const irep_idt &id = to_symbol_expr(root).identifier();
  const symbolt *symbol = goto_model.symbol_table.lookup(id);
  if(symbol == nullptr || !symbol->is_static_lifetime)
    return {};
  if(object.id() == ID_member)
    return field_key(id, to_member_expr(object).get_component_name());
  return id;
}

/// The key of the mutex that the global pointer \p pointer points to, if
/// the threads do not change the pointer (nor does the program through
/// pointers): "*<pointer>". The creating thread's writes of the pointer
/// while threads run fail their checks (see check_accesses), so that it
/// points to the same mutex from the first pthread_create on, where the
/// mutex's lock invariants are declared (see declare_invariants).
std::optional<irep_idt>
thread_modulart::pointer_mutex(const irep_idt &pointer) const
{
  const symbolt *symbol = goto_model.symbol_table.lookup(pointer);
  if(
    symbol == nullptr || !is_global(pointer) ||
    symbol->type.id() != ID_pointer || thread_writes.count(pointer) != 0 ||
    written_through_pointers.count(pointer) != 0)
  {
    return {};
  }
  return "*" + id2string(pointer);
}

/// Whether the mutex \p key is one that a global pointer points to (see
/// pointer_mutex), and, if so, the pointer.
static std::optional<irep_idt> mutex_pointer(const irep_idt &key)
{
  const std::string &k = id2string(key);
  if(k.empty() || k.front() != '*')
    return {};
  return irep_idt{k.substr(1)};
}

exprt thread_modulart::key_lvalue(const irep_idt &key) const
{
  if(const auto pointer = mutex_pointer(key))
    return dereference_exprt{ns.lookup(*pointer).symbol_expr()};
  const auto [variable, field] = split_key(key);
  const symbol_exprt symbol = ns.lookup(variable).symbol_expr();
  if(field.empty())
    return symbol;
  const struct_typet &type = ns.follow_tag(to_struct_tag_type(symbol.type()));
  return member_exprt{symbol, field, type.get_component(field).type()};
}

std::string thread_modulart::key_name(const irep_idt &key) const
{
  if(key == atomic_mutex)
    return "the atomic sections";
  if(const auto pointer = mutex_pointer(key))
    return "*" + id2string(ns.lookup(*pointer).base_name);
  const auto [variable, field] = split_key(key);
  const std::string name = id2string(ns.lookup(variable).base_name);
  return field.empty() ? name : name + "." + id2string(field);
}

irep_idt thread_modulart::key_of(const accesst &access) const
{
  const exprt &address = access.address;
  if(address.id() != ID_address_of)
    return access.variable;
  const exprt &object = to_address_of_expr(address).object();
  if(
    object.id() != ID_member ||
    to_member_expr(object).struct_op().id() != ID_symbol ||
    to_symbol_expr(to_member_expr(object).struct_op()).identifier() !=
      access.variable ||
    to_member_expr(object).struct_op().type().id() != ID_struct_tag)
  {
    return access.variable;
  }
  return field_key(
    access.variable, to_member_expr(object).get_component_name());
}

/// For each variable that threads share, the mutexes that the threads
/// hold at all their accesses of it (a must-lockset analysis, with the
/// atomic sections as atomic_mutex; context-insensitive: a function's
/// locks on entry are those held at all its calls).
std::map<irep_idt, std::set<irep_idt>> thread_modulart::access_locksets()
{
  using lockst = std::set<irep_idt>;
  std::map<irep_idt, std::optional<lockst>> entry;
  std::set<irep_idt> roots{starts};
  roots.insert(address_taken.begin(), address_taken.end());
  for(const auto &id : roots)
    entry[id] = lockst{};
  auto meet = [](std::optional<lockst> &into, const lockst &held)
  {
    if(!into.has_value())
    {
      into = held;
      return true;
    }
    lockst result;
    for(const auto &m : *into)
    {
      if(held.count(m) != 0)
        result.insert(m);
    }
    const bool changed = result != *into;
    into = std::move(result);
    return changed;
  };
  // the locks that each function of the program acquires and holds when
  // it returns (on all its paths), and those that it may release: a call
  // of a function that acquires a mutex (a wrapper of pthread_mutex_lock,
  // or of a ticket lock's acquisition) holds it afterwards
  std::map<irep_idt, lockst> acquires, releases;
  auto transfer =
    [&](const goto_programt::instructiont &instruction, lockst &held)
  {
    const irep_idt callee = called_function(instruction);
    const lock_sitet site = lock_site(instruction);
    if(site.emulated || site.atomic)
    {
      if(site.operation == lock_operationt::ACQUIRE)
        held.insert(*site.key);
      else
        held.erase(*site.key);
    }
    else if(
      site.operation == lock_operationt::ACQUIRE ||
      site.operation == lock_operationt::ACQUIRE_READ ||
      site.operation == lock_operationt::RELEASE)
    {
      // (an attempt may fail: not held; a reader may not write, which
      // the checks report)
      if(site.key.has_value() && site.operation != lock_operationt::RELEASE)
        held.insert(*site.key);
      else if(site.key.has_value())
        held.erase(*site.key);
    }
    else if(!callee.empty() && is_program_function(callee))
    {
      for(const auto &m : releases[callee])
        held.erase(m);
      for(const auto &m : acquires[callee])
        held.insert(m);
    }
  };
  {
    const auto &functions = goto_model.goto_functions.function_map;
    // (the releases first, a may-set, then the acquisitions, a must-set
    // over the paths that the releases kill, from below)
    for(bool changed = true; changed;)
    {
      changed = false;
      for(const auto &f : functions)
      {
        if(!is_program_function(f.first) || !f.second.body_available())
          continue;
        lockst released = releases[f.first];
        for(const auto &instruction : f.second.body.instructions)
        {
          const irep_idt callee = called_function(instruction);
          const lock_sitet site = lock_site(instruction);
          // (not a wait, which returns with the mutex held, as in
          // transfer: its havoc is the waiting function's)
          if(!site.atomic && site.operation == lock_operationt::RELEASE)
          {
            if(site.key.has_value())
              released.insert(*site.key);
          }
          else if(!callee.empty() && is_program_function(callee))
          {
            for(const auto &m : releases[callee])
              released.insert(m);
          }
        }
        if(released != releases[f.first])
        {
          releases[f.first] = released;
          changed = true;
        }
      }
    }
    for(bool changed = true; changed;)
    {
      changed = false;
      for(const auto &f : functions)
      {
        if(!is_program_function(f.first) || !f.second.body_available())
          continue;
        const goto_programt &body = f.second.body;
        std::map<unsigned, lockst> in;
        std::vector<goto_programt::const_targett> work{
          body.instructions.begin()};
        in[body.instructions.begin()->location_number] = lockst{};
        std::optional<lockst> at_end;
        while(!work.empty())
        {
          const auto it = work.back();
          work.pop_back();
          lockst held = in[it->location_number];
          if(it->is_end_function())
            meet(at_end, held);
          transfer(*it, held);
          for(const auto &next : body.get_successors(it))
          {
            const auto found = in.find(next->location_number);
            if(found == in.end())
            {
              in[next->location_number] = held;
              work.push_back(next);
              continue;
            }
            std::optional<lockst> merged{found->second};
            if(meet(merged, held))
            {
              found->second = *merged;
              work.push_back(next);
            }
          }
        }
        lockst acquired = at_end.value_or(lockst{});
        // (atomic sections do not span returns)
        acquired.erase(atomic_mutex);
        if(acquired != acquires[f.first])
        {
          acquires[f.first] = acquired;
          changed = true;
        }
      }
    }
  }
  // (of all accesses, and of the writes: a read without the mutex sees an
  // arbitrary value, see __CPROVER_thread_modular_check)
  std::map<irep_idt, std::optional<lockst>> result, written;
  for(bool changed = true; changed;)
  {
    changed = false;
    result.clear();
    written.clear();
    std::map<irep_idt, std::optional<lockst>> calls;
    for(const auto &f : goto_model.goto_functions.function_map)
    {
      const auto e = entry.find(f.first);
      if(
        !is_program_function(f.first) || !f.second.body_available() ||
        e == entry.end() || !e->second.has_value())
      {
        continue;
      }
      const goto_programt &body = f.second.body;
      const bool in_thread = thread_functions.count(f.first) != 0;
      std::map<unsigned, lockst> in;
      std::vector<goto_programt::const_targett> work{body.instructions.begin()};
      in[body.instructions.begin()->location_number] = *e->second;
      while(!work.empty())
      {
        const auto it = work.back();
        work.pop_back();
        lockst held = in[it->location_number];
        if(in_thread)
          held_at[it->location_number] = held;
        if(in_thread)
        {
          bool through_pointer = false;
          // (race mode: a phase's accesses of its variables are ordered by
          // its gate, not by their locks, see gatet)
          const gatet *phase = phase_of(*it);
          for(const auto &access : accesses(*it, through_pointer))
          {
            if(phase != nullptr && phase->variables.count(access.variable))
              continue;
            const irep_idt key = key_of(access);
            meet(result[key], held);
            if(access.write)
              meet(written[key], held);
          }
        }
        const irep_idt callee = called_function(*it);
        // (the calls of the threads: other functions' run before the
        // threads or are checked as they run)
        if(in_thread && !callee.empty() && is_program_function(callee))
          meet(calls[callee], held);
        transfer(*it, held);
        for(const auto &next : body.get_successors(it))
        {
          const auto found = in.find(next->location_number);
          if(found == in.end())
          {
            in[next->location_number] = held;
            work.push_back(next);
            continue;
          }
          std::optional<lockst> merged{found->second};
          if(meet(merged, held))
          {
            found->second = *merged;
            work.push_back(next);
          }
        }
      }
    }
    for(auto &call : calls)
    {
      if(roots.count(call.first) != 0 || !call.second.has_value())
        continue;
      auto &e = entry[call.first];
      if(!e.has_value() || *e != *call.second)
      {
        e = call.second;
        changed = true;
      }
    }
  }
  // (a variable that the threads access whole is a location whole: its
  // fields' accesses count as its own)
  for(auto *map : {&written, &result})
  {
    for(auto it = map->begin(); it != map->end();)
    {
      const irep_idt variable = split_key(it->first).first;
      if(variable == it->first || result.count(variable) == 0)
      {
        ++it;
        continue;
      }
      if(it->second.has_value())
        meet((*map)[variable], *it->second);
      it = map->erase(it);
    }
  }
  std::map<irep_idt, lockst> locksets;
  for(auto &entry_of : result)
  {
    const auto w = written.find(entry_of.first);
    if(w != written.end() && w->second.has_value())
      locksets[entry_of.first] = *w->second;
    else if(entry_of.second.has_value())
      locksets[entry_of.first] = *entry_of.second;
  }
  return locksets;
}

/// The constants that the program compares the lvalues that \p matches
/// with, or assigns them.
static std::optional<mp_integer>
constant_step(const exprt &lhs, const exprt &rhs);

static std::set<mp_integer> constants_of(
  const goto_functionst &functions,
  const std::function<bool(const exprt &)> &matches,
  const namespacet &ns)
{
  std::set<mp_integer> result;
  // the locals assigned to the variable, whose constants count too
  std::set<irep_idt> sources;
  auto strip = [](const exprt &e) -> const exprt &
  {
    const exprt *p = &e;
    while(p->id() == ID_typecast)
      p = &to_typecast_expr(*p).op();
    return *p;
  };
  auto is_variable = [&](const exprt &e) { return matches(strip(e)); };
  auto add = [&](const exprt &e)
  {
    // (such as s || 1, which is 1)
    const exprt simplified = simplify_expr(e, ns);
    const exprt &c = strip(simplified);
    if(c.is_constant())
    {
      const auto value = numeric_cast<mp_integer>(to_constant_expr(c));
      if(value.has_value() && result.size() < 6)
        result.insert(*value);
    }
  };
  for(const auto &f : functions.function_map)
  {
    if(!is_program_function(f.first))
      continue;
    for(const auto &instruction : f.second.body.instructions)
    {
      auto visit = [&](const exprt &e)
      {
        if(
          (e.id() == ID_lt || e.id() == ID_le || e.id() == ID_gt ||
           e.id() == ID_ge || e.id() == ID_equal || e.id() == ID_notequal) &&
          e.operands().size() == 2)
        {
          if(is_variable(e.operands()[0]))
            add(e.operands()[1]);
          else if(is_variable(e.operands()[1]))
            add(e.operands()[0]);
          // (x + a compared with b: b - a)
          const exprt folded = simplify_expr(e, ns);
          if(folded.operands().size() != 2)
            return;
          for(std::size_t side = 0; side < 2; ++side)
          {
            const exprt *sum = &strip(folded.operands()[side]);
            const exprt &other = strip(folded.operands()[1 - side]);
            if(!other.is_constant())
              continue;
            mp_integer offset = 0;
            bool linear = false;
            while((sum->id() == ID_plus || sum->id() == ID_minus) &&
                  sum->operands().size() >= 2)
            {
              // (one operand that is not constant, the first for a minus)
              const exprt *rest = nullptr;
              bool ok = true;
              mp_integer constants = 0;
              for(std::size_t k = 0; k < sum->operands().size(); ++k)
              {
                const exprt &op = strip(sum->operands()[k]);
                if(op.is_constant() && (k > 0 || sum->id() == ID_plus))
                {
                  const auto a = numeric_cast<mp_integer>(to_constant_expr(op));
                  ok = ok && a.has_value();
                  if(a.has_value())
                    constants += (sum->id() == ID_minus ? -*a : *a);
                }
                else if(rest == nullptr && (k == 0 || sum->id() == ID_plus))
                  rest = &op;
                else
                  ok = false;
              }
              if(!ok || rest == nullptr)
                break;
              offset += constants;
              sum = rest;
              linear = true;
            }
            const auto b = numeric_cast<mp_integer>(to_constant_expr(other));
            if(
              linear && is_variable(*sum) && b.has_value() && result.size() < 6)
              result.insert(*b - offset);
          }
        }
      };
      if(instruction.is_assign() && is_variable(instruction.assign_lhs()))
      {
        add(instruction.assign_rhs());
        // (x = l: the constants assigned to the local l)
        const exprt &rhs = strip(instruction.assign_rhs());
        if(rhs.id() == ID_symbol)
          sources.insert(to_symbol_expr(rhs).identifier());
      }
      for(const auto &op : instruction.code().operands())
        op.visit_pre(visit);
      if(instruction.has_condition())
        instruction.condition().visit_pre(visit);
    }
  }
  for(const auto &f : functions.function_map)
  {
    if(!is_program_function(f.first) || sources.empty())
      continue;
    for(const auto &instruction : f.second.body.instructions)
    {
      if(
        instruction.is_assign() && instruction.assign_lhs().id() == ID_symbol &&
        sources.count(to_symbol_expr(instruction.assign_lhs()).identifier()))
      {
        add(instruction.assign_rhs());
      }
    }
  }
  return result;
}

/// The variable of the candidate \p text (of \p mutex), which Houdini
/// decides.
symbol_exprt thread_modulart::candidate_symbol(
  const irep_idt &mutex,
  const std::string &text)
{
  const irep_idt id =
    CPROVER_PREFIX "candidate$tm" +
    std::to_string(std::hash<std::string>{}(id2string(mutex) + ": " + text));
  if(!goto_model.symbol_table.has_symbol(id))
  {
    symbolt symbol{id, bool_typet{}, ID_C};
    symbol.base_name = id;
    symbol.pretty_name = text;
    symbol.is_static_lifetime = true;
    symbol.is_lvalue = true;
    symbol.value = exprt{ID_nondet};
    goto_model.symbol_table.add(symbol);
  }
  return symbol_exprt{id, bool_typet{}};
}

/// The candidate invariants of \p mutex, about the variables it protects:
/// comparisons with their initial values, with 0, with the constants the
/// program compares them with, and with each other.
void thread_modulart::add_candidates(
  const irep_idt &mutex,
  const std::vector<irep_idt> &variables)
{
  auto &dest = candidates[mutex];
  std::set<std::string> texts;
  auto add = [&](const std::string &text, exprt condition)
  {
    if(!texts.insert(text).second)
      return;
    dest.push_back({text, candidate_symbol(mutex, text), std::move(condition)});
  };
  auto is_integer = [](const typet &type)
  {
    return type.id() == ID_signedbv || type.id() == ID_unsignedbv ||
           type.id() == ID_c_bool || type.id() == ID_bool;
  };
  // the integer variables, and the integer fields of struct variables
  struct leaft
  {
    irep_idt variable;
    exprt expr;
    std::string name;
    std::optional<mp_integer> initial;
    std::function<bool(const exprt &)> matches;
  };
  std::vector<leaft> leaves;
  for(const auto &key : variables)
  {
    // (a variable, or one field of it)
    const auto [id, only_field] = split_key(key);
    const symbolt &symbol = ns.lookup(id);
    if(only_field.empty() && is_integer(symbol.type))
    {
      std::optional<mp_integer> initial;
      if(symbol.value.is_nil())
        initial = 0;
      else if(symbol.value.is_constant())
        initial = numeric_cast<mp_integer>(to_constant_expr(symbol.value));
      const irep_idt name = symbol.name;
      leaves.push_back(
        {id,
         symbol.symbol_expr(),
         id2string(symbol.base_name),
         initial,
         [name](const exprt &e) {
           return e.id() == ID_symbol && to_symbol_expr(e).identifier() == name;
         }});
      continue;
    }
    if(symbol.type.id() != ID_struct_tag)
      continue;
    const struct_typet &type = ns.follow_tag(to_struct_tag_type(symbol.type));
    const auto &components = type.components();
    for(std::size_t k = 0; k < components.size(); ++k)
    {
      const auto &component = components[k];
      if(
        !is_integer(component.type()) || component.get_is_padding() ||
        (!only_field.empty() && component.get_name() != only_field))
      {
        continue;
      }
      std::optional<mp_integer> initial;
      if(symbol.value.is_nil())
        initial = 0;
      else if(
        symbol.value.id() == ID_struct && k < symbol.value.operands().size() &&
        symbol.value.operands()[k].is_constant())
      {
        initial = numeric_cast<mp_integer>(
          to_constant_expr(symbol.value.operands()[k]));
      }
      const irep_idt field = component.get_name();
      const typet struct_type = symbol.type;
      leaves.push_back(
        {id,
         member_exprt{symbol.symbol_expr(), component},
         id2string(symbol.base_name) + "." + id2string(field),
         initial,
         [field, struct_type](const exprt &e)
         {
           return e.id() == ID_member &&
                  to_member_expr(e).get_component_name() == field &&
                  to_member_expr(e).struct_op().type() == struct_type;
         }});
    }
  }
  for(std::size_t i = 0; i < leaves.size(); ++i)
  {
    const exprt &x = leaves[i].expr;
    const std::string &name = leaves[i].name;
    // (the flag of a gate, see gatet: c0 until the initialising critical
    // section writes it, then never again, so each candidate also as "it
    // is c0, or the candidate holds")
    const auto gate =
      x.id() == ID_symbol ? gates.find(leaves[i].variable) : gates.end();
    auto compare = [&](const irep_idt &op, const mp_integer &c)
    {
      const std::string text = name +
                               (op == ID_equal ? " == "
                                : op == ID_ge  ? " >= "
                                               : " <= ") +
                               integer2string(c);
      const binary_relation_exprt relation{x, op, from_integer(c, x.type())};
      add(text, relation);
      if(gate == gates.end())
        return;
      const exprt initial =
        typecast_exprt::conditional_cast(gate->second.initial, x.type());
      if(relation.op1() == initial)
        return;
      add(
        name + " == " + from_expr(ns, "", gate->second.initial) + " || " + text,
        or_exprt{equal_exprt{x, initial}, relation});
    };
    const bool ordered =
      x.type().id() == ID_signedbv || x.type().id() == ID_unsignedbv;
    if(leaves[i].initial.has_value())
    {
      compare(ID_equal, *leaves[i].initial);
      if(ordered)
      {
        compare(ID_ge, *leaves[i].initial);
        compare(ID_le, *leaves[i].initial);
      }
    }
    if(x.type().id() == ID_signedbv)
      compare(ID_ge, 0);
    // (a progress counter: its bounds)
    if(const countert *counter = counter_of(leaves[i].variable))
    {
      for(const auto &v : counter->values)
        compare(ID_le, v);
    }
    if(ordered && written_through_pointers.count(leaves[i].variable) == 0)
    {
      for(const irep_idt &relation : {ID_ge, ID_le})
      {
        const std::string text =
          name + (relation == ID_ge ? " never decreases" : " never increases");
        monotonic[leaves[i].variable].push_back(
          {text, candidate_symbol(mutex, text), x, relation});
      }
    }
    // (each write writes c: the variable only becomes c)
    if(
      (ordered || x.type().id() == ID_c_bool) &&
      written_through_pointers.count(leaves[i].variable) == 0 &&
      leaves[i].expr.id() == ID_symbol)
    {
      for(const auto &c :
          constants_of(goto_model.goto_functions, leaves[i].matches, ns))
      {
        const std::string text = name + " only becomes " + integer2string(c);
        monotonic[leaves[i].variable].push_back(
          {text,
           candidate_symbol(mutex, text),
           x,
           ID_equal,
           from_integer(c, x.type())});
        // (each write keeps x or writes another value than c: once x is
        // not c, it is never c again; a read without the mutex sees that)
        const std::string never = name + " never becomes " + integer2string(c);
        monotonic[leaves[i].variable].push_back(
          {never,
           candidate_symbol(mutex, never),
           x,
           ID_notequal,
           from_integer(c, x.type())});
      }
    }
    // (the constant steps of x: a bound c that an increment may pass by
    // its step, such as next <= 64 before next += 2)
    std::set<mp_integer> steps;
    if(ordered && leaves[i].expr.id() == ID_symbol)
    {
      for(const auto &f : goto_model.goto_functions.function_map)
      {
        if(!is_program_function(f.first))
          continue;
        for(const auto &instruction : f.second.body.instructions)
        {
          if(instruction.is_assign() && instruction.assign_lhs() == x)
          {
            const auto k = constant_step(x, instruction.assign_rhs());
            if(k.has_value() && *k != 0 && steps.size() < 2)
              steps.insert(*k);
          }
        }
      }
    }
    // (each write steps by k: x stays congruent to its initial value)
    if(steps.size() == 1 && *steps.begin() > 1 && leaves[i].initial.has_value())
    {
      const mp_integer k = *steps.begin();
      const mp_integer r = *leaves[i].initial % k;
      add(
        name + " % " + integer2string(k) + " == " + integer2string(r),
        equal_exprt{
          mod_exprt{x, from_integer(k, x.type())}, from_integer(r, x.type())});
    }
    if(ordered)
    {
      for(const auto &c :
          constants_of(goto_model.goto_functions, leaves[i].matches, ns))
      {
        for(const auto &k : steps)
        {
          compare(ID_le, c + k);
          compare(ID_ge, c + k);
        }
        compare(ID_ge, c);
        compare(ID_le, c);
        add(
          name + " != " + integer2string(c),
          notequal_exprt{x, from_integer(c, x.type())});
      }
    }
    for(std::size_t j = i + 1; j < leaves.size(); ++j)
    {
      const exprt &y = leaves[j].expr;
      if(y.type() != x.type())
        continue;
      // (not of the counters of assignments x = y + d, which the bounds of
      // growth relate, see add_progress_counters)
      auto grows = [this](const leaft &leaf)
      {
        const countert *counter = counter_of(leaf.variable);
        return counter != nullptr && !counter->source.empty();
      };
      if(grows(leaves[i]) || grows(leaves[j]))
        continue;
      const std::string &other = leaves[j].name;
      add(name + " == " + other, equal_exprt{x, y});
      add(name + " != " + other, notequal_exprt{x, y});
      if(ordered)
      {
        add(name + " <= " + other, binary_relation_exprt{x, ID_le, y});
        add(name + " >= " + other, binary_relation_exprt{x, ID_ge, y});
      }
    }
  }
  // (conditional: "while f is v, x == c", for the flags f that the
  // program assigns only constants, such as a flag that says whose turn
  // it is, and the constants c of the integers x)
  std::size_t conditional = 0;
  for(const auto &flag : leaves)
  {
    const typet &flag_type = flag.expr.type();
    if(
      flag.expr.id() != ID_symbol ||
      (flag_type.id() != ID_c_bool && flag_type.id() != ID_bool) ||
      !assigns_constants_only(flag.variable))
    {
      continue;
    }
    for(const auto &x : leaves)
    {
      const typet &type = x.expr.type();
      if(
        x.variable == flag.variable || counter_of(x.variable) != nullptr ||
        (type.id() != ID_signedbv && type.id() != ID_unsignedbv))
      {
        continue;
      }
      std::set<mp_integer> values =
        constants_of(goto_model.goto_functions, x.matches, ns);
      if(x.initial.has_value())
        values.insert(*x.initial);
      for(const bool value : {false, true})
      {
        for(const auto &c : values)
        {
          if(++conditional > max_conditional_candidates)
            break;
          // (as C reads the flag: any value but 0 is true, such as the
          // values of a _Bool that a loop's havoc gives it)
          const exprt is_false =
            flag_type.id() == ID_bool
              ? exprt{not_exprt{flag.expr}}
              : exprt{equal_exprt{flag.expr, from_integer(0, flag_type)}};
          add(
            "while " + flag.name + " is " + (value ? "TRUE" : "FALSE") + ", " +
              x.name + " == " + integer2string(c),
            or_exprt{
              value ? is_false : exprt{not_exprt{is_false}},
              equal_exprt{x.expr, from_integer(c, type)}});
        }
      }
    }
  }
  // (the threads' progress: x == c + k1*count1 + ..., for the counters of
  // the increments of x, see add_progress_counters; of the fields of a
  // struct variable that the mutex protects whole too)
  std::set<irep_idt> progress_keys{variables.begin(), variables.end()};
  for(const auto &counter : counters)
  {
    const irep_idt variable = split_key(counter.location).first;
    if(
      std::find(variables.begin(), variables.end(), variable) !=
      variables.end())
    {
      progress_keys.insert(counter.location);
    }
  }
  // (and of the ghost counts' totals)
  for(const auto &t : totals)
  {
    if(t.mutex == mutex && t.step != 0)
      progress_keys.insert(t.location);
  }
  for(const auto &key : progress_keys)
  {
    std::string text;
    const exprt x = key_lvalue(key);
    if(x.type().id() != ID_signedbv && x.type().id() != ID_unsignedbv)
      continue;
    // (in unsigned arithmetic of the variable's width: modulo, as the
    // increments, and with no overflow to check)
    const unsignedbv_typet modulo{to_bitvector_type(x.type()).get_width()};
    // (the steps and their counts: c + k*count is c - |k|*count for k < 0,
    // with no multiplication for |k| = 1, which the solver would have to
    // bit-blast, by 2^w - 1 for k = -1)
    std::vector<std::pair<mp_integer, exprt>> terms;
    for(const auto &counter : counters)
    {
      if(counter.location != key || !counter.source.empty())
        continue;
      terms.emplace_back(counter.step, counter.count);
      text += " + " + integer2string(counter.step) + "*" +
              id2string(counter.count.identifier())
                .substr(std::string{"thread_modular$"}.size());
    }
    for(const auto &t : totals)
    {
      if(t.location != key || t.mutex != mutex || t.step == 0)
        continue;
      terms.emplace_back(t.step, t.total);
      text += " + " + integer2string(t.step) + "*" + t.name;
    }
    if(terms.empty())
      continue;
    auto plus_terms = [&terms, &modulo](exprt sum)
    {
      for(const auto &term : terms)
      {
        const mp_integer k = term.first < 0 ? -term.first : term.first;
        exprt product = typecast_exprt{term.second, modulo};
        if(k != 1)
          product = mult_exprt{from_integer(k, modulo), product};
        sum = term.first < 0 ? exprt{minus_exprt{sum, product}}
                             : exprt{plus_exprt{sum, product}};
      }
      return sum;
    };
    const auto [variable, field] = split_key(key);
    std::set<mp_integer> values{0};
    const auto matches = [&x](const exprt &e) { return e == x; };
    for(const auto &c : constants_of(goto_model.goto_functions, matches, ns))
      values.insert(c);
    const symbolt &symbol = ns.lookup(variable);
    if(field.empty() && symbol.value.is_constant())
    {
      const auto v = numeric_cast<mp_integer>(to_constant_expr(symbol.value));
      if(v.has_value())
        values.insert(*v);
    }
    for(const auto &c : values)
    {
      add(
        key_name(key) + " == " + integer2string(c) + text,
        equal_exprt{
          typecast_exprt{x, modulo}, plus_terms(from_integer(c, modulo))});
    }
  }
  // (bounded growth: x <= m + d1*count1 + ... for the locations x of a
  // group G that only the counted assignments x = y + d and x = x + d of
  // the threads started once, and copies x = y - d (d >= 0), write, with y
  // in G: m, the largest initial value in G, bounds G until a counted
  // assignment runs, and each raises the bound by its d, such as i = j + 1
  // and j = i + 1 of two threads)
  std::map<irep_idt, std::size_t> group;
  for(std::size_t i = 0; i < leaves.size(); ++i)
  {
    const leaft &leaf = leaves[i];
    const irep_idt key =
      leaf.expr.id() == ID_member
        ? field_key(
            leaf.variable, to_member_expr(leaf.expr).get_component_name())
        : leaf.variable;
    if(
      leaf.initial.has_value() &&
      (leaf.expr.type().id() == ID_signedbv ||
       leaf.expr.type().id() == ID_unsignedbv) &&
      uncounted_writes.count(key) == 0 &&
      uncounted_writes.count(leaf.variable) == 0 &&
      written_through_pointers.count(leaf.variable) == 0 &&
      counter_of(leaf.variable) == nullptr)
    {
      group.emplace(key, i);
    }
  }
  for(bool changed = true; changed;)
  {
    changed = false;
    for(auto it = group.begin(); it != group.end();)
    {
      bool keep = true;
      for(const auto &counter : counters)
      {
        if(
          counter.location == it->first && !counter.source.empty() &&
          group.count(counter.source) == 0)
        {
          keep = false;
        }
      }
      const auto copies = bounded_copies.find(it->first);
      if(copies != bounded_copies.end())
      {
        for(const auto &y : copies->second)
          keep = keep && group.count(y) != 0;
      }
      if(keep)
        ++it;
      else
      {
        it = group.erase(it);
        changed = true;
      }
    }
  }
  if(!group.empty())
  {
    std::size_t width = 0;
    mp_integer bound = *leaves[group.begin()->second].initial;
    for(const auto &g : group)
    {
      const leaft &leaf = leaves[g.second];
      bound = std::max(bound, *leaf.initial);
      width = std::max(width, to_bitvector_type(leaf.expr.type()).get_width());
    }
    bool grows = false;
    std::vector<const countert *> steps;
    for(const auto &counter : counters)
    {
      if(group.count(counter.location) == 0 || counter.step <= 0)
        continue;
      grows |= !counter.source.empty();
      steps.push_back(&counter);
      width =
        std::max(width, to_bitvector_type(counter.count.type()).get_width());
    }
    // (in a signed type that holds the sums)
    const signedbv_typet wide{2 * width + 8};
    exprt sum = from_integer(bound, wide);
    std::string text = integer2string(bound);
    for(const countert *counter : steps)
    {
      sum = plus_exprt{
        sum,
        mult_exprt{
          from_integer(counter->step, wide),
          typecast_exprt{counter->count, wide}}};
      text += " + " + integer2string(counter->step) + "*" +
              id2string(counter->count.identifier())
                .substr(std::string{"thread_modular$"}.size());
    }
    for(const auto &g : group)
    {
      if(!grows)
        break;
      const leaft &leaf = leaves[g.second];
      add(
        leaf.name + " <= " + text,
        binary_relation_exprt{typecast_exprt{leaf.expr, wide}, ID_le, sum});
    }
  }
  add_condition_candidates(mutex, variables, add);
}

/// Whether \p expr is a condition over the locations in \p keys only (see
/// field_key; with constants, and arithmetic, relational and Boolean
/// operators); \p names: whether it names one.
static bool
is_condition_over(const exprt &e, const std::set<irep_idt> &keys, bool &names)
{
  const irep_idt &id = e.id();
  if(id == ID_symbol)
  {
    names = true;
    return keys.count(to_symbol_expr(e).identifier()) != 0;
  }
  if(id == ID_member && to_member_expr(e).struct_op().id() == ID_symbol)
  {
    names = true;
    const irep_idt &variable =
      to_symbol_expr(to_member_expr(e).struct_op()).identifier();
    return keys.count(variable) != 0 ||
           keys.count(
             field_key(variable, to_member_expr(e).get_component_name())) != 0;
  }
  if(
    !e.is_constant() && id != ID_typecast && id != ID_not && id != ID_and &&
    id != ID_or && id != ID_implies && id != ID_equal && id != ID_notequal &&
    id != ID_lt && id != ID_le && id != ID_gt && id != ID_ge && id != ID_plus &&
    id != ID_minus && id != ID_mult && id != ID_unary_minus && id != ID_if)
  {
    return false;
  }
  for(const auto &op : e.operands())
  {
    if(!is_condition_over(op, keys, names))
      return false;
  }
  return true;
}

void thread_modulart::add_condition_candidates(
  const irep_idt &mutex,
  const std::vector<irep_idt> &variables,
  const std::function<void(const std::string &, exprt)> &add)
{
  // The conditions of the program's branches, assertions and assumptions,
  // and the Boolean values it assigns, over the variables that the mutex
  // protects only: each, and its negation, may hold where the mutex is
  // free (as the condition of an assertion under the mutex must).
  const std::set<irep_idt> protected_variables{
    variables.begin(), variables.end()};
  std::size_t count = 0;
  const std::size_t limit = 16;
  auto consider = [&](const exprt &condition)
  {
    if(count >= limit || condition.type().id() != ID_bool)
      return;
    bool names = false;
    if(!is_condition_over(condition, protected_variables, names) || !names)
      return;
    for(exprt c :
        {simplify_expr(condition, ns), simplify_expr(not_exprt{condition}, ns)})
    {
      if(c.is_constant() || count >= limit)
        continue;
      // (as the other candidates write it: x != y)
      if(c.id() == ID_not && to_not_expr(c).op().id() == ID_equal)
      {
        const equal_exprt &e = to_equal_expr(to_not_expr(c).op());
        c = notequal_exprt{e.lhs(), e.rhs()};
      }
      add(from_expr(ns, irep_idt{}, c), c);
      ++count;
    }
  };
  for(const auto &f : goto_model.goto_functions.function_map)
  {
    if(!is_program_function(f.first))
      continue;
    for(const auto &instruction : f.second.body.instructions)
    {
      if(instruction.has_condition())
        consider(instruction.condition());
      if(instruction.is_assign())
      {
        const exprt &rhs = instruction.assign_rhs();
        const exprt &value =
          rhs.id() == ID_typecast ? to_typecast_expr(rhs).op() : rhs;
        consider(value);
      }
    }
  }
}

const thread_modulart::gatet *
thread_modulart::phase_of(const goto_programt::instructiont &instruction) const
{
  if(gates.empty())
    return nullptr;
  const irep_idt &flag = instruction.source_location().get(phase_flag());
  if(flag.empty())
    return nullptr;
  const auto found = gates.find(flag);
  return found == gates.end() ? nullptr : &found->second;
}

void thread_modulart::find_phases()
{
  // (lock invariants of the program's own may read the gates' variables,
  // which the phases write without their mutexes)
  if(program_invariants)
    return;
  auto &functions = goto_model.goto_functions.function_map;
  const auto locksets = access_locksets();
  // (the locks: no variables of gates, see below)
  std::set<irep_idt> locks{atomic_mutex};
  for(const auto &entry : locksets)
    locks.insert(entry.second.begin(), entry.second.end());
  std::set<irep_idt> emulated;
  for(const auto &lock : emulated_locks)
  {
    emulated.insert(lock.second.second);
    locks.insert(lock.second.second);
  }
  for(const auto &entry : locksets)
  {
    const irep_idt &flag = entry.first;
    if(
      entry.second.empty() || !is_global(flag) ||
      split_key(flag).first != flag || written_through_pointers.count(flag))
    {
      continue;
    }
    const symbolt &symbol = ns.lookup(flag);
    if(
      symbol.type.id() != ID_signedbv && symbol.type.id() != ID_unsignedbv &&
      symbol.type.id() != ID_c_bool && symbol.type.id() != ID_bool)
    {
      continue;
    }
    const exprt initial = simplify_expr(
      symbol.value.is_nil()
        ? *zero_initializer(symbol.type, symbol.location, ns)
        : typecast_exprt::conditional_cast(symbol.value, symbol.type),
      ns);
    if(!initial.is_constant())
      continue;
    // (all writes are assignments of the flag, which the ghost code
    // follows, and once threads may run, of values other than the initial
    // one: constants other than it, or values that the ghost code checks,
    // see gatet::runtime_value)
    bool ok = true, written = false, constant = true;
    for(const auto &f : functions)
    {
      if(!is_program_function(f.first) || !is_live(f.first))
        continue;
      for(const auto &instruction : f.second.body.instructions)
      {
        const bool before =
          thread_functions.count(f.first) == 0 &&
          before_threads.count(instruction.location_number) != 0;
        bool through_pointer = false;
        for(const auto &access : accesses(instruction, through_pointer))
        {
          if(access.variable != flag || !access.write)
            continue;
          if(
            !instruction.is_assign() ||
            instruction.assign_lhs() != symbol.symbol_expr())
          {
            ok = false;
            continue;
          }
          if(before)
            continue;
          written = true;
          const exprt value = simplify_expr(
            typecast_exprt::conditional_cast(
              instruction.assign_rhs(), symbol.type),
            ns);
          if(!value.is_constant())
            constant = false;
          else if(value == initial)
            ok = false;
        }
      }
    }
    if(!ok || !written || locks.count(flag) != 0)
    {
      log.debug() << "--thread-modular-infer: " << key_name(flag)
                  << " is no gate: "
                  << (locks.count(flag) != 0 ? "a lock"
                      : ok                   ? "no write while threads run"
                                             : "a write that is no assignment "
                                               "of it, or (while threads "
                                               "run) of its initial value")
                  << messaget::eom;
      continue;
    }
    // (the flag's mutex, whose acquisitions give it arbitrary values, as
    // infer_invariants chooses it: a mutex rather than the atomic
    // sections)
    irep_idt lock = *entry.second.begin();
    for(const auto &m : entry.second)
    {
      if(m != atomic_mutex)
        lock = m;
    }
    // (an emulated lock: only if only its operations write it, so that
    // the thread's view of what it holds is right)
    if(emulated.count(lock) != 0 && owned_locks.count(lock) == 0)
    {
      log.debug() << "--thread-modular-infer: " << key_name(flag)
                  << " is no gate: other code than its operations writes "
                  << key_name(lock) << messaget::eom;
      continue;
    }
    gatet gate{
      flag,
      lock,
      initial,
      symbol_exprt{irep_idt{}, c_bool_type()},
      symbol_exprt{irep_idt{}, c_bool_type()},
      std::set<irep_idt>{}};
    gate.runtime_value = !constant;
    gates.emplace(flag, std::move(gate));
  }
  if(gates.empty())
    return;
  // the phases' code, forward in the threads' functions: after a branch on
  // flag == initial, while the thread holds the lock (see held_at), until
  // a write of the flag; and the functions that only phases call
  std::map<
    irep_idt,
    std::set<goto_programt::targett, goto_programt::target_less_than>>
    marked;
  for(auto &[flag, gate] : gates)
  {
    auto holds = [&](const goto_programt::instructiont &i)
    {
      const auto h = held_at.find(i.location_number);
      return h != held_at.end() && h->second.count(gate.lock) != 0;
    };
    std::map<irep_idt, bool> phase_calls; // callee: all calls in the phase
    auto &phase = marked[flag];
    for(const auto &id : thread_functions)
    {
      const auto f = functions.find(id);
      if(f == functions.end() || !f->second.body_available())
        continue;
      goto_programt &body = f->second.body;
      std::map<unsigned, bool> in;
      std::vector<goto_programt::targett> work{body.instructions.begin()};
      in[body.instructions.begin()->location_number] = false;
      auto propagate = [&](goto_programt::targett next, bool state)
      {
        auto e = in.emplace(next->location_number, state);
        if(e.second)
          work.push_back(next);
        else if(state && !e.first->second)
        {
          e.first->second = true;
          work.push_back(next);
        }
      };
      while(!work.empty())
      {
        const auto it = work.back();
        work.pop_back();
        const bool state = in.at(it->location_number) && holds(*it);
        if(state)
          phase.insert(it);
        const irep_idt callee = called_function(*it);
        if(!callee.empty() && is_program_function(callee))
        {
          auto e = phase_calls.emplace(callee, state);
          e.first->second = e.first->second && state;
        }
        if(it->is_goto() && !it->condition().is_true())
        {
          const auto tested =
            tests_value(it->condition(), flag, gate.initial, ns);
          propagate(it->get_target(), (tested.has_value() && *tested) || state);
          propagate(std::next(it), (tested.has_value() && !*tested) || state);
          continue;
        }
        bool written = false;
        bool through_pointer = false;
        for(const auto &access : accesses(*it, through_pointer))
          written = written || (access.write && access.variable == flag);
        for(auto next : body.get_successors(it))
          propagate(next, state && !written);
      }
    }
    for(const auto &call : phase_calls)
    {
      if(!call.second)
        continue;
      auto &body = functions.at(call.first).body;
      for(auto it = body.instructions.begin(); it != body.instructions.end();
          ++it)
      {
        if(holds(*it))
          phase.insert(it);
      }
    }
    // (the gate's variables: the global variables that its phase writes)
    for(const auto &it : phase)
    {
      bool through_pointer = false;
      for(const auto &access : accesses(*it, through_pointer))
      {
        if(access.write && is_global(access.variable))
          gate.variables.insert(access.variable);
      }
    }
  }
  // (no flags or locks, and no variables of two gates, whose phases may
  // run at once)
  std::map<irep_idt, std::size_t> count;
  for(const auto &gate : gates)
  {
    for(const auto &x : gate.second.variables)
      ++count[x];
  }
  // (nor variables whose checks hold without the gate, also at the phase's
  // accesses: the writes share locks W, see access_locksets, and every
  // read in the threads holds one of them, see write_guards)
  auto protected_variable = [&](const irep_idt &x)
  {
    const auto l = locksets.find(x);
    if(l == locksets.end() || l->second.empty())
      return false;
    for(const auto &id : thread_functions)
    {
      const auto f = functions.find(id);
      if(f == functions.end() || !f->second.body_available())
        continue;
      for(const auto &instruction : f->second.body.instructions)
      {
        const auto h = held_at.find(instruction.location_number);
        bool through_pointer = false;
        for(const auto &access : accesses(instruction, through_pointer))
        {
          if(access.variable != x || access.write)
            continue;
          bool held = false;
          for(const auto &m : l->second)
            held = held || (h != held_at.end() && h->second.count(m) != 0);
          if(!held)
            return false;
        }
      }
    }
    return true;
  };
  for(auto it = gates.begin(); it != gates.end();)
  {
    auto &variables = it->second.variables;
    for(auto x = variables.begin(); x != variables.end();)
    {
      if(
        count[*x] > 1 || gates.count(*x) != 0 || locks.count(*x) != 0 ||
        protected_variable(*x))
      {
        x = variables.erase(x);
      }
      else
        ++x;
    }
    it->second.write_once = find_write_once(it->second, locksets);
    if(variables.empty() && !it->second.write_once)
    {
      log.debug() << "--thread-modular-infer: " << key_name(it->first)
                  << " is no gate: its phase initialises no variables, and "
                     "it is no write-once flag"
                  << messaget::eom;
      it = gates.erase(it);
      continue;
    }
    ++it;
  }
  for(auto &[flag, gate] : gates)
  {
    const symbolt &symbol = ns.lookup(flag);
    auto ghost_variable = [&](const std::string &suffix)
    {
      symbolt g{
        "thread_modular$gate$" + id2string(symbol.base_name) + "$" + suffix,
        c_bool_type(),
        ID_C};
      g.base_name = g.name;
      g.pretty_name = g.name;
      g.location = symbol.location;
      g.is_static_lifetime = true;
      g.is_lvalue = true;
      g.is_thread_local = true;
      g.value = from_integer(0, c_bool_type());
      goto_model.symbol_table.insert(g);
      return g.symbol_expr();
    };
    gate.initialising = ghost_variable("initialising");
    gate.passed = ghost_variable("passed");
    for(const auto &it : marked.at(flag))
      it->source_location_nonconst().set(phase_flag(), flag);
    for(const auto &x : gate.variables)
    {
      gate_of[x] = flag;
      log.status() << "--thread-modular-infer: " << key_name(x)
                   << " is initialised behind " << key_name(flag) << " ("
                   << key_name(gate.lock) << ")" << messaget::eom;
    }
    if(gate.write_once)
    {
      log.status() << "--thread-modular-infer: " << key_name(flag)
                   << " is written once, behind itself (" << key_name(gate.lock)
                   << ")" << messaget::eom;
    }
  }
}

void thread_modulart::assert_gate_releases(
  const irep_idt &function_id,
  goto_programt &body)
{
  if(gates.empty())
    return;
  const typet void_pointer = pointer_type(empty_typet{});
  std::set<irep_idt> emulated;
  for(const auto &lock : emulated_locks)
    emulated.insert(lock.second.second);
  for(auto it = body.instructions.begin(); it != body.instructions.end(); ++it)
  {
    if(is_ghost(*it))
      continue;
    // (what the instruction releases: an emulated lock or the atomic
    // sections (at any of their ends), known here, or a pthread mutex,
    // which the program's pointer gives, known if constant, see mutex_of)
    const lock_sitet site = lock_site(*it);
    if(!is_release(site.operation))
      continue;
    const std::optional<irep_idt> &known = site.key;
    const exprt released =
      site.emulated || site.atomic ? exprt{nil_exprt{}} : site.mutex;
    goto_programt before;
    for(const auto &[flag, gate] : gates)
    {
      exprt same = true_exprt{};
      // (a mutex that a global pointer points to may be one of a known
      // key's: compared at run time)
      const bool direct = known.has_value() && !mutex_pointer(*known) &&
                          !mutex_pointer(gate.lock);
      if(direct && *known != gate.lock)
        continue;
      if(!direct && released.is_nil() && *known != gate.lock)
        continue;
      if(!direct && released.is_not_nil())
      {
        if(gate.lock == atomic_mutex || emulated.count(gate.lock) != 0)
          continue;
        exprt lock = key_lvalue(gate.lock);
        lock.add_source_location() = it->source_location();
        same = equal_exprt{
          released, typecast_exprt{address_of_exprt{lock}, void_pointer}};
      }
      source_locationt property = ghost(it->source_location());
      property.set_property_class("data-race");
      property.set_comment(
        "no data race: a thread that reads " + key_name(flag) + " as " +
        from_expr(ns, function_id, gate.initial) + " holding " +
        key_name(gate.lock) + " writes it before it releases " +
        key_name(gate.lock) + " (it initialises what " + key_name(flag) +
        " guards)");
      before.add(goto_programt::make_assertion(
        not_exprt{and_exprt{
          typecast_exprt{gate.initialising, bool_typet{}}, std::move(same)}},
        property));
    }
    if(before.instructions.empty())
      continue;
    const std::size_t n = before.instructions.size();
    body.insert_before_swap(it, before);
    std::advance(it, n);
  }
}

void thread_modulart::gate_code(
  const irep_idt &function_id,
  const goto_programt::instructiont &instruction,
  const std::vector<accesst> &found,
  goto_programt &before,
  goto_programt &after)
{
  const typet void_pointer = pointer_type(empty_typet{});
  const source_locationt location = ghost(instruction.source_location());
  for(const auto &[flag, gate] : gates)
  {
    bool read = false, written = false;
    for(const auto &access : found)
    {
      if(access.variable == flag)
        (access.write ? written : read) = true;
    }
    if(!read && !written)
      continue;
    symbol_exprt variable = ns.lookup(flag).symbol_expr();
    variable.add_source_location() = location;
    const exprt initial =
      typecast_exprt::conditional_cast(gate.initial, variable.type());
    const exprt passed{typecast_exprt{gate.passed, bool_typet{}}};
    if(read)
    {
      // initialising = flag == initial && holds(lock): with the view of the
      // read (after its check's havoc)
      const symbolt &holds = get_fresh_aux_symbol(
        c_bool_type(),
        id2string(function_id),
        "gate_lock_held",
        location,
        ID_C,
        goto_model.symbol_table);
      exprt lock = key_lvalue(gate.lock);
      lock.add_source_location() = location;
      before.add(goto_programt::make_decl(holds.symbol_expr(), location));
      before.add(goto_programt::make_function_call(
        code_function_callt{
          holds.symbol_expr(),
          runtime_function(
            "thread_modular_holds",
            c_bool_type(),
            {code_typet::parametert{void_pointer}},
            location),
          {typecast_exprt{address_of_exprt{lock}, void_pointer}}},
        location));
      before.add(goto_programt::make_assignment(
        gate.initialising,
        typecast_exprt{
          and_exprt{
            equal_exprt{variable, initial},
            typecast_exprt{holds.symbol_expr(), bool_typet{}}},
          c_bool_type()},
        location));
      before.add(goto_programt::make_dead(holds.symbol_expr(), location));
      // (passed: once not the initial value, which it stays while threads
      // run)
      before.add(goto_programt::make_assignment(
        gate.passed,
        typecast_exprt{
          or_exprt{passed, notequal_exprt{variable, initial}}, c_bool_type()},
        location));
    }
    if(written)
    {
      // (P5: only the initialising thread writes a write-once flag)
      if(gate.write_once)
      {
        const symbolt &holds = get_fresh_aux_symbol(
          c_bool_type(),
          id2string(function_id),
          "gate_lock_held",
          location,
          ID_C,
          goto_model.symbol_table);
        exprt lock = key_lvalue(gate.lock);
        lock.add_source_location() = location;
        before.add(goto_programt::make_decl(holds.symbol_expr(), location));
        before.add(goto_programt::make_function_call(
          code_function_callt{
            holds.symbol_expr(),
            runtime_function(
              "thread_modular_holds",
              c_bool_type(),
              {code_typet::parametert{void_pointer}},
              location),
            {typecast_exprt{address_of_exprt{lock}, void_pointer}}},
          location));
        assert_unless_untracked(
          function_id,
          and_exprt{
            typecast_exprt{gate.initialising, bool_typet{}},
            typecast_exprt{holds.symbol_expr(), bool_typet{}}},
          "no data race: " + key_name(flag) +
            " is written only by the thread that initialises it (that read "
            "it as " +
            from_expr(ns, function_id, gate.initial) + " holding " +
            key_name(gate.lock) + "), as threads read it without the lock",
          location,
          before);
        before.add(goto_programt::make_dead(holds.symbol_expr(), location));
      }
      // (the gate's condition, if its writes are not of constants)
      if(gate.runtime_value)
      {
        assert_unless_untracked(
          function_id,
          notequal_exprt{variable, initial},
          "no data race: " + key_name(flag) +
            " does not get its initial value " +
            from_expr(ns, function_id, gate.initial) +
            " again while threads run (the condition of the gate that it "
            "is)",
          location,
          after);
      }
      after.add(goto_programt::make_assignment(
        gate.initialising, from_integer(0, c_bool_type()), location));
      after.add(goto_programt::make_assignment(
        gate.passed,
        typecast_exprt{notequal_exprt{variable, initial}, c_bool_type()},
        location));
    }
  }
}

void thread_modulart::assert_unless_untracked(
  const irep_idt &function_id,
  const exprt &condition,
  const std::string &comment,
  const source_locationt &location,
  goto_programt &dest)
{
  const symbolt &untracked = get_fresh_aux_symbol(
    c_bool_type(),
    id2string(function_id),
    "untracked",
    location,
    ID_C,
    goto_model.symbol_table);
  dest.add(goto_programt::make_decl(untracked.symbol_expr(), location));
  dest.add(goto_programt::make_function_call(
    code_function_callt{
      untracked.symbol_expr(),
      runtime_function("thread_modular_untracked", c_bool_type(), {}, location),
      {}},
    location));
  source_locationt property = location;
  property.set_property_class("data-race");
  property.set_comment(comment);
  dest.add(goto_programt::make_assertion(
    or_exprt{typecast_exprt{untracked.symbol_expr(), bool_typet{}}, condition},
    property));
  dest.add(goto_programt::make_dead(untracked.symbol_expr(), location));
}

bool thread_modulart::find_write_once(
  const gatet &gate,
  const std::map<irep_idt, std::set<irep_idt>> &locksets)
{
  const auto &functions = goto_model.goto_functions.function_map;
  const irep_idt &flag = gate.flag;
  const auto l = locksets.find(flag);
  if(l == locksets.end())
    return false;
  auto holds = [this](const goto_programt::instructiont &i, const irep_idt &m)
  {
    const auto h = held_at.find(i.location_number);
    return h != held_at.end() && h->second.count(m) != 0;
  };
  // (only with a read in the threads that holds none of the writes' locks,
  // which fails otherwise)
  bool unprotected = false;
  for(const auto &id : thread_functions)
  {
    const auto f = functions.find(id);
    if(f == functions.end() || !f->second.body_available())
      continue;
    for(const auto &instruction : f->second.body.instructions)
    {
      bool through_pointer = false;
      for(const auto &access : accesses(instruction, through_pointer))
      {
        if(access.variable != flag || access.write)
          continue;
        bool held = false;
        for(const auto &m : l->second)
          held = held || holds(instruction, m);
        unprotected = unprotected || !held;
      }
    }
  }
  if(!unprotected)
    return false;
  // each write while threads may run: in a thread, after a read of the
  // flag under the lock in the same critical section, on all paths (a
  // must-analysis; the ghost code checks it at run time)
  for(const auto &f : functions)
  {
    if(
      !is_program_function(f.first) || !is_live(f.first) ||
      !f.second.body_available())
    {
      continue;
    }
    const bool thread = thread_functions.count(f.first) != 0;
    const goto_programt &body = f.second.body;
    std::map<unsigned, bool> in;
    std::vector<goto_programt::const_targett> work{body.instructions.begin()};
    in[body.instructions.begin()->location_number] = false;
    while(!work.empty())
    {
      const auto it = work.back();
      work.pop_back();
      const bool locked = thread && holds(*it, gate.lock);
      bool state = in.at(it->location_number) && locked;
      bool reads = false, writes = false;
      bool through_pointer = false;
      for(const auto &access : accesses(*it, through_pointer))
      {
        if(access.variable == flag)
          (access.write ? writes : reads) = true;
      }
      if(writes)
      {
        const bool before =
          !thread && before_threads.count(it->location_number) != 0;
        if(!before && !state && !(reads && locked))
          return false;
        state = false;
      }
      else if(reads && locked)
        state = true;
      for(const auto &next : body.get_successors(it))
      {
        const auto e = in.emplace(next->location_number, state);
        if(e.second)
          work.push_back(next);
        else if(e.first->second && !state)
        {
          e.first->second = false;
          work.push_back(next);
        }
      }
    }
  }
  return true;
}

std::string thread_modulart::gate_allows(
  const irep_idt &function_id,
  const irep_idt &id,
  bool write,
  const symbol_exprt &allowed,
  const source_locationt &program_location,
  goto_programt &dest)
{
  // (P5: a thread that passed the gate reads a write-once flag without the
  // lock, as only the initialising critical section writes it)
  const auto own = gates.find(id);
  if(!write && own != gates.end() && own->second.write_once)
  {
    const exprt is_allowed{typecast_exprt{allowed, bool_typet{}}};
    dest.add(goto_programt::make_assignment(
      allowed,
      typecast_exprt{
        or_exprt{is_allowed, typecast_exprt{own->second.passed, bool_typet{}}},
        c_bool_type()},
      ghost(program_location)));
    return "it passed " + key_name(id) +
           ", which is written once (behind itself), or ";
  }
  const auto g = gate_of.find(id);
  if(g == gate_of.end())
    return {};
  const gatet &gate = gates.at(g->second);
  const typet void_pointer = pointer_type(empty_typet{});
  const source_locationt location = ghost(program_location);
  const exprt is_allowed{typecast_exprt{allowed, bool_typet{}}};
  // allowed = allowed && passed
  dest.add(goto_programt::make_assignment(
    allowed,
    typecast_exprt{
      and_exprt{is_allowed, typecast_exprt{gate.passed, bool_typet{}}},
      c_bool_type()},
    location));
  // if(!allowed) allowed = untracked();
  // if(!allowed) allowed = initialising && holds(lock)
  auto skip =
    dest.add(goto_programt::make_incomplete_goto(is_allowed, location));
  dest.add(goto_programt::make_function_call(
    code_function_callt{
      allowed,
      runtime_function("thread_modular_untracked", c_bool_type(), {}, location),
      {}},
    location));
  auto skip_untracked =
    dest.add(goto_programt::make_incomplete_goto(is_allowed, location));
  const symbolt &holds = get_fresh_aux_symbol(
    c_bool_type(),
    id2string(function_id),
    "gate_lock_held",
    location,
    ID_C,
    goto_model.symbol_table);
  exprt lock = key_lvalue(gate.lock);
  lock.add_source_location() = location;
  dest.add(goto_programt::make_decl(holds.symbol_expr(), location));
  dest.add(goto_programt::make_function_call(
    code_function_callt{
      holds.symbol_expr(),
      runtime_function(
        "thread_modular_holds",
        c_bool_type(),
        {code_typet::parametert{void_pointer}},
        location),
      {typecast_exprt{address_of_exprt{lock}, void_pointer}}},
    location));
  dest.add(goto_programt::make_assignment(
    allowed,
    typecast_exprt{
      and_exprt{
        typecast_exprt{gate.initialising, bool_typet{}},
        typecast_exprt{holds.symbol_expr(), bool_typet{}}},
      c_bool_type()},
    location));
  dest.add(goto_programt::make_dead(holds.symbol_expr(), location));
  const auto end = dest.add(goto_programt::make_skip(location));
  skip->complete_goto(end);
  skip_untracked->complete_goto(end);
  return "the thread initialises it behind " + key_name(gate.flag) +
         " (holding " + key_name(gate.lock) + "), or it passed " +
         key_name(gate.flag) + " and ";
}

/// Which mutex protects each variable that threads share (one that the
/// threads hold at all its accesses), and its candidate invariants.
void thread_modulart::infer_invariants()
{
  std::set<irep_idt> shared{thread_writes};
  for(const auto &id : thread_reads)
  {
    if(other_writes.count(id) != 0)
      shared.insert(id);
  }
  if(race_mode)
    find_phases();
  const auto locksets = access_locksets();
  std::map<irep_idt, std::vector<irep_idt>> protects;
  // (per location: a variable, or a field of a struct variable whose
  // fields the threads access apart)
  std::set<irep_idt> seen;
  for(const auto &entry : locksets)
  {
    const irep_idt &key = entry.first;
    const irep_idt variable = split_key(key).first;
    if(shared.count(variable) == 0 || !is_global(variable))
      continue;
    seen.insert(variable);
    if(entry.second.empty())
    {
      log.warning() << "--thread-modular-infer: no mutex protects "
                    << key_name(key) << " at all its accesses" << messaget::eom;
      continue;
    }
    // (a mutex rather than the atomic sections)
    irep_idt mutex = *entry.second.begin();
    for(const auto &m : entry.second)
    {
      if(m != atomic_mutex)
        mutex = m;
    }
    protected_by[key] = mutex;
    protects[mutex].push_back(key);
    if(race_mode)
    {
      std::set<irep_idt> others = entry.second;
      others.erase(mutex);
      if(!others.empty())
        write_guards[key] = others;
      if(owned_locks.count(key) != 0)
        holder_guards[key].insert(key);
    }
    log.status() << "--thread-modular-infer: " << key_name(mutex) << " protect"
                 << (mutex == atomic_mutex ? "" : "s") << " " << key_name(key)
                 << messaget::eom;
  }
  for(const auto &id : shared)
  {
    if(is_global(id) && seen.count(id) == 0)
    {
      log.warning() << "--thread-modular-infer: no mutex protects "
                    << ns.lookup(id).base_name << " at all its accesses"
                    << messaget::eom;
    }
  }
  find_atomic_pointees(shared);
  if(!atomic_pointees.empty())
    candidates[atomic_mutex];
  bool atomic_guards = false;
  for(const auto &guards : write_guards)
    atomic_guards = atomic_guards || guards.second.count(atomic_mutex) != 0;
  if(
    (protects.count(atomic_mutex) != 0 || !atomic_pointees.empty() ||
     atomic_guards) &&
    !goto_model.symbol_table.has_symbol(atomic_mutex))
  {
    atomic_used = true;
    symbolt symbol{atomic_mutex, signed_char_type(), ID_C};
    symbol.base_name = atomic_mutex;
    symbol.is_static_lifetime = true;
    symbol.is_lvalue = true;
    goto_model.symbol_table.add(symbol);
  }
  // (the ghost counts first: the lock invariants relate their totals)
  add_ghost_counts();
  for(const auto &entry : protects)
  {
    add_candidates(entry.first, entry.second);
    add_element_candidates(entry.first, entry.second);
  }
  add_guarded_candidates();
  find_element_readers();
  // (race mode: no candidates of the variables of initialisation phases,
  // whose phase writes are under no lock whose invariant they would be
  // checked against, see gatet)
  std::set<irep_idt> phased;
  for(const auto &gate : gates)
    phased.insert(gate.second.variables.begin(), gate.second.variables.end());
  if(!phased.empty())
  {
    for(auto &entry : candidates)
    {
      auto &v = entry.second;
      v.erase(
        std::remove_if(
          v.begin(),
          v.end(),
          [&](const candidatet &c) { return mentions(c.condition, phased); }),
        v.end());
    }
    for(auto &entry : element_candidates)
    {
      auto &v = entry.second;
      v.erase(
        std::remove_if(
          v.begin(),
          v.end(),
          [&](const element_candidatet &c)
          {
            for(const auto &a : c.arrays)
            {
              if(phased.count(split_key(a).first) != 0)
                return true;
            }
            return mentions(c.condition, phased);
          }),
        v.end());
    }
    for(auto it = monotonic.begin(); it != monotonic.end();)
    {
      if(phased.count(split_key(it->first).first) != 0)
      {
        it = monotonic.erase(it);
        continue;
      }
      auto &v = it->second;
      v.erase(
        std::remove_if(
          v.begin(),
          v.end(),
          [&](const monotonict &c)
          {
            return mentions(c.leaf, phased) || mentions(c.guard, phased) ||
                   mentions(c.value, phased);
          }),
        v.end());
      ++it;
    }
  }
}

/// The assertions of the candidates of \p mutex.
void thread_modulart::assert_candidates(
  const irep_idt &mutex,
  const source_locationt &location,
  goto_programt &dest,
  bool once_started)
{
  const auto found = candidates.find(mutex);
  if(found == candidates.end())
    return;
  for(const auto &candidate : found->second)
  {
    source_locationt property = location;
    property.set_property_class("candidate");
    property.set_comment("candidate invariant: " + candidate.text);
    exprt::operandst disjuncts{not_exprt{candidate.on}, candidate.condition};
    if(once_started)
    {
      disjuncts.push_back(
        not_exprt{typecast_exprt{started_flag(), bool_typet{}}});
    }
    dest.add(goto_programt::make_assertion(disjunction(disjuncts), property));
  }
}

symbol_exprt thread_modulart::started_flag()
{
  const irep_idt id = CPROVER_PREFIX "thread_modular_started";
  if(!goto_model.symbol_table.has_symbol(id))
  {
    symbolt symbol{id, c_bool_type(), ID_C};
    symbol.base_name = id;
    symbol.pretty_name = id;
    symbol.is_static_lifetime = true;
    symbol.is_lvalue = true;
    symbol.value = from_integer(0, c_bool_type());
    goto_model.symbol_table.add(symbol);
  }
  return symbol_exprt{id, c_bool_type()};
}

/// \p location for ghost code, which the program's checks leave alone.
static source_locationt ghost_location(source_locationt location)
{
  location.set(ghost_flag(), true);
  for(const char *check :
      {"pointer-check",
       "pointer-primitive-check",
       "pointer-overflow-check",
       "bounds-check",
       "signed-overflow-check",
       "unsigned-overflow-check",
       "conversion-check",
       "undefined-shift-check",
       "div-by-zero-check"})
  {
    location.add_pragma("disable:" + std::string{check});
  }
  return location;
}

symbol_exprt thread_modulart::racy_read_flag(const source_locationt &location)
{
  const irep_idt id = CPROVER_PREFIX "thread_modular_racy_read";
  if(!goto_model.symbol_table.has_symbol(id))
  {
    symbolt symbol{id, c_bool_type(), ID_C};
    symbol.base_name = id;
    symbol.pretty_name = id;
    symbol.is_static_lifetime = true;
    symbol.is_thread_local = true;
    symbol.is_lvalue = true;
    symbol.value = from_integer(0, c_bool_type());
    goto_model.symbol_table.add(symbol);
  }
  symbol_exprt result{id, c_bool_type()};
  result.add_source_location() = location;
  return result;
}

symbol_exprt thread_modulart::element_placeholder(const irep_idt &array) const
{
  return symbol_exprt{
    CPROVER_PREFIX "thread_modular_element$" + id2string(array),
    to_array_type(key_lvalue(array).type()).element_type()};
}

symbol_exprt thread_modulart::element_witness(const irep_idt &mutex)
{
  const irep_idt id =
    CPROVER_PREFIX "thread_modular_witness$global$" + key_name(mutex);
  if(!goto_model.symbol_table.has_symbol(id))
  {
    symbolt symbol{id, c_index_type(), ID_C};
    symbol.base_name = id;
    symbol.pretty_name = id;
    symbol.is_static_lifetime = true;
    symbol.is_thread_local = true;
    symbol.is_lvalue = true;
    symbol.value = from_integer(0, c_index_type());
    goto_model.symbol_table.add(symbol);
  }
  return symbol_exprt{id, c_index_type()};
}

exprt thread_modulart::array_lvalue(
  const irep_idt &array,
  const source_locationt &location) const
{
  exprt result = key_lvalue(array);
  // (linking needs the locations of symbols)
  result.visit_pre(
    [&location](exprt &e)
    {
      if(e.id() == ID_symbol)
        e.add_source_location() = location;
    });
  return result;
}

exprt thread_modulart::element_condition(
  const element_candidatet &candidate,
  const exprt &index,
  const source_locationt &location,
  const irep_idt &read,
  const exprt &element) const
{
  replace_symbolt replace;
  for(const auto &array : candidate.arrays)
  {
    const symbol_exprt placeholder = element_placeholder(array);
    const exprt value =
      array == read
        ? element
        : exprt{index_exprt{
            array_lvalue(array, location),
            typecast_exprt::conditional_cast(index, c_index_type())}};
    replace.insert(
      placeholder, typecast_exprt::conditional_cast(value, placeholder.type()));
  }
  exprt result = candidate.condition;
  replace(result);
  return result;
}

exprt thread_modulart::within_array(const irep_idt &array, const exprt &index)
  const
{
  const array_typet type = to_array_type(key_lvalue(array).type());
  const exprt i = typecast_exprt::conditional_cast(index, c_index_type());
  return and_exprt{
    binary_relation_exprt{i, ID_ge, from_integer(0, c_index_type())},
    binary_relation_exprt{
      i, ID_lt, typecast_exprt::conditional_cast(type.size(), c_index_type())}};
}

namespace
{
/// Where an lvalue is: the root object (a symbol, or a dereference), and
/// the field of the root's struct that it is in (if any).
struct placet
{
  const exprt *root;
  irep_idt field;
};

placet place_of(const exprt &lvalue)
{
  const exprt *e = &lvalue;
  irep_idt field;
  while(e->id() == ID_member || e->id() == ID_index || e->id() == ID_typecast)
  {
    if(e->id() == ID_member)
    {
      const exprt *base = &to_member_expr(*e).struct_op();
      while(base->id() == ID_typecast)
        base = &to_typecast_expr(*base).op();
      if(base->id() == ID_symbol || base->id() == ID_dereference)
        field = to_member_expr(*e).get_component_name();
    }
    e = &e->operands().front();
  }
  return {e, field};
}
} // namespace

irep_idt thread_modulart::array_location_of(const exprt &array) const
{
  if(array.type().id() != ID_array)
    return {};
  const placet place = place_of(array);
  irep_idt variable;
  if(place.root->id() == ID_symbol)
    variable = to_symbol_expr(*place.root).identifier();
  else if(place.root->id() == ID_dereference)
  {
    const auto targets =
      pointer_targets(to_dereference_expr(*place.root).pointer());
    if(targets.size() != 1)
      return {};
    variable = *targets.begin();
    // (of the variable's type: not a cast)
    if(
      !goto_model.symbol_table.has_symbol(variable) ||
      ns.lookup(variable).type != place.root->type())
    {
      return {};
    }
  }
  if(variable.empty() || !is_global(variable))
    return {};
  const irep_idt key =
    place.field.empty() ? variable : field_key(variable, place.field);
  // (the array itself, not a part of it)
  if(key_lvalue(key).type() != array.type())
    return {};
  return key;
}

bool thread_modulart::writes_array(
  const goto_programt::instructiont &instruction,
  const irep_idt &array) const
{
  const auto [variable, field] = split_key(array);
  auto may_point = [&](const exprt &pointer)
  {
    const auto targets = pointer_targets(pointer);
    return targets.count(variable) != 0 || targets.count(unknown_target) != 0;
  };
  // (an lvalue: of the array, or under a pointer that may point to its
  // variable; of another field of the variable, not)
  auto writes = [&](const exprt &lvalue)
  {
    const placet place = place_of(lvalue);
    bool in_variable;
    if(place.root->id() == ID_symbol)
      in_variable = to_symbol_expr(*place.root).identifier() == variable;
    else if(place.root->id() == ID_dereference)
      in_variable = may_point(to_dereference_expr(*place.root).pointer());
    else
      return true;
    return in_variable &&
           (field.empty() || place.field.empty() || place.field == field);
  };
  if(instruction.is_assign())
    return writes(instruction.assign_lhs());
  if(instruction.is_function_call())
  {
    if(instruction.call_lhs().is_not_nil() && writes(instruction.call_lhs()))
      return true;
    const irep_idt callee = called_function(instruction);
    const auto f = goto_model.goto_functions.function_map.find(callee);
    if(
      !callee.empty() && (f == goto_model.goto_functions.function_map.end() ||
                          !f->second.body_available()))
    {
      // (a function without a body, such as memset: through its pointers)
      for(const auto &argument : instruction.call_arguments())
      {
        if(argument.type().id() == ID_pointer && may_point(argument))
          return true;
      }
    }
    return false;
  }
  if(instruction.is_other())
  {
    const irep_idt &statement = instruction.get_other().get_statement();
    if(
      (statement == ID_array_set || statement == ID_array_copy ||
       statement == ID_array_replace || statement == ID_havoc_object) &&
      !instruction.get_other().operands().empty())
    {
      return may_point(instruction.get_other().op0());
    }
  }
  return false;
}

void thread_modulart::add_element_candidates(
  const irep_idt &mutex,
  const std::vector<irep_idt> &variables)
{
  auto is_integer = [](const typet &type)
  { return type.id() == ID_signedbv || type.id() == ID_unsignedbv; };
  auto is_candidate_array = [&](const typet &type)
  {
    return type.id() == ID_array && to_array_type(type).size().is_constant() &&
           is_integer(to_array_type(type).element_type());
  };
  auto strip = [](const exprt &e) -> const exprt &
  {
    const exprt *p = &e;
    while(p->id() == ID_typecast)
      p = &to_typecast_expr(*p).op();
    return *p;
  };
  // the arrays: variables, and fields of struct variables; with the keys
  // (of protected_by) whose havocs havoc them
  std::vector<std::pair<irep_idt, irep_idt>> arrays;
  for(const auto &key : variables)
  {
    const auto [id, field] = split_key(key);
    const typet type = key_lvalue(key).type();
    if(is_candidate_array(type))
    {
      arrays.emplace_back(key, key);
      continue;
    }
    if(!field.empty() || type.id() != ID_struct_tag)
      continue;
    for(const auto &component :
        ns.follow_tag(to_struct_tag_type(type)).components())
    {
      if(is_candidate_array(component.type()))
        arrays.emplace_back(field_key(id, component.get_name()), key);
    }
  }
  if(arrays.empty())
    return;
  auto &dest = element_candidates[mutex];
  auto key_of_array = [&](const irep_idt &array)
  {
    for(const auto &a : arrays)
    {
      if(a.first == array)
        return a.second;
    }
    return irep_idt{};
  };
  // (the havoc of the last of the keys, in the order of protected_by and
  // of the runtime's table, that of irep_idt, assumes it)
  auto last_key = [&](const std::vector<irep_idt> &of)
  {
    irep_idt result;
    for(const auto &array : of)
    {
      const irep_idt key = key_of_array(array);
      if(result.empty() || result < key)
        result = key;
    }
    return result;
  };
  for(const auto &entry : arrays)
  {
    const irep_idt &array = entry.first;
    const auto [id, field] = split_key(array);
    const symbolt &symbol = ns.lookup(id);
    const typet element_type =
      to_array_type(key_lvalue(array).type()).element_type();
    // the values that the program writes into the array: constants, and
    // the variables (and the arguments of the parameters) whose constants
    // count (see constants_of)
    std::set<mp_integer> constants;
    std::set<irep_idt> sources;
    auto add_value = [&](const exprt &value)
    {
      const exprt &v = strip(value);
      if(v.is_constant())
      {
        const auto c = numeric_cast<mp_integer>(to_constant_expr(v));
        if(c.has_value())
          constants.insert(*c);
      }
      else if(v.id() == ID_symbol)
        sources.insert(to_symbol_expr(v).identifier());
    };
    if(symbol.value.is_nil())
      constants.insert(0);
    else if(
      field.empty() && symbol.value.id() == ID_array_of &&
      to_array_of_expr(symbol.value).what().is_constant())
    {
      add_value(to_array_of_expr(symbol.value).what());
    }
    for(const auto &f : goto_model.goto_functions.function_map)
    {
      if(!is_program_function(f.first))
        continue;
      for(const auto &instruction : f.second.body.instructions)
      {
        if(
          instruction.is_assign() &&
          instruction.assign_lhs().type() == element_type &&
          writes_array(instruction, array))
        {
          add_value(instruction.assign_rhs());
        }
      }
    }
    // (a parameter: the arguments of its function's calls)
    std::set<irep_idt> parameters;
    for(const auto &source : sources)
    {
      const symbolt *s = goto_model.symbol_table.lookup(source);
      if(s != nullptr && s->is_parameter)
        parameters.insert(source);
    }
    for(const auto &f : goto_model.goto_functions.function_map)
    {
      if(!is_program_function(f.first) || parameters.empty())
        continue;
      for(const auto &instruction : f.second.body.instructions)
      {
        const irep_idt callee = called_function(instruction);
        const auto g = goto_model.goto_functions.function_map.find(callee);
        if(callee.empty() || g == goto_model.goto_functions.function_map.end())
          continue;
        const auto &ids = g->second.parameter_identifiers;
        const auto &arguments = instruction.call_arguments();
        for(std::size_t k = 0; k < ids.size() && k < arguments.size(); ++k)
        {
          if(parameters.count(ids[k]) != 0)
            add_value(arguments[k]);
        }
      }
    }
    if(!sources.empty())
    {
      const auto from_sources = constants_of(
        goto_model.goto_functions,
        [&sources](const exprt &e)
        {
          return e.id() == ID_symbol &&
                 sources.count(to_symbol_expr(e).identifier()) != 0;
        },
        ns);
      constants.insert(from_sources.begin(), from_sources.end());
    }
    const symbol_exprt element = element_placeholder(array);
    const std::string name = key_name(array);
    std::size_t added = 0;
    for(const auto &c : constants)
    {
      // (a constant of the element type)
      const exprt value = from_integer(c, element_type);
      const auto back = numeric_cast<mp_integer>(to_constant_expr(value));
      if(!back.has_value() || *back != c || ++added > 6)
        continue;
      for(const irep_idt &relation : {ID_le, ID_lt, ID_ge, ID_gt})
      {
        // (trivial, or false)
        if(
          element_type.id() == ID_unsignedbv && c == 0 &&
          (relation == ID_ge || relation == ID_lt))
        {
          continue;
        }
        const std::string text = "every element of " + name +
                                 (relation == ID_le   ? " <= "
                                  : relation == ID_lt ? " < "
                                  : relation == ID_ge ? " >= "
                                                      : " > ") +
                                 integer2string(c);
        dest.push_back(
          {text,
           candidate_symbol(mutex, text),
           {array},
           binary_relation_exprt{element, relation, value},
           last_key({array})});
      }
    }
  }
  // two arrays of one type: equal elements at each index
  for(std::size_t i = 0; i < arrays.size(); ++i)
  {
    for(std::size_t j = i + 1; j < arrays.size(); ++j)
    {
      const irep_idt &a = arrays[i].first;
      const irep_idt &b = arrays[j].first;
      if(key_lvalue(a).type() != key_lvalue(b).type())
        continue;
      const std::string text = "every element of " + key_name(a) +
                               " == the element of " + key_name(b) +
                               " at its index";
      dest.push_back(
        {text,
         candidate_symbol(mutex, text),
         {a, b},
         equal_exprt{element_placeholder(a), element_placeholder(b)},
         last_key({a, b})});
    }
  }
  // the first key's havoc chooses the witness
  irep_idt first;
  for(const auto &a : arrays)
  {
    if(first.empty() || a.second < first)
      first = a.second;
  }
  witness_key[mutex] = first;
}

void thread_modulart::assert_element_candidates(
  const irep_idt &mutex,
  const exprt &index,
  bool once_started,
  const source_locationt &location,
  goto_programt &dest)
{
  const auto found = element_candidates.find(mutex);
  if(found == element_candidates.end())
    return;
  exprt i = index;
  if(i.is_nil())
  {
    symbol_exprt k = element_witness(mutex);
    k.add_source_location() = location;
    i = k;
  }
  for(const auto &candidate : found->second)
  {
    source_locationt property = ghost_location(location);
    property.set_property_class("candidate");
    property.set_comment("candidate invariant: " + candidate.text);
    exprt::operandst disjuncts{
      not_exprt{candidate.on},
      not_exprt{within_array(candidate.arrays.front(), i)},
      element_condition(candidate, i, location)};
    if(once_started)
    {
      disjuncts.push_back(
        not_exprt{typecast_exprt{started_flag(), bool_typet{}}});
    }
    dest.add(goto_programt::make_assertion(disjunction(disjuncts), property));
  }
}

void thread_modulart::find_element_readers()
{
  const auto &functions = goto_model.goto_functions.function_map;
  if(element_candidates.empty() || functions.count("main") == 0)
    return;
  // the functions that a function reaches by direct calls, and whether
  // they call through pointers
  auto reach = [&](const irep_idt &root, bool &indirect)
  {
    std::set<irep_idt> seen{root};
    std::vector<irep_idt> work{root};
    while(!work.empty())
    {
      const irep_idt f = work.back();
      work.pop_back();
      const auto found = functions.find(f);
      if(found == functions.end() || !found->second.body_available())
        continue;
      for(const auto &instruction : found->second.body.instructions)
      {
        if(!instruction.is_function_call())
          continue;
        const irep_idt callee = called_function(instruction);
        if(callee.empty())
          indirect = true;
        else if(seen.insert(callee).second)
          work.push_back(callee);
      }
    }
    return seen;
  };
  bool main_indirect = false;
  const std::set<irep_idt> of_main = reach("main", main_indirect);
  std::map<irep_idt, std::set<irep_idt>> of_start;
  std::map<irep_idt, bool> indirect;
  for(const auto &start : starts)
  {
    bool i = false;
    of_start[start] = reach(start, i);
    indirect[start] = i;
  }
  std::set<irep_idt> arrays;
  for(const auto &entry : element_candidates)
  {
    for(const auto &candidate : entry.second)
      arrays.insert(candidate.arrays.begin(), candidate.arrays.end());
  }
  for(const auto &array : arrays)
  {
    std::set<irep_idt> writing;
    for(const auto &start : starts)
    {
      bool writes = indirect[start];
      for(const auto &f : of_start[start])
      {
        const auto found = functions.find(f);
        if(writes || found == functions.end())
          continue;
        for(const auto &instruction : found->second.body.instructions)
          writes = writes || writes_array(instruction, array);
      }
      if(writes)
        writing.insert(start);
    }
    auto &readers = element_readers[array];
    for(const auto &start : starts)
    {
      if(writing.count(start) != 0)
        continue;
      for(const auto &f : of_start[start])
      {
        bool ok = of_main.count(f) == 0;
        for(const auto &w : writing)
          ok = ok && of_start[w].count(f) == 0;
        if(ok)
          readers.insert(f);
      }
    }
  }
}

void thread_modulart::instantiate_element_reads(
  const irep_idt &function_id,
  goto_programt &body)
{
  if(element_candidates.empty())
    return;
  auto reads_in = [&](const irep_idt &array)
  {
    const auto readers = element_readers.find(array);
    return readers != element_readers.end() &&
           readers->second.count(function_id) != 0;
  };
  for(auto it = body.instructions.begin(); it != body.instructions.end(); ++it)
  {
    const auto held = held_at.find(it->location_number);
    if(held == held_at.end())
      continue;
    // the reads of the arrays: (array, element, index or nil, whether it
    // is within)
    std::vector<std::tuple<irep_idt, exprt, exprt, exprt>> reads;
    auto visit = [&](const exprt &e)
    {
      if(e.id() == ID_index)
      {
        const irep_idt array = array_location_of(to_index_expr(e).array());
        if(!array.empty() && reads_in(array))
        {
          const exprt &index = to_index_expr(e).index();
          reads.emplace_back(array, e, index, within_array(array, index));
        }
      }
      else if(e.id() == ID_dereference)
      {
        // (through a pointer into an array variable: of its own only)
        const exprt &pointer = to_dereference_expr(e).pointer();
        const auto targets = pointer_targets(pointer);
        if(targets.size() != 1)
          return;
        const irep_idt &id = *targets.begin();
        if(
          !goto_model.symbol_table.has_symbol(id) ||
          ns.lookup(id).type.id() != ID_array || !reads_in(id) ||
          e.type() != to_array_type(ns.lookup(id).type).element_type())
        {
          return;
        }
        symbol_exprt array = ns.lookup(id).symbol_expr();
        array.add_source_location() = it->source_location();
        const auto size = pointer_offset_size(array.type(), ns);
        if(!size.has_value())
          return;
        const pointer_offset_exprt offset{pointer, signed_size_type()};
        reads.emplace_back(
          id,
          e,
          nil_exprt{},
          and_exprt{
            equal_exprt{
              pointer_object_exprt{pointer, size_type()},
              pointer_object_exprt{address_of_exprt{array}, size_type()}},
            binary_relation_exprt{
              offset, ID_ge, from_integer(0, signed_size_type())},
            binary_relation_exprt{
              offset, ID_lt, from_integer(*size, signed_size_type())}});
      }
    };
    if(it->is_assign())
      it->assign_rhs().visit_pre(visit);
    else if(it->is_function_call())
    {
      for(const auto &argument : it->call_arguments())
        argument.visit_pre(visit);
    }
    else if(it->is_set_return_value())
      it->return_value().visit_pre(visit);
    if(it->has_condition())
      it->condition().visit_pre(visit);
    if(reads.empty())
      continue;
    const source_locationt location = ghost_location(it->source_location());
    goto_programt assumptions;
    for(const auto &entry : element_candidates)
    {
      if(held->second.count(entry.first) == 0)
        continue;
      for(const auto &candidate : entry.second)
      {
        bool all_read = true;
        for(const auto &array : candidate.arrays)
          all_read = all_read && reads_in(array);
        if(!all_read)
          continue;
        for(const auto &read : reads)
        {
          const irep_idt &array = std::get<0>(read);
          if(
            std::find(
              candidate.arrays.begin(), candidate.arrays.end(), array) ==
            candidate.arrays.end())
          {
            continue;
          }
          // (of two arrays: at the index read, which a dereference does
          // not give)
          const exprt &index = std::get<2>(read);
          if(index.is_nil() && candidate.arrays.size() != 1)
            continue;
          assumptions.add(goto_programt::make_assumption(
            disjunction(
              {not_exprt{candidate.on},
               not_exprt{std::get<3>(read)},
               element_condition(
                 candidate,
                 index.is_nil() ? exprt{from_integer(0, c_index_type())}
                                : index,
                 it->source_location(),
                 array,
                 std::get<1>(read))}),
            location));
        }
      }
    }
    const std::size_t n = assumptions.instructions.size();
    if(n == 0)
      continue;
    mark_ghost(assumptions);
    body.insert_before_swap(it, assumptions);
    std::advance(it, n);
  }
}

/// The loops of the program get, as clauses of their loop
/// invariants (DFCC's loop contracts, with --loop-invariant-candidates),
/// the inferred lock invariants of the mutexes that the thread does not
/// hold at the loop's head: the loop's step, which gives what the loop
/// writes arbitrary values, then keeps them for the protected objects.
static exprt without_overflow(const exprt &expr);

void thread_modulart::add_loop_lock_invariants()
{
  // (the guards of guarded candidates: what a thread saw of them stays
  // so, "y is c" once y only becomes c, and "y is not c" once y never
  // becomes c; such as a state that the thread saw initialised)
  std::map<std::tuple<exprt, exprt, irep_idt>, exprt> stable;
  for(const auto &entry : monotonic)
  {
    for(const auto &candidate : entry.second)
    {
      if(candidate.guard.is_not_nil())
      {
        stable.emplace(
          std::make_tuple(
            candidate.guard, candidate.guard_value, candidate.guard_relation),
          candidate.guard_on);
      }
    }
  }
  for(auto &f : goto_model.goto_functions.function_map)
  {
    // (also of other functions, such as main's loop that starts threads:
    // the clauses are candidates, which Houdini drops where they fail,
    // such as where the function holds the mutex)
    if(!is_program_function(f.first) || !f.second.body_available())
      continue;
    // (of the mutexes of objects, see heap_protectiont::loop_candidates)
    const auto heap_clauses = heap.loop_candidates(f.first, f.second.body);
    std::size_t loop_number = 0;
    std::size_t index = 0;
    for(auto &instruction : f.second.body.instructions)
    {
      const std::size_t latch = index++;
      if(!instruction.is_backwards_goto())
        continue;
      ++loop_number;
      const auto held = held_at.find(instruction.get_target()->location_number);
      exprt::operandst clauses;
      const auto heap_held = heap_clauses.find(latch);
      if(heap_held != heap_clauses.end())
      {
        for(const auto &clause : heap_held->second)
        {
          const std::string text = id2string(f.first) + "." +
                                   std::to_string(loop_number) + ", " +
                                   clause.first;
          clauses.push_back(or_exprt{
            not_exprt{candidate_symbol("loop$" + id2string(f.first), text)},
            without_overflow(clause.second)});
        }
      }
      for(const auto &entry : candidates)
      {
        // (of a mutex that the loop holds at its head: the thread may
        // break the invariant there, so the clauses are candidates of the
        // loop's own, such as where it waits for a condition variable)
        const bool is_held =
          held != held_at.end() && held->second.count(entry.first) != 0;
        for(const auto &candidate : entry.second)
        {
          if(!is_held)
          {
            clauses.push_back(
              or_exprt{not_exprt{candidate.on}, candidate.condition});
            continue;
          }
          // (a text of its own: Houdini knows candidates by their texts)
          const std::string text =
            id2string(f.first) + "." + std::to_string(loop_number) + ", " +
            key_name(entry.first) + " held: " + candidate.text;
          clauses.push_back(or_exprt{
            not_exprt{candidate_symbol("loop$" + id2string(f.first), text)},
            candidate.condition});
        }
      }
      // (the element candidates, at the witness, which the loop does not
      // change unless it acquires the mutex)
      for(const auto &entry : element_candidates)
      {
        const bool is_held =
          held != held_at.end() && held->second.count(entry.first) != 0;
        const source_locationt &location = instruction.source_location();
        symbol_exprt k = element_witness(entry.first);
        k.add_source_location() = location;
        for(const auto &candidate : entry.second)
        {
          exprt on = candidate.on;
          if(is_held)
          {
            const std::string text =
              id2string(f.first) + "." + std::to_string(loop_number) + ", " +
              key_name(entry.first) + " held: " + candidate.text;
            on = candidate_symbol("loop$" + id2string(f.first), text);
          }
          // (binary, as Houdini's loop clauses: !on || condition)
          clauses.push_back(or_exprt{
            not_exprt{on},
            or_exprt{
              not_exprt{within_array(candidate.arrays.front(), k)},
              element_condition(candidate, k, location)}});
        }
      }
      // (an emulated lock that the loop holds, and owns: its variable
      // keeps the value the acquisition stored)
      if(held != held_at.end())
      {
        for(const auto &m : held->second)
        {
          const auto value = locked_value.find(m);
          if(owned_locks.count(m) == 0 || value == locked_value.end())
            continue;
          const symbol_exprt variable = ns.lookup(m).symbol_expr();
          const std::string text =
            id2string(f.first) + "." + std::to_string(loop_number) + ", " +
            key_name(m) + " held: " + key_name(m) + " is locked";
          clauses.push_back(or_exprt{
            not_exprt{candidate_symbol("loop$" + id2string(f.first), text)},
            equal_exprt{
              variable,
              typecast_exprt::conditional_cast(
                value->second, variable.type())}});
        }
      }
      for(const auto &g : stable)
      {
        const exprt &y = std::get<0>(g.first);
        const exprt &c = std::get<1>(g.first);
        const bool once = std::get<2>(g.first) == ID_equal;
        const std::string text =
          id2string(f.first) + "." + std::to_string(loop_number) + ": " +
          from_expr(ns, f.first, y) + (once ? " stays " : " stays not ") +
          from_expr(ns, f.first, c);
        exprt fact = once ? exprt{equal_exprt{y, c}} : notequal_exprt{y, c};
        clauses.push_back(or_exprt{
          not_exprt{candidate_symbol("loop$" + id2string(f.first), text)},
          or_exprt{not_exprt{g.second}, std::move(fact)}});
      }
      if(clauses.empty())
        continue;
      exprt &invariant = static_cast<exprt &>(
        instruction.condition_nonconst().add(ID_C_spec_loop_invariant));
      if(invariant.is_nil())
        invariant = exprt{irep_idt{}};
      for(auto &clause : clauses)
        invariant.add_to_operands(std::move(clause));
    }
  }
}

/// The lock invariants inferred, declared at the start of main: of each
/// mutex, the conjunction of its candidates (each guarded by its
/// variable, which Houdini decides).
/// The global pointer that \p address (of an access through a pointer)
/// is an offset of, if any.
static std::optional<irep_idt> pointer_root(const exprt &address)
{
  const exprt *e = &address;
  while(true)
  {
    if(e->id() == ID_typecast)
      e = &to_typecast_expr(*e).op();
    else if(
      e->id() == ID_address_of &&
      to_address_of_expr(*e).object().id() == ID_dereference)
    {
      e = &to_dereference_expr(to_address_of_expr(*e).object()).pointer();
    }
    else if(e->id() == ID_plus || e->id() == ID_minus)
    {
      const exprt *pointer = nullptr;
      for(const auto &op : e->operands())
      {
        if(op.type().id() == ID_pointer)
          pointer = &op;
      }
      if(
        pointer == nullptr ||
        (e->id() == ID_minus && pointer != &e->operands().front()))
      {
        return {};
      }
      e = pointer;
    }
    else
      break;
  }
  if(e->id() != ID_symbol)
    return {};
  return to_symbol_expr(*e).identifier();
}

void thread_modulart::find_atomic_pointees(const std::set<irep_idt> &shared)
{
  // by pointer: whether every access of the threads through it is in an
  // atomic section (of the threads' functions)
  std::map<irep_idt, bool> atomic_only;
  const auto &functions = goto_model.goto_functions.function_map;
  for(const auto &id : thread_functions)
  {
    const auto f = functions.find(id);
    if(f == functions.end())
      continue;
    for(const auto &instruction : f->second.body.instructions)
    {
      bool through_pointer = false;
      for(const auto &access : accesses(instruction, through_pointer))
      {
        if(!access.via_pointer || access.library || access.address.is_nil())
          continue;
        const auto root = pointer_root(access.address);
        if(!root.has_value() || !is_global(*root) || shared.count(*root) != 0)
          continue;
        const typet &type = ns.lookup(*root).type;
        if(type.id() != ID_pointer)
          continue;
        // (only to objects on the heap: a global variable has a lock
        // invariant of its own, if any)
        if(
          pointer_targets(ns.lookup(*root).symbol_expr()) !=
          std::set<irep_idt>{heap_target})
        {
          continue;
        }
        const typet &base = to_pointer_type(type).base_type();
        if(
          base.id() == ID_struct || base.id() == ID_struct_tag ||
          base.id() == ID_union || base.id() == ID_union_tag ||
          base.id() == ID_code || base.id() == ID_empty)
        {
          continue;
        }
        const auto held = held_at.find(instruction.location_number);
        const bool in_atomic =
          held != held_at.end() && held->second.count(atomic_mutex) != 0;
        auto entry = atomic_only.emplace(*root, in_atomic);
        entry.first->second = entry.first->second && in_atomic;
      }
    }
  }
  for(const auto &entry : atomic_only)
  {
    if(!entry.second)
      continue;
    atomic_pointees.insert(entry.first);
    log.status() << "--thread-modular-infer: the atomic sections protect *"
                 << ns.lookup(entry.first).base_name << messaget::eom;
  }
}

/// The havoc of the object that the global \p pointer points to.
static goto_programt::instructiont
havoc_pointee(const symbol_exprt &pointer, const source_locationt &location)
{
  codet havoc{ID_havoc_object};
  havoc.add_source_location() = location;
  havoc.add_to_operands(
    typecast_exprt::conditional_cast(pointer, pointer_type(empty_typet{})));
  return goto_programt::make_other(havoc, location);
}

void thread_modulart::declare_pointee_invariants(
  const source_locationt &location)
{
  if(atomic_pointees.empty())
    return;
  const typet void_pointer = pointer_type(empty_typet{});
  const code_typet inv_type{{}, c_bool_type()};
  const code_typet havoc_type{{}, empty_typet{}};
  const symbol_exprt declare = runtime_function(
    "lock_invariant",
    empty_typet{},
    {code_typet::parametert{void_pointer},
     code_typet::parametert{pointer_type(inv_type)},
     code_typet::parametert{void_pointer},
     code_typet::parametert{size_type()}},
    location);
  const symbol_exprt set_havoc = runtime_function(
    "lock_invariant_havoc",
    empty_typet{},
    {code_typet::parametert{void_pointer},
     code_typet::parametert{pointer_type(havoc_type)}},
    location);
  symbol_exprt invariant{
    CPROVER_PREFIX "thread_modular_invariant$atomic", inv_type};
  invariant.add_source_location() = location;
  exprt mutex = ns.lookup(atomic_mutex).symbol_expr();
  for(const auto &id : atomic_pointees)
  {
    const symbol_exprt pointer = ns.lookup(id).symbol_expr();
    const exprt as_void = typecast_exprt{pointer, void_pointer};
    // the object's start and size (from the pointer's value, which no
    // thread changes from here on)
    const exprt base = minus_exprt{
      typecast_exprt{pointer, pointer_type(char_type())},
      pointer_offset_exprt{as_void, signed_size_type()}};
    const exprt size = typecast_exprt::conditional_cast(
      object_size_exprt{as_void, size_type()}, size_type());
    // the havoc of the object
    const irep_idt havoc_id =
      CPROVER_PREFIX "thread_modular_havoc$*" + id2string(id);
    symbolt havoc_symbol{havoc_id, havoc_type, ID_C};
    havoc_symbol.base_name = havoc_id;
    havoc_symbol.pretty_name = havoc_id;
    havoc_symbol.location = location;
    goto_model.symbol_table.insert(havoc_symbol);
    goto_functiont &havoc = goto_model.goto_functions.function_map[havoc_id];
    havoc.body.clear();
    havoc.body.add(havoc_pointee(pointer, location));
    havoc.body.add(goto_programt::make_end_function(location));
    havoc.set_parameter_identifiers(havoc_type);
    havoc.body.update();
    symbol_exprt havoc_expr{havoc_id, havoc_type};
    havoc_expr.add_source_location() = location;
    // (if the pointer points to an object)
    auto skip =
      pointer_mutex_declarations.add(goto_programt::make_incomplete_goto(
        equal_exprt{as_void, null_pointer_exprt{to_pointer_type(void_pointer)}},
        location));
    pointer_mutex_declarations.add(goto_programt::make_function_call(
      code_function_callt{
        declare,
        {typecast_exprt{address_of_exprt{mutex}, void_pointer},
         address_of_exprt{invariant},
         typecast_exprt{base, void_pointer},
         size}},
      location));
    pointer_mutex_declarations.add(goto_programt::make_function_call(
      code_function_callt{
        set_havoc,
        {typecast_exprt{base, void_pointer}, address_of_exprt{havoc_expr}}},
      location));
    skip->complete_goto(
      pointer_mutex_declarations.add(goto_programt::make_skip(location)));
  }
}

void thread_modulart::declare_invariants()
{
  auto main = goto_model.goto_functions.function_map.find("main");
  if(
    main == goto_model.goto_functions.function_map.end() ||
    !main->second.body_available() ||
    (protected_by.empty() && atomic_pointees.empty()))
  {
    return;
  }
  goto_programt &body = main->second.body;
  const source_locationt location = body.instructions.front().source_location();
  const typet void_pointer = pointer_type(empty_typet{});
  const code_typet inv_type{{}, c_bool_type()};
  std::map<irep_idt, symbol_exprt> functions;
  for(const auto &entry : candidates)
  {
    const irep_idt &mutex = entry.first;
    const std::string name =
      mutex == atomic_mutex ? std::string{"atomic"} : key_name(mutex);
    const irep_idt id = CPROVER_PREFIX "thread_modular_invariant$" + name;
    exprt::operandst conjuncts;
    for(const auto &candidate : entry.second)
      conjuncts.push_back(
        or_exprt{not_exprt{candidate.on}, candidate.condition});
    symbolt symbol{id, inv_type, ID_C};
    symbol.base_name = id;
    symbol.pretty_name = id;
    symbol.location = location;
    goto_model.symbol_table.insert(symbol);
    goto_functiont &function = goto_model.goto_functions.function_map[id];
    function.body.clear();
    // (from the first pthread_create on)
    function.body.add(goto_programt::make_set_return_value(
      typecast_exprt{
        or_exprt{
          not_exprt{typecast_exprt{started_flag(), bool_typet{}}},
          conjunction(conjuncts)},
        c_bool_type()},
      location));
    function.body.add(goto_programt::make_end_function(location));
    function.set_parameter_identifiers(inv_type);
    function.body.update();
    symbol_exprt function_expr{id, inv_type};
    function_expr.add_source_location() = location;
    functions.emplace(mutex, function_expr);
  }
  const symbol_exprt declare = runtime_function(
    "lock_invariant",
    empty_typet{},
    {code_typet::parametert{void_pointer},
     code_typet::parametert{pointer_type(inv_type)},
     code_typet::parametert{void_pointer},
     code_typet::parametert{size_type()}},
    location);
  goto_programt declarations;
  // (of mutexes that global pointers point to: by mutex, made at the first
  // pthread_create)
  std::map<irep_idt, goto_programt> pointer_declarations;
  for(const auto &entry : protected_by)
  {
    goto_programt &dest = mutex_pointer(entry.second).has_value()
                            ? pointer_declarations[entry.second]
                            : declarations;
    exprt mutex = key_lvalue(entry.second);
    mutex.add_source_location() = location;
    exprt variable = key_lvalue(entry.first);
    variable.add_source_location() = location;
    const auto size = size_of_expr(variable.type(), ns);
    if(!size.has_value())
      continue;
    dest.add(goto_programt::make_function_call(
      code_function_callt{
        declare,
        {typecast_exprt{address_of_exprt{mutex}, void_pointer},
         address_of_exprt{functions.at(entry.second)},
         typecast_exprt{address_of_exprt{variable}, void_pointer},
         typecast_exprt::conditional_cast(*size, size_type())}},
      location));
    // the havoc of the variable, which keeps its two-state candidates (a
    // function of the variable's own, rather than the runtime's havoc of
    // the region: the writes of a loop's step, for its write set, and the
    // trace see the variable)
    // (of a field: those of the field)
    const auto two_state = monotonic.find(split_key(entry.first).first);
    std::vector<monotonict> candidates;
    if(two_state != monotonic.end())
    {
      for(const auto &candidate : two_state->second)
      {
        if(variable.id() == ID_symbol || candidate.leaf == variable)
          candidates.push_back(candidate);
      }
    }
    const code_typet havoc_type{{}, empty_typet{}};
    const irep_idt havoc_id =
      CPROVER_PREFIX "thread_modular_havoc$" + id2string(entry.first);
    symbolt havoc_symbol{havoc_id, havoc_type, ID_C};
    havoc_symbol.base_name = havoc_id;
    havoc_symbol.pretty_name = havoc_id;
    havoc_symbol.location = location;
    goto_model.symbol_table.insert(havoc_symbol);
    goto_functiont &havoc = goto_model.goto_functions.function_map[havoc_id];
    havoc.body.clear();
    std::vector<symbol_exprt> old;
    for(const auto &candidate : candidates)
    {
      const symbolt &o = get_fresh_aux_symbol(
        candidate.leaf.type(),
        id2string(havoc_id),
        "old",
        location,
        ID_C,
        goto_model.symbol_table);
      old.push_back(o.symbol_expr());
      havoc.body.add(goto_programt::make_decl(o.symbol_expr(), location));
      havoc.body.add(goto_programt::make_assignment(
        o.symbol_expr(), candidate.leaf, location));
    }
    // (the guards of guarded candidates get the values that the other
    // threads may have given them too, keeping their own candidates)
    std::map<exprt, symbol_exprt> old_guards;
    for(const auto &candidate : candidates)
    {
      if(candidate.guard.is_nil() || old_guards.count(candidate.guard) != 0)
        continue;
      const symbolt &o = get_fresh_aux_symbol(
        candidate.guard.type(),
        id2string(havoc_id),
        "old_guard",
        location,
        ID_C,
        goto_model.symbol_table);
      old_guards.emplace(candidate.guard, o.symbol_expr());
      havoc.body.add(goto_programt::make_decl(o.symbol_expr(), location));
      havoc.body.add(goto_programt::make_assignment(
        o.symbol_expr(), candidate.guard, location));
      // (not while the thread holds the mutex of the guard: then no other
      // thread changes it)
      goto_programt refresh;
      refresh.add(goto_programt::make_assignment(
        candidate.guard,
        side_effect_expr_nondett{candidate.guard.type(), location},
        location));
      const irep_idt &guard_id = to_symbol_expr(candidate.guard).identifier();
      const auto guard_candidates = monotonic.find(guard_id);
      for(const auto &g : guard_candidates->second)
      {
        if(g.leaf != candidate.guard || g.guard.is_not_nil())
          continue;
        refresh.add(goto_programt::make_assumption(
          or_exprt{not_exprt{g.on}, g.condition(g.leaf, o.symbol_expr())},
          location));
      }
      // (nor while it holds the guard, an emulated lock that it owns)
      // (thread_modular_kept: not while it acquires the mutex, when other
      // threads may have changed the guard)
      std::vector<std::pair<exprt, irep_idt>> keepers;
      const auto guard_mutex = protected_by.find(guard_id);
      if(guard_mutex != protected_by.end())
      {
        keepers.emplace_back(
          key_lvalue(guard_mutex->second), "thread_modular_kept");
      }
      if(owned_locks.count(guard_id) != 0)
        keepers.emplace_back(candidate.guard, "thread_modular_holds");
      if(!keepers.empty())
      {
        const auto skip_target =
          refresh.add(goto_programt::make_skip(location));
        for(const auto &keeper : keepers)
        {
          const symbolt &holds = get_fresh_aux_symbol(
            c_bool_type(),
            id2string(havoc_id),
            "guard_held",
            location,
            ID_C,
            goto_model.symbol_table);
          havoc.body.add(
            goto_programt::make_decl(holds.symbol_expr(), location));
          havoc.body.add(goto_programt::make_function_call(
            code_function_callt{
              holds.symbol_expr(),
              runtime_function(
                id2string(keeper.second),
                c_bool_type(),
                {code_typet::parametert{pointer_type(empty_typet{})}},
                location),
              {typecast_exprt{
                address_of_exprt{keeper.first}, pointer_type(empty_typet{})}}},
            location));
          refresh.insert_before(
            refresh.instructions.begin(),
            goto_programt::make_goto(
              skip_target,
              typecast_exprt{holds.symbol_expr(), bool_typet{}},
              location));
          refresh.add(goto_programt::make_dead(holds.symbol_expr(), location));
        }
      }
      havoc.body.destructive_append(refresh);
    }
    havoc.body.add(goto_programt::make_assignment(
      variable, side_effect_expr_nondett{variable.type(), location}, location));
    // (an array's element candidates: at an arbitrary index, the witness
    // that the releases assert them at)
    // (the element candidates: at the mutex's witness, which the first of
    // its havocs chooses, and each after the havoc of its last array)
    const auto elements = element_candidates.find(entry.second);
    if(elements != element_candidates.end())
    {
      symbol_exprt k = element_witness(entry.second);
      k.add_source_location() = location;
      goto_programt assumptions;
      if(witness_key[entry.second] == entry.first)
      {
        assumptions.add(goto_programt::make_assignment(
          k, side_effect_expr_nondett{k.type(), location}, location));
      }
      for(const auto &candidate : elements->second)
      {
        if(candidate.last_key != entry.first)
          continue;
        assumptions.add(goto_programt::make_assumption(
          disjunction(
            {not_exprt{candidate.on},
             not_exprt{within_array(candidate.arrays.front(), k)},
             element_condition(candidate, k, location)}),
          location));
      }
      // (not for a read without the mutex, see
      // __CPROVER_thread_modular_check: a thread that holds it may have
      // broken them)
      if(!assumptions.instructions.empty())
      {
        auto skip = havoc.body.add(goto_programt::make_incomplete_goto(
          typecast_exprt{racy_read_flag(location), bool_typet{}}, location));
        havoc.body.destructive_append(assumptions);
        skip->complete_goto(havoc.body.add(goto_programt::make_skip(location)));
      }
    }
    for(std::size_t k = 0; k < old.size(); ++k)
    {
      const auto &candidate = candidates[k];
      if(candidate.guard.is_not_nil())
      {
        // (if y is c now, it was c all the while: x kept the order)
        const symbol_exprt &old_guard = old_guards.at(candidate.guard);
        // (once y is c, it stays c: if y was c, it was c all the while)
        const bool once = candidate.guard_relation == ID_equal;
        const exprt &first = once ? exprt{old_guard} : candidate.guard;
        const exprt &second = once ? candidate.guard : exprt{old_guard};
        havoc.body.add(goto_programt::make_assumption(
          disjunction(
            {not_exprt{candidate.on},
             not_exprt{candidate.guard_on},
             notequal_exprt{first, candidate.guard_value},
             and_exprt{
               equal_exprt{second, candidate.guard_value},
               candidate.unguarded(candidate.leaf, old[k])}}),
          location));
        continue;
      }
      havoc.body.add(goto_programt::make_assumption(
        or_exprt{
          not_exprt{candidate.on}, candidate.condition(candidate.leaf, old[k])},
        location));
    }
    for(const auto &o : old_guards)
      havoc.body.add(goto_programt::make_dead(o.second, location));
    for(const auto &o : old)
      havoc.body.add(goto_programt::make_dead(o, location));
    const auto end = havoc.body.add(goto_programt::make_end_function(location));
    // (the variable of an emulated lock that the thread holds: it keeps
    // its value)
    if(owned_locks.count(entry.first) != 0)
    {
      const symbolt &holds = get_fresh_aux_symbol(
        c_bool_type(),
        id2string(havoc_id),
        "held",
        location,
        ID_C,
        goto_model.symbol_table);
      goto_programt guard;
      guard.add(goto_programt::make_decl(holds.symbol_expr(), location));
      guard.add(goto_programt::make_function_call(
        code_function_callt{
          holds.symbol_expr(),
          runtime_function(
            "thread_modular_holds",
            c_bool_type(),
            {code_typet::parametert{pointer_type(empty_typet{})}},
            location),
          {typecast_exprt{
            address_of_exprt{variable}, pointer_type(empty_typet{})}}},
        location));
      guard.add(goto_programt::make_goto(
        end, typecast_exprt{holds.symbol_expr(), bool_typet{}}, location));
      havoc.body.destructive_insert(havoc.body.instructions.begin(), guard);
    }
    // (a progress counter: only its thread changes it, and not after
    // pthread_join gave the thread back)
    if(const countert *counter = counter_of(entry.first))
    {
      havoc.body.insert_before(
        havoc.body.instructions.begin(),
        goto_programt::make_goto(
          end,
          or_exprt{
            typecast_exprt{progress_ghost("is", counter->owner), bool_typet{}},
            typecast_exprt{
              progress_ghost("joined", counter->owner), bool_typet{}}},
          location));
    }
    havoc.set_parameter_identifiers(havoc_type);
    havoc.body.update();
    symbol_exprt havoc_expr{havoc_id, havoc_type};
    havoc_expr.add_source_location() = location;
    dest.add(goto_programt::make_function_call(
      code_function_callt{
        runtime_function(
          "lock_invariant_havoc",
          empty_typet{},
          {code_typet::parametert{void_pointer},
           code_typet::parametert{pointer_type(havoc_type)}},
          location),
        {typecast_exprt{address_of_exprt{variable}, void_pointer},
         address_of_exprt{havoc_expr}}},
      location));
  }
  mark_ghost(declarations);
  body.insert_before_swap(body.instructions.begin(), declarations);
  // (the mutex that a pointer points to: if any, once, and none of the
  // other lock invariants' mutexes, which the static dispatch of the
  // acquisitions keeps apart)
  pointer_mutex_declarations.clear();
  if(pointer_declarations.empty() && atomic_pointees.empty())
    return;
  const auto end =
    pointer_mutex_declarations.add(goto_programt::make_incomplete_goto(
      typecast_exprt{started_flag(), bool_typet{}}, location));
  declare_pointee_invariants(location);
  for(auto &entry : pointer_declarations)
  {
    const exprt pointer =
      typecast_exprt{address_of_exprt{key_lvalue(entry.first)}, void_pointer};
    const auto skip =
      pointer_mutex_declarations.add(goto_programt::make_incomplete_goto(
        equal_exprt{pointer, null_pointer_exprt{to_pointer_type(void_pointer)}},
        location));
    exprt::operandst distinct;
    for(const auto &other : functions)
    {
      if(other.first == entry.first)
        continue;
      distinct.push_back(notequal_exprt{
        pointer,
        typecast_exprt{
          address_of_exprt{key_lvalue(other.first)}, void_pointer}});
    }
    if(!distinct.empty())
    {
      source_locationt property = location;
      property.set_property_class("lock-invariant");
      property.set_comment(
        "the mutex " + key_name(entry.first) +
        " is none of the other lock invariants' mutexes");
      pointer_mutex_declarations.add(
        goto_programt::make_assertion(conjunction(distinct), property));
    }
    pointer_mutex_declarations.destructive_append(entry.second);
    skip->complete_goto(
      pointer_mutex_declarations.add(goto_programt::make_skip(location)));
  }
  end->complete_goto(
    pointer_mutex_declarations.add(goto_programt::make_skip(location)));
}

/// Before each write of a variable with two-state candidates: the
/// candidates hold for the old and the new value, while other threads may
/// run (before, no other thread has seen the old value).
void thread_modulart::assert_monotonic(
  const irep_idt &function_id,
  goto_programt &body)
{
  if(monotonic.empty())
    return;
  for(auto it = body.instructions.begin(); it != body.instructions.end(); ++it)
  {
    if(!it->is_assign())
      continue;
    // the variables written: the lhs's, or, for a write *p = e, each
    // variable that p may point to (if p points to it)
    struct writtent
    {
      const std::vector<monotonict> *candidates;
      exprt lhs;
      exprt guard;
    };
    std::vector<writtent> written;
    const exprt &assigned = it->assign_lhs();
    const exprt *root = &assigned;
    while(root->id() == ID_member)
      root = &to_member_expr(*root).struct_op();
    if(root->id() == ID_symbol)
    {
      const auto found = monotonic.find(to_symbol_expr(*root).identifier());
      if(found != monotonic.end())
        written.push_back({&found->second, assigned, true_exprt{}});
    }
    else if(assigned.id() == ID_dereference)
    {
      const exprt &pointer = to_dereference_expr(assigned).pointer();
      for(const auto &target : pointer_targets(pointer))
      {
        const auto found = monotonic.find(target);
        if(found == monotonic.end())
          continue;
        const symbol_exprt variable = ns.lookup(target).symbol_expr();
        if(variable.type() != assigned.type())
          continue;
        written.push_back(
          {&found->second,
           variable,
           equal_exprt{
             typecast_exprt::conditional_cast(
               pointer, pointer_type(variable.type())),
             address_of_exprt{variable}}});
      }
    }
    if(written.empty())
      continue;
    const source_locationt location = it->source_location();
    goto_programt before;
    std::optional<symbol_exprt> alone;
    for(const auto &w : written)
      for(const auto &candidate : *w.candidates)
      {
        const exprt &lhs = w.lhs;
        // (a write of the whole struct, or of the field)
        exprt old_value, new_value;
        if(candidate.leaf == lhs)
        {
          old_value = lhs;
          new_value = it->assign_rhs();
        }
        else if(
          lhs.id() == ID_symbol && candidate.leaf.id() == ID_member &&
          to_member_expr(candidate.leaf).struct_op() == lhs)
        {
          old_value = candidate.leaf;
          new_value = member_exprt{
            it->assign_rhs(),
            to_member_expr(candidate.leaf).get_component_name(),
            candidate.leaf.type()};
        }
        else
          continue;
        if(!alone.has_value())
        {
          const symbolt &a = get_fresh_aux_symbol(
            c_bool_type(),
            id2string(function_id),
            "no_other_thread",
            location,
            ID_C,
            goto_model.symbol_table);
          alone = a.symbol_expr();
          before.add(goto_programt::make_decl(*alone, location));
          before.add(goto_programt::make_function_call(
            code_function_callt{
              *alone,
              runtime_function(
                "thread_modular_untracked", c_bool_type(), {}, location),
              {}},
            location));
        }
        source_locationt property = location;
        property.set_property_class("candidate");
        property.set_comment("candidate invariant: " + candidate.text);
        before.add(goto_programt::make_assertion(
          disjunction(
            {not_exprt{candidate.on},
             typecast_exprt{*alone, bool_typet{}},
             not_exprt{w.guard},
             candidate.condition(new_value, old_value)}),
          property));
      }
    if(alone.has_value())
      before.add(goto_programt::make_dead(*alone, location));
    const std::size_t n = before.instructions.size();
    if(n == 0)
      continue;
    mark_ghost(before);
    body.insert_before_swap(it, before);
    std::advance(it, n);
  }
}

void thread_modulart::add_implicit_atomic_sections()
{
  auto &functions = goto_model.goto_functions.function_map;
  // the functions that atomic sections call, and the variables that
  // atomic sections access
  std::set<irep_idt> in_atomic;
  std::set<irep_idt> atomic_variables;
  std::vector<irep_idt> work;
  for(const auto &f : functions)
  {
    if(!is_program_function(f.first))
      continue;
    int depth = 0;
    for(const auto &instruction : f.second.body.instructions)
    {
      if(instruction.is_atomic_begin())
        ++depth;
      else if(instruction.is_atomic_end())
        --depth;
      else if(depth > 0)
      {
        bool through_pointer = false;
        for(const auto &access : accesses(instruction, through_pointer))
          atomic_variables.insert(access.variable);
        const irep_idt callee = called_function(instruction);
        if(!callee.empty() && in_atomic.insert(callee).second)
          work.push_back(callee);
      }
    }
  }
  while(!work.empty())
  {
    const irep_idt id = work.back();
    work.pop_back();
    const auto f = functions.find(id);
    if(f == functions.end())
      continue;
    for(const auto &instruction : f->second.body.instructions)
    {
      bool through_pointer = false;
      for(const auto &access : accesses(instruction, through_pointer))
        atomic_variables.insert(access.variable);
      const irep_idt callee = called_function(instruction);
      if(!callee.empty() && in_atomic.insert(callee).second)
        work.push_back(callee);
    }
  }
  std::size_t count = 0;
  for(auto &f : functions)
  {
    if(
      !is_program_function(f.first) || !f.second.body_available() ||
      in_atomic.count(f.first) != 0 || emulated_locks.count(f.first) != 0)
    {
      continue;
    }
    goto_programt &body = f.second.body;
    int depth = 0;
    for(auto it = body.instructions.begin(); it != body.instructions.end();
        ++it)
    {
      if(it->is_atomic_begin())
      {
        ++depth;
        continue;
      }
      if(it->is_atomic_end())
      {
        --depth;
        continue;
      }
      if(
        depth != 0 || !(it->is_assign() || it->is_assert() || it->is_assume() ||
                        it->is_goto()))
      {
        continue;
      }
      if(
        (it->is_goto() && it->condition().is_constant()) ||
        before_threads.count(it->location_number) != 0)
      {
        continue;
      }
      bool through_pointer = false;
      const auto found = accesses(*it, through_pointer);
      if(through_pointer || found.size() != 1)
        continue;
      const accesst &access = found.front();
      if(
        access.via_pointer || !is_global(access.variable) ||
        atomic_variables.count(access.variable) == 0 ||
        (thread_writes.count(access.variable) == 0 &&
         thread_reads.count(access.variable) == 0))
      {
        continue;
      }
      const source_locationt location = it->source_location();
      if(it->is_goto())
      {
        // (the condition, read atomically, then the jump)
        const symbolt &value = get_fresh_aux_symbol(
          bool_typet{},
          id2string(f.first),
          "atomic_condition",
          location,
          ID_C,
          goto_model.symbol_table);
        goto_programt read;
        read.add(goto_programt::make_decl(value.symbol_expr(), location));
        read.add(goto_programt::make_atomic_begin(location));
        read.add(goto_programt::make_assignment(
          value.symbol_expr(), it->condition(), location));
        read.add(goto_programt::make_atomic_end(location));
        it->condition_nonconst() = value.symbol_expr();
        const std::size_t n = read.instructions.size();
        body.insert_before_swap(it, read);
        std::advance(it, n);
      }
      else
      {
        goto_programt begin;
        begin.add(goto_programt::make_atomic_begin(location));
        body.insert_before_swap(it, begin);
        ++it;
        it = body.insert_after(it, goto_programt::make_atomic_end(location));
      }
      ++count;
    }
  }
  if(count != 0)
  {
    log.status() << "--thread-modular-infer: " << count
                 << " single accesses of variables that atomic sections "
                    "access are atomic"
                 << messaget::eom;
  }
}

void thread_modulart::find_dead_functions()
{
  const auto &functions = goto_model.goto_functions.function_map;
  dead_functions.clear();
  const irep_idt entry = goto_functionst::entry_point();
  if(functions.count(entry) == 0)
    return;
  std::set<irep_idt> live{entry};
  std::vector<irep_idt> work{entry};
  auto mention = [&](const exprt &e)
  {
    e.visit_pre(
      [&](const exprt &sub)
      {
        if(
          sub.id() == ID_symbol && sub.type().id() == ID_code &&
          live.insert(to_symbol_expr(sub).identifier()).second)
        {
          work.push_back(to_symbol_expr(sub).identifier());
        }
      });
  };
  for(const auto &symbol : goto_model.symbol_table.symbols)
  {
    if(symbol.second.type.id() != ID_code)
      mention(symbol.second.value);
  }
  while(!work.empty())
  {
    const irep_idt id = work.back();
    work.pop_back();
    const auto f = functions.find(id);
    if(f == functions.end())
      continue;
    for(const auto &instruction : f->second.body.instructions)
    {
      // (apply leaves out the called function)
      instruction.apply(mention);
      if(instruction.is_function_call())
        mention(instruction.call_function());
    }
  }
  for(const auto &f : functions)
  {
    if(live.count(f.first) != 0)
      continue;
    dead_functions.insert(f.first);
    if(is_program_function(f.first))
    {
      log.debug() << "--thread-modular: " << f.first << " cannot run"
                  << messaget::eom;
    }
  }
}

void thread_modulart::find_owned_locks()
{
  const auto &functions = goto_model.goto_functions.function_map;
  // (the variables that only the acquisitions and releases write)
  for(const auto &lock : emulated_locks)
    owned_locks.insert(lock.second.second);
  for(const auto &f : functions)
  {
    if(
      !is_program_function(f.first) || emulated_locks.count(f.first) != 0 ||
      !is_live(f.first))
    {
      continue;
    }
    for(const auto &instruction : f.second.body.instructions)
    {
      bool through_pointer = false;
      for(const auto &access : accesses(instruction, through_pointer))
      {
        if(access.write && owned_locks.erase(access.variable) != 0)
        {
          log.debug() << "--thread-modular: " << f.first << " writes "
                      << key_name(access.variable)
                      << ", whose lock is not owned" << messaget::eom;
        }
      }
    }
  }
}

void thread_modulart::sequentialise_create_join()
{
  auto &functions = goto_model.goto_functions.function_map;
  // (the program's thread-local variables would differ in the thread)
  for(const auto &entry : goto_model.symbol_table.symbols)
  {
    const symbolt &symbol = entry.second;
    if(
      symbol.is_thread_local && symbol.is_static_lifetime && !symbol.is_type &&
      symbol.type.id() != ID_code &&
      !has_prefix(id2string(symbol.name), CPROVER_PREFIX))
    {
      return;
    }
  }
  auto reach = [&](const irep_idt &root)
  {
    std::set<irep_idt> seen{root};
    std::vector<irep_idt> work{root};
    while(!work.empty())
    {
      const irep_idt id = work.back();
      work.pop_back();
      const auto f = functions.find(id);
      if(f == functions.end())
        continue;
      for(const auto &instruction : f->second.body.instructions)
      {
        if(!instruction.is_function_call())
          continue;
        const irep_idt callee = called_function(instruction);
        if(callee.empty())
          seen.insert(irep_idt{}); // (an indirect call)
        else if(seen.insert(callee).second)
          work.push_back(callee);
      }
    }
    return seen;
  };
  auto strip = [](const exprt &e) -> const exprt &
  {
    const exprt *p = &e;
    while(p->id() == ID_typecast)
      p = &to_typecast_expr(*p).op();
    return *p;
  };
  std::size_t count = 0;
  for(auto &f : functions)
  {
    if(!is_program_function(f.first) || !f.second.body_available())
      continue;
    goto_programt &body = f.second.body;
    for(auto it = body.instructions.begin(); it != body.instructions.end();
        ++it)
    {
      if(
        called_function(*it) != "pthread_create" ||
        it->call_arguments().size() != 4)
      {
        continue;
      }
      const exprt::operandst args = it->call_arguments();
      const irep_idt start = start_routine(args[2]);
      const exprt &handle = strip(args[0]);
      if(
        start.empty() || handle.id() != ID_address_of ||
        to_address_of_expr(handle).object().id() != ID_symbol)
      {
        continue;
      }
      const symbol_exprt &h =
        to_symbol_expr(to_address_of_expr(handle).object());
      // the next instruction: pthread_join(h, ret)
      auto join = std::next(it);
      while(join != body.instructions.end() &&
            (join->is_skip() || join->is_location()))
      {
        ++join;
      }
      if(
        join == body.instructions.end() ||
        called_function(*join) != "pthread_join" ||
        join->call_arguments().size() != 2 ||
        strip(join->call_arguments()[0]) != h || join->is_target())
      {
        continue;
      }
      const auto reached = reach(start);
      if(
        reached.count(irep_idt{}) != 0 || reached.count("pthread_exit") != 0 ||
        reached.count(f.first) != 0)
      {
        continue;
      }
      const source_locationt location = it->source_location();
      const symbol_exprt function = ns.lookup(start).symbol_expr();
      const code_typet &type = to_code_type(function.type());
      // the creation: the handle, the result 0, and the call
      goto_programt call;
      call.add(goto_programt::make_assignment(
        h, side_effect_expr_nondett{h.type(), location}, location));
      if(it->call_lhs().is_not_nil())
      {
        call.add(goto_programt::make_assignment(
          it->call_lhs(), from_integer(0, it->call_lhs().type()), location));
      }
      exprt::operandst call_args;
      if(type.parameters().size() == 1)
      {
        call_args.push_back(typecast_exprt::conditional_cast(
          args[3], type.parameters()[0].type()));
      }
      exprt result = nil_exprt{};
      if(type.return_type().id() != ID_empty)
      {
        result = get_fresh_aux_symbol(
                   type.return_type(),
                   id2string(f.first),
                   "thread_result",
                   location,
                   ID_C,
                   goto_model.symbol_table)
                   .symbol_expr();
        call.add(goto_programt::make_decl(to_symbol_expr(result), location));
      }
      call.add(goto_programt::make_function_call(
        code_function_callt{result, function, call_args}, location));
      // the join: *ret = the result (if ret is not null), and 0
      goto_programt after;
      const exprt &ret = join->call_arguments()[1];
      if(
        result.is_not_nil() && ret.type().id() == ID_pointer &&
        !strip(ret).is_zero())
      {
        auto skip = after.add(goto_programt::make_incomplete_goto(
          equal_exprt{ret, null_pointer_exprt{to_pointer_type(ret.type())}},
          location));
        after.add(goto_programt::make_assignment(
          dereference_exprt{ret},
          typecast_exprt::conditional_cast(
            result, to_pointer_type(ret.type()).base_type()),
          location));
        skip->complete_goto(after.add(goto_programt::make_skip(location)));
      }
      if(join->call_lhs().is_not_nil())
      {
        after.add(goto_programt::make_assignment(
          join->call_lhs(),
          from_integer(0, join->call_lhs().type()),
          location));
      }
      if(after.instructions.empty())
        after.add(goto_programt::make_skip(location));
      // (in place of the join, then of the creation)
      const std::size_t n_after = after.instructions.size();
      body.insert_before_swap(join, after);
      body.instructions.erase(std::next(join, n_after));
      const std::size_t n_call = call.instructions.size();
      body.insert_before_swap(it, call);
      body.instructions.erase(std::next(it, n_call));
      ++count;
    }
    body.update();
  }
  if(count != 0)
  {
    log.status() << "--thread-modular: " << count
                 << " threads that their creators join right away run as "
                    "calls"
                 << messaget::eom;
  }
}

static std::optional<mp_integer>
constant_step(const exprt &lhs, const exprt &rhs);

void thread_modulart::own_counted_parts()
{
  auto &functions = goto_model.goto_functions.function_map;
  auto strip = [](const exprt &e) -> const exprt &
  {
    const exprt *p = &e;
    while(p->id() == ID_typecast)
      p = &to_typecast_expr(*p).op();
    return *p;
  };
  // the takes: L = next; ...; next = next + k, with next's mutex held (the
  // atomic sections' too), L a local variable, or what a parameter points
  // to (an atomic function that gives its caller the index: *p = next;
  // next = next + k)
  struct taket
  {
    irep_idt function;
    goto_programt::targett increment;
    exprt taken;
    mp_integer step;
    irep_idt counter;
  };
  std::vector<taket> takes;
  std::map<irep_idt, std::size_t> writes;
  for(auto &f : functions)
  {
    if(!is_program_function(f.first) || !f.second.body_available())
      continue;
    goto_programt &body = f.second.body;
    for(auto it = body.instructions.begin(); it != body.instructions.end();
        ++it)
    {
      if(!it->is_assign())
        continue;
      const exprt &taken = it->assign_lhs();
      if(taken.id() == ID_symbol)
      {
        const irep_idt &lhs = to_symbol_expr(taken).identifier();
        if(is_global(lhs))
        {
          ++writes[lhs];
          continue;
        }
      }
      else if(
        taken.id() != ID_dereference ||
        to_dereference_expr(taken).pointer().id() != ID_symbol ||
        !ns.lookup(
             to_symbol_expr(to_dereference_expr(taken).pointer()).identifier())
           .is_parameter)
      {
        continue;
      }
      else
      {
        // (a parameter that points to no shared variable)
        bool local = true;
        for(const auto &target :
            pointer_targets(to_dereference_expr(taken).pointer()))
        {
          local = local && target == local_target;
        }
        if(!local)
          continue;
      }
      const exprt &rhs = strip(it->assign_rhs());
      if(rhs.id() != ID_symbol)
        continue;
      const irep_idt &next = to_symbol_expr(rhs).identifier();
      const auto mutex = protected_by.find(next);
      if(!is_global(next) || mutex == protected_by.end())
        continue;
      // (the increment, in the same critical section)
      for(auto inc = std::next(it); inc != body.instructions.end(); ++inc)
      {
        const auto held = held_at.find(inc->location_number);
        if(held == held_at.end() || held->second.count(mutex->second) == 0)
          break;
        if(
          !inc->is_assign() || inc->assign_lhs().id() != ID_symbol ||
          to_symbol_expr(inc->assign_lhs()).identifier() != next)
        {
          continue;
        }
        const auto step = constant_step(inc->assign_lhs(), inc->assign_rhs());
        if(step.has_value() && *step > 0)
        {
          takes.push_back({f.first, inc, it->assign_lhs(), *step, next});
        }
        break;
      }
    }
  }
  // (a single counter, written only by its take)
  if(takes.size() != 1 || writes[takes.front().counter] != 1)
    return;
  const taket &take = takes.front();
  if(take.step > 16)
    return;
  // the arrays that threads share and no mutex protects
  std::vector<symbol_exprt> arrays;
  for(const auto &id : thread_writes)
  {
    const symbolt *symbol = goto_model.symbol_table.lookup(id);
    if(
      symbol == nullptr || !is_global(id) || symbol->type.id() != ID_array ||
      protected_by.count(id) != 0 ||
      !to_array_type(symbol->type).size().is_constant())
    {
      continue;
    }
    arrays.push_back(symbol->symbol_expr());
  }
  if(arrays.empty())
    return;
  for(const auto &array : arrays)
    counted_arrays.insert(array.get_identifier());
  const source_locationt location = take.increment->source_location();
  const typet void_pointer = pointer_type(empty_typet{});
  const symbol_exprt own = runtime_function(
    "thread_modular_own_region",
    empty_typet{},
    {code_typet::parametert{void_pointer}},
    location);
  goto_programt marks;
  for(const auto &array : arrays)
  {
    const exprt &size = to_array_type(array.type()).size();
    for(mp_integer c = 0; c < take.step; ++c)
    {
      const exprt index = plus_exprt{
        typecast_exprt::conditional_cast(take.taken, size.type()),
        from_integer(c, size.type())};
      // (within the array)
      auto skip = marks.add(goto_programt::make_incomplete_goto(
        or_exprt{
          binary_relation_exprt{
            typecast_exprt::conditional_cast(
              take.taken, signed_long_int_type()),
            ID_lt,
            from_integer(-c, signed_long_int_type())},
          binary_relation_exprt{index, ID_ge, size}},
        location));
      marks.add(goto_programt::make_function_call(
        code_function_callt{
          own,
          {typecast_exprt{
            address_of_exprt{index_exprt{array, index}}, void_pointer}}},
        location));
      skip->complete_goto(marks.add(goto_programt::make_skip(location)));
    }
  }
  goto_programt &body = functions.at(take.function).body;
  mark_ghost(marks);
  body.destructive_insert(std::next(take.increment), marks);
  body.update();
  log.status() << "--thread-modular-infer: "
               << ns.lookup(take.counter).base_name << " hands out parts of "
               << take.step << " elements of " << arrays.size()
               << " arrays that no mutex protects" << messaget::eom;
}

void thread_modulart::specialise_pointer_locks()
{
  auto &functions = goto_model.goto_functions.function_map;
  // the atomic functions of at most two steps with one pointer parameter,
  // which they only dereference
  std::map<irep_idt, std::pair<std::size_t, symbol_exprt>> parameter_of;
  for(const auto &f : functions)
  {
    if(!is_program_function(f.first) || !f.second.body_available())
      continue;
    const auto &parameters = f.second.parameter_identifiers;
    std::optional<std::pair<std::size_t, symbol_exprt>> pointer;
    std::size_t pointers = 0;
    for(std::size_t i = 0; i < parameters.size(); ++i)
    {
      const symbolt *p = goto_model.symbol_table.lookup(parameters[i]);
      if(p != nullptr && p->type.id() == ID_pointer)
      {
        pointer = std::make_pair(i, p->symbol_expr());
        ++pointers;
      }
    }
    if(pointers != 1)
      continue;
    std::vector<const goto_programt::instructiont *> steps;
    for(const auto &instruction : f.second.body.instructions)
    {
      if(
        !instruction.is_decl() && !instruction.is_dead() &&
        !instruction.is_skip() && !instruction.is_location() &&
        !instruction.is_end_function())
      {
        steps.push_back(&instruction);
      }
    }
    if(
      steps.size() < 3 || steps.size() > 4 ||
      !steps.front()->is_atomic_begin() || !steps.back()->is_atomic_end())
    {
      continue;
    }
    // (the parameter only under dereferences)
    std::size_t uses = 0, dereferences = 0;
    const symbol_exprt &parameter = pointer->second;
    for(const auto &instruction : f.second.body.instructions)
    {
      auto count = [&](const exprt &e)
      {
        e.visit_pre(
          [&](const exprt &x)
          {
            if(
              x.id() == ID_symbol &&
              to_symbol_expr(x).identifier() == parameter.identifier())
            {
              ++uses;
            }
            else if(
              x.id() == ID_dereference &&
              to_dereference_expr(x).pointer().id() == ID_symbol &&
              to_symbol_expr(to_dereference_expr(x).pointer()).identifier() ==
                parameter.identifier())
            {
              ++dereferences;
            }
          });
      };
      for(const auto &op : instruction.code().operands())
        count(op);
      if(instruction.has_condition())
        count(instruction.condition());
    }
    if(uses != dereferences)
      continue;
    parameter_of.emplace(f.first, *pointer);
  }
  if(parameter_of.empty())
    return;
  // the calls that pass &g
  std::vector<std::pair<irep_idt, irep_idt>> copies;
  for(auto &f : functions)
  {
    if(!is_program_function(f.first) || !f.second.body_available())
      continue;
    for(auto &instruction : f.second.body.instructions)
    {
      const auto p = parameter_of.find(called_function(instruction));
      if(
        p == parameter_of.end() ||
        instruction.call_arguments().size() <= p->second.first)
      {
        continue;
      }
      const exprt *argument = &instruction.call_arguments()[p->second.first];
      while(argument->id() == ID_typecast)
        argument = &to_typecast_expr(*argument).op();
      if(
        argument->id() != ID_address_of ||
        to_address_of_expr(*argument).object().id() != ID_symbol)
      {
        continue;
      }
      const symbol_exprt &g =
        to_symbol_expr(to_address_of_expr(*argument).object());
      if(
        !is_global(g.identifier()) ||
        g.type() != to_pointer_type(p->second.second.type()).base_type())
      {
        continue;
      }
      const irep_idt copy = id2string(p->first) + "$" +
                            id2string(ns.lookup(g.identifier()).base_name);
      if(!goto_model.symbol_table.has_symbol(copy))
        copies.emplace_back(p->first, g.identifier());
      symbolt symbol = ns.lookup(p->first);
      symbol.name = copy;
      symbol.base_name = copy;
      symbol.pretty_name = copy;
      goto_model.symbol_table.insert(symbol);
      symbol_exprt function{copy, symbol.type};
      function.add_source_location() = instruction.source_location();
      instruction.call_function() = function;
    }
  }
  for(const auto &c : copies)
  {
    const irep_idt copy =
      id2string(c.first) + "$" + id2string(ns.lookup(c.second).base_name);
    goto_functiont &function = functions[copy];
    function.copy_from(functions.at(c.first));
    const symbol_exprt &parameter = parameter_of.at(c.first).second;
    const symbol_exprt g = ns.lookup(c.second).symbol_expr();
    const dereference_exprt pointee{parameter};
    for(auto &instruction : function.body.instructions)
    {
      instruction.transform(
        [&pointee, &g](exprt e) -> std::optional<exprt>
        {
          if(replace_expr(pointee, g, e))
            return {};
          return e;
        });
    }
    function.body.update();
    log.debug() << "--thread-modular: " << copy << " is " << c.first << " of "
                << ns.lookup(c.second).base_name << messaget::eom;
  }
}

namespace
{
/// An increment `v = e + 1` of a global variable v (e is v, or a variable
/// that the same atomic section assigned v before).
struct ticket_incrementt
{
  irep_idt function;
  goto_programt::targett at;
  /// v's value before the increment.
  exprt old;
  /// In an atomic section, which then begins at section.
  bool atomic = false;
  goto_programt::targett section;
  /// The atomic section stores v before the increment (a take), into
  /// fetch.
  bool fetched = false;
  exprt fetch = nil_exprt{};
  /// No jump and no jump target from section to the increment.
  bool straight = false;
};

/// A jump out of a loop that is taken when s == x.
struct ticket_waitt
{
  irep_idt function;
  goto_programt::targett exit;
  exprt x;
  /// In an atomic section (then the jump's target is its end).
  bool atomic = false;
};

/// The target of \p exit, past skips.
goto_programt::targett wait_target(goto_programt::targett exit)
{
  auto target = exit->get_target();
  while(target->is_skip() || target->is_location())
    ++target;
  return target;
}

/// Whether only the jumps \p exits reach \p target in \p body (no other
/// jump, and no fall-through).
bool reached_only_by(
  const goto_programt &body,
  goto_programt::const_targett target,
  const std::set<goto_programt::const_targett, goto_programt::target_less_than>
    &exits,
  const namespacet &ns)
{
  for(auto it = body.instructions.begin(); it != body.instructions.end(); ++it)
  {
    // (a jump that is never taken, as while(1)'s test)
    const bool never =
      it->is_goto() && simplify_expr(it->condition(), ns).is_false();
    if(it->is_goto() && !never && exits.count(it) == 0)
    {
      for(const auto &t : it->targets)
      {
        if(t == target)
          return false;
      }
    }
    if(std::next(it) == target)
    {
      const bool falls =
        !(it->is_goto() && simplify_expr(it->condition(), ns).is_true()) &&
        !it->is_end_function() && !it->is_throw();
      if(falls && exits.count(it) == 0)
        return false;
    }
  }
  return true;
}

/// The value of a condition that holds when a == b (equal), when a != b
/// (notequal), or neither (nil).
std::pair<irep_idt, std::pair<exprt, exprt>> comparison(exprt condition)
{
  bool negated = false;
  while(condition.id() == ID_not || condition.id() == ID_typecast)
  {
    if(condition.id() == ID_not)
      negated = !negated;
    condition = to_unary_expr(condition).op();
  }
  if(condition.id() != ID_equal && condition.id() != ID_notequal)
    return {irep_idt{}, {nil_exprt{}, nil_exprt{}}};
  const bool equal = (condition.id() == ID_equal) != negated;
  return {
    equal ? ID_equal : ID_notequal,
    {to_binary_expr(condition).lhs(), to_binary_expr(condition).rhs()}};
}

/// The truth of the flag \p flag (a c_bool).
typecast_exprt truth_of(const exprt &flag)
{
  return typecast_exprt{flag, bool_typet{}};
}

const exprt &strip_casts(const exprt &e)
{
  const exprt *p = &e;
  while(p->id() == ID_typecast)
    p = &to_typecast_expr(*p).op();
  return *p;
}

bool is_symbol_of(const exprt &e, const irep_idt &id)
{
  const exprt &s = strip_casts(e);
  return s.id() == ID_symbol && to_symbol_expr(s).identifier() == id;
}

bool mentions(const exprt &e, const irep_idt &id)
{
  bool found = false;
  e.visit_pre(
    [&](const exprt &sub)
    {
      if(sub.id() == ID_symbol && to_symbol_expr(sub).identifier() == id)
        found = true;
    });
  return found;
}
} // namespace

void thread_modulart::remove_ticket_lock_declarations()
{
  for(auto &f : goto_model.goto_functions.function_map)
  {
    for(auto &instruction : f.second.body.instructions)
    {
      if(called_function(instruction) == CPROVER_PREFIX "ticket_lock")
        instruction.turn_into_skip();
    }
  }
}

void thread_modulart::find_ticket_locks()
{
  auto &functions = goto_model.goto_functions.function_map;
  // the declarations: __CPROVER_ticket_lock(&t, &s)
  struct declarationt
  {
    irep_idt next, served;
    goto_programt::targett at;
    std::string problem;
  };
  std::vector<declarationt> declarations;
  for(auto &f : functions)
  {
    for(auto it = f.second.body.instructions.begin();
        it != f.second.body.instructions.end();
        ++it)
    {
      if(called_function(*it) != CPROVER_PREFIX "ticket_lock")
        continue;
      declarationt d;
      d.at = it;
      const auto &args = it->call_arguments();
      auto global = [&](const exprt &arg) -> irep_idt
      {
        const exprt &a = strip_casts(arg);
        if(
          a.id() != ID_address_of ||
          to_address_of_expr(a).object().id() != ID_symbol)
        {
          return {};
        }
        const irep_idt &id =
          to_symbol_expr(to_address_of_expr(a).object()).identifier();
        return is_global(id) ? id : irep_idt{};
      };
      if(args.size() == 2)
      {
        d.next = global(args[0]);
        d.served = global(args[1]);
      }
      if(d.next.empty() || d.served.empty() || d.next == d.served)
      {
        d.problem =
          "__CPROVER_ticket_lock expects the addresses of two "
          "global variables";
      }
      declarations.push_back(d);
    }
  }
  compute_points_to();
  goto_model.goto_functions.update();
  // the writes of the global variables
  std::map<irep_idt, std::vector<ticket_incrementt>> increments;
  std::set<irep_idt> other;
  std::map<irep_idt, std::vector<ticket_waitt>> waits;
  for(auto &f : functions)
  {
    if(!is_program_function(f.first) || !f.second.body_available())
      continue;
    goto_programt &body = f.second.body;
    int depth = 0;
    goto_programt::targett section = body.instructions.end();
    bool straight = false;
    std::map<unsigned, int> depth_at;
    for(auto it = body.instructions.begin(); it != body.instructions.end();
        ++it)
    {
      depth_at[it->location_number] = depth;
      if(it->is_atomic_begin())
      {
        if(depth++ == 0)
        {
          section = it;
          straight = true;
        }
        continue;
      }
      if(it->is_atomic_end())
      {
        --depth;
        continue;
      }
      if(depth > 0 && (it->is_goto() || it->is_target()))
        straight = false;
      bool through_pointer = false;
      for(const auto &access : accesses(*it, through_pointer))
      {
        if(!access.write || !is_global(access.variable))
          continue;
        const irep_idt &v = access.variable;
        if(
          access.via_pointer || access.library || !it->is_assign() ||
          !is_symbol_of(it->assign_lhs(), v) ||
          it->assign_lhs().id() != ID_symbol)
        {
          other.insert(v);
          continue;
        }
        // v = e + 1
        const exprt &rhs = strip_casts(it->assign_rhs());
        std::optional<exprt> e;
        if(rhs.id() == ID_plus && rhs.operands().size() == 2)
        {
          for(std::size_t i = 0; i < 2; ++i)
          {
            const exprt &one = strip_casts(rhs.operands()[1 - i]);
            if(
              one.is_constant() &&
              numeric_cast_v<mp_integer>(to_constant_expr(one)) == 1)
            {
              e = strip_casts(rhs.operands()[i]);
            }
          }
        }
        if(!e.has_value() || e->id() != ID_symbol)
        {
          other.insert(v);
          continue;
        }
        ticket_incrementt increment;
        increment.function = f.first;
        increment.at = it;
        increment.atomic = depth > 0;
        increment.section = section;
        increment.straight = straight;
        const irep_idt x = to_symbol_expr(*e).identifier();
        if(x == v)
          increment.old = it->assign_lhs();
        else if(!is_global(x))
          increment.old = *e;
        else
        {
          other.insert(v);
          continue;
        }
        // the atomic section stores v before (x = v, or any lvalue = v),
        // and nothing writes v or x in between
        if(increment.atomic)
        {
          for(auto back = it; back != section;)
          {
            --back;
            if(!back->is_assign())
              continue;
            const exprt &lhs = back->assign_lhs();
            if(mentions(lhs, v))
              break;
            if(is_symbol_of(back->assign_rhs(), v))
            {
              if(x == v || is_symbol_of(lhs, x))
              {
                increment.fetched = true;
                increment.fetch = lhs;
              }
              break;
            }
            if(x != v && mentions(lhs, x))
              break;
          }
        }
        if(x != v && !increment.fetched)
        {
          other.insert(v);
          continue;
        }
        increments[v].push_back(increment);
      }
    }
    // the waits: jumps out of loops that are taken when s == x
    for(auto back = body.instructions.begin(); back != body.instructions.end();
        ++back)
    {
      if(!back->is_backwards_goto())
        continue;
      const unsigned head = back->get_target()->location_number;
      const unsigned tail = back->location_number;
      auto inside = [&](goto_programt::const_targett t)
      { return t->location_number >= head && t->location_number <= tail; };
      // the global that a side of a comparison reads: directly, or through
      // a local that the loop assigns it once
      auto read_global = [&](const exprt &side) -> irep_idt
      {
        const exprt &e = strip_casts(side);
        if(e.id() != ID_symbol)
          return {};
        const irep_idt &id = to_symbol_expr(e).identifier();
        if(is_global(id))
          return id;
        irep_idt source;
        std::size_t assignments = 0;
        for(auto it = back->get_target(); it != std::next(back); ++it)
        {
          if(it->is_assign() && is_symbol_of(it->assign_lhs(), id))
          {
            ++assignments;
            const exprt &r = strip_casts(it->assign_rhs());
            if(r.id() == ID_symbol && is_global(to_symbol_expr(r).identifier()))
              source = to_symbol_expr(r).identifier();
          }
        }
        return assignments == 1 ? source : irep_idt{};
      };
      for(auto it = back->get_target(); it != back; ++it)
      {
        if(!it->is_goto() || it->condition().is_true())
          continue;
        const auto cmp = comparison(it->condition());
        if(cmp.first.empty())
          continue;
        goto_programt::targett exit = body.instructions.end();
        if(cmp.first == ID_equal && !inside(it->get_target()))
          exit = it;
        else if(cmp.first == ID_notequal && inside(it->get_target()))
        {
          auto next = std::next(it);
          while(next != back && (next->is_skip() || next->is_location()))
            ++next;
          if(
            next != back && next->is_goto() && next->condition().is_true() &&
            !inside(next->get_target()))
          {
            exit = next;
          }
        }
        if(exit == body.instructions.end())
          continue;
        for(std::size_t i = 0; i < 2; ++i)
        {
          const exprt &side = i == 0 ? cmp.second.first : cmp.second.second;
          const exprt &x = i == 0 ? cmp.second.second : cmp.second.first;
          const irep_idt s = read_global(side);
          if(s.empty() || mentions(x, s))
            continue;
          ticket_waitt wait;
          wait.function = f.first;
          wait.exit = exit;
          wait.x = x;
          wait.atomic = depth_at[exit->location_number] > 0;
          waits[s].push_back(wait);
        }
      }
    }
  }
  // the pairs (t, s)
  auto unsigned_global = [&](const irep_idt &id)
  { return is_global(id) && ns.lookup(id).type.id() == ID_unsignedbv; };
  auto problem_of = [&](const irep_idt &t, const irep_idt &s) -> std::string
  {
    if(!unsigned_global(t) || !unsigned_global(s))
      return "t and s are global variables of an unsigned type";
    if(ns.lookup(t).type != ns.lookup(s).type)
      return "t and s have the same type";
    if(other.count(t) != 0 || increments[t].empty())
      return "every write of t is an increment of it in an atomic section "
             "that stores it before (a take)";
    for(const auto &increment : increments[t])
    {
      if(!increment.atomic || !increment.fetched)
      {
        return "every write of t is an increment of it in an atomic section "
               "that stores it before (a take)";
      }
    }
    if(other.count(s) != 0 || increments[s].empty())
      return "every write of s is an increment of it (a release)";
    for(const auto &increment : increments[s])
    {
      if(increment.atomic && !increment.straight)
      {
        return "the atomic section of each release of s does not jump "
               "before the increment";
      }
    }
    if(waits[s].empty())
      return "a loop waits until s is the thread's ticket";
    for(const auto &wait : waits[s])
    {
      const goto_programt &body = functions.at(wait.function).body;
      const auto target = wait_target(wait.exit);
      if(wait.atomic && !target->is_atomic_end())
      {
        return "the wait for s leaves its atomic section where it leaves "
               "its loop";
      }
      std::set<goto_programt::const_targett, goto_programt::target_less_than>
        exits;
      for(const auto &other_wait : waits[s])
      {
        if(other_wait.function == wait.function)
          exits.insert(other_wait.exit);
      }
      auto from = wait.exit->get_target();
      for(auto it = from; it != target; ++it)
        exits.insert(it); // (the skips before the target)
      if(!reached_only_by(body, from, exits, ns))
      {
        return "only the wait's exits lead where the wait for s leaves its "
               "loop";
      }
      if(wait.atomic && !reached_only_by(body, std::next(target), {target}, ns))
      {
        return "only the wait's exits lead where the wait for s leaves its "
               "loop";
      }
    }
    return {};
  };
  // (without a declaration: each wait compares s with what a take of t
  // stored, in the wait's function, through a pointer that it passes to
  // the take's function, or as that function's result)
  auto linked = [&](const irep_idt &t, const ticket_waitt &wait)
  {
    const exprt &x = strip_casts(wait.x);
    if(x.id() != ID_symbol || is_global(to_symbol_expr(x).identifier()))
      return false;
    const irep_idt &xid = to_symbol_expr(x).identifier();
    const goto_programt &body = functions.at(wait.function).body;
    // the symbols that are copies of xid (xid = y)
    std::set<irep_idt> sources{xid};
    for(const auto &instruction : body.instructions)
    {
      if(instruction.is_assign() && is_symbol_of(instruction.assign_lhs(), xid))
      {
        const exprt &r = strip_casts(instruction.assign_rhs());
        if(r.id() == ID_symbol)
          sources.insert(to_symbol_expr(r).identifier());
      }
    }
    for(const auto &increment : increments[t])
    {
      const exprt &fetch = strip_casts(increment.fetch);
      // (in the wait's function)
      if(
        increment.function == wait.function && fetch.id() == ID_symbol &&
        sources.count(to_symbol_expr(fetch).identifier()) != 0)
      {
        return true;
      }
      const auto &take = functions.at(increment.function);
      const auto &parameters = take.parameter_identifiers;
      for(const auto &instruction : body.instructions)
      {
        if(called_function(instruction) != increment.function)
          continue;
        // (through a pointer parameter: *p = t)
        const auto &args = instruction.call_arguments();
        for(std::size_t i = 0; i < args.size() && i < parameters.size(); ++i)
        {
          const exprt &a = strip_casts(args[i]);
          if(
            a.id() == ID_address_of &&
            is_symbol_of(to_address_of_expr(a).object(), xid) &&
            fetch.id() == ID_dereference &&
            is_symbol_of(to_dereference_expr(fetch).pointer(), parameters[i]))
          {
            return true;
          }
        }
        // (as the result: v = t; return v)
        const exprt &lhs = strip_casts(instruction.call_lhs());
        if(
          lhs.id() == ID_symbol &&
          sources.count(to_symbol_expr(lhs).identifier()) != 0 &&
          fetch.id() == ID_symbol)
        {
          for(const auto &r : take.body.instructions)
          {
            if(
              r.is_set_return_value() &&
              is_symbol_of(
                r.return_value(), to_symbol_expr(fetch).identifier()))
            {
              return true;
            }
          }
        }
      }
    }
    return false;
  };
  std::vector<std::pair<irep_idt, irep_idt>> locks;
  std::set<irep_idt> declared;
  for(auto &d : declarations)
  {
    if(d.problem.empty())
      d.problem = problem_of(d.next, d.served);
    declared.insert(d.next);
    declared.insert(d.served);
    if(d.problem.empty())
      locks.emplace_back(d.next, d.served);
  }
  for(const auto &entry : waits)
  {
    const irep_idt &s = entry.first;
    if(declared.count(s) != 0)
      continue;
    std::vector<irep_idt> candidates;
    for(const auto &inc : increments)
    {
      if(
        inc.first == s || declared.count(inc.first) != 0 ||
        !problem_of(inc.first, s).empty())
      {
        continue;
      }
      bool all_linked = true;
      for(const auto &wait : entry.second)
        all_linked = all_linked && linked(inc.first, wait);
      if(all_linked)
        candidates.push_back(inc.first);
    }
    if(candidates.size() == 1)
      locks.emplace_back(candidates.front(), s);
    else if(candidates.size() > 1)
    {
      log.warning() << "--thread-modular: " << ns.lookup(s).base_name
                    << " is served by several ticket counters: declare the "
                       "ticket lock with __CPROVER_ticket_lock(&t, &s)"
                    << messaget::eom;
    }
  }
  // the declarations: a property that fails if the pass cannot handle
  // the lock
  for(auto &d : declarations)
  {
    if(d.problem.empty())
    {
      d.at->turn_into_skip();
      continue;
    }
    // (the pass's own property, no access of the program's: ghost code)
    source_locationt property = ghost(d.at->source_location());
    property.set_property_class("ticket-lock");
    property.set_comment(
      "the ticket lock " +
      (d.next.empty() ? std::string{"?"}
                      : id2string(ns.lookup(d.next).base_name)) +
      ", " +
      (d.served.empty() ? std::string{"?"}
                        : id2string(ns.lookup(d.served).base_name)) +
      ": " + d.problem);
    *d.at = goto_programt::make_assertion(false_exprt{}, property);
  }
  // the instrumentation of each lock
  for(const auto &lock : locks)
  {
    const irep_idt &t = lock.first;
    const irep_idt &s = lock.second;
    const symbolt &t_symbol = ns.lookup(t);
    const symbolt &s_symbol = ns.lookup(s);
    const source_locationt location = t_symbol.location;
    const std::string name = "ticket_lock$" + id2string(t_symbol.base_name) +
                             "$" + id2string(s_symbol.base_name);
    const std::string text = "the ticket lock (" +
                             id2string(t_symbol.base_name) + ", " +
                             id2string(s_symbol.base_name) + ")";
    auto ghost_variable =
      [&](const std::string &suffix, const typet &type, bool local)
    {
      symbolt symbol{name + suffix, type, ID_C};
      symbol.base_name = symbol.name;
      symbol.pretty_name = symbol.name;
      symbol.location = location;
      symbol.is_static_lifetime = true;
      symbol.is_lvalue = true;
      symbol.is_thread_local = local;
      symbol.value = from_integer(0, type);
      goto_model.symbol_table.insert(symbol);
      return symbol.symbol_expr();
    };
    // the ghost lock, the thread's ticket, whether it holds one, and
    // whether it holds the lock
    const symbol_exprt g = ghost_variable("", c_bool_type(), false);
    const symbol_exprt ticket = ghost_variable("$ticket", t_symbol.type, true);
    const symbol_exprt has_ticket =
      ghost_variable("$has_ticket", c_bool_type(), true);
    const symbol_exprt holds = ghost_variable("$holds", c_bool_type(), true);
    auto set = [](const symbol_exprt &flag, int value)
    { return from_integer(value, flag.type()); };
    // the ghost lock's acquisition and release: assume(G == from);
    // G = to, atomically (as find_emulated_locks recognises them)
    auto lock_function = [&](const std::string &suffix, int from, int to)
    {
      const code_typet type{{}, empty_typet{}};
      symbolt symbol{name + suffix, type, ID_C};
      symbol.base_name = symbol.name;
      symbol.pretty_name = symbol.name;
      symbol.location = location;
      goto_model.symbol_table.insert(symbol);
      goto_functiont &function = functions[symbol.name];
      function.body.clear();
      function.body.add(goto_programt::make_atomic_begin(location));
      function.body.add(
        goto_programt::make_assumption(equal_exprt{g, set(g, from)}, location));
      function.body.add(
        goto_programt::make_assignment(g, set(g, to), location));
      function.body.add(goto_programt::make_atomic_end(location));
      function.body.add(goto_programt::make_end_function(location));
      function.set_parameter_identifiers(type);
      function.body.update();
      symbol_exprt callee = symbol.symbol_expr();
      callee.add_source_location() = location;
      return callee;
    };
    const symbol_exprt acquire = lock_function("$acquire", 0, 1);
    const symbol_exprt release = lock_function("$release", 1, 0);
    auto assertion = [&](
                       const exprt &condition,
                       const std::string &comment,
                       const source_locationt &at)
    {
      source_locationt property = ghost(at);
      property.set_property_class("ticket-lock");
      property.set_comment(text + ": " + comment);
      return goto_programt::make_assertion(condition, property);
    };
    // the waits' exits: on the way out of the loop (after its atomic
    // section, if the jump leaves one), with only these exits leading
    // there (find_ticket_locks' problem_of)
    std::map<
      goto_programt::targett,
      std::vector<const ticket_waitt *>,
      goto_programt::target_less_than>
      by_place;
    for(const auto &wait : waits.at(s))
    {
      auto place = wait_target(wait.exit);
      if(wait.atomic)
        place = std::next(place);
      by_place[place].push_back(&wait);
    }
    for(const auto &entry : by_place)
    {
      const ticket_waitt &first = *entry.second.front();
      goto_programt &body = functions.at(first.function).body;
      const source_locationt at = first.exit->source_location();
      goto_programt block;
      block.add(assertion(
        not_exprt{truth_of(holds)},
        "the thread does not acquire it twice",
        at));
      exprt::operandst turns;
      for(const auto *wait : entry.second)
      {
        turns.push_back(equal_exprt{
          ticket, typecast_exprt::conditional_cast(wait->x, ticket.type())});
      }
      block.add(assertion(
        and_exprt{truth_of(has_ticket), disjunction(turns)},
        "it is the thread's turn (it holds the ticket that is served)",
        at));
      block.add(goto_programt::make_function_call(
        code_function_callt{acquire, {}}, at));
      block.add(goto_programt::make_assignment(holds, set(holds, 1), at));
      mark_ghost(block);
      body.insert_before_swap(entry.first, block);
      body.update();
    }
    // the takes: the thread's ticket
    for(const auto &increment : increments.at(t))
    {
      goto_programt &body = functions.at(increment.function).body;
      const source_locationt at = increment.at->source_location();
      goto_programt before;
      before.add(assertion(
        not_exprt{truth_of(has_ticket)},
        "the thread holds at most one ticket",
        at));
      before.add(assertion(
        notequal_exprt{
          increment.old, to_unsignedbv_type(t_symbol.type).largest_expr()},
        "the ticket counter does not wrap around",
        at));
      before.add(goto_programt::make_assignment(ticket, increment.old, at));
      before.add(
        goto_programt::make_assignment(has_ticket, set(has_ticket, 1), at));
      mark_ghost(before);
      body.insert_before_swap(increment.at, before);
      body.update();
    }
    // the releases, before the write of s (and its atomic section); a
    // write of s outside an atomic section becomes one: only the holder
    // writes s (asserted by the release), so that readers see the old or
    // the new value either way, and the atomic sections then protect s
    for(const auto &increment : increments.at(s))
    {
      goto_programt &body = functions.at(increment.function).body;
      const source_locationt at = increment.at->source_location();
      goto_programt before;
      before.add(goto_programt::make_function_call(
        code_function_callt{release, {}}, at));
      before.add(
        goto_programt::make_assignment(has_ticket, set(has_ticket, 0), at));
      before.add(goto_programt::make_assignment(holds, set(holds, 0), at));
      mark_ghost(before);
      if(!increment.atomic && !race_mode)
      {
        before.add(goto_programt::make_atomic_begin(at));
        body.insert_after(increment.at, goto_programt::make_atomic_end(at));
      }
      body.insert_before_swap(
        increment.atomic ? increment.section : increment.at, before);
      body.update();
    }
    log.status() << "--thread-modular: " << text << ": "
                 << increments.at(t).size() << " takes, " << waits.at(s).size()
                 << " waits, " << increments.at(s).size() << " releases"
                 << messaget::eom;
  }
}

void thread_modulart::find_emulated_locks()
{
  emulated_lockst found = ::find_emulated_locks(
    goto_model.goto_functions,
    [this](const irep_idt &id) { return is_global(id); });
  emulated_locks = std::move(found.functions);
  locked_value = std::move(found.locked_value);
  for(const auto &lock : emulated_locks)
  {
    log.status() << "--thread-modular: " << lock.first << " "
                 << (lock.second.first == lock_operationt::ACQUIRE ? "acquires"
                                                                   : "releases")
                 << " the lock " << ns.lookup(lock.second.second).base_name
                 << messaget::eom;
  }
}

thread_modulart::lock_sitet
thread_modulart::lock_site(const goto_programt::instructiont &instruction) const
{
  const typet void_pointer = pointer_type(empty_typet{});
  const source_locationt &location = instruction.source_location();
  lock_sitet site;
  const auto emulated = emulated_locks.find(called_function(instruction));
  if(emulated != emulated_locks.end())
  {
    symbol_exprt variable = ns.lookup(emulated->second.second).symbol_expr();
    variable.add_source_location() = location;
    site.operation = emulated->second.first;
    site.mutex = typecast_exprt{address_of_exprt{variable}, void_pointer};
    site.key = emulated->second.second;
    site.emulated = true;
  }
  else if(const auto call = lock_call(instruction))
  {
    site.operation = call->operation;
    site.mutex = typecast_exprt::conditional_cast(call->lock, void_pointer);
    site.argument = call->lock;
    site.key = mutex_of(call->lock);
  }
  else if(instruction.is_atomic_begin() || instruction.is_atomic_end())
  {
    site.operation = instruction.is_atomic_begin() ? lock_operationt::ACQUIRE
                                                   : lock_operationt::RELEASE;
    site.key = atomic_mutex;
    site.atomic = true;
    if(goto_model.symbol_table.has_symbol(atomic_mutex))
    {
      symbol_exprt section = ns.lookup(atomic_mutex).symbol_expr();
      section.add_source_location() = location;
      site.mutex = typecast_exprt{address_of_exprt{section}, void_pointer};
    }
  }
  return site;
}

symbol_exprt
thread_modulart::progress_ghost(const std::string &kind, const irep_idt &start)
{
  const irep_idt id =
    CPROVER_PREFIX "thread_modular_" + kind + "$" + id2string(start);
  if(!goto_model.symbol_table.has_symbol(id))
  {
    symbolt symbol{id, c_bool_type(), ID_C};
    symbol.base_name = id;
    symbol.pretty_name = id;
    symbol.is_static_lifetime = true;
    symbol.is_lvalue = true;
    symbol.is_thread_local = kind == "is";
    symbol.value = from_integer(0, c_bool_type());
    goto_model.symbol_table.add(symbol);
  }
  return symbol_exprt{id, c_bool_type()};
}

const thread_modulart::countert *
thread_modulart::counter_of(const irep_idt &id) const
{
  for(const auto &counter : counters)
  {
    if(counter.count.identifier() == id)
      return &counter;
  }
  return nullptr;
}

void thread_modulart::add_guarded_candidates()
{
  // (the candidates of the variables, before the guarded ones)
  std::map<irep_idt, std::vector<monotonict>> plain{monotonic};
  std::size_t guarded = 0;
  // (first those while y is c, then those once y is c)
  for(const irep_idt &guard_relation : {ID_notequal, ID_equal})
    for(const auto &yentry : plain)
    {
      const irep_idt &y = yentry.first;
      if(
        counter_of(y) != nullptr || !assigns_constants_only(y) ||
        protected_by.count(y) == 0)
      {
        continue;
      }
      for(const auto &never : yentry.second)
      {
        if(
          never.relation != guard_relation || never.leaf.id() != ID_symbol ||
          never.guard.is_not_nil())
        {
          continue;
        }
        const char *const when =
          never.relation == ID_equal ? " once " : " while ";
        const std::string c = from_expr(ns, irep_idt{}, never.value);
        const std::string y_name = id2string(ns.lookup(y).base_name);
        for(const auto &xentry : plain)
        {
          const irep_idt &x = xentry.first;
          const auto mutex = protected_by.find(x);
          if(
            x == y || mutex == protected_by.end() ||
            written_through_pointers.count(x) != 0 || counter_of(x) != nullptr)
          {
            continue;
          }
          for(const auto &base : xentry.second)
          {
            if(
              base.guard.is_not_nil() || base.relation == ID_equal ||
              guarded >= 32)
            {
              continue;
            }
            const std::string text = base.text + when + y_name + " is " + c;
            monotonict candidate = base;
            candidate.text = text;
            candidate.on = candidate_symbol(mutex->second, text);
            candidate.guard = never.leaf;
            candidate.guard_value = never.value;
            candidate.guard_on = never.on;
            candidate.guard_relation = never.relation;
            monotonic[x].push_back(candidate);
            ++guarded;
          }
        }
      }
    }
}

bool thread_modulart::assigns_constants_only(const irep_idt &id) const
{
  for(const auto &f : goto_model.goto_functions.function_map)
  {
    if(!is_program_function(f.first))
      continue;
    for(const auto &instruction : f.second.body.instructions)
    {
      if(
        instruction.is_assign() && instruction.assign_lhs().id() == ID_symbol &&
        to_symbol_expr(instruction.assign_lhs()).identifier() == id &&
        !simplify_expr(instruction.assign_rhs(), ns).is_constant())
      {
        return false;
      }
    }
  }
  return true;
}

/// The constant k of \p rhs == lhs + k (or lhs - k), if it is one.
static std::optional<mp_integer>
constant_step(const exprt &lhs, const exprt &rhs)
{
  auto strip = [](const exprt &e) -> const exprt &
  {
    const exprt *p = &e;
    while(p->id() == ID_typecast)
      p = &to_typecast_expr(*p).op();
    return *p;
  };
  const exprt &value = strip(rhs);
  if(
    (value.id() != ID_plus && value.id() != ID_minus) ||
    value.operands().size() != 2)
  {
    return {};
  }
  const exprt &a = strip(value.operands()[0]);
  const exprt &b = strip(value.operands()[1]);
  const bool minus = value.id() == ID_minus;
  if(a == lhs && b.is_constant())
  {
    const auto k = numeric_cast<mp_integer>(to_constant_expr(b));
    if(k.has_value())
      return minus ? -*k : *k;
  }
  if(!minus && b == lhs && a.is_constant())
    return numeric_cast<mp_integer>(to_constant_expr(a));
  return {};
}

/// The constant k > 0 and the field n of \p rhs == (lhs + k) % p->n, where
/// \p lhs is a field p->x of the same object, if it is one: the update of
/// a ring buffer's index.
static std::optional<std::pair<mp_integer, irep_idt>>
modular_step(const exprt &lhs, const exprt &rhs)
{
  auto strip = [](const exprt &e) -> const exprt &
  {
    const exprt *p = &e;
    while(p->id() == ID_typecast)
      p = &to_typecast_expr(*p).op();
    return *p;
  };
  const exprt &value = strip(rhs);
  if(
    lhs.id() != ID_member || value.id() != ID_mod ||
    value.operands().size() != 2)
  {
    return {};
  }
  const auto k = constant_step(lhs, strip(value.operands()[0]));
  const exprt &n = strip(value.operands()[1]);
  if(
    !k.has_value() || *k <= 0 || n.id() != ID_member ||
    to_member_expr(n).struct_op() != to_member_expr(lhs).struct_op())
  {
    return {};
  }
  return {{*k, to_member_expr(n).get_component_name()}};
}

/// The location y and the constant d of \p rhs == y + d (or y - d, or y),
/// if it is one (without casts).
static std::optional<std::pair<exprt, mp_integer>> offset_of(const exprt &rhs)
{
  auto strip = [](const exprt &e) -> const exprt &
  {
    const exprt *p = &e;
    while(p->id() == ID_typecast)
      p = &to_typecast_expr(*p).op();
    return *p;
  };
  const exprt &value = strip(rhs);
  auto is_location = [](const exprt &e)
  {
    return e.id() == ID_symbol || e.id() == ID_member ||
           e.id() == ID_dereference;
  };
  if(is_location(value))
    return std::make_pair(value, mp_integer{0});
  if(
    (value.id() != ID_plus && value.id() != ID_minus) ||
    value.operands().size() != 2)
  {
    return {};
  }
  const exprt &a = strip(value.operands()[0]);
  const exprt &b = strip(value.operands()[1]);
  const bool minus = value.id() == ID_minus;
  if(is_location(a) && b.is_constant())
  {
    const auto k = numeric_cast<mp_integer>(to_constant_expr(b));
    if(k.has_value())
      return std::make_pair(a, minus ? -*k : *k);
  }
  if(!minus && is_location(b) && a.is_constant())
  {
    const auto k = numeric_cast<mp_integer>(to_constant_expr(a));
    if(k.has_value())
      return std::make_pair(b, *k);
  }
  return {};
}

void thread_modulart::add_progress_counters()
{
  auto &functions = goto_model.goto_functions.function_map;
  const auto main = functions.find("main");
  if(main == functions.end() || !main->second.body_available())
    return;
  // the starts of threads, the direct calls, and the handles
  std::map<irep_idt, std::size_t> sites;
  std::map<irep_idt, std::size_t> handle_uses;
  std::map<irep_idt, irep_idt> handle_of_start;
  std::set<irep_idt> called;
  bool indirect = false;
  for(const auto &f : functions)
  {
    if(!is_program_function(f.first))
      continue;
    for(const auto &instruction : f.second.body.instructions)
    {
      if(!instruction.is_function_call())
        continue;
      const irep_idt callee = called_function(instruction);
      if(callee.empty())
        indirect = true;
      called.insert(callee);
      if(callee != "pthread_create" || instruction.call_arguments().size() != 4)
        continue;
      const auto &args = instruction.call_arguments();
      const irep_idt start = start_routine(args[2]);
      if(start.empty())
      {
        indirect = true;
        continue;
      }
      ++sites[start];
      if(f.first != "main")
        ++sites[start]; // (not once)
      const exprt *handle = &args[0];
      while(handle->id() == ID_typecast)
        handle = &to_typecast_expr(*handle).op();
      if(
        handle->id() == ID_address_of &&
        to_address_of_expr(*handle).object().id() == ID_symbol)
      {
        const irep_idt h =
          to_symbol_expr(to_address_of_expr(*handle).object()).identifier();
        ++handle_uses[h];
        handle_of_start[start] = h;
      }
    }
  }
  if(indirect)
    return;
  // (in main, outside its loops)
  const goto_programt &main_body = main->second.body;
  for(auto it = main_body.instructions.begin();
      it != main_body.instructions.end();
      ++it)
  {
    if(
      called_function(*it) != "pthread_create" ||
      it->call_arguments().size() != 4)
    {
      continue;
    }
    const irep_idt start = start_routine(it->call_arguments()[2]);
    bool in_loop = false;
    for(const auto &latch : main_body.instructions)
    {
      if(
        latch.is_backwards_goto() &&
        latch.get_target()->location_number <= it->location_number &&
        it->location_number <= latch.location_number)
      {
        in_loop = true;
      }
    }
    if(
      !in_loop && sites[start] == 1 && called.count(start) == 0 &&
      start != "main")
    {
      single_starts.insert(start);
    }
  }
  if(single_starts.empty())
    return;
  for(const auto &start : single_starts)
  {
    const auto h = handle_of_start.find(start);
    if(h != handle_of_start.end() && handle_uses[h->second] == 1)
      thread_of_handle[h->second] = start;
  }
  // the functions that each start routine (and main) reaches
  auto reach = [&](const irep_idt &root)
  {
    std::set<irep_idt> seen{root};
    std::vector<irep_idt> work{root};
    while(!work.empty())
    {
      const irep_idt id = work.back();
      work.pop_back();
      const auto f = functions.find(id);
      if(f == functions.end())
        continue;
      for(const auto &instruction : f->second.body.instructions)
      {
        const irep_idt callee = called_function(instruction);
        if(
          !callee.empty() && is_program_function(callee) &&
          seen.insert(callee).second)
        {
          work.push_back(callee);
        }
      }
    }
    return seen;
  };
  std::map<irep_idt, std::set<irep_idt>> owners;
  for(const auto &start : starts)
  {
    for(const auto &id : reach(start))
      owners[id].insert(start);
  }
  for(const auto &id : reach("main"))
    owners[id].insert("main");
  std::set<irep_idt> exits;
  for(const auto &start : single_starts)
  {
    for(const auto &id : reach(start))
    {
      if(id == "pthread_exit")
        exits.insert(start);
    }
  }
  // the counters
  // (the global variable that a pointer points to, and only it)
  auto target_of = [&](const exprt &e) -> irep_idt
  {
    if(e.id() == ID_symbol && is_global(to_symbol_expr(e).identifier()))
      return to_symbol_expr(e).identifier();
    if(e.id() == ID_dereference)
    {
      const auto targets = pointer_targets(to_dereference_expr(e).pointer());
      if(targets.size() == 1 && is_global(*targets.begin()))
        return *targets.begin();
    }
    return {};
  };
  // (the key of an integer location: a variable, or a field of a struct
  // variable)
  auto key_of = [&](const exprt &lvalue) -> irep_idt
  {
    irep_idt key;
    if(lvalue.id() == ID_symbol || lvalue.id() == ID_dereference)
      key = target_of(lvalue);
    else if(
      lvalue.id() == ID_member &&
      to_member_expr(lvalue).struct_op().type().id() == ID_struct_tag)
    {
      const irep_idt variable = target_of(to_member_expr(lvalue).struct_op());
      if(
        !variable.empty() &&
        ns.lookup(variable).type == to_member_expr(lvalue).struct_op().type())
      {
        key = field_key(variable, to_member_expr(lvalue).get_component_name());
      }
    }
    if(
      key.empty() ||
      (lvalue.id() == ID_dereference && ns.lookup(key).type != lvalue.type()) ||
      (lvalue.type().id() != ID_signedbv &&
       lvalue.type().id() != ID_unsignedbv))
    {
      return {};
    }
    return key;
  };
  std::set<const goto_programt::instructiont *> counted;
  std::size_t number = 0;
  for(auto &f : functions)
  {
    const auto o = owners.find(f.first);
    if(
      !is_program_function(f.first) || o == owners.end() ||
      o->second.size() != 1 || single_starts.count(*o->second.begin()) == 0)
    {
      continue;
    }
    const irep_idt owner = *o->second.begin();
    goto_programt &body = f.second.body;
    for(auto it = body.instructions.begin(); it != body.instructions.end();
        ++it)
    {
      if(!it->is_assign())
        continue;
      const exprt &lhs = it->assign_lhs();
      const irep_idt key = key_of(lhs);
      if(key.empty())
        continue;
      std::optional<mp_integer> step = constant_step(lhs, it->assign_rhs());
      // (or x = y + d of another location y)
      irep_idt source;
      if(!step.has_value())
      {
        const auto offset = offset_of(it->assign_rhs());
        if(offset.has_value())
        {
          source = key_of(offset->first);
          if(!source.empty() && source != key)
          {
            if(offset->second <= 0)
            {
              bounded_copies[key].insert(source);
              counted.insert(&*it);
              continue;
            }
            step = offset->second;
          }
        }
      }
      if(!step.has_value() || *step == 0)
        continue;
      const std::string name =
        "count$" + id2string(owner) + "$" + std::to_string(++number);
      symbolt symbol{"thread_modular$" + name, lhs.type(), ID_C};
      symbol.base_name = name;
      symbol.pretty_name = name;
      symbol.is_static_lifetime = true;
      symbol.is_lvalue = true;
      symbol.value = from_integer(0, lhs.type());
      symbol.location = it->source_location();
      goto_model.symbol_table.add(symbol);
      const symbol_exprt count = symbol.symbol_expr();
      // (ghost code: not checked)
      source_locationt location = ghost(it->source_location());
      for(const char *check :
          {"signed-overflow-check",
           "unsigned-overflow-check",
           "conversion-check",
           "undefined-shift-check"})
      {
        location.add_pragma("disable:" + std::string{check});
      }
      counted.insert(&*it);
      body.insert_after(
        it,
        goto_programt::make_assignment(
          count, plus_exprt{count, from_integer(1, count.type())}, location));
      ++it;
      counters.push_back({count, key, *step, owner, {}, source});
    }
  }
  // (the other writes of the locations, which the bounds of growth do not
  // know)
  for(const auto &f : functions)
  {
    if(!is_program_function(f.first))
      continue;
    for(const auto &instruction : f.second.body.instructions)
    {
      if(!instruction.is_assign() || counted.count(&instruction) != 0)
        continue;
      const irep_idt key = key_of(instruction.assign_lhs());
      if(!key.empty())
        uncounted_writes.insert(key);
      else if(
        instruction.assign_lhs().id() == ID_symbol &&
        is_global(to_symbol_expr(instruction.assign_lhs()).identifier()))
      {
        // (a whole struct variable)
        uncounted_writes.insert(
          to_symbol_expr(instruction.assign_lhs()).identifier());
      }
    }
  }
  // the counters' values at the ends of their threads
  for(auto &counter : counters)
  {
    std::set<mp_integer> &values = counter.values;
    values = {0, 1};
    for(const auto &id : reach(counter.owner))
    {
      const auto f = functions.find(id);
      if(f == functions.end())
        continue;
      for(const auto &instruction : f->second.body.instructions)
      {
        if(!instruction.has_condition())
          continue;
        instruction.condition().visit_pre(
          [&values](const exprt &e)
          {
            if(e.is_constant() && values.size() < 6)
            {
              const auto v = numeric_cast<mp_integer>(to_constant_expr(e));
              if(v.has_value() && *v > 0)
                values.insert(*v);
            }
          });
      }
    }
    if(exits.count(counter.owner) != 0)
      continue;
    const irep_idt key = "thread_end$" + id2string(counter.owner);
    for(const auto &v : values)
    {
      const std::string text =
        "at the end of " + id2string(counter.owner) + ", " +
        id2string(counter.count.identifier())
          .substr(std::string{"thread_modular$"}.size()) +
        " == " + integer2string(v);
      end_candidates[counter.owner].push_back(
        {text,
         candidate_symbol(key, text),
         equal_exprt{counter.count, from_integer(v, counter.count.type())}});
    }
  }
  if(!counters.empty())
  {
    log.status() << "--thread-modular-infer: " << counters.size()
                 << " progress counters of " << single_starts.size()
                 << " threads started once" << messaget::eom;
  }
}

symbol_exprt thread_modulart::main_flag()
{
  return thread_modular_main_flag(goto_model.symbol_table);
}

void thread_modulart::add_ghost_counts()
{
  auto &functions = goto_model.goto_functions.function_map;
  if(
    program_invariants || functions.count("main") == 0 || starts.empty() ||
    starts.count("main") != 0)
  {
    return;
  }
  // the roots (main and the start routines) that run each function (a call
  // through a pointer may call any function whose address the program
  // takes)
  std::set<irep_idt> roots{starts};
  roots.insert("main");
  for(const auto &root : roots)
  {
    std::set<irep_idt> seen{root};
    std::vector<irep_idt> work{root};
    bool indirect = false;
    while(!work.empty())
    {
      const irep_idt id = work.back();
      work.pop_back();
      ghost_runners[id].insert(root);
      const auto f = functions.find(id);
      if(f == functions.end())
        continue;
      for(const auto &instruction : f->second.body.instructions)
      {
        if(!instruction.is_function_call())
          continue;
        const irep_idt callee = called_function(instruction);
        if(!callee.empty())
        {
          if(seen.insert(callee).second)
            work.push_back(callee);
        }
        else if(!indirect)
        {
          indirect = true;
          for(const auto &target : address_taken)
          {
            if(seen.insert(target).second)
              work.push_back(target);
          }
        }
      }
    }
  }
  // the mutexes whose acquisitions the pass knows: not the atomic sections
  // or emulated locks (whose acquisitions the runtime does), nor those that
  // a lock through a pointer it does not know may acquire
  std::set<irep_idt> excluded{atomic_mutex};
  for(const auto &lock : emulated_locks)
    excluded.insert(lock.second.second);
  // (the mutex fields of struct types that locks through unknown pointers
  // acquire, such as a pool's: they are the fields of global variables of
  // these types only)
  std::set<std::pair<irep_idt, irep_idt>> unknown_fields;
  for(const auto &f : functions)
  {
    if(!is_program_function(f.first))
      continue;
    for(const auto &instruction : f.second.body.instructions)
    {
      const auto call = lock_call(instruction);
      if(!call.has_value() || call->operation == lock_operationt::RELEASE)
        continue;
      const exprt &mutex = call->lock;
      if(mutex_of(mutex).has_value())
        continue;
      for(const auto &target : pointer_targets(mutex))
      {
        if(target == unknown_target)
        {
          const exprt *a = &mutex;
          while(a->id() == ID_typecast)
            a = &to_typecast_expr(*a).op();
          if(
            a->id() == ID_address_of &&
            to_address_of_expr(*a).object().id() == ID_member &&
            to_member_expr(to_address_of_expr(*a).object())
                .struct_op()
                .type()
                .id() == ID_struct_tag)
          {
            const member_exprt &field =
              to_member_expr(to_address_of_expr(*a).object());
            unknown_fields.emplace(
              to_struct_tag_type(field.struct_op().type()).get_identifier(),
              field.get_component_name());
            continue;
          }
          log.debug() << instruction.source_location()
                      << ": --thread-modular-infer: no ghost counts, as the "
                         "pass does not know the mutex of this lock"
                      << messaget::eom;
          return;
        }
        else if(target != heap_target && target != local_target)
          excluded.insert(target);
      }
    }
  }
  for(const auto &entry : protected_by)
  {
    const auto [variable, field] = split_key(entry.second);
    if(field.empty())
      continue;
    const typet &type = ns.lookup(variable).type;
    if(
      type.id() == ID_struct_tag &&
      unknown_fields.count(
        {to_struct_tag_type(type).get_identifier(), field}) != 0)
    {
      excluded.insert(entry.second);
    }
  }
  ghost_counts_apply = true;
  // the bounds of the totals: the constants of main's conditions (such as
  // its loops' bounds)
  for(const auto &f : functions)
  {
    if(!is_program_function(f.first) || !main_only(f.first))
      continue;
    for(const auto &instruction : f.second.body.instructions)
    {
      if(!instruction.has_condition())
        continue;
      instruction.condition().visit_pre(
        [this](const exprt &e)
        {
          if(
            (e.id() != ID_lt && e.id() != ID_le && e.id() != ID_gt &&
             e.id() != ID_ge) ||
            e.operands().size() != 2)
          {
            return;
          }
          for(const auto &op : e.operands())
          {
            const exprt *c = &op;
            while(c->id() == ID_typecast)
              c = &to_typecast_expr(*c).op();
            if(!c->is_constant())
              continue;
            const auto v = numeric_cast<mp_integer>(to_constant_expr(*c));
            if(v.has_value() && *v > 0 && ghost_bounds.size() < 6)
            {
              ghost_bounds.insert(*v);
              ghost_bounds.insert(*v + 1);
            }
          }
        });
    }
  }
  // the counted sites: x = x + k of a protected global location x (a
  // variable, or a field of a struct variable) that no progress counter
  // counts
  std::set<irep_idt> counted;
  for(const auto &counter : counters)
    counted.insert(counter.location);
  auto key_of_lvalue = [this](const exprt &lvalue) -> irep_idt
  {
    if(lvalue.id() == ID_symbol)
      return to_symbol_expr(lvalue).identifier();
    if(
      lvalue.id() == ID_member &&
      to_member_expr(lvalue).struct_op().id() == ID_symbol)
    {
      return field_key(
        to_symbol_expr(to_member_expr(lvalue).struct_op()).identifier(),
        to_member_expr(lvalue).get_component_name());
    }
    if(lvalue.id() == ID_dereference)
    {
      const auto targets =
        pointer_targets(to_dereference_expr(lvalue).pointer());
      if(targets.size() == 1 && is_global(*targets.begin()))
      {
        const irep_idt target = *targets.begin();
        if(ns.lookup(target).type == lvalue.type())
          return target;
      }
    }
    return {};
  };
  struct sitet
  {
    goto_programt::instructiont *instruction;
    irep_idt key;
    mp_integer step;
    irep_idt mutex;
    irep_idt function;
  };
  std::vector<sitet> sites;
  for(auto &f : functions)
  {
    if(!is_program_function(f.first) || ghost_runners.count(f.first) == 0)
      continue;
    for(auto &instruction : f.second.body.instructions)
    {
      if(!instruction.is_assign())
        continue;
      const exprt &lhs = instruction.assign_lhs();
      if(lhs.type().id() != ID_signedbv && lhs.type().id() != ID_unsignedbv)
        continue;
      const irep_idt key = key_of_lvalue(lhs);
      if(key.empty() || counted.count(key) != 0)
        continue;
      const auto mutex = protected_by.find(key);
      if(
        mutex == protected_by.end() || excluded.count(mutex->second) != 0 ||
        excluded.count(split_key(mutex->second).first) != 0)
      {
        continue;
      }
      const auto step = constant_step(lhs, instruction.assign_rhs());
      if(!step.has_value() || *step == 0)
        continue;
      sites.push_back({&instruction, key, *step, mutex->second, f.first});
      // (wider than the counted locations: the facts bound the totals by
      // their type's range only, which then bounds no location)
      ghost_width =
        std::max(ghost_width, to_bitvector_type(lhs.type()).get_width() + 2);
    }
  }
  // (one total per location and step)
  std::map<std::pair<irep_idt, mp_integer>, std::size_t> total_of;
  for(const auto &site : sites)
  {
    auto found = total_of.find({site.key, site.step});
    if(found == total_of.end())
    {
      if(totals.size() >= max_totals)
        continue;
      const std::string name =
        key_name(site.key) + (site.step > 0 ? " += " : " -= ") +
        integer2string(site.step > 0 ? site.step : -site.step);
      found = total_of
                .emplace(
                  std::make_pair(site.key, site.step),
                  new_total(name, site.key, site.step, site.mutex, {}))
                .first;
    }
    totalt &t = totals[found->second];
    t.main_only = t.main_only && main_only(site.function);
    const auto &r = ghost_runners.at(site.function);
    t.runners.insert(r.begin(), r.end());
    // (marked: the instrumentation that comes before may move it, see
    // instrument_ghost_counts)
    site.instruction->source_location_nonconst().set(
      total_site_mark, std::to_string(found->second));
  }
}

bool thread_modulart::main_only(const irep_idt &function) const
{
  const auto r = ghost_runners.find(function);
  return r != ghost_runners.end() && r->second == std::set<irep_idt>{"main"};
}

std::size_t thread_modulart::new_total(
  const std::string &name,
  const irep_idt &location,
  const mp_integer &step,
  const irep_idt &mutex,
  const irep_idt &tag)
{
  const signedbv_typet type{ghost_width};
  const std::string n = std::to_string(totals.size());
  auto add_symbol = [&](const std::string &kind, bool per_thread)
  {
    // (not __CPROVER_: DFCC's loop contracts havoc them, as the loops
    // write them; see is_global)
    const irep_idt id = ghost_count_prefix + kind + "$" + n;
    symbolt symbol{id, type, ID_C};
    symbol.base_name = id;
    symbol.pretty_name = kind + "(" + name + ")";
    symbol.is_static_lifetime = true;
    symbol.is_lvalue = true;
    symbol.is_thread_local = per_thread;
    symbol.value = from_integer(0, type);
    goto_model.symbol_table.add(symbol);
    return symbol.symbol_expr();
  };
  totalt t{
    add_symbol("total", false),
    add_symbol("own", true),
    add_symbol("snapshot", true),
    location,
    step,
    mutex};
  t.main_only = true;
  t.name = name;
  t.tag = tag;
  totals.push_back(t);
  return totals.size() - 1;
}

exprt thread_modulart::total_mutex(
  const totalt &t,
  const source_locationt &location) const
{
  const typet void_pointer = pointer_type(empty_typet{});
  if(t.tag.empty())
  {
    exprt mutex = key_lvalue(t.mutex);
    mutex.add_source_location() = location;
    return typecast_exprt{address_of_exprt{mutex}, void_pointer};
  }
  const symbol_exprt &object = tracked.at(t.tag);
  const struct_typet &type = ns.follow_tag(struct_tag_typet{t.tag});
  return typecast_exprt{
    address_of_exprt{member_exprt{
      dereference_exprt{object}, t.mutex, type.get_component(t.mutex).type()}},
    void_pointer};
}

void thread_modulart::add_heap_ghost_counts()
{
  if(!ghost_counts_apply)
    return;
  auto &functions = goto_model.goto_functions.function_map;
  // (all acquisitions of the objects' mutexes are known: the heap's)
  for(const auto &f : functions)
  {
    if(!is_program_function(f.first))
      continue;
    for(const auto &instruction : f.second.body.instructions)
    {
      const auto call = lock_call(instruction);
      if(!call.has_value() || call->operation == lock_operationt::RELEASE)
        continue;
      const exprt &mutex = call->lock;
      if(mutex_of(mutex).has_value())
        continue;
      if(!heap.lock_functions(typecast_exprt::conditional_cast(
           mutex, pointer_type(empty_typet{}))))
      {
        log.debug() << instruction.source_location()
                    << ": --thread-modular-infer: no ghost counts of pool "
                       "objects, as the pass does not know the mutex of this "
                       "lock"
                    << messaget::eom;
        return;
      }
    }
  }
  // the counted sites: p->x = p->x + k of a field x of a struct tag that a
  // mutex field protects
  struct sitet
  {
    goto_programt::instructiont *instruction;
    irep_idt tag;
    irep_idt field;
    mp_integer step;
    irep_idt mutex;
    irep_idt function;
    bool unlocked;
    /// (see totalt::modulus)
    irep_idt modulus;
  };
  std::vector<sitet> sites;
  for(auto &f : functions)
  {
    if(!is_program_function(f.first) || ghost_runners.count(f.first) == 0)
      continue;
    for(auto &instruction : f.second.body.instructions)
    {
      if(!instruction.is_assign())
        continue;
      const exprt &lhs = instruction.assign_lhs();
      if(
        (lhs.type().id() != ID_signedbv && lhs.type().id() != ID_unsignedbv) ||
        to_bitvector_type(lhs.type()).get_width() + 2 > ghost_width ||
        lhs.id() != ID_member ||
        to_member_expr(lhs).struct_op().id() != ID_dereference ||
        to_member_expr(lhs).struct_op().type().id() != ID_struct_tag)
      {
        continue;
      }
      const irep_idt &tag =
        to_struct_tag_type(to_member_expr(lhs).struct_op().type())
          .get_identifier();
      const irep_idt &field = to_member_expr(lhs).get_component_name();
      // (of a field with a phase, which main writes without the mutex
      // before the phase's flag is set: main's updates, which have totals
      // of their own, and the threads', under the mutex; not those of
      // functions that both run)
      const auto mutex = heap.protecting_mutex(tag, field, true);
      if(!mutex.has_value())
        continue;
      const bool phase = heap.has_phase(tag, field);
      const bool unlocked = phase && main_only(f.first);
      if(phase && !unlocked && ghost_runners.at(f.first).count("main") != 0)
      {
        continue;
      }
      auto step = constant_step(lhs, instruction.assign_rhs());
      irep_idt modulus;
      if(!step.has_value())
      {
        const auto modular = modular_step(lhs, instruction.assign_rhs());
        if(modular.has_value())
        {
          step = modular->first;
          modulus = modular->second;
        }
      }
      if(!step.has_value() || *step == 0)
        continue;
      sites.push_back(
        {&instruction, tag, field, *step, *mutex, f.first, unlocked, modulus});
    }
  }
  // (the advances of a ring buffer's index count only with another index
  // that wraps around the same size: the ring's relation relates them)
  std::map<std::tuple<irep_idt, irep_idt, irep_idt>, std::set<irep_idt>>
    wrapping_fields;
  for(const auto &site : sites)
  {
    if(!site.modulus.empty())
      wrapping_fields[{site.tag, site.mutex, site.modulus}].insert(site.field);
  }
  std::
    map<std::tuple<irep_idt, irep_idt, mp_integer, bool, irep_idt>, std::size_t>
      total_of;
  // the functions of each total's sites
  std::map<std::size_t, std::set<irep_idt>> site_functions;
  for(const auto &site : sites)
  {
    if(
      !site.modulus.empty() &&
      wrapping_fields.at({site.tag, site.mutex, site.modulus}).size() < 2)
    {
      continue;
    }
    auto found = total_of.find(
      {site.tag, site.field, site.step, site.unlocked, site.modulus});
    if(found == total_of.end())
    {
      if(totals.size() >= max_totals)
        continue;
      if(tracked.count(site.tag) == 0)
      {
        // (__CPROVER_: no global pointer of the program's, which
        // heap_protectiont::publish publishes)
        const irep_idt id = CPROVER_PREFIX "thread_modular_tracked$" +
                            id2string(ns.lookup(site.tag).base_name);
        const pointer_typet type = pointer_type(struct_tag_typet{site.tag});
        symbolt symbol{id, type, ID_C};
        symbol.base_name = id;
        symbol.pretty_name = id;
        symbol.is_static_lifetime = true;
        symbol.is_lvalue = true;
        symbol.value = null_pointer_exprt{type};
        goto_model.symbol_table.add(symbol);
        tracked.emplace(site.tag, symbol.symbol_expr());
      }
      const std::string prefix = id2string(ns.lookup(site.tag).base_name) + ".";
      const std::string name =
        prefix + id2string(site.field) + (site.step > 0 ? " += " : " -= ") +
        integer2string(site.step > 0 ? site.step : -site.step) +
        (site.modulus.empty() ? ""
                              : " around " + prefix + id2string(site.modulus));
      found =
        total_of
          .emplace(
            std::make_tuple(
              site.tag, site.field, site.step, site.unlocked, site.modulus),
            new_total(
              name + (site.unlocked ? " by main" : ""),
              site.field,
              site.step,
              site.mutex,
              site.tag))
          .first;
      totals[found->second].unlocked = site.unlocked;
      totals[found->second].modulus = site.modulus;
    }
    totalt &t = totals[found->second];
    t.main_only = t.main_only && main_only(site.function);
    const auto &r = ghost_runners.at(site.function);
    t.runners.insert(r.begin(), r.end());
    site_functions[found->second].insert(site.function);
    site.instruction->source_location_nonconst().set(
      total_site_mark, std::to_string(found->second));
  }
  // the lock invariants' candidates: of the tracked object, x == 0 + k1*A1
  // + ... (in unsigned arithmetic of x's width: modulo, as the updates;
  // not of the fields that wrap around a size)
  std::map<std::tuple<irep_idt, irep_idt, irep_idt>, std::vector<std::size_t>>
    of_field;
  std::set<std::tuple<irep_idt, irep_idt, irep_idt>> wrapping;
  for(std::size_t i = 0; i < totals.size(); ++i)
  {
    if(!totals[i].tag.empty())
    {
      const auto key =
        std::make_tuple(totals[i].tag, totals[i].mutex, totals[i].location);
      of_field[key].push_back(i);
      if(!totals[i].modulus.empty())
        wrapping.insert(key);
    }
  }
  for(const auto &key : wrapping)
    of_field.erase(key);
  for(const auto &entry : of_field)
  {
    const auto &[tag, mutex, field] = entry.first;
    const std::string prefix = id2string(ns.lookup(tag).base_name) + ".";
    // (of a field with a phase: while its flag is not 0, after which main
    // no longer updates it)
    const irep_idt flag = heap.phase_flag(tag, field);
    std::string text = prefix + id2string(field) + " == 0";
    if(!flag.empty())
      text = "while " + prefix + id2string(flag) + " != 0, " + text;
    for(const auto i : entry.second)
      text += " + " + integer2string(totals[i].step) + "*" + totals[i].name;
    const symbol_exprt object = tracked.at(tag);
    const std::vector<std::size_t> terms = entry.second;
    heap.add_candidate(
      tag,
      mutex,
      text,
      [this, tag = tag, field = field, flag, object, terms](const exprt &self)
      {
        const struct_typet &type = ns.follow_tag(struct_tag_typet{tag});
        const member_exprt x{
          dereference_exprt{self}, field, type.get_component(field).type()};
        const unsignedbv_typet modulo{to_bitvector_type(x.type()).get_width()};
        exprt sum = from_integer(0, modulo);
        for(const auto i : terms)
        {
          const totalt &t = totals[i];
          const mp_integer k = t.step < 0 ? -t.step : t.step;
          exprt product = typecast_exprt{t.total, modulo};
          if(k != 1)
            product = mult_exprt{from_integer(k, modulo), product};
          sum = t.step < 0 ? exprt{minus_exprt{sum, product}}
                           : exprt{plus_exprt{sum, product}};
        }
        exprt::operandst disjuncts{
          notequal_exprt{self, object},
          equal_exprt{typecast_exprt{x, modulo}, sum}};
        if(!flag.empty())
        {
          const member_exprt f{
            dereference_exprt{self}, flag, type.get_component(flag).type()};
          disjuncts.push_back(equal_exprt{f, from_integer(0, f.type())});
        }
        return disjunction(disjuncts);
      });
  }
  // conditional candidates of the tracked object's mutexes: "once total(g)
  // != 0, x == 0", for the totals g of the threads' updates (such as of
  // the threads' leaving) and the counted fields x; "once total(g) != 0,
  // f != 0", for the flags f (the fields that the program assigns only
  // constants, such as the shutdown that the threads need to leave); and
  // "while f is c, total(i) == 0", for the constants c other than 0
  std::set<std::pair<irep_idt, irep_idt>> mutexes;
  for(const auto &t : totals)
  {
    if(!t.tag.empty())
      mutexes.emplace(t.tag, t.mutex);
  }
  auto constants = [this](const exprt &e, std::set<mp_integer> &dest)
  {
    std::vector<exprt> work{simplify_expr(e, ns)};
    while(!work.empty())
    {
      exprt v = work.back();
      work.pop_back();
      while(v.id() == ID_typecast)
        v = to_typecast_expr(v).op();
      if(v.id() == ID_if)
      {
        work.push_back(to_if_expr(v).true_case());
        work.push_back(to_if_expr(v).false_case());
        continue;
      }
      const auto c = v.is_constant()
                       ? numeric_cast<mp_integer>(to_constant_expr(v))
                       : std::optional<mp_integer>{};
      if(!c.has_value() || dest.size() >= 4)
        return false;
      dest.insert(*c);
    }
    return true;
  };
  for(const auto &[tag, mutex] : mutexes)
  {
    const struct_typet &type = ns.follow_tag(struct_tag_typet{tag});
    const symbol_exprt object = tracked.at(tag);
    const std::string prefix = id2string(ns.lookup(tag).base_name) + ".";
    std::set<irep_idt> counted;
    std::vector<std::size_t> of_mutex, of_threads;
    for(std::size_t i = 0; i < totals.size(); ++i)
    {
      if(totals[i].tag != tag || totals[i].mutex != mutex)
        continue;
      counted.insert(totals[i].location);
      of_mutex.push_back(i);
      if(totals[i].runners.count("main") == 0)
        of_threads.push_back(i);
    }
    std::map<irep_idt, std::set<mp_integer>> flags;
    for(const auto &field : heap.fields_of(tag, mutex))
    {
      const typet &field_type = type.get_component(field).type();
      if(
        counted.count(field) != 0 ||
        (field_type.id() != ID_signedbv && field_type.id() != ID_unsignedbv &&
         field_type.id() != ID_c_bool))
      {
        continue;
      }
      std::set<mp_integer> values;
      bool only_constants = true;
      for(const auto &f : functions)
      {
        for(const auto &instruction : f.second.body.instructions)
        {
          if(!instruction.is_assign())
            continue;
          const exprt &lhs = instruction.assign_lhs();
          if(
            lhs.id() == ID_member &&
            to_member_expr(lhs).get_component_name() == field &&
            to_member_expr(lhs).struct_op().type() == struct_tag_typet{tag})
          {
            only_constants =
              only_constants && constants(instruction.assign_rhs(), values);
          }
        }
      }
      if(only_constants && !values.empty())
        flags.emplace(field, values);
    }
    auto member = [&type](const exprt &self, const irep_idt &field)
    {
      return member_exprt{
        dereference_exprt{self}, field, type.get_component(field).type()};
    };
    for(const auto g : of_threads)
    {
      const totalt &t = totals[g];
      const exprt zero = from_integer(0, t.total.type());
      for(const auto &x : counted)
      {
        heap.add_candidate(
          tag,
          mutex,
          "once total(" + t.name + ") != 0, " + prefix + id2string(x) + " == 0",
          [&, x = x](const exprt &self)
          {
            const member_exprt field = member(self, x);
            return disjunction(
              {notequal_exprt{self, object},
               equal_exprt{t.total, zero},
               equal_exprt{field, from_integer(0, field.type())}});
          });
      }
      for(const auto &flag : flags)
      {
        heap.add_candidate(
          tag,
          mutex,
          "once total(" + t.name + ") != 0, " + prefix + id2string(flag.first) +
            " != 0",
          [&, f = flag.first](const exprt &self)
          {
            const member_exprt field = member(self, f);
            return disjunction(
              {notequal_exprt{self, object},
               equal_exprt{t.total, zero},
               notequal_exprt{field, from_integer(0, field.type())}});
          });
      }
    }
    for(const auto &flag : flags)
    {
      for(const auto &c : flag.second)
      {
        if(c == 0)
          continue;
        for(const auto i : of_mutex)
        {
          const totalt &t = totals[i];
          // (not of main's updates without the mutex)
          if(t.unlocked)
            continue;
          heap.add_candidate(
            tag,
            mutex,
            "while " + prefix + id2string(flag.first) + " is " +
              integer2string(c) + ", total(" + t.name + ") == 0",
            [&, f = flag.first, c = c](const exprt &self)
            {
              const member_exprt field = member(self, f);
              return disjunction(
                {notequal_exprt{self, object},
                 notequal_exprt{field, from_integer(c, field.type())},
                 equal_exprt{t.total, from_integer(0, t.total.type())}});
            });
        }
      }
    }
    // of a ring buffer, the indices t and h that wrap around the same size
    // n, with the totals T and H of their advances by 1: "t == h + (T - H)
    // around n" (t == h + d or t + n == h + d, with d = T - H), and "0 <= T
    // - H < n" (or <= n, as some rings fill all n elements). With both,
    // h == t means T == H, and h != t means T > H (as when a flag says that
    // the ring is not empty).
    for(const auto a : of_mutex)
    {
      for(const auto b : of_mutex)
      {
        const totalt &ta = totals[a];
        const totalt &tb = totals[b];
        if(
          ta.modulus.empty() || ta.modulus != tb.modulus ||
          ta.location == tb.location || ta.step != 1 || tb.step != 1 ||
          ta.unlocked || tb.unlocked)
        {
          continue;
        }
        const std::string d = "total(" + ta.name + ") - total(" + tb.name + ")";
        const typet &wide = ta.total.type();
        auto field = [&](const exprt &self, const irep_idt &name)
        { return typecast_exprt::conditional_cast(member(self, name), wide); };
        heap.add_candidate(
          tag,
          mutex,
          prefix + id2string(ta.location) + " == " + prefix +
            id2string(tb.location) + " + (" + d + ") around " + prefix +
            id2string(ta.modulus),
          [&](const exprt &self)
          {
            const exprt end = plus_exprt{
              field(self, tb.location), minus_exprt{ta.total, tb.total}};
            const exprt t = field(self, ta.location);
            return disjunction(
              {notequal_exprt{self, object},
               equal_exprt{t, end},
               equal_exprt{plus_exprt{t, field(self, ta.modulus)}, end}});
          });
        for(const irep_idt &relation : {ID_lt, ID_le})
        {
          heap.add_candidate(
            tag,
            mutex,
            "0 <= " + d + (relation == ID_lt ? " < " : " <= ") + prefix +
              id2string(ta.modulus),
            [&](const exprt &self)
            {
              const minus_exprt difference{ta.total, tb.total};
              return or_exprt{
                notequal_exprt{self, object},
                and_exprt{
                  binary_relation_exprt{
                    difference, ID_ge, from_integer(0, wide)},
                  binary_relation_exprt{
                    difference, relation, field(self, ta.modulus)}}};
            });
        }
      }
    }
    // "total(i) == total(j)" of the totals of the mutex whose sites the
    // threads may run in the same critical sections (such as a ring
    // buffer's head's advance and the count of busy threads: their sites
    // are in the same functions), which the global candidates cannot say:
    // they are asserted after each update, between which the totals differ
    for(std::size_t x = 0; x < of_mutex.size(); ++x)
    {
      for(std::size_t y = x + 1; y < of_mutex.size(); ++y)
      {
        const totalt &ti = totals[of_mutex[x]];
        const totalt &tj = totals[of_mutex[y]];
        if(
          ti.unlocked || tj.unlocked ||
          site_functions[of_mutex[x]] != site_functions[of_mutex[y]])
        {
          continue;
        }
        heap.add_candidate(
          tag,
          mutex,
          "total(" + ti.name + ") == total(" + tj.name + ")",
          [&](const exprt &self)
          {
            return or_exprt{
              notequal_exprt{self, object}, equal_exprt{ti.total, tj.total}};
          });
      }
    }
  }
}

void thread_modulart::add_ghost_count_candidates()
{
  if(totals.empty())
    return;
  // the starts of threads (of the start routines that pthread_create
  // starts directly, by the functions that call it)
  for(const auto &f : goto_model.goto_functions.function_map)
  {
    if(!is_program_function(f.first) || ghost_runners.count(f.first) == 0)
      continue;
    for(const auto &instruction : f.second.body.instructions)
    {
      if(
        called_function(instruction) != "pthread_create" ||
        instruction.call_arguments().size() != 4)
      {
        continue;
      }
      const irep_idt start = start_routine(instruction.call_arguments()[2]);
      if(start.empty())
        continue;
      auto found = start_totals.find(start);
      if(found == start_totals.end())
      {
        if(totals.size() >= max_totals + 2)
          continue;
        found = start_totals
                  .emplace(
                    start,
                    new_total(
                      "start " + id2string(ns.lookup(start).base_name),
                      start,
                      0,
                      {},
                      {}))
                  .first;
        totals[found->second].runners.insert(start);
      }
      totals[found->second].main_only =
        totals[found->second].main_only && main_only(f.first);
    }
  }
  const irep_idt key = "ghost_counts";
  const signedbv_typet type{ghost_width};
  // (the end rule: only main starts threads)
  ghost_end_rule = true;
  for(const auto &f : goto_model.goto_functions.function_map)
  {
    if(!is_program_function(f.first) || ghost_runners.count(f.first) == 0)
      continue;
    for(const auto &instruction : f.second.body.instructions)
    {
      if(
        called_function(instruction) == "pthread_create" && !main_only(f.first))
        ghost_end_rule = false;
    }
  }
  for(std::size_t i = 0; i < totals.size(); ++i)
  {
    for(std::size_t j = 0; j < totals.size(); ++j)
    {
      if(i == j)
        continue;
      const totalt &a = totals[i];
      const totalt &b = totals[j];
      // (of the contributions of a thread that runs both: the thread
      // invariant)
      bool common = false;
      for(const auto &root : a.runners)
        common = common || (root != "main" && b.runners.count(root) != 0);
      if(common)
      {
        const std::string text = "own(" + a.name + ") >= own(" + b.name + ")";
        thread_invariants.push_back(
          {text,
           candidate_symbol(key, text),
           binary_relation_exprt{a.own, ID_ge, b.own},
           binary_relation_exprt{
             minus_exprt{a.snapshot, b.snapshot},
             ID_ge,
             minus_exprt{a.own, b.own}},
           {i, j}});
        if(ghost_end_rule && i < j)
        {
          const std::string end =
            "at its end, own(" + a.name + ") == own(" + b.name + ")";
          end_invariants.push_back(
            {end,
             candidate_symbol(key, end),
             equal_exprt{a.own, b.own},
             equal_exprt{
               minus_exprt{a.snapshot, a.own}, minus_exprt{b.snapshot, b.own}},
             {i, j}});
        }
      }
      // (not a start's total below another: rarely an invariant)
      if(a.step == 0)
        continue;
      const std::string text = "total(" + a.name + ") <= total(" + b.name + ")";
      global_invariants.push_back(
        {text,
         candidate_symbol(key, text),
         binary_relation_exprt{a.snapshot, ID_le, b.snapshot},
         nil_exprt{},
         {i, j}});
    }
    // (the bounds of main's totals and of the starts': those of the threads'
    // totals follow from the pairs)
    for(const auto &c : ghost_bounds)
    {
      const totalt &a = totals[i];
      if(!a.main_only && a.step != 0)
        continue;
      const std::string text = "total(" + a.name + ") <= " + integer2string(c);
      global_invariants.push_back(
        {text,
         candidate_symbol(key, text),
         binary_relation_exprt{a.snapshot, ID_le, from_integer(c, type)},
         nil_exprt{},
         {i}});
    }
  }
  std::size_t of_main = 0;
  for(const auto &t : totals)
    of_main += t.main_only ? 1 : 0;
  log.status() << "--thread-modular-infer: ghost counts: " << totals.size()
               << " totals (" << of_main << " of main), "
               << thread_invariants.size() << " thread, "
               << end_invariants.size() << " end and "
               << global_invariants.size() << " global candidate invariants"
               << messaget::eom;
}

void thread_modulart::assert_end_invariants(
  const source_locationt &location,
  goto_programt &dest) const
{
  for(const auto &c : end_invariants)
  {
    source_locationt property = location;
    property.set_property_class("candidate");
    property.set_comment("candidate invariant: " + c.text);
    dest.add(goto_programt::make_assertion(
      or_exprt{not_exprt{c.on}, c.condition}, property));
  }
}

void thread_modulart::havoc_totals(
  const irep_idt &mutex,
  const source_locationt &location,
  goto_programt &dest)
{
  for(const auto &t : totals)
  {
    if(!mutex.empty() && (t.mutex != mutex || !t.tag.empty()))
      continue;
    auto skip = dest.add(goto_programt::make_incomplete_goto(
      t.main_only ? exprt{typecast_exprt{main_flag(), bool_typet{}}}
                  : exprt{false_exprt{}},
      location));
    havoc_total(t, location, dest);
    skip->complete_goto(dest.add(goto_programt::make_skip(location)));
  }
}

void thread_modulart::havoc_total(
  const totalt &t,
  const source_locationt &location,
  goto_programt &dest) const
{
  // (a total never decreases: the thread's view, which the total was when
  // the thread last saw it, plus the thread's contributions since, is at
  // most the total; the snapshot holds the view meanwhile, and the new view
  // after)
  dest.add(goto_programt::make_assignment(t.snapshot, t.total, location));
  dest.add(goto_programt::make_assignment(
    t.total, side_effect_expr_nondett{t.total.type(), location}, location));
  dest.add(goto_programt::make_assumption(
    binary_relation_exprt{t.total, ID_ge, t.snapshot}, location));
  assume_total_bounds(t, location, dest);
  dest.add(goto_programt::make_assignment(t.snapshot, t.total, location));
}

void thread_modulart::assume_total_bounds(
  const totalt &t,
  const source_locationt &location,
  goto_programt &dest) const
{
  for(const auto &c : global_invariants)
  {
    if(c.mentions.size() != 1)
      continue;
    const totalt &bounded = totals[*c.mentions.begin()];
    if(bounded.total != t.total)
      continue;
    exprt condition = c.condition;
    replace_expr(t.snapshot, t.total, condition);
    dest.add(goto_programt::make_assumption(
      or_exprt{not_exprt{c.on}, condition}, location));
  }
}

void thread_modulart::havoc_heap_totals(
  const exprt &mutex,
  const source_locationt &location,
  goto_programt &dest)
{
  for(const auto &t : totals)
  {
    if(t.tag.empty())
      continue;
    exprt::operandst kept{notequal_exprt{mutex, total_mutex(t, location)}};
    if(t.main_only)
      kept.push_back(typecast_exprt{main_flag(), bool_typet{}});
    auto skip = dest.add(
      goto_programt::make_incomplete_goto(disjunction(kept), location));
    havoc_total(t, location, dest);
    skip->complete_goto(dest.add(goto_programt::make_skip(location)));
  }
}

void thread_modulart::snapshot_facts(
  const irep_idt &function_id,
  const source_locationt &location,
  goto_programt &dest)
{
  if(totals.empty())
    return;
  const typet void_pointer = pointer_type(empty_typet{});
  // (no other thread runs: the views are exact)
  const symbolt &alone = get_fresh_aux_symbol(
    c_bool_type(),
    id2string(function_id),
    "alone",
    location,
    ID_C,
    goto_model.symbol_table);
  dest.add(goto_programt::make_decl(alone.symbol_expr(), location));
  dest.add(goto_programt::make_function_call(
    code_function_callt{
      alone.symbol_expr(),
      runtime_function("thread_modular_untracked", c_bool_type(), {}, location),
      {}},
    location));
  for(const auto &t : totals)
  {
    dest.add(goto_programt::make_assignment(t.snapshot, t.total, location));
    exprt::operandst exact{typecast_exprt{alone.symbol_expr(), bool_typet{}}};
    if(t.main_only)
      exact.push_back(typecast_exprt{main_flag(), bool_typet{}});
    std::optional<symbol_exprt> kept;
    if(!t.mutex.empty() && !t.unlocked)
    {
      const symbolt &k = get_fresh_aux_symbol(
        c_bool_type(),
        id2string(function_id),
        "total_kept",
        location,
        ID_C,
        goto_model.symbol_table);
      kept = k.symbol_expr();
      dest.add(goto_programt::make_decl(*kept, location));
      dest.add(goto_programt::make_function_call(
        code_function_callt{
          *kept,
          runtime_function(
            "thread_modular_kept",
            c_bool_type(),
            {code_typet::parametert{void_pointer}},
            location),
          {total_mutex(t, location)}},
        location));
      exact.push_back(typecast_exprt{*kept, bool_typet{}});
    }
    auto skip = dest.add(
      goto_programt::make_incomplete_goto(disjunction(exact), location));
    dest.add(goto_programt::make_assignment(
      t.snapshot,
      side_effect_expr_nondett{t.snapshot.type(), location},
      location));
    skip->complete_goto(dest.add(goto_programt::make_skip(location)));
    if(kept.has_value())
      dest.add(goto_programt::make_dead(*kept, location));
    // (where the view is not exact, the total is at least the view, a value
    // that it had, see havoc_total)
    dest.add(goto_programt::make_assumption(
      and_exprt{
        binary_relation_exprt{t.own, ID_ge, from_integer(0, t.own.type())},
        binary_relation_exprt{t.own, ID_le, t.snapshot},
        binary_relation_exprt{t.total, ID_le, t.snapshot}},
      location));
  }
  for(const auto &c : thread_invariants)
  {
    dest.add(goto_programt::make_assumption(
      or_exprt{not_exprt{c.on}, c.sum}, location));
  }
  for(const auto &c : global_invariants)
  {
    dest.add(goto_programt::make_assumption(
      or_exprt{not_exprt{c.on}, c.condition}, location));
  }
  // (the end rule: alone, main has joined all other threads, which have
  // ended)
  for(const auto &c : end_invariants)
  {
    dest.add(goto_programt::make_assumption(
      disjunction(
        {not_exprt{typecast_exprt{alone.symbol_expr(), bool_typet{}}},
         not_exprt{c.on},
         c.sum}),
      location));
  }
  dest.add(goto_programt::make_dead(alone.symbol_expr(), location));
}

void thread_modulart::update_total(
  std::size_t i,
  bool own,
  const irep_idt &function_id,
  const source_locationt &location,
  goto_programt &before,
  goto_programt &after)
{
  const totalt &t = totals[i];
  snapshot_facts(function_id, location, before);
  const exprt one = from_integer(1, t.total.type());
  after.add(goto_programt::make_assignment(
    t.total, plus_exprt{t.total, one}, location));
  if(own)
  {
    after.add(
      goto_programt::make_assignment(t.own, plus_exprt{t.own, one}, location));
  }
  after.add(goto_programt::make_assignment(t.snapshot, t.total, location));
  auto check = [&](const ghost_candidatet &c)
  {
    if(c.mentions.count(i) == 0)
      return;
    source_locationt property = location;
    property.set_property_class("candidate");
    property.set_comment("candidate invariant: " + c.text);
    after.add(goto_programt::make_assertion(
      or_exprt{not_exprt{c.on}, c.condition}, property));
  };
  if(own)
  {
    for(const auto &c : thread_invariants)
      check(c);
  }
  for(const auto &c : global_invariants)
    check(c);
}

void thread_modulart::instrument_ghost_counts(
  const irep_idt &function_id,
  goto_programt &body)
{
  if(totals.empty())
    return;
  for(auto it = body.instructions.begin(); it != body.instructions.end(); ++it)
  {
    // (the end invariants, where a thread ends)
    if(
      called_function(*it) == "pthread_exit" && !end_invariants.empty() &&
      !main_only(function_id))
    {
      goto_programt end;
      assert_end_invariants(it->source_location(), end);
      const std::size_t n = end.instructions.size();
      body.insert_before_swap(it, end);
      std::advance(it, n);
      continue;
    }
    const irep_idt mark = it->source_location().get(total_site_mark);
    if(mark.empty())
      continue;
    it->source_location_nonconst().remove(total_site_mark);
    const std::size_t i = std::stoul(id2string(mark));
    // (not a copy of its location)
    const auto step = [&]() -> std::optional<mp_integer>
    {
      if(!totals.at(i).modulus.empty())
      {
        const auto modular = modular_step(it->assign_lhs(), it->assign_rhs());
        if(!modular.has_value() || modular->second != totals.at(i).modulus)
          return {};
        return modular->first;
      }
      return constant_step(it->assign_lhs(), it->assign_rhs());
    };
    if(!it->is_assign() || step() != totals.at(i).step)
      continue;
    const source_locationt location = ghost_location(it->source_location());
    goto_programt before, after;
    update_total(i, true, function_id, location, before, after);
    // (of a field of a pool object: of the tracked one only)
    const totalt &t = totals[i];
    if(!t.tag.empty())
    {
      const exprt &lhs = it->assign_lhs();
      const exprt &pointer =
        to_dereference_expr(to_member_expr(lhs).struct_op()).pointer();
      const exprt other = notequal_exprt{
        typecast_exprt::conditional_cast(pointer, tracked.at(t.tag).type()),
        tracked.at(t.tag)};
      for(goto_programt *p : {&before, &after})
      {
        p->insert_before(
          p->instructions.begin(),
          goto_programt::make_incomplete_goto(other, location));
        auto skip = p->add(goto_programt::make_skip(location));
        p->instructions.front().complete_goto(skip);
      }
    }
    const std::size_t n = before.instructions.size();
    const std::size_t m = after.instructions.size();
    body.insert_before_swap(it, before);
    std::advance(it, n);
    body.destructive_insert(std::next(it), after);
    std::advance(it, m);
  }
}

void thread_modulart::operator()(bool modular, bool infer)
{
  bool invariants = false;
  for(const auto &f : goto_model.goto_functions.function_map)
  {
    for(const auto &instruction : f.second.body.instructions)
    {
      if(called_function(instruction) == CPROVER_PREFIX "lock_invariant")
        invariants = true;
    }
  }
  if(!modular)
    remove_ticket_lock_declarations();
  if(!invariants && !modular)
    return;
  program_invariants = invariants;
  // (the instructions of builtins such as __atomic_fetch_add have no
  // source location, which the instrumentation copies: its properties
  // then have no class, so that Houdini took candidates for assertions,
  // and the calls of the runtime's functions failed linking, which needs
  // their symbols to have locations)
  for(auto &f : goto_model.goto_functions.function_map)
  {
    for(auto &instruction : f.second.body.instructions)
    {
      if(instruction.source_location().is_nil())
      {
        source_locationt location;
        location.set_function(f.first);
        instruction.source_location_nonconst() = location;
      }
    }
  }
  goto_model.goto_functions.update();
  if(modular)
  {
    sequentialise_create_join();
    goto_model.goto_functions.update();
    specialise_pointer_locks();
    find_ticket_locks();
    goto_model.goto_functions.update();
    find_dead_functions();
    find_emulated_locks();
    find_thread_functions();
    if(infer)
    {
      // (the increments through pointers to one global variable count)
      compute_points_to();
      add_progress_counters();
      goto_model.goto_functions.update();
    }
    compute_points_to();
    find_owned_locks();
    find_before_threads();
    find_thread_accesses();
    if(infer && !race_mode)
    {
      add_implicit_atomic_sections();
      goto_model.goto_functions.update();
    }
    find_private_variables();
    if(infer)
    {
      infer_invariants();
      own_counted_parts();
      heap.infer(thread_functions);
      add_heap_ghost_counts();
      add_ghost_count_candidates();
    }
  }
  if(infer)
  {
    declare_invariants();
    add_loop_lock_invariants();
  }
  static_dispatch = modular && infer && !invariants;
  // (what the runtime needs to look at: lock invariants of the program's
  // own, which have no havoc functions, and of the atomic sections; in
  // thread-local variables, whose values symex knows)
  for(const auto &flag :
      {std::make_pair(
         CPROVER_PREFIX "thread_modular_user_invariants", invariants),
       std::make_pair(
         CPROVER_PREFIX "thread_modular_atomics_used",
         atomic_used || invariants),
       std::make_pair(CPROVER_PREFIX "thread_modular_race_mode", race_mode)})
  {
    if(goto_model.symbol_table.has_symbol(flag.first))
      continue;
    symbolt symbol{flag.first, c_bool_type(), ID_C};
    symbol.base_name = flag.first;
    symbol.pretty_name = flag.first;
    symbol.is_static_lifetime = true;
    symbol.is_thread_local = true;
    symbol.is_lvalue = true;
    symbol.value = from_integer(flag.second ? 1 : 0, c_bool_type());
    goto_model.symbol_table.add(symbol);
  }
  for(auto &f : goto_model.goto_functions.function_map)
  {
    if(!is_program_function(f.first) || !f.second.body_available())
      continue;
    goto_programt &body = f.second.body;
    if(infer)
      assert_monotonic(f.first, body);
    if(modular)
    {
      instantiate_element_reads(f.first, body);
      own_allocations(body);
      assert_gate_releases(f.first, body);
      check_accesses(f.first, body);
      heap.instantiate_reads(f.first, body);
      heap.instrument_handovers(f.first, body);
      heap.instrument_phases(f.first, body);
      if(infer && loop_contracts)
        heap.instrument_loop_phases(f.first, body);
      if(infer)
        instrument_ghost_counts(f.first, body);
    }
    if(invariants || modular)
      hook_locks(f.first, body, modular);
    if(modular)
      fork_threads(f.first, body);
    body.update();
  }
  if(infer)
    add_loop_ghost_invariants();
  // (the havocs of the objects that threads reach through pointers, by
  // their kinds, for the runtime)
  if(modular)
    heap.finish();
}

/// \p expr with its signed additions, subtractions, negations and
/// multiplications in types wide enough for their exact values, and the
/// operations on their results in common types (signed, wide enough for
/// their operands): for the candidates of loops, whose evaluation where a
/// loop starts the program's overflow checks see. (Their values on the
/// variables that a loop's contract havocs may be any.)
static exprt without_overflow(const exprt &expr)
{
  if(expr.operands().empty())
    return expr;
  exprt result = expr;
  bool changed = false;
  for(auto &op : result.operands())
  {
    exprt wide = without_overflow(op);
    changed |= wide.type() != op.type();
    op = std::move(wide);
  }
  const irep_idt &id = result.id();
  const bool exact = (id == ID_plus || id == ID_minus || id == ID_mult ||
                      id == ID_unary_minus) &&
                     result.type().id() == ID_signedbv;
  const bool relation = id == ID_equal || id == ID_notequal || id == ID_lt ||
                        id == ID_le || id == ID_gt || id == ID_ge;
  const bool arithmetic = id == ID_plus || id == ID_minus || id == ID_mult ||
                          id == ID_unary_minus || id == ID_mod || id == ID_div;
  if(id == ID_if && changed)
  {
    if_exprt &if_expr = to_if_expr(result);
    if(if_expr.true_case().type() == if_expr.false_case().type())
      return result;
    exprt::operandst cases{if_expr.true_case(), if_expr.false_case()};
    std::size_t width = 0;
    for(const auto &c : cases)
    {
      if(c.type().id() != ID_signedbv && c.type().id() != ID_unsignedbv)
        return expr;
      width = std::max(
        width,
        to_bitvector_type(c.type()).get_width() +
          (c.type().id() == ID_unsignedbv ? 1 : 0));
    }
    const signedbv_typet wide{width};
    if_expr.true_case() =
      typecast_exprt::conditional_cast(if_expr.true_case(), wide);
    if_expr.false_case() =
      typecast_exprt::conditional_cast(if_expr.false_case(), wide);
    result.type() = wide;
    return result;
  }
  if(!exact && !((arithmetic || relation) && changed))
    return result;
  std::size_t width = 0;
  for(const auto &op : result.operands())
  {
    if(op.type().id() != ID_signedbv && op.type().id() != ID_unsignedbv)
      return expr;
    const std::size_t w = to_bitvector_type(op.type()).get_width() +
                          (op.type().id() == ID_unsignedbv ? 1 : 0);
    width = exact && id == ID_mult ? width + w : std::max(width, w);
  }
  if(exact)
    ++width;
  const signedbv_typet wide{width};
  for(auto &op : result.operands())
    op = typecast_exprt::conditional_cast(op, wide);
  if(!relation)
    result.type() = wide;
  return result;
}

void thread_modulart::add_loop_ghost_invariants()
{
  if(!loop_contracts)
    return;
  auto &functions = goto_model.goto_functions.function_map;
  // the totals that each function updates, itself or in its callees (a
  // call through a pointer may call any function whose address the
  // program takes)
  std::map<irep_idt, std::set<std::size_t>> direct;
  std::map<irep_idt, std::set<irep_idt>> callees;
  auto updated = [&](const goto_programt::instructiont &instruction)
  {
    std::optional<std::size_t> result;
    if(!instruction.is_assign() || instruction.assign_lhs().id() != ID_symbol)
      return result;
    const irep_idt &id = to_symbol_expr(instruction.assign_lhs()).identifier();
    for(std::size_t i = 0; i < totals.size(); ++i)
    {
      if(totals[i].own.identifier() == id || totals[i].total.identifier() == id)
        result = i;
    }
    return result;
  };
  auto called = [&](const goto_programt::instructiont &instruction)
  {
    std::set<irep_idt> result;
    if(!instruction.is_function_call())
      return result;
    const irep_idt callee = called_function(instruction);
    if(!callee.empty())
      result.insert(callee);
    else
      result.insert(address_taken.begin(), address_taken.end());
    return result;
  };
  // (and the functions that start or join threads, themselves or in their
  // callees: they change the runtime's count of the children)
  auto starts_or_joins = [](const irep_idt &callee)
  {
    return callee == CPROVER_PREFIX "thread_modular_create" ||
           callee == CPROVER_PREFIX "thread_modular_join";
  };
  std::set<irep_idt> spawning;
  for(const auto &f : functions)
  {
    for(const auto &instruction : f.second.body.instructions)
    {
      if(const auto i = updated(instruction))
        direct[f.first].insert(*i);
      const auto c = called(instruction);
      callees[f.first].insert(c.begin(), c.end());
      if(starts_or_joins(called_function(instruction)))
        spawning.insert(f.first);
    }
  }
  std::map<irep_idt, bool> spawns_memo;
  auto spawns = [&](const irep_idt &root)
  {
    auto found = spawns_memo.find(root);
    if(found != spawns_memo.end())
      return found->second;
    bool result = false;
    std::set<irep_idt> seen{root};
    std::vector<irep_idt> work{root};
    while(!work.empty() && !result)
    {
      const irep_idt id = work.back();
      work.pop_back();
      result = spawning.count(id) != 0;
      const auto c = callees.find(id);
      if(c == callees.end())
        continue;
      for(const auto &callee : c->second)
      {
        if(seen.insert(callee).second)
          work.push_back(callee);
      }
    }
    spawns_memo[root] = result;
    return result;
  };
  std::map<irep_idt, std::set<std::size_t>> reached;
  auto touched = [&](const irep_idt &root)
  {
    auto found = reached.find(root);
    if(found != reached.end())
      return found->second;
    std::set<std::size_t> result;
    std::set<irep_idt> seen{root};
    std::vector<irep_idt> work{root};
    while(!work.empty())
    {
      const irep_idt id = work.back();
      work.pop_back();
      const auto d = direct.find(id);
      if(d != direct.end())
        result.insert(d->second.begin(), d->second.end());
      const auto c = callees.find(id);
      if(c == callees.end())
        continue;
      for(const auto &callee : c->second)
      {
        if(seen.insert(callee).second)
          work.push_back(callee);
      }
    }
    reached[root] = result;
    return result;
  };
  const signedbv_typet type{ghost_width};
  std::size_t added = 0;
  for(auto &f : functions)
  {
    if(!is_program_function(f.first) || !f.second.body_available())
      continue;
    goto_programt &body = f.second.body;
    // (the variables in scope at the loops' heads: declared before them)
    std::set<irep_idt> declared;
    std::size_t loop_number = 0;
    for(auto it = body.instructions.begin(); it != body.instructions.end();
        ++it)
    {
      if(it->is_decl())
        declared.insert(it->decl_symbol().identifier());
      if(!it->is_backwards_goto())
        continue;
      ++loop_number;
      const auto head = it->get_target();
      std::set<std::size_t> in_loop;
      // (the loop's integers: locals and parameters that the loop assigns,
      // and the fields that it assigns through pointers that it does not,
      // such as ctx->threadCapacity, the counter of zstd's loop that starts
      // its pool's threads; by name)
      std::map<std::string, exprt> integers;
      std::map<std::string, irep_idt> integer_roots;
      std::set<irep_idt> assigned_in_loop;
      std::set<irep_idt> declared_in_loop;
      bool threads_change = false;
      for(auto i = head;; ++i)
      {
        if(const auto t = updated(*i))
          in_loop.insert(*t);
        threads_change |= starts_or_joins(called_function(*i));
        for(const auto &callee : called(*i))
        {
          const auto t = touched(callee);
          in_loop.insert(t.begin(), t.end());
          threads_change |= spawns(callee);
        }
        if(i->is_decl())
          declared_in_loop.insert(i->decl_symbol().identifier());
        if(i->is_assign() && i->assign_lhs().id() == ID_symbol)
          assigned_in_loop.insert(to_symbol_expr(i->assign_lhs()).identifier());
        if(
          i->is_assign() && (i->assign_lhs().type().id() == ID_signedbv ||
                             i->assign_lhs().type().id() == ID_unsignedbv))
        {
          // (the root: the local or parameter, or the pointer to the
          // object of the field)
          const exprt *root = &i->assign_lhs();
          bool through_pointer = false;
          while(root->id() == ID_member)
          {
            root = &to_member_expr(*root).compound();
            if(root->id() == ID_dereference)
            {
              root = &to_dereference_expr(*root).pointer();
              through_pointer = true;
              break;
            }
          }
          const symbolt *s = root->id() == ID_symbol
                               ? goto_model.symbol_table.lookup(
                                   to_symbol_expr(*root).identifier())
                               : nullptr;
          if(
            s != nullptr && !s->is_static_lifetime &&
            (through_pointer ? i->assign_lhs().id() == ID_member
                             : i->assign_lhs().id() == ID_symbol) &&
            id2string(s->base_name).find('$') == std::string::npos &&
            integers.size() < 4)
          {
            const std::string name = through_pointer
                                       ? from_expr(ns, f.first, i->assign_lhs())
                                       : id2string(s->base_name);
            integers.emplace(name, i->assign_lhs());
            integer_roots.emplace(name, s->name);
          }
        }
        if(i == it)
          break;
      }
      for(auto v = integers.begin(); v != integers.end();)
      {
        const irep_idt &root = integer_roots.at(v->first);
        const bool through_pointer = v->second.id() != ID_symbol;
        const bool in_scope =
          declared_in_loop.count(root) == 0 &&
          (declared.count(root) != 0 || ns.lookup(root).is_parameter) &&
          (!through_pointer || assigned_in_loop.count(root) == 0);
        v = in_scope ? std::next(v) : integers.erase(v);
      }
      if(in_loop.size() > 16)
        in_loop.clear();
      if(in_loop.empty() && !threads_change)
        continue;
      exprt::operandst clauses;
      auto add = [&](const std::string &what, const exprt &condition)
      {
        const std::string text =
          id2string(f.first) + "." + std::to_string(loop_number) + ": " + what;
        clauses.push_back(or_exprt{
          not_exprt{candidate_symbol("loop$" + id2string(f.first), text)},
          without_overflow(condition)});
      };
      auto entry = [](const exprt &e) {
        return history_exprt{e, ID_loop_entry};
      };
      for(const auto i : in_loop)
      {
        const totalt &t = totals[i];
        add(
          "total(" + t.name + ") never decreases",
          binary_relation_exprt{t.total, ID_ge, entry(t.total)});
        add(
          "own(" + t.name + ") never decreases",
          binary_relation_exprt{t.own, ID_ge, entry(t.own)});
        // (main's totals, which only main updates)
        if(t.main_only)
        {
          add(
            "total(" + t.name + ") grows as own(" + t.name + ")",
            equal_exprt{
              minus_exprt{t.total, t.own},
              minus_exprt{entry(t.total), entry(t.own)}});
        }
        for(const auto &v : integers)
        {
          add(
            "own(" + t.name + ") grows as " + v.first,
            equal_exprt{
              minus_exprt{t.own, entry(t.own)},
              minus_exprt{
                typecast_exprt{v.second, type},
                typecast_exprt{entry(v.second), type}}});
          // (main's, which only main updates, also where its own
          // contribution is not counted, as main's starts of threads)
          if(t.main_only)
          {
            add(
              "total(" + t.name + ") grows as " + v.first,
              equal_exprt{
                minus_exprt{t.total, entry(t.total)},
                minus_exprt{
                  typecast_exprt{v.second, type},
                  typecast_exprt{entry(v.second), type}}});
          }
        }
        for(const auto j : in_loop)
        {
          if(j <= i)
            continue;
          const totalt &u = totals[j];
          add(
            "own(" + t.name + ") grows as own(" + u.name + ")",
            equal_exprt{
              minus_exprt{t.own, u.own},
              minus_exprt{entry(t.own), entry(u.own)}});
        }
      }
      // (the runtime's count of the children, in the loops that start or
      // join threads: it grows, or shrinks, as the loop's integers)
      if(threads_change)
      {
        const signedbv_typet wide{65};
        const symbol_exprt children = children_count();
        const minus_exprt grown{
          typecast_exprt{children, wide},
          typecast_exprt{entry(children), wide}};
        add(
          "the count of the children never decreases",
          binary_relation_exprt{children, ID_ge, entry(children)});
        add(
          "the count of the children never increases",
          binary_relation_exprt{children, ID_le, entry(children)});
        for(const auto &v : integers)
        {
          const minus_exprt counted{
            typecast_exprt{v.second, wide},
            typecast_exprt{entry(v.second), wide}};
          const std::string &name = v.first;
          add(
            "the count of the children grows as " + name,
            equal_exprt{grown, counted});
          add(
            "the count of the children shrinks as " + name + " grows",
            equal_exprt{grown, unary_minus_exprt{counted}});
        }
      }
      added += clauses.size();
      exprt &invariant = static_cast<exprt &>(
        it->condition_nonconst().add(ID_C_spec_loop_invariant));
      if(invariant.is_nil())
        invariant = exprt{irep_idt{}};
      for(auto &clause : clauses)
        invariant.add_to_operands(std::move(clause));
      // (and the ghost counts' facts at the head of a loop that starts or
      // joins threads, after its contract's havoc: those of the end rule,
      // where no other thread runs after the loop, say what the joined
      // threads did)
      if(threads_change && !totals.empty())
      {
        goto_programt facts;
        snapshot_facts(f.first, ghost_location(head->source_location()), facts);
        body.insert_before_swap(head, facts);
      }
    }
  }
  if(added != 0)
  {
    log.status() << "--thread-modular-infer: " << added
                 << " candidate loop invariants of the ghost counts"
                 << messaget::eom;
  }
}
} // namespace

void thread_modular(
  goto_modelt &goto_model,
  bool modular,
  bool infer,
  message_handlert &message_handler,
  bool loop_contracts,
  bool race_check)
{
  thread_modulart{goto_model, message_handler, loop_contracts, race_check}(
    modular || infer, infer);
}
