/*******************************************************************\

Module: Thread-modular verification: objects that threads reach through
        pointers

Author: Kiro

\*******************************************************************/

/// \file
/// Thread-modular verification of the objects that threads reach through
/// pointers (see thread_modular_heap.h).

#include "thread_modular_heap.h"

#include <util/arith_tools.h>
#include <util/c_types.h>
#include <util/cprover_prefix.h>
#include <util/expr_initializer.h>
#include <util/fresh_symbol.h>
#include <util/namespace.h>
#include <util/pointer_expr.h>
#include <util/pointer_offset_size.h>
#include <util/prefix.h>
#include <util/replace_symbol.h>
#include <util/simplify_expr.h>
#include <util/std_code.h>
#include <util/std_expr.h>
#include <util/string_constant.h>
#include <util/symbol_table_base.h>

#include <goto-programs/goto_model.h>

#include <algorithm>
#include <optional>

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

const char *const heap_protectiont::object_variable =
  CPROVER_PREFIX "lock_invariant_object";

namespace
{
irep_idt called(const goto_programt::instructiont &instruction)
{
  if(
    !instruction.is_function_call() ||
    instruction.call_function().id() != ID_symbol)
  {
    return {};
  }
  return to_symbol_expr(instruction.call_function()).identifier();
}

/// \p expr without its typecasts (to compare the objects of locks and
/// accesses).
exprt without_casts(const exprt &expr)
{
  if(expr.id() == ID_typecast)
    return without_casts(to_typecast_expr(expr).op());
  exprt result = expr;
  for(auto &op : result.operands())
    op = without_casts(op);
  return result;
}

/// Whether the lvalue \p expr is in an object that a pointer points to
/// (its root, through members, indices and casts, is a dereference).
bool through_pointer(const exprt &expr)
{
  const exprt *e = &expr;
  while(e->id() == ID_member || e->id() == ID_index || e->id() == ID_typecast)
    e = &e->operands().front();
  return e->id() == ID_dereference;
}

/// Whether \p expr mentions the variable \p id.
bool mentions(const exprt &expr, const irep_idt &id)
{
  bool found = false;
  expr.visit_pre(
    [&](const exprt &e)
    {
      if(e.id() == ID_symbol && to_symbol_expr(e).identifier() == id)
        found = true;
    });
  return found;
}

/// The root variable of the lvalue \p lvalue, if it is not under a
/// dereference.
irep_idt root_variable(const exprt &lvalue)
{
  const exprt *e = &lvalue;
  while(e->id() == ID_member || e->id() == ID_index || e->id() == ID_typecast)
    e = &e->operands().front();
  if(e->id() == ID_symbol)
    return to_symbol_expr(*e).identifier();
  return {};
}

/// Whether \p type is that of a POSIX synchronisation object.
bool is_synchronisation_type(const typet &type)
{
  const irep_idt &name = type.get(ID_C_typedef);
  return name == "pthread_mutex_t" || name == "pthread_cond_t" ||
         name == "pthread_rwlock_t" || name == "pthread_spinlock_t" ||
         name == "pthread_barrier_t" || name == "pthread_once_t";
}

/// \p symbol at \p location (linking needs the locations of symbols).
symbol_exprt at(symbol_exprt symbol, const source_locationt &location)
{
  symbol.add_source_location() = location;
  return symbol;
}

/// \p location for ghost code, which the checks of the program (such as of
/// its pointers) leave alone: its pointers are valid by construction, and
/// a check of each dereference in each candidate would make symex slow.
source_locationt unchecked(source_locationt location)
{
  for(const char *check :
      {"pointer-check",
       "pointer-primitive-check",
       "pointer-overflow-check",
       "bounds-check",
       "signed-overflow-check",
       "unsigned-overflow-check",
       "conversion-check",
       "undefined-shift-check",
       "div-by-zero-check"})
  {
    location.add_pragma("disable:" + std::string{check});
  }
  return location;
}

/// A location for the generated function \p function of \p tag.
source_locationt generated_location(
  const namespacet &ns,
  const irep_idt &tag,
  const irep_idt &function)
{
  source_locationt location;
  const symbolt *symbol;
  if(!ns.lookup(tag, symbol) && symbol->location.is_not_nil())
    location = symbol->location;
  else
    location.set_file("<thread-modular>");
  location.set_function(function);
  return unchecked(location);
}

std::string tag_name(const irep_idt &tag)
{
  const std::string &s = id2string(tag);
  return has_prefix(s, "tag-") ? s.substr(4) : s;
}

/// Whether a function of type \p function may be called through a
/// pointer to \p pointee.
bool compatible(const typet &function, const typet &pointee)
{
  if(function.id() != ID_code || pointee.id() != ID_code)
    return false;
  const code_typet &a = to_code_type(function);
  const code_typet &b = to_code_type(pointee);
  if(
    a.return_type() != b.return_type() ||
    a.parameters().size() != b.parameters().size() ||
    a.has_ellipsis() != b.has_ellipsis())
  {
    return false;
  }
  for(std::size_t i = 0; i < a.parameters().size(); ++i)
  {
    if(a.parameters()[i].type() != b.parameters()[i].type())
      return false;
  }
  return true;
}

/// \p expr without its casts at its top.
const exprt &stripped(const exprt &expr)
{
  const exprt *e = &expr;
  while(e->id() == ID_typecast)
    e = &to_typecast_expr(*e).op();
  return *e;
}

/// The field (of an object of \p tag) that \p expr is, if any.
irep_idt field_of_tag(const exprt &expr, const irep_idt &tag)
{
  const exprt &e = stripped(expr);
  if(
    e.id() == ID_member &&
    to_member_expr(e).struct_op().type() == struct_tag_typet{tag})
  {
    return to_member_expr(e).get_component_name();
  }
  return {};
}

/// Whether the value of \p expr is a constant other than 0 (or one of
/// such constants, by a condition).
bool nonzero(const exprt &expr, const namespacet &ns)
{
  const exprt value = simplify_expr(expr, ns);
  if(value.id() == ID_if)
  {
    return nonzero(to_if_expr(value).true_case(), ns) &&
           nonzero(to_if_expr(value).false_case(), ns);
  }
  if(value.id() == ID_typecast && to_typecast_expr(value).op().id() == ID_if)
  {
    const if_exprt &choice = to_if_expr(to_typecast_expr(value).op());
    return nonzero(typecast_exprt{choice.true_case(), value.type()}, ns) &&
           nonzero(typecast_exprt{choice.false_case(), value.type()}, ns);
  }
  if(!value.is_constant())
    return false;
  const auto number = numeric_cast<mp_integer>(to_constant_expr(value));
  return number.has_value() && *number != 0;
}

/// Whether \p expr mentions the field \p field of an object of \p tag.
bool mentions_field(
  const exprt &expr,
  const irep_idt &tag,
  const irep_idt &field)
{
  bool found = false;
  expr.visit_pre(
    [&](const exprt &e)
    {
      if(
        e.id() == ID_member &&
        to_member_expr(e).get_component_name() == field &&
        to_member_expr(e).struct_op().type() == struct_tag_typet{tag})
      {
        found = true;
      }
    });
  return found;
}
} // namespace

heap_protectiont::heap_protectiont(
  goto_modelt &goto_model,
  message_handlert &message_handler)
  : goto_model(goto_model), ns(goto_model.symbol_table), log(message_handler)
{
}

void heap_protectiont::find_mutexes()
{
  for(const auto &f : goto_model.goto_functions.function_map)
  {
    for(const auto &instruction : f.second.body.instructions)
    {
      const lock_operationt operation = lock_operation(called(instruction));
      const std::size_t argument = operation == lock_operationt::WAIT ? 1 : 0;
      if(
        operation == lock_operationt::NONE ||
        instruction.call_arguments().size() <= argument)
      {
        continue;
      }
      const exprt mutex = without_casts(instruction.call_arguments()[argument]);
      if(mutex.id() != ID_address_of)
        continue;
      const exprt &object = to_address_of_expr(mutex).object();
      if(
        object.id() != ID_member ||
        to_member_expr(object).struct_op().type().id() != ID_struct_tag ||
        !through_pointer(object))
      {
        continue;
      }
      const irep_idt &tag =
        to_struct_tag_type(to_member_expr(object).struct_op().type())
          .get_identifier();
      types[tag].mutexes.insert(to_member_expr(object).get_component_name());
    }
  }
}

std::map<unsigned, std::set<exprt>> heap_protectiont::held_mutexes(
  const goto_programt &body,
  const std::set<exprt> &entry)
{
  std::map<unsigned, std::set<exprt>> result;
  if(body.instructions.empty())
    return result;
  // a must-analysis: the mutexes (lvalues E.l) that all paths to an
  // instruction hold
  std::map<unsigned, std::optional<std::set<exprt>>> in;
  std::vector<goto_programt::const_targett> work;
  in[body.instructions.begin()->location_number] = entry;
  work.push_back(body.instructions.begin());
  auto mutex_lvalue = [](const exprt &argument) -> std::optional<exprt>
  {
    const exprt mutex = without_casts(argument);
    if(mutex.id() != ID_address_of)
      return {};
    const exprt &object = to_address_of_expr(mutex).object();
    if(
      object.id() != ID_member ||
      to_member_expr(object).struct_op().type().id() != ID_struct_tag)
    {
      return {};
    }
    return object;
  };
  auto kill = [](std::set<exprt> &held, const irep_idt &id)
  {
    if(id.empty())
      return;
    for(auto it = held.begin(); it != held.end();)
    {
      if(mentions(*it, id))
        it = held.erase(it);
      else
        ++it;
    }
  };
  while(!work.empty())
  {
    const auto it = work.back();
    work.pop_back();
    std::set<exprt> state = *in[it->location_number];
    if(it->is_function_call())
    {
      const lock_operationt operation = lock_operation(called(*it));
      if(
        (operation == lock_operationt::ACQUIRE ||
         operation == lock_operationt::ACQUIRE_READ ||
         operation == lock_operationt::RELEASE) &&
        !it->call_arguments().empty())
      {
        const auto mutex = mutex_lvalue(it->call_arguments()[0]);
        if(mutex.has_value())
        {
          if(operation == lock_operationt::RELEASE)
            state.erase(*mutex);
          else
            state.insert(*mutex);
        }
      }
      if(it->call_lhs().is_not_nil())
        kill(state, root_variable(it->call_lhs()));
    }
    else if(it->is_assign())
      kill(state, root_variable(it->assign_lhs()));
    else if(it->is_decl())
      kill(state, it->decl_symbol().identifier());
    else if(it->is_dead())
      kill(state, it->dead_symbol().identifier());
    for(const auto &next : body.get_successors(it))
    {
      // (not along a jump that never happens, as do { ... } while(0)'s)
      if(
        it->is_goto() && simplify_expr(it->condition(), ns).is_false() &&
        next == it->get_target() && next != std::next(it))
      {
        continue;
      }
      auto &into = in[next->location_number];
      if(!into.has_value())
      {
        into = state;
        work.push_back(next);
        continue;
      }
      std::set<exprt> meet;
      std::set_intersection(
        into->begin(),
        into->end(),
        state.begin(),
        state.end(),
        std::inserter(meet, meet.begin()));
      if(meet.size() != into->size())
      {
        into = meet;
        work.push_back(next);
      }
    }
  }
  for(const auto &entry : in)
  {
    if(entry.second.has_value())
      result[entry.first] = *entry.second;
  }
  return result;
}

bool heap_protectiont::record_pointee(
  const dereference_exprt &dereference,
  bool write,
  const std::set<exprt> &held)
{
  const exprt *pointer = &dereference.pointer();
  while(pointer->id() == ID_typecast ||
        ((pointer->id() == ID_plus || pointer->id() == ID_minus) &&
         pointer->operands().front().type().id() == ID_pointer))
  {
    pointer = &pointer->operands().front();
  }
  if(
    pointer->id() != ID_member ||
    to_member_expr(*pointer).struct_op().type().id() != ID_struct_tag)
  {
    return false;
  }
  const exprt &owner = to_member_expr(*pointer).struct_op();
  const irep_idt &owner_tag = to_struct_tag_type(owner.type()).get_identifier();
  const auto owner_type = types.find(owner_tag);
  if(owner_type == types.end() || owner_type->second.mutexes.empty())
    return false;
  const irep_idt &q = to_member_expr(*pointer).get_component_name();
  const std::set<irep_idt> mutexes = held_of(owner, held);
  if(in_thread)
    update(pointee_accesses[{owner_tag, q}], write, mutexes);
  else if(write)
  {
    for(const auto &m : mutexes)
      locked_pointee_writes.emplace(owner_tag, q, m);
  }
  return true;
}

std::set<irep_idt> heap_protectiont::held_of(
  const exprt &object,
  const std::set<exprt> &held) const
{
  std::set<irep_idt> result;
  if(object.type().id() != ID_struct_tag)
    return result;
  const auto type =
    types.find(to_struct_tag_type(object.type()).get_identifier());
  if(type == types.end())
    return result;
  const exprt base = without_casts(object);
  const struct_typet &struct_type =
    ns.follow_tag(to_struct_tag_type(object.type()));
  for(const auto &mutex : type->second.mutexes)
  {
    const auto &component = struct_type.get_component(mutex);
    if(
      component.is_not_nil() &&
      held.count(member_exprt{base, mutex, component.type()}) != 0)
    {
      result.insert(mutex);
    }
  }
  return result;
}

void heap_protectiont::update(
  fieldaccesst &access,
  bool write,
  const std::set<irep_idt> &mutexes)
{
  access.written |= write;
  if(!write && mutexes.empty())
    access.read_unlocked = true;
  if(!access.held.has_value())
    access.held = mutexes;
  else
  {
    std::set<irep_idt> meet;
    std::set_intersection(
      access.held->begin(),
      access.held->end(),
      mutexes.begin(),
      mutexes.end(),
      std::inserter(meet, meet.begin()));
    access.held = meet;
  }
}

std::map<irep_idt, std::set<exprt>> heap_protectiont::entry_mutexes()
{
  const auto &functions = goto_model.goto_functions.function_map;
  // (the functions that are called other than directly: none on entry)
  std::set<irep_idt> indirect{"main"};
  for(const auto &f : functions)
  {
    for(const auto &instruction : f.second.body.instructions)
    {
      for(const auto &op : instruction.code().operands())
      {
        op.visit_pre(
          [&](const exprt &e)
          {
            if(
              e.id() == ID_address_of &&
              to_address_of_expr(e).object().id() == ID_symbol &&
              to_address_of_expr(e).object().type().id() == ID_code)
            {
              indirect.insert(
                to_symbol_expr(to_address_of_expr(e).object()).identifier());
            }
          });
      }
    }
  }
  std::map<irep_idt, std::optional<std::set<exprt>>> entry;
  for(const auto &id : indirect)
    entry[id] = std::set<exprt>{};
  auto is_global = [&](const irep_idt &id)
  {
    const symbolt *symbol = goto_model.symbol_table.lookup(id);
    return symbol != nullptr && symbol->is_static_lifetime;
  };
  for(std::size_t round = 0; round < 12; ++round)
  {
    std::map<irep_idt, std::optional<std::set<exprt>>> next;
    for(const auto &id : indirect)
      next[id] = std::set<exprt>{};
    for(const auto &f : functions)
    {
      if(
        has_prefix(id2string(f.first), CPROVER_PREFIX) ||
        !f.second.body_available())
      {
        continue;
      }
      const auto e = entry.find(f.first);
      // (not called yet: unreachable, or only by callers to come)
      if(e == entry.end() || !e->second.has_value())
        continue;
      const auto held = held_mutexes(f.second.body, *e->second);
      for(const auto &instruction : f.second.body.instructions)
      {
        const irep_idt callee = called(instruction);
        const auto g = functions.find(callee);
        if(
          callee.empty() || g == functions.end() ||
          !g->second.body_available() || indirect.count(callee) != 0)
        {
          continue;
        }
        const auto at = held.find(instruction.location_number);
        std::set<exprt> mapped;
        if(at != held.end())
        {
          // (in terms of the callee's parameters: a mutex of an object that
          // an argument variable points to)
          const auto &parameters = g->second.parameter_identifiers;
          const auto &arguments = instruction.call_arguments();
          std::map<irep_idt, symbol_exprt> renaming;
          for(std::size_t i = 0; i < parameters.size() && i < arguments.size();
              ++i)
          {
            const exprt actual = without_casts(arguments[i]);
            const symbolt *parameter =
              goto_model.symbol_table.lookup(parameters[i]);
            if(actual.id() == ID_symbol && parameter != nullptr)
            {
              renaming.emplace(
                to_symbol_expr(actual).identifier(),
                symbol_exprt{parameters[i], parameter->type});
            }
          }
          for(const auto &h : at->second)
          {
            bool expressible = true;
            exprt renamed = h;
            renamed.visit_pre(
              [&](exprt &x)
              {
                if(x.id() != ID_symbol)
                  return;
                const irep_idt &id = to_symbol_expr(x).identifier();
                const auto r = renaming.find(id);
                if(r != renaming.end())
                  x = r->second;
                else if(!is_global(id))
                  expressible = false;
              });
            if(expressible)
              mapped.insert(without_casts(renamed));
          }
        }
        auto &into = next[callee];
        if(!into.has_value())
          into = mapped;
        else
        {
          std::set<exprt> meet;
          std::set_intersection(
            into->begin(),
            into->end(),
            mapped.begin(),
            mapped.end(),
            std::inserter(meet, meet.begin()));
          into = meet;
        }
      }
    }
    if(next == entry)
      break;
    entry = next;
  }
  std::map<irep_idt, std::set<exprt>> result;
  for(const auto &e : entry)
  {
    if(e.second.has_value())
      result[e.first] = *e.second;
  }
  return result;
}

void heap_protectiont::record(
  const exprt &object,
  const irep_idt &field,
  bool write,
  const std::set<exprt> &held)
{
  if(object.type().id() != ID_struct_tag || !through_pointer(object))
    return;
  // (an object that a pointer field of an object with a mutex points to,
  // p->q[i].f: an access of the pointee of q)
  const exprt *root = &object;
  while(root->id() == ID_member || root->id() == ID_index ||
        root->id() == ID_typecast)
  {
    root = &root->operands().front();
  }
  if(
    root->id() == ID_dereference &&
    record_pointee(to_dereference_expr(*root), write, held))
  {
    return;
  }
  const irep_idt &tag = to_struct_tag_type(object.type()).get_identifier();
  const auto type = types.find(tag);
  if(type != types.end() && type->second.mutexes.count(field) != 0)
    return;
  const std::set<irep_idt> mutexes = held_of(object, held);
  if(in_thread)
    update(field_accesses[{tag, field}], write, mutexes);
  else
  {
    if(write)
    {
      for(const auto &m : mutexes)
        locked_writes.emplace(tag, field, m);
    }
    // (once threads may run)
    if(after_create)
    {
      update(other_accesses[{tag, field}], write, mutexes);
      if(write)
      {
        update(other_writes[{tag, field}], true, mutexes);
        bool &nonzero = nonzero_writes.emplace(std::make_pair(tag, field), true)
                          .first->second;
        nonzero = nonzero && write_nonzero;
      }
    }
  }
}

