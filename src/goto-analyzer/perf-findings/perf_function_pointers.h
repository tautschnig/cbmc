/*******************************************************************\

Module: Performance findings: targets of calls through function pointers

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings: the functions a call through a function pointer
/// may call. As in remove_function_pointers, these are the functions of the
/// model whose address is taken and whose type matches the pointer's: a
/// closed-world assumption, which holds for a program but not for a
/// library whose clients may pass their own callbacks.

#ifndef CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_FUNCTION_POINTERS_H
#define CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_FUNCTION_POINTERS_H

#include <util/irep.h>

#include <map>
#include <optional>
#include <string>
#include <vector>

class exprt;
class goto_modelt;
class namespacet;
class typet;

/// The functions whose address is taken, by type.
class perf_function_pointerst
{
public:
  /// Calls with more candidates than this are not resolved.
  static const std::size_t max_candidates = 16;

  /// Collect the functions whose address \p goto_model takes.
  void collect(const goto_modelt &goto_model);

  /// \param function: the function operand of a call
  /// \param ns: the namespace
  /// \param limit: the largest number of candidates returned
  /// \return the functions the call may call if it is a call through a
  ///   function pointer with between 1 and \p limit candidates, else an
  ///   empty optional
  std::optional<std::vector<irep_idt>> candidates(
    const exprt &function,
    const namespacet &ns,
    std::size_t limit = max_candidates) const;

private:
  std::map<std::string, std::vector<irep_idt>> by_signature;

  void collect(const exprt &expr, const namespacet &ns);
};

#endif // CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_FUNCTION_POINTERS_H
