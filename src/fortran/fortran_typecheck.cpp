/*******************************************************************\

Module: Fortran Type Checking and Conversion

Author: Kiro

\*******************************************************************/

/// \file
/// Fortran type checking: program units, declarations and symbols.

#include "fortran_typecheck.h"

#include <util/arith_tools.h>
#include <util/c_types.h>
#include <util/config.h>
#include <util/cprover_prefix.h>
#include <util/expr_initializer.h>
#include <util/find_symbols.h>
#include <util/ieee_float.h>
#include <util/pointer_expr.h>
#include <util/pointer_offset_size.h>
#include <util/simplify_expr.h>
#include <util/std_types.h>
#include <util/symbol.h>
#include <util/symbol_table.h>

#include <algorithm>

fortran_typecheckt::fortran_typecheckt(
  symbol_table_baset &_symbol_table,
  message_handlert &message_handler,
  const fortran_checkst &_checks)
  : symbol_table(_symbol_table),
    ns(_symbol_table),
    log(message_handler),
    checks(_checks)
{
}

// ---- types ----

typet fortran_typecheckt::integer_type(std::size_t kind)
{
  return signedbv_typet{8 * kind};
}

/// The representation of REAL(10), gfortran's x87 extended precision, in
/// the storage that gfortran gives it: 16 bytes on x86_64 and x32, 12
/// bytes on i386. Other architectures have no REAL(10).
static std::optional<ieee_float_spect> extended_real_spec()
{
  const irep_idt &arch = config.ansi_c.arch;
  if(arch == "x86_64" || arch == "x32")
    return ieee_float_spect::x86_128();
  if(arch == "i386")
    return ieee_float_spect::x86_96();
  return {};
}

bool fortran_typecheckt::is_real_kind(std::size_t kind)
{
  return kind == 4 || kind == 8 || kind == 16 ||
         (kind == 10 && extended_real_spec().has_value());
}

typet fortran_typecheckt::real_type(std::size_t kind)
{
  PRECONDITION(is_real_kind(kind));
  // IEEE binary32, binary64 and binary128, and x87 extended precision
  if(kind == 4)
    return ieee_float_spect::single_precision().to_type();
  if(kind == 8)
    return ieee_float_spect::double_precision().to_type();
  if(kind == 10)
    return extended_real_spec()->to_type();
  return ieee_float_spect::quadruple_precision().to_type();
}

std::size_t fortran_typecheckt::kind_of(const typet &type)
{
  if(type.id() == ID_complex)
    return kind_of(to_complex_type(type).subtype());
  // the x87 extended format is wider than its 10 bytes of value
  if(
    type.id() == ID_floatbv &&
    ieee_float_spect{to_floatbv_type(type)}.x86_extended)
  {
    return 10;
  }
  return to_bitvector_type(type).get_width() / 8;
}

typet fortran_typecheckt::logical_type(std::size_t kind)
{
  return c_bool_typet{8 * kind};
}

typet fortran_typecheckt::complex_type(std::size_t kind)
{
  return complex_typet{real_type(kind)};
}

typet fortran_typecheckt::character_type(std::size_t length)
{
  return array_typet{
    unsignedbv_typet{8}, from_integer(length, integer_type(8))};
}

bool fortran_typecheckt::is_integer(const typet &type)
{
  return type.id() == ID_signedbv;
}

bool fortran_typecheckt::is_real(const typet &type)
{
  return type.id() == ID_floatbv;
}

bool fortran_typecheckt::is_complex(const typet &type)
{
  return type.id() == ID_complex;
}

bool fortran_typecheckt::is_logical(const typet &type)
{
  return type.id() == ID_c_bool || type.id() == ID_bool;
}

bool fortran_typecheckt::is_character(const typet &type)
{
  return type.id() == ID_array &&
         to_array_type(type).element_type() == unsignedbv_typet{8};
}

bool fortran_typecheckt::is_numeric(const typet &type)
{
  return is_integer(type) || is_real(type) || is_complex(type);
}

typet fortran_typecheckt::convert_type(
  const fortran_type_spect &spec,
  const source_locationt &location,
  const fortran_exprt **length_spec)
{
  using kt = fortran_type_spect::kindt;
  // the kind: KIND=k, (k) or the *n extension
  std::size_t kind = 4;
  if(spec.kind == kt::DOUBLE_PRECISION || spec.kind == kt::DOUBLE_COMPLEX)
    kind = 8;
  if(spec.kind == kt::BYTE)
    kind = 1;
  if(spec.kind_selector && spec.kind != kt::CHARACTER)
  {
    const auto k = integer_constant(*spec.kind_selector);
    if(!k.has_value())
      error(location, "kind type parameter is not a constant");
    if(*k < 0 || !k->is_ulong())
      error(location, "unsupported kind " + integer2string(*k));
    kind = numeric_cast_v<std::size_t>(*k);
  }
  if(!spec.star_size.empty() && spec.kind != kt::CHARACTER)
  {
    kind = std::stoul(spec.star_size);
    // COMPLEX*16 is COMPLEX(8)
    if(spec.kind == kt::COMPLEX)
      kind /= 2;
  }

  switch(spec.kind)
  {
  case kt::INTEGER:
  case kt::BYTE:
    if(kind != 1 && kind != 2 && kind != 4 && kind != 8 && kind != 16)
      error(location, "unsupported INTEGER kind " + std::to_string(kind));
    return integer_type(kind);
  case kt::REAL:
  case kt::DOUBLE_PRECISION:
    if(!is_real_kind(kind))
      error(location, "unsupported REAL kind " + std::to_string(kind));
    return real_type(kind);
  case kt::COMPLEX:
  case kt::DOUBLE_COMPLEX:
    if(!is_real_kind(kind))
      error(location, "unsupported COMPLEX kind " + std::to_string(kind));
    return complex_type(kind);
  case kt::LOGICAL:
    if(kind != 1 && kind != 2 && kind != 4 && kind != 8)
      error(location, "unsupported LOGICAL kind " + std::to_string(kind));
    return logical_type(kind);
  case kt::CHARACTER:
    if(!spec.char_length)
      return character_type(1);
    if(auto type = character_type_of_length(*spec.char_length, location))
      return *type;
    if(length_spec == nullptr)
      error(location, "the length is not a constant expression");
    *length_spec = spec.char_length.get();
    return character_type(nil_exprt{});
  case kt::NONE:
  case kt::UNSIGNED:
  case kt::DERIVED:
  case kt::CLASS:
    break;
  }
  error(location, "unsupported type");
}

// ---- program units ----

irep_idt fortran_typecheckt::procedure_id(const fortran_program_unitt &unit)
{
  if(unit.kind == fortran_program_unitt::kindt::MAIN_PROGRAM)
    return "MAIN__";
  const auto &first = unit.first_statement().get<fortran_unit_stmtt>();
  // a block data program unit has no code; the name scopes its entities
  if(unit.kind == fortran_program_unitt::kindt::BLOCK_DATA)
    return "__BLOCK_DATA__" + first.name;
  return first.name + "_";
}

void fortran_typecheckt::begin_unit(
  const fortran_program_unitt &program_unit,
  unitt *host,
  bool interface_only)
{
  unit = unitt{};
  loops.clear();
  next_internal_label = 0;
  unit.unit = &program_unit;
  unit.kind = program_unit.kind;
  unit.host = host;
  unit.interface_only = interface_only;
  const fortran_stmtt &first = program_unit.first_statement();
  if(program_unit.kind == fortran_program_unitt::kindt::MODULE)
  {
    unit.module = first.get<fortran_unit_stmtt>().name;
    unit.function = "__" + unit.module + "_MOD";
  }
  else if(host != nullptr)
  {
    unit.module = host->module;
    unit.function = contained_id(*host, first.get<fortran_unit_stmtt>().name);
  }
  else
    unit.function = procedure_id(program_unit);

  if(program_unit.has_unit_statement())
  {
    const auto &header = first.get<fortran_unit_stmtt>();
    unit.name = header.name;
    for(const auto &dummy : header.dummies)
    {
      if(dummy == "*")
      {
        if(unit.kind != fortran_program_unitt::kindt::SUBROUTINE)
          error(first.location, "only a subroutine has alternate returns");
        ++unit.alternate_returns;
        continue;
      }
      unit.dummies.push_back(dummy);
    }
    if(unit.kind == fortran_program_unitt::kindt::FUNCTION)
      unit.result = header.result.empty() ? header.name : header.result;
  }
  else
    unit.name = "main";
  collect_entry_points();

  // F2023 8.7: I to N are INTEGER, other letters REAL, unless the host
  // has other rules
  for(char c = 'a'; c <= 'z'; ++c)
  {
    unit.implicit_types[c - 'a'] = host != nullptr
                                     ? host->implicit_types[c - 'a']
                                   : (c >= 'i' && c <= 'n') ? integer_type()
                                                            : real_type();
  }

  for(std::size_t i = 0; i < unit.dummies.size(); ++i)
  {
    entityt &dummy = declare(unit.dummies[i], first.location);
    dummy.is_dummy = true;
    dummy.dummy_index = i;
    // a variable or, if referenced as one, a procedure (F2023 15.2.2.4)
    dummy.symbol = id2string(unit.function) + "::" + unit.dummies[i];
  }

  if(unit.kind == fortran_program_unitt::kindt::FUNCTION)
  {
    const auto &header = first.get<fortran_unit_stmtt>();
    entityt &result = declare(unit.result, first.location);
    result.kind = entityt::kindt::VARIABLE;
    // the result variables of the entry points are storage associated
    // (F2023 15.6.2.6p10): they share the buffer of the master function
    for(std::size_t k = 1; k < unit.entry_points.size(); ++k)
    {
      entityt &other = declare(unit.entry_points[k].name, first.location);
      other.kind = entityt::kindt::VARIABLE;
    }
    if(!header.prefix.type.empty())
    {
      result.type =
        convert_type(header.prefix.type, first.location, &result.length_spec);
      result.has_explicit_type = true;
    }
  }

  process_specification_part();
  // the specification expressions may inquire about the lengths that
  // dummy arguments assume
  resolve_assumed_lengths();
  classify_dummy_procedures();
  // the objects of common blocks and equivalence classes have constant
  // bounds and lengths (C8110, C8123), which give the layout of their
  // storage; the bounds and lengths of the other objects are
  // specification expressions, which may refer to objects in common
  layout_common_blocks();
  process_equivalences();
  for(const auto &block : unit.common_sizes)
    ensure_common_block(block.first, block.second, first.location);
  for(auto &entry : unit.entities)
    complete_specification(entry.second);
  // initializations in type declarations, as DATA statements
  for(const auto &initializer : unit.initializers)
  {
    entityt &entity = unit.entities.at(initializer.first);
    const auto count = element_count(entity);
    if(!count.has_value())
      error(
        entity.location,
        "the bounds of '" + entity.name + "' are not constant");
    exprt value = initializer.second;
    if(is_character(entity.type) != is_character(value.type()))
      error(
        entity.location,
        "the initial value of '" + entity.name + "' has the wrong type");
    if(!is_character(entity.type))
      value = convert_constant(value, entity.type);
    for(mp_integer k = 0; k < *count; ++k)
      unit.data.push_back({entity.name, k, nullptr, value});
  }
  for(const auto &stmt : program_unit.statements)
  {
    if(stmt->kind == fortran_stmt_kindt::DATA)
      process_data(*stmt);
  }
  if(!interface_only)
    apply_data();
}

