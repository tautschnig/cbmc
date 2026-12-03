/*******************************************************************\

Module: Performance findings: targets of calls through function pointers

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings: the functions a call through a function pointer
/// may call. As in remove_function_pointers, these are the functions of the
/// model whose address is taken and whose type matches the pointer's: a
/// closed-world assumption, which holds for a program but not for a
/// library whose clients may pass their own callbacks. A call through a
/// pointer loaded from a struct member (`a->format->read_data(...)`) may
/// only call the functions the model stores in that member, if it only
/// stores addresses of functions in it (in initialisers or assignments),
/// or parameters that all calls pass such addresses for
/// (`f->read_data = read_data;` in a registration function).

#ifndef CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_FUNCTION_POINTERS_H
#define CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_FUNCTION_POINTERS_H

#include <util/irep.h>

#include <map>
#include <optional>
#include <set>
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

  /// \param function: the function operand of a call
  /// \return the functions the call may call if it is a call through a
  ///   member of a struct that the model only sets to the addresses of
  ///   functions (a vtable), else an empty optional; an empty list if the
  ///   member holds callbacks of clients
  std::optional<std::vector<irep_idt>>
  stored_candidates(const exprt &function) const;

  /// A member of a struct or union type: tag and component name.
  using membert = std::pair<irep_idt, irep_idt>;
  /// A parameter: function and index.
  using parametert = std::pair<irep_idt, std::size_t>;

private:
  std::map<std::string, std::vector<irep_idt>> by_signature;

  /// The functions whose addresses the model stores in each member of
  /// function-pointer type, and the parameters it stores in it.
  std::map<membert, std::vector<irep_idt>> by_member;
  std::map<membert, std::set<parametert>> member_parameters;
  /// Members that the model also stores other values in (call results,
  /// loaded pointers): their candidates are chosen by type.
  std::set<membert> member_escaped;
  /// The functions whose addresses calls pass for each parameter of
  /// function-pointer type, and the parameters of the callers they pass.
  std::map<parametert, std::vector<irep_idt>> passed_functions;
  std::map<parametert, std::set<parametert>> passed_parameters;
  /// Parameters that some call passes another value for.
  std::set<parametert> parameter_escaped;
  /// The parameters of each function, by identifier.
  std::map<irep_idt, parametert> parameter_of;
  /// Functions whose address is taken: they may be called with any value.
  std::set<irep_idt> address_taken;

  void collect(const exprt &expr, const namespacet &ns);
  /// Record what \p value stores in members of function-pointer type:
  /// \p member is the member it is the value of, if any.
  void collect_stored(
    const exprt &value,
    const std::optional<membert> &member,
    const namespacet &ns);
  /// What may be passed for a parameter, or stored in a member.
  enum class sourcet
  {
    /// Only the addresses of the functions collected.
    KNOWN,
    /// Also values that the model computes (call results, loaded
    /// pointers): the candidates are chosen by type.
    COMPUTED,
    /// Also callbacks of the library's clients: the parameter of a function
    /// that the model does not call (an entry point), and whose address it
    /// does not take.
    CLIENT
  };
  /// Add the functions that may be passed for \p parameter to \p result.
  sourcet passed(
    const parametert &parameter,
    std::set<parametert> &visited,
    std::vector<irep_idt> &result) const;
  /// \return the functions stored in the member that \p pointer reads:
  ///   none if the member is not known, an empty list if it holds
  ///   callbacks of clients
  std::optional<std::vector<irep_idt>>
  member_candidates(const exprt &pointer) const;
};

#endif // CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_FUNCTION_POINTERS_H