void heap_protectiont::visit_reads(
  const exprt &expr,
  const std::set<exprt> &held)
{
  if(expr.id() == ID_member)
  {
    record(
      to_member_expr(expr).struct_op(),
      to_member_expr(expr).get_component_name(),
      false,
      held);
    visit_reads(to_member_expr(expr).struct_op(), held);
    return;
  }
  if(expr.id() == ID_address_of)
  {
    visit_address(to_address_of_expr(expr).object(), held);
    return;
  }
  if(expr.id() == ID_dereference)
    record_pointee(to_dereference_expr(expr), false, held);
  for(const auto &op : expr.operands())
    visit_reads(op, held);
}

void heap_protectiont::visit_lvalue(
  const exprt &lvalue,
  bool write,
  const std::set<exprt> &held)
{
  if(lvalue.id() == ID_member)
  {
    record(
      to_member_expr(lvalue).struct_op(),
      to_member_expr(lvalue).get_component_name(),
      write,
      held);
    visit_lvalue(to_member_expr(lvalue).struct_op(), write, held);
  }
  else if(lvalue.id() == ID_index)
  {
    visit_lvalue(to_index_expr(lvalue).array(), write, held);
    visit_reads(to_index_expr(lvalue).index(), held);
  }
  else if(lvalue.id() == ID_dereference)
  {
    record_pointee(to_dereference_expr(lvalue), write, held);
    visit_reads(to_dereference_expr(lvalue).pointer(), held);
  }
  else if(lvalue.id() == ID_typecast)
    visit_lvalue(to_typecast_expr(lvalue).op(), write, held);
  else if(lvalue.id() != ID_symbol)
    visit_reads(lvalue, held);
}

void heap_protectiont::visit_address(
  const exprt &object,
  const std::set<exprt> &held)
{
  if(object.id() == ID_member)
    visit_address(to_member_expr(object).struct_op(), held);
  else if(object.id() == ID_index)
  {
    visit_address(to_index_expr(object).array(), held);
    visit_reads(to_index_expr(object).index(), held);
  }
  else if(object.id() == ID_dereference)
    visit_reads(to_dereference_expr(object).pointer(), held);
  else if(object.id() == ID_typecast)
    visit_address(to_typecast_expr(object).op(), held);
}

void heap_protectiont::collect(
  const goto_programt &body,
  const std::map<unsigned, std::set<exprt>> &held_at)
{
  const auto &functions = goto_model.goto_functions.function_map;
  const std::set<exprt> none;
  // (of the other functions: the instructions after a pthread_create of
  // their own, or all of a function that starts no thread; those before,
  // such as the initialisation of a pool that the function then gives to
  // its threads, run before the threads)
  std::set<unsigned> after;
  bool creates = false;
  {
    std::vector<goto_programt::const_targett> work;
    for(auto it = body.instructions.begin(); it != body.instructions.end();
        ++it)
    {
      if(called(*it) == "pthread_create")
      {
        creates = true;
        work.push_back(it);
      }
    }
    while(!work.empty())
    {
      const auto it = work.back();
      work.pop_back();
      for(const auto &next : body.get_successors(it))
      {
        if(after.insert(next->location_number).second)
          work.push_back(next);
      }
    }
  }
  for(const auto &instruction : body.instructions)
  {
    after_create = !creates || after.count(instruction.location_number) != 0;
    const auto found = held_at.find(instruction.location_number);
    // (unreachable)
    if(found == held_at.end())
      continue;
    const std::set<exprt> &held = found->second;
    if(instruction.is_assign())
    {
      // (for the flags of phases, see find_phases)
      write_nonzero = nonzero(instruction.assign_rhs(), ns);
      visit_lvalue(instruction.assign_lhs(), true, held);
      write_nonzero = false;
      visit_reads(instruction.assign_rhs(), held);
    }
    else if(instruction.is_function_call())
    {
      if(instruction.call_lhs().is_not_nil())
        visit_lvalue(instruction.call_lhs(), true, held);
      if(instruction.call_function().id() != ID_symbol)
        visit_reads(instruction.call_function(), held);
      const irep_idt callee = called(instruction);
      const auto f = functions.find(callee);
      // (a function without a body, of the library, may write the objects
      // whose addresses it gets)
      const bool library =
        !callee.empty() && !has_prefix(id2string(callee), CPROVER_PREFIX) &&
        !has_prefix(id2string(callee), "pthread_") &&
        (f == functions.end() || !f->second.body_available());
      for(const auto &argument : instruction.call_arguments())
      {
        visit_reads(argument, held);
        const exprt object = without_casts(argument);
        if(library && object.id() == ID_address_of)
          visit_lvalue(to_address_of_expr(object).object(), true, held);
      }
      // (pthread_create writes the new thread's identity where its first
      // argument points)
      if(callee == "pthread_create" && !instruction.call_arguments().empty())
      {
        const exprt object = without_casts(instruction.call_arguments()[0]);
        if(object.id() == ID_address_of)
          visit_lvalue(to_address_of_expr(object).object(), true, held);
      }
    }
    else if(instruction.is_set_return_value())
      visit_reads(instruction.return_value(), held);
    else if(
      instruction.is_goto() || instruction.is_assume() ||
      instruction.is_assert())
    {
      visit_reads(instruction.condition(), held);
    }
  }
}

void heap_protectiont::infer(const std::set<irep_idt> &thread_functions)
{
  find_mutexes();
  threads = thread_functions;
  const auto &functions = goto_model.goto_functions.function_map;
  entries = entry_mutexes();
  for(const auto &f : functions)
  {
    if(
      has_prefix(id2string(f.first), CPROVER_PREFIX) ||
      !f.second.body_available())
    {
      continue;
    }
    const auto entry = entries.find(f.first);
    in_thread = thread_functions.count(f.first) != 0;
    collect(
      f.second.body,
      held_mutexes(
        f.second.body,
        entry == entries.end() ? std::set<exprt>{} : entry->second));
  }
  in_thread = true;
  // a field that the threads write is protected by a mutex of its object
  // that they hold at all its accesses; one that they only read is
  // read-only, unless the other functions write it while they hold such
  // a mutex (as a flag that tells the threads to end)
  auto classify =
    [&](
      const std::pair<irep_idt, irep_idt> &key,
      const fieldaccesst &access,
      const std::set<std::tuple<irep_idt, irep_idt, irep_idt>> &writes)
    -> std::optional<protectiont>
  {
    protectiont protection;
    if(access.held.has_value())
    {
      for(const auto &m : *access.held)
      {
        if(access.written || writes.count({key.first, key.second, m}) != 0)
        {
          protection.mutex = m;
          return protection;
        }
      }
    }
    if(!access.written)
    {
      protection.read_only = true;
      return protection;
    }
    return {};
  };
  auto report = [&](
                  const std::string &what,
                  const std::pair<irep_idt, irep_idt> &key,
                  const std::optional<protectiont> &protection)
  {
    const std::string name =
      what + tag_name(key.first) + "." + id2string(key.second);
    if(!protection.has_value())
    {
      log.status() << "--thread-modular-infer: the threads write " << name
                   << " without a mutex of its object" << messaget::eom;
    }
    else if(protection->read_only)
    {
      log.status() << "--thread-modular-infer: the threads only read " << name
                   << messaget::eom;
    }
    else
    {
      log.status() << "--thread-modular-infer: " << tag_name(key.first) << "."
                   << protection->mutex << " protects " << name
                   << messaget::eom;
    }
  };
  for(const auto &entry : field_accesses)
  {
    const auto protection = classify(entry.first, entry.second, locked_writes);
    report("", entry.first, protection);
    if(protection.has_value())
      types[entry.first.first].fields[entry.first.second] = *protection;
  }
  // (a field that only the other functions access, while the threads may
  // run, always while they hold a mutex of the object that protects
  // fields that the threads access: part of the state that the mutex
  // protects, such as the tail of a queue that only main adds to)
  for(const auto &entry : other_accesses)
  {
    const irep_idt &tag = entry.first.first;
    if(
      field_accesses.count(entry.first) != 0 ||
      !entry.second.held.has_value() || entry.second.held->empty())
    {
      continue;
    }
    const irep_idt &mutex = *entry.second.held->begin();
    bool protects = false;
    for(const auto &field : types[tag].fields)
      protects |= field.second.mutex == mutex;
    if(!protects)
      continue;
    protectiont protection;
    protection.mutex = mutex;
    types[tag].fields[entry.first.second] = protection;
    report("", entry.first, protection);
  }
  for(const auto &entry : pointee_accesses)
  {
    // (only of a read-only pointer field: the object that it points to
    // stays the same)
    const auto field = types[entry.first.first].fields.find(entry.first.second);
    if(
      field == types[entry.first.first].fields.end() ||
      !field->second.read_only)
    {
      continue;
    }
    const auto protection =
      classify(entry.first, entry.second, locked_pointee_writes);
    report("*", entry.first, protection);
    if(protection.has_value())
      types[entry.first.first].pointees[entry.first.second] = *protection;
  }
  find_phases();
  find_anchors();
  add_candidates();
  add_element_candidates();
  guard_phases();
  add_list_candidates();
}

void heap_protectiont::find_phases()
{
  auto is_integer = [](const typet &type)
  { return type.id() == ID_signedbv || type.id() == ID_unsignedbv; };
  for(const auto &write : other_writes)
  {
    const irep_idt &tag = write.first.first;
    const irep_idt &name = write.first.second;
    const auto type = types.find(tag);
    if(type == types.end())
      continue;
    typeinfot &info = type->second;
    const auto field = info.fields.find(name);
    if(
      field == info.fields.end() || field->second.read_only ||
      field->second.mutex.empty())
    {
      continue;
    }
    const irep_idt &mutex = field->second.mutex;
    // (written without the mutex, and accessed by the threads, under it;
    // not of a list, whose counts the shapes relate)
    if(
      !write.second.held.has_value() || write.second.held->count(mutex) != 0 ||
      field_accesses.count(write.first) == 0 || !list_roots(tag, mutex).empty())
    {
      continue;
    }
    const struct_typet &struct_type = to_struct_type(ns.lookup(tag).type);
    for(const auto &component : struct_type.components())
    {
      const irep_idt &flag = component.get_name();
      const auto flag_field = info.fields.find(flag);
      if(
        flag == name || flag_field == info.fields.end() ||
        flag_field->second.mutex != mutex || flag_field->second.read_only ||
        !is_integer(component.type()) || info.phases.count(flag) != 0)
      {
        continue;
      }
      // (that the threads never write, and that main, while threads may
      // run, writes while it holds the mutex, values other than 0)
      const auto threads = field_accesses.find({tag, flag});
      const auto main_writes = other_writes.find({tag, flag});
      const auto values = nonzero_writes.find({tag, flag});
      if(
        (threads != field_accesses.end() && threads->second.written) ||
        main_writes == other_writes.end() ||
        !main_writes->second.held.has_value() ||
        main_writes->second.held->count(mutex) == 0 ||
        values == nonzero_writes.end() || !values->second)
      {
        continue;
      }
      info.phases[name] = flag;
      log.status() << "--thread-modular-infer: main owns " << tag_name(tag)
                   << "." << name << " until " << tag_name(tag) << "." << flag
                   << " != 0" << messaget::eom;
      break;
    }
  }
}

exprt heap_protectiont::phase_condition(
  const irep_idt &tag,
  const irep_idt &flag,
  const exprt &pointer) const
{
  const typet &type =
    ns.follow_tag(struct_tag_typet{tag}).get_component(flag).type();
  return notequal_exprt{
    member_exprt{
      dereference_exprt{typecast_exprt::conditional_cast(
        pointer, pointer_type(struct_tag_typet{tag}))},
      flag,
      type},
    from_integer(0, type)};
}

void heap_protectiont::guard_phases()
{
  for(const auto &type : types)
  {
    const irep_idt &tag = type.first;
    if(type.second.phases.empty())
      continue;
    const symbol_exprt self = self_placeholder(tag);
    auto guard = [&](candidatet &candidate)
    {
      std::set<irep_idt> flags;
      for(const auto &phase : type.second.phases)
      {
        if(mentions_field(candidate.condition, tag, phase.first))
          flags.insert(phase.second);
      }
      for(const auto &flag : flags)
      {
        candidate.condition = or_exprt{
          not_exprt{phase_condition(tag, flag, self)}, candidate.condition};
        candidate.text = "while " + tag_name(tag) + "." + id2string(flag) +
                         " != 0, " + candidate.text;
      }
      // (Houdini knows the candidates by the names of their variables)
      if(!flags.empty())
      {
        goto_model.symbol_table.get_writeable_ref(candidate.on.identifier())
          .pretty_name = candidate.text;
      }
    };
    for(auto &entry : candidates)
    {
      if(entry.first.first != tag)
        continue;
      for(auto &candidate : entry.second)
        guard(candidate);
    }
    for(auto &entry : element_candidates)
    {
      if(entry.first.first != tag)
        continue;
      for(auto &candidate : entry.second)
        guard(candidate);
    }
  }
}

void heap_protectiont::find_anchors()
{
  for(const auto &type : types)
  {
    const symbolt *symbol = goto_model.symbol_table.lookup(type.first);
    if(symbol == nullptr || symbol->type.id() != ID_struct)
      continue;
    const struct_typet &struct_type = to_struct_type(symbol->type);
    for(const auto &component : struct_type.components())
    {
      // (not a field that main owns in a phase: the anchor's owner is the
      // lock invariant's from publication on)
      const auto field = type.second.fields.find(component.get_name());
      if(
        field != type.second.fields.end() && !field->second.mutex.empty() &&
        type.second.phases.count(component.get_name()) == 0)
      {
        anchors.emplace(
          std::make_pair(type.first, field->second.mutex),
          component.get_name());
      }
    }
    // (a mutex that protects only what read-only pointers point to: at the
    // first such pointer)
    for(const auto &component : struct_type.components())
    {
      const auto pointee = type.second.pointees.find(component.get_name());
      if(
        pointee != type.second.pointees.end() && !pointee->second.mutex.empty())
      {
        anchors.emplace(
          std::make_pair(type.first, pointee->second.mutex),
          component.get_name());
      }
    }
  }
}

symbol_exprt heap_protectiont::self_placeholder(const irep_idt &tag) const
{
  return symbol_exprt{
    CPROVER_PREFIX "thread_modular_self$" + tag_name(tag),
    pointer_type(struct_tag_typet{tag})};
}

std::set<mp_integer>
heap_protectiont::constants_of(const irep_idt &tag, const irep_idt &field) const
{
  std::set<mp_integer> result;
  auto is_field = [&](const exprt &e)
  {
    const exprt *x = &e;
    while(x->id() == ID_typecast)
      x = &to_typecast_expr(*x).op();
    return x->id() == ID_member &&
           to_member_expr(*x).get_component_name() == field &&
           to_member_expr(*x).struct_op().type() == struct_tag_typet{tag};
  };
  auto constant = [&](const exprt &e) -> std::optional<mp_integer>
  {
    const exprt c = simplify_expr(e, ns);
    if(!c.is_constant())
      return {};
    return numeric_cast<mp_integer>(to_constant_expr(c));
  };
  auto add = [&](const std::optional<mp_integer> &c)
  {
    if(c.has_value() && result.size() < 3)
      result.insert(*c);
  };
  for(const auto &f : goto_model.goto_functions.function_map)
  {
    if(has_prefix(id2string(f.first), CPROVER_PREFIX))
      continue;
    for(const auto &instruction : f.second.body.instructions)
    {
      if(instruction.is_assign() && is_field(instruction.assign_lhs()))
        add(constant(instruction.assign_rhs()));
      if(!instruction.has_condition())
        continue;
      instruction.condition().visit_pre(
        [&](const exprt &e)
        {
          if(
            (e.id() == ID_equal || e.id() == ID_notequal || e.id() == ID_lt ||
             e.id() == ID_le || e.id() == ID_gt || e.id() == ID_ge) &&
            e.operands().size() == 2)
          {
            if(is_field(e.operands()[0]))
              add(constant(e.operands()[1]));
            else if(is_field(e.operands()[1]))
              add(constant(e.operands()[0]));
          }
        });
    }
  }
  return result;
}

void heap_protectiont::add_candidates()
{
  auto is_integer = [](const typet &type)
  { return type.id() == ID_signedbv || type.id() == ID_unsignedbv; };
  for(const auto &a : anchors)
  {
    const irep_idt &tag = a.first.first;
    const irep_idt &mutex = a.first.second;
    const typeinfot &info = types.at(tag);
    const struct_typet &struct_type = to_struct_type(ns.lookup(tag).type);
    const symbol_exprt self = self_placeholder(tag);
    const dereference_exprt object{self};
    std::vector<member_exprt> guarded, stable;
    for(const auto &component : struct_type.components())
    {
      if(!is_integer(component.type()))
        continue;
      const auto field = info.fields.find(component.get_name());
      if(field == info.fields.end())
        continue;
      const member_exprt x{object, component.get_name(), component.type()};
      if(field->second.mutex == mutex)
        guarded.push_back(x);
      else if(field->second.read_only)
        stable.push_back(x);
    }
    auto &list = candidates[a.first];
    const std::string prefix = tag_name(tag) + ".";
    auto add = [&](const std::string &text, exprt condition)
    {
      if(list.size() >= 48)
        return;
      const irep_idt id =
        CPROVER_PREFIX "candidate$heap" +
        std::to_string(std::hash<std::string>{}(
          tag_name(tag) + "." + id2string(mutex) + ": " + text));
      if(!goto_model.symbol_table.has_symbol(id))
      {
        symbolt symbol{id, bool_typet{}, ID_C};
        symbol.base_name = id;
        symbol.pretty_name = text;
        symbol.is_static_lifetime = true;
        symbol.is_lvalue = true;
        symbol.value = exprt{ID_nondet};
        goto_model.symbol_table.add(symbol);
      }
      list.push_back({text, symbol_exprt{id, bool_typet{}}, condition});
    };
    // (both in a signed type that holds their values)
    auto compare = [&](
                     const exprt &x,
                     const irep_idt &relation,
                     const exprt &y,
                     const std::string &text)
    {
      const std::size_t width = std::max(
                                  to_bitvector_type(x.type()).get_width(),
                                  to_bitvector_type(y.type()).get_width()) +
                                1;
      const signedbv_typet wide{width};
      add(
        text,
        binary_relation_exprt{
          typecast_exprt::conditional_cast(x, wide),
          relation,
          typecast_exprt::conditional_cast(y, wide)});
    };
    auto name = [&](const member_exprt &x)
    { return prefix + id2string(x.get_component_name()); };
    // (a field that the program assigns a comparison of two fields of the
    // object, such as a flag queueEmpty = (queueHead == queueTail): it
    // keeps the comparison's value)
    for(const auto &f : goto_model.goto_functions.function_map)
    {
      if(has_prefix(id2string(f.first), CPROVER_PREFIX))
        continue;
      for(const auto &instruction : f.second.body.instructions)
      {
        if(!instruction.is_assign())
          continue;
        const irep_idt flag = field_of_tag(instruction.assign_lhs(), tag);
        const exprt &rhs = stripped(instruction.assign_rhs());
        const auto flag_field = info.fields.find(flag);
        if(
          flag.empty() || flag_field == info.fields.end() ||
          flag_field->second.mutex != mutex ||
          (rhs.id() != ID_equal && rhs.id() != ID_notequal &&
           rhs.id() != ID_lt && rhs.id() != ID_le && rhs.id() != ID_gt &&
           rhs.id() != ID_ge) ||
          rhs.operands().size() != 2)
        {
          continue;
        }
        const irep_idt l = field_of_tag(rhs.operands()[0], tag);
        const irep_idt r = field_of_tag(rhs.operands()[1], tag);
        if(
          l.empty() || r.empty() || info.fields.count(l) == 0 ||
          info.fields.count(r) == 0)
        {
          continue;
        }
        const auto &lc = struct_type.get_component(l);
        const auto &rc = struct_type.get_component(r);
        const auto &fc = struct_type.get_component(flag);
        if(!is_integer(lc.type()) || !is_integer(rc.type()))
          continue;
        const std::size_t width = std::max(
                                    to_bitvector_type(lc.type()).get_width(),
                                    to_bitvector_type(rc.type()).get_width()) +
                                  1;
        const signedbv_typet wide{width};
        const exprt relation = binary_relation_exprt{
          typecast_exprt{member_exprt{object, l, lc.type()}, wide},
          rhs.id(),
          typecast_exprt{member_exprt{object, r, rc.type()}, wide}};
        const member_exprt value{object, flag, fc.type()};
        add(
          prefix + id2string(flag) + " is " + prefix + id2string(l) + " " +
            id2string(rhs.id()) + " " + prefix + id2string(r),
          equal_exprt{
            notequal_exprt{value, from_integer(0, fc.type())}, relation});
      }
    }
    for(std::size_t i = 0; i < guarded.size(); ++i)
    {
      const member_exprt &x = guarded[i];
      if(x.type().id() == ID_signedbv)
        compare(x, ID_ge, from_integer(0, x.type()), name(x) + " >= 0");
      for(const auto &c : constants_of(tag, x.get_component_name()))
      {
        const exprt value = from_integer(c, x.type());
        compare(x, ID_le, value, name(x) + " <= " + integer2string(c));
        compare(x, ID_ge, value, name(x) + " >= " + integer2string(c));
      }
      std::vector<member_exprt> others{guarded.begin() + i + 1, guarded.end()};
      others.insert(others.end(), stable.begin(), stable.end());
      for(const auto &y : others)
      {
        compare(x, ID_le, y, name(x) + " <= " + name(y));
        compare(x, ID_lt, y, name(x) + " < " + name(y));
      }
    }
  }
}

