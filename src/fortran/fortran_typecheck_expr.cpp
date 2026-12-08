/*******************************************************************\

Module: Fortran Type Checking and Conversion

Author: Kiro

\*******************************************************************/

/// \file
/// Fortran type checking: expressions (F2023 clause 10) and intrinsic
/// procedures (clause 16).

#include <util/arith_tools.h>
#include <util/bitvector_expr.h>
#include <util/c_types.h>
#include <util/cprover_prefix.h>
#include <util/expr_util.h>
#include <util/floatbv_expr.h>
#include <util/ieee_float.h>
#include <util/mathematical_types.h>
#include <util/pointer_expr.h>
#include <util/simplify_expr.h>
#include <util/std_expr.h>
#include <util/std_types.h>
#include <util/symbol.h>

#include "fortran_typecheck.h"

#include <algorithm>

/// the kind of an INTEGER, REAL or LOGICAL type: its size in bytes; of
/// a COMPLEX type, that of its parts
static std::size_t kind_of(const typet &type)
{
  if(type.id() == ID_complex)
    return kind_of(to_complex_type(type).subtype());
  return to_bitvector_type(type).get_width() / 8;
}

exprt fortran_typecheckt::to_bool(const exprt &value)
{
  if(value.type().id() == ID_bool)
    return value;
  if(value.type().id() == ID_c_bool)
    return typecast_exprt{value, bool_typet{}};
  error(value.source_location(), "a logical value is required");
}

exprt fortran_typecheckt::convert_to(const exprt &value, const typet &type)
{
  if(value.type() == type)
    return value;
  const typet &from = value.type();
  if(is_character(type))
  {
    return character_value(
      value,
      numeric_cast_v<std::size_t>(
        to_constant_expr(to_array_type(type).size())));
  }
  if(is_logical(type))
  {
    if(!is_logical(from))
      error(value.source_location(), "a logical value is required");
    return typecast_exprt{value, type};
  }
  if(is_numeric(type) && is_numeric(from))
  {
    // F2023 Table 10.10: a COMPLEX value from its parts; another type
    // from the real part
    if(is_complex(type))
    {
      const typet &part = to_complex_type(type).subtype();
      exprt result = complex_exprt{
        is_complex(from) ? convert_to(complex_real_exprt{value}, part)
                         : convert_to(value, part),
        is_complex(from) ? convert_to(complex_imag_exprt{value}, part)
                         : from_integer(0, part),
        to_complex_type(type)};
      result.add_source_location() = value.source_location();
      return result;
    }
    if(is_complex(from))
      return convert_to(complex_real_exprt{value}, type);
    return typecast_exprt{value, type};
  }
  error(value.source_location(), "incompatible types in conversion");
}

typet fortran_typecheckt::numeric_result_type(
  const typet &a,
  const typet &b,
  const source_locationt &location)
{
  if(!is_numeric(a) || !is_numeric(b))
    error(location, "a numeric operand is required");
  // F2023 Table 10.2: INTEGER < REAL < COMPLEX; within a type, the
  // larger kind, where the kind of a COMPLEX type is that of its parts
  if(is_complex(a) || is_complex(b))
  {
    std::size_t kind = 0;
    for(const typet *t : {&a, &b})
    {
      if(!is_integer(*t))
        kind = std::max(kind, kind_of(*t));
    }
    return complex_type(kind);
  }
  if(is_real(a) && is_real(b))
    return kind_of(a) >= kind_of(b) ? a : b;
  if(is_real(a))
    return a;
  if(is_real(b))
    return b;
  return kind_of(a) >= kind_of(b) ? a : b;
}

std::optional<mp_integer>
fortran_typecheckt::integer_constant(const fortran_exprt &expr)
{
  exprt value = simplify_expr(convert_expr(expr), ns);
  if(!is_integer(value.type()))
    return {};
  return numeric_cast<mp_integer>(value);
}

/// whether \p value is a constant or an array of constants
static bool is_constant_value(const exprt &value)
{
  if(value.is_constant())
    return true;
  if(value.id() != ID_array && value.id() != ID_complex)
    return false;
  for(const auto &element : value.operands())
  {
    if(!element.is_constant())
      return false;
  }
  return true;
}

exprt fortran_typecheckt::constant_value(const fortran_exprt &expr)
{
  exprt value = simplify_expr(convert_expr(expr), ns);
  if(!is_constant_value(value))
    error(expr.location, "a constant expression is required");
  return value;
}

exprt fortran_typecheckt::character_value(
  const exprt &value,
  std::size_t length)
{
  if(!is_character(value.type()))
    error(value.source_location(), "a CHARACTER value is required");
  const auto value_length =
    numeric_cast<mp_integer>(to_array_type(value.type()).size());
  CHECK_RETURN(value_length.has_value());
  if(*value_length == length)
    return value;
  // F2023 10.2.1.3p10: truncated, or padded with blanks
  const typet type = character_type(length);
  array_exprt result{{}, to_array_type(type)};
  for(std::size_t i = 0; i < length; ++i)
  {
    if(i >= *value_length)
      result.operands().push_back(from_integer(' ', unsignedbv_typet{8}));
    else if(value.id() == ID_array)
      result.operands().push_back(value.operands()[i]);
    else
    {
      result.operands().push_back(index_exprt{
        value, from_integer(i, integer_type(8)), unsignedbv_typet{8}});
    }
  }
  result.add_source_location() = value.source_location();
  return std::move(result);
}

std::size_t fortran_typecheckt::character_length(const typet &type)
{
  return numeric_cast_v<std::size_t>(
    to_constant_expr(to_array_type(type).size()));
}

exprt fortran_typecheckt::character_at(const exprt &value, const exprt &index)
{
  if(value.id() == ID_array && index.is_constant())
  {
    const auto i = numeric_cast<mp_integer>(index);
    if(i.has_value() && *i >= 0 && *i < value.operands().size())
      return value.operands()[numeric_cast_v<std::size_t>(*i)];
  }
  const exprt typed_index = index.type() == integer_type(8)
                              ? index
                              : exprt{typecast_exprt{index, integer_type(8)}};
  return index_exprt{value, typed_index, unsignedbv_typet{8}};
}

exprt fortran_typecheckt::character_relation(
  const exprt &lhs,
  const irep_idt &relation,
  const exprt &rhs)
{
  const std::size_t length =
    std::max(character_length(lhs.type()), character_length(rhs.type()));
  const exprt a = character_value(lhs, length);
  const exprt b = character_value(rhs, length);
  auto at = [](const exprt &value, std::size_t i)
  { return character_at(value, from_integer(i, integer_type(8))); };
  if(relation == ID_equal || relation == ID_notequal)
  {
    exprt::operandst equal;
    for(std::size_t i = 0; i < length; ++i)
      equal.push_back(equal_exprt{at(a, i), at(b, i)});
    const exprt all = conjunction(equal);
    return relation == ID_equal ? all : exprt{not_exprt{all}};
  }
  // less(x, y): x precedes y in the collating sequence
  auto less = [&](const exprt &x, const exprt &y)
  {
    exprt result = false_exprt{};
    for(std::size_t i = length; i-- > 0;)
    {
      result = or_exprt{
        binary_relation_exprt{at(x, i), ID_lt, at(y, i)},
        and_exprt{equal_exprt{at(x, i), at(y, i)}, result}};
    }
    return result;
  };
  if(relation == ID_lt)
    return less(a, b);
  if(relation == ID_gt)
    return less(b, a);
  if(relation == ID_le)
    return not_exprt{less(b, a)};
  return not_exprt{less(a, b)};
}

