/*******************************************************************\

Module: Fortran Type Checking and Conversion

Author: Kiro

\*******************************************************************/

/// \file
/// Fortran type checking: CHARACTER data (F2023 7.4.4, 9.4.1, 10.1.5.3,
/// 10.1.5.5, 10.2.1.3) and the character intrinsic functions.
///
/// A CHARACTER value is an object of type `unsignedbv 8` array of its
/// length, which need not be constant: a variable, an array element, a
/// dummy argument seen through its pointer, a substring of one of them,
/// a static object for a literal, or a temporary object
/// (ID_temporary_object) that goto_convert declares for the statement.
/// Assignment, comparison, concatenation and INDEX are calls of
/// generated functions that loop over the characters, as gfortran calls
/// its run-time library.

#include <util/arith_tools.h>
#include <util/c_types.h>
#include <util/expr_util.h>
#include <util/pointer_expr.h>
#include <util/pointer_predicates.h>
#include <util/prefix.h>
#include <util/simplify_expr.h>
#include <util/std_code.h>
#include <util/std_types.h>
#include <util/symbol.h>

#include "fortran_typecheck.h"

#include <iomanip>
#include <sstream>

static const typet &byte_type()
{
  static const typet type = unsignedbv_typet{8};
  return type;
}

static const typet &index_type()
{
  static const typet type = signedbv_typet{64};
  return type;
}

typet fortran_typecheckt::character_type(const exprt &length)
{
  return array_typet{byte_type(), length};
}

exprt fortran_typecheckt::character_length(const exprt &object)
{
  const exprt &size = to_array_type(object.type()).size();
  return size.type() == index_type()
           ? size
           : exprt{typecast_exprt{size, index_type()}};
}

exprt fortran_typecheckt::character_address(const exprt &object)
{
  const typet pointer = pointer_type(byte_type());
  if(object.id() == ID_dereference)
  {
    const exprt &target = to_dereference_expr(object).pointer();
    if(
      target.id() == ID_typecast &&
      to_typecast_expr(target).op().type() == pointer)
      return to_typecast_expr(target).op();
    return typecast_exprt::conditional_cast(target, pointer);
  }
  return address_of_exprt{
    index_exprt{object, from_integer(0, index_type()), byte_type()}};
}

// ---- generated helper functions ----

namespace
{
/// Builds the symbols of a generated function: its parameters and
/// local variables, and finally the function.
class helper_buildert
{
public:
  helper_buildert(
    symbol_table_baset &_symbol_table,
    const std::string &_name,
    const source_locationt &_location)
    : symbol_table(_symbol_table), name(_name), location(_location)
  {
  }

  symbol_exprt parameter(const std::string &base, const typet &type)
  {
    const symbol_exprt symbol = local(base, type, true);
    code_typet::parametert parameter{type};
    parameter.set_identifier(symbol.get_identifier());
    parameter.set_base_name(base);
    parameters.push_back(std::move(parameter));
    return symbol;
  }

  symbol_exprt variable(const std::string &base, const typet &type)
  {
    const symbol_exprt symbol = local(base, type, false);
    body.add(code_frontend_declt{symbol});
    return symbol;
  }

  void define(const typet &return_type)
  {
    symbolt function{
      name, code_typet{std::move(parameters), return_type}, ID_fortran};
    function.base_name = name;
    function.pretty_name = name;
    function.location = location;
    // each object file has its own copy
    function.is_file_local = true;
    function.value = std::move(body);
    symbol_table.add(function);
  }

  code_blockt body;

private:
  symbol_table_baset &symbol_table;
  std::string name;
  source_locationt location;
  code_typet::parameterst parameters;

  symbol_exprt
  local(const std::string &base, const typet &type, bool is_parameter)
  {
    symbolt symbol{name + "::" + base, type, ID_fortran};
    symbol.base_name = base;
    symbol.pretty_name = base;
    symbol.is_parameter = is_parameter;
    symbol.is_lvalue = true;
    symbol.is_file_local = true;
    symbol.is_thread_local = true;
    symbol.location = location;
    symbol_table.add(symbol);
    symbol_exprt result = symbol.symbol_expr();
    result.add_source_location() = location;
    return result;
  }
};
} // namespace

/// p[i] for a pointer p to bytes
static exprt byte_at(const exprt &pointer, const exprt &index)
{
  return dereference_exprt{plus_exprt{pointer, index}};
}

