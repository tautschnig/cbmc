/*******************************************************************\

Module: Lock invariants and thread-modular verification of programs
        with POSIX threads

Author: Kiro

\*******************************************************************/

/// \file
/// Lock invariants and thread-modular verification of programs with POSIX
/// threads (see thread_modular.h).

#include "thread_modular.h"

#include <util/arith_tools.h>
#include <util/c_types.h>
#include <util/cprover_prefix.h>
#include <util/expr_initializer.h>
#include <util/fresh_symbol.h>
#include <util/message.h>
#include <util/pointer_expr.h>
#include <util/prefix.h>
#include <util/std_code.h>

#include <goto-programs/goto_model.h>

#include <map>
#include <set>

namespace
{
/// The function a call calls directly, or empty.
irep_idt called_function(const goto_programt::instructiont &instruction)
{
  if(!instruction.is_function_call())
    return {};
  const exprt &function = instruction.call_function();
  if(function.id() != ID_symbol)
    return {};
  return to_symbol_expr(function).identifier();
}

bool is_program_function(const irep_idt &id)
{
  return !has_prefix(id2string(id), CPROVER_PREFIX);
}

/// The function that \p start (an argument of pthread_create) is, or
/// empty if it is not a constant.
irep_idt start_routine(const exprt &start)
{
  const exprt *e = &start;
  while(e->id() == ID_typecast)
    e = &to_typecast_expr(*e).op();
  if(e->id() == ID_address_of)
    e = &to_address_of_expr(*e).object();
  if(e->id() == ID_symbol && e->type().id() == ID_code)
    return to_symbol_expr(*e).identifier();
  return {};
}

/// An access of a global variable.
struct accesst
{
  irep_idt variable;
  bool write;
};

class thread_modulart
{
public:
  thread_modulart(goto_modelt &goto_model, message_handlert &message_handler)
    : goto_model(goto_model), ns(goto_model.symbol_table), log(message_handler)
  {
  }

  void operator()(bool modular);

private:
  goto_modelt &goto_model;
  const namespacet ns;
  messaget log;

  /// The functions whose address the program takes.
  std::set<irep_idt> address_taken;
  /// The functions that threads may run (from their start routines).
  std::set<irep_idt> thread_functions;
  /// The global variables that threads write, and those they read.
  std::set<irep_idt> thread_writes, thread_reads;
  /// Whether threads write through pointers (which is not checked).
  bool writes_through_pointers = false;

  bool is_global(const irep_idt &id) const;
  void collect_reads(const exprt &expr, std::vector<accesst> &dest) const;
  void collect_lvalue(
    const exprt &lvalue,
    bool write,
    std::vector<accesst> &dest,
    bool &through_pointer) const;
  std::vector<accesst> accesses(
    const goto_programt::instructiont &instruction,
    bool &through_pointer) const;
  void find_thread_functions();
  void find_thread_accesses();