bool fortran_typecheckt::is_substring(const fortran_exprt &expr)
{
  return expr.kind == fortran_exprt::kindt::SUBSTRING ||
         (expr.kind == fortran_exprt::kindt::PART_REF &&
          expr.operands.size() == 2 &&
          expr.operands[1]->kind == fortran_exprt::kindt::RANGE);
}

const fortran_exprt &
fortran_typecheckt::substring_parent(const fortran_exprt &expr)
{
  return *expr.operands[0];
}

std::pair<exprt, std::size_t> fortran_typecheckt::substring_range(
  const exprt &string,
  const fortran_exprt &range,
  const source_locationt &location)
{
  if(!is_character(string.type()))
    error(location, "a substring requires a CHARACTER variable");
  if(range.operands[2])
    error(location, "a substring has no stride");
  const std::size_t length = character_length(string.type());
  const exprt first =
    range.operands[0]
      ? convert_to(convert_expr(*range.operands[0]), integer_type(8))
      : from_integer(1, integer_type(8));
  const exprt last =
    range.operands[1]
      ? convert_to(convert_expr(*range.operands[1]), integer_type(8))
      : from_integer(length, integer_type(8));
  const exprt count = simplify_expr(
    plus_exprt{minus_exprt{last, first}, from_integer(1, integer_type(8))}, ns);
  const auto n = numeric_cast<mp_integer>(count);
  if(!n.has_value())
    error(location, "substrings of variable length are not supported yet");
  return {
    simplify_expr(first, ns), *n < 0 ? 0 : numeric_cast_v<std::size_t>(*n)};
}

// ---- literals ----

/// the value of a REAL literal (R714): digits, a decimal point, and an
/// exponent letter E, D or Q
static exprt real_literal(
  const std::string &text,
  const typet &type,
  const source_locationt &location)
{
  mp_integer significand = 0;
  mp_integer exponent = 0;
  std::size_t i = 0;
  bool after_point = false;
  for(; i < text.size(); ++i)
  {
    const char c = text[i];
    if(c >= '0' && c <= '9')
    {
      significand = significand * 10 + (c - '0');
      if(after_point)
        exponent -= 1;
    }
    else if(c == '.')
      after_point = true;
    else
      break;
  }
  if(i < text.size() && (text[i] == 'e' || text[i] == 'd' || text[i] == 'q'))
  {
    ++i;
    bool negative = false;
    if(i < text.size() && (text[i] == '+' || text[i] == '-'))
      negative = text[i++] == '-';
    mp_integer e = 0;
    for(; i < text.size() && text[i] >= '0' && text[i] <= '9'; ++i)
      e = e * 10 + (text[i] - '0');
    exponent += negative ? -e : e;
  }
  ieee_floatt value{to_floatbv_type(type), ieee_floatt::ROUND_TO_EVEN};
  value.from_base10(significand, exponent);
  exprt result = value.to_expr();
  result.add_source_location() = location;
  return result;
}

exprt fortran_typecheckt::convert_literal(const fortran_exprt &expr)
{
  using kt = fortran_exprt::kindt;
  std::size_t kind = 0;
  if(!expr.kind_param.empty())
  {
    if(std::isdigit(static_cast<unsigned char>(expr.kind_param[0])))
      kind = std::stoul(expr.kind_param);
    else
    {
      entityt &constant = lookup(expr.kind_param, expr.location);
      if(constant.kind != entityt::kindt::CONSTANT)
        error(expr.location, "kind parameter is not a named constant");
      kind = numeric_cast_v<std::size_t>(to_constant_expr(constant.value));
    }
  }

  switch(expr.kind)
  {
  case kt::INTEGER_LITERAL:
  {
    const typet type = integer_type(kind == 0 ? 4 : kind);
    const mp_integer value = string2integer(expr.text);
    const auto &bv = to_signedbv_type(type);
    if(value > bv.largest())
      error(expr.location, "integer literal too large for its kind");
    exprt result = from_integer(value, type);
    result.add_source_location() = expr.location;
    return result;
  }
  case kt::REAL_LITERAL:
  {
    std::size_t real_kind = kind;
    if(real_kind == 0)
    {
      real_kind = 4;
      if(expr.text.find('d') != std::string::npos)
        real_kind = 8;
      else if(expr.text.find('q') != std::string::npos)
        real_kind = 16;
    }
    return real_literal(expr.text, real_type(real_kind), expr.location);
  }
  case kt::LOGICAL_LITERAL:
  {
    exprt result =
      expr.text == "true" ? exprt{true_exprt{}} : exprt{false_exprt{}};
    result.add_source_location() = expr.location;
    return result;
  }
  case kt::COMPLEX_LITERAL:
  {
    // F2023 7.4.3.3: the kind of the part with the greater precision
    exprt real = constant_value(*expr.operands[0]);
    exprt imag = constant_value(*expr.operands[1]);
    std::size_t complex_kind = 4;
    for(const exprt *part : {&real, &imag})
    {
      if(!is_integer(part->type()) && !is_real(part->type()))
        error(expr.location, "the parts of a complex literal are numbers");
      if(is_real(part->type()))
        complex_kind = std::max(complex_kind, kind_of(part->type()));
    }
    const typet part_type = real_type(complex_kind);
    exprt result = complex_exprt{
      simplify_expr(convert_to(real, part_type), ns),
      simplify_expr(convert_to(imag, part_type), ns),
      to_complex_type(complex_type(complex_kind))};
    result.add_source_location() = expr.location;
    return result;
  }
  case kt::CHARACTER_LITERAL:
  {
    if(kind > 1)
      error(expr.location, "CHARACTER kinds other than 1 are not supported");
    const typet type = character_type(expr.text.size());
    array_exprt result{{}, to_array_type(type)};
    for(const char c : expr.text)
    {
      result.operands().push_back(
        from_integer(static_cast<unsigned char>(c), unsignedbv_typet{8}));
    }
    result.add_source_location() = expr.location;
    return std::move(result);
  }
  case kt::UNSIGNED_LITERAL:
  case kt::BOZ_LITERAL:
  case kt::HOLLERITH_LITERAL:
  case kt::NAME:
  case kt::PART_REF:
  case kt::COMPONENT:
  case kt::SUBSTRING:
  case kt::BINARY:
  case kt::UNARY:
  case kt::PAREN:
  case kt::ARRAY_CONSTRUCTOR:
  case kt::IMPLIED_DO:
  case kt::RANGE:
  case kt::KEYWORD:
  case kt::ALT_RETURN:
  case kt::STAR:
  case kt::IMAGE_SELECTOR:
    break;
  }
  error(expr.location, "unsupported literal");
}

// ---- names, designators and array elements ----

bool fortran_typecheckt::has_own_storage(const entityt &entity)
{
  return !entity.is_dummy && entity.storage.empty();
}

