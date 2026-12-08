/*******************************************************************\

Module: ANSI-C Language Type Checking

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// The semantics of the __builtin_neon_* builtins with which Clang's
/// arm_neon.h implements the lane access, load and store intrinsics,
/// including the loads and stores of multiple structures

#include <util/arith_tools.h>
#include <util/bitvector_types.h>
#include <util/byte_operators.h>
#include <util/c_types.h>
#include <util/config.h>
#include <util/pointer_expr.h>
#include <util/pointer_offset_size.h>
#include <util/prefix.h>
#include <util/simplify_expr.h>
#include <util/std_code.h>
#include <util/symbol_table_base.h>

#include "c_expr.h"
#include "c_typecheck_base.h"

#include <optional>
#include <vector>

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
    const vector_typet lanes_type{
      c_index_type(), element_type, from_integer(lanes, c_index_type())};
    return reinterpret(
      vector_exprt{
        exprt::operandst(lanes, object(arguments[0], element_type)),
        lanes_type},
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

/// The type of a vector of \p lanes lanes of type \p element_type.
/// \param element_type: the type of the lanes
/// \param lanes: the number of lanes
/// \return the vector type
static vector_typet lanes_type(const typet &element_type, std::size_t lanes)
{
  return vector_typet{
    c_index_type(), element_type, from_integer(lanes, c_index_type())};
}

/// A vector of lanes of a vector, which is an operand once, so that side
/// effects in it happen once.
/// \param vector: a vector
/// \param indices: the lanes of \p vector that make up the result
/// \return the vector of the selected lanes
static shuffle_vector_exprt
shuffle_lanes(exprt vector, const std::vector<std::size_t> &indices)
{
  exprt::operandst index_operands;
  index_operands.reserve(indices.size());
  for(const std::size_t index : indices)
    index_operands.push_back(from_integer(index, c_index_type()));
  return shuffle_vector_exprt{std::move(vector), {}, std::move(index_operands)};
}

/// The loads and stores of multiple structures
enum class structure_accesst
{
  /// vld2 to vld4: de-interleave the elements of memory into the vectors
  LOAD,
  /// vld2_dup to vld4_dup: element j of memory in all lanes of vector j
  LOAD_DUP,
  /// vld2_lane to vld4_lane: element j of memory in one lane of vector j
  LOAD_LANE,
  /// vst2 to vst4: interleave the lanes of the vectors into memory
  STORE,
  /// vst2_lane to vst4_lane: one lane of vector j to element j of memory
  STORE_LANE
};

/// The lanes of the source of a load or store of multiple structures that make
/// up its destination. For loads, the source is the memory that the load
/// reads, which follows the lanes of the vector arguments for `_lane`; for
/// stores, it is the lanes of the vectors, one vector after another.
/// \param access: the kind of load or store
/// \param tuple_size: the number n of vectors, 2 to 4
/// \param lanes: the number l of lanes of each vector
/// \param lane: the lane of a `_lane` variant
/// \return the source lane of each lane of the destination
static std::vector<std::size_t> structure_indices(
  structure_accesst access,
  std::size_t tuple_size,
  std::size_t lanes,
  std::size_t lane)
{
  const std::size_t elements = tuple_size * lanes;
  std::vector<std::size_t> indices;
  if(access == structure_accesst::STORE_LANE)
  {
    for(std::size_t j = 0; j < tuple_size; ++j)
      indices.push_back(j * lanes + lane);
    return indices;
  }

  indices.resize(elements);
  for(std::size_t j = 0; j < tuple_size; ++j)
  {
    for(std::size_t k = 0; k < lanes; ++k)
    {
      // lane k of vector j is element k * n + j of memory
      if(access == structure_accesst::LOAD)
        indices[j * lanes + k] = k * tuple_size + j;
      else if(access == structure_accesst::LOAD_DUP)
        indices[j * lanes + k] = j;
      else if(access == structure_accesst::LOAD_LANE)
        indices[j * lanes + k] = k == lane ? elements + j : j * lanes + k;
      else
        indices[k * tuple_size + j] = j * lanes + k;
    }
  }
  return indices;
}

/// The value of a load or store of two to four vectors that de-interleaves or
/// interleaves their lanes: vld2* to vld4* and vst2* to vst4* (the ACLE's
/// loads and stores of multiple 2-, 3- or 4-element structures), for vectors
/// of a type that the last argument, a type code, gives (`_v`), or of
/// bfloat16 (`_bf16`). For n vectors of l lanes, lane k of vector j is element
/// k * n + j of memory. The variants `_lane` load or store lane k of vector j
/// from or to element j of memory, and `_dup` loads element j into all lanes
/// of vector j. Loads store the n vectors through their first argument. Each
/// argument is an operand of the value once.
/// \param builtin: the name of the builtin without `__builtin_neon_`
/// \param expr: the call, with type-checked arguments
/// \param ns: the namespace
/// \return an assignment cast to void, or nil if the call is not of one of
///   these forms
static exprt neon_load_store_multiple(
  const std::string &builtin,
  const side_effect_expr_function_callt &expr,
  const namespacet &ns)
{
  // vld<n>[q][_lane|_dup]_{v|bf16} and vst<n>[q][_lane]_{v|bf16}
  if(
    builtin.size() < 6 ||
    (!has_prefix(builtin, "vld") && !has_prefix(builtin, "vst")) ||
    builtin[3] < '2' || builtin[3] > '4')
  {
    return nil_exprt{};
  }
  const bool load = builtin[2] == 'd';
  const std::size_t tuple_size = static_cast<std::size_t>(builtin[3] - '0');
  const bool q = builtin[4] == 'q';
  const std::string variant = builtin.substr(q ? 5 : 4);
  structure_accesst access;
  if(variant == "_v" || variant == "_bf16")
    access = load ? structure_accesst::LOAD : structure_accesst::STORE;
  else if(variant == "_lane_v" || variant == "_lane_bf16")
    access =
      load ? structure_accesst::LOAD_LANE : structure_accesst::STORE_LANE;
  else if(load && (variant == "_dup_v" || variant == "_dup_bf16"))
    access = structure_accesst::LOAD_DUP;
  else
    return nil_exprt{};
  const bool lane_variant = access == structure_accesst::LOAD_LANE ||
                            access == structure_accesst::STORE_LANE;

  // loads: (result, pointer, [vectors..., lane,] code);
  // stores: (pointer, vectors..., [lane,] code)
  const exprt::operandst &arguments = expr.arguments();
  const std::size_t first_vector = load ? 2 : 1;
  const std::size_t vector_arguments = load && !lane_variant ? 0 : tuple_size;
  if(
    arguments.size() !=
    first_vector + vector_arguments + (lane_variant ? 1 : 0) + 1)
  {
    return nil_exprt{};
  }

  const std::size_t vector_bytes = q ? 16 : 8;
  for(std::size_t i = 0; i < vector_arguments; ++i)
  {
    const typet &type = arguments[first_vector + i].type();
    const auto size = pointer_offset_size(type, ns);
    if(
      type.id() != ID_vector || type != arguments[first_vector].type() ||
      !size.has_value() || numeric_cast_v<std::size_t>(*size) != vector_bytes)
    {
      return nil_exprt{};
    }
  }

  const auto element_size =
    neon_element_size(simplify_expr(arguments.back(), ns));
  if(
    !element_size.has_value() || *element_size > vector_bytes ||
    vector_bytes % *element_size != 0)
  {
    return nil_exprt{};
  }
  const unsignedbv_typet element_type{*element_size * 8};
  const std::size_t lanes = vector_bytes / *element_size;
  const std::size_t elements = tuple_size * lanes;

  std::size_t lane = 0;
  if(lane_variant)
  {
    const auto lane_value = neon_lane(
      arguments[first_vector + vector_arguments],
      lanes,
      to_symbol_expr(expr.function()).identifier(),
      ns);
    if(!lane_value.has_value())
      return nil_exprt{};
    lane = numeric_cast_v<std::size_t>(*lane_value);
  }

  // the vector arguments, one after another
  const array_exprt vectors{
    exprt::operandst(
      arguments.begin() + first_vector,
      arguments.begin() + first_vector + vector_arguments),
    array_typet{
      arguments[first_vector].type(),
      from_integer(vector_arguments, c_index_type())}};

  // the source of the lanes and the destination
  exprt source;
  if(access == structure_accesst::LOAD)
    source = object(arguments[1], lanes_type(element_type, elements));
  else if(access == structure_accesst::LOAD_DUP)
    source = object(arguments[1], lanes_type(element_type, tuple_size));
  else if(access == structure_accesst::LOAD_LANE)
  {
    const vector_typet loaded_type = lanes_type(element_type, tuple_size);
    source = reinterpret(
      struct_exprt{
        {vectors, object(arguments[1], loaded_type)},
        struct_typet{{{"vectors", vectors.type()}, {"loaded", loaded_type}}}},
      lanes_type(element_type, elements + tuple_size));
  }
  else
    source = reinterpret(vectors, lanes_type(element_type, elements));
  const exprt destination = object(
    arguments[0],
    lanes_type(
      element_type,
      access == structure_accesst::STORE_LANE ? tuple_size : elements));

  return store(
    destination,
    shuffle_lanes(
      std::move(source), structure_indices(access, tuple_size, lanes, lane)),
    expr.source_location());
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
  exprt result = neon_lane_access(builtin, expr, *this);
  if(result.is_nil())
    result = neon_load_store(builtin, expr, *this);
  if(result.is_nil())
    result = neon_load_store_multiple(builtin, expr, *this);

  if(result.is_not_nil())
    result.add_source_location() = expr.source_location();
  return result;
}
