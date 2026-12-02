/*******************************************************************\

Module: Symbolic Execution

Author: Daniel Kroening, kroening@kroening.com

\*******************************************************************/

/// \file
/// Symbolic Execution

#ifndef CPROVER_GOTO_SYMEX_GOTO_SYMEX_STATE_H
#define CPROVER_GOTO_SYMEX_GOTO_SYMEX_STATE_H

#include <util/invariant.h>
#include <util/ssa_expr.h>
#include <util/std_expr.h>
#include <util/symbol_table.h>

#include <analyses/guard.h>

#include "call_stack.h"
#include "field_sensitivity.h"
#include "goto_state.h"
#include "race_access.h"
#include "renaming_level.h"
#include "shadow_memory_state.h"

#include <functional>
#include <unordered_set>

class incremental_dirtyt;
class symex_target_equationt;

/// \brief Central data structure: state.
///
/// The state is a persistent data structure that symex maintains as it
/// executes. As we walk over each instruction, state will be updated reflecting
/// their effects until a branch occurs (such as an if), where parts of the
/// state will be copied into a \ref goto_statet, stored in a map for later
/// reference and then merged again (via merge_goto) once it reaches a
/// control-flow graph convergence.
class goto_symex_statet final : public goto_statet
{
public:
  goto_symex_statet(
    const symex_targett::sourcet &,
    std::size_t max_field_sensitive_array_size,
    bool should_simplify,
    const irep_idt language_mode,
    guard_managert &manager,
    std::function<std::size_t(const irep_idt &)> fresh_l2_name_provider);
  ~goto_symex_statet();

  /// \brief Fake "copy constructor" that initializes the `symex_target` member
  explicit goto_symex_statet(
    const goto_symex_statet &other,
    symex_target_equationt *const target)
    : goto_symex_statet(other) // NOLINT
  {
    symex_target = target;
  }

  symex_targett::sourcet source;

  /// contains symbols that are minted during symbolic execution, such as
  /// dynamically created objects etc. The names in this table are needed
  /// for error traces even after symbolic execution has finished.
  symbol_tablet symbol_table;

  // Manager is required to be able to resize the thread vector
  guard_managert &guard_manager;
  symex_target_equationt *symex_target = nullptr;

  symex_level1t level1;

  /// Rewrites symbol expressions in \ref exprt, applying a suffix to each
  /// symbol reflecting its most recent version, which differs depending on
  /// which level you requested. Each level also updates its predecessors, so
  /// a L1 rename will update L1 and L0. A L2 will update L2, L1 and L0.
  ///
  /// What happens at each level:
  ///     L0. Applies a suffix giving the current thread number. (Excludes
  ///         guards, dynamic objects and anything not considered thread-local)
  ///     L1. Applies a suffix giving the current loop iteration or recursive
  ///         function invocation.
  ///     L2. Applies a suffix giving the generation of this variable.
  ///
  /// Renaming will not increment any of these values, just update the
  /// expression with them. Levels matter when reading a variable, for
  /// example: reading the value of x really means reading the particular x
  /// symbol for this thread (L0 renaming, if applicable), the most recent
  /// instance of x (L1 renaming), and the most recent write to x (L2 renaming).
  ///
  /// The above example after being renamed could look like this: 'x!0@0#42'.
  /// That states it's the 42nd generation of this variable, on the first
  /// thread, in the first frame.
  ///
  /// A full explanation of SSA (which is why we do this renaming) is in
  /// the SSA section of background-concepts.md.
  template <levelt level = L2>
  [[nodiscard]] renamedt<exprt, level> rename(exprt expr, const namespacet &ns);

  /// Version of rename which is specialized for SSA exprt.
  /// Implementation only exists for level L0 and L1.
  template <levelt level>
  [[nodiscard]] renamedt<ssa_exprt, level>
  rename_ssa(ssa_exprt ssa, const namespacet &ns);

  template <levelt level = L2>
  void rename(typet &type, const irep_idt &l1_identifier, const namespacet &ns);

  [[nodiscard]] exprt l2_rename_rvalues(exprt lvalue, const namespacet &ns);

  /// The type, renamed to L2, of the array of a member of the elements of
  /// \p array (an SSA symbol of L1, see field_sensitivityt), whose L1
  /// identifier is \p member_array: that of \p array (as renaming caches
  /// it, see l1_types) with elements \p element_type, which renaming the
  /// member's array then gives, too.
  [[nodiscard]] typet member_array_type(
    const ssa_exprt &array,
    const irep_idt &member_array,
    const typet &element_type,
    const namespacet &ns);