/// Whether a statement belongs to the specification part (F2023 R504,
/// Table 14.1), or may appear anywhere (FORMAT, DATA, ENTRY).
static bool is_specification_kind(fortran_stmt_kindt kind)
{
  using sk = fortran_stmt_kindt;
  static const std::set<sk> kinds{
    sk::USE,
    sk::IMPORT,
    sk::IMPLICIT,
    sk::PARAMETER,
    sk::TYPE_DECLARATION,
    sk::PROCEDURE_DECLARATION,
    sk::ALLOCATABLE,
    sk::ASYNCHRONOUS,
    sk::CONTIGUOUS,
    sk::DIMENSION,
    sk::EXTERNAL,
    sk::INTENT,
    sk::INTRINSIC,
    sk::OPTIONAL,
    sk::POINTER,
    sk::PRIVATE,
    sk::PROTECTED,
    sk::PUBLIC,
    sk::SAVE,
    sk::TARGET,
    sk::VALUE,
    sk::VOLATILE,
    sk::CODIMENSION,
    sk::BIND,
    sk::CRAY_POINTER,
    sk::COMMON,
    sk::EQUIVALENCE,
    sk::DATA,
    sk::NAMELIST,
    sk::FORMAT,
    sk::DERIVED_TYPE,
    sk::ENUM,
    sk::INTERFACE,
    sk::ENTRY,
  };
  return kinds.count(kind) != 0;
}

void fortran_typecheckt::process_specification_part()
{
  const auto &statements = unit.unit->statements;
  bool in_specification = true;
  for(std::size_t i = unit.unit->has_unit_statement() ? 1 : 0;
      i < statements.size();
      ++i)
  {
    const fortran_stmtt &stmt = *statements[i];
    if(stmt.kind == fortran_stmt_kindt::CONTAINS)
      break;
    if(is_specification_kind(stmt.kind))
    {
      unit.specification.insert(&stmt);
      process_specification(stmt);
      continue;
    }
    if(in_specification && stmt.kind == fortran_stmt_kindt::ASSIGNMENT)
    {
      // a statement function (R1547): `f(x, y) = expr`, f not an array
      const auto &lhs = *stmt.get<fortran_assignment_stmtt>().lhs;
      if(
        lhs.kind == fortran_exprt::kindt::PART_REF &&
        lhs.operands[0]->kind == fortran_exprt::kindt::NAME)
      {
        auto it = unit.entities.find(lhs.operands[0]->text);
        const bool is_array =
          it != unit.entities.end() && it->second.array_spec != nullptr;
        bool dummies_are_names = true;
        for(std::size_t j = 1; j < lhs.operands.size(); ++j)
          dummies_are_names &=
            lhs.operands[j]->kind == fortran_exprt::kindt::NAME;
        if(!is_array && dummies_are_names)
        {
          unit.specification.insert(&stmt);
          add_statement_function(stmt);
          continue;
        }
      }
    }
    in_specification = false;
  }
}

void fortran_typecheckt::process_implicit(const fortran_stmtt &stmt)
{
  const auto &implicit = stmt.get<fortran_implicit_stmtt>();
  if(implicit.is_none)
  {
    for(auto &type : unit.implicit_types)
      type = typet{ID_nil};
    return;
  }
  for(const auto &spec : implicit.specs)
  {
    const typet type = convert_type(spec.type, stmt.location);
    for(const auto &range : spec.letters)
      for(char c = range.first; c <= range.second; ++c)
        unit.implicit_types[c - 'a'] = type;
  }
}

void fortran_typecheckt::process_dimension(
  const fortran_array_spect &array_spec,
  entityt &entity)
{
  if(array_spec.empty())
    return;
  if(entity.array_spec != nullptr)
    error(entity.location, "array '" + entity.name + "' is dimensioned twice");
  if(
    entity.kind != entityt::kindt::UNKNOWN &&
    entity.kind != entityt::kindt::VARIABLE)
  {
    error(entity.location, "'" + entity.name + "' cannot be an array");
  }
  entity.kind = entityt::kindt::VARIABLE;
  entity.array_spec = &array_spec;
}

void fortran_typecheckt::convert_dimensions(entityt &entity)
{
  const fortran_array_spect &array_spec = *entity.array_spec;
  // the dimensions are set once all bounds have converted
  std::vector<dimensiont> dimensions;
  for(std::size_t k = 0; k < array_spec.size(); ++k)
  {
    const fortran_dimensiont &dimension = array_spec[k];
    if(
      dimension.kind == fortran_dimensiont::kindt::COLON ||
      dimension.kind == fortran_dimensiont::kindt::ASSUMED_RANK)
    {
      error(entity.location, "assumed-shape arrays are not supported yet");
    }
    dimensiont d;
    d.lower = dimension.lower
                ? convert_to(convert_expr(*dimension.lower), integer_type())
                : from_integer(1, integer_type());
    if(dimension.kind == fortran_dimensiont::kindt::ASSUMED_SIZE)
    {
      if(!entity.is_dummy || k + 1 != array_spec.size())
      {
        error(
          entity.location,
          "only the last dimension of a dummy array may be assumed-size");
      }
      d.upper = nil_exprt{};
    }
    else
      d.upper = convert_to(convert_expr(*dimension.upper), integer_type());
    d.lower = simplify_expr(d.lower, ns);
    if(d.upper.is_not_nil())
      d.upper = simplify_expr(d.upper, ns);
    dimensions.push_back(std::move(d));
  }
  entity.dimensions = std::move(dimensions);
}

void fortran_typecheckt::complete_specification(entityt &entity)
{
  const bool bounds = entity.array_spec != nullptr && entity.dimensions.empty();
  if(entity.length_spec == nullptr && !bounds)
    return;
  if(entity.completing)
  {
    error(
      entity.location,
      "the bounds or the length of '" + entity.name + "' depend on itself");
  }
  entity.completing = true;
  try
  {
    if(entity.length_spec != nullptr)
    {
      entity.type = specification_length_type(*entity.length_spec);
      entity.length_spec = nullptr;
    }
    if(bounds)
      convert_dimensions(entity);
  }
  catch(...)
  {
    entity.completing = false;
    throw;
  }
  entity.completing = false;
}

void fortran_typecheckt::complete_storage_layout(entityt &entity)
{
  const bool outer = constant_only;
  constant_only = true;
  try
  {
    complete_specification(entity);
  }
  catch(const not_constantt &)
  {
    constant_only = outer;
    error(
      entity.location,
      "'" + entity.name +
        "' is in a common block or an equivalence class, but its bounds "
        "or length are not constant expressions");
  }
  catch(...)
  {
    constant_only = outer;
    throw;
  }
  constant_only = outer;
}

void fortran_typecheckt::process_type_declaration(const fortran_stmtt &stmt)
{
  const auto &decl = stmt.get<fortran_type_declt>();
  const fortran_exprt *base_length = nullptr;
  const typet base_type = convert_type(decl.type, stmt.location, &base_length);
  bool is_parameter = false;
  const fortran_attributet *dimension = nullptr;
  for(const auto &attribute : decl.attributes)
  {
    using ak = fortran_attributet::kindt;
    if(attribute.kind == ak::PARAMETER)
      is_parameter = true;
    else if(attribute.kind == ak::DIMENSION)
      dimension = &attribute;
    else if(
      attribute.kind != ak::SAVE && attribute.kind != ak::EXTERNAL &&
      attribute.kind != ak::INTRINSIC && attribute.kind != ak::INTENT &&
      attribute.kind != ak::PUBLIC && attribute.kind != ak::PRIVATE)
    {
      error(stmt.location, "unsupported attribute in a type declaration");
    }
  }
  for(const auto &declared : decl.entities)
  {
    entityt &entity = declare(declared.name, stmt.location);
    if(entity.has_explicit_type)
    {
      error(
        stmt.location, "'" + declared.name + "' has its type declared twice");
    }
    entity.type = base_type;
    entity.length_spec = base_length;
    entity.has_explicit_type = true;
    if(declared.char_length)
    {
      if(is_character(base_type))
      {
        const auto type =
          character_type_of_length(*declared.char_length, stmt.location);
        entity.type = type.value_or(character_type(nil_exprt{}));
        entity.length_spec =
          type.has_value() ? nullptr : declared.char_length.get();
      }
      else
      {
        const auto length = integer_constant(*declared.char_length);
        if(!length.has_value())
          error(stmt.location, "the size is not a constant");
        // the size extension, e.g. `INTEGER X*2`
        fortran_type_spect sized;
        sized.kind = decl.type.kind;
        sized.star_size = integer2string(*length);
        entity.type = convert_type(sized, stmt.location);
      }
    }
    for(const auto &attribute : decl.attributes)
    {
      using ak = fortran_attributet::kindt;
      if(attribute.kind == ak::SAVE)
        entity.is_saved = true;
      else if(attribute.kind == ak::PUBLIC)
        unit.public_names.insert(entity.name);
      else if(attribute.kind == ak::PRIVATE)
        unit.private_names.insert(entity.name);
      else if(attribute.kind == ak::EXTERNAL)
        entity.kind = entityt::kindt::EXTERNAL;
      else if(attribute.kind == ak::INTRINSIC)
        entity.kind = entityt::kindt::INTRINSIC;
    }
    if(!declared.array_spec.empty())
      process_dimension(declared.array_spec, entity);
    else if(dimension != nullptr)
      process_dimension(dimension->array_spec, entity);
    if(declared.initializer && declared.is_pointer_init)
      error(stmt.location, "pointer initialization is not supported yet");
    if(declared.initializer && is_parameter)
      process_parameter(declared.name, *declared.initializer);
    else if(declared.initializer)
    {
      // F2023 8.4: an initial value, which implies SAVE (8.5.16)
      entity.is_saved = true;
      const auto text = character_constant(*declared.initializer);
      unit.initializers.emplace_back(
        entity.name,
        text.has_value()
          ? character_literal(*text, declared.initializer->location)
          : constant_value(*declared.initializer));
    }
    else if(is_parameter)
    {
      error(
        stmt.location, "named constant '" + declared.name + "' has no value");
    }
    if(!declared.data_values.empty())
      error(stmt.location, "DATA values in a declaration are not supported");
  }
}

