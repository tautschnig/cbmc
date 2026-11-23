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
  else if(write)
  {
    for(const auto &m : mutexes)
      locked_writes.emplace(tag, field, m);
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
  for(const auto &instruction : body.instructions)
  {
    const auto found = held_at.find(instruction.location_number);
    // (unreachable)
    if(found == held_at.end())
      continue;
    const std::set<exprt> &held = found->second;
    if(instruction.is_assign())
    {
      visit_lvalue(instruction.assign_lhs(), true, held);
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
  const auto &functions = goto_model.goto_functions.function_map;
  const auto entries = entry_mutexes();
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
  find_anchors();
  add_candidates();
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
      const auto field = type.second.fields.find(component.get_name());
      if(field != type.second.fields.end() && !field->second.mutex.empty())
        anchors.emplace(
          std::make_pair(type.first, field->second.mutex),
          component.get_name());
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
  if(anchor == anchors.end() || candidates.count({tag, name}) == 0)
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
  dest.add(goto_programt::make_dead(owns_expr, location));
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
  goto_programt &body)
{
  if(!goto_model.symbol_table.has_symbol(object_variable))
  {
    symbolt symbol{object_variable, pointer_type(empty_typet{}), ID_C};
    symbol.base_name = object_variable;
    symbol.pretty_name = object_variable;
    symbol.is_static_lifetime = true;
    symbol.is_lvalue = true;
    symbol.value = null_pointer_exprt{pointer_type(empty_typet{})};
    goto_model.symbol_table.add(symbol);
  }
  const symbol_exprt object =
    at(symbol_exprt{object_variable, pointer_type(empty_typet{})}, location);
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
        from_integer(offset.value_or(0), signed_size_type())},
      p.type},
    location));
  return p_expr;
}

irep_idt heap_protectiont::invariant_function(
  const irep_idt &tag,
  const irep_idt &mutex,
  const irep_idt &anchor)
{
  const irep_idt id = CPROVER_PREFIX "thread_modular_invariant$" +
                      tag_name(tag) + "." + id2string(mutex);
  if(goto_model.symbol_table.has_symbol(id))
    return id;
  new_function(id, c_bool_type(), false);
  goto_programt &body = goto_model.goto_functions.function_map[id].body;
  const source_locationt location = generated_location(ns, tag, id);
  const symbol_exprt p = object_pointer(id, tag, anchor, location, body);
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
  body.add(goto_programt::make_set_return_value(
    typecast_exprt{conjunction(conjuncts), c_bool_type()}, location));
  body.add(goto_programt::make_dead(p, location));
  body.add(goto_programt::make_end_function(location));
  body.update();
  return id;
}

irep_idt heap_protectiont::havoc_function(
  const irep_idt &tag,
  const irep_idt &mutex,
  const irep_idt &anchor)
{
  const irep_idt id = CPROVER_PREFIX "thread_modular_havoc$" + tag_name(tag) +
                      "." + id2string(mutex);
  if(goto_model.symbol_table.has_symbol(id))
    return id;
  new_function(id, empty_typet{}, false);
  goto_programt &body = goto_model.goto_functions.function_map[id].body;
  const source_locationt location = generated_location(ns, tag, id);
  const struct_typet &struct_type = ns.follow_tag(struct_tag_typet{tag});
  const symbol_exprt p_expr = object_pointer(id, tag, anchor, location, body);
  const dereference_exprt self{p_expr};
  for(const auto &field : protected_fields(tag, mutex))
  {
    const auto &component = struct_type.get_component(field);
    const member_exprt lvalue{self, field, component.type()};
    body.add(goto_programt::make_assignment(
      lvalue, side_effect_expr_nondett{component.type(), location}, location));
  }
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
    skip->complete_goto(body.add(goto_programt::make_skip(location)));
  }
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
      if(inner != tag && !reaches(inner, tag) && types.count(inner) != 0)
        pointed.emplace_back(component.get_name(), inner);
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
    if(type->second.fields.count(component.get_name()) != 0)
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
    const code_typet havoc_type{{}, empty_typet{}};
    std::map<irep_idt, symbol_exprt> &owners = owners_by_mutex;
    for(const auto &a : own_anchors)
    {
      const irep_idt &mutex = a.first;
      const member_exprt anchor = field_of(a.second);
      const auto size = size_of_expr(anchor.type(), ns);
      // (the candidates hold where the object is published)
      assert_candidates(tag, mutex, p, nil_exprt{}, location, body);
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
            "lock_invariant_havoc",
            empty_typet{},
            {void_pointer, pointer_type(havoc_type)},
            location),
          {typecast_exprt{address_of_exprt{anchor}, void_pointer},
           address_of_exprt{at(
             symbol_exprt{havoc_function(tag, mutex, a.second), havoc_type},
             location)}}},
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
      }
      body.add(shadow_call(
        goto_model.symbol_table,
        CPROVER_PREFIX "set_field",
        nil_exprt{},
        address_of_exprt{field_of(name)},
        value,
        location));
    }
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
