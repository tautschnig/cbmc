/*******************************************************************\

Module: Loop Acceleration

Author: Matt Lewis

\*******************************************************************/

/// \file
/// Loop Acceleration

#ifndef CPROVER_GOTO_INSTRUMENT_ACCELERATE_ACCELERATE_H
#define CPROVER_GOTO_INSTRUMENT_ACCELERATE_ACCELERATE_H

#include <util/namespace.h>

#include <analyses/natural_loops.h>

#include "acceleration_utils.h"
#include "path.h"
#include "subsumed.h"
#include "trace_automaton.h"

#include <list>
#include <memory>
#include <optional>
#include <vector>

class path_acceleratort;

class acceleratet
{
public:
  acceleratet(
    goto_programt &_program,
    goto_modelt &_goto_model,
    message_handlert &message_handler,
    bool _use_z3,
    guard_managert &guard_manager,
    bool _quantifier_free = false,
    bool _drop_unused_inner = false,
    bool _legacy_arrays = false)
    : message_handler(message_handler),
      program(_program),
      goto_functions(_goto_model.goto_functions),
      symbol_table(_goto_model.symbol_table),
      guard_manager(guard_manager),
      ns(_goto_model.symbol_table),
      utils(symbol_table, message_handler, goto_functions),
      use_z3(_use_z3),
      quantifier_free(_quantifier_free),
      drop_unused_inner(_drop_unused_inner),
      legacy_arrays(_legacy_arrays)
  {
    natural_loops = std::make_unique<natural_loops_mutablet>(program);
  }

  int accelerate_loop(goto_programt::targett &loop_header);
  int accelerate_loops();

  /// \return the number of inner-loop summaries inserted by
  ///   \ref accelerate_loops
  std::size_t get_num_summaries() const
  {
    return num_summaries;
  }

  /// \return the number of quantified accelerators of inner loops that were
  ///   disabled because no accelerator of their enclosing loop goes through
  ///   their summaries
  std::size_t get_num_disabled() const
  {
    return num_disabled;
  }

  bool accelerate_path(patht &path, path_acceleratort &accelerator);

  void restrict_traces();

  static const int accelerate_limit = -1;

protected:
  message_handlert &message_handler;

  void find_paths(
    goto_programt::targett &loop_header,
    pathst &loop_paths,
    pathst &exit_paths,
    goto_programt::targett &back_jump);

  void extend_path(
    goto_programt::targett &t,
    goto_programt::targett &loop_header,
    natural_loops_mutablet::natural_loopt &loop,
    patht &prefix,
    pathst &loop_paths,
    pathst &exit_paths,
    goto_programt::targett &back_jump);

  goto_programt::targett find_back_jump(goto_programt::targett loop_header);

  void insert_looping_path(
    goto_programt::targett &loop_header,
    goto_programt::targett &back_jump,
    goto_programt &looping_path,
    patht &inserted_path);
  /// Inserts \p summary at \p loop_header like an accelerator, but followed
  /// by a jump to \p exit_test instead of the back jump. The path enumeration
  /// of an enclosing loop then sees the summary followed by the exit test,
  /// while the back jump to the inner loop header ends the enclosing loop's
  /// paths. \p summary is destroyed.
  void insert_summary(
    goto_programt::targett loop_header,
    goto_programt::targett exit_test,
    goto_programt &summary);

  void insert_accelerator(
    goto_programt::targett &loop_header,
    goto_programt::targett &back_jump,
    path_acceleratort &accelerator,
    subsumed_patht &subsumed_path);

  void set_dirty_vars(path_acceleratort &accelerator);
  void add_dirty_checks();
  bool is_underapproximate(path_acceleratort &accelerator);
  static bool has_quantifier(const path_acceleratort &accelerator);

  void make_overflow_loc(
    goto_programt::targett loop_header,
    goto_programt::targett &loop_end,
    goto_programt::targett &overflow_loc);

  void insert_automaton(trace_automatont &automaton);
  void build_state_machine(
    trace_automatont::sym_mapt::iterator p,
    trace_automatont::sym_mapt::iterator end,
    state_sett &accept_states,
    symbol_exprt state,
    symbol_exprt next_state,
    scratch_programt &state_machine);

  symbolt make_symbol(std::string name, typet type);
  void decl(symbol_exprt &sym, goto_programt::targett t);
  void decl(symbol_exprt &sym, goto_programt::targett t, exprt init);