void fortran_typecheckt::process_common(const fortran_stmtt &stmt)
{
  for(const auto &block : stmt.get<fortran_common_stmtt>().blocks)
  {
    // gfortran's names: blk_ for /blk/, __BLNK__ for blank common
    const irep_idt id = block.name.empty() ? "__BLNK__" : block.name + "_";
    for(const auto &object : block.objects)
    {
      entityt &entity = declare(object.name, stmt.location);
      if(entity.is_dummy)
      {
        error(
          stmt.location,
          "dummy argument '" + object.name + "' cannot be in a common block");
      }
      if(!entity.storage.empty())
      {
        error(
          stmt.location, "'" + object.name + "' is in a common block twice");
      }
      if(
        entity.kind != entityt::kindt::UNKNOWN &&
        entity.kind != entityt::kindt::VARIABLE)
      {
        error(
          stmt.location, "'" + object.name + "' cannot be in a common block");
      }
      entity.kind = entityt::kindt::VARIABLE;
      entity.storage = id;
      process_dimension(object.array_spec, entity);
      unit.common_members[id].push_back(object.name);
    }
    // a block may be empty, but it still exists
    unit.common_members[id];
  }
}

std::optional<mp_integer>
fortran_typecheckt::element_count(const entityt &entity)
{
  mp_integer count = 1;
  for(const auto &d : entity.dimensions)
  {
    const auto lower = numeric_cast<mp_integer>(d.lower);
    const auto upper = d.upper.is_nil() ? std::optional<mp_integer>{}
                                        : numeric_cast<mp_integer>(d.upper);
    if(!lower.has_value() || !upper.has_value())
      return {};
    const mp_integer extent = *upper - *lower + 1;
    count *= extent < 0 ? 0 : extent;
  }
  return count;
}

mp_integer fortran_typecheckt::object_size(const entityt &entity)
{
  const auto count = element_count(entity);
  if(!count.has_value())
  {
    error(
      entity.location,
      "the bounds of array '" + entity.name + "' are not constant");
  }
  const auto element = pointer_offset_size(entity.type, ns);
  if(!element.has_value())
    error(entity.location, "the size of '" + entity.name + "' is not constant");
  return *count * element->get();
}

void fortran_typecheckt::layout_common_blocks()
{
  // F2023 8.10.2.2: the storage sequence of a common block is that of
  // its objects in order; gfortran inserts padding only where alignment
  // needs it, the standard's storage units need none
  for(const auto &block : unit.common_members)
  {
    mp_integer offset = 0;
    for(const auto &name : block.second)
    {
      entityt &entity = unit.entities.at(name);
      if(entity.type.is_nil())
        entity.type = implicit_type(name, entity.location);
      complete_storage_layout(entity);
      entity.storage_offset = offset;
      offset += object_size(entity);
    }
    unit.common_sizes[block.first] = offset;
  }
}

void fortran_typecheckt::ensure_common_block(
  const irep_idt &id,
  const mp_integer &size,
  const source_locationt &location)
{
  const typet type =
    array_typet{unsignedbv_typet{8}, from_integer(size, integer_type(8))};
  if(symbolt *existing = symbol_table.get_writeable(id))
  {
    const auto existing_size =
      numeric_cast<mp_integer>(to_array_type(existing->type).size());
    CHECK_RETURN(existing_size.has_value());
    // F2023 8.10.2.5: a named common block has the same size everywhere,
    // blank common need not; the largest size is used
    if(*existing_size < size)
    {
      existing->type = type;
      if(existing->value.id() == ID_side_effect)
        existing->value = side_effect_expr_nondett{type, location};
    }
    return;
  }
  symbolt symbol{id, type, ID_fortran};
  symbol.base_name = id;
  symbol.pretty_name =
    id == "__BLNK__"
      ? "//"
      : "/" + id2string(id).substr(0, id2string(id).size() - 1) + "/";
  symbol.location = location;
  symbol.is_static_lifetime = true;
  symbol.is_lvalue = true;
  // undefined unless initialized (F2023 19.6.6)
  symbol.value = side_effect_expr_nondett{type, location};
  symbol_table.add(symbol);
}

std::optional<typet> fortran_typecheckt::character_type_of_length(
  const fortran_exprt &length,
  const source_locationt &location)
{
  // F2023 7.4.4.2: `*` assumes the length, which only a dummy argument,
  // a function result and a named constant may do; a negative length is
  // zero
  if(length.kind == fortran_exprt::kindt::STAR)
  {
    if(length.text == ":")
      error(location, "deferred-length CHARACTER is not supported yet");
    return character_type(nil_exprt{});
  }
  if(const auto constant = integer_constant(length))
  {
    // the size of an object, which the target's ptrdiff_t holds, as
    // gfortran requires
    if(*constant > to_signedbv_type(signed_size_type()).largest())
      error(location, "the CHARACTER length is too large");
    return character_type(
      *constant < 0 ? 0 : numeric_cast_v<std::size_t>(*constant));
  }
  return {};
}

typet fortran_typecheckt::specification_length_type(const fortran_exprt &length)
{
  // for a dummy argument, a function result or an automatic object
  // (F2023 8.3); its value on entry counts (10.1.11)
  const exprt value = convert_to(convert_expr(length), integer_type(8));
  return character_type(if_exprt{
    binary_relation_exprt{value, ID_lt, from_integer(0, integer_type(8))},
    from_integer(0, integer_type(8)),
    value});
}

bool fortran_typecheckt::is_assumed_length(const typet &type)
{
  return is_character(type) && to_array_type(type).size().is_nil();
}

void fortran_typecheckt::process_parameter(
  const std::string &name,
  const fortran_exprt &value)
{
  entityt &entity = declare(name, value.location);
  if(entity.kind != entityt::kindt::UNKNOWN)
    error(value.location, "'" + name + "' cannot be a named constant");
  if(entity.type.is_nil())
    entity.type = implicit_type(name, value.location);
  // the entity becomes a named constant once its value is known, so that
  // a reference to it in its own value is not one to a named constant
  if(entity.length_spec != nullptr)
  {
    error(
      value.location,
      "the length of named constant '" + name +
        "' is not a constant expression");
  }
  if(is_character(entity.type))
  {
    // the text, truncated or padded to the declared length, or with its
    // own length for `*`
    auto text = character_constant(value);
    if(!text.has_value())
      error(value.location, "a constant CHARACTER expression is required");
    if(!is_assumed_length(entity.type))
    {
      const auto length =
        numeric_cast<mp_integer>(to_array_type(entity.type).size());
      if(!length.has_value())
        error(value.location, "the length of a named constant is constant");
      text->resize(numeric_cast_v<std::size_t>(*length), ' ');
    }
    entity.value = character_literal(*text, value.location);
    entity.type = entity.value.type();
    entity.kind = entityt::kindt::CONSTANT;
    return;
  }
  exprt constant = convert_constant(constant_value(value), entity.type);
  entity.value = std::move(constant);
  entity.kind = entityt::kindt::CONSTANT;
}

void fortran_typecheckt::data_targets(
  const fortran_exprt &object,
  std::vector<data_targett> &targets)
{
  using kt = fortran_exprt::kindt;
  if(is_substring(object))
  {
    // a substring of a variable or of an array element
    std::vector<data_targett> parent;
    data_targets(substring_parent(object), parent);
    if(parent.size() != 1 || parent.front().range != nullptr)
      error(
        object.location,
        "a substring of a scalar or an array element is required");
    parent.front().range = object.operands[1].get();
    targets.push_back(parent.front());
    return;
  }
  if(object.kind == kt::NAME)
  {
    // a whole array, in array element order (F2023 8.6.7p6)
    entityt &entity = declare(object.text, object.location);
    const auto count = element_count(entity);
    if(!count.has_value())
      error(
        object.location,
        "the bounds of '" + object.text + "' are not constant");
    for(mp_integer k = 0; k < *count; ++k)
      targets.push_back({&entity, k, nullptr});
    return;
  }
  if(object.kind == kt::PART_REF && object.operands[0]->kind == kt::NAME)
  {
    entityt &entity = declare(object.operands[0]->text, object.location);
    if(entity.dimensions.empty())
      error(object.location, "'" + entity.name + "' is not an array");
    targets.push_back(
      {&entity, constant_element_offset(entity, object), nullptr});
    return;
  }
  if(object.kind == kt::IMPLIED_DO)
  {
    // F2023 8.6.7p5: the implied-DO variable has the scope of the
    // implied DO, and here acts as a named constant
    const std::string &variable = object.control[0]->text;
    const auto first = integer_constant(*object.control[1]);
    const auto last = integer_constant(*object.control[2]);
    const auto step = object.control.size() > 3 && object.control[3]
                        ? integer_constant(*object.control[3])
                        : std::optional<mp_integer>{1};
    if(!first.has_value() || !last.has_value() || !step.has_value())
      error(
        object.location,
        "the bounds of an implied DO in DATA are not constant");
    if(*step == 0)
      error(object.location, "the step of an implied DO is zero");
    const mp_integer count = (*last - *first + *step) / *step;
    std::optional<entityt> outer;
    if(auto it = unit.entities.find(variable); it != unit.entities.end())
      outer = it->second;
    for(mp_integer k = 0; k < count; ++k)
    {
      entityt bound;
      bound.kind = entityt::kindt::CONSTANT;
      bound.name = variable;
      bound.type = integer_type();
      bound.value = from_integer(*first + k * *step, integer_type());
      bound.location = object.location;
      unit.entities[variable] = std::move(bound);
      for(const auto &operand : object.operands)
        data_targets(*operand, targets);
    }
    if(outer.has_value())
      unit.entities[variable] = std::move(*outer);
    else
      unit.entities.erase(variable);
    return;
  }
  error(object.location, "unsupported object in a DATA statement");
}

mp_integer fortran_typecheckt::constant_element_offset(
  const entityt &entity,
  const fortran_exprt &part_ref)
{
  const std::size_t rank = entity.dimensions.size();
  const std::size_t subscripts = part_ref.operands.size() - 1;
  // a single subscript of an array of higher rank: the position in
  // array element order (an extension of gfortran for EQUIVALENCE)
  const bool linear = subscripts == 1 && rank > 1;
  if(subscripts != rank && !linear)
  {
    error(
      part_ref.location,
      "array '" + entity.name + "' has rank " + std::to_string(rank));
  }
  mp_integer offset = 0;
  mp_integer stride = 1;
  for(std::size_t k = 0; k < subscripts; ++k)
  {
    const auto subscript = integer_constant(*part_ref.operands[k + 1]);
    const auto lower = numeric_cast<mp_integer>(entity.dimensions[k].lower);
    const auto upper = numeric_cast<mp_integer>(entity.dimensions[k].upper);
    if(!subscript.has_value())
      error(part_ref.location, "the subscript is not constant");
    if(!lower.has_value() || !upper.has_value())
    {
      error(
        part_ref.location,
        "the bounds of '" + entity.name + "' are not constant");
    }
    const auto count = element_count(entity);
    if(
      *subscript < *lower ||
      (linear ? *subscript - *lower >= *count : *subscript > *upper))
    {
      error(part_ref.location, "the subscript is out of bounds");
    }
    offset += (*subscript - *lower) * stride;
    stride *= *upper - *lower + 1;
  }
  return offset;
}