  /// \return lhs renamed to level 2
  [[nodiscard]] renamedt<ssa_exprt, L2> assignment(
    ssa_exprt lhs,    // L0/L1
    const exprt &rhs, // L2
    const namespacet &ns,
    bool rhs_is_simplified,
    bool record_value,
    bool allow_pointer_unsoundness = false);

  field_sensitivityt field_sensitivity;

  shadow_memory_statet shadow_memory;

protected:
  template <levelt>
  void rename_address(exprt &expr, const namespacet &ns);

  /// Update values up to \c level.
  template <levelt level>
  [[nodiscard]] renamedt<ssa_exprt, level>
  set_indices(ssa_exprt expr, const namespacet &ns);

  // this maps L1 names to (L2) types
  typedef std::unordered_map<irep_idt, typet> l1_typest;
  l1_typest l1_types;

public:
  // guards
  static irep_idt guard_identifier()
  {
    static irep_idt id = "goto_symex::\\guard";
    return id;
  }

  call_stackt &call_stack()
  {
    PRECONDITION(source.thread_nr < threads.size());
    return threads[source.thread_nr].call_stack;
  }

  const call_stackt &call_stack() const
  {
    PRECONDITION(source.thread_nr < threads.size());
    return threads[source.thread_nr].call_stack;
  }

  /// Instantiate the object \p expr. An instance of an object is an L1-renamed
  /// SSA expression such that its L1-index has not previously been used.
  /// \param expr: Symbol to be instantiated
  /// \param index_generator: A function to produce a new index for a given name
  /// \param ns: A namespace
  /// \return L1-renamed SSA expression
  ssa_exprt add_object(
    const symbol_exprt &expr,
    std::function<std::size_t(const irep_idt &)> index_generator,
    const namespacet &ns);

  /// Add `invalid` (or a failed symbol) to the value_set if ssa is a pointer,
  /// ensure that level2 index of symbols in fields of ssa are at 1,
  /// and rename ssa to level 2
  /// \return ssa renamed to level 2
  ssa_exprt declare(ssa_exprt ssa, const namespacet &ns);

  void print_backtrace(std::ostream &) const;

  // threads
  typedef std::pair<unsigned, std::list<guardt> > a_s_r_entryt;
  typedef std::list<guardt> a_s_w_entryt;
  std::unordered_map<ssa_exprt, a_s_r_entryt, irep_hash> read_in_atomic_section;
  std::unordered_map<ssa_exprt, a_s_w_entryt, irep_hash>
    written_in_atomic_section;
  /// For the objects read (written) in the atomic section: the disjunction,
  /// over the reads (writes), of the guard and the access condition (see
  /// access_context), which symex_atomic_end records.
  std::unordered_map<ssa_exprt, exprt, irep_hash> read_access_in_atomic_section;
  std::unordered_map<ssa_exprt, exprt, irep_hash>
    write_access_in_atomic_section;
  /// Add the current guard and access condition to \p accesses for \p l1.
  void note_atomic_access(
    std::unordered_map<ssa_exprt, exprt, irep_hash> &accesses,
    const ssa_exprt &l1) const
  {
    exprt access = and_exprt{guard.as_expr(), access_condition()};
    auto entry = accesses.emplace(l1, access);
    if(!entry.second)
      entry.first->second = or_exprt{entry.first->second, std::move(access)};
  }

  struct threadt
  {
    goto_programt::const_targett pc;
    irep_idt function_id;
    guardt guard;
    call_stackt call_stack;
    std::map<irep_idt, unsigned> function_frame;
    unsigned atomic_section_id = 0;
    /// The state of the thread's copies of the spawning frame's locals at
    /// the spawn (L2 names, constants, value sets): the spawning path may
    /// end unreachable (e.g., at an unwinding bound) before the thread is
    /// executed, and merging drops what that path assigned.
    std::vector<std::pair<irep_idt, std::pair<ssa_exprt, std::size_t>>>
      initial_level2;
    std::vector<std::pair<irep_idt, exprt>> initial_propagation;
    std::vector<std::pair<irep_idt, value_sett::entryt>> initial_value_set;
    /// The disjunction, over the calls of __CPROVER_blocked_until at which
    /// the thread stopped, of the call's guard and the negated condition as
    /// evaluated in the final state: the thread is blocked at the end of the
    /// execution.
    exprt blocked = false_exprt{};
    /// The disjunction of the guards with which the thread reached its
    /// END_THREAD: the thread has terminated.
    exprt ended = false_exprt{};
    explicit threadt(guard_managert &guard_manager)
      : guard(true_exprt(), guard_manager)
    {
    }
  };