exprt fortran_typecheckt::address_of_entity(
  entityt &entity,
  const source_locationt &location)
{
  exprt result;
  if(!entity.storage.empty())
  {
    // the object in the bytes of its common block
    if(entity.type.is_nil())
      entity.type = implicit_type(entity.name, entity.location);
    const symbolt &block = ns.lookup(entity.storage);
    result = typecast_exprt{
      address_of_exprt{index_exprt{
        symbol_expr(block, location),
        from_integer(entity.storage_offset, integer_type(8)),
        unsignedbv_typet{8}}},
      pointer_type(entity.type)};
  }
  else
  {
    const symbolt &symbol = variable_symbol(entity);
    if(entity.is_dummy)
      result = symbol_expr(symbol, location);
    else if(!entity.dimensions.empty())
    {
      result = address_of_exprt{index_exprt{
        symbol_expr(symbol, location),
        from_integer(0, integer_type(8)),
        entity.type}};
    }
    else
      result = address_of_exprt{symbol_expr(symbol, location)};
  }
  result.add_source_location() = location;
  return result;
}

exprt fortran_typecheckt::element_at(
  entityt &entity,
  const exprt &offset,
  const source_locationt &location)
{
  exprt result;
  const exprt index = offset.type() == integer_type(8)
                        ? offset
                        : exprt{typecast_exprt{offset, integer_type(8)}};
  if(has_own_storage(entity))
  {
    result = index_exprt{
      symbol_expr(variable_symbol(entity), location), index, entity.type};
  }
  else
  {
    result =
      dereference_exprt{plus_exprt{address_of_entity(entity, location), index}};
  }
  result.add_source_location() = location;
  return result;
}

exprt fortran_typecheckt::with_checks(
  exprt value,
  code_blockt setup,
  const std::vector<checkt> &conditions,
  const source_locationt &location)
{
  code_blockt block = std::move(setup);
  for(const auto &check : conditions)
  {
    const exprt condition = simplify_expr(check.condition, ns);
    if(condition.is_true())
      continue;
    code_assertt assertion{condition};
    source_locationt annotated = location;
    annotated.set_function(unit.function);
    annotated.set_property_class(check.property_class);
    annotated.set_comment(check.description);
    assertion.add_source_location() = annotated;
    block.add(std::move(assertion));
  }
  if(block.statements().empty())
    return value;
  // a statement expression: the setup, the assertions, then the value
  const typet type = value.type();
  code_expressiont result_code{std::move(value)};
  result_code.add_source_location() = location;
  block.add(std::move(result_code));
  block.add_source_location() = location;
  side_effect_exprt result{ID_statement_expression, type, location};
  result.add_to_operands(std::move(block));
  return std::move(result);
}

exprt fortran_typecheckt::scalar_designator(
  entityt &entity,
  const source_locationt &location)
{
  exprt result =
    has_own_storage(entity)
      ? exprt{symbol_expr(variable_symbol(entity), location)}
      : exprt{dereference_exprt{address_of_entity(entity, location)}};
  result.add_source_location() = location;
  return result;
}

exprt fortran_typecheckt::array_element(
  entityt &entity,
  const fortran_exprt &part_ref,
  const source_locationt &location)
{
  const std::size_t rank = entity.dimensions.size();
  if(part_ref.operands.size() - 1 != rank)
    error(
      location, "array '" + entity.name + "' has rank " + std::to_string(rank));
  // column-major order (F2023 9.5.3.2): the first subscript varies
  // fastest
  exprt offset = from_integer(0, integer_type());
  exprt stride = from_integer(1, integer_type());
  // F2023 9.5.3.1: each subscript within the bounds of its dimension;
  // a subscript with side effects is evaluated once, into a temporary
  code_blockt setup;
  std::vector<checkt> bounds;
  for(std::size_t k = 0; k < rank; ++k)
  {
    const fortran_exprt &subscript = *part_ref.operands[k + 1];
    if(subscript.kind == fortran_exprt::kindt::RANGE)
      error(subscript.location, "array sections are not supported yet");
    exprt value = convert_to(convert_expr(subscript), integer_type());
    const dimensiont &d = entity.dimensions[k];
    if(checks.bounds)
    {
      if(has_subexpr(value, ID_side_effect))
      {
        const symbol_exprt once = new_temporary(value.type(), location);
        setup.add(assign(once, value, location));
        value = once;
      }
      const std::string dimension = std::to_string(k + 1);
      bounds.push_back(
        {binary_relation_exprt{value, ID_ge, d.lower},
         "array bounds",
         "array '" + entity.name + "' lower bound in dimension " + dimension});
      if(d.upper.is_not_nil())
      {
        bounds.push_back(
          {binary_relation_exprt{value, ID_le, d.upper},
           "array bounds",
           "array '" + entity.name + "' upper bound in dimension " +
             dimension});
      }
    }
    offset =
      plus_exprt{offset, mult_exprt{minus_exprt{value, d.lower}, stride}};
    if(k + 1 < rank)
    {
      const exprt extent = plus_exprt{
        minus_exprt{d.upper, d.lower}, from_integer(1, integer_type())};
      stride = mult_exprt{stride, extent};
    }
  }
  return element_at(
    entity,
    with_checks(simplify_expr(offset, ns), std::move(setup), bounds, location),
    location);
}

exprt fortran_typecheckt::convert_designator(const fortran_exprt &expr)
{
  using kt = fortran_exprt::kindt;
  if(expr.kind == kt::NAME)
  {
    entityt &entity = lookup(expr.text, expr.location);
    if(entity.kind == entityt::kindt::CONSTANT)
      error(expr.location, "a named constant cannot be defined");
    if(!entity.dimensions.empty())
      error(expr.location, "whole-array assignment is not supported yet");
    if(
      entity.kind != entityt::kindt::UNKNOWN &&
      entity.kind != entityt::kindt::VARIABLE)
    {
      error(expr.location, "'" + expr.text + "' is not a variable");
    }
    return scalar_designator(entity, expr.location);
  }
  if(expr.kind == kt::PART_REF && expr.operands[0]->kind == kt::NAME)
  {
    entityt &entity = lookup(expr.operands[0]->text, expr.location);
    if(!entity.dimensions.empty())
      return array_element(entity, expr, expr.location);
  }
  error(expr.location, "a variable is required");
}

exprt fortran_typecheckt::convert_name(const fortran_exprt &expr)
{
  entityt &entity = lookup(expr.text, expr.location);
  switch(entity.kind)
  {
  case entityt::kindt::CONSTANT:
  {
    exprt result = entity.value;
    result.add_source_location() = expr.location;
    return result;
  }
  case entityt::kindt::UNKNOWN:
  case entityt::kindt::VARIABLE:
    return convert_designator(expr);
  case entityt::kindt::EXTERNAL:
  case entityt::kindt::INTRINSIC:
  case entityt::kindt::STATEMENT_FUNCTION:
    break;
  }
  error(expr.location, "'" + expr.text + "' is not a variable");
}

// ---- operators ----

