/*******************************************************************\

Module: Loop Acceleration

Author: Matt Lewis

\*******************************************************************/

/// \file
/// Loop Acceleration

#ifndef CPROVER_GOTO_INSTRUMENT_ACCELERATE_POLYNOMIAL_ACCELERATOR_H
#define CPROVER_GOTO_INSTRUMENT_ACCELERATE_POLYNOMIAL_ACCELERATOR_H

#include <util/replace_expr.h>

#include <goto-programs/goto_program.h>

#include "acceleration_utils.h"
#include "cone_of_influence.h"
#include "path.h"
#include "polynomial.h"

#include <map>
#include <set>

class path_acceleratort;
class overflow_instrumentert;

class polynomial_acceleratort
{
public:
  polynomial_acceleratort(
    message_handlert &message_handler,
    const symbol_table_baset &_symbol_table,
    const goto_functionst &_goto_functions,
    guard_managert &guard_manager)
    : message_handler(message_handler),
      symbol_table(const_cast<symbol_table_baset &>(_symbol_table)),
      ns(symbol_table),
      goto_functions(_goto_functions),
      guard_manager(guard_manager),
      utils(symbol_table, message_handler, goto_functions, loop_counter)
  {
    loop_counter=nil_exprt();
  }

  polynomial_acceleratort(
    message_handlert &message_handler,
    const symbol_table_baset &_symbol_table,
    const goto_functionst &_goto_functions,
    exprt &_loop_counter,
    guard_managert &guard_manager)
    : message_handler(message_handler),
      symbol_table(const_cast<symbol_table_baset &>(_symbol_table)),
      ns(symbol_table),
      goto_functions(_goto_functions),
      guard_manager(guard_manager),
      utils(symbol_table, message_handler, goto_functions, loop_counter),
      loop_counter(_loop_counter)
  {
  }

  bool accelerate(patht &loop, path_acceleratort &accelerator);

  /// Accelerate as before per-iteration nondet values and reads of written
  /// arrays were supported: each nondet value is chosen once for all
  /// iterations, and paths whose assignments read an array that the path
  /// writes are not accelerated. This gives fewer and smaller quantified
  /// accelerators.
  bool legacy_arrays = false;

  bool fit_polynomial(
    goto_programt::instructionst &loop_body,
    exprt &target,
    polynomialt &polynomial);

protected:
  message_handlert &message_handler;

  bool fit_polynomial_sliced(
    goto_programt::instructionst &sliced_body,
    exprt &target,
    expr_sett &influence,
    polynomialt &polynomial);

  void assert_for_values(
    scratch_programt &program,
    std::map<exprt, int> &values,
    std::set<std::pair<expr_listt, exprt>> &coefficients,
    int num_unwindings,
    goto_programt::instructionst &loop_body,
    exprt &target,
    overflow_instrumentert &overflow);
  void extract_polynomial(
    scratch_programt &program,
    std::set<std::pair<expr_listt, exprt>> &coefficients,
    polynomialt &polynomial);
  void cone_of_influence(
    goto_programt::instructionst &orig_body,
    exprt &target,
    goto_programt::instructionst &body,
    expr_sett &influence);

  bool fit_const(
    goto_programt::instructionst &loop_body,
    exprt &target,
    polynomialt &polynomial);

  bool check_inductive(
    std::map<exprt, polynomialt> polynomials,
    goto_programt::instructionst &body);