void fortran_typecheckt::process_equivalences()
{
  // F2023 8.10.1.4: the objects of a set share a storage unit. The
  // position of each object relative to the root of its class, by
  // union and find.
  std::map<std::string, std::pair<std::string, mp_integer>> parent;
  std::function<std::pair<std::string, mp_integer>(const std::string &)> find =
    [&](const std::string &name) -> std::pair<std::string, mp_integer>
  {
    auto it = parent.find(name);
    if(it == parent.end())
    {
      parent[name] = {name, 0};
      return {name, 0};
    }
    if(it->second.first == name)
      return it->second;
    const auto root = find(it->second.first);
    it->second = {root.first, root.second + it->second.second};
    return it->second;
  };
  std::vector<std::string> order;

  for(const fortran_stmtt *stmt : unit.equivalences)
  {
    for(const auto &set : stmt->get<fortran_equivalence_stmtt>().sets)
    {
      std::string first;
      mp_integer first_offset = 0;
      for(const auto &object : set)
      {
        using kt = fortran_exprt::kindt;
        const bool is_element =
          object->kind == kt::PART_REF && object->operands[0]->kind == kt::NAME;
        if(object->kind != kt::NAME && !is_element)
        {
          error(
            object->location,
            "substrings in EQUIVALENCE statements are not supported yet");
        }
        const std::string &name =
          is_element ? object->operands[0]->text : object->text;
        entityt &entity = declare(name, object->location);
        if(entity.is_dummy)
        {
          error(
            object->location,
            "dummy argument '" + name + "' cannot be equivalenced");
        }
        if(
          entity.kind != entityt::kindt::UNKNOWN &&
          entity.kind != entityt::kindt::VARIABLE)
        {
          error(object->location, "'" + name + "' is not a variable");
        }
        entity.kind = entityt::kindt::VARIABLE;
        if(entity.type.is_nil())
          entity.type = implicit_type(name, entity.location);
        complete_storage_layout(entity);
        if(is_element && entity.dimensions.empty())
        {
          error(
            object->location,
            "substrings in EQUIVALENCE statements are not supported yet");
        }
        const auto element_size = pointer_offset_size(entity.type, ns);
        CHECK_RETURN(element_size.has_value());
        const mp_integer offset =
          is_element
            ? constant_element_offset(entity, *object) * element_size->get()
            : 0;
        if(parent.count(name) == 0)
          order.push_back(name);
        if(first.empty())
        {
          first = name;
          first_offset = offset;
          find(name);
          continue;
        }
        // position(name) - position(first) = first_offset - offset
        const auto a = find(first);
        const auto b = find(name);
        const mp_integer delta = first_offset - offset;
        if(a.first == b.first)
        {
          if(b.second - a.second != delta)
          {
            error(
              object->location,
              "the EQUIVALENCE of '" + name + "' is inconsistent");
          }
          continue;
        }
        parent[b.first] = {a.first, a.second + delta - b.second};
      }
    }
  }

  // the classes, in the order their objects first appear
  std::map<std::string, std::vector<std::pair<entityt *, mp_integer>>> classes;
  std::vector<std::string> roots;
  for(const auto &name : order)
  {
    const auto position = find(name);
    if(classes.count(position.first) == 0)
      roots.push_back(position.first);
    classes[position.first].emplace_back(
      &unit.entities.at(name), position.second);
  }

  std::size_t count = 0;
  for(const auto &root : roots)
  {
    const auto &members = classes.at(root);
    const source_locationt &location = members.front().first->location;
    // an object in a common block places the class there
    // (F2023 8.10.3.1)
    const entityt *in_common = nullptr;
    mp_integer base = 0;
    for(const auto &member : members)
    {
      if(member.first->storage.empty())
        continue;
      const mp_integer member_base =
        member.first->storage_offset - member.second;
      if(in_common == nullptr)
      {
        in_common = member.first;
        base = member_base;
      }
      else if(
        member.first->storage != in_common->storage || member_base != base)
      {
        error(
          location,
          "'" + member.first->name + "' and '" + in_common->name +
            "' are in common and cannot be equivalenced");
      }
    }
    if(in_common != nullptr)
    {
      mp_integer &size = unit.common_sizes.at(in_common->storage);
      for(const auto &member : members)
      {
        entityt &entity = *member.first;
        if(!entity.storage.empty())
          continue;
        entity.storage = in_common->storage;
        entity.storage_offset = base + member.second;
        if(entity.storage_offset < 0)
        {
          error(
            location,
            "the EQUIVALENCE of '" + entity.name +
              "' extends a common block before its start");
        }
        size = std::max(size, entity.storage_offset + object_size(entity));
      }
      continue;
    }

    // storage of the class's own, an array of bytes
    mp_integer lowest = 0;
    mp_integer end = 0;
    bool saved = unit.save_all;
    for(const auto &member : members)
    {
      lowest = std::min(lowest, member.second);
      end = std::max(end, member.second + object_size(*member.first));
      saved |= member.first->is_saved;
    }
    symbolt symbol{
      id2string(unit.function) + "::$equivalence" + std::to_string(++count),
      array_typet{
        unsignedbv_typet{8}, from_integer(end - lowest, integer_type(8))},
      ID_fortran};
    symbol.base_name = "$equivalence" + std::to_string(count);
    symbol.pretty_name = symbol.base_name;
    symbol.module = unit.name;
    symbol.location = location;
    symbol.is_lvalue = true;
    symbol.is_file_local = true;
    if(saved)
    {
      symbol.is_static_lifetime = true;
      symbol.value = side_effect_expr_nondett{symbol.type, location};
    }
    else
    {
      symbol.is_thread_local = true;
      unit.locals.push_back(symbol.name);
    }
    symbol_table.add(symbol);
    for(const auto &member : members)
    {
      member.first->storage = symbol.name;
      member.first->storage_offset = member.second - lowest;
    }
  }
}

void fortran_typecheckt::process_data(const fortran_stmtt &stmt)
{
  for(const auto &set : stmt.get<fortran_data_stmtt>().sets)
  {
    std::vector<data_targett> targets;
    for(const auto &object : set.objects)
      data_targets(*object, targets);
    std::vector<exprt> values;
    for(const auto &value : set.values)
    {
      mp_integer repeat = 1;
      if(value.repeat)
      {
        const auto r = integer_constant(*value.repeat);
        if(!r.has_value() || *r < 0)
          error(
            stmt.location, "the repeat factor is not a nonnegative constant");
        repeat = *r;
      }
      const auto text = character_constant(*value.value);
      const exprt constant = text.has_value()
                               ? character_literal(*text, value.value->location)
                               : constant_value(*value.value);
      for(mp_integer k = 0; k < repeat && values.size() <= targets.size(); ++k)
        values.push_back(constant);
    }
    if(values.size() != targets.size())
    {
      error(
        stmt.location,
        "the DATA statement has " + std::to_string(targets.size()) +
          " objects but " +
          (values.size() > targets.size()
             ? "more"
             : "only " + std::to_string(values.size())) +
          " values");
    }
    for(std::size_t i = 0; i < targets.size(); ++i)
    {
      entityt &entity = *targets[i].entity;
      if(entity.is_dummy)
        error(
          stmt.location,
          "dummy argument '" + entity.name + "' cannot be initialized");
      if(
        entity.kind != entityt::kindt::UNKNOWN &&
        entity.kind != entityt::kindt::VARIABLE)
      {
        error(stmt.location, "'" + entity.name + "' is not a variable");
      }
      entity.kind = entityt::kindt::VARIABLE;
      if(entity.type.is_nil())
        entity.type = implicit_type(entity.name, entity.location);
      exprt value = values[i];
      // F2023 8.6.7p6: as intrinsic assignment would define it
      if(is_character(entity.type) != is_character(value.type()))
        error(
          stmt.location,
          "the value for '" + entity.name + "' has the wrong type");
      if(!is_character(entity.type))
        value = convert_constant(value, entity.type);
      // F2023 C886: an object is initialized at most once
      if(
        targets[i].range == nullptr &&
        !unit.data_defined.emplace(entity.name, targets[i].offset).second)
      {
        error(stmt.location, "'" + entity.name + "' is initialized twice");
      }
      unit.data.push_back(
        {entity.name, targets[i].offset, targets[i].range, value});
    }
  }
}

void fortran_typecheckt::apply_data()
{
  if(unit.data.empty())
    return;
  // F2023 8.6.7: the objects are initially defined with the values, as
  // assignments that run before the program: a constructor, which
  // __CPROVER_initialize calls after the variables with static storage
  // have their (undefined) initial values
  const source_locationt &location = unit.unit->first_statement().location;
  code_blockt body;
  std::set<std::string> done;
  for(const auto &assignment : unit.data)
  {
    entityt &entity = unit.entities.at(assignment.entity);
    if(done.insert(entity.name).second)
    {
      if(!entity.storage.empty())
      {
        // an equivalence class of local variables gets static storage
        symbolt &storage = symbol_table.get_writeable_ref(entity.storage);
        if(!storage.is_static_lifetime)
        {
          storage.is_static_lifetime = true;
          storage.is_thread_local = false;
          storage.value = side_effect_expr_nondett{storage.type, location};
          unit.locals.erase(
            std::remove(unit.locals.begin(), unit.locals.end(), storage.name),
            unit.locals.end());
        }
      }
      else
      {
        // F2023 8.5.16p4: a variable with an initial value has the SAVE
        // attribute
        entity.is_saved = true;
        variable_symbol(entity);
      }
    }
    exprt target = entity.dimensions.empty()
                     ? scalar_designator(entity, entity.location)
                     : element_at(
                         entity,
                         from_integer(assignment.offset, integer_type(8)),
                         entity.location);
    if(assignment.range != nullptr)
      target = substring(target, *assignment.range, assignment.range->location);
    body.add(assign(target, assignment.value, entity.location));
  }
  const std::string file = id2string(location.get_file());
  symbolt initializer{
    "__fortran_data_" + id2string(unit.function) + "@" + file,
    code_typet{{}, typet{ID_constructor}},
    ID_fortran};
  initializer.base_name = initializer.name;
  initializer.pretty_name = "DATA of " + unit.name;
  initializer.module = unit.name;
  initializer.location = location;
  initializer.is_file_local = true;
  initializer.value = std::move(body);
  if(symbol_table.add(initializer))
    error(location, "the program unit '" + unit.name + "' is defined twice");
}

irep_idt fortran_typecheckt::entry_label(std::size_t k)
{
  return "$entry" + std::to_string(k);
}

