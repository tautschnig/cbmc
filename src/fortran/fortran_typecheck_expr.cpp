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

#include <goto-programs/adjust_float_expressions.h>

#include "fortran_typecheck.h"

#include <algorithm>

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
    return character_of_length(
      value, to_array_type(type).size(), value.source_location());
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

/// Binds the rounding mode of the floating-point operations and
/// conversions in the constant expression \p expr: the initial rounding
/// mode, to nearest (F2023 17.4), which __CPROVER_rounding_mode starts
/// with. The C front-end binds the rounding mode of its constant
/// expressions in the same way, so that the simplifier folds them.
static void round_constant_to_nearest(exprt &expr)
{
  adjust_float_expressions(
    expr, from_integer(ieee_floatt::ROUND_TO_EVEN, signed_int_type()));
}

exprt fortran_typecheckt::convert_constant(
  const exprt &value,
  const typet &type)
{
  exprt result = convert_to(value, type);
  round_constant_to_nearest(result);
  check_integer_range(result, value.source_location());
  return simplify_expr(std::move(result), ns);
}

void fortran_typecheckt::check_integer_range(
  const exprt &expr,
  const source_locationt &location)
{
  for(const auto &op : expr.operands())
    check_integer_range(op, location);
  if(expr.type().id() != ID_signedbv)
    return;

  // the exact value of an operand, if it is an INTEGER or REAL constant;
  // that of a REAL one truncated, as in a conversion to INTEGER
  auto value = [this](const exprt &operand) -> std::optional<mp_integer>
  {
    const exprt simplified = simplify_expr(operand, ns);
    if(!simplified.is_constant())
      return {};
    if(simplified.type().id() == ID_floatbv)
    {
      const ieee_float_valuet f{to_constant_expr(simplified)};
      if(f.is_NaN() || f.is_infinity())
        return {};
      return f.to_integer();
    }
    if(simplified.type().id() != ID_signedbv)
      return {};
    return numeric_cast<mp_integer>(simplified);
  };

  std::optional<mp_integer> result;
  if(
    (expr.id() == ID_plus || expr.id() == ID_minus || expr.id() == ID_mult ||
     expr.id() == ID_div || expr.id() == ID_mod) &&
    expr.operands().size() == 2)
  {
    const auto lhs = value(expr.operands()[0]);
    const auto rhs = value(expr.operands()[1]);
    if(!lhs.has_value() || !rhs.has_value())
      return;
    if((expr.id() == ID_div || expr.id() == ID_mod) && *rhs == 0)
      error(location, "INTEGER division by zero in a constant expression");
    result = expr.id() == ID_plus    ? *lhs + *rhs
             : expr.id() == ID_minus ? *lhs - *rhs
             : expr.id() == ID_mult  ? *lhs * *rhs
             : expr.id() == ID_div   ? *lhs / *rhs
                                     : *lhs % *rhs;
  }
  else if(expr.id() == ID_unary_minus || expr.id() == ID_abs)
  {
    const auto operand = value(to_unary_expr(expr).op());
    if(!operand.has_value())
      return;
    result = expr.id() == ID_unary_minus ? -*operand
             : *operand < 0              ? -*operand
                                         : *operand;
  }
  else if(expr.id() == ID_typecast || expr.id() == ID_floatbv_typecast)
  {
    // a conversion from another INTEGER kind or from REAL
    const exprt &operand = expr.operands().front();
    if(operand.type().id() != ID_signedbv && operand.type().id() != ID_floatbv)
      return;
    if(operand.type().id() == ID_floatbv)
    {
      const exprt simplified = simplify_expr(operand, ns);
      if(simplified.is_constant())
      {
        const ieee_float_valuet f{to_constant_expr(simplified)};
        if(f.is_NaN() || f.is_infinity())
          error(location, "INTEGER overflow in a constant expression");
      }
    }
    result = value(operand);
  }
  if(!result.has_value())
    return;

  const auto &type = to_signedbv_type(expr.type());
  if(*result < type.smallest() || *result > type.largest())
    error(location, "INTEGER overflow in a constant expression");
}

std::optional<exprt> fortran_typecheckt::try_constant(const fortran_exprt &expr)
{
  const bool outer = constant_only;
  constant_only = true;
  library_operation_in_constant.clear();
  std::optional<exprt> value;
  try
  {
    exprt converted = convert_expr(expr);
    round_constant_to_nearest(converted);
    check_integer_range(converted, expr.location);
    value = simplify_expr(std::move(converted), ns);
  }
  catch(const not_constantt &not_constant)
  {
    library_operation_in_constant = not_constant.library_operation;
  }
  catch(...)
  {
    constant_only = outer;
    throw;
  }
  constant_only = outer;
  return value;
}

