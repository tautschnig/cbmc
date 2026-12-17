/*******************************************************************\

Module: Python front end: the order of evaluation of operands

Author: Kiro

\*******************************************************************/

/// \file
/// Python front end: operands are evaluated left to right (PLR 6.16)
/// when a later one's lowering emits statements before the expression.

#include <util/std_code.h>
#include <util/std_expr.h>

#include "python_converter.h"

namespace
{
/// What a sequence of statements may change.
struct effectst
{
  std::set<irep_idt> written;
  bool heap = false;  // a store through a pointer
  bool calls = false; // a function call (globals and the heap)
};

const exprt &root_of(const exprt &e)
{
  const exprt *r = &e;
  while(r->id() == ID_member || r->id() == ID_index || r->id() == ID_typecast)
    r = &r->operands().front();
  return *r;
}

void effects_of(const exprt &e, effectst &fx)
{
  std::vector<const exprt *> stack{&e};
  while(!stack.empty())
  {
    const exprt &x = *stack.back();
    stack.pop_back();
    if(x.id() == ID_code)
    {
      const codet &c = to_code(x);
      if(c.get_statement() == ID_assign && c.operands().size() == 2)
      {
        const exprt &r = root_of(c.op0());
        if(r.id() == ID_symbol)
          fx.written.insert(to_symbol_expr(r).get_identifier());
        else
          fx.heap = true;
      }
      else if(c.get_statement() == ID_function_call)
        fx.calls = true;
    }
    else if(
      x.id() == ID_side_effect &&
      to_side_effect_expr(x).get_statement() == ID_function_call)
      fx.calls = true;
    else if(x.id() == ID_address_of)
    {
      // an object whose address is passed on may be changed through it
      const exprt &r = root_of(to_address_of_expr(x).object());
      if(r.id() == ID_symbol)
        fx.written.insert(to_symbol_expr(r).get_identifier());
    }
    for(const auto &op : x.operands())
      stack.push_back(&op);
  }
}
} // namespace

void python_convertert::keep_earlier_operands(
  const std::vector<exprt *> &earlier,
  std::size_t from)
{
  if(pending_checks.size() <= from || earlier.empty())
    return;
  effectst fx;
  for(std::size_t i = from; i < pending_checks.size(); ++i)
    effects_of(pending_checks[i], fx);
  std::vector<codet> snapshots;
  for(exprt *e : earlier)
  {
    if(
      e == nullptr || e->is_nil() || e->is_constant() ||
      e->type().id() == ID_empty || e->type().id() == ID_code)
      continue;
    bool conflict = false;
    std::vector<const exprt *> stack{e};
    while(!stack.empty() && !conflict)
    {
      const exprt &x = *stack.back();
      stack.pop_back();
      if(x.id() == ID_symbol)
      {
        const irep_idt &id = to_symbol_expr(x).get_identifier();
        if(fx.written.count(id) > 0)
          conflict = true;
        else if(fx.calls)
        {
          const symbolt *s = symbol_table.lookup(id);
          conflict =
            s != nullptr && s->is_static_lifetime && s->type.id() != ID_code;
        }
      }
      else if(x.id() == ID_dereference)
        conflict = fx.calls || fx.heap;
      else if(x.id() == ID_side_effect)
        conflict = true; // its own effect comes first
      else if(x.id() == ID_address_of)
        continue; // an address does not change
      for(const auto &op : x.operands())
        stack.push_back(&op);
    }
    if(!conflict)
      continue;
    static unsigned ctr = 0;
    const std::string nm = "__operand_" + std::to_string(ctr++);
    const irep_idt id{qualify_name(nm)};
    symbolt ts{id, e->type(), "python"};
    ts.base_name = nm;
    ts.is_lvalue = true;
    ts.is_state_var = true;
    ts.is_static_lifetime = current_function.empty();
    symbol_table.add(ts);
    const symbol_exprt t = symbol_table.lookup_ref(id).symbol_expr();
    snapshots.push_back(code_frontend_assignt{t, *e});
    *e = t;
  }
  pending_checks.insert(
    pending_checks.begin() + static_cast<std::ptrdiff_t>(from),
    snapshots.begin(),
    snapshots.end());
}