exprt fortran_typecheckt::convert_unary(const fortran_exprt &expr)
{
  exprt operand = convert_expr(*expr.operands[0]);
  switch(expr.unary_op)
  {
  case fortran_unary_opt::PLUS:
    if(!is_numeric(operand.type()))
      error(expr.location, "a numeric operand is required");
    return operand;
  case fortran_unary_opt::MINUS:
  {
    if(!is_numeric(operand.type()))
      error(expr.location, "a numeric operand is required");
    exprt result = unary_minus_exprt{std::move(operand)};
    result.add_source_location() = expr.location;
    return result;
  }
  case fortran_unary_opt::NOT:
  {
    exprt result = not_exprt{to_bool(operand)};
    result.add_source_location() = expr.location;
    return result;
  }
  case fortran_unary_opt::DEFINED:
    break;
  }
  error(expr.location, "defined operators are not supported");
}

/// Creates, on first use, the function that computes `base ** exponent`
/// for an INTEGER exponent by repeated squaring (F2023 10.1.5.2.2).
static irep_idt power_function(
  symbol_table_baset &symbol_table,
  const typet &base_type,
  const typet &exponent_type,
  bool check_zero_base,
  const source_locationt &location)
{
  const bool is_complex = base_type.id() == ID_complex;
  const bool is_float = base_type.id() == ID_floatbv || is_complex;
  const std::string name =
    std::string{"__fortran_pow_"} +
    (is_complex ? "c"
     : is_float ? "r"
                : "i") +
    std::to_string(8 * kind_of(base_type)) + "_i" +
    std::to_string(to_bitvector_type(exponent_type).get_width());
  if(symbol_table.lookup(name) != nullptr)
    return name;

  auto parameter = [&](const std::string &base, const typet &type)
  {
    symbolt p{name + "::" + base, type, ID_fortran};
    p.base_name = base;
    p.is_parameter = true;
    p.is_lvalue = true;
    p.is_file_local = true;
    p.is_thread_local = true;
    p.location = location;
    symbol_table.add(p);
    code_typet::parametert result{type};
    result.set_identifier(p.name);
    result.set_base_name(base);
    return result;
  };
  code_typet type{
    {parameter("base", base_type), parameter("n", exponent_type)}, base_type};
  symbol_exprt base{name + "::base", base_type};
  base.add_source_location() = location;
  symbol_exprt n{name + "::n", exponent_type};
  n.add_source_location() = location;

  symbolt result_symbol{name + "::result", base_type, ID_fortran};
  result_symbol.base_name = "result";
  result_symbol.is_lvalue = true;
  result_symbol.is_file_local = true;
  result_symbol.is_thread_local = true;
  result_symbol.location = location;
  symbol_table.add(result_symbol);
  symbol_exprt result = result_symbol.symbol_expr();
  result.add_source_location() = location;

  exprt one = nil_exprt{};
  if(base_type.id() == ID_signedbv)
    one = from_integer(1, base_type);
  else if(base_type.id() == ID_floatbv)
    one = ieee_floatt::one(to_floatbv_type(base_type)).to_expr();
  else if(is_complex)
  {
    const auto &part = to_floatbv_type(to_complex_type(base_type).subtype());
    one = complex_exprt{
      ieee_floatt::one(part).to_expr(),
      ieee_floatt::zero(part).to_expr(),
      to_complex_type(base_type)};
  }
  const exprt zero_n = from_integer(0, exponent_type);
  const exprt one_n = from_integer(1, exponent_type);

  code_blockt body;
  body.add(code_frontend_declt{result});
  body.add(code_frontend_assignt{result, one});
  if(is_float)
  {
    // x ** -n is 1 / x ** n
    code_blockt invert;
    invert.add(code_frontend_assignt{base, div_exprt{one, base}});
    invert.add(code_frontend_assignt{n, unary_minus_exprt{n}});
    body.add(code_ifthenelset{binary_relation_exprt{n, ID_lt, zero_n}, invert});
  }
  else
  {
    // for a negative exponent, the integer quotient 1 / i ** -n
    // (F2023 10.1.5.2.2): 1 for i = 1, +-1 for i = -1, 0 otherwise
    code_blockt negative;
    if(check_zero_base)
    {
      // F2023 10.1.5.2.4: the result is not defined, as it would be a
      // division by zero
      code_assertt nonzero{notequal_exprt{base, from_integer(0, base_type)}};
      source_locationt annotated = location;
      annotated.set_function(name);
      annotated.set_property_class("division-by-zero");
      annotated.set_comment("INTEGER zero raised to a negative power");
      nonzero.add_source_location() = annotated;
      negative.add(std::move(nonzero));
    }
    const exprt minus_one = from_integer(-1, base_type);
    negative.add(code_frontend_returnt{if_exprt{
      equal_exprt{base, one},
      one,
      if_exprt{
        equal_exprt{base, minus_one},
        if_exprt{equal_exprt{bitand_exprt{n, one_n}, zero_n}, one, minus_one},
        from_integer(0, base_type)}}});
    body.add(
      code_ifthenelset{binary_relation_exprt{n, ID_lt, zero_n}, negative});
  }
  // while(n > 0) { if(n & 1) result *= base; base *= base; n >>= 1; }
  code_blockt loop_body;
  loop_body.add(code_ifthenelset{
    notequal_exprt{bitand_exprt{n, one_n}, zero_n},
    code_frontend_assignt{result, mult_exprt{result, base}}});
  loop_body.add(
    code_frontend_assignt{n, div_exprt{n, from_integer(2, exponent_type)}});
  code_blockt square;
  square.add(code_frontend_assignt{base, mult_exprt{base, base}});
  loop_body.add(
    code_ifthenelset{binary_relation_exprt{n, ID_gt, zero_n}, square});
  body.add(code_whilet{binary_relation_exprt{n, ID_gt, zero_n}, loop_body});
  body.add(code_frontend_returnt{result});

  symbolt function{name, type, ID_fortran};
  function.base_name = name;
  function.pretty_name = name;
  function.location = location;
  // each object file has its own copy
  function.is_file_local = true;
  function.value = std::move(body);
  symbol_table.add(function);
  return name;
}

/// Declares, on first use, a function of the C library with the given
/// parameter and return types, such as sqrtf.
static symbol_exprt c_library_function(
  symbol_table_baset &symbol_table,
  const std::string &name,
  const std::vector<typet> &parameters,
  const typet &return_type,
  const source_locationt &location)
{
  if(const symbolt *existing = symbol_table.lookup(name))
    return fortran_typecheckt::symbol_expr(*existing, location);
  code_typet::parameterst typed;
  for(const auto &p : parameters)
    typed.emplace_back(p);
  symbolt symbol{name, code_typet{std::move(typed), return_type}, ID_C};
  symbol.base_name = name;
  symbol.pretty_name = name;
  symbol_table.add(symbol);
  return fortran_typecheckt::symbol_expr(symbol, location);
}

/// the suffix of the C library function for a REAL kind: sqrtf, sqrt,
/// sqrtl
static std::string c_suffix(const typet &type)
{
  if(type.id() == ID_complex)
    return c_suffix(to_complex_type(type).subtype());
  const std::size_t width = to_floatbv_type(type).get_width();
  return width == 32 ? "f" : width == 64 ? "" : "l";
}