  symbol_exprt runtime_function(
    const std::string &name,
    const typet &return_type,
    const code_typet::parameterst &parameters,
    const source_locationt &location);
  void
  hook_locks(const irep_idt &function_id, goto_programt &body, bool modular);
  void fork_threads(goto_programt &body);
  void check_accesses(const irep_idt &function_id, goto_programt &body);
};

bool thread_modulart::is_global(const irep_idt &id) const
{
  const symbolt *symbol = goto_model.symbol_table.lookup(id);
  return symbol != nullptr && symbol->is_static_lifetime &&
         !symbol->is_thread_local && !symbol->is_type && !symbol->is_macro &&
         symbol->type.id() != ID_code &&
         !has_prefix(id2string(id), CPROVER_PREFIX);
}

/// The global variables that \p expr reads (not those whose address it
/// takes).
void thread_modulart::collect_reads(
  const exprt &expr,
  std::vector<accesst> &dest) const
{
  if(expr.id() == ID_symbol)
  {
    const irep_idt &id = to_symbol_expr(expr).identifier();
    if(is_global(id))
      dest.push_back({id, false});
    return;
  }
  if(expr.id() == ID_address_of)
  {
    bool through_pointer = false;
    std::vector<accesst> ignored;
    collect_lvalue(
      to_address_of_expr(expr).object(), false, ignored, through_pointer);
    // (the reads within the lvalue, such as of indices, are reads)
    for(const auto &access : ignored)
    {
      if(access.write)
        dest.push_back({access.variable, false});
    }
    return;
  }
  for(const auto &op : expr.operands())
    collect_reads(op, dest);
}

/// The accesses of the lvalue \p lvalue: of its root variable (a write if
/// \p write; none if it is under a dereference, which sets
/// \p through_pointer, or within an address-of, for which the reads
/// within it are reported as writes so that the caller can tell them),
/// and the reads of its indices and pointers.
void thread_modulart::collect_lvalue(
  const exprt &lvalue,
  bool write,
  std::vector<accesst> &dest,
  bool &through_pointer) const
{
  if(lvalue.id() == ID_symbol)
  {
    const irep_idt &id = to_symbol_expr(lvalue).identifier();
    if(write && is_global(id))
      dest.push_back({id, true});
    return;
  }
  if(lvalue.id() == ID_member)
  {
    collect_lvalue(
      to_member_expr(lvalue).struct_op(), write, dest, through_pointer);
    return;
  }
  if(lvalue.id() == ID_index)
  {
    const index_exprt &index = to_index_expr(lvalue);
    std::vector<accesst> reads;
    collect_reads(index.index(), reads);
    for(const auto &read : reads)
      dest.push_back({read.variable, !write});
    collect_lvalue(index.array(), write, dest, through_pointer);
    return;
  }
  if(lvalue.id() == ID_typecast)
  {
    collect_lvalue(to_typecast_expr(lvalue).op(), write, dest, through_pointer);
    return;
  }
  if(lvalue.id() == ID_dereference)
  {
    through_pointer = true;
    std::vector<accesst> reads;
    collect_reads(to_dereference_expr(lvalue).pointer(), reads);
    for(const auto &read : reads)
      dest.push_back({read.variable, !write});
    return;
  }
  // other lvalues (such as string constants): their reads
  std::vector<accesst> reads;
  collect_reads(lvalue, reads);
  for(const auto &read : reads)
    dest.push_back({read.variable, !write});
}

std::vector<accesst> thread_modulart::accesses(
  const goto_programt::instructiont &instruction,
  bool &through_pointer) const
{
  std::vector<accesst> result;
  auto lhs = [&](const exprt &lvalue)
  {
    std::vector<accesst> found;
    collect_lvalue(lvalue, true, found, through_pointer);
    for(auto &access : found)
      result.push_back(access);
  };
  if(instruction.is_assign())
  {
    lhs(instruction.assign_lhs());
    collect_reads(instruction.assign_rhs(), result);
  }
  else if(instruction.is_function_call())
  {
    if(instruction.call_lhs().is_not_nil())
      lhs(instruction.call_lhs());
    if(instruction.call_function().id() != ID_symbol)
      collect_reads(instruction.call_function(), result);
    // A function without a body (of the library, such as memset) may
    // write the variables whose addresses it gets; the program's
    // functions write through pointers (see writes_through_pointers).
    const irep_idt callee = called_function(instruction);
    const auto f = goto_model.goto_functions.function_map.find(callee);
    const bool library = !callee.empty() && is_program_function(callee) &&
                         (f == goto_model.goto_functions.function_map.end() ||
                          !f->second.body_available()) &&
                         !has_prefix(id2string(callee), "pthread_");
    for(const auto &arg : instruction.call_arguments())
    {
      collect_reads(arg, result);
      if(!library)
        continue;
      const exprt *e = &arg;
      while(e->id() == ID_typecast)
        e = &to_typecast_expr(*e).op();
      if(e->id() == ID_address_of)
      {
        std::vector<accesst> found;
        bool ignored = false;
        collect_lvalue(to_address_of_expr(*e).object(), true, found, ignored);
        for(const auto &access : found)
        {
          if(access.write)
            result.push_back(access);
        }
      }
    }
  }
  else if(instruction.is_set_return_value())
    collect_reads(instruction.return_value(), result);
  else if(
    instruction.is_goto() || instruction.is_assume() || instruction.is_assert())
  {
    collect_reads(instruction.condition(), result);
  }
  return result;
}

void thread_modulart::find_thread_functions()
{
  std::vector<irep_idt> work;
  bool indirect = false;
  for(const auto &f : goto_model.goto_functions.function_map)
  {
    for(const auto &instruction : f.second.body.instructions)
    {
      for(const auto &op : instruction.code().operands())
      {
        op.visit_pre(
          [this](const exprt &e)
          {
            if(e.id() == ID_address_of)
            {
              const exprt &object = to_address_of_expr(e).object();
              if(object.id() == ID_symbol && object.type().id() == ID_code)
                address_taken.insert(to_symbol_expr(object).identifier());
            }
          });
      }
      if(called_function(instruction) != "pthread_create")
        continue;
      const auto &args = instruction.call_arguments();
      if(args.size() != 4)
        continue;
      const irep_idt start = start_routine(args[2]);
      if(start.empty())
        indirect = true;
      else
        work.push_back(start);
    }
  }
  auto add_indirect = [&]()
  {
    for(const auto &id : address_taken)
      work.push_back(id);
  };
  if(indirect)
    add_indirect();
  bool added_indirect = indirect;
  while(!work.empty())
  {
    const irep_idt id = work.back();
    work.pop_back();
    if(!thread_functions.insert(id).second)
      continue;
    const auto f = goto_model.goto_functions.function_map.find(id);
    if(f == goto_model.goto_functions.function_map.end())
      continue;
    for(const auto &instruction : f->second.body.instructions)
    {
      if(!instruction.is_function_call())
        continue;
      const irep_idt callee = called_function(instruction);
      if(!callee.empty())
        work.push_back(callee);
      else if(!added_indirect)
      {
        added_indirect = true;
        add_indirect();
      }
    }
  }
}

void thread_modulart::find_thread_accesses()
{
  for(const auto &id : thread_functions)
  {
    const auto f = goto_model.goto_functions.function_map.find(id);
    if(f == goto_model.goto_functions.function_map.end())
      continue;
    for(const auto &instruction : f->second.body.instructions)
    {
      bool through_pointer = false;
      for(const auto &access : accesses(instruction, through_pointer))
      {
        if(access.write)
          thread_writes.insert(access.variable);
        else
          thread_reads.insert(access.variable);
      }
      writes_through_pointers |= through_pointer;
    }
  }
}

/// The symbol of the library function \p name (of
/// library/thread_modular.c), declared if need be (link_to_library adds
/// its body).
symbol_exprt thread_modulart::runtime_function(
  const std::string &name,
  const typet &return_type,
  const code_typet::parameterst &parameters,
  const source_locationt &location)
{
  const irep_idt id = CPROVER_PREFIX + name;
  const code_typet type{parameters, return_type};
  if(!goto_model.symbol_table.has_symbol(id))
  {
    symbolt symbol{id, type, ID_C};
    symbol.base_name = id;
    symbol.pretty_name = id;
    goto_model.symbol_table.add(symbol);
  }
  symbol_exprt result{id, type};
  result.add_source_location() = location;
  return result;
}

void thread_modulart::hook_locks(
  const irep_idt &function_id,
  goto_programt &body,
  bool modular)
{
  const typet void_pointer = pointer_type(empty_typet{});
  for(auto it = body.instructions.begin(); it != body.instructions.end(); ++it)
  {
    const irep_idt callee = called_function(*it);
    if(
      (callee != "pthread_mutex_lock" && callee != "pthread_mutex_unlock") ||
      it->call_arguments().size() != 1)
    {
      continue;
    }
    const source_locationt location = it->source_location();
    const exprt mutex =
      typecast_exprt::conditional_cast(it->call_arguments()[0], void_pointer);
    if(callee == "pthread_mutex_lock")
    {
      // after it: the invariants hold
      const symbol_exprt acquired = runtime_function(
        "lock_acquired",
        empty_typet{},
        {code_typet::parametert{void_pointer},
         code_typet::parametert{c_bool_type()}},
        location);
      it = body.insert_after(
        it,
        goto_programt::make_function_call(
          code_function_callt{
            acquired, {mutex, from_integer(modular ? 1 : 0, c_bool_type())}},
          location));
      continue;
    }
    // before pthread_mutex_unlock: the invariants hold (asserted here, at
    // the program's call)
    const symbol_exprt check = runtime_function(
      "lock_release_check",
      c_bool_type(),
      {code_typet::parametert{void_pointer}},
      location);
    const symbolt &holds = get_fresh_aux_symbol(
      c_bool_type(),
      id2string(function_id),
      "lock_invariant_holds",
      location,
      ID_C,
      goto_model.symbol_table);
    goto_programt before;
    before.add(goto_programt::make_decl(holds.symbol_expr(), location));
    before.add(goto_programt::make_function_call(
      code_function_callt{holds.symbol_expr(), check, {mutex}}, location));
    source_locationt property = location;
    property.set_property_class("lock-invariant");
    property.set_comment("the lock invariant holds at pthread_mutex_unlock");
    before.add(goto_programt::make_assertion(
      typecast_exprt{holds.symbol_expr(), bool_typet{}}, property));
    before.add(goto_programt::make_dead(holds.symbol_expr(), location));
    const std::size_t n = before.instructions.size();
    body.insert_before_swap(it, before);
    std::advance(it, n);
  }
}

void thread_modulart::fork_threads(goto_programt &body)
{
  const typet void_pointer = pointer_type(empty_typet{});
  for(auto it = body.instructions.begin(); it != body.instructions.end(); ++it)
  {
    const irep_idt callee = called_function(*it);
    const source_locationt location = it->source_location();
    if(callee == "pthread_join" && it->call_arguments().size() == 2)
    {
      if(!it->call_arguments()[1].is_zero())
      {
        log.warning() << location
                      << ": --thread-modular: the value that pthread_join "
                         "gives back is arbitrary"
                      << messaget::eom;
      }
      // the variables that threads write get arbitrary values (those
      // that lock invariants protect satisfy them, see
      // __CPROVER_thread_modular_join)
      goto_programt before;
      for(const auto &id : thread_writes)
      {
        const symbolt &symbol = ns.lookup(id);
        if(symbol.type.get_bool(ID_C_constant))
          continue;
        before.add(goto_programt::make_assignment(
          symbol.symbol_expr(),
          side_effect_expr_nondett{symbol.type, location},
          location));
      }
      if(it->call_arguments()[1].is_not_nil())
      {
        // *value_ptr, if value_ptr is not null: arbitrary
        const exprt &value_ptr = it->call_arguments()[1];
        if(value_ptr.type().id() == ID_pointer && !value_ptr.is_zero())
        {
          const typet &target = to_pointer_type(value_ptr.type()).base_type();
          goto_programt havoc;
          auto skip = havoc.add(goto_programt::make_skip(location));
          before.add(goto_programt::make_goto(
            skip,
            equal_exprt{
              value_ptr, null_pointer_exprt{to_pointer_type(value_ptr.type())}},
            location));
          before.add(goto_programt::make_assignment(
            dereference_exprt{value_ptr},
            side_effect_expr_nondett{target, location},
            location));
          before.destructive_append(havoc);
        }
      }
      const symbol_exprt join = runtime_function(
        "thread_modular_join", signed_int_type(), {}, location);
      it->call_function() = join;
      it->call_arguments().clear();
      const std::size_t n = before.instructions.size();
      body.insert_before_swap(it, before);
      std::advance(it, n);
      continue;
    }
    if(callee != "pthread_create" || it->call_arguments().size() != 4)
      continue;
    const exprt::operandst args = it->call_arguments();
    // the thread, in a branch of its own:
    //   if(nondet) { fork(); <thread-locals>; start(arg); assume(false); }
    goto_programt thread;
    thread.add(goto_programt::make_incomplete_goto(
      not_exprt{side_effect_expr_nondett{bool_typet{}, location}}, location));
    thread.add(goto_programt::make_function_call(
      code_function_callt{
        runtime_function("thread_modular_fork", empty_typet{}, {}, location),
        {}},
      location));
    for(const auto &entry : goto_model.symbol_table.symbols)
    {
      const symbolt &symbol = entry.second;
      if(
        !symbol.is_thread_local || !symbol.is_static_lifetime ||
        symbol.is_type || symbol.type.id() == ID_code ||
        has_prefix(id2string(symbol.name), CPROVER_PREFIX) ||
        symbol.type.get_bool(ID_C_constant))
      {
        continue;
      }
      exprt value = symbol.value;
      if(value.is_nil())
      {
        const auto zero = zero_initializer(symbol.type, location, ns);
        if(!zero.has_value())
          continue;
        value = *zero;
      }
      thread.add(
        goto_programt::make_assignment(symbol.symbol_expr(), value, location));
    }
    const irep_idt start = start_routine(args[2]);
    const code_typet start_type{
      {code_typet::parametert{void_pointer}}, void_pointer};
    exprt function;
    if(!start.empty())
    {
      function = ns.lookup(start).symbol_expr();
      function.add_source_location() = location;
    }
    else
    {
      function = dereference_exprt{
        typecast_exprt::conditional_cast(args[2], pointer_type(start_type))};
    }
    const code_typet &function_type = to_code_type(function.type());
    exprt::operandst start_args;
    if(function_type.parameters().size() == 1)
    {
      start_args.push_back(typecast_exprt::conditional_cast(
        args[3], function_type.parameters()[0].type()));
    }
    thread.add(goto_programt::make_function_call(
      code_function_callt{function, start_args}, location));
    thread.add(goto_programt::make_assumption(false_exprt{}, location));
    // the creating thread
    const symbol_exprt create = runtime_function(
      "thread_modular_create",
      signed_int_type(),
      {code_typet::parametert{void_pointer}},
      location);
    it->call_function() = create;
    it->call_arguments() = {
      typecast_exprt::conditional_cast(args[0], void_pointer)};
    const std::size_t n = thread.instructions.size();
    body.insert_before_swap(it, thread);
    // (it is the branch now)
    auto parent = std::next(it, n);
    it->complete_goto(parent);
    it = parent;
  }
}

void thread_modulart::check_accesses(
  const irep_idt &function_id,
  goto_programt &body)
{
  const typet void_pointer = pointer_type(empty_typet{});
  int atomic = 0;
  for(auto it = body.instructions.begin(); it != body.instructions.end(); ++it)
  {
    if(it->is_atomic_begin())
      ++atomic;
    else if(it->is_atomic_end())
      --atomic;
    if(atomic > 0)
      continue;
    bool through_pointer = false;
    std::vector<accesst> found = accesses(*it, through_pointer);
    // per variable: whether it is written
    std::map<irep_idt, bool> checked;
    for(const auto &access : found)
    {
      const bool shared =
        thread_writes.count(access.variable) != 0 ||
        (access.write && thread_reads.count(access.variable) != 0);
      if(shared)
        checked[access.variable] |= access.write;
    }
    if(checked.empty())
      continue;
    const symbol_exprt check = runtime_function(
      "thread_modular_check",
      c_bool_type(),
      {code_typet::parametert{void_pointer},
       code_typet::parametert{c_bool_type()}},
      it->source_location());
    goto_programt before;
    for(const auto &entry : checked)
    {
      const symbolt &symbol = ns.lookup(entry.first);
      symbol_exprt variable = symbol.symbol_expr();
      variable.add_source_location() = it->source_location();
      const symbolt &allowed = get_fresh_aux_symbol(
        c_bool_type(),
        id2string(function_id),
        "access_allowed",
        it->source_location(),
        ID_C,
        goto_model.symbol_table);
      before.add(
        goto_programt::make_decl(allowed.symbol_expr(), it->source_location()));
      before.add(goto_programt::make_function_call(
        code_function_callt{
          allowed.symbol_expr(),
          check,
          {typecast_exprt{address_of_exprt{variable}, void_pointer},
           from_integer(entry.second ? 1 : 0, c_bool_type())}},
        it->source_location()));
      source_locationt property = it->source_location();
      property.set_property_class("thread-modular");
      property.set_comment(
        std::string{entry.second ? "write" : "read"} + " of " +
        id2string(symbol.base_name) +
        ": a lock invariant protects it, whose mutex the thread holds (or "
        "whose invariant reads it), while other threads may run");
      before.add(goto_programt::make_assertion(
        typecast_exprt{allowed.symbol_expr(), bool_typet{}}, property));
      before.add(
        goto_programt::make_dead(allowed.symbol_expr(), it->source_location()));
    }
    const std::size_t n = before.instructions.size();
    body.insert_before_swap(it, before);
    std::advance(it, n);
  }
}

void thread_modulart::operator()(bool modular)
{
  bool invariants = false;
  for(const auto &f : goto_model.goto_functions.function_map)
  {
    for(const auto &instruction : f.second.body.instructions)
    {
      if(called_function(instruction) == CPROVER_PREFIX "lock_invariant")
        invariants = true;
    }
  }
  if(!invariants && !modular)
    return;
  if(modular)
  {
    find_thread_functions();
    find_thread_accesses();
    if(writes_through_pointers)
    {
      log.warning() << "--thread-modular: the threads write through "
                       "pointers, which is not checked: only the accesses of "
                       "global variables are"
                    << messaget::eom;
    }
  }
  for(auto &f : goto_model.goto_functions.function_map)
  {
    if(!is_program_function(f.first) || !f.second.body_available())
      continue;
    goto_programt &body = f.second.body;
    if(modular)
      check_accesses(f.first, body);
    if(invariants || modular)
      hook_locks(f.first, body, modular);
    if(modular)
      fork_threads(body);
    body.update();
  }
}
} // namespace

void thread_modular(
  goto_modelt &goto_model,
  bool modular,
  message_handlert &message_handler)
{
  thread_modulart{goto_model, message_handler}(modular);
}