  /// Copy \p path into \p storage, replacing each nondeterministic scalar
  /// value that an instruction of the path reads (a nondet side effect, or
  /// the value of a variable declared on the path) by a fresh symbol, one per
  /// occurrence on the path.
  ///
  /// precondition and do_nonrecursive copy right-hand sides textually, so
  /// that each copy of a nondet side effect would become an independent
  /// value: e.g. `x = nondet(); assume(x > 0); y = x;` would constrain one
  /// copy and assign another to y. With the fresh symbols, the accelerator
  /// chooses each value once, and every iteration that it summarises uses
  /// the same value. This is an under-approximation: iterations that read
  /// different values are not covered, unless per_iteration_values finds
  /// that the value may be chosen per iteration.
  /// \param path: the loop path
  /// \param [out] storage: holds the copies of the instructions
  /// \param [out] nondet_values: the fresh symbols
  /// \return the path through the copies
  patht bind_nondet_values(
    const patht &path,
    goto_programt &storage,
    std::vector<symbol_exprt> &nondet_values);

  /// Find the values among \p nondet_values that the accelerator may choose
  /// afresh for each iteration, and give each of them an array of values
  /// indexed by the iteration.
  ///
  /// bind_nondet_values gives every iteration the same value, which rules
  /// out, e.g., an initialisation loop `a[i] = nondet()` that writes
  /// different values. In iteration t, the path reads the value in iteration
  /// t afresh, so modelling it as values[t] for an unconstrained array
  /// `values` is exact, where the accelerator describes one iteration: in
  /// the quantified guard of iteration k, in the value written to an array
  /// element in iteration k, and in the final value of a nonrecursive
  /// variable, which is assigned in the last iteration. This requires that
  /// the value does not flow into what the accelerator describes for all
  /// iterations at once: the closed forms of recursive variables (they would
  /// sum values of all iterations), a guard that is assumed only at the first
  /// and the last iteration (\p fixed), and the indices of written array
  /// elements, whose closed forms must be polynomials in the iteration.
  /// \param path: the loop path with the values bound
  /// \param nondet_values: the values that bind_nondet_values introduced
  /// \param polynomials: the closed forms of the recursive variables
  /// \param fixed: the conditions that the accelerator assumes for all
  ///   iterations at once
  /// \return a map from each such value to values[loop_counter]
  replace_mapt per_iteration_values(
    const patht &path,
    const std::vector<symbol_exprt> &nondet_values,
    std::map<exprt, polynomialt> &polynomials,
    const exprt &fixed);
  void stash_polynomials(
    scratch_programt &program,
    std::map<exprt, polynomialt> &polynomials,
    std::map<exprt, exprt> &stashed,
    goto_programt::instructionst &body);

  exprt precondition(patht &path);

  bool do_assumptions(
    std::map<exprt, polynomialt> polynomials,
    patht &body,
    exprt &guard);

  typedef std::pair<exprt, exprt> expr_pairt;
  typedef std::vector<expr_pairt> expr_pairst;

  typedef struct polynomial_array_assignment
  {
    exprt array;
    polynomialt index;
    polynomialt value;
  } polynomial_array_assignmentt;

  typedef std::vector<polynomial_array_assignmentt>
    polynomial_array_assignmentst;

  bool do_arrays(
    goto_programt::instructionst &loop_body,
    std::map<exprt, polynomialt> &polynomials,
    substitutiont &substitution,
    scratch_programt &program);
  expr_pairst gather_array_assignments(
    goto_programt::instructionst &loop_body,
    expr_sett &arrays_written);
  bool array_assignments2polys(
    expr_pairst &array_assignments,
    std::map<exprt, polynomialt> &polynomials,
    polynomial_array_assignmentst &array_polynomials,
    polynomialst &nondet_indices);
  bool expr2poly(
    exprt &expr,
    std::map<exprt, polynomialt> &polynomials,
    polynomialt &poly);

  void ensure_no_overflows(goto_programt &program);

  symbol_table_baset &symbol_table;
  const namespacet ns;
  const goto_functionst &goto_functions;
  guard_managert &guard_manager;
  acceleration_utilst utils;

  exprt loop_counter;

  expr_sett nonrecursive;
};

expr_sett find_modified(goto_programt::instructionst &body);

#endif // CPROVER_GOTO_INSTRUMENT_ACCELERATE_POLYNOMIAL_ACCELERATOR_H