exprt fortran_typecheckt::convert_power(
  exprt base,
  exprt exponent,
  const source_locationt &location)
{
  if(!is_numeric(base.type()) || !is_numeric(exponent.type()))
    error(location, "a numeric operand is required");
  if(is_integer(exponent.type()))
  {
    const irep_idt function = power_function(
      symbol_table, base.type(), exponent.type(), checks.div_by_zero, location);
    const typet type = base.type();
    exprt result = side_effect_expr_function_callt{
      symbol_expr(ns.lookup(function), location),
      {std::move(base), std::move(exponent)},
      type,
      location};
    return result;
  }
  // a REAL or COMPLEX exponent: pow or cpow from the C library
  const typet type =
    numeric_result_type(base.type(), exponent.type(), location);
  const symbol_exprt pow = c_library_function(
    symbol_table,
    (is_complex(type) ? "cpow" : "pow") + c_suffix(type),
    {type, type},
    type,
    location);
  return side_effect_expr_function_callt{
    pow, {convert_to(base, type), convert_to(exponent, type)}, type, location};
}

exprt fortran_typecheckt::convert_binary(const fortran_exprt &expr)
{
  using op = fortran_binary_opt;
  exprt lhs = convert_expr(*expr.operands[0]);
  exprt rhs = convert_expr(*expr.operands[1]);
  const source_locationt &location = expr.location;
  exprt result;
  switch(expr.binary_op)
  {
  case op::POWER:
    return convert_power(std::move(lhs), std::move(rhs), location);
  case op::MULTIPLY:
  case op::DIVIDE:
  case op::ADD:
  case op::SUBTRACT:
  {
    const typet type = numeric_result_type(lhs.type(), rhs.type(), location);
    lhs = convert_to(lhs, type);
    rhs = convert_to(rhs, type);
    if(expr.binary_op == op::MULTIPLY)
      result = mult_exprt{lhs, rhs};
    else if(expr.binary_op == op::DIVIDE)
      result = div_exprt{lhs, rhs};
    else if(expr.binary_op == op::ADD)
      result = plus_exprt{lhs, rhs};
    else
      result = minus_exprt{lhs, rhs};
    break;
  }
  case op::EQ:
  case op::NE:
  case op::LT:
  case op::LE:
  case op::GT:
  case op::GE:
  {
    if(is_character(lhs.type()) || is_character(rhs.type()))
    {
      if(!is_character(lhs.type()) || !is_character(rhs.type()))
        error(location, "a CHARACTER value is compared with another type");
      const irep_idt id = expr.binary_op == op::EQ   ? ID_equal
                          : expr.binary_op == op::NE ? ID_notequal
                          : expr.binary_op == op::LT ? ID_lt
                          : expr.binary_op == op::LE ? ID_le
                          : expr.binary_op == op::GT ? ID_gt
                                                     : ID_ge;
      result = character_relation(lhs, id, rhs);
      break;
    }
    const typet type = numeric_result_type(lhs.type(), rhs.type(), location);
    lhs = convert_to(lhs, type);
    rhs = convert_to(rhs, type);
    const irep_idt id = expr.binary_op == op::EQ   ? ID_equal
                        : expr.binary_op == op::NE ? ID_notequal
                        : expr.binary_op == op::LT ? ID_lt
                        : expr.binary_op == op::LE ? ID_le
                        : expr.binary_op == op::GT ? ID_gt
                                                   : ID_ge;
    if(is_complex(type))
    {
      // F2023 10.1.5.5.1: only == and /= for COMPLEX, part by part
      if(id != ID_equal && id != ID_notequal)
        error(location, "COMPLEX values are not ordered");
      const exprt equal = and_exprt{
        ieee_float_equal_exprt{
          complex_real_exprt{lhs}, complex_real_exprt{rhs}},
        ieee_float_equal_exprt{
          complex_imag_exprt{lhs}, complex_imag_exprt{rhs}}};
      result = id == ID_equal ? equal : exprt{not_exprt{equal}};
    }
    // REAL values compare as IEEE 754 numbers: -0.0 equals 0.0 and a
    // NaN equals nothing
    else if(is_real(type) && id == ID_equal)
      result = ieee_float_equal_exprt{lhs, rhs};
    else if(is_real(type) && id == ID_notequal)
      result = ieee_float_notequal_exprt{lhs, rhs};
    else
      result = binary_relation_exprt{lhs, id, rhs};
    break;
  }
  case op::AND:
    result = and_exprt{to_bool(lhs), to_bool(rhs)};
    break;
  case op::OR:
    result = or_exprt{to_bool(lhs), to_bool(rhs)};
    break;
  case op::EQV:
    result = equal_exprt{to_bool(lhs), to_bool(rhs)};
    break;
  case op::NEQV:
    result = notequal_exprt{to_bool(lhs), to_bool(rhs)};
    break;
  case op::DEFINED:
    // gfortran's .XOR. is .NEQV.
    if(expr.text == "xor")
    {
      result = notequal_exprt{to_bool(lhs), to_bool(rhs)};
      break;
    }
    error(location, "defined operators are not supported");
  case op::CONCAT:
  {
    // F2023 10.1.5.3: the characters of the first operand, then those of
    // the second
    if(!is_character(lhs.type()) || !is_character(rhs.type()))
      error(location, "concatenation requires CHARACTER operands");
    const std::size_t a = character_length(lhs.type());
    const std::size_t b = character_length(rhs.type());
    array_exprt concatenation{{}, to_array_type(character_type(a + b))};
    for(std::size_t i = 0; i < a; ++i)
    {
      concatenation.operands().push_back(
        character_at(lhs, from_integer(i, integer_type(8))));
    }
    for(std::size_t i = 0; i < b; ++i)
    {
      concatenation.operands().push_back(
        character_at(rhs, from_integer(i, integer_type(8))));
    }
    result = std::move(concatenation);
    break;
  }
  }
  result.add_source_location() = location;
  return result;
}

// ---- references to functions ----

exprt::operandst fortran_typecheckt::convert_arguments(
  const fortran_exprst &arguments,
  std::size_t first,
  const code_typet *callee_type,
  const source_locationt &location)
{
  using kt = fortran_exprt::kindt;
  exprt::operandst result;
  for(std::size_t i = first; i < arguments.size(); ++i)
  {
    const fortran_exprt &actual = *arguments[i];
    // alternate return specifiers are not passed
    if(actual.kind == kt::ALT_RETURN)
      continue;
    if(actual.kind == kt::KEYWORD)
      error(actual.location, "keyword arguments are not supported yet");
    exprt address;
    entityt *entity =
      actual.kind == kt::NAME ? &lookup(actual.text, actual.location) : nullptr;
    if(
      entity != nullptr && (entity->kind == entityt::kindt::VARIABLE ||
                            entity->kind == entityt::kindt::UNKNOWN))
    {
      // a variable or a whole array: its address
      address = address_of_entity(*entity, actual.location);
    }
    else if(
      actual.kind == kt::PART_REF && actual.operands[0]->kind == kt::NAME &&
      !lookup(actual.operands[0]->text, actual.location).dimensions.empty())
    {
      // an array element: the address of the element, which the dummy
      // may take as the start of an array (sequence association)
      address = address_of_exprt{convert_designator(actual)};
    }
    else if(
      entity != nullptr && (entity->kind == entityt::kindt::EXTERNAL ||
                            entity->kind == entityt::kindt::INTRINSIC))
    {
      error(actual.location, "procedures as arguments are not supported yet");
    }
    else
    {
      // an expression: its value in a temporary
      exprt value = convert_expr(actual);
      if(value.type().id() == ID_bool)
        value = convert_to(value, logical_type());
      const symbol_exprt temporary =
        new_temporary(value.type(), actual.location);
      side_effect_exprt assignment{
        ID_assign, {temporary, value}, value.type(), actual.location};
      address = binary_exprt{
        std::move(assignment),
        ID_comma,
        address_of_exprt{temporary},
        pointer_type(value.type())};
    }
    const std::size_t index = result.size();
    if(callee_type != nullptr && index < callee_type->parameters().size())
    {
      const typet &parameter_type = callee_type->parameters()[index].type();
      if(address.type() != parameter_type)
        address = typecast_exprt{address, parameter_type};
    }
    address.add_source_location() = actual.location;
    result.push_back(std::move(address));
  }
  if(
    callee_type != nullptr && result.size() != callee_type->parameters().size())
  {
    error(
      location,
      "the procedure has " + std::to_string(callee_type->parameters().size()) +
        " arguments, the reference " + std::to_string(result.size()));
  }
  return result;
}

