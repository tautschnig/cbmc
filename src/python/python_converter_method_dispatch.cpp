/*******************************************************************\

Module: Python front end: method calls of built-in types

Author: Kiro

\*******************************************************************/

/// \file
/// Python front end: method calls by the receiver's runtime type, and the
/// results of the methods of the built-in types (library "Built-in Types":
/// list, dict, set, bytearray).

#include <util/arith_tools.h>
#include <util/c_types.h>
#include <util/pointer_expr.h>
#include <util/std_code.h>
#include <util/std_expr.h>

#include "python_converter.h"
#include "python_types.h"
#include "python_value_type.h"

std::optional<exprt> python_convertert::dispatch_method_by_tag(
  const jsont &expr,
  const std::string &func_name,
  const exprt &receiver,
  const std::string &method_name,
  const jsont &args)
{
  if(!is_python_value_type(receiver.type()) || tag_split_call == &expr)
    return std::nullopt;
  using T = python_type_tagt;

  // the classes, by the class that defines the method for their instances
  // (the first along the MRO); a class whose instances may have the
  // attribute otherwise (a lookup hook, a field, a base the model does not
  // know) is unknown
  std::map<std::string, std::vector<int>> owners;
  std::vector<int> unknown_classes;
  for(const auto &[cname, tid] : class_tag_ids)
  {
    if(class_types.count(cname) == 0)
      continue;
    std::vector<std::string> mro{cname};
    const auto mi = class_mro.find(cname);
    if(mi != class_mro.end() && !mi->second.empty())
      mro = mi->second;
    std::string owner;
    for(const auto &c : mro)
    {
      const symbolt *s =
        symbol_table.lookup(irep_idt{"python::" + c + "::" + method_name});
      if(s != nullptr && s->type.id() == ID_code && class_types.count(c) > 0)
      {
        owner = c;
        break;
      }
    }
    if(!owner.empty())
      owners[owner].push_back(tid);
    else if(!instance_attribute_presence(cname, method_name, nil_exprt{}, false)
               .absent.is_true())
      unknown_classes.push_back(tid);
  }

  // the built-in types a tagged value holds, by the type whose dir()
  // decides (a list's view is a list of tagged values: bytes held in a
  // tagged value are not read through it, plan 16.1)
  struct kindt
  {
    T tag;
    std::string name;
  };
  const std::vector<kindt> kinds = {
    {T::NONE, "NoneType"},
    {T::BOOL, "bool"},
    {T::INT, "int"},
    {T::FLOAT, "float"},
    {T::COMPLEX, "complex"},
    {T::STR, "str"},
    {T::LIST, "list"},
    {T::TUPLE, "tuple"},
    {T::DICT, "dict"},
    {T::SET, "set"},
    {T::CLOSURE, "function"}};
  // a lowering by the typed receivers' call exists for these
  auto has = [&](const std::string &k)
  { return builtin_type_has_attribute(k, method_name); };
  bool any = !owners.empty();
  for(const auto &k : kinds)
    if(
      (k.tag == T::LIST || k.tag == T::TUPLE || k.tag == T::DICT ||
       k.tag == T::SET || k.tag == T::STR) &&
      has(k.name).value_or(false))
      any = true;
  if(!any)
    return std::nullopt;

  // the receiver, read once (a tagged value: its containers and instances
  // are held by reference, so a copy of it is the same object)
  const source_locationt loc = get_location(expr);
  auto bind = [&](const std::string &prefix, exprt v) -> exprt
  {
    if(v.id() == ID_symbol || v.is_constant())
      return v;
    static unsigned ctr = 0;
    const std::string nm = prefix + std::to_string(ctr++);
    const irep_idt id{qualify_name(nm)};
    symbolt ts{id, v.type(), "python"};
    ts.base_name = nm;
    ts.is_lvalue = true;
    ts.is_state_var = true;
    ts.is_static_lifetime = current_function.empty();
    symbol_table.add(ts);
    const symbol_exprt t = symbol_table.lookup_ref(id).symbol_expr();
    code_frontend_assignt a{t, std::move(v)};
    a.add_source_location() = loc;
    pending_checks.push_back(std::move(a));
    return t;
  };
  const exprt obj = bind("__disp_recv_", receiver);
  // the arguments, once, before any branch (PLR 6.3.4)
  const std::vector<const jsont *> pre = preconvert_call_arguments(expr);
  struct erase_pret
  {
    std::map<const jsont *, exprt> &m;
    const std::vector<const jsont *> &ns;
    ~erase_pret()
    {
      for(const jsont *n : ns)
        m.erase(n);
    }
  } erase_pre{preconverted_values, pre};

  exprt::operandst raises, may_raise;
  struct brancht
  {
    exprt cond;
    exprt value; // a symbol, or None
  };
  std::vector<brancht> branches;

  // one branch: the typed receiver's call on \p view, guarded by \p cond
  auto branch = [&](const exprt &cond, const exprt &view, bool resolved)
  {
    const std::size_t before = pending_checks.size();
    forced_method_receiver = std::make_pair(&expr, view);
    const jsont *saved_call = tag_split_call;
    tag_split_call = &expr;
    if(resolved)
      nonvirtual_calls.insert(&expr);
    std::string fn = func_name;
    auto r = try_method_call(expr, fn, args);
    nonvirtual_calls.erase(&expr);
    tag_split_call = saved_call;
    forced_method_receiver.reset();
    exprt v = python_none_value();
    if(!r.has_value() || r->is_nil())
      v = side_effect_expr_nondett{python_value_type(), loc};
    else
      v = *r;
    if(v.type().id() == ID_empty)
    {
      code_expressiont ce{v};
      ce.add_source_location() = loc;
      pending_checks.push_back(std::move(ce));
      v = python_none_value();
    }
    else if(!v.is_constant() && !is_python_none_constant(v))
    {
      static unsigned ctr = 0;
      const std::string nm = "__disp_" + std::to_string(ctr++);
      const irep_idt id{qualify_name(nm)};
      symbolt ts{id, v.type(), "python"};
      ts.base_name = nm;
      ts.is_lvalue = true;
      ts.is_state_var = true;
      ts.is_static_lifetime = current_function.empty();
      symbol_table.add(ts);
      const symbol_exprt t = symbol_table.lookup_ref(id).symbol_expr();
      code_frontend_assignt a{t, std::move(v)};
      a.add_source_location() = loc;
      pending_checks.push_back(std::move(a));
      v = t;
    }
    guard_pending_checks(before, cond);
    branches.push_back({cond, v});
  };

  // the built-in types
  for(const auto &k : kinds)
  {
    const exprt is = python_value_is(obj, k.tag);
    const std::optional<bool> h = has(k.name);
    const bool lowered = k.tag == T::LIST || k.tag == T::TUPLE ||
                         k.tag == T::DICT || k.tag == T::SET || k.tag == T::STR;
    if(h.has_value() && !*h)
    {
      raises.push_back(is);
      continue;
    }
    if(!h.has_value() || !lowered)
    {
      // a type that has the method with no lowering, or may lack it
      if(!h.has_value())
        may_raise.push_back(is);
      branches.push_back(
        {is, side_effect_expr_nondett{python_value_type(), loc}});
      continue;
    }
    exprt view = nil_exprt{};
    if(k.tag == T::LIST || k.tag == T::TUPLE)
    {
      view = python_value_list(obj);
      // the bounded-container model's assumption (a list behind a tagged
      // value has a length the model represents)
      const signedbv_typet i64{64};
      const member_exprt len{view, "length", i64};
      pending_checks.push_back(code_assumet{or_exprt{
        not_exprt{is},
        and_exprt{
          binary_relation_exprt{len, ID_ge, from_integer(0, i64)},
          binary_relation_exprt{
            len, ID_le, from_integer(PYTHON_MAX_LIST_LENGTH, i64)}}}});
    }
    else if(k.tag == T::DICT)
      view = boxed_dict_deref(obj);
    else if(k.tag == T::SET)
    {
      const typet set_type = python_set_type();
      view = dereference_exprt{
        typecast_exprt{
          python_value_class_ptr(obj), pointer_typet{set_type, 64}},
        set_type};
    }
    else
      view = unwrap_value(obj, python_string_type());
    branch(is, view, false);
  }

  // class instances, by the class that defines the method
  {
    const exprt is_instance = python_value_is(obj, T::CLASS);
    const exprt class_ptr = python_value_class_ptr(obj);
    // the instance's class tag, read once (when the value is an instance)
    const exprt class_tag =
      owners.empty() && unknown_classes.empty()
        ? exprt{from_integer(-1, signedbv_typet{32})}
        : bind(
            "__disp_class_",
            if_exprt{
              is_instance,
              dereference_exprt{
                typecast_exprt{
                  class_ptr, pointer_typet{signedbv_typet{32}, 64}},
                signedbv_typet{32}},
              from_integer(-1, signedbv_typet{32})});
    auto tag_in = [&](const std::vector<int> &ids)
    {
      exprt::operandst eqs;
      for(const int id : ids)
        eqs.push_back(
          equal_exprt{class_tag, from_integer(id, signedbv_typet{32})});
      return disjunction(eqs);
    };
    exprt::operandst covered;
    for(const auto &[owner, ids] : owners)
    {
      const exprt cond = and_exprt{is_instance, tag_in(ids)};
      covered.push_back(cond);
      branch(
        cond,
        typecast_exprt{class_ptr, pointer_typet{class_types.at(owner), 64}},
        true);
    }
    if(!unknown_classes.empty())
    {
      const exprt cond = and_exprt{is_instance, tag_in(unknown_classes)};
      covered.push_back(cond);
      may_raise.push_back(cond);
      branches.push_back(
        {cond, side_effect_expr_nondett{python_value_type(), loc}});
    }
    raises.push_back(and_exprt{is_instance, not_exprt{disjunction(covered)}});
  }

  if(!raises.empty())
    emit_conditional_exception(disjunction(raises), "AttributeError");
  // (opt-in, as every may-raise: emit_may_raise)
  if(!may_raise.empty() && python_raising_ops_check)
    emit_conditional_exception(
      and_exprt{
        disjunction(may_raise),
        evaluate_once(side_effect_expr_nondett{bool_typet{}, loc})},
      "AttributeError");

  // the result: the branches' values, as one type when they agree
  // (a default-constructed type is not nil: an optional)
  std::optional<typet> first_type;
  bool same = true;
  for(const auto &b : branches)
  {
    if(b.value.id() == ID_side_effect)
      continue;
    if(!first_type.has_value())
      first_type = b.value.type();
    else if(b.value.type() != *first_type)
      same = false;
  }
  const typet result_type =
    first_type.has_value() && same ? *first_type : typet{python_value_type()};
  static unsigned res_ctr = 0;
  const std::string rn = "__disp_res_" + std::to_string(res_ctr++);
  const irep_idt rid{qualify_name(rn)};
  {
    symbolt rs{rid, result_type, "python"};
    rs.base_name = rn;
    rs.is_lvalue = true;
    rs.is_state_var = true;
    rs.is_static_lifetime = current_function.empty();
    symbol_table.add(rs);
  }
  const symbol_exprt res = symbol_table.lookup_ref(rid).symbol_expr();
  pending_checks.push_back(
    code_frontend_assignt{res, side_effect_expr_nondett{result_type, loc}});
  for(const auto &b : branches)
  {
    if(b.value.id() == ID_side_effect)
      continue; // any value
    exprt v = b.value;
    if(v.type() != result_type)
    {
      if(!can_wrap_method_result(v.type()))
      {
        // a result the tagged representation does not hold: fail closed
        source_locationt nloc = loc;
        nloc.set_property_class("python-not-encoded");
        nloc.set_comment(
          "a method of a tagged value whose result for one runtime type "
          "has no tagged representation");
        code_assertt na{not_exprt{b.cond}};
        na.add_source_location() = nloc;
        pending_checks.push_back(std::move(na));
        continue;
      }
      v = wrap_value(v);
    }
    pending_checks.push_back(
      code_ifthenelset{b.cond, code_frontend_assignt{res, std::move(v)}});
  }
  return exprt{res};
}