static codet increment(const symbol_exprt &variable)
{
  return code_frontend_assignt{
    variable, plus_exprt{variable, from_integer(1, variable.type())}};
}

static exprt blank()
{
  return from_integer(' ', byte_type());
}

irep_idt fortran_typecheckt::character_helper(const std::string &helper)
{
  const std::string name = "__fortran_character_" + helper;
  if(symbol_table.has_symbol(name))
    return name;
  const typet pointer = pointer_type(byte_type());
  const typet length = index_type();
  const source_locationt location = unit.unit->statements.front()->location;
  helper_buildert f{symbol_table, name, location};
  const exprt zero = from_integer(0, length);

  if(helper == "assign")
  {
    // F2023 10.2.1.3: the value, truncated or padded with blanks; the
    // characters are read before any is defined, so the two may overlap
    const symbol_exprt dst = f.parameter("dst", pointer);
    const symbol_exprt dst_len = f.parameter("dst_len", length);
    const symbol_exprt src = f.parameter("src", pointer);
    const symbol_exprt src_len = f.parameter("src_len", length);
    const symbol_exprt n = f.variable("n", length);
    const symbol_exprt i = f.variable("i", length);
    f.body.add(code_frontend_assignt{
      n,
      if_exprt{
        binary_relation_exprt{src_len, ID_lt, dst_len}, src_len, dst_len}});
    code_blockt backward;
    backward.add(code_frontend_assignt{i, n});
    code_blockt backward_step;
    backward_step.add(
      code_frontend_assignt{i, minus_exprt{i, from_integer(1, length)}});
    backward_step.add(code_frontend_assignt{byte_at(dst, i), byte_at(src, i)});
    backward.add(
      code_whilet{binary_relation_exprt{i, ID_gt, zero}, backward_step});
    code_blockt forward;
    forward.add(code_frontend_assignt{i, zero});
    code_blockt forward_step;
    forward_step.add(code_frontend_assignt{byte_at(dst, i), byte_at(src, i)});
    forward_step.add(increment(i));
    forward.add(code_whilet{binary_relation_exprt{i, ID_lt, n}, forward_step});
    f.body.add(code_ifthenelset{
      and_exprt{
        same_object(dst, src),
        binary_relation_exprt{pointer_offset(dst), ID_gt, pointer_offset(src)}},
      std::move(backward),
      std::move(forward)});
    code_blockt pad;
    pad.add(code_frontend_assignt{byte_at(dst, i), blank()});
    pad.add(increment(i));
    f.body.add(code_frontend_assignt{i, n});
    f.body.add(code_whilet{binary_relation_exprt{i, ID_lt, dst_len}, pad});
    f.define(empty_typet{});
  }
  else if(helper == "compare")
  {
    // F2023 10.1.5.5.1: the shorter operand is padded with blanks; the
    // collating sequence is ASCII, as in gfortran
    const symbol_exprt a = f.parameter("a", pointer);
    const symbol_exprt a_len = f.parameter("a_len", length);
    const symbol_exprt b = f.parameter("b", pointer);
    const symbol_exprt b_len = f.parameter("b_len", length);
    const symbol_exprt n = f.variable("n", length);
    const symbol_exprt i = f.variable("i", length);
    const symbol_exprt ca = f.variable("ca", byte_type());
    const symbol_exprt cb = f.variable("cb", byte_type());
    f.body.add(code_frontend_assignt{
      n, if_exprt{binary_relation_exprt{a_len, ID_gt, b_len}, a_len, b_len}});
    f.body.add(code_frontend_assignt{i, zero});
    code_blockt step;
    step.add(code_frontend_assignt{
      ca,
      if_exprt{
        binary_relation_exprt{i, ID_lt, a_len}, byte_at(a, i), blank()}});
    step.add(code_frontend_assignt{
      cb,
      if_exprt{
        binary_relation_exprt{i, ID_lt, b_len}, byte_at(b, i), blank()}});
    step.add(code_ifthenelset{
      notequal_exprt{ca, cb},
      code_frontend_returnt{if_exprt{
        binary_relation_exprt{ca, ID_lt, cb},
        from_integer(-1, signed_int_type()),
        from_integer(1, signed_int_type())}}});
    step.add(increment(i));
    f.body.add(code_whilet{binary_relation_exprt{i, ID_lt, n}, step});
    f.body.add(code_frontend_returnt{from_integer(0, signed_int_type())});
    f.define(signed_int_type());
  }
  else if(helper == "concatenate")
  {
    // F2023 10.1.5.3: the characters of a, then those of b
    const symbol_exprt dst = f.parameter("dst", pointer);
    const symbol_exprt a = f.parameter("a", pointer);
    const symbol_exprt a_len = f.parameter("a_len", length);
    const symbol_exprt b = f.parameter("b", pointer);
    const symbol_exprt b_len = f.parameter("b_len", length);
    const symbol_exprt i = f.variable("i", length);
    f.body.add(code_frontend_assignt{i, zero});
    code_blockt first;
    first.add(code_frontend_assignt{byte_at(dst, i), byte_at(a, i)});
    first.add(increment(i));
    f.body.add(code_whilet{binary_relation_exprt{i, ID_lt, a_len}, first});
    f.body.add(code_frontend_assignt{i, zero});
    code_blockt second;
    second.add(
      code_frontend_assignt{byte_at(dst, plus_exprt{a_len, i}), byte_at(b, i)});
    second.add(increment(i));
    f.body.add(code_whilet{binary_relation_exprt{i, ID_lt, b_len}, second});
    f.define(empty_typet{});
  }
  else if(helper == "index")
  {
    // F2023 16.9.100: the first position of t in s, 0 if there is none;
    // 1 if t has length zero
    const symbol_exprt s = f.parameter("s", pointer);
    const symbol_exprt s_len = f.parameter("s_len", length);
    const symbol_exprt t = f.parameter("t", pointer);
    const symbol_exprt t_len = f.parameter("t_len", length);
    const symbol_exprt i = f.variable("i", length);
    const symbol_exprt k = f.variable("k", length);
    f.body.add(code_ifthenelset{
      binary_relation_exprt{t_len, ID_gt, s_len},
      code_frontend_returnt{from_integer(0, signed_int_type())}});
    f.body.add(code_frontend_assignt{i, zero});
    code_blockt outer;
    outer.add(code_frontend_assignt{k, zero});
    code_blockt inner;
    inner.add(increment(k));
    outer.add(code_whilet{
      and_exprt{
        binary_relation_exprt{k, ID_lt, t_len},
        equal_exprt{byte_at(s, plus_exprt{i, k}), byte_at(t, k)}},
      inner});
    outer.add(code_ifthenelset{
      equal_exprt{k, t_len},
      code_frontend_returnt{typecast_exprt{
        plus_exprt{i, from_integer(1, length)}, signed_int_type()}}});
    outer.add(increment(i));
    f.body.add(code_whilet{
      binary_relation_exprt{i, ID_le, minus_exprt{s_len, t_len}}, outer});
    f.body.add(code_frontend_returnt{from_integer(0, signed_int_type())});
    f.define(signed_int_type());
  }
  else if(helper == "havoc")
  {
    // the characters read by input that is not modelled
    const symbol_exprt dst = f.parameter("dst", pointer);
    const symbol_exprt dst_len = f.parameter("dst_len", length);
    const symbol_exprt i = f.variable("i", length);
    f.body.add(code_frontend_assignt{i, zero});
    code_blockt step;
    step.add(code_frontend_assignt{
      byte_at(dst, i), side_effect_expr_nondett{byte_type(), location}});
    step.add(increment(i));
    f.body.add(code_whilet{binary_relation_exprt{i, ID_lt, dst_len}, step});
    f.define(empty_typet{});
  }
  else
    UNREACHABLE;
  return name;
}