exprt fortran_typecheckt::convert_function_call(
  entityt &entity,
  const fortran_exprt &expr)
{
  if(entity.type.is_nil())
    entity.type = implicit_type(entity.name, expr.location);
  if(entity.kind == entityt::kindt::UNKNOWN)
    entity.kind = entityt::kindt::EXTERNAL;
  if(entity.is_dummy)
    error(expr.location, "dummy procedures are not supported yet");
  if(
    entity.name == unit.result &&
    unit.kind == fortran_program_unitt::kindt::FUNCTION)
    error(expr.location, "recursive function references are not supported yet");

  const irep_idt callee = entity.name + "_";
  const symbolt *symbol = symbol_table.lookup(callee);
  if(symbol == nullptr)
  {
    // an external procedure that no Fortran file defines: declare it
    // with the types of this reference
    exprt::operandst arguments =
      convert_arguments(expr.operands, 1, nullptr, expr.location);
    code_typet::parameterst parameters;
    for(const auto &argument : arguments)
      parameters.emplace_back(argument.type());
    // as gfortran does, it is called as a C function would be
    symbolt declaration{callee, code_typet{parameters, entity.type}, ID_C};
    declaration.base_name = callee;
    declaration.pretty_name = callee;
    declaration.location = expr.location;
    symbol_table.add(declaration);
    return side_effect_expr_function_callt{
      symbol_expr(ns.lookup(callee), expr.location),
      std::move(arguments),
      entity.type,
      expr.location};
  }
  const code_typet &type = to_code_type(symbol->type);
  if(type.return_type().id() == ID_empty)
    error(expr.location, "'" + entity.name + "' is a subroutine");
  exprt::operandst arguments =
    convert_arguments(expr.operands, 1, &type, expr.location);
  exprt call = side_effect_expr_function_callt{
    symbol_expr(*symbol, expr.location),
    std::move(arguments),
    type.return_type(),
    expr.location};
  return convert_to(call, entity.type);
}

exprt fortran_typecheckt::convert_statement_function(
  entityt &entity,
  const fortran_exprt &expr)
{
  // F2023 15.6.4: the value of the expression with the dummies
  // associated with the values of the actual arguments
  if(expr.operands.size() - 1 != entity.statement_function_dummies.size())
    error(expr.location, "wrong number of arguments to statement function");
  // evaluate the arguments into temporaries, then the definition with
  // the dummies bound to them
  std::vector<std::pair<std::string, entityt>> saved;
  exprt::operandst assignments;
  for(std::size_t i = 0; i < entity.statement_function_dummies.size(); ++i)
  {
    const std::string &dummy = entity.statement_function_dummies[i];
    exprt value = convert_expr(*expr.operands[i + 1]);
    // the dummy has the type it would have as a variable of the unit
    typet dummy_type;
    auto it = unit.entities.find(dummy);
    if(it != unit.entities.end() && !it->second.type.is_nil())
      dummy_type = it->second.type;
    else
      dummy_type = implicit_type(dummy, expr.location);
    if(value.type().id() == ID_bool)
      value = convert_to(value, logical_type());
    value = convert_to(value, dummy_type);
    const symbol_exprt temporary = new_temporary(dummy_type, expr.location);
    assignments.push_back(side_effect_exprt{
      ID_assign, {temporary, value}, dummy_type, expr.location});
    // bind the dummy to the temporary
    entityt bound;
    bound.kind = entityt::kindt::VARIABLE;
    bound.name = dummy;
    bound.type = dummy_type;
    bound.symbol = temporary.get_identifier();
    bound.location = expr.location;
    if(it != unit.entities.end())
    {
      saved.emplace_back(dummy, it->second);
      it->second = bound;
    }
    else
    {
      saved.emplace_back(dummy, entityt{});
      unit.entities[dummy] = bound;
    }
  }
  exprt value = convert_expr(*entity.definition);
  for(auto &restore : saved)
  {
    if(restore.second.name.empty())
      unit.entities.erase(restore.first);
    else
      unit.entities[restore.first] = restore.second;
  }
  if(value.type().id() == ID_bool)
    value = convert_to(value, logical_type());
  value = convert_to(value, entity.type);
  for(auto it = assignments.rbegin(); it != assignments.rend(); ++it)
    value = binary_exprt{*it, ID_comma, value, value.type()};
  value.add_source_location() = expr.location;
  return value;
}

exprt fortran_typecheckt::convert_part_ref(const fortran_exprt &expr)
{
  using kt = fortran_exprt::kindt;
  if(expr.operands[0]->kind != kt::NAME)
    error(expr.location, "unsupported reference");
  const std::string &name = expr.operands[0]->text;
  entityt &entity = lookup(name, expr.location);
  if(!entity.dimensions.empty())
    return array_element(entity, expr, expr.location);
  switch(entity.kind)
  {
  case entityt::kindt::STATEMENT_FUNCTION:
    return convert_statement_function(entity, expr);
  case entityt::kindt::INTRINSIC:
  {
    exprt intrinsic = convert_intrinsic(name, expr);
    if(intrinsic.is_nil())
      error(expr.location, "unsupported intrinsic procedure '" + name + "'");
    return intrinsic;
  }
  case entityt::kindt::EXTERNAL:
    return convert_function_call(entity, expr);
  case entityt::kindt::UNKNOWN:
  case entityt::kindt::VARIABLE:
    if(is_substring(expr))
    {
      const exprt string = convert_expr(*expr.operands[0]);
      const auto range =
        substring_range(string, *expr.operands[1], expr.location);
      array_exprt substring{{}, to_array_type(character_type(range.second))};
      for(std::size_t i = 0; i < range.second; ++i)
      {
        substring.operands().push_back(character_at(
          string,
          simplify_expr(
            plus_exprt{
              range.first, from_integer(mp_integer{i} - 1, integer_type(8))},
            ns)));
      }
      substring.add_source_location() = expr.location;
      return std::move(substring);
    }
    if(entity.is_dummy || entity.kind == entityt::kindt::VARIABLE)
    {
      if(
        entity.kind == entityt::kindt::VARIABLE && !entity.is_dummy &&
        !(unit.kind == fortran_program_unitt::kindt::FUNCTION &&
          name == unit.result))
      {
        error(expr.location, "'" + name + "' is not an array or a function");
      }
    }
    {
      // an intrinsic function, unless declared EXTERNAL (F2023 19.5.1.4)
      exprt intrinsic = convert_intrinsic(name, expr);
      if(intrinsic.is_not_nil())
        return intrinsic;
    }
    return convert_function_call(entity, expr);
  case entityt::kindt::CONSTANT:
    break;
  }
  error(expr.location, "'" + name + "' is not an array or a function");
}

