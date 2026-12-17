/*******************************************************************\

Module: Python front end: method calls by the instance's class

Author: Kiro

\*******************************************************************/

/// \file
/// Python front end: a method call is the method of the instance's class
/// (PLR 3.3.10, special method lookup; 9.x, method resolution), for typed
/// receivers whose class has subclasses that override the method.

#include <util/arith_tools.h>
#include <util/c_types.h>
#include <util/pointer_expr.h>
#include <util/std_code.h>
#include <util/std_expr.h>

#include <goto-programs/goto_instruction_code.h>

#include "python_converter.h"
#include "python_value_type.h"

#include <algorithm>
#include <functional>

std::map<std::string, std::vector<int>> python_convertert::method_owner_groups(
  const std::string &cls,
  const std::string &method)
{
  std::map<std::string, std::vector<int>> groups;
  for(const auto &[x, tid] : class_tag_ids)
  {
    if(class_types.count(x) == 0)
      continue;
    std::vector<std::string> mro{x};
    const auto mi = class_mro.find(x);
    if(mi != class_mro.end() && !mi->second.empty())
      mro = mi->second;
    if(!cls.empty() && std::find(mro.begin(), mro.end(), cls) == mro.end())
      continue;
    for(const auto &c : mro)
    {
      if(class_types.count(c) == 0)
        continue;
      const symbolt *s =
        symbol_table.lookup(irep_idt{"python::" + c + "::" + method});
      if(s != nullptr && s->type.id() == ID_code)
      {
        groups[c].push_back(tid);
        break;
      }
    }
  }
  return groups;
}

