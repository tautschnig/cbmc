/*******************************************************************\

Module: Performance findings: helpers for expressions and instructions

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings: helpers for expressions and instructions

#include "perf_util.h"

#include <util/arith_tools.h>
#include <util/expr_util.h>
#include <util/find_symbols.h>
#include <util/namespace.h>
#include <util/pointer_expr.h>
#include <util/std_code.h>
#include <util/std_expr.h>
#include <util/string_constant.h>
#include <util/symbol.h>

#include <set>

irep_idt perf_callee_name(const exprt &function)
{
  const exprt &f = skip_typecast(function);
  if(f.id() == ID_symbol)
    return to_symbol_expr(f).identifier();
  if(f.id() == ID_dereference)
  {
    const exprt &pointer = skip_typecast(to_dereference_expr(f).pointer());
    if(pointer.id() == ID_symbol)
      return to_symbol_expr(pointer).identifier();
  }
  return irep_idt{};
}

const exprt &perf_lhs_root(const exprt &lhs)
{
  const exprt *result = &lhs;
  while(true)
  {
    if(result->id() == ID_member)
      result = &to_member_expr(*result).struct_op();
    else if(result->id() == ID_index)
      result = &to_index_expr(*result).array();
    else if(result->id() == ID_typecast)
      result = &to_typecast_expr(*result).op();
    else
      return *result;
  }
}

std::optional<irep_idt> perf_pointer_base(const exprt &pointer)
{
  const exprt &p = skip_typecast(pointer);
  if(p.id() == ID_symbol)
    return to_symbol_expr(p).identifier();
  if(p.id() == ID_plus || p.id() == ID_minus)
  {
    for(const auto &op : p.operands())
    {
      if(op.type().id() == ID_pointer)
        return perf_pointer_base(op);
    }
    return {};
  }
  if(p.id() == ID_address_of)
  {
    const exprt &root = perf_lhs_root(to_address_of_expr(p).object());
    if(root.id() == ID_symbol)
      return to_symbol_expr(root).identifier();
  }
  return {};
}

std::optional<std::string> perf_string_literal(const exprt &expr)
{
  const exprt &e = skip_typecast(expr);
  if(e.id() != ID_address_of)
    return {};
  const exprt &object = to_address_of_expr(e).object();
  const exprt &array =
    object.id() == ID_index ? to_index_expr(object).array() : object;
  if(array.id() == ID_string_constant)
    return id2string(to_string_constant(array).value());
  return {};
}

void perf_collect_dereferences(
  const exprt &expr,
  std::vector<exprt> &dereferences)
{
  if(expr.id() == ID_dereference)
    dereferences.push_back(to_dereference_expr(expr).pointer());
  for(const auto &op : expr.operands())
    perf_collect_dereferences(op, dereferences);
}

std::vector<exprt> perf_read_expressions(const goto_programt::instructiont &i)
{
  std::vector<exprt> result;
  auto add_lhs = [&result](const exprt &lhs)
  {
    // The sub-expressions of an lhs, other than the written object itself,
    // are read (indices, pointers that are dereferenced).
    if(lhs.id() == ID_index)
    {
      result.push_back(to_index_expr(lhs).index());
      if(to_index_expr(lhs).array().id() != ID_symbol)
        result.push_back(to_index_expr(lhs).array());
    }
    else if(lhs.id() == ID_member)
    {
      if(to_member_expr(lhs).struct_op().id() != ID_symbol)
        result.push_back(to_member_expr(lhs).struct_op());
    }
    else if(lhs.id() == ID_dereference)
      result.push_back(to_dereference_expr(lhs).pointer());
    else if(lhs.id() != ID_symbol && lhs.is_not_nil())
      result.push_back(lhs);
  };
  if(i.is_assign())
  {
    add_lhs(i.assign_lhs());
    result.push_back(i.assign_rhs());
  }
  else if(i.is_function_call())
  {
    add_lhs(i.call_lhs());
    result.push_back(i.call_function());
    for(const auto &argument : i.call_arguments())
      result.push_back(argument);
  }
  else if(i.has_condition())
    result.push_back(i.condition());
  else if(i.is_set_return_value())
    result.push_back(i.return_value());
  else if(i.is_other())
    result.push_back(i.get_other());
  return result;
}

std::string perf_line_of(const goto_programt::instructiont &instruction)
{
  const irep_idt &line = instruction.source_location().get_line();
  return line.empty() ? std::string{} : " (line " + id2string(line) + ")";
}

bool perf_reads(
  const goto_programt::instructiont &instruction,
  const irep_idt &id)
{
  for(const auto &expr : perf_read_expressions(instruction))
  {
    if(has_symbol_expr(expr, id, false))
      return true;
  }
  return false;
}

bool perf_kills(
  const goto_programt::instructiont &instruction,
  const irep_idt &id)
{
  if(instruction.is_assign())
  {
    const exprt &lhs = instruction.assign_lhs();
    return lhs.id() == ID_symbol && to_symbol_expr(lhs).identifier() == id;
  }
  if(instruction.is_function_call())
  {
    const exprt &lhs = instruction.call_lhs();
    return lhs.id() == ID_symbol && to_symbol_expr(lhs).identifier() == id;
  }
  if(instruction.is_decl())
    return instruction.decl_symbol().identifier() == id;
  if(instruction.is_dead())
    return instruction.dead_symbol().identifier() == id;
  return false;
}

bool perf_scales_variable(const exprt &expr)
{
  // `x + x`, also `x + (x ? x : c)` (doubling from an initial size), and as
  // a checked addition (`ckd_add(&x, x, x)`, `__builtin_add_overflow`).
  if(
    (expr.id() == ID_plus || expr.id() == ID_overflow_result_plus) &&
    expr.operands().size() >= 2)
  {
    auto doubled = [](const exprt &x, const exprt &y)
    {
      const exprt &a = skip_typecast(x);
      const exprt &b = skip_typecast(y);
      if(a.is_constant() || find_symbols(a).empty())
        return false;
      if(a == b)
        return true;
      return b.id() == ID_if &&
             (skip_typecast(to_if_expr(b).true_case()) == a ||
              skip_typecast(to_if_expr(b).false_case()) == a);
    };
    if(
      doubled(expr.operands()[0], expr.operands()[1]) ||
      doubled(expr.operands()[1], expr.operands()[0]))
    {
      return true;
    }
  }
  // `x + x / 2` or `x + (x + 1) / 2`: growth by half.
  if(expr.id() == ID_plus && expr.operands().size() == 2)
  {
    for(std::size_t i = 0; i < 2; ++i)
    {
      const exprt &x = skip_typecast(expr.operands()[i]);
      const exprt &part = skip_typecast(expr.operands()[1 - i]);
      if(part.id() != ID_div || part.operands().size() != 2)
        continue;
      const auto divisor =
        numeric_cast<mp_integer>(skip_typecast(to_div_expr(part).op1()));
      const auto symbols = find_symbols(x);
      if(
        divisor.has_value() && *divisor >= 2 && *divisor <= 4 &&
        !symbols.empty() && find_symbols(to_div_expr(part).op0()) == symbols)
      {
        return true;
      }
    }
  }
  if(expr.id() == ID_mult || expr.id() == ID_shl)
  {
    bool has_variable = false;
    bool has_factor = expr.id() == ID_shl;
    for(const auto &op : expr.operands())
    {
      const exprt &o = skip_typecast(op);
      if(o.is_constant())
      {
        const auto value = numeric_cast<mp_integer>(o);
        has_factor |= value.has_value() && *value >= 2 && *value <= 4 &&
                      o.find(ID_C_c_sizeof_type).is_nil();
      }
      else if(!find_symbols(o).empty())
        has_variable = true;
    }
    if(has_variable && has_factor)
      return true;
  }
  for(const auto &op : expr.operands())
  {
    if(perf_scales_variable(op))
      return true;
  }
  return false;
}

bool perf_does_not_return(
  const goto_programt::instructiont &call,
  const namespacet &ns)
{
  const exprt &function = call.call_function();
  if(function.id() != ID_symbol)
    return false;
  const irep_idt &name = to_symbol_expr(function).identifier();
  static const std::set<std::string> library = {
    "abort",
    "exit",
    "_exit",
    "_Exit",
    "quick_exit",
    "longjmp",
    "siglongjmp",
    "_longjmp",
    "__longjmp_chk",
    "__assert_fail",
    "__assert",
    "err",
    "errx",
    "verr",
    "verrx",
    "pthread_exit"};
  if(library.count(id2string(name)) != 0)
    return true;
  const symbolt *symbol = nullptr;
  if(ns.lookup(name, symbol))
    return false;
  // (the C front end records `_Noreturn` and `__attribute__((noreturn))`
  // on the return type)
  return symbol->type.get_bool(ID_C_noreturn) ||
         (symbol->type.id() == ID_code &&
          to_code_type(symbol->type).return_type().get_bool(ID_C_noreturn));
}

/// \return true if \p expr is the constant 0 (through casts)
static bool constant_zero(const exprt &expr)
{
  const exprt &e = skip_typecast(expr);
  return e.is_constant() && e.is_zero();
}

bool perf_advanced_pointer(const exprt &destination, const exprt &source)
{
  const exprt &d = skip_typecast(destination);
  const exprt &s = skip_typecast(source);
  if(s.id() == ID_plus && s.operands().size() == 2)
  {
    return skip_typecast(to_plus_expr(s).op0()) == d &&
           !constant_zero(to_plus_expr(s).op1());
  }
  if(s.id() != ID_address_of || to_address_of_expr(s).object().id() != ID_index)
    return false;
  const index_exprt &source_index =
    to_index_expr(to_address_of_expr(s).object());
  if(constant_zero(source_index.index()))
    return false;
  // `&b[k]` with destination `b` (a pointer) or `&b[0]` (an array)
  if(skip_typecast(source_index.array()) == d)
    return true;
  if(d.id() != ID_address_of || to_address_of_expr(d).object().id() != ID_index)
    return false;
  const index_exprt &destination_index =
    to_index_expr(to_address_of_expr(d).object());
  return destination_index.array() == source_index.array() &&
         constant_zero(destination_index.index());
}
