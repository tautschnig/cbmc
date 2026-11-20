/*******************************************************************\

Module: Candidate function contracts for Houdini

Author: Kiro

\*******************************************************************/

/// \file
/// Candidate function contracts (H2 of
/// doc/architectural/go-verification-roadmap.md), decided by Houdini over
/// the bounded executions of the whole program: likely contracts, which
/// DFCC (--enforce-contract, --replace-call-with-contract) can then check
/// for all executions.

#ifndef CPROVER_GOTO_INSTRUMENT_FUNCTION_CONTRACT_CANDIDATES_H
#define CPROVER_GOTO_INSTRUMENT_FUNCTION_CONTRACT_CANDIDATES_H

class goto_modelt;
class message_handlert;

/// For each function of the program (but main) that is only called
/// directly: candidate preconditions (comparisons of its integer
/// parameters with 0, with the function's constants and with each other;
/// its pointer parameters are not null), asserted at each call; and
/// candidate postconditions (comparisons of the returned integer with 0,
/// the constants and the parameters' values on entry; a returned pointer
/// is not null), asserted at each return. Each is guarded by a variable
/// that Houdini (--houdini) decides; the properties are described as
/// `candidate invariant: f requires c` and `... f ensures c`. Run before
/// the library is linked.
void add_function_contract_candidates(
  goto_modelt &goto_model,
  message_handlert &message_handler);

#endif // CPROVER_GOTO_INSTRUMENT_FUNCTION_CONTRACT_CANDIDATES_H