  std::vector<threadt> threads;

  /// The conditions under which the expression that is being renamed (or
  /// the field that is being assigned) is accessed, in addition to the
  /// guard: the conditions of enclosing conditional expressions (e.g., of
  /// dereferences whose value sets have several objects), and the equality
  /// of a symbolic index with the element's index. Shared reads and writes
  /// record their conjunction (symex_targett::shared_read).
  std::vector<exprt> access_context;
  /// A symbolic index of the array that field sensitivity is about to
  /// expand into its elements (see field_sensitivityt::get_fields), or nil.
  exprt pending_array_index = nil_exprt{};
  /// The offset and size (in bytes) of a byte extract from the array that
  /// field sensitivity is about to expand (see field_sensitivityt), if any:
  /// element i is accessed if its bytes overlap.
  std::optional<std::pair<exprt, exprt>> pending_byte_range;

  /// While renaming the rhs of an assignment: the L1 identifier of the
  /// lhs, whose value an update (`lhs WITH [i:=e]`) keeps where it does not
  /// change it: renaming that operand is no access (see access_context).
  irep_idt update_target;

  /// Whether the accesses are plain even if they are of atomic objects
  /// (__CPROVER_race_read, __CPROVER_race_write).
  bool plain_access = false;

  /// Whether shared accesses of an element of an array that field
  /// sensitivity does not divide record the element's index (see
  /// pending_access_index), for the data-race check of the memory model.
  bool record_access_indices = false;
  /// While renaming the array of an index expression `a[i]`, or assigning an
  /// update `a WITH [i:=e]` of one element of `a`: the object name of `a` and
  /// the (L2) index `i`, which the shared read (write) of `a` records
  /// (symex_targett::shared_read): such accesses of distinct elements do not
  /// race. Not inside atomic sections, whose accesses symex_atomic_end
  /// records per object.
  std::optional<std::pair<irep_idt, exprt>> pending_access_index;
  /// The index that pending_access_index holds for \p object, else nil.
  exprt access_index(const irep_idt &object) const
  {
    return pending_access_index.has_value() &&
               pending_access_index->first == object
             ? pending_access_index->second
             : exprt{nil_exprt{}};
  }
  /// For the objects read (written) in the atomic section, with
  /// record_access_indices: the index that all their accesses have (see
  /// pending_access_index), or nil if they access the whole object or
  /// different elements; symex_atomic_end records it.
  std::unordered_map<ssa_exprt, exprt, irep_hash> read_index_in_atomic_section;
  std::unordered_map<ssa_exprt, exprt, irep_hash> write_index_in_atomic_section;
  /// Add the index of the current access of \p l1 (see access_index) to
  /// \p indices; an access whose access condition is false (no access, see
  /// access_context) does not count.
  void note_atomic_index(
    std::unordered_map<ssa_exprt, exprt, irep_hash> &indices,
    const ssa_exprt &l1) const
  {
    if(!record_access_indices)
      return;
    for(const exprt &condition : access_context)
    {
      if(condition.is_false())
        return;
    }
    const exprt index = access_index(l1.get_object_name());
    auto entry = indices.emplace(l1, index);
    if(!entry.second && entry.first->second != index)
      entry.first->second = nil_exprt{};
  }
  /// The objects accessed with plain_access in the atomic section.
  std::unordered_set<ssa_exprt, irep_hash> plain_in_atomic_section;

  /// Whether the data-race check decides how the program accesses objects
  /// (it has the check, and declares atomic types).
  bool race_atomics = false;
  /// The accesses of the current instruction (see
  /// goto_symext::note_race_accesses) that are atomic, or not, other than
  /// the declared types of their objects say: `*(int *)&flag` of
  /// `_Atomic int flag`, a struct with an atomic member as a whole, a
  /// member of a union. C11 (5.1.2.4) decides per access.
  std::vector<race_viewt> race_views;
  /// Whether the read (\p write: write) of \p l1 in the current instruction
  /// is atomic, as the program writes its lvalue: as race_views say, else as
  /// the symbol table declares the part of the object (or one that contains
  /// it, see race_object; an object that field sensitivity does not divide,
  /// such as a large array, if all its parts are atomic). Not without
  /// race_atomics.
  bool race_atomic_access(const ssa_exprt &l1, bool write, const namespacet &ns)
    const;
  /// The objects that the atomic section reads (writes) through an lvalue
  /// that is not atomic (see race_atomic_access).
  std::unordered_set<ssa_exprt, irep_hash> nonatomic_read_in_atomic_section;
  std::unordered_set<ssa_exprt, irep_hash> nonatomic_write_in_atomic_section;