void fortran_typecheckt::collect_entry_points()
{
  if(
    unit.kind != fortran_program_unitt::kindt::SUBROUTINE &&
    unit.kind != fortran_program_unitt::kindt::FUNCTION)
  {
    return;
  }
  // the subprogram itself is the first entry point
  const fortran_stmtt &first = unit.unit->first_statement();
  unitt::entry_pointt self;
  self.name = unit.name;
  self.stmt = &first;
  for(const auto &dummy : first.get<fortran_unit_stmtt>().dummies)
  {
    if(dummy == "*")
      ++self.alternate_returns;
    else
      self.dummies.push_back(dummy);
  }
  unit.entry_points.push_back(std::move(self));
  for(const auto &stmt : unit.unit->statements)
  {
    if(stmt->kind != fortran_stmt_kindt::ENTRY)
      continue;
    const auto &entry = stmt->get<fortran_unit_stmtt>();
    if(!entry.result.empty())
      error(stmt->location, "ENTRY with RESULT is not supported yet");
    unitt::entry_pointt point;
    point.name = entry.name;
    point.stmt = stmt.get();
    for(const auto &dummy : entry.dummies)
    {
      if(dummy == "*")
      {
        if(unit.kind != fortran_program_unitt::kindt::SUBROUTINE)
          error(stmt->location, "only a subroutine has alternate returns");
        ++point.alternate_returns;
        continue;
      }
      point.dummies.push_back(dummy);
      // the dummies of all entry points are the master's
      if(
        std::find(unit.dummies.begin(), unit.dummies.end(), dummy) ==
        unit.dummies.end())
      {
        unit.dummies.push_back(dummy);
      }
    }
    unit.alternate_returns =
      std::max(unit.alternate_returns, point.alternate_returns);
    unit.entry_points.push_back(std::move(point));
  }
  if(has_entries())
    unit.function = "__fortran_master_" + unit.name + "_";
}

code_typet fortran_typecheckt::entry_type(std::size_t k)
{
  const unitt::entry_pointt &point = unit.entry_points.at(k);
  const std::string scope = point.name + "_::";
  code_typet::parameterst parameters;
  auto add =
    [&parameters](
      const typet &type, const std::string &id, const std::string &base)
  {
    code_typet::parametert parameter{type};
    parameter.set_identifier(id);
    parameter.set_base_name(base);
    parameters.push_back(std::move(parameter));
  };
  for(const auto &name : point.dummies)
  {
    entityt &dummy = unit.entities.at(name);
    if(dummy.type.is_nil() && dummy.kind != entityt::kindt::EXTERNAL)
      dummy.type = implicit_type(name, dummy.location);
    add(dummy_pointer_type(dummy), scope + name, name);
  }
  for(const auto &name : point.dummies)
  {
    const entityt &dummy = unit.entities.at(name);
    if(dummy.kind != entityt::kindt::EXTERNAL && is_character(dummy.type))
      add(size_type(), scope + "$len_" + name, "$len_" + name);
  }
  typet return_type =
    point.alternate_returns != 0 ? integer_type() : typet{empty_typet{}};
  if(unit.kind == fortran_program_unitt::kindt::FUNCTION)
  {
    return_type = unit.entities.at(k == 0 ? unit.result : point.name).type;
  }
  return code_typet{std::move(parameters), std::move(return_type)};
}

mp_integer fortran_typecheckt::result_buffer_size()
{
  mp_integer size = 1;
  for(std::size_t k = 0; k < unit.entry_points.size(); ++k)
  {
    const entityt &result =
      unit.entities.at(k == 0 ? unit.result : unit.entry_points[k].name);
    const auto bytes = pointer_offset_size(result.type, ns);
    CHECK_RETURN(bytes.has_value());
    size = std::max(size, bytes->get());
  }
  return size;
}

void fortran_typecheckt::define_entry(
  std::size_t k,
  const source_locationt &location)
{
  // the function of an entry point calls the master function with the
  // index of the entry point, its own arguments and null pointers for
  // the dummies it does not have, which it shall not reference
  // (F2023 15.6.2.6p8)
  const unitt::entry_pointt &point = unit.entry_points.at(k);
  const irep_idt id = point.name + "_";
  const code_typet type = entry_type(k);
  const symbolt &master = ns.lookup(unit.function);
  const code_typet &master_type = to_code_type(master.type);
  std::map<irep_idt, symbol_exprt> parameters;
  for(const auto &parameter : type.parameters())
  {
    symbolt symbol{parameter.get_identifier(), parameter.type(), ID_fortran};
    symbol.base_name = parameter.get_base_name();
    symbol.pretty_name = parameter.get_base_name();
    symbol.module = unit.name;
    symbol.location = location;
    symbol.is_parameter = true;
    symbol.is_lvalue = true;
    symbol.is_file_local = true;
    symbol_table.add(symbol);
    parameters.emplace(
      parameter.get_base_name(), symbol_expr(symbol, location));
  }
  code_blockt body;
  exprt::operandst arguments;
  arguments.push_back(from_integer(k, integer_type()));
  std::optional<symbol_exprt> buffer;
  if(unit.kind == fortran_program_unitt::kindt::FUNCTION)
  {
    symbolt symbol{
      id2string(id) + "::$result",
      array_typet{
        unsignedbv_typet{8},
        from_integer(result_buffer_size(), integer_type(8))},
      ID_fortran};
    symbol.base_name = "$result";
    symbol.location = location;
    symbol.is_lvalue = true;
    symbol.is_file_local = true;
    symbol.is_thread_local = true;
    symbol_table.add(symbol);
    buffer = symbol_expr(symbol, location);
    body.add(code_frontend_declt{*buffer});
    arguments.push_back(address_of_exprt{index_exprt{
      *buffer, from_integer(0, integer_type(8)), unsignedbv_typet{8}}});
  }
  const std::size_t first = arguments.size();
  for(std::size_t i = first; i < master_type.parameters().size(); ++i)
  {
    const auto &parameter = master_type.parameters()[i];
    auto it = parameters.find(parameter.get_base_name());
    if(it != parameters.end())
    {
      arguments.push_back(
        typecast_exprt::conditional_cast(it->second, parameter.type()));
    }
    else if(parameter.type().id() == ID_pointer)
      arguments.push_back(
        null_pointer_exprt{to_pointer_type(parameter.type())});
    else
      arguments.push_back(from_integer(0, parameter.type()));
  }
  side_effect_expr_function_callt call{
    symbol_expr(master, location),
    std::move(arguments),
    master_type.return_type(),
    location};
  if(buffer.has_value())
  {
    body.add(code_expressiont{std::move(call)});
    body.add(code_frontend_returnt{dereference_exprt{typecast_exprt{
      address_of_exprt{index_exprt{
        *buffer, from_integer(0, integer_type(8)), unsignedbv_typet{8}}},
      pointer_type(type.return_type())}}});
  }
  else if(type.return_type().id() != ID_empty)
    body.add(code_frontend_returnt{call});
  else
    body.add(code_expressiont{std::move(call)});
  symbolt &function = symbol_table.get_writeable_ref(id);
  function.value = std::move(body);
}

void fortran_typecheckt::fix_bounds_on_entry()
{
  // F2023 8.5.8.2: the bounds of an adjustable array are determined on
  // entry, and later changes of the variables in the bounds do not
  // affect them
  for(auto &entry : unit.entities)
  {
    entityt &entity = entry.second;
    // and so is the length of a CHARACTER dummy or automatic object given
    // by a specification expression (F2023 7.4.4.2)
    if(is_character(entity.type) && entity.kind != entityt::kindt::CONSTANT)
    {
      exprt &size = to_array_type(entity.type).size();
      const bool hidden = size.id() == ID_typecast &&
                          to_typecast_expr(size).op().id() == ID_symbol;
      if(!size.is_constant() && !hidden)
      {
        const symbol_exprt value = new_temporary(size.type(), entity.location);
        unit.entry.emplace_back(
          assign(value, size, entity.location), find_symbol_identifiers(size));
        size = value;
      }
    }
    for(auto &d : entity.dimensions)
    {
      for(exprt *bound : {&d.lower, &d.upper})
      {
        if(bound->is_nil() || bound->is_constant())
          continue;
        const source_locationt &location = entity.location;
        const symbol_exprt value = new_temporary(bound->type(), location);
        unit.entry.emplace_back(
          assign(value, *bound, location), find_symbol_identifiers(*bound));
        *bound = value;
      }
    }
  }
}

void fortran_typecheckt::process_specification(const fortran_stmtt &stmt)
{
  using sk = fortran_stmt_kindt;
  if(stmt.kind == sk::IMPLICIT)
    process_implicit(stmt);
  else if(stmt.kind == sk::TYPE_DECLARATION)
    process_type_declaration(stmt);
  else if(stmt.kind == sk::PARAMETER)
  {
    for(const auto &definition :
        stmt.get<fortran_parameter_stmtt>().definitions)
    {
      process_parameter(definition.first, *definition.second);
    }
  }
  else if(stmt.kind == sk::DIMENSION)
  {
    for(const auto &declared : stmt.get<fortran_attribute_stmtt>().entities)
    {
      process_dimension(
        declared.array_spec, declare(declared.name, stmt.location));
    }
  }
  else if(stmt.kind == sk::COMMON)
    process_common(stmt);
  else if(stmt.kind == sk::EQUIVALENCE)
    unit.equivalences.push_back(&stmt);
  else if(stmt.kind == sk::EXTERNAL || stmt.kind == sk::INTRINSIC)
  {
    for(const auto &declared : stmt.get<fortran_attribute_stmtt>().entities)
    {
      entityt &entity = declare(declared.name, stmt.location);
      if(entity.kind != entityt::kindt::UNKNOWN)
        error(stmt.location, "'" + declared.name + "' cannot be a procedure");
      entity.kind = stmt.kind == sk::EXTERNAL ? entityt::kindt::EXTERNAL
                                              : entityt::kindt::INTRINSIC;
    }
  }
  else if(stmt.kind == sk::SAVE)
  {
    const auto &save = stmt.get<fortran_attribute_stmtt>();
    if(save.entities.empty())
    {
      // SAVE without a list saves everything
      for(auto &entry : unit.entities)
        entry.second.is_saved = true;
      unit.save_all = true;
    }
    for(const auto &declared : save.entities)
    {
      // common blocks are saved anyway
      if(!declared.is_common_block)
        declare(declared.name, stmt.location).is_saved = true;
    }
  }
  else if(stmt.kind == sk::USE)
    use_module(stmt);
  else if(stmt.kind == sk::PUBLIC || stmt.kind == sk::PRIVATE)
  {
    // F2023 8.6.1: without names, the default accessibility of the module
    if(unit.kind != fortran_program_unitt::kindt::MODULE)
      error(
        stmt.location, "accessibility statements are only allowed in a module");
    const auto &names = stmt.get<fortran_attribute_stmtt>().entities;
    if(names.empty())
      unit.default_private = stmt.kind == sk::PRIVATE;
    for(const auto &name : names)
    {
      (stmt.kind == sk::PRIVATE ? unit.private_names : unit.public_names)
        .insert(name.name);
    }
  }
  else if(stmt.kind == sk::DATA || stmt.kind == sk::FORMAT)
  {
    // DATA statements are processed after all declarations
  }
  else if(stmt.kind == sk::ENTRY)
  {
    // collected with the unit's header
    if(
      unit.kind != fortran_program_unitt::kindt::SUBROUTINE &&
      unit.kind != fortran_program_unitt::kindt::FUNCTION)
    {
      error(stmt.location, "ENTRY is only allowed in a subprogram");
    }
  }
  else
  {
    error(
      stmt.location,
      "unsupported specification statement " + to_string(stmt.kind));
  }
}

