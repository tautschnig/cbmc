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

  /// Check that the accelerator can describe each read of an element of an
  /// array that the path also writes.
  ///
  /// The path may write each array once per iteration, at an index w(k) that
  /// is affine in the iteration k with a non-zero stride s (as assign_array
  /// requires). A read at index r(k) = w(k) + d in iteration k then reads an
  /// element that only iteration k + d / s writes, if d / s is an integer,
  /// and that no iteration writes otherwise. The accelerator assigns the
  /// written arrays their values after the last iteration before it assumes
  /// the conditions of the iterations after the first, so that a read there
  /// sees the value written by iteration k + d / s if that is less than k,
  /// which is right, and also if it is k or more, which is wrong. The latter
  /// reads (d / s >= 0) are made to read the value before the loop, see
  /// read_initial_values. Assignments see the values before the loop, which
  /// is right for d / s >= 0 only; reads of the element that the iteration
  /// has already written are replaced by the written value when the path
  /// condition is computed, if they are syntactically equal and the index has
  /// not changed in between, and are not supported in assignments.
  /// \param path: the path
  /// \param polynomials: the closed forms of the recursive variables
  /// \param nonrecursive: the nonrecursive variables
  /// \param [out] write_indices: maps each array that the path reads and
  ///   writes to the index that iteration loop_counter writes, in terms of
  ///   the state at the start of that iteration
  /// \param [out] reads_written_values: set if the path condition reads an
  ///   element that an earlier iteration wrote
  /// \return false if a read may see a value that the accelerator does not
  ///   describe, including any read of an array that the path assigns as a
  ///   whole
  bool check_array_reads(
    const patht &path,
    std::map<exprt, polynomialt> &polynomials,
    const expr_sett &nonrecursive,
    std::map<exprt, exprt> &write_indices,
    bool &reads_written_values);

  /// In \p condition, over the state at the start of iteration loop_counter,
  /// make each read of an array in \p write_indices that no earlier
  /// iteration writes read the array's value before the loop, which
  /// \p stashed holds; see check_array_reads.
  /// \return false if a read cannot be classified
  bool read_initial_values(
    const std::map<exprt, exprt> &write_indices,
    const substitutiont &stashed,
    exprt &condition);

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
  /// \param write_indices: the arrays that the path may read and write,
  ///   because check_array_reads succeeded for them
  /// \return false if the path cannot be modelled
  bool do_nonrecursive(
    goto_programt::instructionst &loop_body,
    std::map<exprt, polynomialt> &polynomials,
    substitutiont &substitution,
    expr_sett &nonrecursive,
    scratch_programt &program,
    const replace_mapt &per_iteration = {},
    const std::map<exprt, exprt> &write_indices = {});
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

  /// Compute each arithmetic sub-term of the straight-line \p program once:
  /// assign it to a fresh temporary (see is_shared_temporary) before the
  /// first instruction that reads it, and let that and later instructions
  /// read the temporary as long as the variables of the sub-term keep their
  /// values. Sub-terms that read a variable bound by a quantifier stay in
  /// place, but their other sub-terms are shared. The program computes the
  /// same values as before; the closed forms, which the accelerator copies
  /// into its guards and overflow checks, then occur once per state in which
  /// they are evaluated, and each overflow check reads temporaries.
  /// \param [in,out] program: an accelerator: assignments, assumptions and
  ///   skips
  void share_subterms(goto_programt &program);

  /// \return true iff \p identifier names a temporary of share_subterms,
  ///   which only the accelerator that assigns it reads, after assigning it
  static bool is_shared_temporary(const irep_idt &identifier);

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