std::optional<mp_integer>
fortran_typecheckt::integer_constant(const fortran_exprt &expr)
{
  const auto value = try_constant(expr);
  if(!value.has_value() || !is_integer(value->type()))
    return {};
  return numeric_cast<mp_integer>(*value);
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
  const auto value = try_constant(expr);
  if(!value.has_value() && !library_operation_in_constant.empty())
  {
    // F2023 10.1.12 allows it, but CBMC evaluates it with the C library
    // during execution only
    error(
      expr.location,
      "evaluating " + library_operation_in_constant +
        " in a constant expression is not supported");
  }
  if(!value.has_value() || !is_constant_value(*value))
    error(expr.location, "a constant expression is required");
  return *value;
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
      const auto value =
        constant.kind == entityt::kindt::CONSTANT && is_integer(constant.type)
          ? numeric_cast<std::size_t>(constant.value)
          : std::optional<std::size_t>{};
      if(!value.has_value())
      {
        error(
          expr.location,
          "kind parameter is not a named constant of type INTEGER");
      }
      kind = *value;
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
    if(!is_real_kind(real_kind))
      error(
        expr.location, "unsupported REAL kind " + std::to_string(real_kind));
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
      convert_constant(real, part_type),
      convert_constant(imag, part_type),
      to_complex_type(complex_type(complex_kind))};
    result.add_source_location() = expr.location;
    return result;
  }
  case kt::CHARACTER_LITERAL:
  {
    if(kind > 1)
      error(expr.location, "CHARACTER kinds other than 1 are not supported");
    return character_literal(expr.text, expr.location);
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
  non_constant_reference();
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
    {
      // a CHARACTER dummy is passed as a pointer to its first character
      result = typecast_exprt::conditional_cast(
        symbol_expr(symbol, location), pointer_type(entity.type));
    }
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
  else if(is_character(entity.type))
  {
    // the length need not be constant: compute the address in bytes
    const exprt first = typecast_exprt{
      address_of_entity(entity, location), pointer_type(unsignedbv_typet{8})};
    result = dereference_exprt{typecast_exprt{
      plus_exprt{first, mult_exprt{index, to_array_type(entity.type).size()}},
      pointer_type(entity.type)}};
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
  if(is_substring(expr))
  {
    return substring(
      convert_designator(substring_parent(expr)),
      *expr.operands[1],
      expr.location);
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

/// the value 1 of the INTEGER, REAL or COMPLEX type \p type
static exprt power_one(const typet &type)
{
  if(type.id() == ID_complex)
  {
    const auto &part = to_floatbv_type(to_complex_type(type).subtype());
    return complex_exprt{
      ieee_floatt::one(part).to_expr(),
      ieee_floatt::zero(part).to_expr(),
      to_complex_type(type)};
  }
  if(type.id() == ID_floatbv)
    return ieee_floatt::one(to_floatbv_type(type)).to_expr();
  return from_integer(1, type);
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
    std::to_string(8 * fortran_typecheckt::kind_of(base_type)) + "_i" +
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

  exprt one = power_one(base_type);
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

std::string fortran_typecheckt::c_math_name(
  const std::string &base,
  const typet &type,
  const source_locationt &location)
{
  // the function for the C type that has the representation of the
  // Fortran type, as gfortran calls sqrtf, sqrt and sqrtl for REAL(4),
  // REAL(8) and REAL(10) on x86, and sqrtf128 for REAL(16) where long
  // double is not binary128
  const typet &real = is_complex(type) ? to_complex_type(type).subtype() : type;
  if(real == float_type())
    return base + "f";
  if(real == double_type())
    return base;
  if(real == long_double_type())
    return base + "l";
  if(real == ieee_float_spect::quadruple_precision().to_type())
    return base + "f128";
  error(
    location,
    "'" + base + "' for " + (is_complex(type) ? "COMPLEX(" : "REAL(") +
      std::to_string(kind_of(type)) +
      ") is not supported: the C library has no function for it on this "
      "architecture");
}

symbol_exprt fortran_typecheckt::c_math_function(
  const std::string &operation,
  const std::string &base,
  const typet &type,
  const std::vector<typet> &parameters,
  const typet &return_type,
  const source_locationt &location)
{
  if(constant_only)
    throw not_constantt{operation};
  return c_library_function(
    symbol_table,
    c_math_name(base, type, location),
    parameters,
    return_type,
    location);
}

std::optional<exprt> fortran_typecheckt::constant_power(
  const exprt &base,
  const exprt &exponent,
  const source_locationt &location)
{
  auto evaluate = [this, &location](exprt expr)
  {
    round_constant_to_nearest(expr);
    check_integer_range(expr, location);
    return simplify_expr(std::move(expr), ns);
  };
  exprt x = evaluate(base);
  const auto exponent_value = numeric_cast<mp_integer>(evaluate(exponent));
  if(!is_constant_value(x) || !exponent_value.has_value())
    return {};
  mp_integer n = *exponent_value;
  const typet &type = base.type();
  const exprt one = power_one(type);

  if(n < 0)
  {
    if(is_integer(type))
    {
      // 1 / x ** -n, an integer quotient (F2023 10.1.5.2.1): 1 for x = 1,
      // +-1 for x = -1, 0 otherwise, and undefined for x = 0, which
      // 10.1.5.2.4 prohibits
      const mp_integer value = numeric_cast_v<mp_integer>(to_constant_expr(x));
      if(value == 0)
        error(location, "INTEGER zero raised to a negative power");
      if(value == 1 || (value == -1 && n % 2 == 0))
        return one;
      if(value == -1)
        return from_integer(-1, type);
      return from_integer(0, type);
    }
    x = evaluate(div_exprt{one, x});
    n = -n;
  }

  exprt result = one;
  while(n > 0)
  {
    if(n % 2 != 0)
      result = evaluate(mult_exprt{result, x});
    n /= 2;
    if(n > 0)
      x = evaluate(mult_exprt{x, x});
  }
  if(!is_constant_value(result))
    return {};
  result.add_source_location() = location;
  return result;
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
    // a constant expression is evaluated during translation
    if(constant_only)
    {
      if(auto value = constant_power(base, exponent, location))
        return *value;
    }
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
  const symbol_exprt pow = c_math_function(
    "'**' with a REAL or COMPLEX exponent",
    is_complex(type) ? "cpow" : "pow",
    type,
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
      // F2023 10.1.5.5.1: the shorter operand padded with blanks
      result = binary_relation_exprt{
        character_compare(lhs, rhs, location),
        id,
        from_integer(0, signed_int_type())};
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
    // a temporary object, which is not an expression to locate
    return character_concatenation(lhs, rhs, location);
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
  std::size_t leading,
  const source_locationt &location)
{
  // F2023 15.5.2: by reference, as gfortran passes them; the lengths of
  // CHARACTER arguments follow as hidden arguments, in order
  using kt = fortran_exprt::kindt;
  exprt::operandst result;
  exprt::operandst lengths;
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
      entity != nullptr && entity->type.is_nil() &&
      (entity->kind == entityt::kindt::VARIABLE ||
       entity->kind == entityt::kindt::UNKNOWN))
    {
      entity->type = implicit_type(entity->name, entity->location);
    }
    if(
      entity != nullptr && is_character(entity->type) &&
      (entity->kind == entityt::kindt::VARIABLE ||
       entity->kind == entityt::kindt::UNKNOWN ||
       entity->kind == entityt::kindt::CONSTANT))
    {
      // a CHARACTER variable or array: its first character, and the
      // length of an element
      const exprt object =
        entity->kind == entityt::kindt::CONSTANT ? entity->value
        : entity->dimensions.empty()
          ? scalar_designator(*entity, actual.location)
          : element_at(
              *entity, from_integer(0, integer_type(8)), actual.location);
      address = character_address(object);
      lengths.push_back(typecast_exprt{character_length(object), size_type()});
    }
    else if(
      entity != nullptr && (entity->kind == entityt::kindt::VARIABLE ||
                            entity->kind == entityt::kindt::UNKNOWN))
    {
      // a variable or a whole array: its address
      address = address_of_entity(*entity, actual.location);
    }
    else if(
      entity != nullptr && (entity->kind == entityt::kindt::EXTERNAL ||
                            entity->kind == entityt::kindt::INTRINSIC))
    {
      address = procedure_argument(*entity, actual.location);
    }
    else if(
      is_substring(actual) ||
      (actual.kind == kt::PART_REF && actual.operands[0]->kind == kt::NAME &&
       !lookup(actual.operands[0]->text, actual.location).dimensions.empty()))
    {
      // an array element or a substring: its address, which the dummy
      // may take as the start of an array (sequence association)
      const exprt designator = convert_designator(actual);
      if(is_character(designator.type()))
      {
        address = character_address(designator);
        lengths.push_back(
          typecast_exprt{character_length(designator), size_type()});
      }
      else
        address = address_of_exprt{designator};
    }
    else
    {
      // an expression: its value in a temporary
      exprt value = convert_expr(actual);
      if(is_character(value.type()))
      {
        address = character_address(value);
        lengths.push_back(typecast_exprt{character_length(value), size_type()});
      }
      else
      {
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
    }
    address.add_source_location() = actual.location;
    result.push_back(std::move(address));
  }
  for(auto &length : lengths)
    result.push_back(std::move(length));
  if(callee_type != nullptr)
  {
    const auto &parameters = callee_type->parameters();
    if(result.size() + leading != parameters.size())
    {
      error(
        location,
        "the arguments do not match the dummy arguments of the procedure "
        "(" +
          std::to_string(result.size() + leading) + " instead of " +
          std::to_string(parameters.size()) + ", with the hidden ones)");
    }
    for(std::size_t k = 0; k < result.size(); ++k)
    {
      const typet &parameter_type = parameters[k + leading].type();
      if(result[k].type() != parameter_type)
        result[k] = typecast_exprt{result[k], parameter_type};
    }
  }
  return result;
}

exprt fortran_typecheckt::convert_function_call(
  entityt &entity,
  const fortran_exprt &expr)
{
  // not a constant expression (F2023 10.1.12)
  non_constant_reference();
  if(entity.type.is_nil())
    entity.type = implicit_type(entity.name, expr.location);
  if(entity.kind == entityt::kindt::UNKNOWN)
    entity.kind = entityt::kindt::EXTERNAL;
  if(
    entity.name == unit.result &&
    unit.kind == fortran_program_unitt::kindt::FUNCTION)
    error(expr.location, "recursive function references are not supported yet");
  if(entity.is_dummy)
  {
    // F2023 15.5.3: a reference to the actual procedure
    if(entity.kind != entityt::kindt::EXTERNAL)
      error(expr.location, "'" + entity.name + "' is not a function");
    if(is_character(entity.type))
      error(expr.location, "CHARACTER dummy functions are not supported yet");
    exprt::operandst arguments =
      convert_arguments(expr.operands, 1, nullptr, 0, expr.location);
    return call_dummy_procedure(
      entity, std::move(arguments), entity.type, expr.location);
  }

  const irep_idt callee = callee_id(entity);
  const symbolt *symbol = symbol_table.lookup(callee);
  const bool character_result = is_character(entity.type);
  if(is_assumed_length(entity.type))
  {
    error(
      expr.location,
      "the length of CHARACTER function '" + entity.name + "' is not known");
  }
  // a CHARACTER function writes its result to an object of the length
  // that the reference declares (F2023 15.5.2.4), as in gfortran
  const std::size_t leading = character_result ? 2 : 0;
  exprt::operandst arguments;
  if(symbol == nullptr)
  {
    // an external procedure that no Fortran file defines: declare it
    // with the types of this reference
    arguments =
      convert_arguments(expr.operands, 1, nullptr, leading, expr.location);
    code_typet::parameterst parameters;
    if(character_result)
    {
      parameters.emplace_back(pointer_type(unsignedbv_typet{8}));
      parameters.emplace_back(size_type());
    }
    for(const auto &argument : arguments)
      parameters.emplace_back(argument.type());
    // as gfortran does, it is called as a C function would be
    symbolt declaration{
      callee,
      code_typet{
        parameters, character_result ? typet{empty_typet{}} : entity.type},
      ID_C};
    declaration.base_name = callee;
    declaration.pretty_name = callee;
    declaration.location = expr.location;
    symbol_table.add(declaration);
    symbol = symbol_table.lookup(callee);
  }
  else
  {
    if(symbol->type.id() != ID_code)
      error(expr.location, "'" + entity.name + "' is not a function");
    const code_typet &type = to_code_type(symbol->type);
    if(type.return_type().id() == ID_empty && !character_result)
      error(expr.location, "'" + entity.name + "' is a subroutine");
    arguments =
      convert_arguments(expr.operands, 1, &type, leading, expr.location);
  }
  const code_typet &type = to_code_type(symbol->type);
  if(character_result)
  {
    const exprt length = to_array_type(entity.type).size();
    const symbol_exprt function = symbol_expr(*symbol, expr.location);
    const typet result_pointer = type.parameters().size() >= 2
                                   ? type.parameters()[0].type()
                                   : pointer_type(unsignedbv_typet{8});
    const typet result_length =
      type.parameters().size() >= 2 ? type.parameters()[1].type() : size_type();
    const source_locationt &location = expr.location;
    return character_temporary(
      length,
      [&](const exprt &result) -> codet
      {
        exprt::operandst all{
          typecast_exprt::conditional_cast(
            character_address(result), result_pointer),
          typecast_exprt::conditional_cast(length, result_length)};
        all.insert(all.end(), arguments.begin(), arguments.end());
        code_expressiont code{side_effect_expr_function_callt{
          function, std::move(all), empty_typet{}, location}};
        code.add_source_location() = location;
        return std::move(code);
      },
      location);
  }
  exprt call = side_effect_expr_function_callt{
    symbol_expr(*symbol, expr.location),
    std::move(arguments),
    type.return_type(),
    expr.location};
  return convert_to(call, entity.type);
}

exprt fortran_typecheckt::procedure_argument(
  entityt &entity,
  const source_locationt &location)
{
  non_constant_reference();
  // F2023 15.5.2.9: the procedure itself, as a function pointer
  if(entity.is_dummy)
    return symbol_expr(procedure_symbol(entity), location);
  irep_idt function;
  if(entity.kind == entityt::kindt::INTRINSIC)
    function = intrinsic_wrapper(entity.name, location);
  else
  {
    function = callee_id(entity);
    if(!symbol_table.has_symbol(function))
    {
      // an external procedure that no Fortran file defines: its
      // interface is not known
      code_typet type{{}, empty_typet{}};
      type.make_ellipsis();
      symbolt declaration{function, type, ID_C};
      declaration.base_name = function;
      declaration.pretty_name = function;
      declaration.location = location;
      symbol_table.add(declaration);
    }
  }
  return typecast_exprt{
    address_of_exprt{symbol_expr(ns.lookup(function), location)},
    procedure_pointer_type()};
}

side_effect_expr_function_callt fortran_typecheckt::call_dummy_procedure(
  entityt &entity,
  exprt::operandst arguments,
  const typet &return_type,
  const source_locationt &location)
{
  // the interface is that of this reference (F2023 15.4.3.6); CBMC
  // resolves the call among the procedures whose addresses are passed
  code_typet::parameterst parameters;
  for(const auto &argument : arguments)
    parameters.emplace_back(argument.type());
  const code_typet type{std::move(parameters), return_type};
  const exprt function = dereference_exprt{typecast_exprt{
    symbol_expr(procedure_symbol(entity), location), pointer_type(type)}};
  return side_effect_expr_function_callt{
    function, std::move(arguments), return_type, location};
}

irep_idt fortran_typecheckt::intrinsic_wrapper(
  const std::string &name,
  const source_locationt &location)
{
  // the specific names that may be actual arguments, with the types of
  // their arguments (F77 15.10 Table 5, F2023 Table 16.3)
  static const std::map<std::string, std::pair<char, std::size_t>> specifics{
    {"abs", {'r', 1}},    {"iabs", {'i', 1}},   {"dabs", {'d', 1}},
    {"cabs", {'c', 1}},   {"aint", {'r', 1}},   {"dint", {'d', 1}},
    {"anint", {'r', 1}},  {"dnint", {'d', 1}},  {"nint", {'r', 1}},
    {"idnint", {'d', 1}}, {"mod", {'i', 2}},    {"amod", {'r', 2}},
    {"dmod", {'d', 2}},   {"isign", {'i', 2}},  {"sign", {'r', 2}},
    {"dsign", {'d', 2}},  {"idim", {'i', 2}},   {"dim", {'r', 2}},
    {"ddim", {'d', 2}},   {"dprod", {'r', 2}},  {"sqrt", {'r', 1}},
    {"dsqrt", {'d', 1}},  {"csqrt", {'c', 1}},  {"exp", {'r', 1}},
    {"dexp", {'d', 1}},   {"cexp", {'c', 1}},   {"alog", {'r', 1}},
    {"dlog", {'d', 1}},   {"clog", {'c', 1}},   {"alog10", {'r', 1}},
    {"dlog10", {'d', 1}}, {"sin", {'r', 1}},    {"dsin", {'d', 1}},
    {"csin", {'c', 1}},   {"cos", {'r', 1}},    {"dcos", {'d', 1}},
    {"ccos", {'c', 1}},   {"tan", {'r', 1}},    {"dtan", {'d', 1}},
    {"asin", {'r', 1}},   {"dasin", {'d', 1}},  {"acos", {'r', 1}},
    {"dacos", {'d', 1}},  {"atan", {'r', 1}},   {"datan", {'d', 1}},
    {"atan2", {'r', 2}},  {"datan2", {'d', 2}}, {"sinh", {'r', 1}},
    {"dsinh", {'d', 1}},  {"cosh", {'r', 1}},   {"dcosh", {'d', 1}},
    {"tanh", {'r', 1}},   {"dtanh", {'d', 1}},  {"aimag", {'c', 1}},
    {"conjg", {'c', 1}}};
  const auto it = specifics.find(name);
  if(it == specifics.end())
  {
    error(
      location,
      "the intrinsic function '" + name + "' cannot be an actual argument");
  }
  const std::string id = "__fortran_intrinsic_" + name;
  if(symbol_table.has_symbol(id))
    return id;
  const char kind = it->second.first;
  const typet argument_type = kind == 'i'   ? integer_type()
                              : kind == 'r' ? real_type(4)
                              : kind == 'd' ? real_type(8)
                                            : complex_type(4);
  // the arguments are dummies of the wrapper, bound to its parameters
  // while the reference converts
  code_typet::parameterst parameters;
  fortran_exprt reference{fortran_exprt::kindt::PART_REF};
  reference.location = location;
  auto callee = std::make_unique<fortran_exprt>(fortran_exprt::kindt::NAME);
  callee->text = name;
  reference.operands.push_back(std::move(callee));
  std::vector<std::pair<std::string, std::optional<entityt>>> saved;
  for(std::size_t k = 0; k < it->second.second; ++k)
  {
    const std::string base = "$x" + std::to_string(k + 1);
    symbolt parameter{
      id + "::" + base, pointer_type(argument_type), ID_fortran};
    parameter.base_name = base;
    parameter.pretty_name = base;
    parameter.location = location;
    parameter.is_parameter = true;
    parameter.is_lvalue = true;
    parameter.is_file_local = true;
    symbol_table.add(parameter);
    code_typet::parametert p{parameter.type};
    p.set_identifier(parameter.name);
    p.set_base_name(base);
    parameters.push_back(std::move(p));
    entityt bound;
    bound.kind = entityt::kindt::VARIABLE;
    bound.name = base;
    bound.type = argument_type;
    bound.is_dummy = true;
    bound.symbol = parameter.name;
    bound.location = location;
    auto existing = unit.entities.find(base);
    saved.emplace_back(
      base,
      existing == unit.entities.end()
        ? std::optional<entityt>{}
        : std::optional<entityt>{existing->second});
    unit.entities[base] = std::move(bound);
    auto argument = std::make_unique<fortran_exprt>(fortran_exprt::kindt::NAME);
    argument->text = base;
    argument->location = location;
    reference.operands.push_back(std::move(argument));
  }
  const exprt value = convert_intrinsic(name, reference);
  for(auto &restore : saved)
  {
    if(restore.second.has_value())
      unit.entities[restore.first] = std::move(*restore.second);
    else
      unit.entities.erase(restore.first);
  }
  code_blockt body;
  code_frontend_returnt result{value};
  result.add_source_location() = location;
  body.add(std::move(result));
  symbolt wrapper{
    id, code_typet{std::move(parameters), value.type()}, ID_fortran};
  wrapper.base_name = id;
  wrapper.pretty_name = name;
  wrapper.location = location;
  wrapper.is_file_local = true;
  wrapper.value = std::move(body);
  symbol_table.add(wrapper);
  return id;
}

exprt fortran_typecheckt::convert_statement_function(
  entityt &entity,
  const fortran_exprt &expr)
{
  // not a constant expression (F2023 10.1.12)
  non_constant_reference();
  // F2023 15.6.4: the value of the expression with the dummies
  // associated with the values of the actual arguments
  if(expr.operands.size() - 1 != entity.statement_function_dummies.size())
    error(expr.location, "wrong number of arguments to statement function");
  // C1586: a statement function does not reference itself
  if(entity.completing)
    error(
      expr.location, "statement function '" + entity.name + "' is recursive");
  // evaluate the arguments into temporaries, then the definition with
  // the dummies bound to them; the arguments refer to the entities of
  // the unit, not to the dummies
  exprt::operandst assignments;
  std::vector<entityt> bindings;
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
    if(is_assumed_length(dummy_type))
      error(expr.location, "the length of '" + dummy + "' is not known");
    const symbol_exprt temporary = new_temporary(dummy_type, expr.location);
    if(is_character(dummy_type))
    {
      // the value, padded or truncated to the dummy's length
      assignments.push_back(
        to_code_expression(character_assign(temporary, value, expr.location))
          .expression());
    }
    else
    {
      value = convert_to(value, dummy_type);
      assignments.push_back(side_effect_exprt{
        ID_assign, {temporary, value}, dummy_type, expr.location});
    }
    entityt bound;
    bound.kind = entityt::kindt::VARIABLE;
    bound.name = dummy;
    bound.type = dummy_type;
    bound.symbol = temporary.get_identifier();
    bound.location = expr.location;
    bindings.push_back(std::move(bound));
  }
  // bind the dummies to the temporaries
  std::vector<std::pair<std::string, entityt>> saved;
  for(auto &bound : bindings)
  {
    auto it = unit.entities.find(bound.name);
    if(it != unit.entities.end())
    {
      saved.emplace_back(bound.name, it->second);
      it->second = std::move(bound);
    }
    else
    {
      saved.emplace_back(bound.name, entityt{});
      unit.entities[bound.name] = std::move(bound);
    }
  }
  entity.completing = true;
  exprt value = convert_expr(*entity.definition);
  entity.completing = false;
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
  if(is_character(value.type()))
  {
    // the arguments are evaluated before the value, which is an object
    exprt::operandst sequence = assignments;
    if(sequence.empty())
      return value;
    exprt evaluated = sequence.front();
    for(std::size_t k = 1; k < sequence.size(); ++k)
      evaluated = binary_exprt{evaluated, ID_comma, sequence[k], empty_typet{}};
    return character_temporary(
      character_length(value),
      [&](const exprt &result) -> codet
      {
        code_blockt block;
        block.add(code_expressiont{evaluated});
        block.add(character_assign(result, value, expr.location));
        return std::move(block);
      },
      expr.location);
  }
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
      return substring(
        convert_expr(*expr.operands[0]), *expr.operands[1], expr.location);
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
    // an intrinsic function, unless declared EXTERNAL or a dummy
    // argument (F2023 15.5.5.4)
    if(!entity.is_dummy)
    {
      exprt intrinsic = convert_intrinsic(name, expr);
      if(intrinsic.is_not_nil())
        return intrinsic;
      if(is_standard_intrinsic(name, false))
        error(expr.location, "unsupported intrinsic procedure '" + name + "'");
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
    return substring(
      convert_expr(*expr.operands[0]), *expr.operands[1], expr.location);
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

std::vector<const fortran_exprt *> fortran_typecheckt::intrinsic_arguments(
  const std::string &name,
  const fortran_exprt &expr,
  const std::vector<std::string> &keywords)
{
  // F2023 15.5.2.2: positional arguments, then arguments with the
  // keywords of the dummy arguments
  std::vector<const fortran_exprt *> result(keywords.size(), nullptr);
  bool after_keyword = false;
  for(std::size_t i = 1; i < expr.operands.size(); ++i)
  {
    const fortran_exprt &actual = *expr.operands[i];
    std::size_t k = i - 1;
    const fortran_exprt *value = &actual;
    if(actual.kind == fortran_exprt::kindt::KEYWORD)
    {
      after_keyword = true;
      const auto it = std::find(keywords.begin(), keywords.end(), actual.text);
      if(it == keywords.end())
      {
        error(
          actual.location,
          "'" + name + "' has no argument '" + actual.text + "'");
      }
      k = static_cast<std::size_t>(it - keywords.begin());
      value = actual.operands[0].get();
    }
    else if(after_keyword)
    {
      error(
        actual.location, "a positional argument follows a keyword argument");
    }
    if(k >= keywords.size())
    {
      error(
        actual.location,
        "'" + name + "' takes at most " + std::to_string(keywords.size()) +
          " argument" + (keywords.size() == 1 ? "" : "s"));
    }
    if(result[k] != nullptr)
    {
      error(
        actual.location,
        "argument '" + keywords[k] + "' of '" + name + "' appears twice");
    }
    result[k] = value;
  }
  return result;
}

typet fortran_typecheckt::inquiry_type(const fortran_exprt &arg)
{
  using kt = fortran_exprt::kindt;
  const bool element = arg.kind == kt::PART_REF &&
                       arg.operands[0]->kind == kt::NAME && !is_substring(arg);
  if(arg.kind == kt::NAME || element)
  {
    const std::string &name = element ? arg.operands[0]->text : arg.text;
    entityt &entity = lookup(name, arg.location);
    const bool is_object = entity.kind == entityt::kindt::UNKNOWN ||
                           entity.kind == entityt::kindt::VARIABLE ||
                           entity.kind == entityt::kindt::CONSTANT;
    // a reference to a function has the type of its result, which the
    // reference converts to
    if(is_object && (!element || !entity.dimensions.empty()))
    {
      if(entity.type.is_nil())
        entity.type = implicit_type(name, arg.location);
      return entity.type;
    }
  }
  return convert_expr(arg).type();
}

/// floor(log10(\p value)) for \p value of at least 1: the decimal
/// exponent range of the model numbers up to \p value (F2023 16.4)
static mp_integer decimal_exponent(const mp_integer &value)
{
  return integer2string(value).size() - 1;
}

exprt fortran_typecheckt::convert_inquiry(
  const std::string &name,
  const fortran_exprt &expr)
{
  const source_locationt &location = expr.location;
  const typet i4 = integer_type();
  // the INTEGER kinds and REAL kinds that convert_type supports
  static const std::vector<std::size_t> integer_kinds{1, 2, 4, 8, 16};
  const std::vector<std::size_t> real_kinds =
    is_real_kind(10) ? std::vector<std::size_t>{4, 8, 10, 16}
                     : std::vector<std::size_t>{4, 8, 16};

  // F2023 16.4: the parameters of the models of INTEGER and REAL types
  auto integer_huge = [](std::size_t width) { return power(2, width - 1) - 1; };
  struct real_modelt
  {
    mp_integer digits, emin, emax;
  };
  auto real_model = [](const typet &type)
  {
    const ieee_float_spect spec{to_floatbv_type(type)};
    const mp_integer emax = power(2, spec.e - 1);
    return real_modelt{spec.f + 1, 3 - emax, emax};
  };
  auto real_precision = [](const real_modelt &m)
  { return decimal_exponent(power(2, m.digits - 1)); };
  auto real_range = [](const real_modelt &m)
  {
    // the smaller of LOG10(HUGE) and -LOG10(TINY), TINY = 2**(emin-1)
    return std::min(
      decimal_exponent(power(2, m.emax) - power(2, m.emax - m.digits)),
      decimal_exponent(power(2, 1 - m.emin)));
  };
  auto constant_argument = [&](const fortran_exprt *arg)
  {
    if(arg == nullptr)
      return mp_integer{0};
    const auto value = integer_constant(*arg);
    if(!value.has_value())
    {
      error(
        arg->location,
        "'" + name +
          "' with arguments that are not constant is not "
          "supported yet");
    }
    return *value;
  };

  if(name == "selected_int_kind")
  {
    // F2023 16.9.182
    const auto args = intrinsic_arguments(name, expr, {"r"});
    if(args[0] == nullptr)
      error(location, "'" + name + "' takes 1 argument");
    const mp_integer r = constant_argument(args[0]);
    for(const std::size_t kind : integer_kinds)
    {
      if(decimal_exponent(integer_huge(8 * kind)) >= r)
        return from_integer(kind, i4);
    }
    return from_integer(-1, i4);
  }
  if(name == "selected_real_kind")
  {
    // F2023 16.9.183
    const auto args = intrinsic_arguments(name, expr, {"p", "r", "radix"});
    if(args[0] == nullptr && args[1] == nullptr && args[2] == nullptr)
      error(location, "'" + name + "' takes at least 1 argument");
    const mp_integer p = constant_argument(args[0]);
    const mp_integer r = constant_argument(args[1]);
    if(args[2] != nullptr && constant_argument(args[2]) != 2)
      return from_integer(-5, i4);
    bool precision = false;
    bool range = false;
    for(const std::size_t kind : real_kinds)
    {
      const real_modelt m = real_model(real_type(kind));
      precision |= real_precision(m) >= p;
      range |= real_range(m) >= r;
      // in the order of increasing precision
      if(real_precision(m) >= p && real_range(m) >= r)
        return from_integer(kind, i4);
    }
    return from_integer(
      !precision && range   ? -1
      : precision && !range ? -2
      : !precision          ? -3
                            : -4,
      i4);
  }

  static const std::set<std::string> inquiries{
    "bit_size",
    "digits",
    "epsilon",
    "huge",
    "kind",
    "len",
    "maxexponent",
    "minexponent",
    "precision",
    "radix",
    "range",
    "tiny"};
  if(inquiries.count(name) == 0)
    return nil_exprt{};
  const auto args = intrinsic_arguments(
    name,
    expr,
    name == "bit_size" ? std::vector<std::string>{"i"}
    : name == "len"    ? std::vector<std::string>{"string", "kind"}
                       : std::vector<std::string>{"x"});
  if(args[0] == nullptr)
    error(location, "'" + name + "' takes 1 argument");
  // LEN with KIND converts as other intrinsic functions do
  if(name == "len" && args[1] != nullptr)
    return nil_exprt{};
  const typet type = inquiry_type(*args[0]);
  auto require = [&](bool ok, const char *what)
  {
    if(!ok)
      error(location, std::string{"'"} + name + "' requires " + what);
  };

  if(name == "len")
  {
    // a length that is not constant converts with the argument
    if(!is_character(type) || !to_array_type(type).size().is_constant())
      return nil_exprt{};
    return typecast_exprt::conditional_cast(to_array_type(type).size(), i4);
  }
  if(name == "kind")
  {
    // F2023 16.9.113; CHARACTER has kind 1 only
    if(is_character(type))
      return from_integer(1, i4);
    // a logical value that an operation or a literal gives has the type
    // bool here; a literal has default kind
    if(type.id() == ID_bool)
      return from_integer(kind_of(logical_type()), i4);
    require(
      is_numeric(type) || is_logical(type), "an argument of intrinsic type");
    return from_integer(kind_of(type), i4);
  }
  if(name == "radix")
  {
    require(is_integer(type) || is_real(type), "an INTEGER or REAL argument");
    return from_integer(2, i4);
  }
  if(name == "bit_size")
  {
    require(is_integer(type), "an INTEGER argument");
    return from_integer(to_signedbv_type(type).get_width(), type);
  }
  if(is_integer(type))
  {
    const std::size_t width = to_signedbv_type(type).get_width();
    if(name == "digits")
      return from_integer(width - 1, i4);
    if(name == "huge")
      return from_integer(integer_huge(width), type);
    if(name == "range")
      return from_integer(decimal_exponent(integer_huge(width)), i4);
    require(false, "a REAL argument");
  }
  const bool complex = is_complex(type);
  require(
    is_real(type) || (complex && (name == "precision" || name == "range")),
    "a REAL argument");
  const typet &real = complex ? to_complex_type(type).subtype() : type;
  const real_modelt m = real_model(real);
  if(name == "digits")
    return from_integer(m.digits, i4);
  if(name == "maxexponent")
    return from_integer(m.emax, i4);
  if(name == "minexponent")
    return from_integer(m.emin, i4);
  if(name == "precision")
    return from_integer(real_precision(m), i4);
  if(name == "range")
    return from_integer(real_range(m), i4);
  ieee_floatt value{to_floatbv_type(real), ieee_floatt::ROUND_TO_EVEN};
  if(name == "huge")
    value.make_fltmax();
  else if(name == "tiny")
    value.make_fltmin();
  else
    value.build(1, 1 - m.digits); // EPSILON: 2**(1-p)
  return value.to_expr();
}

bool fortran_typecheckt::is_standard_intrinsic(
  const std::string &name,
  bool subroutine)
{
  // the generic names of Table 16.1 and the specific names of Tables
  // 16.2 and 16.3: the functions, of classes E, I and T
  static const std::set<std::string> functions{
    "abs",
    "achar",
    "acos",
    "acosd",
    "acosh",
    "acospi",
    "adjustl",
    "adjustr",
    "aimag",
    "aint",
    "all",
    "allocated",
    "alog",
    "alog10",
    "amax0",
    "amax1",
    "amin0",
    "amin1",
    "amod",
    "anint",
    "any",
    "asin",
    "asind",
    "asinh",
    "asinpi",
    "associated",
    "atan",
    "atan2",
    "atan2d",
    "atan2pi",
    "atand",
    "atanh",
    "atanpi",
    "bessel_j0",
    "bessel_j1",
    "bessel_jn",
    "bessel_y0",
    "bessel_y1",
    "bessel_yn",
    "bge",
    "bgt",
    "bit_size",
    "ble",
    "blt",
    "btest",
    "cabs",
    "ccos",
    "ceiling",
    "cexp",
    "char",
    "clog",
    "cmplx",
    "command_argument_count",
    "conjg",
    "cos",
    "cosd",
    "cosh",
    "coshape",
    "cospi",
    "count",
    "cshift",
    "csin",
    "csqrt",
    "dabs",
    "dacos",
    "dasin",
    "datan",
    "datan2",
    "dble",
    "dcos",
    "dcosh",
    "ddim",
    "dexp",
    "digits",
    "dim",
    "dint",
    "dlog",
    "dlog10",
    "dmax1",
    "dmin1",
    "dmod",
    "dnint",
    "dot_product",
    "dprod",
    "dshiftl",
    "dshiftr",
    "dsign",
    "dsin",
    "dsinh",
    "dsqrt",
    "dtan",
    "dtanh",
    "eoshift",
    "epsilon",
    "erf",
    "erfc",
    "erfc_scaled",
    "exp",
    "exponent",
    "extends_type_of",
    "failed_images",
    "findloc",
    "float",
    "floor",
    "fraction",
    "gamma",
    "get_team",
    "huge",
    "hypot",
    "iabs",
    "iachar",
    "iall",
    "iand",
    "iany",
    "ibclr",
    "ibits",
    "ibset",
    "ichar",
    "idim",
    "idint",
    "idnint",
    "ieor",
    "ifix",
    "image_index",
    "image_status",
    "index",
    "int",
    "ior",
    "iparity",
    "is_contiguous",
    "is_iostat_end",
    "is_iostat_eor",
    "ishft",
    "ishftc",
    "isign",
    "kind",
    "lbound",
    "lcobound",
    "leadz",
    "len",
    "len_trim",
    "lge",
    "lgt",
    "lle",
    "llt",
    "log",
    "log10",
    "log_gamma",
    "logical",
    "maskl",
    "maskr",
    "matmul",
    "max",
    "max0",
    "max1",
    "maxexponent",
    "maxloc",
    "maxval",
    "merge",
    "merge_bits",
    "min",
    "min0",
    "min1",
    "minexponent",
    "minloc",
    "minval",
    "mod",
    "modulo",
    "nearest",
    "new_line",
    "next",
    "nint",
    "norm2",
    "not",
    "null",
    "num_images",
    "out_of_range",
    "pack",
    "parity",
    "popcnt",
    "poppar",
    "precision",
    "present",
    "previous",
    "product",
    "radix",
    "range",
    "rank",
    "real",
    "reduce",
    "repeat",
    "reshape",
    "rrspacing",
    "same_type_as",
    "scale",
    "scan",
    "selected_char_kind",
    "selected_int_kind",
    "selected_logical_kind",
    "selected_real_kind",
    "set_exponent",
    "shape",
    "shifta",
    "shiftl",
    "shiftr",
    "sign",
    "sin",
    "sind",
    "sinh",
    "sinpi",
    "size",
    "sngl",
    "spacing",
    "spread",
    "sqrt",
    "stopped_images",
    "storage_size",
    "sum",
    "tan",
    "tand",
    "tanh",
    "tanpi",
    "team_number",
    "this_image",
    "tiny",
    "trailz",
    "transfer",
    "transpose",
    "trim",
    "ubound",
    "ucobound",
    "unpack",
    "verify",
  };
  // the subroutines, of classes A, C, ES, PS, S and SS
  static const std::set<std::string> subroutines{
    "atomic_add",
    "atomic_and",
    "atomic_cas",
    "atomic_define",
    "atomic_fetch_add",
    "atomic_fetch_and",
    "atomic_fetch_or",
    "atomic_fetch_xor",
    "atomic_or",
    "atomic_ref",
    "atomic_xor",
    "co_broadcast",
    "co_max",
    "co_min",
    "co_reduce",
    "co_sum",
    "cpu_time",
    "date_and_time",
    "event_query",
    "execute_command_line",
    "get_command",
    "get_command_argument",
    "get_environment_variable",
    "move_alloc",
    "mvbits",
    "random_init",
    "random_number",
    "random_seed",
    "split",
    "system_clock",
    "tokenize",
  };
  return (subroutine ? subroutines : functions).count(name) != 0;
}

exprt fortran_typecheckt::convert_intrinsic(
  const std::string &name,
  const fortran_exprt &expr)
{
  if(exprt inquiry = convert_inquiry(name, expr); inquiry.is_not_nil())
  {
    inquiry.add_source_location() = expr.location;
    return inquiry;
  }
  const source_locationt &location = expr.location;
  std::vector<exprt> args;
  // the KIND argument, which selects the kind of the result
  std::optional<std::size_t> result_kind;
  // F2023 Table 16.1: the names of the dummy arguments, for keyword
  // arguments; MAX and MIN take any number of arguments
  static const std::map<std::string, std::vector<std::string>> keywords{
    {"abs", {"a"}},
    {"mod", {"a", "p"}},
    {"sign", {"a", "b"}},
    {"dim", {"x", "y"}},
    {"sqrt", {"x"}},
    {"exp", {"x"}},
    {"log", {"x"}},
    {"log10", {"x"}},
    {"sin", {"x"}},
    {"cos", {"x"}},
    {"tan", {"x"}},
    {"asin", {"x"}},
    {"acos", {"x"}},
    {"atan", {"x"}},
    {"atan2", {"y", "x"}},
    {"sinh", {"x"}},
    {"cosh", {"x"}},
    {"tanh", {"x"}},
    {"aint", {"a", "kind"}},
    {"anint", {"a", "kind"}},
    {"nint", {"a", "kind"}},
    {"int", {"a", "kind"}},
    {"real", {"a", "kind"}},
    {"dble", {"a"}},
    {"dprod", {"x", "y"}},
    {"len", {"string", "kind"}},
    {"ichar", {"c", "kind"}},
    {"char", {"i", "kind"}},
    {"lge", {"string_a", "string_b"}},
    {"lgt", {"string_a", "string_b"}},
    {"lle", {"string_a", "string_b"}},
    {"llt", {"string_a", "string_b"}},
    {"cmplx", {"x", "y", "kind"}},
    {"aimag", {"z"}},
    {"conjg", {"z"}},
    {"index", {"string", "substring", "back", "kind"}}};
  auto arguments = [&](const std::string &generic, bool is_specific)
  {
    const auto table = keywords.find(generic);
    if(table == keywords.end())
    {
      for(std::size_t i = 1; i < expr.operands.size(); ++i)
      {
        if(expr.operands[i]->kind == fortran_exprt::kindt::KEYWORD)
          error(location, "keyword arguments are not supported yet");
        args.push_back(convert_expr(*expr.operands[i]));
      }
      return;
    }
    const auto actual = intrinsic_arguments(name, expr, table->second);
    bool absent = false;
    for(std::size_t k = 0; k < actual.size(); ++k)
    {
      if(actual[k] == nullptr)
      {
        absent = true;
        continue;
      }
      if(table->second[k] == "kind")
      {
        // a specific name has no KIND argument (F2023 16.8)
        if(is_specific)
          error(actual[k]->location, "'" + name + "' has no KIND argument");
        const auto kind = integer_constant(*actual[k]);
        if(!kind.has_value() || *kind < 0)
          error(actual[k]->location, "the KIND argument is not constant");
        if(!kind->is_ulong())
        {
          error(
            actual[k]->location, "unsupported kind " + integer2string(*kind));
        }
        result_kind = numeric_cast_v<std::size_t>(*kind);
        continue;
      }
      if(absent)
      {
        error(
          actual[k]->location,
          "an optional argument of '" + name +
            "' before this one is absent, which is not supported yet");
      }
      args.push_back(convert_expr(*actual[k]));
    }
  };
  // the type of kind result_kind, if present, of the type of \p type
  auto of_result_kind = [&](const typet &type) -> typet
  {
    if(!result_kind.has_value())
      return type;
    const std::size_t k = *result_kind;
    const bool ok =
      is_integer(type) ? (k == 1 || k == 2 || k == 4 || k == 8 || k == 16)
      : is_real(type) || is_complex(type) ? is_real_kind(k)
                                          : is_character(type) && k == 1;
    if(!ok)
      error(location, "unsupported kind " + std::to_string(k));
    return is_integer(type)   ? integer_type(k)
           : is_real(type)    ? real_type(k)
           : is_complex(type) ? complex_type(k)
                              : type;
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
    "lgt",   "lle",  "llt",   "cmplx", "aimag", "conjg", "index"};
  if(generics.count(generic) == 0)
    return nil_exprt{};

  arguments(generic, specific_type != 0);
  if(specific_type != 0)
    specific(specific_type);

  if(generic == "len")
  {
    expect(1);
    require(args[0], is_character(args[0].type()), "a CHARACTER argument");
    // an inquiry: the argument is not evaluated (F2023 16.1)
    return simplify_expr(
      typecast_exprt{character_length(args[0]), of_result_kind(i4)}, ns);
  }
  if(generic == "index")
  {
    expect(2);
    require(
      args[0],
      is_character(args[0].type()) && is_character(args[1].type()),
      "CHARACTER arguments");
    return with_location(typecast_exprt::conditional_cast(
      character_index(args[0], args[1], location), of_result_kind(i4)));
  }
  if(generic == "ichar")
  {
    // the ASCII code (gfortran's collating sequence)
    expect(1);
    require(args[0], is_character(args[0].type()), "a CHARACTER argument");
    const exprt length = simplify_expr(character_length(args[0]), ns);
    require(
      args[0],
      !length.is_constant() || length == from_integer(1, length.type()),
      "a CHARACTER argument of length 1");
    return with_location(typecast_exprt{
      index_exprt{
        args[0], from_integer(0, integer_type(8)), unsignedbv_typet{8}},
      of_result_kind(i4)});
  }
  if(generic == "char")
  {
    expect(1);
    require(args[0], is_integer(args[0].type()), "an INTEGER argument");
    of_result_kind(character_type(1));
    const exprt code = args[0];
    return character_temporary(
      from_integer(1, integer_type(8)),
      [&](const exprt &result) -> codet
      {
        code_frontend_assignt assignment{
          index_exprt{
            result, from_integer(0, integer_type(8)), unsignedbv_typet{8}},
          typecast_exprt{code, unsignedbv_typet{8}}};
        assignment.add_source_location() = location;
        return std::move(assignment);
      },
      location);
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
    return with_location(binary_relation_exprt{
      character_compare(args[0], args[1], location),
      relation,
      from_integer(0, signed_int_type())});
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
      const symbol_exprt sqrt = c_math_function(
        "'abs' of a COMPLEX argument", "sqrt", part, {part}, part, location);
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
    return with_location(convert_to(x, of_result_kind(i4)));
  }
  if(generic == "real" || generic == "dble")
  {
    expect(1);
    require(args[0], is_numeric(args[0].type()), "a numeric argument");
    // the real part of a COMPLEX value keeps its kind (F2023 16.9.165)
    typet type = generic == "dble" ? r8 : r4;
    if(generic == "real" && is_complex(args[0].type()))
      type = real_type(kind_of(args[0].type()));
    return with_location(convert_to(args[0], of_result_kind(type)));
  }
  if(generic == "cmplx")
  {
    if(args.size() != 1 && args.size() != 2)
      error(location, "'cmplx' takes one or two arguments");
    for(const auto &a : args)
      require(a, is_numeric(a.type()), "numeric arguments");
    // default COMPLEX unless KIND is present (F2023 16.9.55)
    const typet type = of_result_kind(c4);
    if(args.size() == 1)
      return with_location(convert_to(args[0], type));
    require(
      args[0],
      !is_complex(args[0].type()) && !is_complex(args[1].type()),
      "INTEGER or REAL arguments");
    const typet &part = to_complex_type(type).subtype();
    return with_location(complex_exprt{
      convert_to(args[0], part),
      convert_to(args[1], part),
      to_complex_type(type)});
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
    return with_location(convert_to(
      rounded(
        args[0],
        generic == "aint" ? ieee_floatt::ROUND_TO_ZERO
                          : ieee_floatt::ROUND_TO_AWAY),
      of_result_kind(args[0].type())));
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
  const symbol_exprt function = c_math_function(
    "'" + name + "'",
    (is_complex(type) ? "c" : "") + generic,
    type,
    parameters,
    type,
    location);
  return side_effect_expr_function_callt{
    function, std::move(converted), type, location};
}