bool python_convertert::can_wrap_method_result(const typet &t)
{
  // an instance or a complex by value (wrap_value boxes a copy)
  typet st = t;
  if(st.id() == ID_struct_tag)
  {
    const symbolt *s =
      symbol_table.lookup(to_struct_tag_type(st).get_identifier());
    if(s != nullptr)
      st = s->type;
  }
  if(st.id() == ID_struct)
  {
    const std::string tag = id2string(to_struct_type(st).get_tag());
    if(tag.rfind("python_class_", 0) == 0 || tag == "python_complex")
      return true;
  }
  return is_python_value_type(t) || t.id() == ID_signedbv ||
         t.id() == ID_integer || t.id() == ID_floatbv || t.id() == ID_bool ||
         is_python_string_type(t) || is_instance_pointer(t) ||
         is_python_list_type(t) || is_python_dict_type(t) ||
         is_python_tuple_type(t) || is_python_set_type(t);
}

bool python_convertert::builtin_method_returns_none(
  const std::string &kind,
  const std::string &m)
{
  // the mutators of the mutable sequence, mapping and set types
  static const std::map<std::string, std::set<std::string>> none = {
    {"list",
     {"append", "clear", "extend", "insert", "remove", "reverse", "sort"}},
    {"dict", {"clear", "update"}},
    {"set",
     {"add",
      "clear",
      "difference_update",
      "discard",
      "intersection_update",
      "remove",
      "symmetric_difference_update",
      "update"}}};
  const auto it = none.find(kind);
  return it != none.end() && it->second.count(m) > 0;
}

