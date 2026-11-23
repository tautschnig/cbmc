/*******************************************************************\

Module: Loop Acceleration

Author: Matt Lewis

\*******************************************************************/

/// \file
/// Loop Acceleration

#ifndef CPROVER_GOTO_INSTRUMENT_ACCELERATE_ACCELERATION_UTILS_H
#define CPROVER_GOTO_INSTRUMENT_ACCELERATE_ACCELERATION_UTILS_H

#include <util/replace_expr.h>

#include <goto-programs/goto_program.h>

#include <analyses/guard.h>
#include <analyses/natural_loops.h>

#include "cone_of_influence.h"
#include "path.h"
#include "polynomial.h"

#include <list>
#include <map>
#include <optional>
#include <set>
#include <vector>

class message_handlert;
class scratch_programt;

typedef std::unordered_map<exprt, exprt, irep_hash> expr_mapt;
typedef std::list<exprt> expr_listt;

class acceleration_utilst
{
protected:
  message_handlert &message_handler;

public:
  acceleration_utilst(
    symbol_table_baset &_symbol_table,
    message_handlert &message_handler,
    const goto_functionst &_goto_functions,
    exprt &_loop_counter)
    : message_handler(message_handler),
      symbol_table(_symbol_table),
      ns(symbol_table),
      goto_functions(_goto_functions),
      loop_counter(_loop_counter)
  {
  }

  acceleration_utilst(
    symbol_table_baset &_symbol_table,
    message_handlert &message_handler,
    const goto_functionst &_goto_functions)
    : message_handler(message_handler),
      symbol_table(_symbol_table),
      ns(symbol_table),
      goto_functions(_goto_functions),
      loop_counter(nil)
  {
  }

  void extract_polynomial(
    scratch_programt &program,
    std::set<std::pair<expr_listt, exprt>> &coefficients,
    polynomialt &polynomial);

  bool check_inductive(
    std::map<exprt, polynomialt> polynomials,
    patht &path,
    guard_managert &guard_manager);
  void stash_variables(scratch_programt &program,
                       expr_sett modified,
                       substitutiont &substitution);
  void stash_polynomials(scratch_programt &program,
                         std::map<exprt, polynomialt> &polynomials,
                         std::map<exprt, exprt> &stashed,
                         patht &path);

  exprt precondition(patht &path);
  void abstract_arrays(exprt &expr, expr_mapt &abstractions);
  void push_nondet(exprt &expr);

  /// \return p(loop_counter + 1) - p(loop_counter) for a polynomial \p
  ///   polynomial of degree at most 1 in loop_counter, or an empty optional if
  ///   the degree is higher
  std::optional<exprt> iteration_difference(const polynomialt &polynomial);

  bool do_assumptions(
    std::map<exprt, polynomialt> polynomials,
    patht &body,
    exprt &guard,
    guard_managert &guard_manager,
    bool allow_differences = true);

  typedef std::pair<exprt, exprt> expr_pairt;
  typedef std::vector<expr_pairt> expr_pairst;

  struct polynomial_array_assignmentt
  {
    exprt array;
    polynomialt index;
    polynomialt value;
  };

  typedef std::vector<polynomial_array_assignmentt>
    polynomial_array_assignmentst;

  bool do_arrays(goto_programt::instructionst &loop_body,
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

  /// Assign the final values of the nonrecursive variables and model the
  /// array writes of the path, by forward simulation of one iteration.
  /// \param loop_body: the assignments of the path
  /// \param polynomials: the closed forms of the recursive variables
  /// \param substitution: the stashed values of the modified variables
  /// \param nonrecursive: the variables whose value after an iteration does
  ///   not depend on their value before it
  /// \param [out] program: receives the assignments and assumptions
  /// \param per_iteration: replaces the nondet values that are chosen per
  ///   iteration by expressions over the loop counter, which here stands for
  ///   the iteration being simulated
  /// \return false if the path cannot be modelled
  bool do_nonrecursive(
    goto_programt::instructionst &loop_body,
    std::map<exprt, polynomialt> &polynomials,
    substitutiont &substitution,
    expr_sett &nonrecursive,
    scratch_programt &program,
    const replace_mapt &per_iteration = {});
  bool assign_array(
    const index_exprt &lhs,
    const exprt &rhs,
    scratch_programt &program);

  void gather_array_accesses(const exprt &expr, expr_sett &arrays);

  void gather_rvalues(const exprt &expr, expr_sett &rvalues);

  void ensure_no_overflows(scratch_programt &program);

  /// Assume that the arithmetic of the given instructions of \p program does
  /// not overflow.
  /// \param program: the program to instrument
  /// \param instructions: instructions of \p program
  void ensure_no_overflows(
    scratch_programt &program,
    const std::vector<goto_programt::targett> &instructions);

  /// \return true iff \p polynomial is affine in the loop counter, and its
  ///   only monomial without the loop counter is a symbol of the type of
  ///   \p target, with coefficient 1: the target's initial value, possibly
  ///   stashed
  bool is_affine_with_initial_value(
    const exprt &target,
    const polynomialt &polynomial) const;

  void find_modified(const patht &path, expr_sett &modified);
  void find_modified(
    const goto_programt &program,
    expr_sett &modified);
  void find_modified(
    const goto_programt::instructionst &instructions,
    expr_sett &modified);
  void find_modified(
    const natural_loops_mutablet::natural_loopt &loop,
    expr_sett &modified);
  void find_modified(
    goto_programt::const_targett t,
    expr_sett &modified);

  symbolt fresh_symbol(std::string base, typet type);

  symbol_table_baset &symbol_table;
  namespacet ns;
  const goto_functionst &goto_functions;
  exprt &loop_counter;
  nil_exprt nil;
};

#endif // CPROVER_GOTO_INSTRUMENT_ACCELERATE_ACCELERATION_UTILS_H