symbol_exprt heap_protectiont::index_placeholder() const
{
  return symbol_exprt{
    CPROVER_PREFIX "thread_modular_index", signed_long_int_type()};
}

symbol_exprt
heap_protectiont::witness(const irep_idt &tag, const irep_idt &field)
{
  const irep_idt id = CPROVER_PREFIX "thread_modular_witness$" + tag_name(tag) +
                      "." + id2string(field);
  if(!goto_model.symbol_table.has_symbol(id))
  {
    symbolt symbol{id, signed_long_int_type(), ID_C};
    symbol.base_name = id;
    symbol.pretty_name = id;
    symbol.is_static_lifetime = true;
    symbol.is_thread_local = true;
    symbol.is_lvalue = true;
    symbol.value = from_integer(0, signed_long_int_type());
    goto_model.symbol_table.add(symbol);
  }
  return symbol_exprt{id, signed_long_int_type()};
}

exprt heap_protectiont::within(
  const irep_idt &tag,
  const irep_idt &field,
  const exprt &pointer,
  const exprt &index) const
{
  const struct_typet &struct_type = ns.follow_tag(struct_tag_typet{tag});
  const typet &pointer_type = struct_type.get_component(field).type();
  const member_exprt array{
    dereference_exprt{typecast_exprt::conditional_cast(
      pointer, ::pointer_type(struct_tag_typet{tag}))},
    field,
    pointer_type};
  const auto element_size =
    size_of_expr(to_pointer_type(pointer_type).base_type(), ns);
  // (index * size < the object's size: a multiplication by a constant,
  // rather than a division; index < the object's size too, so that the
  // multiplication does not overflow)
  return and_exprt{
    {notequal_exprt{array, null_pointer_exprt{to_pointer_type(pointer_type)}},
     binary_relation_exprt{index, ID_ge, from_integer(0, index.type())},
     binary_relation_exprt{
       typecast_exprt::conditional_cast(index, size_type()),
       ID_lt,
       object_size_exprt{array, size_type()}},
     binary_relation_exprt{
       mult_exprt{
         typecast_exprt::conditional_cast(index, size_type()),
         typecast_exprt::conditional_cast(
           element_size.value_or(from_integer(1, size_type())), size_type())},
       ID_lt,
       object_size_exprt{array, size_type()}}}};
}

exprt heap_protectiont::instantiate_element(
  const irep_idt &tag,
  const exprt &condition,
  const exprt &pointer,
  const exprt &index) const
{
  replace_symbolt replace;
  replace.insert(
    self_placeholder(tag),
    typecast_exprt::conditional_cast(
      pointer, ::pointer_type(struct_tag_typet{tag})));
  replace.insert(
    index_placeholder(),
    typecast_exprt::conditional_cast(index, signed_long_int_type()));
  exprt result = condition;
  replace(result);
  return result;
}

void heap_protectiont::add_element_candidates()
{
  const auto &functions = goto_model.goto_functions.function_map;
  for(const auto &f : functions)
  {
    for(const auto &instruction : f.second.body.instructions)
    {
      for(const auto &op : instruction.code().operands())
      {
        op.visit_pre(
          [&](const exprt &e)
          {
            if(
              e.id() == ID_address_of &&
              to_address_of_expr(e).object().id() == ID_symbol &&
              to_address_of_expr(e).object().type().id() == ID_code)
            {
              address_taken.insert(
                to_symbol_expr(to_address_of_expr(e).object()).identifier());
            }
          });
      }
    }
  }
  for(const auto &type : types)
  {
    const irep_idt &tag = type.first;
    const symbolt *tag_symbol = goto_model.symbol_table.lookup(tag);
    if(tag_symbol == nullptr || tag_symbol->type.id() != ID_struct)
      continue;
    const struct_typet &struct_type = to_struct_type(tag_symbol->type);
    for(const auto &pointee : type.second.pointees)
    {
      const irep_idt &q = pointee.first;
      const irep_idt &mutex = pointee.second.mutex;
      if(mutex.empty())
        continue;
      const typet &q_type = struct_type.get_component(q).type();
      if(
        q_type.id() != ID_pointer ||
        to_pointer_type(q_type).base_type().id() != ID_struct_tag)
      {
        continue;
      }
      const struct_tag_typet &element_tag =
        to_struct_tag_type(to_pointer_type(q_type).base_type());
      const struct_typet &element_type = ns.follow_tag(element_tag);
      // the fields that index the array, and the sizes they wrap around
      std::set<irep_idt> indices, sizes;
      for(const auto &f : functions)
      {
        if(has_prefix(id2string(f.first), CPROVER_PREFIX))
          continue;
        for(const auto &instruction : f.second.body.instructions)
        {
          for(const auto &op : instruction.code().operands())
          {
            op.visit_pre(
              [&](const exprt &e)
              {
                if(e.id() == ID_dereference)
                {
                  const exprt &pointer =
                    stripped(to_dereference_expr(e).pointer());
                  if(
                    pointer.id() == ID_plus && pointer.operands().size() == 2 &&
                    field_of_tag(pointer.operands()[0], tag) == q)
                  {
                    const irep_idt h = field_of_tag(pointer.operands()[1], tag);
                    if(!h.empty())
                      indices.insert(h);
                  }
                }
                else if(e.id() == ID_mod && e.operands().size() == 2)
                {
                  const irep_idt n = field_of_tag(e.operands()[1], tag);
                  if(!n.empty())
                    sizes.insert(n);
                }
              });
          }
        }
      }
      std::vector<irep_idt> counts;
      for(const auto &field : type.second.fields)
      {
        const typet &t = struct_type.get_component(field.first).type();
        if(
          field.second.mutex != mutex ||
          (t.id() != ID_signedbv && t.id() != ID_unsignedbv &&
           t.id() != ID_c_bool && t.id() != ID_bool) ||
          indices.count(field.first) != 0)
        {
          continue;
        }
        counts.push_back(field.first);
      }
      const symbol_exprt self = self_placeholder(tag);
      const dereference_exprt object{self};
      auto field_of = [&](const irep_idt &name) -> exprt {
        return member_exprt{
          object, name, struct_type.get_component(name).type()};
      };
      const signedbv_typet wide{65};
      auto w = [&](const exprt &e)
      { return typecast_exprt::conditional_cast(e, wide); };
      const exprt i = w(index_placeholder());
      const dereference_exprt element{
        plus_exprt{member_exprt{object, q, q_type}, index_placeholder()}};
      auto &list = element_candidates[{tag, q}];
      const std::string prefix = tag_name(tag) + ".";
      auto add = [&](const std::string &text, exprt condition)
      {
        if(list.size() >= 16)
          return;
        const irep_idt id =
          CPROVER_PREFIX "candidate$heap" +
          std::to_string(std::hash<std::string>{}(
            tag_name(tag) + "." + id2string(mutex) + ": " + text));
        if(!goto_model.symbol_table.has_symbol(id))
        {
          symbolt symbol{id, bool_typet{}, ID_C};
          symbol.base_name = id;
          symbol.pretty_name = text;
          symbol.is_static_lifetime = true;
          symbol.is_lvalue = true;
          symbol.value = exprt{ID_nondet};
          goto_model.symbol_table.add(symbol);
        }
        list.push_back({text, symbol_exprt{id, bool_typet{}}, condition});
      };
      // (of the object: a tail that is the head plus the count, around the
      // size, t == h + c or t + n == h + c)
      for(const auto &h : indices)
      {
        for(const auto &t : indices)
        {
          for(const auto &c : counts)
          {
            for(const auto &n : sizes)
            {
              if(
                h == t || type.second.fields.count(t) == 0 ||
                type.second.fields.at(t).mutex != mutex)
              {
                continue;
              }
              const exprt end = plus_exprt{w(field_of(h)), w(field_of(c))};
              const std::string text =
                prefix + id2string(t) + " == " + prefix + id2string(h) + " + " +
                prefix + id2string(c) + " around " + prefix + id2string(n);
              const irep_idt id =
                CPROVER_PREFIX "candidate$heap" +
                std::to_string(std::hash<std::string>{}(
                  tag_name(tag) + "." + id2string(mutex) + ": " + text));
              if(!goto_model.symbol_table.has_symbol(id))
              {
                symbolt symbol{id, bool_typet{}, ID_C};
                symbol.base_name = id;
                symbol.pretty_name = text;
                symbol.is_static_lifetime = true;
                symbol.is_lvalue = true;
                symbol.value = exprt{ID_nondet};
                goto_model.symbol_table.add(symbol);
              }
              candidates[{tag, mutex}].push_back(
                {text,
                 symbol_exprt{id, bool_typet{}},
                 or_exprt{
                   equal_exprt{w(field_of(t)), end},
                   equal_exprt{
                     plus_exprt{w(field_of(t)), w(field_of(n))}, end}}});
            }
          }
        }
      }
      // the ranges of the elements in use: from a head to a head plus a
      // count, or from a head to a tail (both wrapping around a size)
      std::vector<std::pair<std::string, exprt>> ranges;
      for(const auto &h : indices)
      {
        for(const auto &n : sizes)
        {
          for(const auto &c : counts)
          {
            // (h <= i < h + c, or wrapped around: i + n < h + c; with
            // additions only, rather than a remainder)
            const exprt hh = w(field_of(h));
            const exprt end = plus_exprt{hh, w(field_of(c))};
            ranges.emplace_back(
              "between " + prefix + id2string(h) + " and " + prefix +
                id2string(h) + " + " + prefix + id2string(c),
              or_exprt{
                and_exprt{
                  binary_relation_exprt{hh, ID_le, i},
                  binary_relation_exprt{i, ID_lt, end}},
                and_exprt{
                  binary_relation_exprt{i, ID_lt, hh},
                  binary_relation_exprt{
                    plus_exprt{i, w(field_of(n))}, ID_lt, end}}});
          }
        }
        for(const auto &t : indices)
        {
          if(t == h)
            continue;
          const exprt hh = w(field_of(h));
          const exprt tt = w(field_of(t));
          ranges.emplace_back(
            "between " + prefix + id2string(h) + " and " + prefix +
              id2string(t),
            if_exprt{
              binary_relation_exprt{hh, ID_le, tt},
              and_exprt{
                binary_relation_exprt{hh, ID_le, i},
                binary_relation_exprt{i, ID_lt, tt}},
              or_exprt{
                binary_relation_exprt{hh, ID_le, i},
                binary_relation_exprt{i, ID_lt, tt}}});
        }
      }
      for(const auto &g : element_type.components())
      {
        if(
          g.type().id() != ID_pointer ||
          to_pointer_type(g.type()).base_type().id() != ID_code)
        {
          continue;
        }
        const member_exprt value{element, g.get_name(), g.type()};
        exprt::operandst functions_of;
        for(const auto &id : address_taken)
        {
          const symbolt *function = goto_model.symbol_table.lookup(id);
          if(
            function != nullptr &&
            compatible(function->type, to_pointer_type(g.type()).base_type()))
          {
            functions_of.push_back(equal_exprt{
              value,
              typecast_exprt::conditional_cast(
                address_of_exprt{function->symbol_expr()}, g.type())});
          }
        }
        if(functions_of.empty())
          continue;
        const std::string name =
          prefix + id2string(q) + "[i]." + id2string(g.get_name());
        add(
          name + " is null or a function",
          or_exprt{
            equal_exprt{value, null_pointer_exprt{to_pointer_type(g.type())}},
            disjunction(functions_of)});
        for(const auto &range : ranges)
        {
          add(
            name + " " + range.first + " is a function",
            or_exprt{not_exprt{range.second}, disjunction(functions_of)});
        }
      }
      if(list.empty())
        element_candidates.erase({tag, q});
    }
  }
}

void heap_protectiont::assert_element_candidates(
  const irep_idt &tag,
  const irep_idt &mutex,
  const exprt &pointer,
  const std::function<exprt(const irep_idt &)> &index,
  const exprt &unless,
  const source_locationt &location,
  goto_programt &dest)
{
  const auto type = types.find(tag);
  if(type == types.end())
    return;
  for(const auto &pointee : type->second.pointees)
  {
    const auto found = element_candidates.find({tag, pointee.first});
    if(pointee.second.mutex != mutex || found == element_candidates.end())
      continue;
    const exprt k = index(pointee.first);
    // (only for an element of the array)
    const exprt in_array = within(tag, pointee.first, pointer, k);
    for(const auto &candidate : found->second)
    {
      source_locationt property = unchecked(location);
      property.set_property_class("candidate");
      property.set_comment("candidate invariant: " + candidate.text);
      exprt::operandst disjuncts{
        not_exprt{candidate.on},
        not_exprt{in_array},
        instantiate_element(tag, candidate.condition, pointer, k)};
      if(unless.is_not_nil())
        disjuncts.push_back(unless);
      dest.add(goto_programt::make_assertion(disjunction(disjuncts), property));
    }
  }
}

void heap_protectiont::instantiate_reads(
  const irep_idt &function_id,
  goto_programt &body)
{
  if(element_candidates.empty() || threads.count(function_id) == 0)
    return;
  // (the instrumentation inserted instructions since)
  body.compute_location_numbers();
  const auto entry = entries.find(function_id);
  const auto held = held_mutexes(
    body, entry == entries.end() ? std::set<exprt>{} : entry->second);
  for(auto it = body.instructions.begin(); it != body.instructions.end(); ++it)
  {
    const auto at = held.find(it->location_number);
    if(at == held.end())
      continue;
    goto_programt assumptions;
    const source_locationt location = unchecked(it->source_location());
    for(const auto &op : it->code().operands())
    {
      op.visit_pre(
        [&](const exprt &e)
        {
          if(e.id() != ID_dereference)
            return;
          const exprt &pointer = stripped(to_dereference_expr(e).pointer());
          const exprt *array = &pointer;
          exprt index = from_integer(0, signed_long_int_type());
          if(pointer.id() == ID_plus && pointer.operands().size() == 2)
          {
            array = &pointer.operands()[0];
            index = typecast_exprt::conditional_cast(
              pointer.operands()[1], signed_long_int_type());
          }
          const exprt &a = stripped(*array);
          if(
            a.id() != ID_member ||
            to_member_expr(a).struct_op().type().id() != ID_struct_tag)
          {
            return;
          }
          const exprt &object = to_member_expr(a).struct_op();
          const irep_idt &tag =
            to_struct_tag_type(object.type()).get_identifier();
          const irep_idt &q = to_member_expr(a).get_component_name();
          const auto found = element_candidates.find({tag, q});
          const auto accesses = pointee_accesses.find({tag, q});
          if(
            found == element_candidates.end() ||
            accesses == pointee_accesses.end() || accesses->second.written)
          {
            return;
          }
          // (while the thread holds the mutex)
          const irep_idt &mutex = types.at(tag).pointees.at(q).mutex;
          const auto &component =
            ns.follow_tag(to_struct_tag_type(object.type()))
              .get_component(mutex);
          if(
            at->second.count(member_exprt{
              without_casts(object), mutex, component.type()}) == 0)
          {
            return;
          }
          const address_of_exprt pointer_to{object};
          const exprt in_array = within(tag, q, pointer_to, index);
          for(const auto &candidate : found->second)
          {
            assumptions.add(goto_programt::make_assumption(
              disjunction(
                {not_exprt{candidate.on},
                 not_exprt{in_array},
                 instantiate_element(
                   tag, candidate.condition, pointer_to, index)}),
              location));
          }
        });
    }
    if(assumptions.empty())
      continue;
    const std::size_t n = assumptions.instructions.size();
    body.insert_before_swap(it, assumptions);
    std::advance(it, n);
  }
}

exprt heap_protectiont::instantiate(
  const irep_idt &tag,
  const exprt &condition,
  const exprt &pointer) const
{
  replace_symbolt replace;
  replace.insert(
    self_placeholder(tag),
    typecast_exprt::conditional_cast(
      pointer, pointer_type(struct_tag_typet{tag})));
  exprt result = condition;
  replace(result);
  return result;
}

void heap_protectiont::assert_candidates(
  const irep_idt &tag,
  const irep_idt &mutex,
  const exprt &pointer,
  const exprt &unless,
  const source_locationt &location,
  goto_programt &dest) const
{
  const auto found = candidates.find({tag, mutex});
  if(found == candidates.end())
    return;
  list_walk(tag, mutex, pointer, unchecked(location), dest);
  for(const auto &candidate : found->second)
  {
    source_locationt property = unchecked(location);
    property.set_property_class("candidate");
    property.set_comment("candidate invariant: " + candidate.text);
    exprt::operandst disjuncts{
      not_exprt{candidate.on}, instantiate(tag, candidate.condition, pointer)};
    if(unless.is_not_nil())
      disjuncts.push_back(unless);
    dest.add(goto_programt::make_assertion(disjunction(disjuncts), property));
  }
}

