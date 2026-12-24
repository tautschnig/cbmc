/*******************************************************************\

Module: Python front end: key functions

Author: Kiro <kiro-agent@users.noreply.github.com>

\*******************************************************************/

/// \file
/// Python front end: built-ins that take a key function (sorted, min,
/// max; library "Built-in Functions"): the key is called once for each
/// element, in order, as any callable is called, and the elements are
/// ordered by the keys (PLR 6.10.1).

#include <util/arith_tools.h>
#include <util/c_types.h>
#include <util/expr_util.h>
#include <util/simplify_expr.h>
#include <util/std_code.h>
#include <util/std_expr.h>

#include "python_converter.h"
#include "python_types.h"
#include "python_value_type.h"

exprt python_convertert::apply_callable(
  const jsont &callable,
  const exprt &argument,
  const jsont &site)
{
  // `callable(argument)`: a call of the callable's expression with one
  // argument, a name bound to the value
  // (a function, a decorator's argument, is passed as its symbol)
  const bool function_value =
    argument.type().id() == ID_code && argument.id() == ID_symbol;
  irep_idt id;
  if(function_value)
    id = to_symbol_expr(argument).get_identifier();
  else
  {
    static unsigned ctr = 0;
    const std::string nm = "__callable_arg_" + std::to_string(ctr++);
    id = irep_idt{qualify_name(nm)};
    symbolt ts{id, argument.type(), "python"};
    ts.base_name = nm;
    ts.is_lvalue = true;
    ts.is_state_var = true;
    ts.is_static_lifetime = current_function.empty();
    symbol_table.add(ts);
    pending_checks.push_back(code_frontend_assignt{
      symbol_table.lookup_ref(id).symbol_expr(), argument});
  }
  const symbol_exprt a = symbol_table.lookup_ref(id).symbol_expr();
  // a constant argument is known to the folds (len("ab"), -3)
  const bool constant = !function_value && !has_subexpr(argument, ID_symbol) &&
                        !has_subexpr(argument, ID_side_effect);
  if(constant)
  {
    if(const auto sv = extract_string_value(argument))
      string_constants[id] = *sv;
    if(const auto dv = try_eval_double(argument))
      float_constants[id] = *dv;
  }
  // A lambda of one parameter (PLR 6.14): its body, with the parameter
  // bound to the argument (its own variable, of the argument's type)
  if(is_node_type(callable, "Lambda"))
  {
    const jsont &largs = json_member(callable, "args");
    const jsont &ps = json_member(largs, "args");
    const auto empty = [&](const char *k)
    {
      const jsont &v = json_member(largs, k);
      return !v.is_array() || as_array(v).empty();
    };
    if(
      ps.is_array() && as_array(ps).size() == 1 && empty("posonlyargs") &&
      empty("kwonlyargs") && empty("defaults") &&
      !json_member(largs, "vararg").is_object() &&
      !json_member(largs, "kwarg").is_object())
    {
      const std::string pn =
        json_string(json_member(*as_array(ps).begin(), "arg"));
      const auto shadowed = comprehension_var_redirect.find(pn);
      const std::optional<irep_idt> previous =
        shadowed == comprehension_var_redirect.end()
          ? std::optional<irep_idt>{}
          : std::optional<irep_idt>{shadowed->second};
      comprehension_var_redirect[pn] = id;
      exprt r = convert_expression(json_member(callable, "body"));
      if(previous.has_value())
        comprehension_var_redirect[pn] = *previous;
      else
        comprehension_var_redirect.erase(pn);
      return r;
    }
  }
  json_objectt name;
  name["_type"] = json_stringt{"Name"};
  name["id"] = json_stringt{id2string(a.get_identifier())};
  json_objectt ctx;
  ctx["_type"] = json_stringt{"Load"};
  name["ctx"] = ctx;
  json_objectt call;
  call["_type"] = json_stringt{"Call"};
  call["func"] = callable;
  json_arrayt cargs;
  cargs.push_back(name);
  call["args"] = cargs;
  call["keywords"] = json_arrayt{};
  for(const char *k : {"lineno", "col_offset", "end_lineno", "end_col_offset"})
    if(!json_member(site, k).is_null())
      call[k] = json_member(site, k);
  synthetic_nodes.push_back(std::move(call));
  const jsont &c = synthetic_nodes.back();
  // (the argument name is the temporary: no lookup, no scope)
  preconverted_values[&*as_array(json_member(c, "args")).begin()] =
    constant ? argument : exprt{a};
  exprt r = convert_expression(c);
  preconverted_values.erase(&*as_array(json_member(c, "args")).begin());
  return r;
}

