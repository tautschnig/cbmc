/*******************************************************************\

Module: Lock operations of concurrent programs

Author: Kiro

\*******************************************************************/

/// \file
/// The lock operations that the analyses of concurrent programs recognise
/// (see lock_operations.h).

#include "lock_operations.h"

#include <util/cprover_prefix.h>
#include <util/namespace.h>
#include <util/pointer_expr.h>
#include <util/prefix.h>
#include <util/simplify_expr.h>
#include <util/std_expr.h>
#include <util/symbol_table.h>

#include <goto-programs/goto_functions.h>

#include <algorithm>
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

lock_kindt lock_kind(const irep_idt &callee)
{
  const std::string &name = id2string(callee);
  if(
    has_prefix(name, "pthread_mutex_") || callee == "pthread_cond_wait" ||
    callee == "pthread_cond_timedwait")
  {
    return lock_kindt::MUTEX;
  }
  if(has_prefix(name, "pthread_spin_"))
    return lock_kindt::SPIN;
  if(has_prefix(name, "pthread_rwlock_"))
    return lock_kindt::RWLOCK;
  return lock_kindt::NONE;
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

static bool is_trivial(const goto_programt::instructiont &instruction)
{
  return instruction.is_decl() || instruction.is_dead() ||
         instruction.is_skip() || instruction.is_location();
}

/// Whether \p id is a function of \p functions that is exactly
/// `if(c == 0) abort();` for its parameter c (SV-COMP's
/// assume_abort_if_not), where abort has no body (the C library's, which
/// does not return): so it returns only if its argument is not 0.
static bool is_assume_function(
  const goto_functionst::function_mapt &functions,
  const irep_idt &id)
{
  const auto f = functions.find(id);
  if(
    f == functions.end() || !f->second.body_available() ||
    f->second.parameter_identifiers.size() != 1)
  {
    return false;
  }
  const auto abort = functions.find("abort");
  if(abort != functions.end() && abort->second.body_available())
    return false;
  const irep_idt &parameter = f->second.parameter_identifiers.front();
  const auto &body = f->second.body;
  std::vector<goto_programt::const_targett> steps;
  for(auto it = body.instructions.begin(); it != body.instructions.end(); ++it)
  {
    if(!is_trivial(*it))
      steps.push_back(it);
  }
  if(
    steps.size() != 3 || !steps[0]->is_goto() ||
    called_function(*steps[1]) != "abort" || !steps[2]->is_end_function())
  {
    return false;
  }
  // the jump over abort() is taken iff the parameter is not 0: c, c != 0 or
  // !(c == 0)
  auto target = steps[0]->get_target();
  while(target != body.instructions.end() && is_trivial(*target))
    ++target;
  if(target != steps[2])
    return false;
  const exprt &condition = steps[0]->condition();
  const exprt *c = &condition;
  if(
    condition.id() == ID_notequal &&
    to_notequal_expr(condition).rhs().is_zero())
  {
    c = &to_notequal_expr(condition).lhs();
  }
  else if(
    condition.id() == ID_not && to_not_expr(condition).op().id() == ID_equal &&
    to_equal_expr(to_not_expr(condition).op()).rhs().is_zero())
  {
    c = &to_equal_expr(to_not_expr(condition).op()).lhs();
  }
  const exprt &v = strip_typecasts(*c);
  return v.id() == ID_symbol && to_symbol_expr(v).identifier() == parameter;
}

/// Whether \p e is \p target under casts that keep whether it is 0
/// (to bool, and to integer types at least as wide).
static bool keeps_zero(const exprt &e, const exprt &target)
{
  auto integer = [](const typet &t)
  {
    return t.id() == ID_signedbv || t.id() == ID_unsignedbv ||
           t.id() == ID_c_bool;
  };
  const exprt *p = &e;
  while(p->id() == ID_typecast)
  {
    const exprt &op = to_typecast_expr(*p).op();
    const typet &t = p->type();
    const typet &from = op.type();
    const bool widening =
      integer(t) && (from.id() == ID_bool ||
                     (integer(from) && to_bitvector_type(t).get_width() >=
                                         to_bitvector_type(from).get_width()));
    if(t.id() != ID_bool && !widening)
      return false;
    p = &op;
  }
  return *p == target;
}

/// \p value converted to \p type, if that is a constant.
static std::optional<exprt> constant_in(const exprt &value, const typet &type)
{
  const symbol_tablet no_symbols;
  const namespacet ns{no_symbols};
  exprt v = simplify_expr(typecast_exprt::conditional_cast(value, type), ns);
  if(!v.is_constant())
    return {};
  return v;
}

/// The value a of the check `v == a` (or `a == v`) that \p condition is,
/// in v's type, if a is a constant and v is \p variable under casts that
/// keep whether it is 0.
static std::optional<exprt>
checked_value(const exprt &condition, const exprt &variable)
{
  const exprt &c = strip_typecasts(condition);
  if(c.id() != ID_equal)
    return {};
  const exprt &l = to_equal_expr(c).lhs();
  const exprt &r = to_equal_expr(c).rhs();
  if(keeps_zero(l, variable))
    return constant_in(r, variable.type());
  if(keeps_zero(r, variable))
    return constant_in(l, variable.type());
  return {};
}

/// One emulated lock function.
struct emulated_lock_functiont
{
  lock_operationt operation;
  /// the global lock variable, or none for *p
  std::optional<irep_idt> variable;
  /// the index of the parameter p (of *p)
  std::size_t parameter = 0;
  typet type;
  bool checks = false;
  exprt stored;
};

/// The emulated lock function that \p f is, if any (see
/// find_emulated_locks).
static std::optional<emulated_lock_functiont> emulated_lock_function(
  const goto_functionst::function_mapt &functions,
  const goto_functionst::goto_functiont &f,
  const std::function<bool(const irep_idt &)> &is_global)
{
  std::vector<const goto_programt::instructiont *> steps;
  for(const auto &instruction : f.body.instructions)
  {
    if(!is_trivial(instruction) && !instruction.is_end_function())
      steps.push_back(&instruction);
  }
  // ATOMIC_BEGIN, [assume(v == a)], v = k, ATOMIC_END
  if(
    steps.size() < 3 || steps.size() > 4 || !steps.front()->is_atomic_begin() ||
    !steps.back()->is_atomic_end() || !steps[steps.size() - 2]->is_assign())
  {
    return {};
  }
  const auto &write = *steps[steps.size() - 2];
  const exprt &v = write.assign_lhs();
  // (an integer or _Bool variable: no float, whose constants convert
  // inexactly)
  if(
    v.type().id() != ID_signedbv && v.type().id() != ID_unsignedbv &&
    v.type().id() != ID_c_bool)
  {
    return {};
  }
  emulated_lock_functiont lock;
  if(v.id() == ID_symbol && is_global(to_symbol_expr(v).identifier()))
    lock.variable = to_symbol_expr(v).identifier();
  else if(v.id() == ID_dereference)
  {
    const exprt &p = strip_typecasts(to_dereference_expr(v).pointer());
    const auto &parameters = f.parameter_identifiers;
    const auto found = p.id() == ID_symbol ? std::find(
                                               parameters.begin(),
                                               parameters.end(),
                                               to_symbol_expr(p).identifier())
                                           : parameters.end();
    if(found == parameters.end())
      return {};
    lock.parameter = static_cast<std::size_t>(found - parameters.begin());
  }
  else
    return {};
  const auto k = constant_in(write.assign_rhs(), v.type());
  if(!k.has_value())
    return {};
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
      return {};
  }
  if(a.has_value() && a->is_zero() && !k->is_zero())
    lock.operation = lock_operationt::ACQUIRE;
  else if(k->is_zero() && (!a.has_value() || !a->is_zero()))
    lock.operation = lock_operationt::RELEASE;
  else
    return {};
  lock.type = v.type();
  lock.checks = a.has_value();
  lock.stored = write.assign_rhs();
  return lock;
}