void python_convertert::dispatch_overridden_methods()
{
  static const irep_idt nonvirtual{"#python_nonvirtual"};
  // the instance methods C::m with an override in a subclass of C
  std::map<irep_idt, irep_idt> dispatchers;
  std::vector<std::pair<std::string, std::string>> methods;
  for(const auto &sp : symbol_table.symbols)
  {
    const std::string n = id2string(sp.first);
    if(
      n.rfind("python::", 0) != 0 || sp.second.type.id() != ID_code ||
      sp.second.value.id() != ID_code)
      continue;
    const std::string q = n.substr(8);
    const auto sep = q.rfind("::");
    if(sep == std::string::npos)
      continue;
    const std::string cls = q.substr(0, sep), m = q.substr(sep + 2);
    if(
      class_types.count(cls) == 0 || class_tag_ids.count(cls) == 0 ||
      method_receiver_param.count(q) == 0 || m == "__init__" ||
      m == "__new__" || m == "__init_subclass__")
      continue;
    const auto &params = to_code_type(sp.second.type).parameters();
    if(params.empty() || params.front().type().id() != ID_pointer)
      continue;
    methods.emplace_back(cls, m);
  }
  std::sort(methods.begin(), methods.end());
  for(const auto &[cls, m] : methods)
  {
    const auto groups = method_owner_groups(cls, m);
    bool overridden = false;
    for(const auto &g : groups)
      overridden = overridden || g.first != cls;
    if(!overridden)
      continue;
    const irep_idt own_id{"python::" + cls + "::" + m};
    const symbolt &own = symbol_table.lookup_ref(own_id);
    const code_typet own_type = to_code_type(own.type);
    const source_locationt loc = own.location;
    const std::string vname = id2string(own_id) + "$virtual";
    // the dispatcher's parameters, of the method's types
    code_typet vtype = own_type;
    exprt::operandst vparams;
    for(std::size_t i = 0; i < vtype.parameters().size(); ++i)
    {
      auto &p = vtype.parameters()[i];
      const std::string pn = "p" + std::to_string(i);
      const irep_idt pid{vname + "::" + pn};
      symbolt ps{pid, p.type(), "python"};
      ps.base_name = pn;
      ps.is_parameter = true;
      ps.is_lvalue = true;
      ps.is_state_var = true;
      ps.is_file_local = true;
      ps.location = loc;
      symbol_table.insert(ps);
      p.set_identifier(pid);
      p.set_base_name(pn);
      vparams.push_back(symbol_table.lookup_ref(pid).symbol_expr());
    }
    const typet &rtype = own_type.return_type();
    const exprt self = vparams.front();
    const exprt tag = dereference_exprt{
      typecast_exprt{self, pointer_typet{signedbv_typet{32}, 64}},
      signedbv_typet{32}};
    code_blockt body;
    unsigned tmp_ctr = 0;
    // the call of \p callee on the dispatcher's arguments, its result
    // returned as the dispatcher's type; nothing when an argument or the
    // result has no representation in the other's type
    auto call_of = [&](const symbolt &callee) -> std::optional<code_blockt>
    {
      const code_typet &ct = to_code_type(callee.type);
      const auto &cps = ct.parameters();
      if(cps.size() < vparams.size())
        return std::nullopt;
      std::vector<codet> saved;
      saved.swap(pending_checks);
      exprt::operandst args;
      bool ok = true;
      for(std::size_t i = 0; i < cps.size() && ok; ++i)
      {
        exprt a = nil_exprt{};
        if(i == 0)
          a = typecast_exprt::conditional_cast(self, cps[0].type());
        else if(i < vparams.size())
        {
          // a default of the overridden method that the override does not
          // share: the call site may have filled it in (not encoded)
          const auto od = default_values.find({method_defaults_key(own_id), i});
          const auto cd =
            default_values.find({method_defaults_key(callee.name), i});
          if(
            (od == default_values.end()) != (cd == default_values.end()) ||
            (od != default_values.end() && od->second != cd->second))
            ok = false;
          a = coerce_call_argument(
            vparams[i], cps[i].type(), cps[i].get_identifier());
        }
        else
        {
          const auto d =
            default_values.find({method_defaults_key(callee.name), i});
          if(d == default_values.end())
            ok = false;
          else
            a = coerce_call_argument(
              d->second, cps[i].type(), cps[i].get_identifier());
        }
        if(ok && a.type() != cps[i].type())
          ok = false;
        args.push_back(std::move(a));
      }
      code_blockt b;
      if(ok)
      {
        symbol_exprt f = callee.symbol_expr();
        f.set(nonvirtual, true);
        side_effect_expr_function_callt call{
          std::move(f), std::move(args), ct.return_type(), loc};
        for(auto &c : pending_checks)
          b.add(std::move(c));
        pending_checks.clear();
        if(rtype.id() == ID_empty)
        {
          b.add(code_expressiont{std::move(call)});
          b.add(code_frontend_returnt{});
        }
        else if(ct.return_type().id() == ID_empty)
        {
          b.add(code_expressiont{std::move(call)});
          if(is_python_value_type(rtype))
            b.add(code_frontend_returnt{python_none_value()});
          else
            ok = false;
        }
        else
        {
          const std::string rn = "r" + std::to_string(tmp_ctr++);
          const irep_idt rid{vname + "::" + rn};
          symbolt rs{rid, ct.return_type(), "python"};
          rs.base_name = rn;
          rs.is_lvalue = true;
          rs.is_file_local = true;
          rs.location = loc;
          symbol_table.insert(rs);
          const symbol_exprt r = symbol_table.lookup_ref(rid).symbol_expr();
          b.add(code_frontend_declt{r});
          b.add(code_frontend_assignt{r, std::move(call)});
          // the result as the method's type, without loss: a tagged value
          // holds any value; a tagged result is read as a scalar slot with
          // its tag checked (coerce_return_value)
          exprt v = r;
          auto scalar = [](const typet &t)
          {
            return t.id() == ID_signedbv || t.id() == ID_integer ||
                   t.id() == ID_floatbv || t.id() == ID_bool;
          };
          if(v.type() != rtype)
          {
            if(is_python_value_type(rtype) && can_wrap_method_result(v.type()))
              v = wrap_value(v);
            else if(is_python_value_type(v.type()) && scalar(rtype))
              v = coerce_return_value(v, rtype);
            else
              ok = false;
          }
          if(v.type() != rtype)
            ok = false;
          for(auto &c : pending_checks)
            b.add(std::move(c));
          pending_checks.clear();
          b.add(code_frontend_returnt{std::move(v)});
        }
      }
      pending_checks.swap(saved);
      if(!ok)
        return std::nullopt;
      return b;
    };
    for(const auto &[owner, tags] : groups)
    {
      if(owner == cls)
        continue;
      exprt::operandst eqs;
      for(const int t : tags)
        eqs.push_back(equal_exprt{tag, from_integer(t, signedbv_typet{32})});
      const symbolt &callee =
        symbol_table.lookup_ref(irep_idt{"python::" + owner + "::" + m});
      auto b = call_of(callee);
      if(!b.has_value())
      {
        // fail closed: the override's signature or result is not the
        // method's
        source_locationt nloc = loc;
        nloc.set_property_class("python-not-encoded");
        nloc.set_comment(
          "a call of " + cls + "." + m +
          " on an instance of a subclass whose "
          "override " +
          owner + "." + m + " takes other parameters, defaults or results");
        code_assertt na{false_exprt{}};
        na.add_source_location() = nloc;
        code_blockt nb;
        nb.add(std::move(na));
        nb.add(code_assumet{false_exprt{}});
        b = std::move(nb);
      }
      body.add(code_ifthenelset{disjunction(eqs), std::move(*b)});
    }
    auto own_call = call_of(own);
    CHECK_RETURN(own_call.has_value());
    body.add(std::move(*own_call));
    body.add_source_location() = loc;
    symbolt vs{irep_idt{vname}, vtype, "python"};
    vs.base_name = id2string(own.base_name) + "$virtual";
    vs.pretty_name = vs.base_name;
    vs.location = loc;
    vs.is_lvalue = true;
    vs.value = std::move(body);
    symbol_table.insert(vs);
    dispatchers[own_id] = irep_idt{vname};
  }
  if(dispatchers.empty())
    return;
  // every call of an overridden method through its dispatcher
  std::function<void(exprt &)> visit = [&](exprt &e)
  {
    exprt *fn = nullptr;
    if(
      e.id() == ID_side_effect &&
      to_side_effect_expr(e).get_statement() == ID_function_call)
      fn = &to_side_effect_expr_function_call(e).function();
    else if(e.id() == ID_code && to_code(e).get_statement() == ID_function_call)
      fn = &to_code_function_call(to_code(e)).function();
    if(fn != nullptr && fn->id() == ID_symbol && !fn->get_bool(nonvirtual))
    {
      const auto d = dispatchers.find(to_symbol_expr(*fn).get_identifier());
      if(d != dispatchers.end())
        *fn = symbol_table.lookup_ref(d->second).symbol_expr();
    }
    Forall_operands(it, e)
      visit(*it);
  };
  std::vector<irep_idt> bodies;
  for(const auto &sp : symbol_table.symbols)
    if(
      sp.second.mode == "python" && sp.second.type.id() == ID_code &&
      sp.second.value.id() == ID_code &&
      id2string(sp.first).rfind("python::", 0) == 0 &&
      id2string(sp.first).find("$virtual") == std::string::npos)
      bodies.push_back(sp.first);
  for(const auto &id : bodies)
    visit(symbol_table.get_writeable_ref(id).value);
}