void heap_protectiont::assert_candidates(
  const irep_idt &function_id,
  const exprt &mutex_argument,
  const source_locationt &location,
  goto_programt &dest)
{
  const exprt *mutex = &mutex_argument;
  while(mutex->id() == ID_typecast)
    mutex = &to_typecast_expr(*mutex).op();
  if(mutex->id() != ID_address_of)
    return;
  const exprt &lvalue = to_address_of_expr(*mutex).object();
  if(
    lvalue.id() != ID_member ||
    to_member_expr(lvalue).struct_op().type().id() != ID_struct_tag)
  {
    return;
  }
  const exprt &object = to_member_expr(lvalue).struct_op();
  const irep_idt &tag = to_struct_tag_type(object.type()).get_identifier();
  const irep_idt &name = to_member_expr(lvalue).get_component_name();
  const auto anchor = anchors.find({tag, name});
  if(anchor == anchors.end())
    return;
  // (of a published object: one that the thread no longer owns)
  const typet void_pointer = pointer_type(empty_typet{});
  const struct_typet &struct_type = to_struct_type(ns.lookup(tag).type);
  const symbolt &owns = get_fresh_aux_symbol(
    c_bool_type(),
    id2string(function_id),
    "owns",
    location,
    ID_C,
    goto_model.symbol_table);
  const symbol_exprt owns_expr = at(owns.symbol_expr(), location);
  dest.add(goto_programt::make_decl(owns_expr, location));
  dest.add(goto_programt::make_function_call(
    code_function_callt{
      owns_expr,
      runtime_function(
        "thread_modular_owns", c_bool_type(), {void_pointer}, location),
      {typecast_exprt{
        address_of_exprt{member_exprt{
          object,
          anchor->second,
          struct_type.get_component(anchor->second).type()}},
        void_pointer}}},
    location));
  assert_candidates(
    tag,
    name,
    address_of_exprt{object},
    typecast_exprt{owns_expr, bool_typet{}},
    location,
    dest);
  // (those of the elements of its arrays at the witness of the
  // acquisition)
  assert_element_candidates(
    tag,
    name,
    address_of_exprt{object},
    [&](const irep_idt &field)
    { return exprt{at(witness(tag, field), location)}; },
    typecast_exprt{owns_expr, bool_typet{}},
    location,
    dest);
  dest.add(goto_programt::make_dead(owns_expr, location));
}

std::map<std::size_t, std::vector<std::pair<std::string, exprt>>>
heap_protectiont::loop_candidates(
  const irep_idt &function_id,
  const goto_programt &body)
{
  std::map<std::size_t, std::vector<std::pair<std::string, exprt>>> result;
  if(candidates.empty() && element_candidates.empty())
    return result;
  // (on a copy: the instrumentation may have inserted instructions since
  // the location numbers were computed)
  goto_programt copy;
  copy.copy_from(body);
  copy.compute_location_numbers();
  const auto entry = entries.find(function_id);
  const auto held = held_mutexes(
    copy, entry == entries.end() ? std::set<exprt>{} : entry->second);
  std::size_t index = 0;
  for(auto it = copy.instructions.begin(); it != copy.instructions.end();
      ++it, ++index)
  {
    const auto &instruction = *it;
    if(!instruction.is_backwards_goto())
      continue;
    const unsigned head = instruction.get_target()->location_number;
    const auto at_head = held.find(head);
    if(at_head == held.end())
      continue;
    for(const auto &mutex : at_head->second)
    {
      const member_exprt &lvalue = to_member_expr(mutex);
      const exprt &object = lvalue.struct_op();
      const irep_idt &tag = to_struct_tag_type(object.type()).get_identifier();
      const irep_idt &name = lvalue.get_component_name();
      add_object_candidates(
        tag,
        name,
        address_of_exprt{object},
        tag_name(tag) + "." + id2string(name) + " held",
        result[index]);
    }
  }
  // (and of the objects that the function's pointer parameters point to,
  // at the heads of the loops that do not hold their mutexes: the
  // thread's view of what a mutex protects changes where it acquires the
  // mutex, after which the invariant holds, where it joins a thread,
  // after which it holds too, and where it writes the objects, while it
  // holds the mutex, until it releases it, where the invariant holds)
  const auto &function = goto_model.goto_functions.function_map.at(function_id);
  index = 0;
  for(auto it = copy.instructions.begin(); it != copy.instructions.end();
      ++it, ++index)
  {
    if(!it->is_backwards_goto())
      continue;
    const auto at_head = held.find(it->get_target()->location_number);
    for(const auto &parameter : function.parameter_identifiers)
    {
      const symbol_exprt p = ns.lookup(parameter).symbol_expr();
      if(
        p.type().id() != ID_pointer ||
        to_pointer_type(p.type()).base_type().id() != ID_struct_tag)
      {
        continue;
      }
      const irep_idt &tag =
        to_struct_tag_type(to_pointer_type(p.type()).base_type())
          .get_identifier();
      const auto type = types.find(tag);
      if(type == types.end())
        continue;
      for(const auto &name : type->second.mutexes)
      {
        const member_exprt mutex{
          dereference_exprt{p},
          name,
          ns.follow_tag(struct_tag_typet{tag}).get_component(name).type()};
        if(at_head != held.end() && at_head->second.count(mutex) != 0)
          continue;
        add_object_candidates(
          tag,
          name,
          p,
          tag_name(tag) + "." + id2string(name) + " free",
          result[index]);
      }
    }
  }
  return result;
}

void heap_protectiont::add_object_candidates(
  const irep_idt &tag,
  const irep_idt &name,
  const exprt &pointer,
  const std::string &prefix,
  std::vector<std::pair<std::string, exprt>> &clauses)
{
  const auto found = candidates.find({tag, name});
  if(found != candidates.end())
  {
    for(const auto &candidate : found->second)
    {
      clauses.emplace_back(
        prefix + ": " + candidate.text,
        instantiate(tag, candidate.condition, pointer));
    }
  }
  const auto type = types.find(tag);
  if(type == types.end())
    return;
  for(const auto &pointee : type->second.pointees)
  {
    const auto elements = element_candidates.find({tag, pointee.first});
    if(pointee.second.mutex != name || elements == element_candidates.end())
      continue;
    const symbol_exprt k = witness(tag, pointee.first);
    const exprt in_array = within(tag, pointee.first, pointer, k);
    for(const auto &candidate : elements->second)
    {
      clauses.emplace_back(
        prefix + ": " + candidate.text,
        or_exprt{
          not_exprt{in_array},
          instantiate_element(tag, candidate.condition, pointer, k)});
    }
  }
}

irep_idt heap_protectiont::pointee_tag(
  const exprt &argument,
  const irep_idt &start) const
{
  const exprt *e = &argument;
  while(e->id() == ID_typecast)
  {
    const typet &type = to_typecast_expr(*e).op().type();
    if(
      type.id() == ID_pointer &&
      to_pointer_type(type).base_type().id() == ID_struct_tag)
    {
      break;
    }
    e = &to_typecast_expr(*e).op();
  }
  if(e->id() == ID_typecast)
    e = &to_typecast_expr(*e).op();
  if(
    e->type().id() == ID_pointer &&
    to_pointer_type(e->type()).base_type().id() == ID_struct_tag)
  {
    return to_struct_tag_type(to_pointer_type(e->type()).base_type())
      .get_identifier();
  }
  // (a void pointer: the type that the start routine casts its parameter
  // to)
  const auto f = goto_model.goto_functions.function_map.find(start);
  if(
    f == goto_model.goto_functions.function_map.end() ||
    f->second.parameter_identifiers.size() != 1)
  {
    return {};
  }
  const irep_idt &parameter = f->second.parameter_identifiers.front();
  for(const auto &instruction : f->second.body.instructions)
  {
    if(
      !instruction.is_assign() ||
      instruction.assign_rhs().id() != ID_typecast ||
      without_casts(instruction.assign_rhs()) !=
        symbol_exprt{parameter, without_casts(instruction.assign_rhs()).type()})
    {
      continue;
    }
    const typet &type = instruction.assign_rhs().type();
    if(
      type.id() == ID_pointer &&
      to_pointer_type(type).base_type().id() == ID_struct_tag)
    {
      return to_struct_tag_type(to_pointer_type(type).base_type())
        .get_identifier();
    }
  }
  return {};
}

bool heap_protectiont::reaches(const irep_idt &tag, const irep_idt &to) const
{
  std::set<irep_idt> seen;
  std::vector<irep_idt> work{tag};
  while(!work.empty())
  {
    const irep_idt t = work.back();
    work.pop_back();
    if(!seen.insert(t).second)
      continue;
    const symbolt *symbol = ns.get_symbol_table().lookup(t);
    if(symbol == nullptr || symbol->type.id() != ID_struct)
      continue;
    for(const auto &component : to_struct_type(symbol->type).components())
    {
      const typet *type = &component.type();
      if(type->id() == ID_pointer)
        type = &to_pointer_type(*type).base_type();
      if(type->id() != ID_struct_tag)
        continue;
      const irep_idt &next = to_struct_tag_type(*type).get_identifier();
      if(next == to)
        return true;
      work.push_back(next);
    }
  }
  return false;
}

std::vector<irep_idt> heap_protectiont::protected_fields(
  const irep_idt &tag,
  const irep_idt &mutex) const
{
  std::vector<irep_idt> result;
  const auto type = types.find(tag);
  if(type == types.end())
    return result;
  const struct_typet &struct_type = to_struct_type(ns.lookup(tag).type);
  for(const auto &component : struct_type.components())
  {
    const auto field = type->second.fields.find(component.get_name());
    if(field != type->second.fields.end() && field->second.mutex == mutex)
      result.push_back(component.get_name());
  }
  return result;
}

symbol_exprt heap_protectiont::runtime_function(
  const std::string &name,
  const typet &return_type,
  const std::vector<typet> &parameters,
  const source_locationt &location)
{
  const irep_idt id = CPROVER_PREFIX + name;
  code_typet::parameterst params;
  for(const auto &type : parameters)
    params.push_back(code_typet::parametert{type});
  const code_typet type{params, return_type};
  if(!goto_model.symbol_table.has_symbol(id))
  {
    symbolt symbol{id, type, ID_C};
    symbol.base_name = id;
    symbol.pretty_name = id;
    goto_model.symbol_table.add(symbol);
  }
  symbol_exprt result{id, goto_model.symbol_table.lookup_ref(id).type};
  result.add_source_location() = location;
  return result;
}

symbol_exprt heap_protectiont::new_function(
  const irep_idt &id,
  const typet &return_type,
  bool parameter)
{
  code_typet::parameterst parameters;
  if(parameter)
  {
    code_typet::parametert self{pointer_type(empty_typet{})};
    self.set_identifier(id2string(id) + "::self");
    self.set_base_name("self");
    parameters.push_back(self);
    parameter_symbolt symbol;
    symbol.name = self.get_identifier();
    symbol.base_name = "self";
    symbol.pretty_name = "self";
    symbol.type = self.type();
    symbol.mode = ID_C;
    goto_model.symbol_table.add(symbol);
  }
  const code_typet type{parameters, return_type};
  symbolt symbol{id, type, ID_C};
  symbol.base_name = id;
  symbol.pretty_name = id;
  goto_model.symbol_table.add(symbol);
  goto_functiont &function = goto_model.goto_functions.function_map[id];
  function.set_parameter_identifiers(type);
  return symbol_exprt{id, type};
}

namespace
{
/// A call of the shadow-memory builtin \p name on the bytes of \p object
/// (of the field "lock-owner").
goto_programt::instructiont shadow_call(
  symbol_table_baset &symbol_table,
  const irep_idt &name,
  const exprt &lhs,
  const exprt &pointer,
  const std::optional<exprt> &value,
  const source_locationt &location)
{
  // (as the C front-end types the builtins)
  code_typet type{{}, lhs.is_nil() ? typet{empty_typet{}} : lhs.type()};
  type.make_ellipsis();
  if(!symbol_table.has_symbol(name))
  {
    symbolt symbol{name, type, ID_C};
    symbol.base_name = name;
    symbol.pretty_name = name;
    symbol_table.add(symbol);
  }
  const string_constantt field{"lock-owner"};
  exprt::operandst arguments{
    pointer,
    typecast_exprt{
      address_of_exprt{index_exprt{field, from_integer(0, c_index_type())}},
      pointer_type(empty_typet{})}};
  if(value.has_value())
    arguments.push_back(*value);
  return goto_programt::make_function_call(
    code_function_callt{lhs, at(symbol_exprt{name, type}, location), arguments},
    location);
}
} // namespace

symbol_exprt heap_protectiont::object_pointer(
  const irep_idt &function,
  const irep_idt &tag,
  const irep_idt &anchor,
  const source_locationt &location,
  goto_programt &body,
  const exprt &from)
{
  if(!goto_model.symbol_table.has_symbol(object_variable))
  {
    symbolt symbol{object_variable, pointer_type(empty_typet{}), ID_C};
    symbol.base_name = object_variable;
    symbol.pretty_name = object_variable;
    symbol.is_static_lifetime = true;
    // (as the runtime's: symex then knows its value)
    symbol.is_thread_local = true;
    symbol.is_lvalue = true;
    symbol.value = null_pointer_exprt{pointer_type(empty_typet{})};
    goto_model.symbol_table.add(symbol);
  }
  const exprt object =
    from.is_not_nil()
      ? from
      : exprt{at(
          symbol_exprt{object_variable, pointer_type(empty_typet{})},
          location)};
  const struct_tag_typet tag_type{tag};
  const auto offset = member_offset(ns.follow_tag(tag_type), anchor, ns);
  const symbolt &p = get_fresh_aux_symbol(
    pointer_type(tag_type),
    id2string(function),
    "p",
    location,
    ID_C,
    goto_model.symbol_table);
  const symbol_exprt p_expr = at(p.symbol_expr(), location);
  body.add(goto_programt::make_decl(p_expr, location));
  // (the runtime's object, less the offset of the anchor)
  body.add(goto_programt::make_assignment(
    p_expr,
    typecast_exprt{
      minus_exprt{
        typecast_exprt{object, pointer_type(char_type())},
        from_integer(offset.value_or(bytest{0}).get(), signed_size_type())},
      p.type},
    location));
  return p_expr;
}

irep_idt heap_protectiont::invariant_function(
  const irep_idt &tag,
  const irep_idt &mutex,
  const irep_idt &anchor)
{
  const irep_idt id = CPROVER_PREFIX "thread_modular_invariant$heap$" +
                      tag_name(tag) + "." + id2string(mutex);
  if(goto_model.symbol_table.has_symbol(id))
    return id;
  new_function(id, c_bool_type(), false);
  goto_programt &body = goto_model.goto_functions.function_map[id].body;
  const source_locationt location = generated_location(ns, tag, id);
  const symbol_exprt p = object_pointer(id, tag, anchor, location, body);
  list_walk(tag, mutex, p, location, body);
  exprt::operandst conjuncts;
  const auto found = candidates.find({tag, mutex});
  if(found != candidates.end())
  {
    for(const auto &candidate : found->second)
    {
      conjuncts.push_back(or_exprt{
        not_exprt{candidate.on}, instantiate(tag, candidate.condition, p)});
    }
  }
  // (while the flag of a phase is not 0, the mutex owns its field)
  const struct_typet &struct_type = ns.follow_tag(struct_tag_typet{tag});
  const dereference_exprt self{p};
  std::vector<symbol_exprt> owners;
  for(const auto &phase : types.at(tag).phases)
  {
    if(types.at(tag).fields.at(phase.first).mutex != mutex)
      continue;
    const symbol_exprt owner =
      ghost_local(id, signed_int_type(), "owner", location, body);
    body.add(shadow_call(
      goto_model.symbol_table,
      CPROVER_PREFIX "get_field",
      owner,
      typecast_exprt{
        address_of_exprt{member_exprt{
          self, phase.first, struct_type.get_component(phase.first).type()}},
        pointer_type(char_type())},
      {},
      location));
    const symbol_exprt anchor_owner =
      ghost_local(id, signed_int_type(), "anchor_owner", location, body);
    body.add(shadow_call(
      goto_model.symbol_table,
      CPROVER_PREFIX "get_field",
      anchor_owner,
      typecast_exprt{
        address_of_exprt{
          member_exprt{self, anchor, struct_type.get_component(anchor).type()}},
        pointer_type(char_type())},
      {},
      location));
    conjuncts.push_back(or_exprt{
      not_exprt{phase_condition(tag, phase.second, p)},
      equal_exprt{owner, anchor_owner}});
    owners.push_back(owner);
    owners.push_back(anchor_owner);
  }
  body.add(goto_programt::make_set_return_value(
    typecast_exprt{conjunction(conjuncts), c_bool_type()}, location));
  for(const auto &owner : owners)
    body.add(goto_programt::make_dead(owner, location));
  body.add(goto_programt::make_dead(p, location));
  body.add(goto_programt::make_end_function(location));
  body.update();
  return id;
}

exprt heap_protectiont::havoc_kind(
  const irep_idt &tag,
  const irep_idt &mutex,
  const irep_idt &anchor)
{
  const irep_idt havoc = havoc_function(tag, mutex, anchor);
  const int kind =
    havoc_kinds.emplace(havoc, static_cast<int>(havoc_kinds.size()) + 1)
      .first->second;
  return from_integer(kind, signed_int_type());
}

void heap_protectiont::finish()
{
  const irep_idt id = CPROVER_PREFIX "thread_modular_heap_havoc";
  if(goto_model.symbol_table.has_symbol(id))
    return;
  // (whether there are any: thread-local, as the runtime's flag, whose
  // value symex then knows)
  {
    const irep_idt used = CPROVER_PREFIX "thread_modular_heap_used";
    symbolt symbol{used, c_bool_type(), ID_C};
    symbol.base_name = used;
    symbol.pretty_name = used;
    symbol.is_static_lifetime = true;
    symbol.is_thread_local = true;
    symbol.is_lvalue = true;
    symbol.value = from_integer(havoc_kinds.empty() ? 0 : 1, c_bool_type());
    goto_model.symbol_table.add(symbol);
  }
  const typet void_pointer = pointer_type(empty_typet{});
  code_typet::parametert anchor{void_pointer};
  anchor.set_identifier(id2string(id) + "::anchor");
  anchor.set_base_name("anchor");
  code_typet::parametert kind{signed_int_type()};
  kind.set_identifier(id2string(id) + "::kind");
  kind.set_base_name("kind");
  for(const auto &parameter : {anchor, kind})
  {
    parameter_symbolt symbol;
    symbol.name = parameter.get_identifier();
    symbol.base_name = parameter.get_base_name();
    symbol.pretty_name = parameter.get_base_name();
    symbol.type = parameter.type();
    symbol.mode = ID_C;
    goto_model.symbol_table.add(symbol);
  }
  const code_typet type{{anchor, kind}, empty_typet{}};
  symbolt symbol{id, type, ID_C};
  symbol.base_name = id;
  symbol.pretty_name = id;
  goto_model.symbol_table.add(symbol);
  goto_functiont &function = goto_model.goto_functions.function_map[id];
  function.set_parameter_identifiers(type);
  source_locationt location;
  location.set_file("<thread-modular>");
  location.set_function(id);
  location = unchecked(location);
  const symbol_exprt anchor_expr =
    at(symbol_exprt{anchor.get_identifier(), void_pointer}, location);
  const symbol_exprt kind_expr =
    at(symbol_exprt{kind.get_identifier(), signed_int_type()}, location);
  goto_programt &body = function.body;
  std::vector<goto_programt::targett> to_end;
  for(const auto &entry : havoc_kinds)
  {
    auto next = body.add(goto_programt::make_incomplete_goto(
      notequal_exprt{kind_expr, from_integer(entry.second, signed_int_type())},
      location));
    body.add(goto_programt::make_function_call(
      code_function_callt{
        at(
          symbol_exprt{
            entry.first, goto_model.symbol_table.lookup_ref(entry.first).type},
          location),
        {anchor_expr}},
      location));
    to_end.push_back(body.add(goto_programt::make_incomplete_goto(location)));
    next->complete_goto(body.add(goto_programt::make_skip(location)));
  }
  const auto last = body.add(goto_programt::make_end_function(location));
  for(auto &jump : to_end)
    jump->complete_goto(last);
  body.update();
}