exprt fortran_typecheckt::convert_expr(const fortran_exprt &expr)
{
  using kt = fortran_exprt::kindt;
  switch(expr.kind)
  {
  case kt::INTEGER_LITERAL:
  case kt::REAL_LITERAL:
  case kt::LOGICAL_LITERAL:
  case kt::COMPLEX_LITERAL:
  case kt::CHARACTER_LITERAL:
  case kt::BOZ_LITERAL:
  case kt::HOLLERITH_LITERAL:
  case kt::UNSIGNED_LITERAL:
    return convert_literal(expr);
  case kt::NAME:
    return convert_name(expr);
  case kt::PART_REF:
    return convert_part_ref(expr);
  case kt::BINARY:
    return convert_binary(expr);
  case kt::UNARY:
    return convert_unary(expr);
  case kt::PAREN:
    return convert_expr(*expr.operands[0]);
  case kt::SUBSTRING:
  {
    const exprt string = convert_expr(*expr.operands[0]);
    const auto range =
      substring_range(string, *expr.operands[1], expr.location);
    array_exprt substring{{}, to_array_type(character_type(range.second))};
    for(std::size_t i = 0; i < range.second; ++i)
    {
      substring.operands().push_back(character_at(
        string,
        simplify_expr(
          plus_exprt{
            range.first, from_integer(mp_integer{i} - 1, integer_type(8))},
          ns)));
    }
    substring.add_source_location() = expr.location;
    return std::move(substring);
  }
  case kt::COMPONENT:
  case kt::ARRAY_CONSTRUCTOR:
  case kt::IMPLIED_DO:
  case kt::RANGE:
  case kt::KEYWORD:
  case kt::ALT_RETURN:
  case kt::STAR:
  case kt::IMAGE_SELECTOR:
    break;
  }
  error(expr.location, "unsupported expression");
}

// ---- intrinsic procedures ----