void python_convertert::declare_function_locals()
{
  // the bodies, and per symbol the bodies that use it and whether its
  // address is taken
  std::vector<irep_idt> bodies;
  for(const auto &sp : symbol_table.symbols)
    if(
      sp.second.mode == "python" && sp.second.type.id() == ID_code &&
      sp.second.value.id() == ID_code &&
      id2string(sp.first).rfind("python::", 0) == 0 &&
      id2string(sp.first) != "python::__module_body")
      bodies.push_back(sp.first);
  std::sort(
    bodies.begin(),
    bodies.end(),
    [](const irep_idt &a, const irep_idt &b)
    { return id2string(a) < id2string(b); });
  std::map<irep_idt, std::set<irep_idt>> users;
  std::set<irep_idt> address_taken;
  std::map<irep_idt, std::set<irep_idt>> declared;
  auto scan = [&](const irep_idt &body_id, const exprt &root)
  {
    std::vector<const exprt *> stack{&root};
    while(!stack.empty())
    {
      const exprt &e = *stack.back();
      stack.pop_back();
      if(e.id() == ID_symbol)
        users[to_symbol_expr(e).get_identifier()].insert(body_id);
      else if(e.id() == ID_address_of)
      {
        const exprt *o = &to_address_of_expr(e).object();
        while(o->id() == ID_member || o->id() == ID_index)
          o = &o->operands().front();
        if(o->id() == ID_symbol)
          address_taken.insert(to_symbol_expr(*o).get_identifier());
      }
      else if(e.id() == ID_code && to_code(e).get_statement() == ID_decl)
      {
        const exprt &v = to_code(e).op0();
        if(v.id() == ID_symbol)
          declared[body_id].insert(to_symbol_expr(v).get_identifier());
      }
      for(const auto &op : e.operands())
        stack.push_back(&op);
    }
  };
  for(const auto &id : bodies)
    scan(id, symbol_table.lookup_ref(id).value);
  // the module's statements use symbols too
  if(const symbolt *mb = symbol_table.lookup("python::__module_body"))
    scan(mb->name, mb->value);
  // the symbols of each scope `python::F` (by the id up to its last `::`)
  std::map<std::string, std::vector<irep_idt>> scope_symbols;
  for(const auto &sp : symbol_table.symbols)
  {
    const std::string n = id2string(sp.first);
    const auto sep = n.rfind("::");
    if(n.rfind("python::", 0) == 0 && sep != std::string::npos && sep > 8)
      scope_symbols[n.substr(0, sep)].push_back(sp.first);
  }
  for(auto &ss : scope_symbols)
    std::sort(
      ss.second.begin(),
      ss.second.end(),
      [](const irep_idt &a, const irep_idt &b)
      { return id2string(a) < id2string(b); });
  for(const auto &id : bodies)
  {
    const std::string fn = id2string(id).substr(8);
    if(generator_functions.count(fn) > 0 || fn.find('$') != std::string::npos)
      continue;
    std::vector<codet> decls;
    const auto ss = scope_symbols.find(id2string(id));
    if(ss == scope_symbols.end())
      continue;
    for(const irep_idt &lid : ss->second)
    {
      const symbolt &ls = symbol_table.lookup_ref(lid);
      if(
        ls.is_parameter || ls.is_static_lifetime || ls.is_type ||
        ls.type.id() == ID_code || ls.type.id() == ID_empty ||
        address_taken.count(lid) > 0 || declared[id].count(lid) > 0)
        continue;
      const auto u = users.find(lid);
      if(u == users.end() || u->second.size() != 1 || *u->second.begin() != id)
        continue;
      decls.push_back(code_frontend_declt{ls.symbol_expr()});
    }
    if(decls.empty())
      continue;
    codet &body = to_code(symbol_table.get_writeable_ref(id).value);
    if(body.get_statement() != ID_block)
    {
      code_blockt b{{std::move(body)}};
      body = std::move(b);
    }
    auto &stmts = to_code_block(body).statements();
    stmts.insert(stmts.begin(), decls.begin(), decls.end());
  }
}