std::optional<python_convertert::keyed_elementst>
python_convertert::keys_of_elements(
  const exprt &list,
  const jsont &key,
  const jsont &site)
{
  if(!is_python_list_type(list.type()))
    return {};
  const struct_typet &st = to_struct_type(list.type());
  const array_typet &data_t = to_array_type(st.components()[1].type());
  const auto cap = numeric_cast<mp_integer>(data_t.size());
  if(!cap.has_value() || *cap <= 0 || *cap > 64)
    return {};
  const signedbv_typet len_t{64};
  static unsigned ctr = 0;
  auto fresh = [&](const std::string &base, const typet &t)
  {
    const std::string nm = base + std::to_string(ctr++);
    const irep_idt id{qualify_name(nm)};
    symbolt ts{id, t, "python"};
    ts.base_name = nm;
    ts.is_lvalue = true;
    ts.is_state_var = true;
    ts.is_static_lifetime = current_function.empty();
    symbol_table.add(ts);
    return symbol_table.lookup_ref(id).symbol_expr();
  };
  keyed_elementst r{fresh("__keyed_list_", list.type())};
  r.capacity = numeric_cast_v<std::size_t>(*cap);
  // a length known now bounds the elements (and the exchanges) to it
  exprt known = list;
  {
    if(known.id() == ID_symbol)
    {
      const auto lit =
        list_literals.find(to_symbol_expr(known).get_identifier());
      if(lit != list_literals.end())
        known = lit->second;
    }
    const exprt n = simplify_expr(
      member_exprt{known, "length", len_t}, namespacet{symbol_table});
    const auto nv = numeric_cast<mp_integer>(n);
    if(nv.has_value() && *nv >= 0 && *nv <= *cap)
    {
      r.capacity = numeric_cast_v<std::size_t>(*nv);
      r.known_length = true;
    }
  }
  pending_checks.push_back(code_frontend_assignt{r.values, list});
  r.length = member_exprt{r.values, "length", len_t};
  const exprt data = member_exprt{r.values, "data", data_t};
  // the keys, in order, each call only for an element there is
  std::vector<exprt> keys;
  std::vector<std::size_t> starts;
  for(std::size_t i = 0; i < r.capacity; ++i)
  {
    const std::size_t start = pending_checks.size();
    exprt elem = index_exprt{data, from_integer(i, len_t)};
    // the elements of a literal: themselves (a key of a constant folds)
    if(
      r.known_length && known.id() == ID_struct && known.operands().size() >= 2)
      if(auto el = list_literal_element(known.operands()[1], i))
        if(el->type() == elem.type())
          elem = *el;
    // (a native string's handle denotes the string)
    if(is_python_string_handle_type(elem.type()))
      elem = string_handle_to_string(elem);
    exprt k = apply_callable(key, elem, site);
    if(k.is_nil())
      return {};
    const symbol_exprt kv = fresh("__key_", k.type());
    pending_checks.push_back(code_frontend_assignt{kv, k});
    guard_pending_checks(
      start, binary_relation_exprt{from_integer(i, len_t), ID_lt, r.length});
    keys.push_back(kv);
  }
  // one type for the keys (a tagged value when they differ)
  bool same = true;
  for(const exprt &k : keys)
    same = same && k.type() == keys.front().type();
  for(const exprt &k : keys)
  {
    const typet t = same ? k.type() : typet{python_value_type()};
    const symbol_exprt slot = fresh("__key_slot_", t);
    pending_checks.push_back(
      code_frontend_assignt{slot, same ? k : wrap_value(k)});
    r.keys.push_back(slot);
  }
  return r;
}