  /// The conjunction of access_context.
  exprt access_condition() const
  {
    return access_context.empty() ? exprt{true_exprt{}}
                                  : conjunction(access_context);
  }

  /// The (per-thread) names of the symbol that calls of
  /// __CPROVER_deadlocked returned, with the source of (one of) these calls:
  /// symex constrains their value once all threads have been executed.
  std::map<exprt, symex_targett::sourcet> deadlocked_symbols;

  /// Saves the state of \p thread's locals (see threadt::initial_level2).
  void save_thread_locals(threadt &thread) const;
  /// Restores the state saved by save_thread_locals.
  void restore_thread_locals(const threadt &thread);

  enum class write_is_shared_resultt
  {
    NOT_SHARED,
    IN_ATOMIC_SECTION,
    SHARED
  };

  bool l2_thread_read_encoding(ssa_exprt &expr, const namespacet &ns);
  bool l2_thread_write_encoding(const ssa_exprt &expr, const namespacet &ns);
  write_is_shared_resultt
  write_is_shared(const ssa_exprt &expr, const namespacet &ns) const;

  /// Whether the pointers (L2-renamed symbols of pointer type) in \p value,
  /// a value from the propagation map, are of their latest generation. A
  /// value merged from constants, such as `p#2 != NULL ? 1 : 0`, may be
  /// read after `p = NULL`: value-set based simplification, which
  /// interprets a pointer by the value set that it has now, would then
  /// wrongly simplify the value to 0.
  bool pointers_are_current(const exprt &value) const;

  std::stack<bool> record_events;

  const incremental_dirtyt *dirty = nullptr;

  goto_programt::const_targett saved_target;

  /// \brief This state is saved, with the PC pointing to the target of a GOTO
  bool has_saved_jump_target = false;

  /// \brief This state is saved, with the PC pointing to the next instruction
  /// of a GOTO
  bool has_saved_next_instruction = false;

  /// \brief Should the additional validation checks be run?
  bool run_validation_checks = false;

  unsigned total_vccs = 0;
  unsigned remaining_vccs = 0;

  /// Drops an L1 name from the local L2 map
  void drop_existing_l1_name(const irep_idt &l1_identifier)
  {
    level2.current_names.erase(l1_identifier);
  }

  /// Drops an L1 name from the local L2 map
  void drop_l1_name(const irep_idt &l1_identifier)
  {
    level2.current_names.erase_if_exists(l1_identifier);
  }

  std::function<std::size_t(const irep_idt &)> get_l2_name_provider() const
  {
    return fresh_l2_name_provider;
  }

  /// Returns true if \p lvalue is a read-only object, such as the null object
  static bool is_read_only_object(const exprt &lvalue)
  {
    // Note ID_constant can occur due to a partial write to a string constant,
    // (i.e. something like byte_extract int from "hello" offset 2), which
    // simplifies to a plain constant.
    return lvalue.id() == ID_string_constant || lvalue.id() == ID_null_object ||
           lvalue.id() == "zero_string" || lvalue.id() == "is_zero_string" ||
           lvalue.id() == "zero_string_length" || lvalue.is_constant() ||
           lvalue.id() == ID_array;
  }

private:
  const irep_idt language_mode;
  std::function<std::size_t(const irep_idt &)> fresh_l2_name_provider;

  /// \brief Dangerous, do not use
  ///
  /// Copying a state S1 to S2 risks S2 pointing to a deallocated
  /// symex_target_equationt if S1 (and the symex_target_equationt that its
  /// `symex_target` member points to) go out of scope. If your class has a
  /// goto_symex_statet member and needs a copy constructor, copy instances
  /// of this class using the public two-argument copy constructor
  /// constructor to ensure that the copy points to an allocated
  /// symex_target_equationt. The two-argument copy constructor uses this
  /// private copy constructor as a delegate.
  goto_symex_statet(const goto_symex_statet &other) = default;
};

#endif // CPROVER_GOTO_SYMEX_GOTO_SYMEX_STATE_H
