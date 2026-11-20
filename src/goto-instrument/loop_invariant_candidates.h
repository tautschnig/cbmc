/*******************************************************************\

Module: Candidate loop invariants for Houdini

Author: Kiro

\*******************************************************************/

/// \file
/// Candidate loop invariants (H1 of
/// doc/architectural/go-verification-roadmap.md): each loop without an
/// invariant gets, as its loop contract, the conjunction of candidates,
/// each guarded by a variable that Houdini (--houdini) decides; DFCC
/// (--apply-loop-contracts) turns them into the base case and the step.

#ifndef CPROVER_GOTO_INSTRUMENT_LOOP_INVARIANT_CANDIDATES_H
#define CPROVER_GOTO_INSTRUMENT_LOOP_INVARIANT_CANDIDATES_H

class goto_modelt;
class message_handlert;

/// Gives each loop of the program's functions that has no loop invariant
/// the candidates: comparisons of the integer variables that the loop
/// assigns or tests with each other, with 0 and with the loop's
/// constants; their values on loop entry (never decreasing, never
/// increasing); and, for the pointers that the loop assigns, that they
/// point to the object they pointed to on entry. Run before DFCC.
void add_loop_invariant_candidates(
  goto_modelt &goto_model,
  message_handlert &message_handler);

/// After DFCC: each assertion of a loop invariant (base case and step)
/// whose conjuncts are candidates becomes one assertion per candidate,
/// described as Houdini expects (`candidate invariant: c`).
void label_loop_invariant_candidates(goto_modelt &goto_model);

#endif // CPROVER_GOTO_INSTRUMENT_LOOP_INVARIANT_CANDIDATES_H