void fortran_typecheckt::add_statement_function(const fortran_stmtt &stmt)
{
  const auto &assignment = stmt.get<fortran_assignment_stmtt>();
  const auto &lhs = *assignment.lhs;
  entityt &entity = declare(lhs.operands[0]->text, stmt.location);
  if(entity.kind != entityt::kindt::UNKNOWN)
    error(
      stmt.location, "'" + entity.name + "' cannot be a statement function");
  entity.kind = entityt::kindt::STATEMENT_FUNCTION;
  if(entity.type.is_nil())
    entity.type = implicit_type(entity.name, stmt.location);
  entity.definition = assignment.rhs.get();
  for(std::size_t i = 1; i < lhs.operands.size(); ++i)
    entity.statement_function_dummies.push_back(lhs.operands[i]->text);
}

// ---- entities and symbols ----

typet fortran_typecheckt::implicit_type(
  const std::string &name,
  const source_locationt &location)
{
  const char first = name.empty() ? 'a' : name[0];
  if(first < 'a' || first > 'z')
    error(location, "'" + name + "' has no implicit type");
  const typet &type = unit.implicit_types[first - 'a'];
  if(type.is_nil())
    error(
      location, "'" + name + "' has no type, and IMPLICIT NONE is in effect");
  return type;
}

fortran_typecheckt::entityt &fortran_typecheckt::declare(
  const std::string &name,
  const source_locationt &location)
{
  auto it = unit.entities.find(name);
  if(it != unit.entities.end())
    return it->second;
  entityt &entity = unit.entities[name];
  entity.name = name;
  entity.location = location;
  entity.scope = unit.function;
  entity.is_saved = unit.save_all;
  if(unit.kind == fortran_program_unitt::kindt::MODULE)
  {
    // a module variable has static storage (F2023 8.5.16p4), with
    // gfortran's name
    entity.symbol = "__" + unit.module + "_MOD_" + name;
    entity.is_saved = true;
  }
  return entity;
}

fortran_typecheckt::entityt &fortran_typecheckt::lookup(
  const std::string &name,
  const source_locationt &location)
{
  auto it = unit.entities.find(name);
  if(it != unit.entities.end())
  {
    // a specification expression may refer to an array or a CHARACTER
    // object whose bounds or length have not converted yet
    complete_specification(it->second);
    return it->second;
  }
  // F2023 19.5.1.4: a name that the scoping unit does not declare is
  // that of the host, if the host has it
  for(unitt *host = unit.host; host != nullptr; host = host->host)
  {
    auto found = host->entities.find(name);
    if(found != host->entities.end())
      return found->second;
  }
  return declare(name, location);
}

irep_idt
fortran_typecheckt::contained_id(const unitt &host, const std::string &name)
{
  // gfortran's names of module procedures; an internal procedure is
  // local to its host
  if(host.kind == fortran_program_unitt::kindt::MODULE)
    return "__" + host.module + "_MOD_" + name;
  return id2string(host.function) + "::" + name;
}

irep_idt fortran_typecheckt::callee_id(const entityt &entity)
{
  return entity.procedure.empty() ? irep_idt{entity.name + "_"}
                                  : entity.procedure;
}

symbol_exprt fortran_typecheckt::new_temporary(
  const typet &type,
  const source_locationt &location)
{
  symbolt symbol{
    id2string(unit.function) + "::$tmp" + std::to_string(++unit.temporaries),
    type,
    ID_fortran};
  symbol.base_name = "$tmp" + std::to_string(unit.temporaries);
  symbol.pretty_name = symbol.base_name;
  symbol.is_lvalue = true;
  symbol.is_file_local = true;
  symbol.is_auxiliary = true;
  symbol.is_thread_local = true;
  symbol.location = location;
  symbol_table.add(symbol);
  unit.locals.push_back(symbol.name);
  return symbol_expr(symbol, location);
}

const symbolt &fortran_typecheckt::variable_symbol(entityt &entity)
{
  non_constant_reference();
  PRECONDITION(entity.storage.empty());
  if(entity.kind == entityt::kindt::UNKNOWN)
    entity.kind = entityt::kindt::VARIABLE;
  if(entity.type.is_nil())
    entity.type = implicit_type(entity.name, entity.location);
  if(entity.scope.empty())
    entity.scope = unit.function;
  if(entity.symbol.empty())
    entity.symbol = id2string(entity.scope) + "::" + entity.name;
  if(const symbolt *existing = symbol_table.lookup(entity.symbol))
    return *existing;
  // a local variable of the host is declared there
  std::vector<irep_idt> *locals = &unit.locals;
  for(unitt *host = unit.host; host != nullptr; host = host->host)
  {
    if(host->function == entity.scope)
      locals = &host->locals;
  }

  typet type = entity.type;
  // an automatic object (F2023 8.3.1): a local variable whose bounds or
  // length are not constant, which exists from entry, with the values
  // the bounds have then (8.5.8.2)
  bool automatic = is_character(entity.type) && !entity.is_dummy &&
                   !to_array_type(entity.type).size().is_constant();
  if(entity.is_dummy)
    type = dummy_pointer_type(entity);
  else if(!entity.dimensions.empty())
  {
    if(const auto count = element_count(entity))
      type = array_typet{entity.type, from_integer(*count, integer_type(8))};
    else
    {
      exprt elements = from_integer(1, integer_type(8));
      for(const auto &d : entity.dimensions)
      {
        const exprt extent = plus_exprt{
          minus_exprt{d.upper, d.lower}, from_integer(1, d.upper.type())};
        elements = mult_exprt{
          elements,
          typecast_exprt::conditional_cast(
            if_exprt{
              binary_relation_exprt{
                extent, ID_lt, from_integer(0, extent.type())},
              from_integer(0, extent.type()),
              extent},
            integer_type(8))};
      }
      // the number of elements in a variable of its own, as symex
      // expects of the size of a declared array
      const symbol_exprt size = new_temporary(integer_type(8), entity.location);
      const exprt value = simplify_expr(elements, ns);
      unit.entry.emplace_back(
        assign(size, value, entity.location), find_symbols_sett{});
      find_symbols(value, unit.entry.back().second);
      type = array_typet{entity.type, size};
      automatic = true;
    }
  }
  if(automatic && (entity.is_saved || entity.scope != unit.function))
  {
    error(
      entity.location,
      "'" + entity.name +
        "' has non-constant bounds or length and is not a dummy argument");
  }
  if(automatic)
    locals = &unit.automatic;

  symbolt symbol{entity.symbol, type, ID_fortran};
  symbol.base_name = entity.name;
  symbol.pretty_name = entity.name;
  symbol.module = unit.name;
  symbol.location = entity.location;
  symbol.is_lvalue = true;
  symbol.is_file_local = true;
  if(entity.is_dummy)
    symbol.is_parameter = true;
  else if(entity.is_saved)
  {
    // undefined unless initialized (F2023 19.6.6)
    symbol.is_static_lifetime = true;
    symbol.value = side_effect_expr_nondett{type, entity.location};
  }
  else
  {
    symbol.is_thread_local = true;
    locals->push_back(symbol.name);
  }
  symbol_table.add(symbol);
  return *symbol_table.lookup(entity.symbol);
}

typet fortran_typecheckt::dummy_pointer_type(const entityt &dummy)
{
  // as gfortran passes it: a CHARACTER dummy as a pointer to its first
  // character, with its length in a hidden argument; a dummy procedure
  // as a function pointer
  if(dummy.kind == entityt::kindt::EXTERNAL)
    return procedure_pointer_type();
  if(dummy.is_result)
    return pointer_type(unsignedbv_typet{8});
  return pointer_type(
    is_character(dummy.type) ? typet{unsignedbv_typet{8}} : dummy.type);
}

typet fortran_typecheckt::procedure_pointer_type()
{
  code_typet type{{}, empty_typet{}};
  type.make_ellipsis();
  return pointer_type(type);
}

/// Calls \p visit for each expression of \p stmt and their operands.
static void for_each_expression(
  const fortran_stmtt &stmt,
  const std::function<void(const fortran_exprt &)> &visit)
{
  std::function<void(const fortran_exprt &)> walk =
    [&](const fortran_exprt &expr)
  {
    visit(expr);
    for(const auto &operand : expr.operands)
    {
      if(operand)
        walk(*operand);
    }
    for(const auto &control : expr.control)
    {
      if(control)
        walk(*control);
    }
  };
  auto walk_all = [&](const fortran_exprst &exprs)
  {
    for(const auto &e : exprs)
    {
      if(e)
        walk(*e);
    }
  };
  if(const auto *a = std::get_if<fortran_assignment_stmtt>(&stmt.data))
  {
    walk(*a->lhs);
    walk(*a->rhs);
  }
  else if(const auto *i = std::get_if<fortran_if_stmtt>(&stmt.data))
  {
    if(i->condition)
      walk(*i->condition);
    if(i->action)
      for_each_expression(*i->action, visit);
  }
  else if(const auto *g = std::get_if<fortran_goto_stmtt>(&stmt.data))
  {
    if(g->expr)
      walk(*g->expr);
  }
  else if(const auto *d = std::get_if<fortran_do_stmtt>(&stmt.data))
    walk_all(d->exprs);
  else if(const auto *c = std::get_if<fortran_call_stmtt>(&stmt.data))
    walk_all(c->arguments);
  else if(const auto *io = std::get_if<fortran_io_stmtt>(&stmt.data))
  {
    walk_all(io->control);
    if(io->format)
      walk(*io->format);
    walk_all(io->items);
  }
  else if(const auto *simple = std::get_if<fortran_simple_stmtt>(&stmt.data))
  {
    if(simple->expr)
      walk(*simple->expr);
  }
}

/// the CALL statements of \p stmt, including the action of a logical IF
static void for_each_call(
  const fortran_stmtt &stmt,
  const std::function<void(const fortran_call_stmtt &)> &visit)
{
  if(const auto *c = std::get_if<fortran_call_stmtt>(&stmt.data))
    visit(*c);
  else if(const auto *i = std::get_if<fortran_if_stmtt>(&stmt.data))
  {
    if(i->action)
      for_each_call(*i->action, visit);
  }
}

