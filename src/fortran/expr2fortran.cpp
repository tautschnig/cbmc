/*******************************************************************\

Module: Fortran Language

Author: Kiro

\*******************************************************************/

/// \file
/// Printing expressions and types in Fortran notation.

#include "expr2fortran.h"

#include <util/arith_tools.h>
#include <util/bitvector_types.h>
#include <util/c_types.h>
#include <util/format_expr.h>
#include <util/format_type.h>
#include <util/ieee_float.h>
#include <util/namespace.h>
#include <util/pointer_expr.h>
#include <util/std_code.h>
#include <util/std_expr.h>
#include <util/symbol.h>

#include <sstream>

namespace
{
class expr2fortrant
{
public:
  explicit expr2fortrant(const namespacet &_ns) : ns(_ns)
  {
  }

  std::string convert(const exprt &expr);
  std::string convert(const typet &type);

private:
  const namespacet &ns;

  /// \p expr, in parentheses unless it is a primary (F2023 R1001)
  std::string operand(const exprt &expr);
  std::string convert_constant(const constant_exprt &expr);
  std::string convert_symbol(const irep_idt &identifier);
  std::string call(const std::string &name, const exprt::operandst &arguments);
};
} // namespace

static bool is_primary(const exprt &expr)
{
  return expr.id() == ID_symbol || expr.id() == ID_constant ||
         expr.id() == ID_index || expr.id() == ID_array ||
         expr.id() == ID_typecast || expr.id() == ID_side_effect ||
         expr.id() == ID_if || expr.id() == ID_abs || expr.id() == ID_mod ||
         expr.id() == ID_complex || expr.id() == ID_complex_real ||
         expr.id() == ID_complex_imag || expr.id() == ID_address_of ||
         expr.id() == ID_dereference;
}

std::string expr2fortrant::operand(const exprt &expr)
{
  const std::string text = convert(expr);
  return is_primary(expr) ? text : "(" + text + ")";
}

std::string expr2fortrant::convert_symbol(const irep_idt &identifier)
{
  const symbolt *symbol = nullptr;
  if(!ns.lookup(identifier, symbol) && !symbol->pretty_name.empty())
    return id2string(symbol->pretty_name);
  return id2string(identifier);
}

std::string expr2fortrant::convert_constant(const constant_exprt &expr)
{
  const typet &type = expr.type();
  if(type.id() == ID_bool)
    return expr.is_true() ? ".TRUE." : ".FALSE.";
  if(type.id() == ID_c_bool)
  {
    const auto value = numeric_cast<mp_integer>(expr);
    if(value.has_value())
      return *value != 0 ? ".TRUE." : ".FALSE.";
  }
  if(type.id() == ID_signedbv || type.id() == ID_unsignedbv)
  {
    const auto value = numeric_cast<mp_integer>(expr);
    if(value.has_value())
      return integer2string(*value);
  }
  if(type.id() == ID_floatbv)
    return ieee_floatt{expr, ieee_floatt::ROUND_TO_EVEN}.to_ansi_c_string();
  if(type.id() == ID_pointer && expr.is_null_pointer())
    return "NULL()";
  return format_to_string(expr);
}

std::string
expr2fortrant::call(const std::string &name, const exprt::operandst &arguments)
{
  std::string result = name + "(";
  for(std::size_t i = 0; i < arguments.size(); ++i)
  {
    if(i != 0)
      result += ", ";
    result += convert(arguments[i]);
  }
  return result + ")";
}

/// the operator of a binary or n-ary expression, if Fortran has one
static const char *binary_operator(const irep_idt &id)
{
  if(id == ID_plus)
    return " + ";
  if(id == ID_minus)
    return " - ";
  if(id == ID_mult)
    return " * ";
  if(id == ID_div)
    return " / ";
  if(id == ID_equal)
    return " == ";
  if(id == ID_notequal)
    return " /= ";
  if(id == ID_lt)
    return " < ";
  if(id == ID_le)
    return " <= ";
  if(id == ID_gt)
    return " > ";
  if(id == ID_ge)
    return " >= ";
  if(id == ID_and)
    return " .AND. ";
  if(id == ID_or)
    return " .OR. ";
  return nullptr;
}