symbol_exprt thread_modular_main_flag(symbol_table_baset &symbol_table)
{
  const irep_idt id = CPROVER_PREFIX "thread_modular_is_main";
  if(!symbol_table.has_symbol(id))
  {
    symbolt symbol{id, c_bool_type(), ID_C};
    symbol.base_name = id;
    symbol.pretty_name = id;
    symbol.is_static_lifetime = true;
    symbol.is_lvalue = true;
    symbol.is_thread_local = true;
    symbol.value = from_integer(1, c_bool_type());
    symbol_table.add(symbol);
  }
  return symbol_exprt{id, c_bool_type()};
}

void heap_protectiont::phase_owners(
  const irep_idt &id,
  const irep_idt &tag,
  const irep_idt &mutex,
  const irep_idt &anchor,
  const exprt &self,
  const exprt &p,
  bool havoc,
  const source_locationt &location,
  goto_programt &body)
{
  const struct_typet &struct_type = ns.follow_tag(struct_tag_typet{tag});
  for(const auto &phase : types.at(tag).phases)
  {
    if(types.at(tag).fields.at(phase.first).mutex != mutex)
      continue;
    const member_exprt field{
      self, phase.first, struct_type.get_component(phase.first).type()};
    const member_exprt anchor_field{
      self, anchor, struct_type.get_component(anchor).type()};
    const symbol_exprt owner =
      ghost_local(id, signed_int_type(), "owner", location, body);
    const symbol_exprt anchor_owner =
      ghost_local(id, signed_int_type(), "anchor_owner", location, body);
    body.add(shadow_call(
      goto_model.symbol_table,
      CPROVER_PREFIX "get_field",
      owner,
      typecast_exprt{address_of_exprt{field}, pointer_type(char_type())},
      {},
      location));
    const auto keep = body.add(goto_programt::make_incomplete_goto(
      equal_exprt{
        owner,
        typecast_exprt{
          plus_exprt{
            from_integer(128, unsigned_long_int_type()),
            at(thread_id(), location)},
          signed_int_type()}},
      location));
    const auto away = body.add(goto_programt::make_incomplete_goto(
      not_exprt{phase_condition(tag, phase.second, p)}, location));
    if(havoc)
    {
      body.add(goto_programt::make_assignment(
        field, side_effect_expr_nondett{field.type(), location}, location));
    }
    body.add(shadow_call(
      goto_model.symbol_table,
      CPROVER_PREFIX "get_field",
      anchor_owner,
      typecast_exprt{address_of_exprt{anchor_field}, pointer_type(char_type())},
      {},
      location));
    body.add(shadow_call(
      goto_model.symbol_table,
      CPROVER_PREFIX "set_field",
      nil_exprt{},
      address_of_exprt{field},
      exprt{anchor_owner},
      location));
    const auto given = body.add(goto_programt::make_incomplete_goto(location));
    away->complete_goto(body.add(shadow_call(
      goto_model.symbol_table,
      CPROVER_PREFIX "set_field",
      nil_exprt{},
      address_of_exprt{field},
      from_integer(126, signed_int_type()),
      location)));
    const auto end = body.add(goto_programt::make_skip(location));
    keep->complete_goto(end);
    given->complete_goto(end);
    body.add(goto_programt::make_dead(anchor_owner, location));
    body.add(goto_programt::make_dead(owner, location));
  }
}

irep_idt heap_protectiont::phase_function(
  const irep_idt &tag,
  const irep_idt &mutex,
  const irep_idt &anchor)
{
  const auto &phases = types.at(tag).phases;
  if(std::none_of(
       phases.begin(),
       phases.end(),
       [&](const std::pair<const irep_idt, irep_idt> &phase)
       { return types.at(tag).fields.at(phase.first).mutex == mutex; }))
  {
    return {};
  }
  const irep_idt id = CPROVER_PREFIX "thread_modular_phases$heap$" +
                      tag_name(tag) + "." + id2string(mutex);
  if(goto_model.symbol_table.has_symbol(id))
    return id;
  new_function(id, empty_typet{}, true);
  goto_programt &body = goto_model.goto_functions.function_map[id].body;
  const source_locationt location = generated_location(ns, tag, id);
  const symbol_exprt p_expr = object_pointer(
    id,
    tag,
    anchor,
    location,
    body,
    at(
      symbol_exprt{id2string(id) + "::self", pointer_type(empty_typet{})},
      location));
  phase_owners(
    id,
    tag,
    mutex,
    anchor,
    dereference_exprt{p_expr},
    p_expr,
    false,
    location,
    body);
  body.add(goto_programt::make_dead(p_expr, location));
  body.add(goto_programt::make_end_function(location));
  body.update();
  return id;
}

void heap_protectiont::instrument_loop_phases(
  const irep_idt &function_id,
  goto_programt &body)
{
  if(threads.count(function_id) == 0)
    return;
  bool any = false;
  for(const auto &type : types)
    any |= !type.second.phases.empty();
  if(!any)
    return;
  // (on a copy, as loop_candidates)
  goto_programt copy;
  copy.copy_from(body);
  copy.compute_location_numbers();
  const auto entry = entries.find(function_id);
  const auto held = held_mutexes(
    copy, entry == entries.end() ? std::set<exprt>{} : entry->second);
  std::vector<goto_programt::targett> latches;
  for(auto it = body.instructions.begin(); it != body.instructions.end(); ++it)
    latches.push_back(it);
  std::size_t index = 0;
  std::vector<std::pair<goto_programt::targett, std::set<exprt>>> heads;
  for(auto it = copy.instructions.begin(); it != copy.instructions.end();
      ++it, ++index)
  {
    if(!it->is_backwards_goto())
      continue;
    const auto at_head = held.find(it->get_target()->location_number);
    if(at_head != held.end() && !at_head->second.empty())
      heads.emplace_back(latches[index]->get_target(), at_head->second);
  }
  for(auto &head : heads)
  {
    goto_programt code;
    for(const auto &mutex : head.second)
    {
      const auto lock = lock_object(address_of_exprt{mutex});
      if(!lock.has_value())
        continue;
      const irep_idt phases =
        phase_function(lock->tag, lock->mutex, lock->anchor);
      if(phases.empty())
        continue;
      const source_locationt ghost = unchecked(head.first->source_location());
      const exprt is_published = published(function_id, *lock, ghost, code);
      const struct_typet &struct_type =
        ns.follow_tag(struct_tag_typet{lock->tag});
      auto skip = code.add(
        goto_programt::make_incomplete_goto(not_exprt{is_published}, ghost));
      code.add(goto_programt::make_function_call(
        code_function_callt{
          at(
            symbol_exprt{
              phases, goto_model.symbol_table.lookup_ref(phases).type},
            ghost),
          {typecast_exprt{
            address_of_exprt{member_exprt{
              lock->object,
              lock->anchor,
              struct_type.get_component(lock->anchor).type()}},
            pointer_type(empty_typet{})}}},
        ghost));
      skip->complete_goto(code.add(goto_programt::make_skip(ghost)));
    }
    if(!code.empty())
      body.insert_before_swap(head.first, code);
  }
}

irep_idt heap_protectiont::havoc_function(
  const irep_idt &tag,
  const irep_idt &mutex,
  const irep_idt &anchor,
  bool for_main)
{
  const irep_idt id = CPROVER_PREFIX "thread_modular_havoc$heap$" +
                      tag_name(tag) + "." + id2string(mutex) +
                      (for_main ? "$main" : "");
  if(goto_model.symbol_table.has_symbol(id))
    return id;
  new_function(id, empty_typet{}, true);
  goto_programt &body = goto_model.goto_functions.function_map[id].body;
  const source_locationt location = generated_location(ns, tag, id);
  const struct_typet &struct_type = ns.follow_tag(struct_tag_typet{tag});
  const symbol_exprt p_expr = object_pointer(
    id,
    tag,
    anchor,
    location,
    body,
    at(
      symbol_exprt{id2string(id) + "::self", pointer_type(empty_typet{})},
      location));
  const dereference_exprt self{p_expr};
  const auto roots = list_roots(tag, mutex);
  const auto &phases = types.at(tag).phases;
  for(const auto &field : protected_fields(tag, mutex))
  {
    // (the roots of lists: see list_havoc; the fields with phases: below)
    if(
      std::any_of(
        roots.begin(),
        roots.end(),
        [&](const std::pair<irep_idt, irep_idt> &r)
        { return r.first == field; }) ||
      phases.count(field) != 0)
    {
      continue;
    }
    const auto &component = struct_type.get_component(field);
    const member_exprt lvalue{self, field, component.type()};
    // (a field that no thread writes, only main, such as a pool's
    // shutdown, keeps its value in main, which no other thread changes)
    const auto access = field_accesses.find({tag, field});
    std::optional<goto_programt::targett> in_main;
    if(access == field_accesses.end() || !access->second.written)
    {
      if(for_main)
        continue;
      in_main = body.add(goto_programt::make_incomplete_goto(
        typecast_exprt{
          at(thread_modular_main_flag(goto_model.symbol_table), location),
          bool_typet{}},
        location));
    }
    body.add(goto_programt::make_assignment(
      lvalue, side_effect_expr_nondett{component.type(), location}, location));
    if(in_main.has_value())
      (*in_main)->complete_goto(body.add(goto_programt::make_skip(location)));
  }
  // (a field with a phase, given its flag: kept if the thread owns it,
  // else the mutex's, with an arbitrary value, if the flag is not 0, else
  // one that none of the thread's accesses may touch)
  phase_owners(id, tag, mutex, anchor, self, p_expr, true, location, body);
  // (and the objects that its read-only pointers point to, which the mutex
  // protects)
  for(const auto &pointee : types.at(tag).pointees)
  {
    if(pointee.second.mutex != mutex)
      continue;
    const auto &component = struct_type.get_component(pointee.first);
    const member_exprt pointer{self, pointee.first, component.type()};
    const auto skip = body.add(goto_programt::make_incomplete_goto(
      equal_exprt{pointer, null_pointer_exprt{to_pointer_type(pointer.type())}},
      location));
    codet havoc{ID_havoc_object};
    havoc.add_source_location() = location;
    havoc.copy_to_operands(pointer);
    body.add(goto_programt::make_other(havoc, location));
    // (the invariants of its elements: at an arbitrary element, the
    // witness that the release asserts them at)
    const auto elements = element_candidates.find({tag, pointee.first});
    if(elements != element_candidates.end())
    {
      const symbol_exprt k = at(witness(tag, pointee.first), location);
      body.add(goto_programt::make_assignment(
        k, side_effect_expr_nondett{k.type(), location}, location));
      body.add(goto_programt::make_assumption(
        within(tag, pointee.first, p_expr, k), location));
      for(const auto &candidate : elements->second)
      {
        body.add(goto_programt::make_assumption(
          or_exprt{
            not_exprt{candidate.on},
            instantiate_element(tag, candidate.condition, p_expr, k)},
          location));
      }
    }
    skip->complete_goto(body.add(goto_programt::make_skip(location)));
  }
  // (and the lists that it protects)
  list_havoc(id, tag, mutex, anchor, self, location, body);
  body.add(goto_programt::make_dead(p_expr, location));
  body.add(goto_programt::make_end_function(location));
  body.update();
  return id;
}

irep_idt heap_protectiont::publish_function(const irep_idt &tag)
{
  const auto existing = publish_functions.find(tag);
  if(existing != publish_functions.end())
    return existing->second;
  const auto type = types.find(tag);
  const symbolt *tag_symbol = goto_model.symbol_table.lookup(tag);
  if(
    type == types.end() || tag_symbol == nullptr ||
    tag_symbol->type.id() != ID_struct)
  {
    publish_functions[tag];
    return {};
  }
  const struct_typet struct_type = to_struct_type(tag_symbol->type);
  // (the types it reaches through its fields, which are published too)
  std::vector<std::pair<irep_idt, irep_idt>> embedded, pointed;
  for(const auto &component : struct_type.components())
  {
    const typet &field_type = component.type();
    if(field_type.id() == ID_struct_tag)
    {
      const irep_idt &inner = to_struct_tag_type(field_type).get_identifier();
      if(inner != tag && !reaches(inner, tag) && types.count(inner) != 0)
        embedded.emplace_back(component.get_name(), inner);
    }
    else if(
      field_type.id() == ID_pointer &&
      to_pointer_type(field_type).base_type().id() == ID_struct_tag)
    {
      const irep_idt &inner =
        to_struct_tag_type(to_pointer_type(field_type).base_type())
          .get_identifier();
      // (the lists: see list_publish)
      if(
        inner != tag && !reaches(inner, tag) && types.count(inner) != 0 &&
        !is_list_root(tag, component.get_name()))
      {
        pointed.emplace_back(component.get_name(), inner);
      }
    }
  }
  std::map<irep_idt, irep_idt> inner_functions;
  for(const auto &e : embedded)
    inner_functions[e.first] = publish_function(e.second);
  for(const auto &e : pointed)
    inner_functions[e.first] = publish_function(e.second);
  // the fields of its own
  irep_idt key;
  std::map<irep_idt, irep_idt> own_anchors;
  for(const auto &component : struct_type.components())
  {
    // (not a field with a phase, which main may own: see find_phases)
    if(
      type->second.fields.count(component.get_name()) != 0 &&
      type->second.phases.count(component.get_name()) == 0)
    {
      key = component.get_name();
      break;
    }
  }
  for(const auto &a : anchors)
  {
    if(a.first.first == tag)
      own_anchors.emplace(a.first.second, a.second);
  }
  bool any_inner = false;
  for(const auto &f : inner_functions)
    any_inner |= !f.second.empty();
  if(key.empty() && !any_inner)
  {
    publish_functions[tag];
    return {};
  }
  const irep_idt id = CPROVER_PREFIX "thread_modular_publish$" + tag_name(tag);
  publish_functions[tag] = id;
  const symbol_exprt function = new_function(id, empty_typet{}, true);
  const source_locationt location = generated_location(ns, tag, id);
  const typet void_pointer = pointer_type(empty_typet{});
  const struct_tag_typet tag_type{tag};
  const symbol_exprt self =
    at(symbol_exprt{id2string(id) + "::self", void_pointer}, location);
  goto_programt body;
  auto local = [&](const typet &t, const std::string &name)
  {
    const symbolt &s = get_fresh_aux_symbol(
      t, id2string(id), name, location, ID_C, goto_model.symbol_table);
    const symbol_exprt e = at(s.symbol_expr(), location);
    body.add(goto_programt::make_decl(e, location));
    return e;
  };
  const symbol_exprt p = local(pointer_type(tag_type), "p");
  body.add(goto_programt::make_assignment(
    p, typecast_exprt{self, p.type()}, location));
  const dereference_exprt object{p};
  auto field_of = [&](const irep_idt &name) {
    return member_exprt{object, name, struct_type.get_component(name).type()};
  };
  goto_programt::targett null_check =
    body.add(goto_programt::make_incomplete_goto(
      equal_exprt{p, null_pointer_exprt{to_pointer_type(p.type())}}, location));
  std::vector<goto_programt::targett> to_end{null_check};
  symbol_exprt mine{irep_idt{}, signed_int_type()};
  std::map<irep_idt, symbol_exprt> owners_by_mutex;
  if(!key.empty())
  {
    // (once: while the thread that allocated it owns it)
    const symbol_exprt owns = local(c_bool_type(), "owns");
    body.add(goto_programt::make_function_call(
      code_function_callt{
        owns,
        runtime_function(
          "thread_modular_owns", c_bool_type(), {void_pointer}, location),
        {typecast_exprt{address_of_exprt{field_of(key)}, void_pointer}}},
      location));
    to_end.push_back(body.add(goto_programt::make_incomplete_goto(
      not_exprt{typecast_exprt{owns, bool_typet{}}}, location)));
    mine = local(signed_int_type(), "mine");
    body.add(shadow_call(
      goto_model.symbol_table,
      CPROVER_PREFIX "get_field",
      mine,
      typecast_exprt{p, pointer_type(char_type())},
      {},
      location));
  }
  // the objects within it first (as long as it is the thread's own)
  for(const auto &e : embedded)
  {
    const irep_idt &inner = inner_functions.at(e.first);
    if(inner.empty())
      continue;
    body.add(goto_programt::make_function_call(
      code_function_callt{
        at(
          symbol_exprt{inner, goto_model.symbol_table.lookup_ref(inner).type},
          location),
        {typecast_exprt{address_of_exprt{field_of(e.first)}, void_pointer}}},
      location));
  }
  if(!key.empty())
  {
    // its lock invariants: of each mutex, at its first protected field
    const code_typet inv_type{{}, c_bool_type()};
    std::map<irep_idt, symbol_exprt> &owners = owners_by_mutex;
    for(const auto &a : own_anchors)
    {
      const irep_idt &mutex = a.first;
      const member_exprt anchor = field_of(a.second);
      const auto size = size_of_expr(anchor.type(), ns);
      // (the candidates hold where the object is published, those of the
      // elements of its arrays at an arbitrary index)
      assert_candidates(tag, mutex, p, nil_exprt{}, location, body);
      assert_element_candidates(
        tag,
        mutex,
        p,
        [&](const irep_idt &)
        {
          const symbol_exprt k = local(signed_long_int_type(), "index");
          body.add(goto_programt::make_assignment(
            k, side_effect_expr_nondett{k.type(), location}, location));
          return exprt{k};
        },
        nil_exprt{},
        location,
        body);
      body.add(goto_programt::make_function_call(
        code_function_callt{
          runtime_function(
            "lock_invariant",
            empty_typet{},
            {void_pointer, pointer_type(inv_type), void_pointer, size_type()},
            location),
          {typecast_exprt{address_of_exprt{field_of(mutex)}, void_pointer},
           address_of_exprt{at(
             symbol_exprt{invariant_function(tag, mutex, a.second), inv_type},
             location)},
           typecast_exprt{address_of_exprt{anchor}, void_pointer},
           typecast_exprt::conditional_cast(
             size.value_or(from_integer(1, size_type())), size_type())}},
        location));
      body.add(goto_programt::make_function_call(
        code_function_callt{
          runtime_function(
            "lock_invariant_heap_havoc",
            empty_typet{},
            {void_pointer, signed_int_type()},
            location),
          {typecast_exprt{address_of_exprt{anchor}, void_pointer},
           havoc_kind(tag, mutex, a.second)}},
        location));
      const symbol_exprt owner = local(signed_int_type(), "owner");
      body.add(shadow_call(
        goto_model.symbol_table,
        CPROVER_PREFIX "get_field",
        owner,
        typecast_exprt{address_of_exprt{anchor}, pointer_type(char_type())},
        {},
        location));
      owners.emplace(mutex, owner);
    }
    // the owners of its fields: the lock invariant's, read-only (127), or
    // the thread's
    for(const auto &component : struct_type.components())
    {
      const irep_idt &name = component.get_name();
      if(
        component.get_is_padding() || component.type().id() == ID_c_bit_field ||
        type->second.mutexes.count(name) != 0 ||
        is_synchronisation_type(component.type()) ||
        std::any_of(
          embedded.begin(),
          embedded.end(),
          [&](const std::pair<irep_idt, irep_idt> &e)
          { return e.first == name && !inner_functions.at(name).empty(); }))
      {
        continue;
      }
      exprt value = mine;
      const auto field = type->second.fields.find(name);
      if(field != type->second.fields.end())
      {
        if(field->second.read_only)
          value = from_integer(127, signed_int_type());
        else
          value = owners.at(field->second.mutex);
        // (a field with a phase: the thread's until its flag is not 0)
        const auto phase = type->second.phases.find(name);
        if(phase != type->second.phases.end())
          value = if_exprt{phase_condition(tag, phase->second, p), value, mine};
      }
      body.add(shadow_call(
        goto_model.symbol_table,
        CPROVER_PREFIX "set_field",
        nil_exprt{},
        address_of_exprt{field_of(name)},
        value,
        location));
    }
    // the nodes of its lists
    list_publish(id, tag, p, location, body);
  }
  // the objects that its read-only pointers point to, which its mutex
  // protects or which are read-only (at their first byte, which stands
  // for the whole object)
  if(!key.empty())
  {
    for(const auto &pointee : type->second.pointees)
    {
      const member_exprt pointer = field_of(pointee.first);
      const exprt value = pointee.second.read_only
                            ? exprt{from_integer(127, signed_int_type())}
                            : exprt{owners_by_mutex.at(pointee.second.mutex)};
      const auto skip = body.add(goto_programt::make_incomplete_goto(
        equal_exprt{
          pointer, null_pointer_exprt{to_pointer_type(pointer.type())}},
        location));
      body.add(shadow_call(
        goto_model.symbol_table,
        CPROVER_PREFIX "set_field",
        nil_exprt{},
        typecast_exprt{pointer, pointer_type(char_type())},
        value,
        location));
      skip->complete_goto(body.add(goto_programt::make_skip(location)));
    }
  }
  // the objects it points to
  for(const auto &e : pointed)
  {
    const irep_idt &inner = inner_functions.at(e.first);
    if(inner.empty())
      continue;
    body.add(goto_programt::make_function_call(
      code_function_callt{
        at(
          symbol_exprt{inner, goto_model.symbol_table.lookup_ref(inner).type},
          location),
        {typecast_exprt{field_of(e.first), void_pointer}}},
      location));
  }
  const auto end = body.add(goto_programt::make_end_function(location));
  for(auto &jump : to_end)
    jump->complete_goto(end);
  goto_functiont &f = goto_model.goto_functions.function_map[id];
  f.body.swap(body);
  f.body.update();
  (void)function;
  return id;
}