/// a call of a generated function
static side_effect_expr_function_callt call(
  const namespacet &ns,
  const irep_idt &function,
  exprt::operandst arguments,
  const source_locationt &location)
{
  const symbolt &symbol = ns.lookup(function);
  return side_effect_expr_function_callt{
    fortran_typecheckt::symbol_expr(symbol, location),
    std::move(arguments),
    to_code_type(symbol.type).return_type(),
    location};
}

static codet as_code(exprt expr, const source_locationt &location)
{
  code_expressiont code{std::move(expr)};
  code.add_source_location() = location;
  return std::move(code);
}

codet fortran_typecheckt::character_assign(
  const exprt &target,
  const exprt &value,
  const source_locationt &location)
{
  if(!is_character(value.type()))
    error(location, "a CHARACTER value is required");
  return as_code(
    call(
      ns,
      character_helper("assign"),
      {character_address(target),
       character_length(target),
       character_address(value),
       character_length(value)},
      location),
    location);
}

exprt fortran_typecheckt::character_compare(
  const exprt &a,
  const exprt &b,
  const source_locationt &location)
{
  return call(
    ns,
    character_helper("compare"),
    {character_address(a),
     character_length(a),
     character_address(b),
     character_length(b)},
    location);
}

exprt fortran_typecheckt::character_index(
  const exprt &s,
  const exprt &t,
  const source_locationt &location)
{
  return call(
    ns,
    character_helper("index"),
    {character_address(s),
     character_length(s),
     character_address(t),
     character_length(t)},
    location);
}