std::string expr2fortrant::convert(const exprt &expr)
{
  const irep_idt &id = expr.id();
  if(id == ID_constant)
    return convert_constant(to_constant_expr(expr));
  if(id == ID_symbol)
    return convert_symbol(to_symbol_expr(expr).get_identifier());
  if(id == ID_array)
  {
    // a CHARACTER value, if its elements are constant bytes
    const typet &element = to_array_type(expr.type()).element_type();
    bool is_text = element == unsignedbv_typet{8};
    std::string text;
    for(const auto &op : expr.operands())
    {
      const auto c = op.is_constant() ? numeric_cast<mp_integer>(op)
                                      : std::optional<mp_integer>{};
      if(!c.has_value() || *c < 32 || *c > 126)
      {
        is_text = false;
        break;
      }
      text += static_cast<char>(c->to_long());
      if(text.back() == '\'')
        text += '\'';
    }
    if(is_text)
      return "'" + text + "'";
    std::string result = "[";
    for(std::size_t i = 0; i < expr.operands().size(); ++i)
      result += (i == 0 ? "" : ", ") + convert(expr.operands()[i]);
    return result + "]";
  }
  if(const char *op = binary_operator(id))
  {
    if(expr.operands().size() >= 2)
    {
      std::string result = operand(expr.operands()[0]);
      for(std::size_t i = 1; i < expr.operands().size(); ++i)
        result += op + operand(expr.operands()[i]);
      return result;
    }
  }
  if(id == ID_unary_minus)
    return "-" + operand(to_unary_minus_expr(expr).op());
  if(id == ID_not)
    return ".NOT. " + operand(to_not_expr(expr).op());
  if(id == ID_index)
  {
    const auto &index = to_index_expr(expr);
    return operand(index.array()) + "[" + convert(index.index()) + "]";
  }
  if(id == ID_dereference)
  {
    // a dummy argument is referenced by its name
    const exprt &pointer = to_dereference_expr(expr).pointer();
    if(pointer.id() == ID_symbol)
      return convert(pointer);
    return "*" + operand(pointer);
  }
  if(id == ID_address_of)
    return "LOC(" + convert(to_address_of_expr(expr).object()) + ")";
  if(id == ID_typecast)
  {
    const exprt &op = to_typecast_expr(expr).op();
    const typet &type = expr.type();
    const auto width = [&type]()
    { return std::to_string(to_bitvector_type(type).get_width() / 8); };
    if(type.id() == ID_signedbv)
      return "INT(" + convert(op) + ", " + width() + ")";
    if(type.id() == ID_floatbv)
      return "REAL(" + convert(op) + ", " + width() + ")";
    if(type.id() == ID_bool || type.id() == ID_c_bool)
      return convert(op);
    return convert(op);
  }
  if(id == ID_complex && expr.operands().size() == 2)
    return "(" + convert(expr.operands()[0]) + ", " +
           convert(expr.operands()[1]) + ")";
  if(id == ID_complex_real)
    return call("REAL", expr.operands());
  if(id == ID_complex_imag)
    return call("AIMAG", expr.operands());
  if(id == ID_mod)
    return call("MOD", expr.operands());
  if(id == ID_abs)
    return call("ABS", expr.operands());
  if(id == ID_if)
  {
    const auto &if_expr = to_if_expr(expr);
    return "MERGE(" + convert(if_expr.true_case()) + ", " +
           convert(if_expr.false_case()) + ", " + convert(if_expr.cond()) + ")";
  }
  if(id == ID_side_effect)
  {
    const auto &side_effect = to_side_effect_expr(expr);
    if(side_effect.get_statement() == ID_function_call)
    {
      const auto &function_call = to_side_effect_expr_function_call(expr);
      return call(convert(function_call.function()), function_call.arguments());
    }
  }
  return format_to_string(expr);
}

std::string expr2fortrant::convert(const typet &type)
{
  const irep_idt &id = type.id();
  if(id == ID_signedbv)
    return "INTEGER(" + std::to_string(to_signedbv_type(type).get_width() / 8) +
           ")";
  if(id == ID_floatbv)
    return "REAL(" + std::to_string(to_floatbv_type(type).get_width() / 8) +
           ")";
  if(id == ID_complex)
  {
    return "COMPLEX(" +
           std::to_string(
             to_floatbv_type(to_complex_type(type).subtype()).get_width() / 8) +
           ")";
  }
  if(id == ID_c_bool)
    return "LOGICAL(" + std::to_string(to_c_bool_type(type).get_width() / 8) +
           ")";
  if(id == ID_bool)
    return "LOGICAL";
  if(id == ID_array)
  {
    const auto &array = to_array_type(type);
    const std::string size =
      array.size().is_constant() ? convert(array.size()) : "*";
    if(array.element_type() == unsignedbv_typet{8})
      return "CHARACTER(LEN=" + size + ")";
    return convert(array.element_type()) + ", DIMENSION(" + size + ")";
  }
  if(id == ID_pointer)
    return "POINTER TO " + convert(to_pointer_type(type).base_type());
  if(id == ID_empty)
    return "";
  return format_to_string(type);
}

std::string expr2fortran(const exprt &expr, const namespacet &ns)
{
  return expr2fortrant{ns}.convert(expr);
}

std::string type2fortran(const typet &type, const namespacet &ns)
{
  return expr2fortrant{ns}.convert(type);
}