  /// \return true if the loop headed by \p loop_header is nested in another
  ///   loop
  bool is_nested(goto_programt::targett loop_header) const;

  /// \return the header of the innermost loop that encloses the loop headed
  ///   by \p loop_header, if any
  std::optional<goto_programt::targett>
  enclosing_loop_header(goto_programt::targett loop_header) const;

  /// Decides whether to give an inner loop with a data-dependent exit a
  /// summary whose trip count is chosen once before the enclosing loop, see
  /// accelerate_loop. This is a heuristic for the trip count to be the same
  /// in every iteration of the enclosing loop; the summary is sound either
  /// way. It requires that the enclosing loop writes no memory other than
  /// scalar variables, so that the data that the exit test reads does not
  /// change, and that every variable that the exit test reads is either not
  /// assigned in the enclosing loop, or assigned outside the inner loop only
  /// from values that the enclosing loop does not change (e.g. `len = 0`
  /// before `while(s[len]) len++`). Variables that the inner loop assigns
  /// must be assigned outside it as well.
  /// \param inner: the inner loop
  /// \param exit_test: the first instruction of the inner loop's exit test
  /// \param outer: the enclosing loop
  /// \return true if the trip count is likely invariant
  bool has_invariant_exit(
    const natural_loops_mutablet::natural_loopt &inner,
    goto_programt::targett exit_test,
    const natural_loops_mutablet::natural_loopt &outer) const;

  /// \return the loop headers ordered by decreasing nesting depth, so that
  ///   inner loops are accelerated before the loops enclosing them
  std::vector<goto_programt::targett> loops_innermost_first() const;

  goto_programt &program;
  goto_functionst &goto_functions;
  symbol_tablet &symbol_table;
  guard_managert &guard_manager;
  namespacet ns;
  // Recomputed before accelerating each loop, as accelerating a loop inserts
  // instructions into all loops enclosing it.
  std::unique_ptr<natural_loops_mutablet> natural_loops;
  std::size_t num_summaries = 0;
  std::size_t num_disabled = 0;
  /// For each inner-loop summary, the header of the loop enclosing the inner
  /// loop and the jump that skips the summary
  std::list<std::pair<goto_programt::targett, goto_programt::targett>>
    summary_choices;
  /// The header of the loop that each summary in summary_choices summarises,
  /// by the jump that skips the summary
  std::map<
    goto_programt::targett,
    goto_programt::targett,
    goto_programt::target_less_than>
    summary_loops;
  /// For each inserted accelerator that contains a quantifier, the header of
  /// its loop and the jump that skips it
  std::list<std::pair<goto_programt::targett, goto_programt::targett>>
    quantified_choices;
  subsumed_pathst subsumed;
  acceleration_utilst utils;

  typedef std::map<
    goto_programt::targett,
    goto_programt::targetst,
    goto_programt::target_less_than>
    overflow_mapt;
  overflow_mapt overflow_locs;

  expr_mapt dirty_vars_map;

  bool use_z3;
  /// Only insert accelerators without quantifiers, for back-ends that do not
  /// support quantifiers.
  bool quantifier_free;
  /// Disable the quantified accelerators of inner loops whose summaries no
  /// accelerator of the enclosing loop goes through, see accelerate_loop.
  bool drop_unused_inner;
  /// See polynomial_acceleratort::legacy_arrays.
  bool legacy_arrays;
};

/// Add accelerators for the innermost loops of all functions.
/// \param quantifier_free: only insert accelerators that contain no
///   quantifiers. Accelerators for paths with non-monotone conditions or with
///   array writes constrain the iterations by quantified assumptions, which
///   cbmc's SAT back-end does not support: it ignores them, which makes the
///   accelerated program an over-approximation.
/// \param drop_unused_inner: disable the quantified accelerators of inner
///   loops whose summaries no accelerator of the enclosing loop goes
///   through. They are copied into every unwinding of the enclosing loop,
///   where they only shorten ordinary iterations.
/// \param legacy_arrays: see polynomial_acceleratort::legacy_arrays
void accelerate_functions(
  goto_modelt &,
  message_handlert &message_handler,
  bool use_z3,
  guard_managert &guard_manager,
  bool quantifier_free = false,
  bool drop_unused_inner = false,
  bool legacy_arrays = false);

#endif // CPROVER_GOTO_INSTRUMENT_ACCELERATE_ACCELERATE_H