codet fortran_typecheckt::character_havoc(
  const exprt &object,
  const source_locationt &location)
{
  return as_code(
    call(
      ns,
      character_helper("havoc"),
      {character_address(object), character_length(object)},
      location),
    location);
}

exprt fortran_typecheckt::character_temporary(
  const exprt &length,
  const std::function<codet(const exprt &)> &initialize,
  const source_locationt &location)
{
  const typet type = character_type(simplify_expr(length, ns));
  side_effect_exprt temporary{ID_temporary_object, type, location};
  temporary.set(ID_mode, ID_fortran);
  // goto_convert replaces new_object by the temporary it declares
  temporary.add(ID_initializer) = initialize(exprt{"new_object", type});
  return std::move(temporary);
}

exprt fortran_typecheckt::character_concatenation(
  const exprt &a,
  const exprt &b,
  const source_locationt &location)
{
  return character_temporary(
    plus_exprt{character_length(a), character_length(b)},
    [&](const exprt &result) -> codet
    {
      return as_code(
        call(
          ns,
          character_helper("concatenate"),
          {character_address(result),
           character_address(a),
           character_length(a),
           character_address(b),
           character_length(b)},
          location),
        location);
    },
    location);
}

exprt fortran_typecheckt::character_of_length(
  const exprt &value,
  const exprt &length,
  const source_locationt &location)
{
  if(!is_character(value.type()))
    error(location, "a CHARACTER value is required");
  if(simplify_expr(character_length(value), ns) == simplify_expr(length, ns))
    return value;
  return character_temporary(
    length,
    [&](const exprt &result) -> codet
    { return character_assign(result, value, location); },
    location);
}

// ---- literals and constants ----

/// a symbol name for the bytes of a literal
static std::string literal_name(const std::string &text)
{
  std::ostringstream name;
  name << "__fortran_literal_" << text.size() << '_';
  for(const char c : text)
  {
    name << std::hex << std::setw(2) << std::setfill('0')
         << static_cast<unsigned>(static_cast<unsigned char>(c));
  }
  return name.str();
}

exprt fortran_typecheckt::character_literal(
  const std::string &text,
  const source_locationt &location)
{
  const std::string name = literal_name(text);
  if(!symbol_table.has_symbol(name))
  {
    const typet type = character_type(from_integer(text.size(), index_type()));
    array_exprt value{{}, to_array_type(type)};
    for(const char c : text)
    {
      value.operands().push_back(
        from_integer(static_cast<unsigned char>(c), byte_type()));
    }
    symbolt symbol{name, type, ID_fortran};
    symbol.base_name = name;
    symbol.pretty_name = "'" + text + "'";
    symbol.value = std::move(value);
    symbol.location = location;
    symbol.is_static_lifetime = true;
    symbol.is_lvalue = true;
    symbol.is_file_local = true;
    symbol_table.add(symbol);
  }
  return symbol_expr(ns.lookup(name), location);
}

std::optional<std::string>
fortran_typecheckt::character_text(const exprt &object)
{
  if(object.id() != ID_symbol)
    return {};
  const symbolt *symbol =
    symbol_table.lookup(to_symbol_expr(object).get_identifier());
  if(
    symbol == nullptr || !is_character(symbol->type) ||
    symbol->value.id() != ID_array ||
    !has_prefix(id2string(symbol->name), "__fortran_literal_"))
  {
    return {};
  }
  std::string text;
  for(const auto &c : symbol->value.operands())
  {
    const auto value = numeric_cast<mp_integer>(c);
    if(!value.has_value())
      return {};
    text += static_cast<char>(value->to_long());
  }
  return text;
}