void fortran_typecheckt::classify_dummy_procedures()
{
  auto mark = [this](const std::string &name)
  {
    auto it = unit.entities.find(name);
    if(
      it != unit.entities.end() && it->second.is_dummy &&
      it->second.array_spec == nullptr && !it->second.is_result &&
      (it->second.kind == entityt::kindt::UNKNOWN ||
       it->second.kind == entityt::kindt::VARIABLE))
    {
      it->second.kind = entityt::kindt::EXTERNAL;
    }
  };
  for(const auto &stmt : unit.unit->statements)
  {
    // the expression of a statement function (R1547) may reference
    // procedures as well; its own dummy arguments are scalars
    if(
      unit.specification.count(stmt.get()) != 0 &&
      stmt->kind != fortran_stmt_kindt::ASSIGNMENT)
    {
      continue;
    }
    for_each_call(
      *stmt,
      [&](const fortran_call_stmtt &call)
      {
        if(call.callee->kind == fortran_exprt::kindt::NAME)
          mark(call.callee->text);
      });
    for_each_expression(
      *stmt,
      [&](const fortran_exprt &expr)
      {
        // a function reference; a substring has a range instead
        if(
          expr.kind == fortran_exprt::kindt::PART_REF &&
          expr.operands[0]->kind == fortran_exprt::kindt::NAME &&
          !is_substring(expr))
        {
          mark(expr.operands[0]->text);
        }
      });
  }
}

symbol_exprt
fortran_typecheckt::hidden_parameter(const std::string &base, const typet &type)
{
  const irep_idt id = id2string(unit.function) + "::" + base;
  if(!symbol_table.has_symbol(id))
  {
    symbolt parameter{id, type, ID_fortran};
    parameter.base_name = base;
    parameter.pretty_name = base;
    parameter.module = unit.name;
    parameter.location = unit.unit->first_statement().location;
    parameter.is_parameter = true;
    parameter.is_lvalue = true;
    parameter.is_file_local = true;
    parameter.is_thread_local = true;
    symbol_table.add(parameter);
  }
  return symbol_exprt{id, type};
}

bool fortran_typecheckt::has_character_result() const
{
  if(unit.kind != fortran_program_unitt::kindt::FUNCTION)
    return false;
  const auto it = unit.entities.find(unit.result);
  return it != unit.entities.end() && is_character(it->second.type);
}

void fortran_typecheckt::resolve_assumed_lengths()
{
  // a CHARACTER function returns its result through a pointer and a
  // length that the caller passes first, as in gfortran
  if(unit.kind == fortran_program_unitt::kindt::FUNCTION && has_entries())
  {
    for(std::size_t k = 0; k < unit.entry_points.size(); ++k)
    {
      entityt &result =
        unit.entities.at(k == 0 ? unit.result : unit.entry_points[k].name);
      if(result.type.is_nil())
        result.type = implicit_type(result.name, result.location);
      if(is_character(result.type))
      {
        error(
          result.location,
          "ENTRY in a CHARACTER function is not supported yet");
      }
      result.is_dummy = true;
      result.is_result = true;
      result.symbol = id2string(unit.function) + "::$result";
    }
  }
  else if(unit.kind == fortran_program_unitt::kindt::FUNCTION)
  {
    entityt &result = unit.entities.at(unit.result);
    if(result.type.is_nil())
      result.type = implicit_type(unit.result, result.location);
    if(is_character(result.type))
    {
      result.is_dummy = true;
      result.is_result = true;
      result.symbol = id2string(unit.function) + "::$result";
      if(is_assumed_length(result.type) && result.length_spec == nullptr)
      {
        result.type = character_type(typecast_exprt{
          hidden_parameter("$result_len", size_type()), integer_type(8)});
      }
    }
  }
  for(auto &entry : unit.entities)
  {
    entityt &entity = entry.second;
    // a length that is a specification expression converts later
    if(!is_assumed_length(entity.type) || entity.length_spec != nullptr)
      continue;
    if(entity.kind == entityt::kindt::CONSTANT)
      entity.type = entity.value.type();
    else if(entity.is_dummy && !entity.is_result)
    {
      // F2023 15.5.2.4: the length of the actual argument, which the
      // caller passes in a hidden argument
      entity.type = character_type(typecast_exprt{
        hidden_parameter("$len_" + entity.name, size_type()), integer_type(8)});
    }
    else
    {
      error(
        entity.location,
        "only a dummy argument, a function result or a named constant may "
        "assume its length");
    }
  }
}

const symbolt &fortran_typecheckt::procedure_symbol(entityt &dummy)
{
  PRECONDITION(dummy.is_dummy && dummy.kind == entityt::kindt::EXTERNAL);
  if(const symbolt *existing = symbol_table.lookup(dummy.symbol))
    return *existing;
  symbolt symbol{dummy.symbol, procedure_pointer_type(), ID_fortran};
  symbol.base_name = dummy.name;
  symbol.pretty_name = dummy.name;
  symbol.module = unit.name;
  symbol.location = dummy.location;
  symbol.is_lvalue = true;
  symbol.is_file_local = true;
  symbol.is_parameter = true;
  symbol_table.add(symbol);
  return *symbol_table.lookup(dummy.symbol);
}

code_typet fortran_typecheckt::procedure_type()
{
  // as gfortran passes them: the result of a CHARACTER function and its
  // length, the arguments by reference, then the lengths of the
  // CHARACTER arguments
  code_typet::parameterst parameters;
  auto add = [&parameters](
               const typet &type, const irep_idt &id, const std::string &base)
  {
    code_typet::parametert parameter{type};
    parameter.set_identifier(id);
    parameter.set_base_name(base);
    parameters.push_back(std::move(parameter));
  };
  const std::string scope = id2string(unit.function) + "::";
  const bool character_result = has_character_result();
  if(has_entries())
  {
    add(integer_type(), scope + "$entry", "$entry");
    if(unit.kind == fortran_program_unitt::kindt::FUNCTION)
      add(pointer_type(unsignedbv_typet{8}), scope + "$result", "$result");
  }
  if(character_result)
  {
    add(pointer_type(unsignedbv_typet{8}), scope + "$result", "$result");
    add(size_type(), scope + "$result_len", "$result_len");
  }
  for(const auto &name : unit.dummies)
  {
    entityt &dummy = unit.entities.at(name);
    if(dummy.type.is_nil() && dummy.kind != entityt::kindt::EXTERNAL)
      dummy.type = implicit_type(name, dummy.location);
    add(dummy_pointer_type(dummy), dummy.symbol, name);
  }
  for(const auto &name : unit.dummies)
  {
    const entityt &dummy = unit.entities.at(name);
    if(dummy.kind != entityt::kindt::EXTERNAL && is_character(dummy.type))
      add(size_type(), scope + "$len_" + name, "$len_" + name);
  }
  typet return_type =
    unit.alternate_returns != 0 ? integer_type() : typet{empty_typet{}};
  if(
    unit.kind == fortran_program_unitt::kindt::FUNCTION && !character_result &&
    !has_entries())
  {
    return_type = unit.entities.at(unit.result).type;
  }
  return code_typet{std::move(parameters), std::move(return_type)};
}

void fortran_typecheckt::add_interfaces(const fortran_filet &file)
{
  for(const auto &program_unit : file.units)
  {
    using kt = fortran_program_unitt::kindt;
    if(
      program_unit->kind != kt::MAIN_PROGRAM &&
      program_unit->kind != kt::SUBROUTINE &&
      program_unit->kind != kt::FUNCTION &&
      program_unit->kind != kt::BLOCK_DATA)
    {
      continue;
    }
    // the interface of a unit that uses a module depends on the module,
    // which is typechecked later: it is added when the unit is converted
    const bool uses_module = std::any_of(
      program_unit->statements.begin(),
      program_unit->statements.end(),
      [](const fortran_stmt_ptrt &stmt)
      { return stmt->kind == fortran_stmt_kindt::USE; });
    if(uses_module)
      continue;
    // the specification part is processed again when the unit is
    // converted; the symbols that processing it creates are discarded
    symbol_tablet scratch_table;
    fortran_typecheckt scratch{
      scratch_table, log.get_message_handler(), checks};
    scratch.begin_unit(*program_unit);
    const source_locationt &location = program_unit->first_statement().location;
    // a block data program unit contributes the sizes of its blocks
    if(program_unit->kind == kt::BLOCK_DATA)
    {
      for(const auto &block : scratch.unit.common_sizes)
        ensure_common_block(block.first, block.second, location);
      continue;
    }
    const irep_idt id = scratch.unit.function;
    if(symbol_table.lookup(id) != nullptr)
      error(location, "'" + scratch.unit.name + "' is defined more than once");
    symbolt symbol{id, scratch.procedure_type(), ID_fortran};
    symbol.base_name = scratch.unit.name;
    symbol.pretty_name = scratch.unit.name;
    symbol.module = scratch.unit.name;
    symbol.location = location;
    symbol_table.add(symbol);
    // the functions of the entry points of a master function
    for(std::size_t k = 0;
        scratch.has_entries() && k < scratch.unit.entry_points.size();
        ++k)
    {
      const auto &point = scratch.unit.entry_points[k];
      const irep_idt entry_id = point.name + "_";
      if(symbol_table.lookup(entry_id) != nullptr)
        error(
          point.stmt->location,
          "'" + point.name + "' is defined more than once");
      symbolt entry{entry_id, scratch.entry_type(k), ID_fortran};
      entry.base_name = point.name;
      entry.pretty_name = point.name;
      entry.module = scratch.unit.name;
      entry.location = point.stmt->location;
      symbol_table.add(entry);
    }
    for(const auto &block : scratch.unit.common_sizes)
      ensure_common_block(block.first, block.second, location);
  }
}

void fortran_typecheckt::convert(
  const fortran_filet &file,
  const std::function<bool(const fortran_program_unitt &)> &selected)
{
  for(const auto &program_unit : file.units)
  {
    if(!selected(*program_unit))
      continue;
    using kt = fortran_program_unitt::kindt;
    if(program_unit->kind == kt::BLOCK_DATA)
    {
      // F2023 14.3: initial values for objects in named common blocks;
      // the DATA statements are applied when the unit is processed
      begin_unit(*program_unit);
      continue;
    }
    if(program_unit->kind == kt::SUBMODULE)
    {
      error(
        program_unit->first_statement().location,
        "submodules are not supported yet");
    }
    convert_unit(*program_unit, nullptr);
  }
}