namespace
{
/// The thread-local ghost variable \p what of \p key (of lists).
symbol_exprt ghost_variable(
  const std::string &key,
  const std::string &what,
  const typet &type)
{
  return symbol_exprt{
    CPROVER_PREFIX "thread_modular_ghost$" + what + "$" + key, type};
}

/// The type of the lengths of lists (wide enough for their sums).
typet list_length_type()
{
  return signed_long_long_int_type();
}

} // namespace

irep_idt heap_protectiont::link_field(const irep_idt &tag) const
{
  const symbolt *symbol = goto_model.symbol_table.lookup(tag);
  if(symbol == nullptr || symbol->type.id() != ID_struct)
    return {};
  irep_idt link;
  for(const auto &component : to_struct_type(symbol->type).components())
  {
    const typet &type = component.type();
    if(
      type.id() == ID_pointer &&
      to_pointer_type(type).base_type() == struct_tag_typet{tag})
    {
      // (only one: a singly linked list)
      if(!link.empty())
        return {};
      link = component.get_name();
    }
  }
  return link;
}

std::vector<std::pair<irep_idt, irep_idt>>
heap_protectiont::list_roots(const irep_idt &tag, const irep_idt &mutex) const
{
  std::vector<std::pair<irep_idt, irep_idt>> result;
  const auto type = types.find(tag);
  const symbolt *symbol = goto_model.symbol_table.lookup(tag);
  if(
    mutex.empty() || type == types.end() || symbol == nullptr ||
    symbol->type.id() != ID_struct)
  {
    return result;
  }
  for(const auto &component : to_struct_type(symbol->type).components())
  {
    const auto field = type->second.fields.find(component.get_name());
    const typet &t = component.type();
    if(
      field == type->second.fields.end() || field->second.mutex != mutex ||
      field->second.read_only || t.id() != ID_pointer ||
      to_pointer_type(t).base_type().id() != ID_struct_tag)
    {
      continue;
    }
    const irep_idt &node =
      to_struct_tag_type(to_pointer_type(t).base_type()).get_identifier();
    if(node != tag && !link_field(node).empty())
      result.emplace_back(component.get_name(), node);
  }
  return result;
}

bool heap_protectiont::is_list_root(const irep_idt &tag, const irep_idt &field)
  const
{
  const auto type = types.find(tag);
  if(type == types.end())
    return false;
  const auto f = type->second.fields.find(field);
  if(f == type->second.fields.end())
    return false;
  const auto roots = list_roots(tag, f->second.mutex);
  return std::any_of(
    roots.begin(),
    roots.end(),
    [&](const std::pair<irep_idt, irep_idt> &r) { return r.first == field; });
}

symbol_exprt heap_protectiont::node_placeholder(const irep_idt &node) const
{
  return symbol_exprt{
    CPROVER_PREFIX "thread_modular_node$" + tag_name(node),
    pointer_type(struct_tag_typet{node})};
}

exprt heap_protectiont::instantiate_node(
  const irep_idt &node,
  const exprt &condition,
  const exprt &pointer) const
{
  replace_symbolt replace;
  replace.insert(
    node_placeholder(node),
    typecast_exprt::conditional_cast(
      pointer, pointer_type(struct_tag_typet{node})));
  exprt result = condition;
  replace(result);
  return result;
}

void heap_protectiont::declare_ghost(const symbol_exprt &ghost)
{
  const irep_idt &id = ghost.get_identifier();
  if(goto_model.symbol_table.has_symbol(id))
    return;
  symbolt symbol{id, ghost.type(), ID_C};
  symbol.base_name = id;
  symbol.pretty_name = id;
  symbol.is_static_lifetime = true;
  symbol.is_thread_local = true;
  symbol.is_lvalue = true;
  const auto zero = zero_initializer(ghost.type(), source_locationt::nil(), ns);
  if(zero.has_value())
    symbol.value = *zero;
  goto_model.symbol_table.add(symbol);
}

std::size_t heap_protectiont::walk_steps(const irep_idt &node) const
{
  // (the universe, the handovers and the overflow segments)
  return 2 * list_node_types.at(node) + list_handovers;
}

symbol_exprt heap_protectiont::universe(const irep_idt &node) const
{
  return ghost_variable(
    tag_name(node),
    "nodes",
    array_typet{
      pointer_type(struct_tag_typet{node}),
      from_integer(list_node_types.at(node) + list_handovers, size_type())});
}

symbol_exprt heap_protectiont::universe_size(const irep_idt &node) const
{
  return ghost_variable(tag_name(node), "node_count", signed_int_type());
}

symbol_exprt heap_protectiont::overflow_nodes(const irep_idt &node) const
{
  return ghost_variable(
    tag_name(node),
    "overflow",
    array_typet{
      pointer_type(struct_tag_typet{node}),
      from_integer(list_node_types.at(node), size_type())});
}

symbol_exprt heap_protectiont::overflow_lengths(const irep_idt &node) const
{
  return ghost_variable(
    tag_name(node),
    "overflow_length",
    array_typet{
      list_length_type(), from_integer(list_node_types.at(node), size_type())});
}

symbol_exprt heap_protectiont::thread_id()
{
  const irep_idt id = CPROVER_PREFIX "thread_id";
  if(!goto_model.symbol_table.has_symbol(id))
  {
    symbolt symbol{id, unsigned_long_int_type(), ID_C};
    symbol.base_name = id;
    symbol.pretty_name = id;
    symbol.is_static_lifetime = true;
    symbol.is_thread_local = true;
    symbol.is_lvalue = true;
    symbol.value = from_integer(0, unsigned_long_int_type());
    goto_model.symbol_table.add(symbol);
  }
  return symbol_exprt{id, unsigned_long_int_type()};
}

symbol_exprt heap_protectiont::list_sentinel(const irep_idt &node) const
{
  return ghost_variable(
    tag_name(node), "sentinel", pointer_type(struct_tag_typet{node}));
}

symbol_exprt heap_protectiont::walk(
  const irep_idt &tag,
  const irep_idt &root,
  const irep_idt &node,
  std::size_t i) const
{
  return ghost_variable(
    tag_name(tag) + "." + id2string(root),
    "walk" + std::to_string(i),
    pointer_type(struct_tag_typet{node}));
}

symbol_exprt
heap_protectiont::list_length(const irep_idt &tag, const irep_idt &root) const
{
  return ghost_variable(
    tag_name(tag) + "." + id2string(root), "length", list_length_type());
}

symbol_exprt heap_protectiont::ghost_local(
  const irep_idt &function_id,
  const typet &type,
  const std::string &name,
  const source_locationt &location,
  goto_programt &body)
{
  const symbolt &symbol = get_fresh_aux_symbol(
    type,
    id2string(function_id),
    name,
    location,
    ID_C,
    goto_model.symbol_table);
  const symbol_exprt result = at(symbol.symbol_expr(), location);
  body.add(goto_programt::make_decl(result, location));
  return result;
}

std::vector<irep_idt>
heap_protectiont::list_counts(const irep_idt &tag, const irep_idt &mutex) const
{
  std::vector<irep_idt> counts;
  const struct_typet &struct_type = to_struct_type(ns.lookup(tag).type);
  for(const auto &field : types.at(tag).fields)
  {
    const typet &t = struct_type.get_component(field.first).type();
    if(
      field.second.mutex == mutex && !field.second.read_only &&
      (t.id() == ID_signedbv || t.id() == ID_unsignedbv))
    {
      counts.push_back(field.first);
    }
  }
  return counts;
}

void heap_protectiont::add_list_candidates()
{
  // the node types, the sizes of their universes (a node for each root at
  // least), and the narrowest widths of their counts
  std::map<irep_idt, std::size_t> widths;
  for(const auto &a : anchors)
  {
    const auto roots = list_roots(a.first.first, a.first.second);
    if(roots.empty())
      continue;
    std::size_t width = 41;
    const struct_typet &struct_type =
      to_struct_type(ns.lookup(a.first.first).type);
    for(const auto &c : list_counts(a.first.first, a.first.second))
    {
      width = std::min(
        width,
        to_bitvector_type(struct_type.get_component(c).type()).get_width());
    }
    std::map<irep_idt, std::size_t> roots_of;
    for(const auto &r : roots)
      ++roots_of[r.second];
    for(const auto &n : roots_of)
    {
      std::size_t &size = list_node_types[n.first];
      size = std::max({size, list_nodes, n.second});
      const auto w = widths.emplace(n.first, width).first;
      w->second = std::min(w->second, width);
    }
  }
  for(const auto &node : list_node_types)
  {
    const std::size_t width = std::max<std::size_t>(widths.at(node.first), 2);
    max_list_lengths[node.first] = power(2, width - 1);
    declare_ghost(universe(node.first));
    declare_ghost(universe_size(node.first));
    declare_ghost(overflow_nodes(node.first));
    declare_ghost(overflow_lengths(node.first));
    declare_ghost(list_sentinel(node.first));
  }
  {
    // (see list_havoc)
    const irep_idt racy = CPROVER_PREFIX "thread_modular_racy_read";
    if(!list_node_types.empty() && !goto_model.symbol_table.has_symbol(racy))
    {
      symbolt symbol{racy, c_bool_type(), ID_C};
      symbol.base_name = racy;
      symbol.pretty_name = racy;
      symbol.is_static_lifetime = true;
      symbol.is_thread_local = true;
      symbol.is_lvalue = true;
      symbol.value = from_integer(0, c_bool_type());
      goto_model.symbol_table.add(symbol);
    }
  }
  for(const auto &a : anchors)
  {
    const irep_idt &tag = a.first.first;
    const irep_idt &mutex = a.first.second;
    const auto roots = list_roots(tag, mutex);
    if(roots.empty())
      continue;
    const source_locationt location = generated_location(ns, tag, tag);
    const struct_typet &struct_type = to_struct_type(ns.lookup(tag).type);
    const dereference_exprt object{self_placeholder(tag)};
    auto field_of = [&](const irep_idt &name) -> exprt {
      return member_exprt{object, name, struct_type.get_component(name).type()};
    };
    auto &list = candidates[a.first];
    const std::string prefix = tag_name(tag) + ".";
    auto add = [&](const std::string &text, exprt condition)
    {
      const irep_idt id =
        CPROVER_PREFIX "candidate$heap" +
        std::to_string(std::hash<std::string>{}(
          tag_name(tag) + "." + id2string(mutex) + ": " + text));
      if(!goto_model.symbol_table.has_symbol(id))
      {
        symbolt symbol{id, bool_typet{}, ID_C};
        symbol.base_name = id;
        symbol.pretty_name = text;
        symbol.is_static_lifetime = true;
        symbol.is_lvalue = true;
        symbol.value = exprt{ID_nondet};
        goto_model.symbol_table.add(symbol);
      }
      list.push_back({text, symbol_exprt{id, bool_typet{}}, condition});
    };
    const std::vector<irep_idt> counts = list_counts(tag, mutex);
    // the shape of the lists (over the ghost walks along them, see
    // list_walk): a root is null iff a count is 0, a count is the length
    // of a root's list, a root's node is the last, a root is on the list
    // of another
    for(const auto &r : roots)
    {
      const irep_idt &node = r.second;
      const pointer_typet node_pointer = pointer_type(struct_tag_typet{node});
      for(std::size_t i = 0; i <= walk_steps(node); ++i)
        declare_ghost(walk(tag, r.first, node, i));
      declare_ghost(list_length(tag, r.first));
      const exprt root = field_of(r.first);
      const null_pointer_exprt null{to_pointer_type(root.type())};
      for(const auto &c : counts)
      {
        const exprt count = field_of(c);
        add(
          prefix + id2string(r.first) + " is null iff " + prefix +
            id2string(c) + " == 0",
          equal_exprt{
            equal_exprt{root, null},
            equal_exprt{count, from_integer(0, count.type())}});
        add(
          prefix + id2string(c) + " is the length of the list of " + prefix +
            id2string(r.first),
          equal_exprt{
            count,
            typecast_exprt{
              at(list_length(tag, r.first), location), count.type()}});
      }
      const irep_idt link = link_field(node);
      const struct_typet &node_type = ns.follow_tag(struct_tag_typet{node});
      add(
        prefix + id2string(r.first) + " is null or the last node",
        or_exprt{
          equal_exprt{root, null},
          equal_exprt{
            member_exprt{
              dereference_exprt{root},
              link,
              node_type.get_component(link).type()},
            null_pointer_exprt{
              to_pointer_type(node_type.get_component(link).type())}}});
      for(const auto &r2 : roots)
      {
        if(r2.first == r.first || r2.second != node)
          continue;
        exprt::operandst on_walk;
        for(std::size_t i = 0; i <= walk_steps(node); ++i)
        {
          on_walk.push_back(equal_exprt{
            at(walk(tag, r.first, node, i), location),
            typecast_exprt::conditional_cast(
              field_of(r2.first), node_pointer)});
        }
        add(
          prefix + id2string(r2.first) + " is on the list of " + prefix +
            id2string(r.first),
          disjunction(on_walk));
      }
    }
  }
  // the nodes' candidates: their function pointers hold functions
  for(const auto &n : list_node_types)
  {
    const irep_idt &node = n.first;
    const struct_typet &node_type = ns.follow_tag(struct_tag_typet{node});
    const dereference_exprt object{node_placeholder(node)};
    auto &list = node_candidates[node];
    for(const auto &g : node_type.components())
    {
      if(
        g.type().id() != ID_pointer ||
        to_pointer_type(g.type()).base_type().id() != ID_code)
      {
        continue;
      }
      const member_exprt value{object, g.get_name(), g.type()};
      exprt::operandst functions_of;
      for(const auto &id : address_taken)
      {
        const symbolt *function = goto_model.symbol_table.lookup(id);
        if(
          function != nullptr &&
          compatible(function->type, to_pointer_type(g.type()).base_type()))
        {
          functions_of.push_back(equal_exprt{
            value,
            typecast_exprt::conditional_cast(
              address_of_exprt{function->symbol_expr()}, g.type())});
        }
      }
      if(functions_of.empty())
        continue;
      const std::string name = tag_name(node) + "." + id2string(g.get_name());
      for(const bool null : {false, true})
      {
        const std::string text =
          name + (null ? " is null or a function" : " is a function");
        const irep_idt id =
          CPROVER_PREFIX "candidate$heap" +
          std::to_string(std::hash<std::string>{}("node " + text));
        if(!goto_model.symbol_table.has_symbol(id))
        {
          symbolt symbol{id, bool_typet{}, ID_C};
          symbol.base_name = id;
          symbol.pretty_name = text;
          symbol.is_static_lifetime = true;
          symbol.is_lvalue = true;
          symbol.value = exprt{ID_nondet};
          goto_model.symbol_table.add(symbol);
        }
        exprt condition = disjunction(functions_of);
        if(null)
        {
          condition = or_exprt{
            equal_exprt{value, null_pointer_exprt{to_pointer_type(g.type())}},
            condition};
        }
        list.push_back({text, symbol_exprt{id, bool_typet{}}, condition});
      }
    }
  }
}

void heap_protectiont::list_walk(
  const irep_idt &tag,
  const irep_idt &mutex,
  const exprt &pointer,
  const source_locationt &location,
  goto_programt &dest) const
{
  const auto roots = list_roots(tag, mutex);
  if(roots.empty())
    return;
  const struct_typet &struct_type = ns.follow_tag(struct_tag_typet{tag});
  const dereference_exprt object{typecast_exprt::conditional_cast(
    pointer, pointer_type(struct_tag_typet{tag}))};
  const typet length_type = list_length_type();
  for(const auto &r : roots)
  {
    const irep_idt &node = r.second;
    const pointer_typet node_pointer = pointer_type(struct_tag_typet{node});
    const null_pointer_exprt null{node_pointer};
    const irep_idt link = link_field(node);
    const typet &link_type =
      ns.follow_tag(struct_tag_typet{node}).get_component(link).type();
    const symbol_exprt overflow = at(overflow_nodes(node), location);
    const symbol_exprt lengths = at(overflow_lengths(node), location);
    const symbol_exprt length = at(list_length(tag, r.first), location);
    const std::size_t segments = list_node_types.at(node);
    dest.add(goto_programt::make_assignment(
      at(walk(tag, r.first, node, 0), location),
      typecast_exprt::conditional_cast(
        member_exprt{
          object, r.first, struct_type.get_component(r.first).type()},
        node_pointer),
      location));
    dest.add(goto_programt::make_assignment(
      length, from_integer(0, length_type), location));
    for(std::size_t i = 0; i < walk_steps(node); ++i)
    {
      const symbol_exprt x = at(walk(tag, r.first, node, i), location);
      // (a node, or a segment of nodes that the thread does not see)
      exprt weight = from_integer(1, length_type);
      for(std::size_t j = segments; j > 0; --j)
      {
        weight = if_exprt{
          equal_exprt{
            x, index_exprt{overflow, from_integer(j - 1, c_index_type())}},
          index_exprt{lengths, from_integer(j - 1, c_index_type())},
          weight};
      }
      const equal_exprt at_end{x, null};
      dest.add(goto_programt::make_assignment(
        length,
        plus_exprt{
          length, if_exprt{at_end, from_integer(0, length_type), weight}},
        location));
      dest.add(goto_programt::make_assignment(
        at(walk(tag, r.first, node, i + 1), location),
        if_exprt{
          at_end,
          null,
          typecast_exprt::conditional_cast(
            member_exprt{dereference_exprt{x}, link, link_type}, node_pointer)},
        location));
    }
  }
}

