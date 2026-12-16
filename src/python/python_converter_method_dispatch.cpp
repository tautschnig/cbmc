/*******************************************************************\

Module: Python front end: method calls of built-in types

Author: Kiro

\*******************************************************************/

/// \file
/// Python front end: the results of the methods of the built-in types
/// (library "Built-in Types": list, dict, set, bytearray).

#include <util/arith_tools.h>
#include <util/std_code.h>

#include "python_converter.h"
#include "python_value_type.h"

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