void fortran_typecheckt::declare_contained(
  const fortran_program_unitt &program_unit)
{
  // the interfaces first, as the host and the contained procedures may
  // reference each other (F2023 15.4.2.2: they have explicit interfaces)
  for(const auto &contained : program_unit.subprograms)
  {
    using kt = fortran_program_unitt::kindt;
    const source_locationt &location = contained->first_statement().location;
    if(contained->kind != kt::SUBROUTINE && contained->kind != kt::FUNCTION)
      error(location, "unsupported contained program unit");
    const std::string name =
      contained->first_statement().get<fortran_unit_stmtt>().name;
    unitt host = std::move(unit);
    begin_unit(*contained, &host, true);
    if(has_entries())
      error(location, "ENTRY in a contained procedure is not supported yet");
    const code_typet type = procedure_type();
    typet result_type = typet{ID_nil};
    if(contained->kind == kt::FUNCTION)
      result_type = unit.entities.at(unit.result).type;
    const irep_idt id = unit.function;
    unit = std::move(host);
    if(symbol_table.lookup(id) != nullptr)
      error(location, "'" + name + "' is defined more than once");
    symbolt symbol{id, type, ID_fortran};
    symbol.base_name = name;
    symbol.pretty_name = name;
    symbol.module = unit.name;
    symbol.location = location;
    symbol_table.add(symbol);
    entityt &entity = declare(name, location);
    if(entity.kind != entityt::kindt::UNKNOWN)
      error(location, "'" + name + "' is declared in its host");
    entity.kind = entityt::kindt::EXTERNAL;
    entity.procedure = id;
    if(result_type.is_not_nil())
    {
      entity.type = result_type;
      entity.has_explicit_type = true;
    }
  }
}

void fortran_typecheckt::convert_unit(
  const fortran_program_unitt &program_unit,
  unitt *host)
{
  using kt = fortran_program_unitt::kindt;
  begin_unit(program_unit, host);
  const source_locationt &location = program_unit.first_statement().location;
  if(program_unit.kind == kt::MODULE)
  {
    // the variables of the module have symbols for USE, then the module
    // procedures are converted with the module as their host
    for(auto &entry : unit.entities)
    {
      entityt &entity = entry.second;
      if(
        (entity.kind == entityt::kindt::UNKNOWN ||
         entity.kind == entityt::kindt::VARIABLE) &&
        entity.storage.empty() &&
        (entity.has_explicit_type || !entity.dimensions.empty()))
      {
        variable_symbol(entity);
      }
    }
    declare_contained(program_unit);
    for(const auto &contained : program_unit.subprograms)
    {
      unitt module = std::move(unit);
      convert_unit(*contained, &module);
      unit = std::move(module);
    }
    write_module_manifest();
    return;
  }

  symbolt *existing = symbol_table.get_writeable(unit.function);
  if(existing == nullptr || existing->mode != ID_fortran)
  {
    // a unit whose interface add_interfaces left to its conversion; a
    // declaration of it, from a reference or from C, is replaced
    if(existing != nullptr && existing->value.is_not_nil())
    {
      error(
        location, "'" + unit.name + "' is also defined in another language");
    }
    symbolt symbol{unit.function, procedure_type(), ID_fortran};
    symbol.base_name = unit.name;
    symbol.pretty_name = unit.name;
    symbol.module = unit.name;
    symbol.location = location;
    if(existing != nullptr)
      *existing = std::move(symbol);
    else
      symbol_table.add(symbol);
  }

  // the dummy arguments are the parameters, with the hidden ones
  for(const auto &name : unit.dummies)
  {
    entityt &dummy = unit.entities.at(name);
    if(dummy.kind == entityt::kindt::EXTERNAL)
    {
      procedure_symbol(dummy);
      continue;
    }
    if(dummy.type.is_nil())
      dummy.type = implicit_type(name, dummy.location);
    variable_symbol(dummy);
    if(is_character(dummy.type))
      hidden_parameter("$len_" + name, size_type());
  }
  if(has_character_result())
  {
    variable_symbol(unit.entities.at(unit.result));
    hidden_parameter("$result_len", size_type());
  }
  if(has_entries())
  {
    hidden_parameter("$entry", integer_type());
    if(unit.kind == kt::FUNCTION)
      variable_symbol(unit.entities.at(unit.result));
  }
  fix_bounds_on_entry();

  // internal procedures (F2023 15.6.2.1): their host's statements first,
  // so that its local variables exist; then the internal procedures,
  // which may reference them; then the declarations of the host
  declare_contained(program_unit);
  code_blockt statements = convert_statements();
  for(const auto &contained : program_unit.subprograms)
  {
    unitt saved = std::move(unit);
    convert_unit(*contained, &saved);
    unit = std::move(saved);
  }
  code_blockt body = assemble_body(std::move(statements));
  symbol_table.get_writeable_ref(unit.function).value = std::move(body);
  if(has_entries())
  {
    for(std::size_t k = 0; k < unit.entry_points.size(); ++k)
      define_entry(k, unit.entry_points[k].stmt->location);
  }
}

irep_idt fortran_typecheckt::manifest_id(const std::string &name)
{
  return "__fortran_module_" + name;
}

void fortran_typecheckt::write_module_manifest()
{
  // the public entities (F2023 8.5.2) with what USE needs of them
  exprt manifest{"fortran_module"};
  for(const auto &entry : unit.entities)
  {
    const entityt &entity = entry.second;
    const bool is_private =
      unit.private_names.count(entity.name) != 0 ||
      (unit.default_private && unit.public_names.count(entity.name) == 0);
    if(is_private)
      continue;
    exprt item{"fortran_entity"};
    item.set(ID_name, entity.name);
    item.add(ID_type) = entity.type;
    if(entity.kind == entityt::kindt::CONSTANT)
    {
      item.set("fortran_kind", "constant");
      item.add(ID_value) = entity.value;
    }
    else if(
      entity.kind == entityt::kindt::EXTERNAL && !entity.procedure.empty())
    {
      item.set("fortran_kind", "procedure");
      item.set(ID_identifier, entity.procedure);
    }
    else if(
      entity.kind == entityt::kindt::VARIABLE ||
      entity.kind == entityt::kindt::UNKNOWN)
    {
      if(!entity.storage.empty())
      {
        // an object in a common block: its block and offset
        item.set("storage", entity.storage);
        item.set("offset", integer2string(entity.storage_offset));
      }
      else if(!symbol_table.has_symbol(entity.symbol))
        continue;
      item.set("fortran_kind", "variable");
      item.set(ID_identifier, entity.symbol);
      exprt bounds{ID_array};
      for(const auto &d : entity.dimensions)
      {
        bounds.add_to_operands(d.lower);
        bounds.add_to_operands(d.upper);
      }
      item.add("bounds") = bounds;
    }
    else
      continue;
    manifest.add_to_operands(std::move(item));
  }
  symbolt symbol{manifest_id(unit.module), typet{"fortran_module"}, ID_fortran};
  symbol.base_name = unit.module;
  symbol.pretty_name = "module " + unit.module;
  symbol.module = unit.module;
  symbol.location = unit.unit->first_statement().location;
  // not an object, a function or an alias: a description for USE, which
  // the linker and the static initialization leave alone as they do the
  // symbols of types
  symbol.is_type = true;
  symbol.value = std::move(manifest);
  if(symbol_table.add(symbol))
    error(symbol.location, "module '" + unit.module + "' is defined twice");
}

void fortran_typecheckt::use_module(const fortran_stmtt &stmt)
{
  // F2023 14.2.2
  const auto &use = stmt.get<fortran_use_stmtt>();
  if(use.nature == "intrinsic")
    error(stmt.location, "intrinsic modules are not supported yet");
  const symbolt *manifest = symbol_table.lookup(manifest_id(use.module));
  if(manifest == nullptr)
    error(stmt.location, "module '" + use.module + "' is not known");
  std::map<std::string, const exprt *> entities;
  for(const auto &item : manifest->value.operands())
    entities.emplace(id2string(item.get(ID_name)), &item);
  // the local name and the module's name of each entity
  std::vector<std::pair<std::string, std::string>> imported;
  std::set<std::string> renamed;
  for(const auto &item : use.items)
  {
    if(item.first.find('(') != std::string::npos)
      error(
        stmt.location, "generic specifications in USE are not supported yet");
    const std::string &local = item.first;
    const std::string &name = item.second.empty() ? item.first : item.second;
    if(entities.count(name) == 0)
    {
      error(
        stmt.location,
        "module '" + use.module + "' has no public entity '" + name + "'");
    }
    imported.emplace_back(local, name);
    renamed.insert(name);
  }
  if(!use.only)
  {
    // all public entities, under their own names unless renamed
    for(const auto &entity : entities)
    {
      if(renamed.count(entity.first) == 0)
        imported.emplace_back(entity.first, entity.first);
    }
  }
  for(const auto &import : imported)
  {
    const exprt &item = *entities.at(import.second);
    entityt &entity = declare(import.first, stmt.location);
    if(entity.has_explicit_type || entity.kind != entityt::kindt::UNKNOWN)
    {
      // the same entity may be accessed twice
      if(
        entity.symbol == item.get(ID_identifier) ||
        entity.procedure == item.get(ID_identifier))
      {
        continue;
      }
      error(
        stmt.location,
        "'" + import.first + "' is declared here and accessed by USE");
    }
    entity.type = static_cast<const typet &>(item.find(ID_type));
    entity.has_explicit_type = entity.type.is_not_nil();
    const irep_idt &kind = item.get("fortran_kind");
    if(kind == "constant")
    {
      entity.kind = entityt::kindt::CONSTANT;
      entity.value = static_cast<const exprt &>(item.find(ID_value));
    }
    else if(kind == "procedure")
    {
      entity.kind = entityt::kindt::EXTERNAL;
      entity.procedure = item.get(ID_identifier);
    }
    else
    {
      entity.kind = entityt::kindt::VARIABLE;
      entity.is_saved = true;
      entity.scope = "";
      if(!item.get("storage").empty())
      {
        entity.storage = item.get("storage");
        entity.storage_offset = string2integer(id2string(item.get("offset")));
      }
      else
        entity.symbol = item.get(ID_identifier);
      const exprt &bounds = static_cast<const exprt &>(item.find("bounds"));
      for(std::size_t k = 0; k + 1 < bounds.operands().size(); k += 2)
        entity.dimensions.push_back(
          {bounds.operands()[k], bounds.operands()[k + 1]});
    }
  }
}

void fortran_typecheckt::add_support_symbols(symbol_table_baset &symbol_table)
{
  const irep_idt rounding_id = CPROVER_PREFIX "rounding_mode";
  if(symbol_table.lookup(rounding_id) == nullptr)
  {
    symbolt rounding{rounding_id, signed_int_type(), ID_fortran};
    rounding.base_name = rounding_id;
    rounding.is_thread_local = true;
    rounding.is_static_lifetime = true;
    rounding.is_lvalue = true;
    rounding.value =
      from_integer(ieee_floatt::ROUND_TO_EVEN, signed_int_type());
    symbol_table.add(rounding);
  }
}
