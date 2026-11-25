/*******************************************************************\

Module: Goto Checker using Multi-Path Symbolic Execution and Houdini

Author: Kiro

\*******************************************************************/

/// \file
/// Goto Checker using Multi-Path Symbolic Execution, with the candidate
/// invariants of a front-end decided by Houdini

#ifndef CPROVER_GOTO_CHECKER_HOUDINI_SYMEX_CHECKER_H
#define CPROVER_GOTO_CHECKER_HOUDINI_SYMEX_CHECKER_H

#include "multi_path_symex_checker.h"

#include <map>
#include <set>

class goto_modelt;

/// Performs a multi-path symbolic execution, then decides which candidate
/// invariants hold (Houdini: Flanagan and Leino, FME 2001), with one
/// formula: each candidate c is assumed where a front-end assumes it as
/// `!on || c`, with a Boolean static variable on, and asserted as a
/// property whose description is `candidate invariant: c` (and whose
/// condition is `!on || c`). The variables of the candidates are those
/// whose names start with candidate_symbol_prefix (`__CPROVER_candidate$`,
/// from the builtin `__CPROVER_candidate("c")` of C or cprover.Candidate of
/// Go), whose pretty names are the candidates. The properties are solved
/// with each kept candidate's variable assumed true and each other's
/// false; the candidates whose properties fail in a model are dropped
/// before the next solve, until a solve finds no property that fails. The
/// properties are then decided (with their traces) under the kept
/// candidates, and the properties of the dropped ones are reported as such.
class houdini_symex_checkert : public multi_path_symex_checkert
{
public:
  houdini_symex_checkert(
    const optionst &options,
    ui_message_handlert &ui_message_handler,
    abstract_goto_modelt &goto_model);

  /// The prefix of the descriptions of the candidates' properties.
  static const char *const candidate_prefix;
  /// The prefix of the names of the candidates' variables.
  static const char *const candidate_symbol_prefix;

protected:
  void run_property_decider(
    incremental_goto_checkert::resultt &result,
    propertiest &properties,
    std::chrono::duration<double> solver_runtime) override;

  /// The variables of the candidates (their literals) by candidate.
  std::map<std::string, exprt> candidates;
  /// Whether each candidate is kept.
  std::map<std::string, bool> kept;
  bool houdini_done = false;
  /// Whether the assumptions of a satisfiable solve are pushed (for its
  /// trace, until the next call).
  bool pushed = false;
  /// Whether a solve failed (the solver ran out of memory, say): the
  /// properties not decided before are errors, and the solver, which may
  /// be in an invalid state, is not called again.
  bool solver_failed = false;

  /// The candidates' variables in the equation.
  void find_candidates();
  /// Houdini: the solves, until no kept candidate fails.
  void houdini(propertiest &properties);
  /// Solves the properties to check under the current candidates: \return
  /// the result; if satisfiable, the contexts stay pushed (see pushed).
  decision_proceduret::resultt solve_once(
    propertiest &properties,
    std::unordered_set<irep_idt> &updated_properties);
  void pop_if_pushed();
  /// The candidate of property \p info, or the empty string.
  std::string candidate_of(const property_infot &info) const;

  /// Decides the properties (run_property_decider, before the
  /// reachability goals are hidden).
  void decide_properties(
    incremental_goto_checkert::resultt &result,
    propertiest &properties,
    std::chrono::duration<double> solver_runtime);
  /// With --houdini-vacuity: which properties the kept candidates make
  /// unreachable (see add_houdini_reachability_goals).
  void decide_reachability(propertiest &properties);
};

/// The prefix of the descriptions of the reachability goals.
extern const char *const houdini_reachability_prefix;

/// For --houdini-vacuity (H5 of doc/architectural/go-verification-
/// roadmap.md), before the properties are labelled: before each assertion
/// of the program's functions (not of candidates, the library or the
/// runtime), a reachability goal: an assertion of false, of property class
/// `reachability`, which fails where the assertion is reached. Houdini
/// decides them under the kept candidates, then without candidates: a
/// property whose goal holds under the kept candidates, but not without
/// them, holds vacuously because of the candidates.
void add_houdini_reachability_goals(goto_modelt &goto_model);

/// After the properties are labelled: each reachability goal names the
/// property it is for (`reachability of <id>`).
void name_houdini_reachability_goals(goto_modelt &goto_model);

#endif // CPROVER_GOTO_CHECKER_HOUDINI_SYMEX_CHECKER_H