std::optional<std::string>
fortran_typecheckt::character_constant(const fortran_exprt &expr)
{
  // F2023 10.1.12: a constant expression of type CHARACTER
  using kt = fortran_exprt::kindt;
  switch(expr.kind)
  {
  case kt::CHARACTER_LITERAL:
    return expr.text;
  case kt::PAREN:
    return character_constant(*expr.operands[0]);
  case kt::NAME:
  {
    auto it = unit.entities.find(expr.text);
    if(it == unit.entities.end() || it->second.kind != entityt::kindt::CONSTANT)
    {
      return {};
    }
    return character_text(it->second.value);
  }
  case kt::BINARY:
  {
    if(expr.binary_op != fortran_binary_opt::CONCAT)
      return {};
    const auto a = character_constant(*expr.operands[0]);
    const auto b = character_constant(*expr.operands[1]);
    if(!a.has_value() || !b.has_value())
      return {};
    return *a + *b;
  }
  case kt::PART_REF:
  case kt::SUBSTRING:
  {
    if(!is_substring(expr))
      return {};
    const auto parent = character_constant(*expr.operands[0]);
    if(!parent.has_value())
      return {};
    const fortran_exprt &range = *expr.operands[1];
    const auto first = range.operands[0] ? integer_constant(*range.operands[0])
                                         : std::optional<mp_integer>{1};
    const auto last = range.operands[1]
                        ? integer_constant(*range.operands[1])
                        : std::optional<mp_integer>{parent->size()};
    if(!first.has_value() || !last.has_value())
      return {};
    if(*first > *last)
      return std::string{};
    if(*first < 1 || *last > parent->size())
      error(expr.location, "the substring is out of range");
    return parent->substr(
      numeric_cast_v<std::size_t>(*first - 1),
      numeric_cast_v<std::size_t>(*last - *first + 1));
  }
  case kt::INTEGER_LITERAL:
  case kt::UNSIGNED_LITERAL:
  case kt::REAL_LITERAL:
  case kt::COMPLEX_LITERAL:
  case kt::LOGICAL_LITERAL:
  case kt::BOZ_LITERAL:
  case kt::HOLLERITH_LITERAL:
  case kt::COMPONENT:
  case kt::UNARY:
  case kt::ARRAY_CONSTRUCTOR:
  case kt::IMPLIED_DO:
  case kt::RANGE:
  case kt::KEYWORD:
  case kt::ALT_RETURN:
  case kt::STAR:
  case kt::IMAGE_SELECTOR:
    break;
  }
  return {};
}

// ---- substrings ----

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

exprt fortran_typecheckt::substring(
  const exprt &parent,
  const fortran_exprt &range,
  const source_locationt &location)
{
  // F2023 9.4.1
  if(!is_character(parent.type()))
    error(location, "a substring requires a CHARACTER variable");
  if(range.operands[2])
    error(location, "a substring has no stride");
  const exprt length = character_length(parent);
  code_blockt setup;
  auto point = [&](const fortran_expr_ptrt &bound, const exprt &otherwise)
  {
    if(!bound)
      return otherwise;
    exprt value = convert_to(convert_expr(*bound), index_type());
    if(has_subexpr(value, ID_side_effect))
    {
      const symbol_exprt once = new_temporary(index_type(), location);
      setup.add(assign(once, value, location));
      return exprt{once};
    }
    return value;
  };
  const exprt first =
    simplify_expr(point(range.operands[0], from_integer(1, index_type())), ns);
  const exprt last = simplify_expr(point(range.operands[1], length), ns);
  const exprt nonempty = binary_relation_exprt{first, ID_le, last};
  // MAX(l - f + 1, 0)
  const exprt substring_length = simplify_expr(
    if_exprt{
      nonempty,
      plus_exprt{minus_exprt{last, first}, from_integer(1, index_type())},
      from_integer(0, index_type())},
    ns);
  std::vector<checkt> bounds;
  if(checks.bounds)
  {
    // both points within the parent string unless the substring is empty
    bounds.push_back(
      {or_exprt{
         not_exprt{nonempty},
         binary_relation_exprt{first, ID_ge, from_integer(1, index_type())}},
       "array bounds",
       "substring starting point within the string"});
    bounds.push_back(
      {or_exprt{
         not_exprt{nonempty}, binary_relation_exprt{last, ID_le, length}},
       "array bounds",
       "substring ending point within the string"});
  }
  const exprt start = character_address(parent);
  const exprt address = with_checks(
    simplify_expr(
      if_exprt{
        nonempty,
        plus_exprt{start, minus_exprt{first, from_integer(1, index_type())}},
        start},
      ns),
    std::move(setup),
    bounds,
    location);
  exprt result = dereference_exprt{
    typecast_exprt{address, pointer_type(character_type(substring_length))}};
  result.add_source_location() = location;
  return result;
}
