/*******************************************************************\

Module: ANSI-C Language Type Checking

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// The semantics of the __builtin_neon_* builtins with which Clang's
/// arm_neon.h implements the lane access, load and store intrinsics

#include <util/arith_tools.h>
#include <util/bitvector_expr.h>
#include <util/bitvector_types.h>
#include <util/byte_operators.h>
#include <util/c_types.h>
#include <util/config.h>
#include <util/expr_util.h>
#include <util/floatbv_expr.h>
#include <util/ieee_float.h>
#include <util/pointer_expr.h>
#include <util/pointer_offset_size.h>
#include <util/prefix.h>
#include <util/simplify_expr.h>
#include <util/std_code.h>
#include <util/symbol_table_base.h>

#include "c_expr.h"
#include "c_typecheck_base.h"

#include <optional>

/// The size in bytes of the elements of the vectors that a NEON type code
/// (Clang's NeonTypeFlags, clang/include/clang/Basic/TargetBuiltins.h)
/// describes: the code's lowest four bits are Int8, Int16, Int32, Int64,
/// Poly8, Poly16, Poly64, Poly128, Float16, Float32, Float64, BFloat16 and
/// MFloat8 (0 to 12), bit 4 marks unsigned and bit 5 128-bit vectors.
/// \param type_code: the simplified last argument of a polymorphic builtin
/// \return the size, or nothing if \p type_code is not a valid code
static std::optional<std::size_t> neon_element_size(const exprt &type_code)
{
  const auto code = numeric_cast<mp_integer>(type_code);
  if(!code.has_value() || *code < 0 || *code > 0x3f)
    return {};

  static const std::size_t sizes[] = {1, 2, 4, 8, 1, 2, 8, 16, 2, 4, 8, 2, 1};
  const std::size_t element_type = numeric_cast_v<std::size_t>(*code % 16);
  if(element_type >= sizeof(sizes) / sizeof(sizes[0]))
    return {};

  return sizes[element_type];
}

/// The bits of a value as a value of another type of the same size.
/// \param expr: the value
/// \param type: the type, of the same size as that of \p expr
/// \return \p expr, a cast between integer types, or a bit cast
static exprt reinterpret(const exprt &expr, const typet &type)
{
  if(expr.type() == type)
    return expr;
  else if(
    (expr.type().id() == ID_signedbv || expr.type().id() == ID_unsignedbv) &&
    (type.id() == ID_signedbv || type.id() == ID_unsignedbv))
  {
    // a conversion between integers of the same width keeps the bits
    return typecast_exprt{expr, type};
  }
  else
    return bit_cast_exprt{expr, type}.lower();
}

/// A lane argument, which must be a constant in [0, \p lanes), as Clang's
/// semantic analysis requires (SemaARM.cpp, CheckNeonBuiltinFunctionCall).
/// \param lane: the argument
/// \param lanes: the number of lanes of the vector
/// \param name: the name of the builtin, for the error message
/// \param ns: the namespace
/// \return the lane, or nothing if \p lane is not a constant
/// \throws invalid_source_file_exceptiont if \p lane is out of range
static std::optional<mp_integer> neon_lane(
  const exprt &lane,
  std::size_t lanes,
  const irep_idt &name,
  const namespacet &ns)
{
  const auto value = numeric_cast<mp_integer>(simplify_expr(lane, ns));
  if(!value.has_value())
    return {};
  if(*value < 0 || *value >= lanes)
  {
    throw invalid_source_file_exceptiont{
      "argument value " + integer2string(*value) + " of '" + id2string(name) +
        "' is outside the valid range [0, " + std::to_string(lanes - 1) + "]",
      lane.source_location()};
  }
  return value;
}

/// The object that a pointer points to, as an object of another type.
/// \param pointer: a pointer, of type `void *` or `const void *`
/// \param type: the type of the object
/// \return the dereference of \p pointer, cast to a pointer to \p type
static dereference_exprt object(const exprt &pointer, const typet &type)
{
  return dereference_exprt{typecast_exprt{pointer, pointer_type(type)}};
}

/// An assignment whose value is not used, for a builtin that returns void.
/// \param lhs: the object to assign to
/// \param rhs: the value to assign
/// \param location: the source location of the call
/// \return the assignment, cast to void
static exprt
store(const exprt &lhs, const exprt &rhs, const source_locationt &location)
{
  return typecast_exprt{
    side_effect_expr_assignt{lhs, rhs, location}, empty_typet{}};
}

/// The minimum or maximum of two floating-point lanes as AArch64's FMIN and
/// FMAX compute it (with the default FPCR of Linux: no flush to zero, NaNs
/// propagated): a signalling NaN operand, made quiet, the first one first;
/// then a quiet NaN operand, the first one first; then the smaller (larger)
/// number, where -0 is smaller than +0.
/// \param a_bits: the bits of the first lane
/// \param b_bits: the bits of the second lane, of the type of \p a_bits
/// \param type: the floating-point type of the lanes
/// \param min: whether to compute the minimum (else the maximum)
/// \return the bits of the result, of the type of \p a_bits
static exprt float_min_max(
  const exprt &a_bits,
  const exprt &b_bits,
  const floatbv_typet &type,
  bool min)
{
  const std::size_t quiet_bit = type.get_f() - 1;
  const exprt a_value = bit_cast_exprt{a_bits, type}.lower();
  const exprt b_value = bit_cast_exprt{b_bits, type}.lower();
  const auto signalling = [quiet_bit](const exprt &value, const exprt &bits)
  {
    return and_exprt{
      isnan_exprt{value},
      not_exprt{extractbit_exprt{bits, from_integer(quiet_bit, size_type())}}};
  };
  const auto quiet = [quiet_bit](const exprt &bits)
  { return bitor_exprt{bits, from_integer(power(2, quiet_bit), bits.type())}; };
  const irep_idt relation = min ? ID_lt : ID_gt;
  // equal numbers have the same bits, except for zeros of different signs
  const exprt equal = min ? exprt{bitor_exprt{a_bits, b_bits}}
                          : exprt{bitand_exprt{a_bits, b_bits}};
  return if_exprt{
    signalling(a_value, a_bits),
    quiet(a_bits),
    if_exprt{
      signalling(b_value, b_bits),
      quiet(b_bits),
      if_exprt{
        isnan_exprt{a_value},
        a_bits,
        if_exprt{
          isnan_exprt{b_value},
          b_bits,
          if_exprt{
            binary_relation_exprt{a_value, relation, b_value},
            a_bits,
            if_exprt{
              binary_relation_exprt{b_value, relation, a_value},
              b_bits,
              equal}}}}}};
}

/// The value of an element-wise minimum or maximum: vmin_v, vminq_v, vmax_v
/// and vmaxq_v (vector, vector, type code), and vmin_f16, vminq_f16, vmax_f16
/// and vmaxq_f16, which Clang passes the type code of float16, too. Clang
/// generates SMIN, UMIN, FMIN, SMAX, UMAX or FMAX for them on AArch64 (and
/// arm.neon.vmins, vminu, vmaxs or vmaxu on 32-bit ARM). Each lane of the
/// value uses the arguments, so that a call with arguments that have side
/// effects is left as it is.
/// \param builtin: the name of the builtin without `__builtin_neon_`
/// \param expr: the call, with type-checked arguments
/// \param aarch64: whether the target is AArch64; on 32-bit ARM, where the
///   floating-point semantics of NEON differ, only integer lanes are handled
/// \param ns: the namespace
/// \return the value, or nil if the call is not of this form
static exprt neon_min_max(
  const std::string &builtin,
  const side_effect_expr_function_callt &expr,
  bool aarch64,
  const namespacet &ns)
{
  const bool min = builtin == "vmin_v" || builtin == "vminq_v" ||
                   builtin == "vmin_f16" || builtin == "vminq_f16";
  const bool max = builtin == "vmax_v" || builtin == "vmaxq_v" ||
                   builtin == "vmax_f16" || builtin == "vmaxq_f16";
  const exprt::operandst &arguments = expr.arguments();
  if(
    (!min && !max) || arguments.size() != 3 ||
    arguments[0].type().id() != ID_vector ||
    arguments[1].type() != arguments[0].type() ||
    expr.type() != arguments[0].type() ||
    has_subexpr(arguments[0], ID_side_effect) ||
    has_subexpr(arguments[1], ID_side_effect))
  {
    return nil_exprt{};
  }

  const auto code = numeric_cast<mp_integer>(simplify_expr(arguments[2], ns));
  const auto vector_size = pointer_offset_size(arguments[0].type(), ns);
  if(!code.has_value() || *code < 0 || *code > 0x3f || !vector_size)
    return nil_exprt{};
  const std::size_t vector_bytes = numeric_cast_v<std::size_t>(*vector_size);
  // NeonTypeFlags: Int8 to Int64, Float16, Float32 and Float64
  const std::size_t element_kind = numeric_cast_v<std::size_t>(*code % 16);
  const bool is_unsigned = (*code / 16) % 2 == 1;
  std::optional<floatbv_typet> float_type;
  std::size_t element_bytes;
  if(element_kind <= 3)
    element_bytes = std::size_t{1} << element_kind;
  else if(element_kind >= 8 && element_kind <= 10 && aarch64)
  {
    const ieee_float_spect spec =
      element_kind == 8   ? ieee_float_spect::half_precision()
      : element_kind == 9 ? ieee_float_spect::single_precision()
                          : ieee_float_spect::double_precision();
    float_type = spec.to_type();
    element_bytes = std::size_t{2} << (element_kind - 8);
  }
  else
    return nil_exprt{};
  if(vector_bytes % element_bytes != 0)
    return nil_exprt{};
  const std::size_t lanes = vector_bytes / element_bytes;

  const unsignedbv_typet bits_type{element_bytes * 8};
  const typet lane_type = float_type.has_value() || is_unsigned
                            ? typet{bits_type}
                            : typet{signedbv_typet{element_bytes * 8}};
  const vector_typet lane_vector_type{
    c_index_type(), lane_type, from_integer(lanes, c_index_type())};
  const exprt a = reinterpret(arguments[0], lane_vector_type);
  const exprt b = reinterpret(arguments[1], lane_vector_type);
  exprt::operandst result;
  result.reserve(lanes);
  for(std::size_t k = 0; k < lanes; ++k)
  {
    const exprt index = from_integer(k, c_index_type());
    const index_exprt a_lane{a, index}, b_lane{b, index};
    if(float_type.has_value())
      result.push_back(float_min_max(a_lane, b_lane, *float_type, min));
    else
    {
      result.push_back(if_exprt{
        binary_relation_exprt{a_lane, min ? ID_lt : ID_gt, b_lane},
        a_lane,
        b_lane});
    }
  }
  return reinterpret(
    vector_exprt{std::move(result), lane_vector_type}, expr.type());
}

/// The value of a lane access: vget_lane_*, vgetq_lane_* and vdup[bhsd]_lane*
/// (vector, lane) give a lane as a scalar, and vset_lane_* and vsetq_lane_*
/// (scalar, vector, lane) give the vector with a lane replaced.
/// \param builtin: the name of the builtin without `__builtin_neon_`
/// \param expr: the call, with type-checked arguments
/// \param ns: the namespace
/// \return the value, or nil if the call is not of this form
static exprt neon_lane_access(
  const std::string &builtin,
  const side_effect_expr_function_callt &expr,
  const namespacet &ns)
{
  const irep_idt &name = to_symbol_expr(expr.function()).identifier();
  const exprt::operandst &arguments = expr.arguments();

  const bool get =
    has_prefix(builtin, "vget_lane_") || has_prefix(builtin, "vgetq_lane_") ||
    has_prefix(builtin, "vdupb_lane") || has_prefix(builtin, "vduph_lane") ||
    has_prefix(builtin, "vdups_lane") || has_prefix(builtin, "vdupd_lane");
  const bool set =
    has_prefix(builtin, "vset_lane_") || has_prefix(builtin, "vsetq_lane_");
  const std::size_t vector_argument = get ? 0 : 1;
  if(
    (!(get && arguments.size() == 2) && !(set && arguments.size() == 3)) ||
    arguments[vector_argument].type().id() != ID_vector)
  {
    return nil_exprt{};
  }

  const exprt &vector = arguments[vector_argument];
  const vector_typet &vector_type = to_vector_type(vector.type());
  const auto lanes = numeric_cast<std::size_t>(vector_type.size());
  if(!lanes.has_value())
    return nil_exprt{};
  const auto lane = neon_lane(arguments.back(), *lanes, name, ns);
  if(!lane.has_value())
    return nil_exprt{};
  const exprt index = from_integer(*lane, c_index_type());

  if(get)
  {
    // the bits of the lane as a value of the result type
    return reinterpret(
      index_exprt{vector, index, vector_type.element_type()}, expr.type());
  }
  else if(vector_type == expr.type())
  {
    // the vector with the bits of the scalar in the lane
    return with_exprt{
      vector, index, reinterpret(arguments[0], vector_type.element_type())};
  }
  else
    return nil_exprt{};
}

/// The value of a load or store of vectors: vld1* and vldap1*, vst1* and
/// vstl1*, for vectors of a type that the last argument, a type code, gives
/// (`_v`), or of bfloat16 (`_bf16`). The variants `_lane` load or store one
/// lane, `_dup` loads one lane into all lanes, and `_x2` to `_x4` load or store
/// that many vectors. A lane load or store with acquire or release semantics
/// (vldap1, vstl1) is an ordinary one here.
/// \param builtin: the name of the builtin without `__builtin_neon_`
/// \param expr: the call, with type-checked arguments
/// \param ns: the namespace
/// \return the value, or nil if the call is not of one of these forms
static exprt neon_load_store(
  const std::string &builtin,
  const side_effect_expr_function_callt &expr,
  const namespacet &ns)
{
  const irep_idt &name = to_symbol_expr(expr.function()).identifier();
  const exprt::operandst &arguments = expr.arguments();
  const source_locationt &location = expr.source_location();

  const bool load =
    has_prefix(builtin, "vld1_") || has_prefix(builtin, "vld1q_") ||
    has_prefix(builtin, "vldap1_lane_") || has_prefix(builtin, "vldap1q_lane_");
  const bool store_vectors =
    has_prefix(builtin, "vst1_") || has_prefix(builtin, "vst1q_") ||
    has_prefix(builtin, "vstl1_lane_") || has_prefix(builtin, "vstl1q_lane_");
  if((!load && !store_vectors) || arguments.size() < 2)
    return nil_exprt{};

  const bool lane_variant = builtin.find("_lane") != std::string::npos;
  const bool dup_variant = builtin.find("_dup_") != std::string::npos;
  std::size_t tuple_size = 1;
  if(builtin.find("_x2") != std::string::npos)
    tuple_size = 2;
  else if(builtin.find("_x3") != std::string::npos)
    tuple_size = 3;
  else if(builtin.find("_x4") != std::string::npos)
    tuple_size = 4;

  // The vector type is that of the result of a load of one vector or of the
  // argument after the pointer. Loads of two to four vectors store them
  // through a pointer, the first argument: Clang's builtins are for 64-bit
  // and (q) 128-bit vectors.
  const typet &vector_type =
    load && tuple_size == 1 ? expr.type() : arguments[1].type();
  const auto vector_size = pointer_offset_size(vector_type, ns);
  const std::size_t vector_bytes =
    vector_type.id() == ID_vector && vector_size.has_value()
      ? numeric_cast_v<std::size_t>(*vector_size)
      : (has_prefix(builtin, "vld1q_") ? 16 : 8);
  const auto element_size =
    neon_element_size(simplify_expr(arguments.back(), ns));
  if(
    !element_size.has_value() || (vector_bytes != 8 && vector_bytes != 16) ||
    vector_bytes % *element_size != 0)
  {
    return nil_exprt{};
  }
  const unsignedbv_typet element_type{*element_size * 8};
  const std::size_t lanes = vector_bytes / *element_size;

  if(
    lane_variant && arguments.size() == 4 && arguments[1].type() == vector_type)
  {
    // load: (pointer, vector, lane, code), the vector with one lane loaded;
    // store: (pointer, vector, lane, code), store one lane
    const auto lane = neon_lane(arguments[2], lanes, name, ns);
    if(!lane.has_value())
      return nil_exprt{};
    const exprt offset = from_integer(*lane * *element_size, c_index_type());
    if(load && arguments[1].type() == expr.type())
    {
      return make_byte_update(
        arguments[1], offset, object(arguments[0], element_type));
    }
    else if(store_vectors)
    {
      return store(
        object(arguments[0], element_type),
        make_byte_extract(arguments[1], offset, element_type),
        location);
    }
  }
  else if(load && tuple_size > 1 && arguments.size() == 3)
  {
    // (result, pointer, code): copy the bytes of tuple_size vectors
    const array_typet bytes{
      unsignedbv_typet{8},
      from_integer(vector_bytes * tuple_size, c_index_type())};
    return store(
      object(arguments[0], bytes), object(arguments[1], bytes), location);
  }
  else if(load && dup_variant && arguments.size() == 2)
  {
    // (pointer, code): the loaded lane in every lane
    const vector_typet lane_vector_type{
      c_index_type(), element_type, from_integer(lanes, c_index_type())};
    return reinterpret(
      vector_exprt{
        exprt::operandst(lanes, object(arguments[0], element_type)),
        lane_vector_type},
      expr.type());
  }
  else if(load && !lane_variant && arguments.size() == 2)
  {
    // (pointer, code): the vector at the pointer
    return object(arguments[0], expr.type());
  }
  else if(store_vectors && !lane_variant && arguments.size() == 2 + tuple_size)
  {
    // (pointer, vectors..., code): store the vectors one after another
    exprt::operandst vectors(
      arguments.begin() + 1, arguments.begin() + 1 + tuple_size);
    for(const exprt &vector : vectors)
    {
      if(vector.type() != vector_type)
        return nil_exprt{};
    }
    if(tuple_size == 1)
      return store(object(arguments[0], vector_type), vectors[0], location);
    const array_typet array_type{
      vector_type, from_integer(tuple_size, c_index_type())};
    return store(
      object(arguments[0], array_type),
      array_exprt{std::move(vectors), array_type},
      location);
  }

  return nil_exprt{};
}

exprt c_typecheck_baset::typecheck_clang_neon_builtin(
  side_effect_expr_function_callt &expr)
{
  if(
    (config.ansi_c.arch != "arm64" && config.ansi_c.arch != "arm" &&
     config.ansi_c.arch != "armel" && config.ansi_c.arch != "armhf") ||
    config.ansi_c.mode != configt::ansi_ct::flavourt::CLANG ||
    expr.function().id() != ID_symbol)
  {
    return nil_exprt{};
  }

  const irep_idt &identifier = to_symbol_expr(expr.function()).identifier();
  const std::string &name = id2string(identifier);
  const std::string prefix = "__builtin_neon_";
  if(!has_prefix(name, prefix))
    return nil_exprt{};

  // only the declarations of builtin_factory, not functions that the program
  // declares or defines
  const symbolt *symbol = symbol_table.lookup(identifier);
  if(
    symbol == nullptr || symbol->value.is_not_nil() ||
    !symbol->location.is_built_in())
  {
    return nil_exprt{};
  }

  const std::string builtin = name.substr(prefix.size());
  exprt result =
    neon_min_max(builtin, expr, config.ansi_c.arch == "arm64", *this);
  if(result.is_nil())
    result = neon_lane_access(builtin, expr, *this);
  if(result.is_nil())
    result = neon_load_store(builtin, expr, *this);

  if(result.is_not_nil())
    result.add_source_location() = expr.source_location();
  return result;
}
