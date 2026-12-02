/*******************************************************************\

Module: Lock operations of concurrent programs

Author: Kiro

\*******************************************************************/

/// \file
/// The lock operations that the analyses of concurrent programs recognise
/// (see lock_operations.h).

#include "lock_operations.h"

#include <util/cprover_prefix.h>
#include <util/prefix.h>
#include <util/std_expr.h>

#include <goto-programs/goto_functions.h>

#include <set>
#include <vector>

lock_operationt lock_operation(const irep_idt &callee)
{
  if(
    callee == "pthread_mutex_lock" || callee == "pthread_rwlock_wrlock" ||
    callee == "pthread_spin_lock")
  {
    return lock_operationt::ACQUIRE;
  }
  if(callee == "pthread_rwlock_rdlock")
    return lock_operationt::ACQUIRE_READ;
  if(
    callee == "pthread_mutex_trylock" || callee == "pthread_rwlock_trywrlock" ||
    callee == "pthread_spin_trylock")
  {
    return lock_operationt::TRY_ACQUIRE;
  }
  if(callee == "pthread_rwlock_tryrdlock")
    return lock_operationt::TRY_ACQUIRE_READ;
  if(
    callee == "pthread_mutex_unlock" || callee == "pthread_rwlock_unlock" ||
    callee == "pthread_spin_unlock")
  {
    return lock_operationt::RELEASE;
  }
  if(callee == "pthread_cond_wait" || callee == "pthread_cond_timedwait")
    return lock_operationt::WAIT;
  return lock_operationt::NONE;
}

std::size_t lock_argument(lock_operationt operation)
{
  return operation == lock_operationt::WAIT ? 1 : 0;
}

bool is_acquisition(lock_operationt operation)
{
  return operation == lock_operationt::ACQUIRE ||
         operation == lock_operationt::ACQUIRE_READ ||
         operation == lock_operationt::TRY_ACQUIRE ||
         operation == lock_operationt::TRY_ACQUIRE_READ;
}

bool is_attempt(lock_operationt operation)
{
  return operation == lock_operationt::TRY_ACQUIRE ||
         operation == lock_operationt::TRY_ACQUIRE_READ;
}

bool is_read_acquisition(lock_operationt operation)
{
  return operation == lock_operationt::ACQUIRE_READ ||
         operation == lock_operationt::TRY_ACQUIRE_READ;
}

bool is_release(lock_operationt operation)
{
  return operation == lock_operationt::RELEASE ||
         operation == lock_operationt::WAIT;
}

/// The function that \p instruction calls directly, or empty.
static irep_idt called_function(const goto_programt::instructiont &instruction)
{
  if(
    !instruction.is_function_call() ||
    instruction.call_function().id() != ID_symbol)
  {
    return {};
  }
  return to_symbol_expr(instruction.call_function()).identifier();
}

std::optional<lock_callt>
lock_call(const goto_programt::instructiont &instruction)
{
  const lock_operationt operation =
    lock_operation(called_function(instruction));
  const std::size_t argument = lock_argument(operation);
  if(
    operation == lock_operationt::NONE ||
    instruction.call_arguments().size() <= argument)
  {
    return {};
  }
  return lock_callt{operation, instruction.call_arguments()[argument]};
}

/// \p e without its typecasts.
static const exprt &strip_typecasts(const exprt &e)
{
  const exprt *p = &e;
  while(p->id() == ID_typecast)
    p = &to_typecast_expr(*p).op();
  return *p;
}

/// Whether \p id is a function of \p functions that aborts unless its
/// argument holds (assume_abort_if_not).
static bool is_assume_function(
  const goto_functionst::function_mapt &functions,
  const irep_idt &id)
{
  const auto f = functions.find(id);
  if(f == functions.end() || !f->second.body_available())
    return false;
  for(const auto &instruction : f->second.body.instructions)
  {
    if(
      instruction.is_function_call() && called_function(instruction) != "abort")
    {
      return false;
    }
    if(instruction.is_assign() || instruction.is_atomic_begin())
      return false;
  }
  return true;
}

/// The value a of the check `v == a` (or `a == v`) that \p condition is,
/// if a is a constant.
static std::optional<exprt>
checked_value(const exprt &condition, const irep_idt &v)
{
  const exprt &c = strip_typecasts(condition);
  if(c.id() != ID_equal)
    return {};
  const exprt &l = strip_typecasts(to_equal_expr(c).lhs());
  const exprt &r = strip_typecasts(to_equal_expr(c).rhs());
  if(
    l.id() == ID_symbol && to_symbol_expr(l).identifier() == v &&
    r.is_constant())
  {
    return r;
  }
  if(
    r.id() == ID_symbol && to_symbol_expr(r).identifier() == v &&
    l.is_constant())
  {
    return l;
  }
  return {};
}

emulated_lockst find_emulated_locks(
  const goto_functionst &goto_functions,
  const std::function<bool(const irep_idt &)> &is_global)
{
  const auto &functions = goto_functions.function_map;
  emulated_lockst result;
  std::map<irep_idt, std::pair<lock_operationt, irep_idt>> releases;
  std::set<irep_idt> acquired;
  for(const auto &f : functions)
  {
    if(
      has_prefix(id2string(f.first), CPROVER_PREFIX) ||
      !f.second.body_available())
    {
      continue;
    }
    std::vector<const goto_programt::instructiont *> steps;
    for(const auto &instruction : f.second.body.instructions)
    {
      if(
        instruction.is_decl() || instruction.is_dead() ||
        instruction.is_skip() || instruction.is_location() ||
        instruction.is_end_function())
      {
        continue;
      }
      steps.push_back(&instruction);
    }
    // ATOMIC_BEGIN, [assume(v == a)], v = k, ATOMIC_END
    if(
      steps.size() < 3 || steps.size() > 4 ||
      !steps.front()->is_atomic_begin() || !steps.back()->is_atomic_end())
    {
      continue;
    }
    const auto &write = *steps[steps.size() - 2];
    if(
      !write.is_assign() || write.assign_lhs().id() != ID_symbol ||
      !is_global(to_symbol_expr(write.assign_lhs()).identifier()))
    {
      continue;
    }
    const exprt &k = strip_typecasts(write.assign_rhs());
    if(!k.is_constant())
      continue;
    const irep_idt v = to_symbol_expr(write.assign_lhs()).identifier();
    std::optional<exprt> a;
    if(steps.size() == 4)
    {
      const auto &check = *steps[1];
      if(check.is_assume())
        a = checked_value(check.condition(), v);
      else if(
        check.is_function_call() && check.call_arguments().size() == 1 &&
        is_assume_function(functions, called_function(check)))
      {
        a = checked_value(check.call_arguments()[0], v);
      }
      if(!a.has_value())
        continue;
    }
    if(a.has_value() && a->is_zero() && !k.is_zero())
    {
      result.functions[f.first] = {lock_operationt::ACQUIRE, v};
      acquired.insert(v);
      result.locked_value[v] = write.assign_rhs();
    }
    else if(k.is_zero() && (!a.has_value() || !a->is_zero()))
      releases[f.first] = {lock_operationt::RELEASE, v};
  }
  for(const auto &release : releases)
  {
    if(acquired.count(release.second.second) != 0)
      result.functions.insert(release);
  }
  return result;
}