exprt fortran_typecheckt::convert_intrinsic(
  const std::string &name,
  const fortran_exprt &expr)
{
  const source_locationt &location = expr.location;
  std::vector<exprt> args;
  auto arguments = [&]()
  {
    for(std::size_t i = 1; i < expr.operands.size(); ++i)
    {
      if(expr.operands[i]->kind == fortran_exprt::kindt::KEYWORD)
        error(location, "keyword arguments are not supported yet");
      args.push_back(convert_expr(*expr.operands[i]));
    }
  };
  auto expect = [&](std::size_t n)
  {
    if(args.size() != n)
      error(
        location,
        "'" + name + "' takes " + std::to_string(n) + " argument" +
          (n == 1 ? "" : "s"));
  };
  auto require = [&](const exprt &e, bool ok, const char *what)
  {
    if(!ok)
      error(
        e.source_location().is_nil() ? location : e.source_location(),
        std::string{"'"} + name + "' requires " + what);
  };
  auto with_location = [&](exprt e)
  {
    e.add_source_location() = location;
    return e;
  };
  auto zero_of = [](const typet &type) { return from_integer(0, type); };
  auto rounded = [&](const exprt &x, ieee_floatt::rounding_modet mode)
  {
    return floatbv_round_to_integral_exprt{
      x, from_integer(mode, signed_int_type())};
  };

  const typet i4 = integer_type(), r4 = real_type(4), r8 = real_type(8),
              c4 = complex_type(4);
  auto type_of = [&](char c) {
    return c == 'i' ? i4 : c == 'r' ? r4 : c == 'c' ? c4 : r8;
  };
  auto specific = [&](char argument_type)
  {
    for(auto &a : args)
      a = convert_to(a, type_of(argument_type));
  };

  // generic and specific names that map to the same operation
  static const std::map<std::string, std::pair<std::string, char>> specifics{
    {"iabs", {"abs", 'i'}},     {"dabs", {"abs", 'd'}},
    {"amod", {"mod", 'r'}},     {"dmod", {"mod", 'd'}},
    {"isign", {"sign", 'i'}},   {"dsign", {"sign", 'd'}},
    {"idim", {"dim", 'i'}},     {"ddim", {"dim", 'd'}},
    {"dsqrt", {"sqrt", 'd'}},   {"dexp", {"exp", 'd'}},
    {"alog", {"log", 'r'}},     {"dlog", {"log", 'd'}},
    {"alog10", {"log10", 'r'}}, {"dlog10", {"log10", 'd'}},
    {"dsin", {"sin", 'd'}},     {"dcos", {"cos", 'd'}},
    {"dtan", {"tan", 'd'}},     {"dasin", {"asin", 'd'}},
    {"dacos", {"acos", 'd'}},   {"datan", {"atan", 'd'}},
    {"datan2", {"atan2", 'd'}}, {"dsinh", {"sinh", 'd'}},
    {"dcosh", {"cosh", 'd'}},   {"dtanh", {"tanh", 'd'}},
    {"dint", {"aint", 'd'}},    {"dnint", {"anint", 'd'}},
    {"idnint", {"nint", 'd'}},  {"idint", {"int", 'd'}},
    {"ifix", {"int", 'r'}},     {"float", {"real", 'i'}},
    {"sngl", {"real", 'd'}},    {"max0", {"max", 'i'}},
    {"amax1", {"max", 'r'}},    {"dmax1", {"max", 'd'}},
    {"min0", {"min", 'i'}},     {"amin1", {"min", 'r'}},
    {"dmin1", {"min", 'd'}},    {"cabs", {"abs", 'c'}},
    {"csqrt", {"sqrt", 'c'}},   {"cexp", {"exp", 'c'}},
    {"clog", {"log", 'c'}},     {"csin", {"sin", 'c'}},
    {"ccos", {"cos", 'c'}}};
  std::string generic = name;
  char specific_type = 0;
  if(auto it = specifics.find(name); it != specifics.end())
  {
    generic = it->second.first;
    specific_type = it->second.second;
  }
  static const std::set<std::string> generics{
    "abs",   "mod",  "sign",  "dim",   "sqrt",  "exp",   "log",
    "log10", "sin",  "cos",   "tan",   "asin",  "acos",  "atan",
    "atan2", "sinh", "cosh",  "tanh",  "aint",  "anint", "nint",
    "int",   "real", "dble",  "max",   "min",   "amax0", "amin0",
    "max1",  "min1", "dprod", "len",   "ichar", "char",  "lge",
    "lgt",   "lle",  "llt",   "cmplx", "aimag", "conjg"};
  if(generics.count(generic) == 0)
    return nil_exprt{};

  arguments();
  if(specific_type != 0)
    specific(specific_type);

  if(generic == "len")
  {
    expect(1);
    require(args[0], is_character(args[0].type()), "a CHARACTER argument");
    return from_integer(character_length(args[0].type()), i4);
  }
  if(generic == "ichar")
  {
    // the ASCII code (gfortran's collating sequence)
    expect(1);
    require(
      args[0],
      is_character(args[0].type()) && character_length(args[0].type()) == 1,
      "a CHARACTER argument of length 1");
    return with_location(typecast_exprt{
      character_at(args[0], from_integer(0, integer_type(8))), i4});
  }
  if(generic == "char")
  {
    expect(1);
    require(args[0], is_integer(args[0].type()), "an INTEGER argument");
    array_exprt character{{}, to_array_type(character_type(1))};
    character.operands().push_back(
      typecast_exprt{args[0], unsignedbv_typet{8}});
    return with_location(std::move(character));
  }
  if(
    generic == "lge" || generic == "lgt" || generic == "lle" ||
    generic == "llt")
  {
    expect(2);
    require(
      args[0],
      is_character(args[0].type()) && is_character(args[1].type()),
      "CHARACTER arguments");
    const irep_idt relation = generic == "lge"   ? ID_ge
                              : generic == "lgt" ? ID_gt
                              : generic == "lle" ? ID_le
                                                 : ID_lt;
    return with_location(character_relation(args[0], relation, args[1]));
  }
  if(generic == "abs")
  {
    expect(1);
    require(args[0], is_numeric(args[0].type()), "a numeric argument");
    if(is_complex(args[0].type()))
    {
      // F2023 16.9.2: the square root of the sum of the squares of the
      // parts
      const typet &part = to_complex_type(args[0].type()).subtype();
      const exprt re = complex_real_exprt{args[0]};
      const exprt im = complex_imag_exprt{args[0]};
      const symbol_exprt sqrt = c_library_function(
        symbol_table, "sqrt" + c_suffix(part), {part}, part, location);
      return side_effect_expr_function_callt{
        sqrt,
        {plus_exprt{mult_exprt{re, re}, mult_exprt{im, im}}},
        part,
        location};
    }
    return with_location(abs_exprt{args[0]});
  }
  if(generic == "mod")
  {
    expect(2);
    const typet type =
      numeric_result_type(args[0].type(), args[1].type(), location);
    const exprt a = convert_to(args[0], type), p = convert_to(args[1], type);
    if(is_integer(type))
      return with_location(mod_exprt{a, p});
    // a - INT(a/p) * p (F2023 16.9.135)
    return with_location(minus_exprt{
      a, mult_exprt{rounded(div_exprt{a, p}, ieee_floatt::ROUND_TO_ZERO), p}});
  }
  if(generic == "sign")
  {
    expect(2);
    const typet type =
      numeric_result_type(args[0].type(), args[1].type(), location);
    const exprt a = abs_exprt{convert_to(args[0], type)};
    const exprt b = convert_to(args[1], type);
    return with_location(if_exprt{
      binary_relation_exprt{b, ID_ge, zero_of(type)}, a, unary_minus_exprt{a}});
  }
  if(generic == "dim")
  {
    expect(2);
    const typet type =
      numeric_result_type(args[0].type(), args[1].type(), location);
    const exprt x = convert_to(args[0], type), y = convert_to(args[1], type);
    return with_location(if_exprt{
      binary_relation_exprt{x, ID_gt, y}, minus_exprt{x, y}, zero_of(type)});
  }
  if(generic == "dprod")
  {
    expect(2);
    return with_location(
      mult_exprt{convert_to(args[0], r8), convert_to(args[1], r8)});
  }
  if(
    generic == "max" || generic == "min" || generic == "amax0" ||
    generic == "amin0" || generic == "max1" || generic == "min1")
  {
    if(args.size() < 2)
      error(location, "'" + name + "' takes at least two arguments");
    typet type = args[0].type();
    for(const auto &a : args)
      type = numeric_result_type(type, a.type(), location);
    exprt result = convert_to(args[0], type);
    const bool is_max =
      generic == "max" || generic == "amax0" || generic == "max1";
    for(std::size_t k = 1; k < args.size(); ++k)
    {
      const exprt b = convert_to(args[k], type);
      result = if_exprt{
        binary_relation_exprt{b, is_max ? ID_gt : ID_lt, result}, b, result};
    }
    if(generic == "amax0" || generic == "amin0")
      result = convert_to(result, r4);
    else if(generic == "max1" || generic == "min1")
      result = convert_to(result, i4);
    return with_location(result);
  }
  if(generic == "int" || generic == "nint")
  {
    expect(1);
    require(args[0], is_numeric(args[0].type()), "a numeric argument");
    exprt x = args[0];
    if(generic == "nint")
    {
      require(x, is_real(x.type()), "a REAL argument");
      x = rounded(x, ieee_floatt::ROUND_TO_AWAY);
    }
    return with_location(convert_to(x, i4));
  }
  if(generic == "real" || generic == "dble")
  {
    expect(1);
    require(args[0], is_numeric(args[0].type()), "a numeric argument");
    // the real part of a COMPLEX value keeps its kind (F2023 16.9.165)
    typet type = generic == "dble" ? r8 : r4;
    if(generic == "real" && is_complex(args[0].type()))
      type = real_type(kind_of(args[0].type()));
    return with_location(convert_to(args[0], type));
  }
  if(generic == "cmplx")
  {
    if(args.size() != 1 && args.size() != 2)
      error(location, "'cmplx' takes one or two arguments");
    for(const auto &a : args)
      require(a, is_numeric(a.type()), "numeric arguments");
    if(args.size() == 1)
      return with_location(convert_to(args[0], c4));
    require(
      args[0],
      !is_complex(args[0].type()) && !is_complex(args[1].type()),
      "INTEGER or REAL arguments");
    return with_location(complex_exprt{
      convert_to(args[0], r4), convert_to(args[1], r4), to_complex_type(c4)});
  }
  if(generic == "aimag" || generic == "conjg")
  {
    expect(1);
    require(args[0], is_complex(args[0].type()), "a COMPLEX argument");
    if(generic == "aimag")
      return with_location(complex_imag_exprt{args[0]});
    return with_location(complex_exprt{
      complex_real_exprt{args[0]},
      unary_minus_exprt{complex_imag_exprt{args[0]}},
      to_complex_type(args[0].type())});
  }
  if(generic == "aint" || generic == "anint")
  {
    expect(1);
    require(args[0], is_real(args[0].type()), "a REAL argument");
    return with_location(rounded(
      args[0],
      generic == "aint" ? ieee_floatt::ROUND_TO_ZERO
                        : ieee_floatt::ROUND_TO_AWAY));
  }
  // functions of the C library: sqrt, exp, log, ... (F2023 16.9)
  if(args.empty())
    error(location, "'" + name + "' takes an argument");
  typet type = args[0].type();
  if(is_integer(type))
    error(location, "'" + name + "' requires a REAL argument");
  for(const auto &a : args)
    type = numeric_result_type(type, a.type(), location);
  if(!is_real(type) && !is_complex(type))
    error(location, "'" + name + "' requires a REAL argument");
  expect(generic == "atan2" ? 2 : 1);
  std::vector<typet> parameters(args.size(), type);
  exprt::operandst converted;
  for(const auto &a : args)
    converted.push_back(convert_to(a, type));
  // csqrtf, csqrt and csqrtl for COMPLEX arguments
  const symbol_exprt function = c_library_function(
    symbol_table,
    (is_complex(type) ? "c" : "") + generic + c_suffix(type),
    parameters,
    type,
    location);
  return side_effect_expr_function_callt{
    function, std::move(converted), type, location};
}
