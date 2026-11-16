/*******************************************************************\

Module: Symbolic Execution

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Symbolic Execution: annotations of plain accesses for the data-race
/// check of the memory model

#include <util/c_types.h>
#include <util/expr_util.h>
#include <util/pointer_expr.h>

#include "goto_symex.h"

void goto_symext::symex_race_access(
  statet &state,
  const exprt::operandst &arguments,
  bool write)
{
  // Without threads, or without the check, there is nothing to race with.
  if(
    !state.reachable || arguments.size() != 1 ||
    !symex_config.data_race_check || state.threads.size() <= 1)
  {
    symex_transition(state);
    return;
  }

  // The object of the pointer as the program typed it.
  exprt pointer = skip_typecast(arguments.front());
  if(
    pointer.type().id() != ID_pointer ||
    to_pointer_type(pointer.type()).base_type().id() == ID_empty)
  {
    pointer =
      typecast_exprt{arguments.front(), pointer_type(unsigned_char_type())};
  }
  const dereference_exprt object{pointer};

  state.plain_access = true;
  if(write)
  {
    // An assignment of the value it has, atomically: an access, but no
    // change.
    const bool own_section = state.atomic_section_id == 0;
    if(own_section)
    {
      symex_atomic_begin(state);
      target.internal_atomic_sections.insert(state.atomic_section_id);
    }
    const exprt lhs = clean_expr(object, state, true);
    const exprt rhs = clean_expr(object, state, false);
    symex_assign(state, lhs, rhs);
    if(own_section)
      symex_atomic_end(state);
  }
  else
  {
    const exprt read = clean_expr(object, state, false);
    const exprt renamed = state.rename(read, ns).get();
    (void)renamed;
  }
  state.plain_access = false;

  symex_transition(state);
}

void goto_symext::symex_atomic_observe(
  statet &state,
  const exprt::operandst &arguments)
{
  if(
    !state.reachable || arguments.size() != 1 ||
    !symex_config.data_race_check || state.atomic_section_id == 0)
  {
    symex_transition(state);
    return;
  }

  exprt condition = clean_expr(arguments.front(), state, false);
  exprt observes = and_exprt{
    state.guard.as_expr(), state.rename(std::move(condition), ns).get()};
  do_simplify(observes, state.value_set);
  auto entry =
    target.observing_atomic_sections.emplace(state.atomic_section_id, observes);
  if(!entry.second)
    entry.first->second = or_exprt{entry.first->second, std::move(observes)};

  symex_transition(state);
}
