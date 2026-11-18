/*******************************************************************\

Module: Go front-end: ownership

Author: Kiro

\*******************************************************************/

/// \file
/// Ownership (see go_ownership.h and the comments of rt.go): before each
/// instruction of the program that accesses memory that other goroutines
/// may access (package variables, locals whose address is taken, and
/// anything through a pointer), rt.CheckAccess(&x) checks the owner of the
/// object of each such access x, in the ghost array go::$owners (indexed
/// by object: goto-symex's shadow memory has fields of at most 8 bits, too
/// few for an owner). As for the data-race check with shadow memory that
/// this front-end had before (go-data-races.md, sections 1 to 15), every
/// access becomes a read of ghost memory, which is slow.

#include "go_ownership.h"

#include <util/pointer_expr.h>
#include <util/std_code.h>
#include <util/std_expr.h>

#include <goto-programs/goto_model.h>

#include "go_types.h"

#include <unordered_set>
#include <vector>

/// The local variables whose address is taken.
static std::unordered_set<irep_idt> address_taken;

static void find_address_taken(const exprt &expr)
{
  expr.visit_pre(
    [](const exprt &e)
    {
      if(e.id() != ID_address_of)
        return;
      const exprt *object = &to_address_of_expr(e).object();
      while(object->id() == ID_member || object->id() == ID_index)
        object = &object->operands().front();
      if(object->id() == ID_symbol)
        address_taken.insert(to_symbol_expr(*object).get_identifier());
    });
}

/// Whether \p symbol may be accessed by more than one goroutine.
static bool is_shared_symbol(const namespacet &ns, const symbol_exprt &symbol)
{
  const irep_idt &id = symbol.get_identifier();
  const std::string name = id2string(id);
  if(
    name.rfind("go::$", 0) == 0 || name.rfind("__CPROVER", 0) == 0 ||
    name.rfind("go::cprover/", 0) == 0)
  {
    return false;
  }
  const symbolt *s;
  if(ns.lookup(id, s))
    return false;
  if(s->is_type || s->type.id() == ID_code)
    return false;
  if(address_taken.count(id) != 0)
    return true;
  return s->is_static_lifetime && !s->is_thread_local;
}

/// Whether \p expr is an lvalue in memory that other goroutines may
/// access.
static bool is_shared_lvalue(const namespacet &ns, const exprt &expr)
{
  if(expr.id() == ID_dereference)
    return true;
  if(expr.id() == ID_symbol)
    return is_shared_symbol(ns, to_symbol_expr(expr));
  if(expr.id() == ID_member)
    return is_shared_lvalue(ns, to_member_expr(expr).compound());
  if(expr.id() == ID_index)
    return is_shared_lvalue(ns, to_index_expr(expr).array());
  return false;
}

static void
collect(const namespacet &ns, const exprt &expr, std::vector<exprt> &dest);

/// The reads that evaluating the lvalue \p lvalue makes (of pointers and
/// indices), not of lvalue itself.
static void reads_within_lvalue(
  const namespacet &ns,
  const exprt &lvalue,
  std::vector<exprt> &dest)
{
  if(lvalue.id() == ID_member)
    reads_within_lvalue(ns, to_member_expr(lvalue).compound(), dest);
  else if(lvalue.id() == ID_index)
  {
    reads_within_lvalue(ns, to_index_expr(lvalue).array(), dest);
    collect(ns, to_index_expr(lvalue).index(), dest);
  }
  else if(lvalue.id() == ID_dereference)
    collect(ns, to_dereference_expr(lvalue).pointer(), dest);
  else if(lvalue.id() != ID_symbol)
  {
    for(const auto &op : lvalue.operands())
      collect(ns, op, dest);
  }
}

/// The objects that evaluating \p expr accesses and that other goroutines
/// may access.
static void
collect(const namespacet &ns, const exprt &expr, std::vector<exprt> &dest)
{
  if(expr.id() == ID_address_of)
  {
    reads_within_lvalue(ns, to_address_of_expr(expr).object(), dest);
    return;
  }
  const bool lvalue = expr.id() == ID_symbol || expr.id() == ID_member ||
                      expr.id() == ID_index || expr.id() == ID_dereference;
  if(lvalue)
  {
    // The bytes of strings, which are immutable, are no shared state.
    if(expr.id() == ID_dereference)
    {
      const exprt *pointer = &to_dereference_expr(expr).pointer();
      while(pointer->id() == ID_typecast || pointer->id() == ID_plus)
        pointer = &pointer->operands().front();
      if(
        pointer->id() == ID_member &&
        is_go_string(to_member_expr(*pointer).compound().type()))
      {
        reads_within_lvalue(ns, expr, dest);
        return;
      }
    }
    if(
      is_shared_lvalue(ns, expr) && expr.type().id() != ID_code &&
      expr.type().id() != ID_empty)
    {
      dest.push_back(expr);
    }
    reads_within_lvalue(ns, expr, dest);
    return;
  }
  for(const auto &op : expr.operands())
    collect(ns, op, dest);
}