void heap_protectiont::assert_node_candidates(
  const irep_idt &node,
  const exprt &pointer,
  const exprt &condition,
  const source_locationt &location,
  goto_programt &dest) const
{
  const auto found = node_candidates.find(node);
  if(found == node_candidates.end())
    return;
  for(const auto &candidate : found->second)
  {
    source_locationt property = location;
    property.set_property_class("candidate");
    property.set_comment("candidate invariant: " + candidate.text);
    dest.add(goto_programt::make_assertion(
      or_exprt{
        not_exprt{and_exprt{condition, candidate.on}},
        instantiate_node(node, candidate.condition, pointer)},
      property));
  }
}

void heap_protectiont::list_havoc(
  const irep_idt &function_id,
  const irep_idt &tag,
  const irep_idt &mutex,
  const irep_idt &anchor,
  const exprt &self,
  const source_locationt &location,
  goto_programt &body)
{
  const auto roots = list_roots(tag, mutex);
  if(roots.empty())
    return;
  const struct_typet &struct_type = ns.follow_tag(struct_tag_typet{tag});
  // the owner of the nodes: the mutex's (the anchor's)
  const symbol_exprt owner =
    ghost_local(function_id, signed_int_type(), "owner", location, body);
  body.add(shadow_call(
    goto_model.symbol_table,
    CPROVER_PREFIX "get_field",
    owner,
    typecast_exprt{
      address_of_exprt{
        member_exprt{self, anchor, struct_type.get_component(anchor).type()}},
      pointer_type(char_type())},
    {},
    location));
  // one of options, arbitrarily
  auto choose = [&](const std::vector<exprt> &options)
  {
    exprt result = options.back();
    for(std::size_t i = options.size() - 1; i > 0; --i)
    {
      result = if_exprt{
        side_effect_expr_nondett{bool_typet{}, location},
        options[i - 1],
        result};
    }
    return result;
  };
  // for a read without the mutex (see __CPROVER_thread_modular_check):
  // the roots are NULL or point to a node that no access may touch
  const symbol_exprt racy{
    CPROVER_PREFIX "thread_modular_racy_read", c_bool_type()};
  auto to_universe = body.add(goto_programt::make_incomplete_goto(
    not_exprt{typecast_exprt{at(racy, location), bool_typet{}}}, location));
  std::set<irep_idt> sentinels;
  for(const auto &r : roots)
  {
    const typet &root_type = struct_type.get_component(r.first).type();
    const symbol_exprt sentinel = at(list_sentinel(r.second), location);
    if(sentinels.insert(r.second).second)
    {
      // (allocated once per thread)
      const pointer_typet node_pointer =
        pointer_type(struct_tag_typet{r.second});
      auto allocated = body.add(goto_programt::make_incomplete_goto(
        notequal_exprt{sentinel, null_pointer_exprt{node_pointer}}, location));
      const auto size = size_of_expr(struct_tag_typet{r.second}, ns);
      body.add(goto_programt::make_assignment(
        sentinel,
        side_effect_exprt{
          ID_allocate,
          {typecast_exprt::conditional_cast(
             size.value_or(from_integer(1, size_type())), size_type()),
           false_exprt{}},
          node_pointer,
          location},
        location));
      body.add(shadow_call(
        goto_model.symbol_table,
        CPROVER_PREFIX "set_field",
        nil_exprt{},
        sentinel,
        from_integer(126, signed_int_type()),
        location));
      allocated->complete_goto(body.add(goto_programt::make_skip(location)));
    }
    body.add(goto_programt::make_assignment(
      member_exprt{self, r.first, root_type},
      choose(
        {null_pointer_exprt{to_pointer_type(root_type)},
         typecast_exprt::conditional_cast(sentinel, root_type)}),
      location));
  }
  auto to_end = body.add(goto_programt::make_incomplete_goto(location));
  to_universe->complete_goto(body.add(goto_programt::make_skip(location)));
  std::set<irep_idt> done;
  for(const auto &r : roots)
  {
    const irep_idt &node = r.second;
    const struct_tag_typet node_tag{node};
    const struct_typet &node_type = ns.follow_tag(node_tag);
    const pointer_typet node_pointer = pointer_type(node_tag);
    const irep_idt link = link_field(node);
    const typet &link_type = node_type.get_component(link).type();
    const auto size = size_of_expr(node_tag, ns);
    const std::size_t u = list_node_types.at(node);
    const symbol_exprt nodes = at(universe(node), location);
    const symbol_exprt overflow = at(overflow_nodes(node), location);
    const symbol_exprt lengths = at(overflow_lengths(node), location);
    auto element = [&](const symbol_exprt &array, std::size_t i) {
      return index_exprt{array, from_integer(i, c_index_type())};
    };
    auto allocate = [&](const exprt &lhs)
    {
      body.add(goto_programt::make_assignment(
        lhs,
        side_effect_exprt{
          ID_allocate,
          {typecast_exprt::conditional_cast(
             size.value_or(from_integer(1, size_type())), size_type()),
           false_exprt{}},
          node_pointer,
          location},
        location));
    };
    auto set_owner = [&](const exprt &pointer, const exprt &value)
    {
      body.add(shadow_call(
        goto_model.symbol_table,
        CPROVER_PREFIX "set_field",
        nil_exprt{},
        pointer,
        value,
        location));
    };
    auto link_of = [&](const exprt &pointer) {
      return member_exprt{dereference_exprt{pointer}, link, link_type};
    };
    if(done.insert(node).second)
    {
      // a fresh universe, with contents that satisfy the candidates of
      // nodes, and the segments that the thread does not see (of the
      // mutex of the past: no access may touch them)
      for(std::size_t i = 0; i < u; ++i)
      {
        allocate(element(nodes, i));
        set_owner(element(nodes, i), owner);
        const auto found = node_candidates.find(node);
        if(found != node_candidates.end())
        {
          for(const auto &candidate : found->second)
          {
            body.add(goto_programt::make_assumption(
              or_exprt{
                not_exprt{candidate.on},
                instantiate_node(node, candidate.condition, element(nodes, i))},
              location));
          }
        }
        allocate(element(overflow, i));
        set_owner(element(overflow, i), from_integer(126, signed_int_type()));
        const exprt length = element(lengths, i);
        body.add(goto_programt::make_assignment(
          length,
          side_effect_expr_nondett{list_length_type(), location},
          location));
        body.add(goto_programt::make_assumption(
          and_exprt{
            binary_relation_exprt{
              length, ID_ge, from_integer(1, list_length_type())},
            binary_relation_exprt{
              length,
              ID_le,
              from_integer(max_list_lengths.at(node), list_length_type())}},
          location));
      }
      // (together, at most the bound of the lengths)
      exprt::operandst segment_lengths;
      for(std::size_t i = 0; i < u; ++i)
        segment_lengths.push_back(element(lengths, i));
      body.add(goto_programt::make_assumption(
        binary_relation_exprt{
          segment_lengths.size() == 1
            ? segment_lengths.front()
            : plus_exprt{segment_lengths, list_length_type()},
          ID_le,
          from_integer(max_list_lengths.at(node), list_length_type())},
        location));
      // the links: node i's to NULL, its segment, or a node j > i; the
      // segment i's to NULL or a node j > i (acyclic)
      const null_pointer_exprt null{to_pointer_type(link_type)};
      for(std::size_t i = 0; i < u; ++i)
      {
        std::vector<exprt> later;
        for(std::size_t j = i + 1; j < u; ++j)
        {
          later.push_back(
            typecast_exprt::conditional_cast(element(nodes, j), link_type));
        }
        std::vector<exprt> options{null};
        options.push_back(
          typecast_exprt::conditional_cast(element(overflow, i), link_type));
        options.insert(options.end(), later.begin(), later.end());
        body.add(goto_programt::make_assignment(
          link_of(element(nodes, i)), choose(options), location));
        std::vector<exprt> segment_options{null};
        segment_options.insert(
          segment_options.end(), later.begin(), later.end());
        body.add(goto_programt::make_assignment(
          link_of(element(overflow, i)), choose(segment_options), location));
      }
      for(std::size_t i = u; i < u + list_handovers; ++i)
      {
        body.add(goto_programt::make_assignment(
          element(nodes, i), null_pointer_exprt{node_pointer}, location));
      }
      body.add(goto_programt::make_assignment(
        at(universe_size(node), location),
        from_integer(u, signed_int_type()),
        location));
    }
    // the root: NULL or a node of the universe
    const typet &root_type = struct_type.get_component(r.first).type();
    std::vector<exprt> options{null_pointer_exprt{to_pointer_type(root_type)}};
    for(std::size_t i = 0; i < u; ++i)
    {
      options.push_back(
        typecast_exprt::conditional_cast(element(nodes, i), root_type));
    }
    body.add(goto_programt::make_assignment(
      member_exprt{self, r.first, root_type}, choose(options), location));
  }
  to_end->complete_goto(body.add(goto_programt::make_skip(location)));
  body.add(goto_programt::make_dead(owner, location));
}

void heap_protectiont::list_release(
  const irep_idt &function_id,
  const irep_idt &tag,
  const irep_idt &mutex,
  const exprt &object,
  const source_locationt &location,
  goto_programt &dest)
{
  const auto roots = list_roots(tag, mutex);
  if(roots.empty())
    return;
  const struct_typet &struct_type = ns.follow_tag(struct_tag_typet{tag});
  std::set<irep_idt> done;
  for(const auto &r0 : roots)
  {
    const irep_idt &node = r0.second;
    if(!done.insert(node).second)
      continue;
    const struct_tag_typet node_tag{node};
    const pointer_typet node_pointer = pointer_type(node_tag);
    const null_pointer_exprt null{node_pointer};
    const struct_typet &node_type = ns.follow_tag(node_tag);
    const irep_idt link = link_field(node);
    const typet &link_type = node_type.get_component(link).type();
    const std::size_t u = list_node_types.at(node);
    // the nodes of the critical section, then the segments
    const std::size_t n = u + list_handovers;
    const std::size_t total = n + u;
    const symbol_exprt nodes = at(universe(node), location);
    const symbol_exprt overflow = at(overflow_nodes(node), location);
    const symbol_exprt count = at(universe_size(node), location);
    auto graph = [&](std::size_t i) -> exprt
    {
      return i < n ? index_exprt{nodes, from_integer(i, c_index_type())}
                   : index_exprt{overflow, from_integer(i - n, c_index_type())};
    };
    auto tracked = [&](std::size_t i) -> exprt
    {
      if(i >= n)
        return true_exprt{};
      return binary_relation_exprt{
        from_integer(i, signed_int_type()), ID_lt, count};
    };
    auto root_value = [&](const irep_idt &field)
    {
      return typecast_exprt::conditional_cast(
        member_exprt{object, field, struct_type.get_component(field).type()},
        node_pointer);
    };
    // the successors
    std::vector<symbol_exprt> next;
    for(std::size_t i = 0; i < total; ++i)
    {
      next.push_back(
        ghost_local(function_id, node_pointer, "next", location, dest));
      dest.add(goto_programt::make_assignment(
        next[i],
        if_exprt{
          tracked(i),
          typecast_exprt::conditional_cast(
            member_exprt{dereference_exprt{graph(i)}, link, link_type},
            node_pointer),
          null},
        location));
    }
    // which nodes the roots still reach
    std::vector<symbol_exprt> reach;
    for(std::size_t j = 0; j < total; ++j)
    {
      reach.push_back(
        ghost_local(function_id, bool_typet{}, "reachable", location, dest));
      exprt::operandst from_roots;
      for(const auto &r : roots)
      {
        if(r.second == node)
          from_roots.push_back(equal_exprt{root_value(r.first), graph(j)});
      }
      dest.add(goto_programt::make_assignment(
        reach[j], and_exprt{tracked(j), disjunction(from_roots)}, location));
    }
    for(std::size_t round = 1; round < total; ++round)
    {
      for(std::size_t k = 0; k < total; ++k)
      {
        exprt::operandst from;
        for(std::size_t j = 0; j < total; ++j)
        {
          if(j != k)
            from.push_back(and_exprt{reach[j], equal_exprt{next[j], graph(k)}});
        }
        dest.add(goto_programt::make_assignment(
          reach[k],
          or_exprt{reach[k], and_exprt{tracked(k), disjunction(from)}},
          location));
      }
    }
    // the lists are chains of the mutex's nodes
    for(const auto &r : roots)
    {
      if(r.second != node)
        continue;
      const symbol_exprt x =
        ghost_local(function_id, node_pointer, "node", location, dest);
      const symbol_exprt ok =
        ghost_local(function_id, bool_typet{}, "chain", location, dest);
      dest.add(
        goto_programt::make_assignment(x, root_value(r.first), location));
      dest.add(goto_programt::make_assignment(ok, true_exprt{}, location));
      for(std::size_t step = 0; step < total; ++step)
      {
        exprt::operandst known{equal_exprt{x, null}};
        exprt successor = x;
        for(std::size_t i = total; i > 0; --i)
        {
          known.push_back(
            and_exprt{tracked(i - 1), equal_exprt{x, graph(i - 1)}});
          successor =
            if_exprt{equal_exprt{x, graph(i - 1)}, next[i - 1], successor};
        }
        dest.add(goto_programt::make_assignment(
          ok, and_exprt{ok, disjunction(known)}, location));
        dest.add(goto_programt::make_assignment(
          x, if_exprt{equal_exprt{x, null}, null, successor}, location));
      }
      source_locationt property = location;
      property.set_property_class("thread-modular");
      property.set_comment(
        "the list of " + tag_name(tag) + "." + id2string(r.first) +
        " is a chain of the nodes of its mutex (at most " + std::to_string(n) +
        " of the critical section)");
      dest.add(goto_programt::make_assertion(
        and_exprt{ok, equal_exprt{x, null}}, property));
      dest.add(goto_programt::make_dead(ok, location));
      dest.add(goto_programt::make_dead(x, location));
    }
    // the nodes that stay keep their candidates, and are the mutex's of
    // the past; the others are the thread's
    for(std::size_t j = 0; j < n; ++j)
    {
      assert_node_candidates(node, graph(j), reach[j], location, dest);
      auto skip = dest.add(
        goto_programt::make_incomplete_goto(not_exprt{tracked(j)}, location));
      auto gives = dest.add(
        goto_programt::make_incomplete_goto(not_exprt{reach[j]}, location));
      dest.add(shadow_call(
        goto_model.symbol_table,
        CPROVER_PREFIX "set_field",
        nil_exprt{},
        graph(j),
        from_integer(126, signed_int_type()),
        location));
      auto done_j = dest.add(goto_programt::make_incomplete_goto(location));
      // (at all its bytes, as the mutex's owner is at all of them; 128 +
      // the thread's number, see __CPROVER_thread_modular_own)
      gives->complete_goto(dest.add(shadow_call(
        goto_model.symbol_table,
        CPROVER_PREFIX "set_field",
        nil_exprt{},
        graph(j),
        typecast_exprt{
          plus_exprt{
            from_integer(128, unsigned_long_int_type()),
            at(thread_id(), location)},
          signed_int_type()},
        location)));
      const auto end_j = dest.add(goto_programt::make_skip(location));
      done_j->complete_goto(end_j);
      skip->complete_goto(end_j);
    }
    dest.add(goto_programt::make_assignment(
      count, from_integer(0, signed_int_type()), location));
    for(const auto &x : reach)
      dest.add(goto_programt::make_dead(x, location));
    for(const auto &x : next)
      dest.add(goto_programt::make_dead(x, location));
  }
}

void heap_protectiont::list_publish(
  const irep_idt &function_id,
  const irep_idt &tag,
  const exprt &pointer,
  const source_locationt &location,
  goto_programt &body)
{
  const auto type = types.find(tag);
  if(type == types.end())
    return;
  const struct_typet &struct_type = ns.follow_tag(struct_tag_typet{tag});
  for(const auto &mutex : type->second.mutexes)
  {
    for(const auto &r : list_roots(tag, mutex))
    {
      const struct_tag_typet node_tag{r.second};
      const pointer_typet node_pointer = pointer_type(node_tag);
      const null_pointer_exprt null{node_pointer};
      const irep_idt link = link_field(r.second);
      const typet &link_type =
        ns.follow_tag(node_tag).get_component(link).type();
      const std::size_t n = walk_steps(r.second);
      const symbol_exprt x =
        ghost_local(function_id, node_pointer, "node", location, body);
      body.add(goto_programt::make_assignment(
        x,
        typecast_exprt::conditional_cast(
          member_exprt{
            dereference_exprt{pointer},
            r.first,
            struct_type.get_component(r.first).type()},
          node_pointer),
        location));
      for(std::size_t step = 0; step < n; ++step)
      {
        auto skip = body.add(
          goto_programt::make_incomplete_goto(equal_exprt{x, null}, location));
        assert_node_candidates(r.second, x, true_exprt{}, location, body);
        body.add(shadow_call(
          goto_model.symbol_table,
          CPROVER_PREFIX "set_field",
          nil_exprt{},
          x,
          from_integer(126, signed_int_type()),
          location));
        body.add(goto_programt::make_assignment(
          x,
          typecast_exprt::conditional_cast(
            member_exprt{dereference_exprt{x}, link, link_type}, node_pointer),
          location));
        skip->complete_goto(body.add(goto_programt::make_skip(location)));
      }
      source_locationt property = location;
      property.set_property_class("thread-modular");
      property.set_comment(
        "the list of " + tag_name(tag) + "." + id2string(r.first) +
        " has at most " + std::to_string(n) + " nodes where it is published");
      body.add(goto_programt::make_assertion(equal_exprt{x, null}, property));
      body.add(goto_programt::make_dead(x, location));
    }
  }
}

void heap_protectiont::release_code(
  const irep_idt &function_id,
  const exprt &mutex,
  const source_locationt &location,
  goto_programt &dest)
{
  const auto lock = lock_object(mutex);
  if(!lock.has_value() || list_roots(lock->tag, lock->mutex).empty())
    return;
  const source_locationt ghost = unchecked(location);
  const exprt is_published = published(function_id, *lock, ghost, dest);
  goto_programt release;
  list_release(
    function_id, lock->tag, lock->mutex, lock->object, ghost, release);
  auto skip = dest.add(
    goto_programt::make_incomplete_goto(not_exprt{is_published}, ghost));
  dest.destructive_append(release);
  skip->complete_goto(dest.add(goto_programt::make_skip(ghost)));
}