emulated_lockst find_emulated_locks(
  const goto_functionst &goto_functions,
  const std::function<bool(const irep_idt &)> &is_global)
{
  const auto &functions = goto_functions.function_map;
  std::map<irep_idt, emulated_lock_functiont> found;
  std::set<irep_idt> acquired;
  bool parameter_acquired = false;
  for(const auto &f : functions)
  {
    if(
      has_prefix(id2string(f.first), CPROVER_PREFIX) ||
      !f.second.body_available())
    {
      continue;
    }
    auto lock = emulated_lock_function(functions, f.second, is_global);
    if(!lock.has_value())
      continue;
    if(lock->operation == lock_operationt::ACQUIRE)
    {
      if(lock->variable.has_value())
        acquired.insert(*lock->variable);
      else
        parameter_acquired = true;
    }
    found.emplace(f.first, std::move(*lock));
  }
  emulated_lockst result;
  for(const auto &entry : found)
  {
    const emulated_lock_functiont &lock = entry.second;
    const bool acquire = lock.operation == lock_operationt::ACQUIRE;
    if(lock.variable.has_value())
    {
      if(!acquire && acquired.count(*lock.variable) == 0)
        continue;
      result.functions[entry.first] = {lock.operation, *lock.variable};
      if(acquire)
        result.locked_value[*lock.variable] = lock.stored;
    }
    else
    {
      if(!acquire && !parameter_acquired)
        continue;
      result.parameter_functions[entry.first] = {
        lock.operation, lock.parameter};
    }
    result.lock_types[entry.first] = lock.type;
    if(lock.checks)
      result.checks.insert(entry.first);
  }
  return result;
}