std::optional<exprt> python_convertert::builtin_method_result(
  const std::string &kind,
  const exprt &obj,
  const std::string &method_name,
  std::optional<exprt> r,
  const jsont &expr)
{
  if(!builtin_method_returns_none(kind, method_name))
    return r;
  if(!r.has_value() || r->is_nil())
  {
    // an effect the lowering does not model: the receiver is any value
    const bool lvalue = obj.id() == ID_symbol || obj.id() == ID_member ||
                        obj.id() == ID_dereference || obj.id() == ID_index;
    if(lvalue)
    {
      log_overapprox(
        "method '" + method_name + "' of a " + kind +
        ": its effect is not modelled; the receiver becomes any value");
      pending_checks.push_back(code_frontend_assignt{
        obj, side_effect_expr_nondett{obj.type(), get_location(expr)}});
      if(kind != "set")
      {
        const signedbv_typet i64{64};
        const member_exprt length{obj, "length", i64};
        pending_checks.push_back(code_assumet{and_exprt{
          binary_relation_exprt{length, ID_ge, from_integer(0, i64)},
          binary_relation_exprt{
            length,
            ID_le,
            from_integer(
              kind == "list" ? PYTHON_MAX_LIST_LENGTH : PYTHON_MAX_DICT_SIZE,
              i64)}}});
      }
      if(obj.id() == ID_symbol)
      {
        const irep_idt id = to_symbol_expr(obj).get_identifier();
        list_literals.erase(id);
        dict_literals.erase(id);
        list_set_bounds.erase(id);
        dict_runtime_value_overrides.erase(id);
        dict_guaranteed_keys.erase(id);
      }
    }
  }
  return exprt{python_none_value()};
}