void heap_protectiont::instrument_handovers(
  const irep_idt &function_id,
  goto_programt &body)
{
  if(list_node_types.empty())
    return;
  const typet void_pointer = pointer_type(empty_typet{});
  for(auto it = body.instructions.begin(); it != body.instructions.end(); ++it)
  {
    if(!it->is_assign())
      continue;
    const exprt &lhs = it->assign_lhs();
    if(lhs.id() != ID_member)
      continue;
    const exprt &object = to_member_expr(lhs).struct_op();
    if(object.type().id() != ID_struct_tag)
      continue;
    const irep_idt &tag = to_struct_tag_type(object.type()).get_identifier();
    const irep_idt &field = to_member_expr(lhs).get_component_name();
    // a root of a list (and its mutex's anchor), or a node's link
    irep_idt node;
    exprt owner_of;
    const auto type = types.find(tag);
    if(type != types.end())
    {
      const auto f = type->second.fields.find(field);
      if(f != type->second.fields.end() && !f->second.mutex.empty())
      {
        for(const auto &r : list_roots(tag, f->second.mutex))
        {
          if(r.first != field)
            continue;
          node = r.second;
          const irep_idt &anchor = anchors.at({tag, f->second.mutex});
          owner_of = typecast_exprt{
            address_of_exprt{member_exprt{
              object,
              anchor,
              ns.follow_tag(struct_tag_typet{tag})
                .get_component(anchor)
                .type()}},
            pointer_type(char_type())};
        }
      }
    }
    if(
      node.empty() && list_node_types.count(tag) != 0 &&
      link_field(tag) == field)
    {
      node = tag;
      owner_of =
        typecast_exprt{address_of_exprt{object}, pointer_type(char_type())};
    }
    if(node.empty())
      continue;
    // (NULL hands over nothing)
    const exprt rhs = simplify_expr(it->assign_rhs(), ns);
    if(rhs.is_constant() && to_constant_expr(rhs).is_null_pointer())
      continue;
    const source_locationt location = unchecked(it->source_location());
    const struct_tag_typet node_tag{node};
    goto_programt handover;
    // (the value, and where it goes, in variables: symex would otherwise
    // repeat their dereferences in each case of the shadow memory's)
    const symbol_exprt handed = ghost_local(
      function_id, it->assign_rhs().type(), "handed", location, handover);
    handover.add(goto_programt::make_assignment(
      handed, it->assign_rhs(), it->source_location()));
    const exprt value =
      typecast_exprt::conditional_cast(handed, pointer_type(node_tag));
    const symbol_exprt holder = ghost_local(
      function_id, pointer_type(char_type()), "holder", location, handover);
    handover.add(goto_programt::make_assignment(holder, owner_of, location));
    // (of an object that the thread owns, into a structure that a mutex
    // owns; the release asserts the candidates of its nodes)
    const symbol_exprt owns =
      ghost_local(function_id, c_bool_type(), "owns", location, handover);
    handover.add(goto_programt::make_function_call(
      code_function_callt{
        owns,
        runtime_function(
          "thread_modular_owns", c_bool_type(), {void_pointer}, location),
        {typecast_exprt{value, void_pointer}}},
      location));
    const symbol_exprt owner =
      ghost_local(function_id, signed_int_type(), "owner", location, handover);
    handover.add(shadow_call(
      goto_model.symbol_table,
      CPROVER_PREFIX "get_field",
      owner,
      holder,
      {},
      location));
    auto skip = handover.add(goto_programt::make_incomplete_goto(
      not_exprt{and_exprt{
        typecast_exprt{owns, bool_typet{}},
        binary_relation_exprt{owner, ID_ge, from_integer(1, signed_int_type())},
        binary_relation_exprt{
          owner, ID_lt, from_integer(126, signed_int_type())}}},
      location));
    handover.add(shadow_call(
      goto_model.symbol_table,
      CPROVER_PREFIX "set_field",
      nil_exprt{},
      value,
      exprt{owner},
      location));
    const symbol_exprt count = at(universe_size(node), location);
    const std::size_t n = list_node_types.at(node) + list_handovers;
    source_locationt bound = location;
    bound.set_property_class("thread-modular");
    bound.set_comment(
      "at most " + std::to_string(list_handovers) +
      " objects handed over to a list's mutex in a critical section");
    handover.add(goto_programt::make_assertion(
      binary_relation_exprt{count, ID_lt, from_integer(n, signed_int_type())},
      bound));
    // (into its slot, of those of the handovers: the universe's stay
    // constant, for symex)
    const symbol_exprt nodes = at(universe(node), location);
    for(std::size_t i = list_node_types.at(node); i < n; ++i)
    {
      const index_exprt slot{nodes, from_integer(i, c_index_type())};
      handover.add(goto_programt::make_assignment(
        slot,
        if_exprt{
          equal_exprt{count, from_integer(i, signed_int_type())}, value, slot},
        location));
    }
    handover.add(goto_programt::make_assignment(
      count, plus_exprt{count, from_integer(1, signed_int_type())}, location));
    skip->complete_goto(handover.add(goto_programt::make_skip(location)));
    handover.add(goto_programt::make_dead(owner, location));
    handover.add(goto_programt::make_dead(owns, location));
    handover.add(goto_programt::make_dead(holder, location));
    // (the program's write, of the value)
    it->assign_rhs_nonconst() = handed;
    const std::size_t inserted = handover.instructions.size();
    body.insert_before_swap(it, handover);
    std::advance(it, inserted);
    it = body.insert_after(it, goto_programt::make_dead(handed, location));
  }
}

void heap_protectiont::instrument_phases(
  const irep_idt &function_id,
  goto_programt &body)
{
  if(std::none_of(
       types.begin(),
       types.end(),
       [](const std::pair<const irep_idt, typeinfot> &t)
       { return !t.second.phases.empty(); }))
  {
    return;
  }
  const typet void_pointer = pointer_type(empty_typet{});
  for(auto it = body.instructions.begin(); it != body.instructions.end(); ++it)
  {
    if(!it->is_assign())
      continue;
    const exprt &lhs = it->assign_lhs();
    if(lhs.id() != ID_member)
      continue;
    const exprt &object = to_member_expr(lhs).struct_op();
    if(object.type().id() != ID_struct_tag || !through_pointer(object))
      continue;
    const irep_idt &tag = to_struct_tag_type(object.type()).get_identifier();
    const irep_idt &flag = to_member_expr(lhs).get_component_name();
    const auto type = types.find(tag);
    if(type == types.end())
      continue;
    std::vector<irep_idt> handed;
    for(const auto &phase : type->second.phases)
    {
      if(phase.second == flag)
        handed.push_back(phase.first);
    }
    if(handed.empty())
      continue;
    const source_locationt location = unchecked(it->source_location());
    const struct_typet &struct_type = ns.follow_tag(struct_tag_typet{tag});
    goto_programt after;
    // (the object, in a variable: symex would otherwise repeat its
    // dereference in each case of the shadow memory's)
    const symbol_exprt q = ghost_local(
      function_id,
      pointer_type(struct_tag_typet{tag}),
      "phase_object",
      location,
      after);
    after.add(
      goto_programt::make_assignment(q, address_of_exprt{object}, location));
    const dereference_exprt self{q};
    for(const auto &name : handed)
    {
      const irep_idt &anchor =
        anchors.at({tag, type->second.fields.at(name).mutex});
      const member_exprt field{
        self, name, struct_type.get_component(name).type()};
      const symbol_exprt owns =
        ghost_local(function_id, c_bool_type(), "owns", location, after);
      after.add(goto_programt::make_function_call(
        code_function_callt{
          owns,
          runtime_function(
            "thread_modular_owns", c_bool_type(), {void_pointer}, location),
          {typecast_exprt{address_of_exprt{field}, void_pointer}}},
        location));
      const symbol_exprt owner =
        ghost_local(function_id, signed_int_type(), "owner", location, after);
      after.add(shadow_call(
        goto_model.symbol_table,
        CPROVER_PREFIX "get_field",
        owner,
        typecast_exprt{
          address_of_exprt{member_exprt{
            self, anchor, struct_type.get_component(anchor).type()}},
          pointer_type(char_type())},
        {},
        location));
      // (of a field that the thread owns, of a published object, to the
      // mutex: 1 + the number of its lock invariant)
      auto skip = after.add(goto_programt::make_incomplete_goto(
        not_exprt{and_exprt{
          typecast_exprt{owns, bool_typet{}},
          phase_condition(tag, flag, q),
          binary_relation_exprt{
            owner, ID_ge, from_integer(1, signed_int_type())},
          binary_relation_exprt{
            owner, ID_lt, from_integer(126, signed_int_type())}}},
        location));
      after.add(shadow_call(
        goto_model.symbol_table,
        CPROVER_PREFIX "set_field",
        nil_exprt{},
        address_of_exprt{field},
        exprt{owner},
        location));
      skip->complete_goto(after.add(goto_programt::make_skip(location)));
      after.add(goto_programt::make_dead(owner, location));
      after.add(goto_programt::make_dead(owns, location));
    }
    after.add(goto_programt::make_dead(q, location));
    const std::size_t inserted = after.instructions.size();
    body.destructive_insert(std::next(it), after);
    std::advance(it, inserted);
  }
}

std::optional<heap_protectiont::lock_objectt>
heap_protectiont::lock_object(const exprt &mutex) const
{
  const exprt &argument = stripped(mutex);
  if(argument.id() != ID_address_of)
    return {};
  const exprt &lvalue = to_address_of_expr(argument).object();
  if(
    lvalue.id() != ID_member ||
    to_member_expr(lvalue).struct_op().type().id() != ID_struct_tag)
  {
    return {};
  }
  const exprt &object = to_member_expr(lvalue).struct_op();
  const irep_idt &tag = to_struct_tag_type(object.type()).get_identifier();
  const irep_idt &name = to_member_expr(lvalue).get_component_name();
  const auto anchor = anchors.find({tag, name});
  if(anchor == anchors.end())
    return {};
  return lock_objectt{object, tag, name, anchor->second};
}

std::optional<heap_protectiont::field_checkt> heap_protectiont::field_check(
  const exprt &address,
  const source_locationt &location)
{
  const exprt &a = stripped(address);
  if(a.id() != ID_address_of)
    return {};
  const exprt &lvalue = to_address_of_expr(a).object();
  if(
    lvalue.id() != ID_member ||
    to_member_expr(lvalue).struct_op().type().id() != ID_struct_tag)
  {
    return {};
  }
  const exprt &object = to_member_expr(lvalue).struct_op();
  const irep_idt &tag = to_struct_tag_type(object.type()).get_identifier();
  const auto type = types.find(tag);
  if(type == types.end())
    return {};
  const auto field =
    type->second.fields.find(to_member_expr(lvalue).get_component_name());
  if(
    field == type->second.fields.end() || field->second.read_only ||
    field->second.mutex.empty())
  {
    return {};
  }
  const irep_idt &mutex = field->second.mutex;
  const auto anchor = anchors.find({tag, mutex});
  if(anchor == anchors.end())
    return {};
  const struct_typet &struct_type = ns.follow_tag(struct_tag_typet{tag});
  (void)location;
  return field_checkt{
    address_of_exprt{
      member_exprt{object, mutex, struct_type.get_component(mutex).type()}},
    address_of_exprt{member_exprt{
      object,
      anchor->second,
      struct_type.get_component(anchor->second).type()}},
    havoc_kind(tag, mutex, anchor->second)};
}

bool heap_protectiont::lock_functions(const exprt &mutex)
{
  return lock_object(mutex).has_value();
}

std::optional<irep_idt> heap_protectiont::protecting_mutex(
  const irep_idt &tag,
  const irep_idt &field,
  bool phases) const
{
  const auto type = types.find(tag);
  if(type == types.end() || (!phases && type->second.phases.count(field) != 0))
  {
    return {};
  }
  const auto protection = type->second.fields.find(field);
  if(
    protection == type->second.fields.end() ||
    protection->second.mutex.empty() ||
    anchors.count({tag, protection->second.mutex}) == 0)
  {
    return {};
  }
  return protection->second.mutex;
}

bool heap_protectiont::has_phase(const irep_idt &tag, const irep_idt &field)
  const
{
  const auto type = types.find(tag);
  return type != types.end() && type->second.phases.count(field) != 0;
}

irep_idt
heap_protectiont::phase_flag(const irep_idt &tag, const irep_idt &field) const
{
  const auto type = types.find(tag);
  if(type == types.end())
    return {};
  const auto phase = type->second.phases.find(field);
  return phase == type->second.phases.end() ? irep_idt{} : phase->second;
}

void heap_protectiont::add_candidate(
  const irep_idt &tag,
  const irep_idt &mutex,
  const std::string &text,
  const std::function<exprt(const exprt &)> &make)
{
  if(anchors.count({tag, mutex}) == 0)
    return;
  const irep_idt id = CPROVER_PREFIX "candidate$heap" +
                      std::to_string(std::hash<std::string>{}(
                        tag_name(tag) + "." + id2string(mutex) + ": " + text));
  if(!goto_model.symbol_table.has_symbol(id))
  {
    symbolt symbol{id, bool_typet{}, ID_C};
    symbol.base_name = id;
    symbol.pretty_name = text;
    symbol.is_static_lifetime = true;
    symbol.is_lvalue = true;
    symbol.value = exprt{ID_nondet};
    goto_model.symbol_table.add(symbol);
  }
  candidates[{tag, mutex}].push_back(
    {text, symbol_exprt{id, bool_typet{}}, make(self_placeholder(tag))});
}

exprt heap_protectiont::published(
  const irep_idt &function_id,
  const lock_objectt &lock,
  const source_locationt &location,
  goto_programt &dest)
{
  const struct_typet &struct_type = ns.follow_tag(struct_tag_typet{lock.tag});
  const member_exprt anchor{
    lock.object, lock.anchor, struct_type.get_component(lock.anchor).type()};
  const symbolt &owner = get_fresh_aux_symbol(
    signed_int_type(),
    id2string(function_id),
    "owner",
    location,
    ID_C,
    goto_model.symbol_table);
  const symbol_exprt owner_expr = at(owner.symbol_expr(), location);
  const source_locationt ghost = unchecked(location);
  dest.add(goto_programt::make_decl(owner_expr, ghost));
  dest.add(shadow_call(
    goto_model.symbol_table,
    CPROVER_PREFIX "get_field",
    owner_expr,
    typecast_exprt{address_of_exprt{anchor}, pointer_type(char_type())},
    {},
    ghost));
  // (1 + the number of a lock invariant: not the thread's, not read-only)
  return and_exprt{
    binary_relation_exprt{
      owner_expr, ID_ge, from_integer(1, signed_int_type())},
    binary_relation_exprt{
      owner_expr, ID_lt, from_integer(127, signed_int_type())}};
}

void heap_protectiont::havoc_code(
  const irep_idt &function_id,
  const exprt &mutex,
  const source_locationt &location,
  goto_programt &dest)
{
  const auto lock = lock_object(mutex);
  if(!lock.has_value())
    return;
  const source_locationt ghost = unchecked(location);
  const exprt is_published = published(function_id, *lock, ghost, dest);
  const struct_typet &struct_type = ns.follow_tag(struct_tag_typet{lock->tag});
  auto skip = dest.add(
    goto_programt::make_incomplete_goto(not_exprt{is_published}, ghost));
  // (in a function that only main runs, see havoc_function)
  const irep_idt havoc = havoc_function(
    lock->tag, lock->mutex, lock->anchor, threads.count(function_id) == 0);
  dest.add(goto_programt::make_function_call(
    code_function_callt{
      at(
        symbol_exprt{havoc, goto_model.symbol_table.lookup_ref(havoc).type},
        ghost),
      {typecast_exprt{
        address_of_exprt{member_exprt{
          lock->object,
          lock->anchor,
          struct_type.get_component(lock->anchor).type()}},
        pointer_type(empty_typet{})}}},
    ghost));
  skip->complete_goto(dest.add(goto_programt::make_skip(ghost)));
}

std::optional<exprt> heap_protectiont::invariant_code(
  const irep_idt &function_id,
  const exprt &mutex,
  const source_locationt &location,
  goto_programt &dest)
{
  const auto lock = lock_object(mutex);
  if(!lock.has_value())
    return {};
  const source_locationt ghost = unchecked(location);
  const symbolt &holds = get_fresh_aux_symbol(
    c_bool_type(),
    id2string(function_id),
    "invariant_holds",
    ghost,
    ID_C,
    goto_model.symbol_table);
  const symbol_exprt holds_expr = at(holds.symbol_expr(), ghost);
  dest.add(goto_programt::make_decl(holds_expr, ghost));
  dest.add(goto_programt::make_assignment(
    holds_expr, from_integer(1, c_bool_type()), ghost));
  const exprt is_published = published(function_id, *lock, ghost, dest);
  const struct_typet &struct_type = ns.follow_tag(struct_tag_typet{lock->tag});
  auto skip = dest.add(
    goto_programt::make_incomplete_goto(not_exprt{is_published}, ghost));
  dest.add(goto_programt::make_assignment(
    at(symbol_exprt{object_variable, pointer_type(empty_typet{})}, ghost),
    typecast_exprt{
      address_of_exprt{member_exprt{
        lock->object,
        lock->anchor,
        struct_type.get_component(lock->anchor).type()}},
      pointer_type(empty_typet{})},
    ghost));
  const irep_idt invariant =
    invariant_function(lock->tag, lock->mutex, lock->anchor);
  dest.add(goto_programt::make_function_call(
    code_function_callt{
      holds_expr,
      at(
        symbol_exprt{
          invariant, goto_model.symbol_table.lookup_ref(invariant).type},
        ghost),
      {}},
    ghost));
  skip->complete_goto(dest.add(goto_programt::make_skip(ghost)));
  return typecast_exprt{holds_expr, bool_typet{}};
}

goto_programt heap_protectiont::publish(
  const irep_idt &function_id,
  const exprt &argument,
  const irep_idt &start,
  const source_locationt &location)
{
  goto_programt result;
  if(types.empty())
    return result;
  const typet void_pointer = pointer_type(empty_typet{});
  auto call = [&](const irep_idt &tag, const exprt &pointer)
  {
    const irep_idt f = publish_function(tag);
    if(f.empty())
      return;
    result.add(goto_programt::make_function_call(
      code_function_callt{
        at(
          symbol_exprt{f, goto_model.symbol_table.lookup_ref(f).type},
          location),
        {typecast_exprt::conditional_cast(pointer, void_pointer)}},
      location));
  };
  const irep_idt tag = pointee_tag(argument, start);
  if(!tag.empty())
    call(tag, argument);
  // (and the objects that global pointers point to)
  for(const auto &entry : goto_model.symbol_table.symbols)
  {
    const symbolt &symbol = entry.second;
    if(
      !symbol.is_static_lifetime || symbol.is_type || symbol.is_macro ||
      symbol.is_thread_local ||
      has_prefix(id2string(symbol.name), CPROVER_PREFIX) ||
      symbol.type.id() != ID_pointer ||
      to_pointer_type(symbol.type).base_type().id() != ID_struct_tag)
    {
      continue;
    }
    call(
      to_struct_tag_type(to_pointer_type(symbol.type).base_type())
        .get_identifier(),
      at(symbol.symbol_expr(), location));
  }
  (void)function_id;
  return result;
}