std::optional<exprt> python_convertert::sorted_by_key(
  const exprt &list,
  const jsont &key,
  bool reverse,
  const jsont &site)
{
  auto ke = keys_of_elements(list, key, site);
  if(!ke.has_value())
    return {};
  const source_locationt loc = get_location(site);
  const signedbv_typet len_t{64};
  const struct_typet &st = to_struct_type(list.type());
  const array_typet &data_t = to_array_type(st.components()[1].type());
  const exprt data = member_exprt{ke->values, "data", data_t};
  // a length not known now: the keys are computed (their effects and
  // exceptions), the order is some permutation (the exchange network of
  // the whole capacity is too large to build)
  if(
    !ke->known_length && ke->capacity > 4 &&
    is_python_value_type(ke->keys.front().type()))
  {
    pending_checks.push_back(
      code_frontend_assignt{data, side_effect_expr_nondett{data_t, loc}});
    return exprt{ke->values};
  }
  // a stable exchange sort: equal keys keep their order (reverse=True
  // orders by descending keys, still stable)
  const std::size_t n = ke->capacity;
  for(std::size_t pass = 0; pass + 1 < n; ++pass)
    for(std::size_t j = 0; j + 1 < n - pass; ++j)
    {
      const exprt &a = ke->keys[j];
      const exprt &b = ke->keys[j + 1];
      const auto out_of_order = reverse ? python_order_compare("Lt", a, b, loc)
                                        : python_order_compare("Lt", b, a, loc);
      if(!out_of_order.has_value())
        return {};
      const exprt dj = index_exprt{data, from_integer(j, len_t)};
      const exprt dk = index_exprt{data, from_integer(j + 1, len_t)};
      static unsigned swap_ctr = 0;
      const std::string tn = "__keyed_swap_" + std::to_string(swap_ctr++);
      const irep_idt tid{qualify_name(tn)};
      symbolt ts{tid, a.type(), "python"};
      ts.base_name = tn;
      ts.is_lvalue = true;
      ts.is_state_var = true;
      ts.is_static_lifetime = current_function.empty();
      symbol_table.add(ts);
      const symbol_exprt tk = symbol_table.lookup_ref(tid).symbol_expr();
      const std::string vn = tn + "_v";
      const irep_idt vid{qualify_name(vn)};
      symbolt vs{vid, data_t.element_type(), "python"};
      vs.base_name = vn;
      vs.is_lvalue = true;
      vs.is_state_var = true;
      vs.is_static_lifetime = current_function.empty();
      symbol_table.add(vs);
      const symbol_exprt tv = symbol_table.lookup_ref(vid).symbol_expr();
      code_blockt swap;
      swap.add(code_frontend_assignt{tk, a});
      swap.add(code_frontend_assignt{a, b});
      swap.add(code_frontend_assignt{b, tk});
      swap.add(code_frontend_assignt{tv, dj});
      swap.add(code_frontend_assignt{dj, dk});
      swap.add(code_frontend_assignt{dk, tv});
      pending_checks.push_back(code_ifthenelset{
        and_exprt{
          binary_relation_exprt{from_integer(j + 1, len_t), ID_lt, ke->length},
          *out_of_order},
        std::move(swap)});
    }
  return exprt{ke->values};
}

std::optional<exprt> python_convertert::extreme_by_key(
  const exprt &list,
  const jsont &key,
  bool is_max,
  const jsont &site)
{
  auto ke = keys_of_elements(list, key, site);
  if(!ke.has_value())
    return {};
  const source_locationt loc = get_location(site);
  const signedbv_typet len_t{64};
  const struct_typet &st = to_struct_type(list.type());
  const array_typet &data_t = to_array_type(st.components()[1].type());
  const exprt data = member_exprt{ke->values, "data", data_t};
  // an empty sequence: ValueError
  emit_conditional_exception(
    equal_exprt{ke->length, from_integer(0, len_t)}, "ValueError");
  if(ke->keys.empty())
    return exprt{side_effect_expr_nondett{data_t.element_type(), loc}};
  // the first element of the greatest (least) key
  static unsigned ctr = 0;
  const std::string bn = "__keyed_best_" + std::to_string(ctr++);
  const irep_idt bid{qualify_name(bn)};
  symbolt bs{bid, len_t, "python"};
  bs.base_name = bn;
  bs.is_lvalue = true;
  bs.is_state_var = true;
  bs.is_static_lifetime = current_function.empty();
  symbol_table.add(bs);
  const symbol_exprt best = symbol_table.lookup_ref(bid).symbol_expr();
  pending_checks.push_back(code_frontend_assignt{best, from_integer(0, len_t)});
  const std::string kn = bn + "_key";
  const irep_idt kid{qualify_name(kn)};
  symbolt ks{kid, ke->keys.front().type(), "python"};
  ks.base_name = kn;
  ks.is_lvalue = true;
  ks.is_state_var = true;
  ks.is_static_lifetime = current_function.empty();
  symbol_table.add(ks);
  const symbol_exprt best_key = symbol_table.lookup_ref(kid).symbol_expr();
  pending_checks.push_back(code_frontend_assignt{best_key, ke->keys.front()});
  for(std::size_t i = 1; i < ke->capacity; ++i)
  {
    const exprt &k = ke->keys[i];
    const auto better = is_max ? python_order_compare("Lt", best_key, k, loc)
                               : python_order_compare("Lt", k, best_key, loc);
    if(!better.has_value())
      return {};
    code_blockt take;
    take.add(code_frontend_assignt{best, from_integer(i, len_t)});
    take.add(code_frontend_assignt{best_key, k});
    pending_checks.push_back(code_ifthenelset{
      and_exprt{
        binary_relation_exprt{from_integer(i, len_t), ID_lt, ke->length},
        *better},
      std::move(take)});
  }
  return exprt{index_exprt{data, best}};
}
