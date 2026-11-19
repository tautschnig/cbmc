/*******************************************************************\

Module: Symbolic Execution

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Symbolic Execution: checks of the final state for global deadlocks
///
/// A thread that calls `__CPROVER_blocked_until(cond)` stops there. It is
/// blocked at the end of the execution if `cond`, evaluated after all events
/// of all threads, is false: the call evaluates `cond` in an atomic section
/// that the memory model orders after all other events. Once all threads
/// have been executed, the value of `__CPROVER_deadlocked()` is constrained
/// to whether the main thread is blocked and every other spawned thread has
/// terminated or is blocked.

#include <util/c_types.h>
#include <util/exception_utils.h>
#include <util/expr_util.h>
#include <util/simplify_expr.h>
#include <util/std_expr.h>

#include "goto_symex.h"

/// The name of the symbol that `__CPROVER_deadlocked()` returns.
static const irep_idt &deadlocked_identifier()
{
  static const irep_idt id{"symex::deadlocked"};
  return id;
}

/// The shared symbol that `__CPROVER_deadlocked()` reads.
static symbol_exprt deadlocked_symbol(goto_symex_statet &state)
{
  if(!state.symbol_table.has_symbol(deadlocked_identifier()))
  {
    symbolt symbol{deadlocked_identifier(), bool_typet{}, ID_C};
    symbol.base_name = "deadlocked";
    symbol.is_static_lifetime = true;
    symbol.is_file_local = true;
    state.symbol_table.insert(std::move(symbol));
  }
  return symbol_exprt{deadlocked_identifier(), bool_typet{}};
}

void goto_symext::symex_blocked_until(
  statet &state,
  const exprt::operandst &arguments)
{
  if(arguments.size() != 1)
  {
    throw incorrect_goto_program_exceptiont(
      "__CPROVER_blocked_until expects one argument",
      state.source.pc->source_location());
  }

  if(!state.reachable)
  {
    symex_transition(state);
    return;
  }

  // Evaluate the condition in a final atomic section: its reads of shared
  // objects are ordered after all non-final events. In an atomic section,
  // that section is final, so that what it computes for the condition
  // (e.g., temporaries of a condition with side effects) is, too.
  // (writes on other paths, which left the section before, as a panic
  // does, are not of this one)
  const auto writes_here = [&state]()
  {
    for(const auto &write : state.written_in_atomic_section)
    {
      for(const auto &guard : write.second)
      {
        exprt both = and_exprt{guard.as_expr(), state.guard.as_expr()};
        simplify(both, namespacet{state.symbol_table});
        if(!both.is_false())
          return true;
      }
    }
    return false;
  };
  if(state.atomic_section_id == 0)
    symex_atomic_begin(state);
  else if(writes_here())
  {
    throw incorrect_goto_program_exceptiont(
      "__CPROVER_blocked_until in an atomic section that writes shared "
      "objects",
      state.source.pc->source_location());
  }
  target.final_atomic_sections.insert(state.atomic_section_id);

  exprt condition = clean_expr(arguments.front(), state, false);
  exprt l2_condition = state.rename(std::move(condition), ns).get();
  do_simplify(l2_condition, state.value_set);

  exprt blocked =
    and_exprt{state.guard.as_expr(), boolean_negate(l2_condition)};
  do_simplify(blocked, state.value_set);
  exprt &thread_blocked = state.threads[state.source.thread_nr].blocked;
  if(thread_blocked.is_false())
    thread_blocked = std::move(blocked);
  else if(!blocked.is_false())
    thread_blocked = or_exprt{std::move(thread_blocked), std::move(blocked)};

  symex_atomic_end(state);
  // The thread stops here. This is no assumption (which would make the
  // execution infeasible with a single thread): the path's guard is false,
  // and a single thread's guard when it returns from a function excludes
  // the path (see pop_frame), so that the guards with which a thread stops
  // exclude each other.
  exprt &stopped = state.call_stack().top().stopped;
  stopped = stopped.is_false()
              ? state.guard.as_expr()
              : or_exprt{std::move(stopped), state.guard.as_expr()};
  state.guard.add(false_exprt{});
  state.reachable = false;

  symex_transition(state);
}

void goto_symext::symex_deadlocked(statet &state, const exprt &lhs)
{
  if(!state.reachable)
  {
    symex_transition(state);
    return;
  }

  if(state.atomic_section_id != 0)
  {
    throw incorrect_goto_program_exceptiont(
      "__CPROVER_deadlocked cannot be used in an atomic section",
      state.source.pc->source_location());
  }

  // Read the value in a final atomic section, which places what follows
  // (typically an assertion) after all non-final events in a trace.
  symex_atomic_begin(state);
  target.final_atomic_sections.insert(state.atomic_section_id);
  const exprt deadlocked = state.rename(deadlocked_symbol(state), ns).get();
  // with threads, a fresh name (whose value the shared read constrains)
  state.deadlocked_symbols.emplace(deadlocked, state.source);

  // Assign within the atomic section: renaming the value again outside it
  // would read the shared symbol again.
  if(lhs.is_not_nil())
  {
    exprt cleaned_lhs = clean_expr(lhs, state, true);
    symex_assign(
      state,
      cleaned_lhs,
      typecast_exprt::conditional_cast(deadlocked, cleaned_lhs.type()));
  }

  symex_atomic_end(state);

  symex_transition(state);
}

void goto_symext::add_deadlock_constraint(statet &state)
{
  if(state.deadlocked_symbols.empty())
    return;

  // The main thread is blocked, ...
  exprt::operandst conjuncts{state.threads.front().blocked};
  // ... and every other thread that was spawned has terminated or is
  // blocked (a thread that is neither, e.g., at an unwinding bound or
  // because of an assumption, is not).
  for(std::size_t t = 1; t < state.threads.size(); ++t)
  {
    const statet::threadt &thread = state.threads[t];
    conjuncts.push_back(or_exprt{
      boolean_negate(thread.guard.as_expr()), thread.ended, thread.blocked});
  }
  exprt deadlocked = conjunction(conjuncts);
  do_simplify(deadlocked, state.value_set);

  for(const auto &symbol_and_source : state.deadlocked_symbols)
  {
    target.constraint(
      equal_exprt{symbol_and_source.first, deadlocked},
      "deadlocked",
      symbol_and_source.second);
  }
}