/// Whether the function \p symbol is the program's (not of the models of
/// the standard library, of the runtime, or generated).
static bool is_program_function(const symbolt &symbol)
{
  const std::string id = id2string(symbol.name);
  if(symbol.mode != "go" || id.rfind("go::", 0) != 0)
    return false;
  if(id.rfind("go::$", 0) == 0 || id.rfind("go::cprover/", 0) == 0)
    return false;
  const std::string file = id2string(symbol.location.get_file());
  return file.rfind("cprover/", 0) != 0;
}

void go_ownership(goto_modelt &goto_model)
{
  if(
    !goto_model.symbol_table.has_symbol("go::$ownership") ||
    !goto_model.symbol_table.has_symbol("go::cprover/rt.CheckAccess"))
  {
    return;
  }
  const namespacet ns{goto_model.symbol_table};

  address_taken.clear();
  for(const auto &f : goto_model.goto_functions.function_map)
  {
    for(const auto &instruction : f.second.body.instructions)
      instruction.apply([](const exprt &e) { find_address_taken(e); });
  }

  const symbolt &check = ns.lookup("go::cprover/rt.CheckAccess");
  const typet &void_pointer =
    to_code_type(check.type).parameters().front().type();
  for(auto &f : goto_model.goto_functions.function_map)
  {
    const symbolt *function;
    if(ns.lookup(f.first, function) || !is_program_function(*function))
      continue;
    goto_programt &body = f.second.body;
    // Not in atomic sections (of the conversion of channel operations, ...),
    // which synchronise, and in which a goroutine that blocks must not have
    // written shared objects.
    std::size_t atomic = 0;
    for(auto it = body.instructions.begin(); it != body.instructions.end();
        ++it)
    {
      if(it->is_atomic_begin())
        ++atomic;
      else if(it->is_atomic_end() && atomic > 0)
        --atomic;
      if(atomic > 0 || it->is_decl() || it->is_dead() || it->is_end_function())
      {
        continue;
      }
      std::vector<exprt> accesses;
      if(it->is_assign())
      {
        collect(ns, it->assign_lhs(), accesses);
        collect(ns, it->assign_rhs(), accesses);
      }
      else if(it->is_function_call())
      {
        if(it->call_lhs().is_not_nil())
          collect(ns, it->call_lhs(), accesses);
        for(const auto &argument : it->call_arguments())
          collect(ns, argument, accesses);
      }
      else if(it->has_condition())
        collect(ns, it->condition(), accesses);
      else if(it->is_set_return_value())
        collect(ns, it->return_value(), accesses);
      // Before the instruction, also for jumps to it.
      for(const exprt &access : accesses)
      {
        code_function_callt call{
          check.symbol_expr(),
          {typecast_exprt::conditional_cast(
            address_of_exprt{access}, void_pointer)}};
        goto_programt::instructiont instruction =
          goto_programt::make_function_call(call, it->source_location());
        body.insert_before_swap(it, instruction);
        ++it;
      }
    }
  }
  // With --go-modular, a goroutine owns the objects it allocates (in the
  // program and in the models, not in the runtime, whose rt.self
  // allocates the goroutine's identity).
  if(goto_model.symbol_table.has_symbol("go::$modular"))
  {
    const symbolt &own_fresh = ns.lookup("go::cprover/rt.OwnFresh");
    for(auto &f : goto_model.goto_functions.function_map)
    {
      const std::string id = id2string(f.first);
      if(
        id.rfind("go::", 0) != 0 || id.rfind("go::cprover/rt.", 0) == 0 ||
        id.rfind("go::$", 0) == 0)
      {
        continue;
      }
      goto_programt &body = f.second.body;
      for(auto it = body.instructions.begin(); it != body.instructions.end();
          ++it)
      {
        if(!it->is_assign())
          continue;
        const exprt *rhs = &it->assign_rhs();
        while(rhs->id() == ID_typecast)
          rhs = &to_typecast_expr(*rhs).op();
        if(
          rhs->id() != ID_side_effect ||
          to_side_effect_expr(*rhs).get_statement() != ID_allocate)
        {
          continue;
        }
        code_function_callt call{
          own_fresh.symbol_expr(),
          {typecast_exprt::conditional_cast(it->assign_lhs(), void_pointer)}};
        it = body.insert_after(
          it, goto_programt::make_function_call(call, it->source_location()));
      }
    }
  }
  goto_model.goto_functions.update();
}
