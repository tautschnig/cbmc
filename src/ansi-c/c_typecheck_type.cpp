/*******************************************************************\

Module: C++ Language Type Checking

Author: Daniel Kroening, kroening@kroening.com

\*******************************************************************/

/// \file
/// C++ Language Type Checking

#include <util/arith_tools.h>
#include <util/c_types.h>
#include <util/config.h>
#include <util/cprover_prefix.h>
#include <util/fresh_symbol.h>
#include <util/mathematical_types.h>
#include <util/pointer_expr.h>
#include <util/pointer_offset_size.h>
#include <util/prefix.h>
#include <util/simplify_expr.h>
#include <util/suffix.h>
#include <util/symbol_table_base.h>

#include "anonymous_tag.h"
#include "ansi_c_convert_type.h"
#include "ansi_c_declaration.h"
#include "c_qualifiers.h"
#include "c_typecheck_base.h"
#include "decimal_floating_point.h"
#include "gcc_conditional_expression.h"
#include "gcc_types.h"
#include "padding.h"
#include "type2name.h"
#include "typedef_type.h"

#include <cctype>
#include <unordered_set>

/// Normalise the name of a GCC machine mode the way GCC does
/// (handle_mode_attribute in gcc/c-family/c-attribs.cc): a mode name may be
/// written with or without a surrounding pair of double underscores, so
/// "QI"/"byte" are the same modes as "__QI__"/"__byte__". As in GCC, the
/// underscores are only stripped when they appear on both sides of a non-empty
/// name.
/// \param mode: mode name as written
/// \return mode name without surrounding double underscores
static irep_idt normalize_gcc_mode(const irep_idt &mode)
{
  const std::string &mode_str = id2string(mode);
  if(
    mode_str.size() > 4 && has_prefix(mode_str, "__") &&
    has_suffix(mode_str, "__"))
  {
    return mode_str.substr(2, mode_str.size() - 4);
  }
  else
    return mode;
}

/// The width of GCC's `word_mode` (UNITS_PER_WORD), in bits: the width of
/// pointers on the targets that CBMC supports, except on x32, which has 64-bit
/// registers and 32-bit pointers.
static std::size_t gcc_word_width()
{
  if(config.ansi_c.arch == "x32")
    return 64;
  return config.ansi_c.pointer_width;
}

/// The width of a scalar integer machine mode.
/// \param mode: normalised mode name (see \ref normalize_gcc_mode)
/// \return the width in bits, or 0 if \p mode is not an integer mode that we
///   know
static std::size_t gcc_integer_mode_width(const std::string &mode)
{
  // A list of all modes is at
  // https://gcc.gnu.org/onlinedocs/gccint/Machine-Modes.html
  if(mode == "QI")
    return 8;
  else if(mode == "HI")
    return 16;
  else if(mode == "SI")
    return 32;
  else if(mode == "DI")
    return 64;
  else if(mode == "TI")
    return 128;
  else if(mode == "byte")
    return config.ansi_c.char_width;
  else if(mode == "word" || mode == "unwind_word") // unwind.h's _Unwind_Word
    return gcc_word_width();
  else if(mode == "pointer")
    return config.ansi_c.pointer_width;
  else
    return 0;
}

/// The integer type that GCC uses for an integer machine mode
/// (c_common_type_for_mode in gcc/c-family/c-common.cc tries int, char, short,
/// long and long long in this order).
/// \param width: width of the mode in bits
/// \param is_signed: whether to return a signed type
/// \return the type, or an empty optional if no integer type has this width
static std::optional<integer_bitvector_typet>
gcc_integer_type_of_width(std::size_t width, bool is_signed)
{
  auto pick = [is_signed](integer_bitvector_typet s, integer_bitvector_typet u)
  { return is_signed ? s : u; };

  if(width == config.ansi_c.int_width)
    return pick(signed_int_type(), unsigned_int_type());
  else if(width == config.ansi_c.char_width)
    return pick(signed_char_type(), unsigned_char_type());
  else if(width == config.ansi_c.short_int_width)
    return pick(signed_short_int_type(), unsigned_short_int_type());
  else if(width == config.ansi_c.long_int_width)
    return pick(signed_long_int_type(), unsigned_long_int_type());
  else if(width == config.ansi_c.long_long_int_width)
    return pick(signed_long_long_int_type(), unsigned_long_long_int_type());
  else if(width == 128)
    return pick(gcc_signed_int128_type(), gcc_unsigned_int128_type());
  else
    return {};
}

/// The integer type that GCC's `__attribute__((mode(M)))` selects.
/// \param mode: normalised mode name (see \ref normalize_gcc_mode)
/// \param is_signed: whether to return a signed type
/// \return the type, or an empty optional if \p mode is not an integer mode
///   that we know
static std::optional<integer_bitvector_typet>
gcc_integer_mode_type(const std::string &mode, bool is_signed)
{
  const std::size_t width = gcc_integer_mode_width(mode);
  if(width == 0)
    return {};
  return gcc_integer_type_of_width(width, is_signed);
}

/// The floating-point type that GCC uses for a scalar floating-point machine
/// mode.
/// \param mode: normalised mode name (see \ref normalize_gcc_mode)
/// \return the type, or an empty optional if \p mode is not a floating-point
///   mode that we know for the target
static std::optional<floatbv_typet> gcc_float_mode_type(const std::string &mode)
{
  if(mode == "HF") // IEEE binary16
    return gcc_float16_type();
  else if(mode == "SF") // IEEE binary32
    return float_type();
  else if(mode == "DF") // IEEE binary64
    return double_type();
  else if(mode == "XF") // x87 extended precision, x86 only
  {
    if(config.ansi_c.arch_is_x86_family)
      return long_double_type();
    else
      return {};
  }
  else if(mode == "TF") // IEEE binary128
  {
    // This is long double where long double is binary128 (but not on x86,
    // where long double is XF), and __float128 elsewhere.
    if(
      !config.ansi_c.arch_is_x86_family &&
      config.ansi_c.long_double_width == 128)
    {
      return long_double_type();
    }
    else
      return gcc_float128_type();
  }
  else
    return {};
}

/// The type that GCC's `__attribute__((mode(M)))` gives to a declaration.
/// \param mode: normalised mode name (see \ref normalize_gcc_mode)
/// \param type: the type of the declaration: an integer, real floating-point
///   or complex type
/// \return the type that the mode selects; a nil type if \p mode is a mode
///   that GCC does not permit for \p type ("applied to inappropriate type"); or
///   an empty optional if \p mode is not a mode that we know (GCC: "unknown
///   machine mode" or "unable to emulate")
static std::optional<typet>
gcc_mode_type(const std::string &mode, const typet &type)
{
  const bool is_integer =
    type.id() == ID_signedbv || type.id() == ID_unsignedbv;

  // scalar integer modes, which preserve the signedness of the type
  if(const std::size_t width = gcc_integer_mode_width(mode))
  {
    if(!is_integer)
      return typet{ID_nil};
    else
      return gcc_integer_type_of_width(width, type.id() == ID_signedbv);
  }

  // scalar floating-point modes
  if(auto float_type = gcc_float_mode_type(mode))
  {
    if(type.id() != ID_floatbv)
      return typet{ID_nil};
    else
      return *std::move(float_type);
  }

  // complex modes: CQI, CHI, CSI, CDI, CTI have integer components, HC, SC,
  // DC, XC, TC the components of HF, SF, DF, XF, TF. GCC permits either
  // kind for any complex type.
  std::optional<typet> component_type;
  if(mode.size() > 1 && mode[0] == 'C')
  {
    if(const std::size_t width = gcc_integer_mode_width(mode.substr(1)))
    {
      const bool is_signed =
        type.id() != ID_complex ||
        to_complex_type(type).subtype().id() != ID_unsignedbv;
      component_type = gcc_integer_type_of_width(width, is_signed);
    }
  }
  if(!component_type.has_value() && mode.size() == 2 && mode[1] == 'C')
    component_type = gcc_float_mode_type(std::string{mode[0], 'F'});
  if(component_type.has_value())
  {
    if(type.id() != ID_complex)
      return typet{ID_nil};
    else
      return complex_typet{*std::move(component_type)};
  }

  // vector modes, such as V4SI or V2DF (deprecated in GCC): a power of two
  // number of elements of a scalar integer or floating-point mode, permitted
  // for types of the same kind as the elements
  const auto is_digit = [&mode](std::size_t i)
  { return isdigit(static_cast<unsigned char>(mode[i])) != 0; };
  if(mode.size() > 1 && mode[0] == 'V' && is_digit(1))
  {
    std::size_t digits = 1;
    while(digits < mode.size() && is_digit(digits))
      ++digits;
    // GCC's vector modes have at most 3 digits (V256QI)
    if(digits > 4)
      return {};
    const std::string element_mode = mode.substr(digits);
    const std::size_t count = std::stoul(mode.substr(1, digits - 1));
    if(count == 0 || (count & (count - 1)) != 0)
      return {};

    typet element_type;
    if(const std::size_t width = gcc_integer_mode_width(element_mode))
    {
      if(!is_integer)
        return typet{ID_nil};
      auto element_int =
        gcc_integer_type_of_width(width, type.id() == ID_signedbv);
      if(!element_int.has_value())
        return {};
      element_type = *element_int;
    }
    else if(auto element_float = gcc_float_mode_type(element_mode))
    {
      if(type.id() != ID_floatbv)
        return typet{ID_nil};
      element_type = *element_float;
    }
    else
      return {};

    return vector_typet{
      c_index_type(),
      std::move(element_type),
      from_integer(count, size_type())};
  }

  return {};
}

/// \return the ID_C_alignment expression of \p t, or a nil expression when no
/// alignment attribute is present. The cast is safe because exprt adds no data
/// members to irept; centralising it here documents that assumption.
static const exprt &alignment_of(const typet &t)
{
  return static_cast<const exprt &>(t.find(ID_C_alignment));
}

/// \return the ID_C_declaration_alignment expression of \p t, or a nil
/// expression when there is none
static const exprt &declaration_alignment_of(const typet &t)
{
  return static_cast<const exprt &>(t.find(ID_C_declaration_alignment));
}

static void combine_alignments(exprt &alignment, const exprt &other_alignment);

/// Apply \p f to each level of the declarator chain of \p type, i.e., array
/// element types, pointer base types, function return types, and the
/// underlying types of bit-fields, starting with \p type itself.
template <typename F>
static void for_each_declarator_level(typet &type, F f)
{
  for(typet *t = &type;;)
  {
    f(*t);

    if(t->id() == ID_array)
      t = &to_array_type(*t).element_type();
    else if(t->id() == ID_pointer)
      t = &to_pointer_type(*t).base_type();
    else if(t->id() == ID_code)
      t = &to_code_type(*t).return_type();
    else if(t->id() == ID_c_bit_field)
      t = &to_c_bit_field_type(*t).underlying_type();
    else
      break;
  }
}

void c_typecheck_baset::apply_declaration_alignment(
  typet &type,
  bool is_typedef)
{
  exprt alignment = nil_exprt{};

  for_each_declarator_level(
    type,
    [&alignment](typet &t)
    {
      combine_alignments(alignment, declaration_alignment_of(t));
      t.remove(ID_C_declaration_alignment);
    });

  if(alignment.is_nil())
    return;

  if(is_typedef)
    type.set(ID_C_alignment, alignment);
  else
    type.set(ID_C_declaration_alignment, alignment);
}

void c_typecheck_baset::remove_declaration_alignment(typet &type)
{
  for_each_declarator_level(
    type, [](typet &t) { t.remove(ID_C_declaration_alignment); });
}

void c_typecheck_baset::typecheck_type(typet &type)
{
  // we first convert, and then check
  {
    ansi_c_convert_typet ansi_c_convert_type{get_message_handler(), type};
    ansi_c_convert_type.write(type);
  }

  // Type-check an alignment attribute and fold it to a constant.
  const auto typecheck_alignment =
    [this](exprt &alignment, const source_locationt &source_location)
  {
    if(alignment.id() == ID_default)
      return;

    // Prefer the location of the alignment expression itself, which is
    // available even when the type carries none.
    const source_locationt &alignment_location =
      alignment.find_source_location();
    const source_locationt &error_location =
      alignment_location.is_not_nil() ? alignment_location : source_location;

    typecheck_expr(alignment);
    make_constant(alignment);
    const auto align_int = numeric_cast<mp_integer>(alignment);
    // An alignment of zero has no effect (C11 6.7.5p6; GCC also ignores
    // __attribute__((aligned(0))), with a warning).
    if(align_int.has_value() && *align_int == 0)
    {
      alignment.make_nil();
      return;
    }
    // Any other valid alignment is a positive power of two (C11 6.2.8p4:
    // "Every valid alignment value shall be a nonnegative integral power of
    // two").
    if(!align_int.has_value() || !is_power_of_two(*align_int))
    {
      throw errort().with_location(error_location)
        << "alignment is not a positive power of 2";
    }
  };

  if(type.id()==ID_already_typechecked)
  {
    already_typechecked_typet &already_typechecked =
      to_already_typechecked_type(type);

    // need to preserve any qualifiers
    c_qualifierst c_qualifiers(type);
    c_qualifiers += c_qualifierst(already_typechecked.get_type());
    bool packed=type.get_bool(ID_C_packed);
    // An alignment attribute that follows a declarator (e.g. a struct member
    // `int x __attribute__((aligned(16 + 0)));`) is attached here, outside
    // the already type-checked type, and has not been type-checked yet.
    exprt alignment = alignment_of(type);
    if(alignment.is_not_nil())
      typecheck_alignment(alignment, type.source_location());
    exprt declaration_alignment = declaration_alignment_of(type);
    if(declaration_alignment.is_not_nil())
      typecheck_alignment(declaration_alignment, type.source_location());
    irept _typedef=type.find(ID_C_typedef);

    type = already_typechecked.get_type();

    c_qualifiers.write(type);
    if(packed)
      type.set(ID_C_packed, true);
    if(alignment.is_not_nil())
      type.add(ID_C_alignment, alignment);
    if(declaration_alignment.is_not_nil())
    {
      // the declaration may request alignments in several places, the
      // strictest of which applies
      combine_alignments(declaration_alignment, declaration_alignment_of(type));
      type.add(ID_C_declaration_alignment, declaration_alignment);
    }
    if(_typedef.is_not_nil())
      type.add(ID_C_typedef, _typedef);

    return; // done
  }

  // do we have alignment?
  for(const auto &id : {ID_C_alignment, ID_C_declaration_alignment})
  {
    if(type.find(id).is_not_nil())
    {
      typecheck_alignment(
        static_cast<exprt &>(type.add(id)), type.source_location());
      if(type.find(id).is_nil())
        type.remove(id);
    }
  }

  if(type.id()==ID_code)
    typecheck_code_type(to_code_type(type));
  else if(type.id()==ID_array)
    typecheck_array_type(to_array_type(type));
  else if(type.id()==ID_pointer)
  {
    const bool old_vla_is_error = vla_of_static_symbol_is_error;
    vla_of_static_symbol_is_error = false;
    typecheck_type(to_pointer_type(type).base_type());
    vla_of_static_symbol_is_error = old_vla_is_error;
    INVARIANT(
      to_bitvector_type(type).get_width() > 0, "pointers must have width");
  }
  else if(type.id()==ID_struct ||
          type.id()==ID_union)
    typecheck_compound_type(to_struct_union_type(type));
  else if(type.id()==ID_c_enum)
    typecheck_c_enum_type(type);
  else if(type.id()==ID_c_enum_tag)
    typecheck_c_enum_tag_type(to_c_enum_tag_type(type));
  else if(type.id()==ID_c_bit_field)
    typecheck_c_bit_field_type(to_c_bit_field_type(type));
  else if(type.id() == ID_typeof || type.id() == ID_c_typeof_unqual)
    typecheck_typeof_type(type);
  else if(type.id() == ID_typedef_type)
    typecheck_typedef_type(type);
  else if(type.id() == ID_struct_tag ||
          type.id() == ID_union_tag)
  {
    // nothing to do, these stay as is
  }
  else if(type.id()==ID_vector)
  {
    // already done
  }
  else if(type.id() == ID_frontend_vector)
  {
    typecheck_vector_type(type);
  }
  else if(type.id()==ID_custom_unsignedbv ||
          type.id()==ID_custom_signedbv ||
          type.id()==ID_custom_floatbv ||
          type.id()==ID_custom_fixedbv)
    typecheck_custom_type(type);
  else if(type.id() == ID_c_signed_bitint || type.id() == ID_c_unsigned_bitint)
  {
    typecheck_bitint_type(type);
  }
  else if(
    (type.id() == ID_constructor || type.id() == ID_destructor) &&
    type.find(ID_priority).is_not_nil())
  {
    typecheck_constructor_priority(type);
  }
  else if(
    type.id() == ID_gcc_decimal32 || type.id() == ID_gcc_decimal64 ||
    type.id() == ID_gcc_decimal128)
  {
    // in place, to keep qualifiers, alignment and source location
    const typet decimal_type =
      type.id() == ID_gcc_decimal32   ? gcc_decimal32_type()
      : type.id() == ID_gcc_decimal64 ? gcc_decimal64_type()
                                      : gcc_decimal128_type();
    type.id(decimal_type.id());
    type.set(ID_width, decimal_type.get(ID_width));
    type.set(ID_C_c_type, decimal_type.get(ID_C_c_type));
    // conversions to this type use the decimal rounding mode
    add_decimal_rounding_mode_symbol(symbol_table);
  }
  else if(type.id()==ID_gcc_attribute_mode)
  {
    // get that mode
    const irep_idt gcc_attr_mode_written = type.get(ID_size);
    const irep_idt gcc_attr_mode = normalize_gcc_mode(gcc_attr_mode_written);

    // The C parser attaches a mode attribute of an enum specifier with an
    // enumerator list to the enumerated type (see typecheck_c_enum_type). The
    // C++ parser does not, so for a C++ enum definition we apply the mode to
    // the enumerated type below, as GCC does for attributes that follow the
    // enumerator list.
    const bool is_cpp_enum_definition =
      to_type_with_subtype(type).subtype().id() == ID_c_enum &&
      to_type_with_subtype(type).subtype().find(ID_body).is_not_nil();

    // ansi_c_convert_typet::set_attributes puts the qualifiers and the packed
    // and aligned attributes of the declaration on the mode attribute: keep
    // them in the type that replaces it.
    const auto keep_attributes = [&type](typet &result)
    {
      c_qualifierst qualifiers{result};
      qualifiers += c_qualifierst{type};
      qualifiers.write(result);
      if(type.get_bool(ID_C_packed))
        result.set(ID_C_packed, true);
      if(type.find(ID_C_alignment).is_not_nil())
        result.add(ID_C_alignment, type.find(ID_C_alignment));
      if(type.find(ID_C_declaration_alignment).is_not_nil())
      {
        result.add(
          ID_C_declaration_alignment, type.find(ID_C_declaration_alignment));
      }
    };

    // A mode attribute in a pointer declarator applies to a pointer type that
    // ansi_c_convert_typet has already converted. GCC permits the modes of
    // pointers that the target supports: those with the width of a pointer on
    // the targets that CBMC supports.
    if(to_type_with_subtype(type).subtype().id() == ID_pointer)
    {
      pointer_typet pointer_type =
        to_pointer_type(to_type_with_subtype(type).subtype());
      typecheck_type(pointer_type.base_type());
      if(
        gcc_integer_mode_width(id2string(gcc_attr_mode)) !=
        pointer_type.get_width())
      {
        throw errort().with_location(type.source_location())
          << "invalid pointer mode '" << gcc_attr_mode_written << "'";
      }
      keep_attributes(pointer_type);
      type = std::move(pointer_type);
      return;
    }

    typecheck_type(to_type_with_subtype(type).subtype());

    typet underlying_type = to_type_with_subtype(type).subtype();

    // GCC and Clang permit modes on enumerated types
    if(underlying_type.id()==ID_c_enum_tag)
    {
      underlying_type =
        follow_tag(to_c_enum_tag_type(underlying_type)).underlying_type();

      DATA_INVARIANT(
        underlying_type.id() == ID_signedbv ||
          underlying_type.id() == ID_unsignedbv,
        "underlying type must be bitvector");
    }

    std::optional<typet> result =
      underlying_type.id() == ID_signedbv ||
          underlying_type.id() == ID_unsignedbv ||
          underlying_type.id() == ID_floatbv ||
          underlying_type.id() == ID_complex
        ? gcc_mode_type(id2string(gcc_attr_mode), underlying_type)
        : typet{ID_nil};

    if(!result.has_value())
    {
      // GCC rejects modes that it does not know or cannot emulate; do not
      // silently keep the type, whose width likely differs from the mode
      throw errort().with_location(type.source_location())
        << "unknown machine mode '" << gcc_attr_mode_written << "'";
    }
    else if(
      result->is_nil() ||
      (to_type_with_subtype(type).subtype().id() == ID_c_enum_tag &&
       result->id() != ID_signedbv && result->id() != ID_unsignedbv))
    {
      throw errort().with_location(type.source_location())
        << "attribute mode '" << gcc_attr_mode_written
        << "' applied to inappropriate type '"
        << to_string(to_type_with_subtype(type).subtype()) << "'";
    }

    // save the location
    result->add_source_location() = type.source_location();
    keep_attributes(*result);

    // In any other position, GCC applies a mode attribute to the declared
    // object or typedef only: it gets an integer type with the precision of
    // the mode and the signedness of the enumerated type, which remains
    // unchanged.
    if(
      is_cpp_enum_definition &&
      to_type_with_subtype(type).subtype().id() == ID_c_enum_tag)
    {
      const irep_idt &tag_name =
        to_c_enum_tag_type(to_type_with_subtype(type).subtype())
          .get_identifier();
      to_type_with_subtype(symbol_table.get_writeable_ref(tag_name).type)
        .subtype() = *result;
    }

    type = *std::move(result);
  }

  // do a mild bit of rule checking

  if(type.get_bool(ID_C_restricted) &&
     type.id()!=ID_pointer &&
     type.id()!=ID_array)
  {
    throw errort().with_location(type.source_location())
      << "only a pointer can be 'restrict'";
  }
}

void c_typecheck_baset::typecheck_custom_type(typet &type)
{
  // they all have a width
  exprt size_expr=
    static_cast<const exprt &>(type.find(ID_size));

  typecheck_expr(size_expr);
  source_locationt source_location=size_expr.source_location();
  make_constant_index(size_expr);

  mp_integer size_int;
  if(to_integer(to_constant_expr(size_expr), size_int))
  {
    throw errort().with_location(source_location)
      << "failed to convert bit vector width to constant";
  }

  if(size_int<1)
  {
    throw errort().with_location(source_location) << "bit vector width invalid";
  }

  type.remove(ID_size);
  type.set(ID_width, integer2string(size_int));

  // depending on type, there may be a number of fractional bits

  if(type.id()==ID_custom_unsignedbv)
    type.id(ID_unsignedbv);
  else if(type.id()==ID_custom_signedbv)
    type.id(ID_signedbv);
  else if(type.id()==ID_custom_fixedbv)
  {
    type.id(ID_fixedbv);

    exprt f_expr=
      static_cast<const exprt &>(type.find(ID_f));

    const source_locationt fraction_source_location =
      f_expr.find_source_location();

    typecheck_expr(f_expr);

    make_constant_index(f_expr);

    mp_integer f_int;
    if(to_integer(to_constant_expr(f_expr), f_int))
    {
      throw errort().with_location(fraction_source_location)
        << "failed to convert number of fraction bits to constant";
    }

    if(f_int<0 || f_int>size_int)
    {
      throw errort().with_location(fraction_source_location)
        << "fixedbv fraction width invalid";
    }

    type.remove(ID_f);
    type.set(ID_integer_bits, integer2string(size_int-f_int));
  }
  else if(type.id()==ID_custom_floatbv)
  {
    type.id(ID_floatbv);

    exprt f_expr=
      static_cast<const exprt &>(type.find(ID_f));

    const source_locationt fraction_source_location =
      f_expr.find_source_location();

    typecheck_expr(f_expr);

    make_constant_index(f_expr);

    mp_integer f_int;
    if(to_integer(to_constant_expr(f_expr), f_int))
    {
      throw errort().with_location(fraction_source_location)
        << "failed to convert number of fraction bits to constant";
    }

    if(f_int<1 || f_int+1>=size_int)
    {
      throw errort().with_location(fraction_source_location)
        << "floatbv fraction width invalid";
    }

    type.remove(ID_f);
    type.set(ID_f, integer2string(f_int));
  }
  else
    UNREACHABLE;
}

void c_typecheck_baset::typecheck_bitint_type(typet &type)
{
  // These have a given width, which is the sum of the number of
  // value bits and, if signed, one for the sign bit (ISO C 2024, 6.2.6.2)
  exprt width_expr = static_cast<const exprt &>(type.find(ID_width));

  typecheck_expr(width_expr);
  source_locationt source_location = width_expr.source_location();
  make_constant_index(width_expr);

  mp_integer width_int;
  if(to_integer(to_constant_expr(width_expr), width_int))
  {
    throw errort().with_location(source_location)
      << "failed to convert _BitInt width to constant";
  }

  bool is_signed = type.id() == ID_c_signed_bitint;

  // Must have at least one value bit
  if(!is_signed)
  {
    if(width_int < 1)
    {
      throw errort().with_location(source_location)
        << "unsigned _BitInt must have at least one bit";
    }
  }
  else
  {
    if(width_int < 2)
    {
      throw errort().with_location(source_location)
        << "signed _BitInt must have at least two bits";
    }
  }

  // C23 6.7.2p5: at most BITINT_MAXWIDTH
  if(width_int > bitint_max_width())
  {
    throw errort().with_location(source_location)
      << "_BitInt width " << width_int << " is larger than BITINT_MAXWIDTH ("
      << bitint_max_width() << ")";
  }

  // Objects take the size and alignment that the ABI prescribes, with
  // padding bits that take unspecified values (see bitint_type).
  typet result = bitint_type(numeric_cast_v<std::size_t>(width_int), is_signed);
  result.add_source_location() = type.source_location();
  type.swap(result);
}

/// Type check the priority of a constructor or destructor function, given as
/// `__attribute__((constructor(P)))` or `__attribute__((destructor(P)))`: like
/// GCC, require an integer constant expression from 0 to 65535 and warn about
/// priorities from 0 to 100, which are reserved for the implementation.  The
/// priority is replaced by its value.
void c_typecheck_baset::typecheck_constructor_priority(typet &type)
{
  exprt &priority = static_cast<exprt &>(type.add(ID_priority));
  const source_locationt source_location = priority.find_source_location();
  const std::string kind = id2string(type.id());

  typecheck_expr(priority);
  make_constant(priority);

  const auto value = numeric_cast<mp_integer>(priority);
  if(!value.has_value() || *value < 0 || *value > 65535)
  {
    throw errort().with_location(source_location)
      << kind << " priorities must be integers from 0 to 65535 inclusive";
  }

  if(*value <= 100)
  {
    warning().source_location = source_location;
    warning() << kind
              << " priorities from 0 to 100 are reserved for the "
                 "implementation"
              << eom;
  }

  priority = from_integer(*value, unsigned_int_type());
}

void c_typecheck_baset::typecheck_code_type(code_typet &type)
{
  const bool old_vla_is_error = vla_of_static_symbol_is_error;
  vla_of_static_symbol_is_error = true;

  // the return type is still 'subtype()'
  type.return_type() = to_type_with_subtype(type).subtype();
  type.remove_subtype();

  code_typet::parameterst &parameters=type.parameters();

  // if we don't have any parameters, we assume it's (...)
  if(parameters.empty())
  {
    type.make_ellipsis();
  }
  else // we do have parameters
  {
    // is the last one ellipsis?
    if(type.parameters().back().id()==ID_ellipsis)
    {
      type.make_ellipsis();
      type.parameters().pop_back();
    }

    parameter_map.clear();

    for(auto &param : type.parameters())
    {
      // turn the declarations into parameters
      if(param.id()==ID_declaration)
      {
        ansi_c_declarationt &declaration=
          to_ansi_c_declaration(param);


        // first fix type
        code_typet::parametert parameter(
          declaration.full_type(declaration.declarator()));
        typet &param_type = parameter.type();
        std::list<codet> tmp_clean_code;
        tmp_clean_code.swap(clean_code); // ignore side-effects
        typecheck_type(param_type);
        tmp_clean_code.swap(clean_code);
        adjust_function_parameter(param_type);

        // adjust the identifier
        irep_idt identifier=declaration.declarator().get_name();

        // abstract or not?
        if(identifier.empty())
        {
          // abstract
          parameter.add_source_location()=declaration.type().source_location();
        }
        else
        {
          // make visible now, later parameters might use it
          parameter_map[identifier] = param_type;
          parameter.set_base_name(declaration.declarator().get_base_name());
          parameter.add_source_location()=
            declaration.declarator().source_location();
        }

        // put the parameter in place of the declaration
        param.swap(parameter);
      }
    }

    parameter_map.clear();

    if(parameters.size() == 1 && parameters[0].type().id() == ID_empty)
    {
      // if we just have one parameter of type void, remove it
      parameters.clear();
    }
  }

  typecheck_type(type.return_type());

  // 6.7.6.3:
  // "A function declarator shall not specify a return type that
  // is a function type or an array type."

  const typet &decl_return_type = type.return_type();

  if(decl_return_type.id() == ID_array)
  {
    throw errort().with_location(type.source_location())
      << "function must not return array";
  }

  if(decl_return_type.id() == ID_code)
  {
    throw errort().with_location(type.source_location())
      << "function must not return function type";
  }

  vla_of_static_symbol_is_error = old_vla_is_error;
}

void c_typecheck_baset::typecheck_array_type(array_typet &type)
{
  // Typecheck the element type.
  typecheck_type(type.element_type());

  // We don't allow void as the element type.
  if(type.element_type().id() == ID_empty)
  {
    throw errort().with_location(type.source_location()) << "array of voids";
  }

  // We don't allow incomplete structs or unions as element type.
  if(
    (type.element_type().id() == ID_struct_tag &&
     follow_tag(to_struct_tag_type(type.element_type())).is_incomplete()) ||
    (type.element_type().id() == ID_union_tag &&
     follow_tag(to_union_tag_type(type.element_type())).is_incomplete()))
  {
    // ISO/IEC 9899 6.7.5.2
    throw errort().with_location(type.source_location())
      << "array has incomplete element type";
  }

  // We don't allow functions as element type.
  if(type.element_type().id() == ID_code)
  {
    // ISO/IEC 9899 6.7.5.2
    throw errort().with_location(type.source_location())
      << "array of function element type";
  }

  // We add the index type.
  type.index_type_nonconst() = c_index_type();

  // Check the array size, if given.
  if(type.is_complete())
  {
    exprt &size = type.size();
    const source_locationt size_source_location = size.find_source_location();
    const bool old_vla_is_error = vla_of_static_symbol_is_error;
    vla_of_static_symbol_is_error = false;
    typecheck_expr(size);
    vla_of_static_symbol_is_error = old_vla_is_error;
    make_index_type(size);

    // The size need not be a constant!
    // We simplify it, for the benefit of array initialisation.

    exprt tmp_size=size;
    // C23 constexpr objects are integer constant expressions (C23 6.6p8)
    replace_constexpr_objects(tmp_size);
    // GCC's `a ? : b` is kept as a side effect for once-only evaluation; in
    // this constant context there are no side effects, so lower it to an
    // if-expression that the simplifier below can fold (e.g. a kernel array
    // sized `(N + 0) ? : DEFAULT`).
    lower_gcc_conditional_expressions(tmp_size);
    add_rounding_mode(tmp_size);
    simplify(tmp_size, *this);

    if(tmp_size.is_constant())
    {
      mp_integer s;
      if(to_integer(to_constant_expr(tmp_size), s))
      {
        throw errort().with_location(size_source_location)
          << "failed to convert constant: " << tmp_size.pretty();
      }

      if(s<0)
      {
        throw errort().with_location(size_source_location)
          << "array size must not be negative, "
             "but got "
          << s;
      }

      size=tmp_size;
    }
    else if(tmp_size.id()==ID_infinity)
    {
      size=tmp_size;
    }
    else if(tmp_size.id()==ID_symbol &&
            tmp_size.type().get_bool(ID_C_constant))
    {
      // We allow a constant variable as array size, assuming
      // it won't change.
      // This criterion can be tricked:
      // Of course we can modify a 'const' symbol, e.g.,
      // using a pointer type cast. Interestingly,
      // at least gcc 4.2.1 makes the very same mistake!
      size=tmp_size;
    }
    else
    {
      // not a constant and not infinity

      // C11 6.7.6.2p2: an object with static or thread storage duration
      // shall not have a variable length array type (see
      // vla_of_static_symbol_is_error for the details).
      if(vla_of_static_symbol_is_error && current_symbol.is_static_lifetime)
      {
        throw errort().with_location(current_symbol.location)
          << "array size of static symbol '" << current_symbol.base_name
          << "' is not constant";
      }

      // The initializer of an object with static storage duration is a
      // constant expression (C11 6.7.9p4), in which the size of a variable
      // length array in a type name (e.g., in a cast to a pointer to one) is
      // not evaluated. Leave the size unspecified, as in `[*]`.
      if(typechecking_static_initializer)
      {
        size.make_nil();
        return;
      }

      // Otherwise, the size is computed each time the declaration or
      // expression is reached (C11 6.8p3). This includes a pointer to a
      // variable length array that has static storage duration (example 4 in
      // C11 6.7.6.2p10 has `static int (*q)[m] = &B;` at block scope).
      PRECONDITION(!current_symbol.name.empty());

      symbolt &new_symbol = get_fresh_aux_symbol(
        size_type(),
        id2string(current_symbol.name) + "$array_size",
        id2string(current_symbol.base_name) + "$array_size",
        size_source_location,
        mode,
        symbol_table);
      new_symbol.type.set(ID_C_constant, true);
      new_symbol.value = typecast_exprt::conditional_cast(size, size_type());

      // produce the code that declares and initializes the symbol
      symbol_exprt symbol_expr = new_symbol.symbol_expr();

      code_frontend_declt declaration(symbol_expr);
      declaration.add_source_location() = size_source_location;

      code_frontend_assignt assignment;
      assignment.lhs()=symbol_expr;
      assignment.rhs() = new_symbol.value;
      assignment.add_source_location() = size_source_location;

      // store the code
      clean_code.push_back(declaration);
      clean_code.push_back(assignment);

      // fix type
      size=symbol_expr;
    }
  }
}

void c_typecheck_baset::typecheck_vector_type(typet &type)
{
  // This turns the type with ID_frontend_vector into the type
  // with ID_vector; the difference is that the latter has
  // a constant as size, which we establish now.
  exprt size = static_cast<const exprt &>(type.find(ID_size));
  const source_locationt source_location = size.find_source_location();

  typecheck_expr(size);

  typet subtype = to_type_with_subtype(type).subtype();
  typecheck_type(subtype);

  // we are willing to combine 'vector' with various
  // other types, but not everything!

  if(subtype.id()!=ID_signedbv &&
     subtype.id()!=ID_unsignedbv &&
     subtype.id()!=ID_floatbv &&
     subtype.id()!=ID_fixedbv)
  {
    throw errort().with_location(source_location)
      << "cannot make a vector of subtype " << to_string(subtype);
  }

  make_constant_index(size);

  mp_integer s;
  if(to_integer(to_constant_expr(size), s))
  {
    throw errort().with_location(source_location)
      << "failed to convert constant: " << size.pretty();
  }

  if(s<=0)
  {
    throw errort().with_location(source_location)
      << "vector size must be positive, "
         "but got "
      << s;
  }

  // the subtype must have constant size
  auto sub_size_expr_opt = size_of_expr(subtype, *this);

  if(!sub_size_expr_opt.has_value())
  {
    throw errort().with_location(source_location)
      << "failed to determine size of vector base type '" << to_string(subtype)
      << "'";
  }

  simplify(sub_size_expr_opt.value(), *this);

  const auto sub_size = numeric_cast<mp_integer>(sub_size_expr_opt.value());

  if(!sub_size.has_value())
  {
    throw errort().with_location(source_location)
      << "failed to determine size of vector base type '" << to_string(subtype)
      << "'";
  }

  if(*sub_size == 0)
  {
    throw errort().with_location(source_location)
      << "type had size 0: '" << to_string(subtype) << "'";
  }

  // adjust by width of base type
  if(s % *sub_size != 0)
  {
    throw errort().with_location(source_location)
      << "vector size (" << s << ") expected to be multiple of base type size ("
      << *sub_size << ")";
  }

  s /= *sub_size;

  // produce the type with ID_vector
  vector_typet new_type(
    c_index_type(), subtype, from_integer(s, signed_size_type()));
  new_type.size().add_source_location() = source_location;
  type = new_type.with_source_location(source_location);
}

/// Whether \p a and \p b, which are equal (operator== does not compare
/// comments), also agree in those comments that make a difference to a type:
/// qualifiers, packing and alignment.
/// \param a: a type or a part of one
/// \param b: a type or a part of one, equal to \p a
/// \return true iff the qualifiers, packing and alignment attributes of \p a
///   and \p b and of all their parts are the same
static bool same_type_attributes(const irept &a, const irept &b)
{
  for(const irep_idt &id :
      {ID_C_constant,
       ID_C_volatile,
       ID_C_restricted,
       ID_C_atomic,
       ID_C_packed,
       ID_C_declaration_packed,
       ID_C_transparent_union})
  {
    if(a.get_bool(id) != b.get_bool(id))
      return false;
  }

  for(const irep_idt &id :
      {ID_C_alignment, ID_C_declaration_alignment, ID_C_pragma_pack})
  {
    if(a.find(id) != b.find(id))
      return false;
  }

  const irept::subt &a_sub = a.get_sub();
  const irept::subt &b_sub = b.get_sub();
  PRECONDITION(a_sub.size() == b_sub.size());
  for(std::size_t i = 0; i < a_sub.size(); ++i)
  {
    if(!same_type_attributes(a_sub[i], b_sub[i]))
      return false;
  }

  for(const auto &named_sub : a.get_named_sub())
  {
    if(
      !irept::is_comment(named_sub.first) &&
      !same_type_attributes(named_sub.second, b.find(named_sub.first)))
    {
      return false;
    }
  }

  return true;
}

/// Widen \p alignment to the least common multiple of itself and
/// \p other_alignment, if both of them are non-nil. If exactly one of them is
/// non-nil, set \p alignment to that value; if both are nil, leave \p alignment
/// unchanged.
/// \pre Both alignments, when present, are positive powers of two (as enforced
///   by c_typecheck_baset::typecheck_type). Under that precondition the least
///   common multiple is simply the maximum of the two values, which is what
///   this computes.
static void combine_alignments(exprt &alignment, const exprt &other_alignment)
{
  if(other_alignment.is_nil())
    return;
  else if(alignment.is_nil())
    alignment = other_alignment;
  else if(other_alignment.id() == ID_default)
  {
    // __attribute__((aligned)) requests the target's maximum alignment, which
    // we do not determine (see padding.cpp), so retain any explicit value
    return;
  }
  else if(alignment.id() == ID_default)
    alignment = other_alignment;
  else
  {
    // Both alignments have already been through typecheck_type, so they are
    // constants that convert to an mp_integer; a conversion failure would be a
    // logic error rather than a user-facing problem, hence CHECK_RETURN.
    const auto alignment_value = numeric_cast<mp_integer>(alignment);
    CHECK_RETURN(alignment_value.has_value());
    const auto other_value = numeric_cast<mp_integer>(other_alignment);
    CHECK_RETURN(other_value.has_value());

    // Powers of two are totally ordered by divisibility, so their least common
    // multiple is simply the larger of the two values.
    INVARIANT(
      is_power_of_two(*alignment_value) && is_power_of_two(*other_value),
      "alignments are positive powers of two");

    if(*alignment_value < *other_value)
      alignment = other_alignment;
  }
}

void c_typecheck_baset::typecheck_compound_type(struct_union_typet &type)
{
  // These get replaced by symbol types later.
  irep_idt identifier;

  bool have_body=type.find(ID_components).is_not_nil();

  c_qualifierst original_qualifiers(type);

  // the type symbol, which may get re-used in other declarations, must not
  // carry any qualifiers (other than transparent_union, which isn't really a
  // qualifier)
  c_qualifierst remove_qualifiers;
  remove_qualifiers.is_transparent_union =
    original_qualifiers.is_transparent_union;
  remove_qualifiers.write(type);

  // Packing and alignment attributes between the keyword and the opening
  // brace, or following the closing brace, of a definition are attributes of
  // the struct/union type (see mark_type_attributes in parser_static.inc).
  // Those in any other position of the declaration apply to the declared
  // entity.
  bool declaration_packed = type.get_bool(ID_C_declaration_packed);
  exprt declaration_alignment = declaration_alignment_of(type);
  type.remove(ID_C_declaration_packed);
  type.remove(ID_C_declaration_alignment);

  // Visual Studio, however, also applies __declspec(align(n)) in any other
  // position of a declaration that defines a struct/union to the type being
  // defined, unless a declspec in one of the above positions already sets its
  // alignment, e.g., __declspec(align(8)) struct S { char c; } *p; aligns both
  // struct S and p.
  if(
    have_body && declaration_alignment.is_not_nil() &&
    alignment_of(type).is_nil() &&
    config.ansi_c.mode == configt::ansi_ct::flavourt::VISUAL_STUDIO)
  {
    type.set(ID_C_alignment, declaration_alignment);
  }

  // Attributes between the keyword and the tag of a declaration without body
  // are ignored by GCC. Clang, however, applies them to the type when it is
  // not complete yet, i.e., they take effect when the type is defined later on
  // (and Clang warns that they are ignored otherwise).
  const bool is_clang = config.ansi_c.mode == configt::ansi_ct::flavourt::CLANG;
  bool incomplete_type_packed = false;
  exprt incomplete_type_alignment = nil_exprt{};
  if(!have_body)
  {
    if(is_clang)
    {
      incomplete_type_packed = type.get_bool(ID_C_packed);
      incomplete_type_alignment = alignment_of(type);
    }
    type.remove(ID_C_packed);
    type.remove(ID_C_alignment);
  }

  // Record the attributes that a declaration without body applies to the
  // incomplete type \p symbol_type.
  const auto apply_incomplete_type_attributes =
    [&incomplete_type_packed, &incomplete_type_alignment](typet &symbol_type)
  {
    if(incomplete_type_packed)
      symbol_type.set(ID_C_packed, true);
    if(incomplete_type_alignment.is_not_nil())
    {
      exprt alignment = alignment_of(symbol_type);
      combine_alignments(alignment, incomplete_type_alignment);
      symbol_type.set(ID_C_alignment, alignment);
    }
  };

  if(type.find(ID_tag).is_nil())
  {
    // Anonymous? Must come with body.
    PRECONDITION(have_body);

    // produce symbol
    type_symbolt compound_symbol{irep_idt{}, type, mode};
    compound_symbol.location=type.source_location();

    typecheck_compound_body(to_struct_union_type(compound_symbol.type));

    const anonymous_tag_namet tag_name =
      anonymous_tag_name(type2name(compound_symbol.type, *this));
    compound_symbol.base_name = tag_name.base_name;
    compound_symbol.name = tag_name.identifier;
    identifier=compound_symbol.name;

    // We might already have the same anonymous union/struct,
    // and this is simply ok. Note that the C standard treats
    // these as different types.
    if(symbol_table.symbols.find(identifier)==symbol_table.symbols.end())
    {
      symbolt *new_symbol;
      move_symbol(compound_symbol, new_symbol);
    }
  }
  else
  {
    identifier=type.find(ID_tag).get(ID_identifier);

    // does it exist already?
    symbol_table_baset::symbolst::const_iterator s_it =
      symbol_table.symbols.find(identifier);

    if(s_it==symbol_table.symbols.end())
    {
      // no, add new symbol
      irep_idt base_name=type.find(ID_tag).get(ID_C_base_name);
      type.remove(ID_tag);
      type.set(ID_tag, base_name);

      type_symbolt compound_symbol{identifier, type, mode};
      compound_symbol.base_name=base_name;
      compound_symbol.location=type.source_location();
      compound_symbol.pretty_name=id2string(type.id())+" "+id2string(base_name);

      typet new_type=compound_symbol.type;

      // mark as incomplete
      to_struct_union_type(compound_symbol.type).make_incomplete();
      apply_incomplete_type_attributes(compound_symbol.type);

      symbolt *new_symbol;
      move_symbol(compound_symbol, new_symbol);

      if(have_body)
      {
        typecheck_compound_body(to_struct_union_type(new_type));

        new_symbol->type.swap(new_type);
      }
    }
    else
    {
      // yes, it exists already
      if(
        s_it->second.type.id() == type.id() &&
        to_struct_union_type(s_it->second.type).is_incomplete())
      {
        // Maybe we got a body now.
        if(have_body)
        {
          irep_idt base_name=type.find(ID_tag).get(ID_C_base_name);
          type.remove(ID_tag);
          type.set(ID_tag, base_name);

          // attributes that earlier declarations without body applied to the
          // type (see above)
          const typet &incomplete_type = s_it->second.type;
          if(incomplete_type.get_bool(ID_C_packed))
            type.set(ID_C_packed, true);
          exprt alignment = alignment_of(type);
          combine_alignments(alignment, alignment_of(incomplete_type));
          if(alignment.is_not_nil())
            type.set(ID_C_alignment, alignment);

          typecheck_compound_body(type);
          symbol_table.get_writeable_ref(s_it->first).type.swap(type);
        }
        else
        {
          apply_incomplete_type_attributes(
            symbol_table.get_writeable_ref(s_it->first).type);
        }
      }
      else if(s_it->second.type.id() != type.id())
      {
        throw errort().with_location(type.source_location())
          << "redefinition of '" << s_it->second.pretty_name << "'"
          << " as different kind of tag";
      }
      else if(have_body)
      {
        // C23 6.7.2.3 permits redefining a structure or union in the same
        // scope with the same content: corresponding members have the same
        // names, the same (not merely compatible) types, and the same
        // alignment specifiers and bit-field widths (N3037).
        if(config.ansi_c.c_standard < configt::ansi_ct::c_standardt::C23)
        {
          throw errort().with_location(type.source_location())
            << "redefinition of body of '" << s_it->second.pretty_name << "'";
        }

        irep_idt base_name = type.find(ID_tag).get(ID_C_base_name);
        type.remove(ID_tag);
        type.set(ID_tag, base_name);

        typecheck_compound_body(type);

        // type checking the body may have added symbols
        const symbolt &previous = lookup(identifier);
        if(type != previous.type || !same_type_attributes(type, previous.type))
        {
          throw errort().with_location(type.source_location())
            << "redefinition of body of '" << previous.pretty_name
            << "' differs from the previous definition";
        }
      }
    }
  }

  typet tag_type;

  if(type.id() == ID_union)
    tag_type = union_tag_typet(identifier);
  else if(type.id() == ID_struct)
    tag_type = struct_tag_typet(identifier);
  else
    UNREACHABLE;

  tag_type.add_source_location() = type.source_location();
  type.swap(tag_type);

  original_qualifiers.write(type);

  // the attributes of the declared entity
  if(declaration_packed)
    type.set(ID_C_packed, true);
  if(declaration_alignment.is_not_nil())
    type.set(ID_C_declaration_alignment, declaration_alignment);
}

void c_typecheck_baset::typecheck_compound_body(
  struct_union_typet &type)
{
  struct_union_typet::componentst &components=type.components();

  struct_union_typet::componentst old_components;
  old_components.swap(components);

  // We get these as declarations!
  for(auto &decl : old_components)
  {
    // the arguments are member declarations or static assertions
    PRECONDITION(decl.id() == ID_declaration);

    ansi_c_declarationt &declaration=
      to_ansi_c_declaration(static_cast<exprt &>(decl));

    if(declaration.get_is_static_assert())
    {
      struct_union_typet::componentt new_component;
      new_component.id(ID_static_assert);
      new_component.add_source_location()=declaration.source_location();
      PRECONDITION(declaration.operands().size() == 2);
      new_component.operands().swap(declaration.operands());
      components.push_back(new_component);
    }
    else
    {
      // do first half of type
      typecheck_type(declaration.type());
      already_typechecked_typet::make_already_typechecked(declaration.type());

      for(const auto &declarator : declaration.declarators())
      {
        struct_union_typet::componentt new_component(
          declarator.get_base_name(), declaration.full_type(declarator));

        // There may be a declarator, which we use as location for
        // the component. Otherwise, use location of the declaration.
        const source_locationt source_location =
          declarator.get_name().empty() ? declaration.source_location()
                                        : declarator.source_location();

        new_component.add_source_location() = source_location;
        new_component.set_pretty_name(declarator.get_base_name());

        // the maximum alignment set by #pragma pack(n), as determined by the
        // parser
        const irept &pragma_pack = declaration.find(ID_C_pragma_pack);
        if(pragma_pack.is_not_nil())
          new_component.add(ID_C_pragma_pack) = pragma_pack;

        typecheck_type(new_component.type());
        apply_declaration_alignment(new_component.type(), false);

        // the rules for anonymous members depend on the type and the compiler,
        // just bit fields are accepted everywhere
        if(
          new_component.get_name().empty() &&
          new_component.type().id() != ID_c_bit_field)
        {
          if(config.ansi_c.mode == configt::ansi_ct::flavourt::VISUAL_STUDIO)
          {
            // Visual Studio rejects anything other than a struct or union
            // declaration, but also accepts those when they introduce a tag
            if(
              new_component.type().id() != ID_struct_tag &&
              new_component.type().id() != ID_union_tag)
            {
              throw errort().with_location(source_location)
                << "no members defined";
            }
          }
          else
          {
            // C11 allows an *untagged* struct/union as an anonymous member.
            // -fms-extensions (and MSVC) additionally allow a *tagged*
            // struct/union as an anonymous member, injecting its members
            // and contributing its size -- used throughout the Linux kernel
            // (e.g. `struct __filename_head;` embedded in struct filename).
            // Anything else -- a non-struct/union unnamed member (e.g. a bare
            // `int;`), or a tagged struct/union without -fms-extensions -- is
            // ignored (the GCC/Clang behaviour we preserve).
            const typet &member_type = new_component.type();
            if(
              member_type.id() != ID_struct_tag &&
              member_type.id() != ID_union_tag)
              continue; // not a struct/union: ignore
            const bool is_untagged =
              follow_tag(to_struct_or_union_tag_type(member_type))
                .find(ID_tag)
                .is_nil();
            if(!is_untagged && !config.ansi_c.allow_anonymous_struct_embedding)
              continue; // tagged anonymous member needs -fms-extensions
          }
        }

        if(!is_complete_type(new_component.type()) &&
           (new_component.type().id()!=ID_array ||
            !to_array_type(new_component.type()).is_incomplete()))
        {
          throw errort().with_location(source_location)
            << "incomplete type not permitted here";
        }

        if(new_component.type().id() == ID_empty)
        {
          throw errort().with_location(source_location)
            << "void-typed member not permitted";
        }

        if(
          new_component.type().id() == ID_c_bit_field &&
          to_c_bit_field_type(new_component.type()).get_width() == 0 &&
          !new_component.get_name().empty())
        {
          throw errort().with_location(source_location)
            << "zero-width bit-field with declarator not permitted";
        }

        components.push_back(new_component);
      }
    }
  }

  unsigned anon_member_counter=0;

  // scan for anonymous members, and name them
  for(auto &member : components)
  {
    if(!member.get_name().empty())
      continue;

    member.set_name("$anon"+std::to_string(anon_member_counter++));
    member.set_anonymous(true);
  }

  // scan for duplicate members

  {
    std::unordered_set<irep_idt> members;

    for(const auto &c : components)
    {
      if(!members.insert(c.get_name()).second)
      {
        throw errort().with_location(c.source_location())
          << "duplicate member '" << c.get_name() << '\'';
      }
    }
  }

  // We allow an incomplete array as _last_ member of a struct,
  // C11 6.7.2.1 §18. These are called "flexible array members".
  // Zero-length (a gcc extension) is allowed everywhere.
  // Flexible array members are not allowed in unions in ISO C, but GCC (since
  // version 15, see "Unions with Flexible Array Members" in its manual), Clang
  // (since version 19) and Visual Studio permit them as an extension: the
  // member has size zero, so that the size of a union is that of its other
  // members, and zero if all its members are flexible array members.
  if(type.id() == ID_struct || type.id() == ID_union)
  {
    for(struct_union_typet::componentst::iterator it = components.begin();
        it != components.end();
        it++)
    {
      typet &component_type = it->type();

      if(
        component_type.id() != ID_array ||
        !to_array_type(component_type).is_incomplete())
      {
        continue;
      }

      if(type.id() == ID_struct)
      {
        // needs to be last member
        if(it != --components.end())
        {
          throw errort().with_location(it->source_location())
            << "flexible struct member must be last member";
        }
      }
      else if(
        config.ansi_c.os != configt::ansi_ct::ost::OS_WIN &&
        config.ansi_c.mode != configt::ansi_ct::flavourt::GCC &&
        config.ansi_c.mode != configt::ansi_ct::flavourt::CLANG)
      {
        throw errort().with_location(it->source_location())
          << "flexible array members in a union are a GCC, Clang and "
             "Microsoft extension, and not permitted in ISO C";
      }

      // make it zero-length
      to_array_type(component_type).size() = from_integer(0, c_index_type());
      component_type.set(ID_C_flexible_array_member, true);
    }
  }

  // We may add some minimal padding inside and at
  // the end of structs and
  // as additional member for unions.

  if(type.id()==ID_struct)
    add_padding(to_struct_type(type), *this);
  else if(type.id()==ID_union)
    add_padding(to_union_type(type), *this);

  // finally, check _Static_assert inside the compound
  for(struct_union_typet::componentst::iterator
      it=components.begin();
      it!=components.end();
      ) // no it++
  {
    if(it->id()==ID_static_assert)
    {
      if(config.ansi_c.mode == configt::ansi_ct::flavourt::VISUAL_STUDIO)
      {
        throw errort().with_location(it->source_location())
          << "static_assert not supported in compound body";
      }

      exprt &assertion = to_binary_expr(*it).op0();
      typecheck_expr(assertion);
      typecheck_expr(to_binary_expr(*it).op1());
      assertion = typecast_exprt(assertion, bool_typet());
      make_constant(assertion);

      if(assertion == false)
      {
        throw errort().with_location(it->source_location())
          << "failed _Static_assert";
      }
      else if(assertion != true)
      {
        // should warn/complain
      }

      it=components.erase(it);
    }
    else
      it++;
  }

  // Visual Studio strictly follows the C standard and does not permit empty
  // struct/union declarations
  if(
    components.empty() &&
    config.ansi_c.mode == configt::ansi_ct::flavourt::VISUAL_STUDIO)
  {
    throw errort().with_location(type.source_location())
      << "C requires that a struct or union has at least one member";
  }
}

/// The integer types, in the order of increasing rank, that GCC and Clang use
/// for the enumeration constants and enumerated types whose values cannot be
/// represented as `int` (C23 6.7.2.2). GCC picks the first type with the
/// precision that the values require (c_common_type_for_size in
/// build_enumerator and finish_enum, gcc/c/c-decl.cc), which includes
/// `__int128` on targets that support it; Clang uses at most `long long`, its
/// "largest integer type" (Sema::ActOnEnumBody).
/// \param is_signed: whether to return signed types
/// \return `long` and `long long`, and with GCC on a 64-bit target `__int128`,
///   with the given signedness
static std::vector<integer_bitvector_typet> wide_enum_types(bool is_signed)
{
  std::vector<integer_bitvector_typet> result;
  if(is_signed)
  {
    result.push_back(signed_long_int_type());
    result.push_back(signed_long_long_int_type());
  }
  else
  {
    result.push_back(unsigned_long_int_type());
    result.push_back(unsigned_long_long_int_type());
  }

  // GCC supports __int128 on 64-bit targets only
  if(
    config.ansi_c.mode == configt::ansi_ct::flavourt::GCC &&
    config.ansi_c.long_int_width >= 64)
  {
    if(is_signed)
      result.push_back(gcc_signed_int128_type());
    else
      result.push_back(gcc_unsigned_int128_type());
  }

  return result;
}

typet c_typecheck_baset::enum_constant_type(
  const mp_integer &value,
  const typet &type) const
{
  // C23 6.7.2.2 uses int for a value given as "= value" that is representable
  // as int, and for a constant without "= value" that follows one of type
  // int. GCC uses int for any value that is representable as int. Visual
  // Studio always uses int.
  const signedbv_typet int_type = signed_int_type();
  if(
    config.ansi_c.mode == configt::ansi_ct::flavourt::VISUAL_STUDIO ||
    (value >= int_type.smallest() && value <= int_type.largest()))
  {
    return int_type;
  }

  // Otherwise, the type of the given value, or that of the previous constant
  // plus one, ...
  if(can_cast_type<integer_bitvector_typet>(type))
  {
    const auto &integer_type = to_integer_bitvector_type(type);
    if(value >= integer_type.smallest() && value <= integer_type.largest())
      return type;
  }

  // ... unless adding one overflows, in which case C23 uses "a suitably
  // sized" type of the same signedness, which GCC picks from long, long long
  // and __int128.
  for(const auto &candidate : wide_enum_types(type.id() != ID_unsignedbv))
  {
    if(value >= candidate.smallest() && value <= candidate.largest())
      return candidate;
  }

  // there is no type for the enumeration constant
  return typet{ID_nil};
}

bitvector_typet c_typecheck_baset::enum_underlying_type(
  const mp_integer &min_value,
  const mp_integer &max_value,
  bool is_packed,
  const source_locationt &source_location) const
{
  if(config.ansi_c.mode==configt::ansi_ct::flavourt::VISUAL_STUDIO)
  {
    return signed_int_type();
  }

  // We want a signed type if there is a negative value.
  const bool is_signed = min_value < 0;

  if(is_packed)
  {
    // If packed, there are smaller options.
    for(const integer_bitvector_typet &candidate :
        {is_signed ? integer_bitvector_typet{signed_char_type()}
                   : integer_bitvector_typet{unsigned_char_type()},
         is_signed ? integer_bitvector_typet{signed_short_int_type()}
                   : integer_bitvector_typet{unsigned_short_int_type()}})
    {
      if(min_value >= candidate.smallest() && max_value <= candidate.largest())
        return candidate;
    }
  }

  const integer_bitvector_typet int_type =
    is_signed ? integer_bitvector_typet{signed_int_type()}
              : integer_bitvector_typet{unsigned_int_type()};
  if(min_value >= int_type.smallest() && max_value <= int_type.largest())
    return int_type;

  const auto wide_types = wide_enum_types(is_signed);
  for(const auto &candidate : wide_types)
  {
    if(min_value >= candidate.smallest() && max_value <= candidate.largest())
      return candidate;
  }

  // As GCC and Clang do, warn and use the largest integer type; the values
  // wrap around.
  warning().source_location = source_location;
  warning() << "enumeration values exceed range of largest integer" << eom;
  return wide_types.back();
}

/// Determine whether \p type is an enumerated type that has been declared with
/// a fixed underlying type (`enum identifier : type;`), but whose enumerators
/// have not been seen yet.
static bool is_c_enum_declaration_without_enumerators(const typet &type)
{
  return type.id() == ID_c_enum && !to_c_enum_type(type).is_incomplete() &&
         type.find(ID_body).is_nil();
}

void c_typecheck_baset::typecheck_c_enum_underlying_type(typet &type)
{
  typet &underlying_type = type.add_type(ID_enum_underlying_type);
  typecheck_type(underlying_type);

  if(!is_signed_or_unsigned_bitvector(underlying_type))
  {
    throw errort().with_location(type.source_location())
      << "non-integral type '" << underlying_type.get(ID_C_c_type)
      << "' is an invalid underlying type";
  }
}

void c_typecheck_baset::declare_c_enum_with_fixed_underlying_type(
  const irept &tag,
  const typet &underlying_type,
  const source_locationt &source_location)
{
  const irep_idt &identifier = tag.get(ID_identifier);
  const symbolt *existing_symbol = symbol_table.lookup(identifier);

  if(existing_symbol == nullptr)
  {
    // The type is complete, but has no enumerators yet. We store the fixed
    // underlying type to check later declarations and the definition.
    c_enum_typet enum_type{underlying_type};
    enum_type.add(ID_tag) = tag;
    enum_type.add_type(ID_enum_underlying_type) = underlying_type;
    enum_type.add_source_location() = source_location;

    type_symbolt enum_tag_symbol{identifier, enum_type, mode};
    enum_tag_symbol.location = source_location;
    enum_tag_symbol.is_file_local = true;
    enum_tag_symbol.base_name = tag.get(ID_C_base_name);

    symbolt *new_symbol;
    move_symbol(enum_tag_symbol, new_symbol);
    return;
  }

  if(existing_symbol->type.id() != ID_c_enum)
  {
    throw errort().with_location(source_location)
      << "use of tag that does not match previous declaration";
  }

  // C23 6.7.2.2: "If two enum specifiers that include an enum type specifier
  // declare the same type, the underlying types shall be compatible."
  const typet &previous_underlying_type =
    existing_symbol->type.find_type(ID_enum_underlying_type);

  if(previous_underlying_type.is_nil())
  {
    throw errort().with_location(source_location)
      << "enum declared both with and without fixed underlying type";
  }

  // Compatible integer types are the same type, which for distinct types of
  // the same width (e.g., long and long long) only the C type tells.
  if(
    previous_underlying_type != underlying_type ||
    previous_underlying_type.get(ID_C_c_type) !=
      underlying_type.get(ID_C_c_type))
  {
    throw errort().with_location(source_location)
      << "enum underlying type '" << to_string(underlying_type)
      << "' is incompatible with previous declaration ('"
      << to_string(previous_underlying_type) << "')";
  }
}

/// Give the enumeration constant \p identifier in \p symbol_table the
/// enumerated type \p enum_tag_type, with value \p value.
/// \param symbol_table: symbol table containing the enumeration constant
/// \param identifier: identifier of the enumeration constant
/// \param enum_tag_type: the enumerated type
/// \param value: the value as a bit-vector representation for the underlying
///   type of \p enum_tag_type
static void set_enumerated_type(
  symbol_table_baset &symbol_table,
  const irep_idt &identifier,
  const c_enum_tag_typet &enum_tag_type,
  const irep_idt &value)
{
  symbolt &constant = symbol_table.get_writeable_ref(identifier);
  constant.type = enum_tag_type;
  constant.value = constant_exprt{value, enum_tag_type};
}

void c_typecheck_baset::typecheck_c_enum_type(typet &type)
{
  // These come with the declarations
  // of the enum constants as operands.

  exprt &as_expr=static_cast<exprt &>(static_cast<irept &>(type));
  source_locationt source_location=type.source_location();

  // We allow empty enums in the grammar to get better
  // error messages.
  if(as_expr.operands().empty())
  {
    throw errort().with_location(source_location) << "empty enum";
  }

  const bool have_underlying_type =
    type.find_type(ID_enum_underlying_type).is_not_nil();

  // A GCC mode attribute in the enum specifier, see move_enum_mode_attribute
  // in parser_static.inc.
  const irep_idt gcc_mode = type.get(ID_gcc_attribute_mode);
  type.remove(ID_gcc_attribute_mode);
  if(!gcc_mode.empty() && have_underlying_type)
  {
    warning().source_location = source_location;
    warning() << "mode attribute ignored for an enumeration with a fixed "
              << "underlying type" << eom;
  }

  if(have_underlying_type)
  {
    typecheck_c_enum_underlying_type(type);

    // C23 6.7.2.2: an enumerated type with a fixed underlying type is complete
    // once its enum type specifier ends, so declare the tag before the
    // enumerators, which may use it (e.g., in sizeof).
    if(type.find(ID_tag).is_not_nil())
    {
      declare_c_enum_with_fixed_underlying_type(
        type.find(ID_tag),
        type.find_type(ID_enum_underlying_type),
        source_location);
    }
  }

  // enums start at zero;
  // we also track min and max to find a nice base type
  mp_integer value=0, min_value=0, max_value=0;

  // Without fixed underlying type: the type of the previous enumeration
  // constant (C23 6.7.2.2).
  typet previous_constant_type = typet{ID_nil};

  std::vector<c_enum_typet::c_enum_membert> enum_members;
  enum_members.reserve(as_expr.operands().size());

  // We need to determine a width, and a signedness
  // to obtain an 'underlying type'.
  // We just do int, but gcc might pick smaller widths
  // if the type is marked as 'packed'.
  // gcc/clang may also pick a larger width. Visual Studio doesn't.

  for(auto &op : as_expr.operands())
  {
    ansi_c_declarationt &declaration=to_ansi_c_declaration(op);
    exprt &v=declaration.declarator().value();

    // the type of the integer constant expression that gives the value, or
    // that of the previous constant plus one
    typet value_type = previous_constant_type;

    if(v.is_not_nil()) // value given?
    {
      exprt tmp_v=v;
      typecheck_expr(tmp_v);
      // C23 constexpr objects are integer constant expressions (C23 6.6p8)
      replace_constexpr_objects(tmp_v);
      // Convert a value of enumerated type, such as an enumeration constant,
      // to the underlying type, which is compatible with it, so that it
      // simplifies to an integer constant.
      if(tmp_v.type().id() == ID_c_enum_tag)
      {
        const c_enum_typet &c_enum_type =
          follow_tag(to_c_enum_tag_type(tmp_v.type()));
        if(!c_enum_type.is_incomplete())
          tmp_v = typecast_exprt{tmp_v, c_enum_type.underlying_type()};
      }
      value_type = tmp_v.type();
      // GCC's `a ? : b` is kept as a side effect for once-only evaluation;
      // in this constant context there are no side effects, so lower it to
      // an if-expression that the simplifier below can fold.
      lower_gcc_conditional_expressions(tmp_v);
      add_rounding_mode(tmp_v);
      simplify(tmp_v, *this);
      if(tmp_v == true)
        value=1;
      else if(tmp_v == false)
        value=0;
      else if(
        tmp_v.is_constant() && !to_integer(to_constant_expr(tmp_v), value))
      {
      }
      else
      {
        throw errort().with_location(v.source_location())
          << "enum is not a constant";
      }
    }

    typet constant_type;

    if(have_underlying_type)
    {
      constant_type = type.find_type(ID_enum_underlying_type);
      const auto &tmp = to_integer_bitvector_type(constant_type);

      if(value < tmp.smallest() || value > tmp.largest())
      {
        throw errort().with_location(v.source_location())
          << "enumerator value is not representable in the underlying type '"
          << constant_type.get(ID_C_c_type) << "'";
      }
    }
    else
    {
      constant_type = enum_constant_type(value, value_type);
      if(constant_type.is_nil())
      {
        // Only the implicit value of a constant without "= value", the
        // previous value plus one, can exceed all types.
        INVARIANT(v.is_nil(), "a given value is representable in its own type");
        const auto largest_type =
          wide_enum_types(value_type.id() != ID_unsignedbv).back();
        const source_locationt &location =
          declaration.declarator().source_location();
        if(config.ansi_c.mode == configt::ansi_ct::flavourt::GCC)
        {
          throw errort().with_location(location)
            << "overflow in enumeration values";
        }
        // Clang warns and wraps around.
        warning().source_location = location;
        warning() << "incremented enumerator value " << value
                  << " is not representable in the largest integer type" << eom;
        constant_type = largest_type;
        value = bvrep2integer(
          integer2bvrep(value, largest_type.get_width()),
          largest_type.get_width(),
          largest_type.id() == ID_signedbv);
      }
      previous_constant_type = constant_type;
    }

    if(value < min_value)
      min_value = value;
    if(value > max_value)
      max_value = value;

    v=from_integer(value, constant_type);

    declaration.type()=constant_type;
    typecheck_declaration(declaration);

    irep_idt base_name=
      declaration.declarator().get_base_name();

    irep_idt identifier=
      declaration.declarator().get_name();

    // C23 6.7.2.2: with a fixed underlying type, the enumeration constants
    // have the enumerated type, also within the enumerator list. An anonymous
    // enumeration gets its tag only once all enumerators are known.
    if(have_underlying_type && type.find(ID_tag).is_not_nil())
    {
      set_enumerated_type(
        symbol_table,
        identifier,
        c_enum_tag_typet{type.find(ID_tag).get(ID_identifier)},
        integer2bvrep(value, to_bitvector_type(constant_type).get_width()));
    }

    // store
    c_enum_typet::c_enum_membert member;
    member.set_identifier(identifier);
    member.set_base_name(base_name);
    // Note: The value will be correctly set to a bv type when we know
    // the width of the bitvector
    member.set_value(integer2string(value));
    enum_members.push_back(member);

    // produce value for next constant
    ++value;
  }

  // Remove these now; we add them to the
  // c_enum symbol later.
  as_expr.operands().clear();

  bool is_packed=type.get_bool(ID_C_packed);

  // We use a subtype to store the underlying type.
  bitvector_typet underlying_type(ID_nil);

  if(have_underlying_type)
  {
    underlying_type =
      to_bitvector_type(type.find_type(ID_enum_underlying_type));
  }
  else if(!gcc_mode.empty())
  {
    const std::string mode = id2string(normalize_gcc_mode(gcc_mode));
    // As in GCC (finish_enum in gcc/c/c-decl.cc), the mode determines the
    // width, and the type is unsigned unless an enumerator is negative.
    auto mode_type = gcc_integer_mode_type(mode, min_value < 0);
    if(!mode_type.has_value())
    {
      // GCC rejects modes that are not integer modes, or that it does not
      // know
      if(gcc_mode_type(mode, signed_int_type()).has_value())
      {
        throw errort().with_location(source_location)
          << "attribute mode '" << gcc_mode
          << "' applied to inappropriate type";
      }
      else
      {
        throw errort().with_location(source_location)
          << "unknown machine mode '" << gcc_mode << "'";
      }
    }
    if(min_value < mode_type->smallest() || max_value > mode_type->largest())
    {
      throw errort().with_location(source_location)
        << "specified mode too small for enumerated values";
    }
    underlying_type = *mode_type;
  }
  else
  {
    underlying_type =
      enum_underlying_type(min_value, max_value, is_packed, source_location);
  }

  // Get the width to make the values have a bitvector type
  std::size_t width = underlying_type.get_width();
  for(auto &member : enum_members)
  {
    // Note: This is inefficient as it first turns integers to strings
    // and then turns them back to bvrep
    auto value = string2integer(id2string(member.get_value()));
    member.set_value(integer2bvrep(value, width));
  }

  // tag?
  if(type.find(ID_tag).is_nil())
  {
    // None, it's anonymous. We generate a tag.
    std::string anon_identifier="#anon_enum";

    for(const auto &member : enum_members)
    {
      anon_identifier+='$';
      anon_identifier+=id2string(member.get_base_name());
      anon_identifier+='=';
      anon_identifier+=id2string(member.get_value());
    }

    if(is_packed)
      anon_identifier+="#packed";

    type.add(ID_tag).set(ID_identifier, anon_identifier);
  }

  irept &tag=type.add(ID_tag);
  irep_idt base_name=tag.get(ID_C_base_name);
  irep_idt identifier=tag.get(ID_identifier);

  // Put into symbol table
  type_symbolt enum_tag_symbol{identifier, type, mode};
  enum_tag_symbol.location=source_location;
  enum_tag_symbol.is_file_local=true;
  enum_tag_symbol.base_name=base_name;

  enum_tag_symbol.type.add_subtype() = underlying_type;

  // throw in the enum members as 'body'
  to_c_enum_type(enum_tag_symbol.type).members() = std::move(enum_members);

  // is it in the symbol table already?
  symbolt *existing_symbol = symbol_table.get_writeable(identifier);

  if(existing_symbol)
  {
    // Yes.
    const symbolt &symbol = *existing_symbol;

    if(symbol.type.id() != ID_c_enum)
    {
      throw errort().with_location(source_location)
        << "use of tag that does not match previous declaration";
    }

    if(to_c_enum_type(symbol.type).is_incomplete())
    {
      // Ok, overwrite the type in the symbol table.
      // This gives us the members and the subtype.
      existing_symbol->type = enum_tag_symbol.type;
    }
    else if(is_c_enum_declaration_without_enumerators(symbol.type))
    {
      // Declared before with a fixed underlying type, which
      // declare_c_enum_with_fixed_underlying_type checked against ours.
      if(!have_underlying_type)
      {
        throw errort().with_location(source_location)
          << "enum declared with but defined without fixed underlying type";
      }

      existing_symbol->type = enum_tag_symbol.type;
    }
    else
    {
      // We might already have the same anonymous enum, and this is
      // simply ok. Note that the C standard treats these as
      // different types.
      if(!base_name.empty())
      {
        throw errort().with_location(type.source_location())
          << "redeclaration of enum tag";
      }
    }
  }
  else
  {
    symbolt *new_symbol;
    move_symbol(enum_tag_symbol, new_symbol);
  }

  // C23 6.7.2.2: "The enumeration member type upon completion is: int if all
  // the values of the enumeration are representable in an int; or, the
  // enumerated type." GCC does so in all C modes; Visual Studio always uses
  // int.
  const signedbv_typet int_type = signed_int_type();
  if(
    have_underlying_type ||
    (config.ansi_c.mode != configt::ansi_ct::flavourt::VISUAL_STUDIO &&
     (min_value < int_type.smallest() || max_value > int_type.largest())))
  {
    const c_enum_tag_typet enum_tag_type{identifier};
    for(const auto &member :
        to_c_enum_type(symbol_table.lookup_ref(identifier).type).members())
    {
      set_enumerated_type(
        symbol_table,
        member.get_identifier(),
        enum_tag_type,
        member.get_value());
    }
  }

  // We produce a c_enum_tag as the resulting type. The underlying type is
  // kept in the symbol table only, so that this type is the same as that of
  // any other reference to the tag.
  type.id(ID_c_enum_tag);
  type.remove(ID_tag);
  type.remove(ID_enum_underlying_type);
  type.set(ID_identifier, identifier);
}

void c_typecheck_baset::typecheck_c_enum_tag_type(c_enum_tag_typet &type)
{
  // It's just a tag.

  if(type.find(ID_tag).is_nil())
  {
    throw errort().with_location(type.source_location())
      << "anonymous enum tag without members";
  }

  if(type.find(ID_enum_underlying_type).is_not_nil())
  {
    // C23 6.7.2.2: `enum identifier : type;` declares a complete enumerated
    // type with a fixed underlying type.
    typecheck_c_enum_underlying_type(type);
    declare_c_enum_with_fixed_underlying_type(
      type.find(ID_tag),
      type.find_type(ID_enum_underlying_type),
      type.source_location());
    type.remove(ID_enum_underlying_type);
  }

  source_locationt source_location=type.source_location();

  irept &tag=type.add(ID_tag);
  irep_idt base_name=tag.get(ID_C_base_name);
  irep_idt identifier=tag.get(ID_identifier);

  // is it in the symbol table?
  symbol_table_baset::symbolst::const_iterator s_it =
    symbol_table.symbols.find(identifier);

  if(s_it!=symbol_table.symbols.end())
  {
    // Yes.
    const symbolt &symbol=s_it->second;

    if(symbol.type.id() != ID_c_enum)
    {
      throw errort().with_location(source_location)
        << "use of tag that does not match previous declaration";
    }
  }
  else
  {
    // no, add it as an incomplete c_enum
    c_enum_typet new_type(signed_int_type()); // default subtype
    new_type.add(ID_tag)=tag;
    new_type.make_incomplete();

    type_symbolt enum_tag_symbol{identifier, new_type, mode};
    enum_tag_symbol.location=source_location;
    enum_tag_symbol.is_file_local=true;
    enum_tag_symbol.base_name=base_name;

    symbolt *new_symbol;
    move_symbol(enum_tag_symbol, new_symbol);
  }

  // Clean up resulting type
  type.remove(ID_tag);
  type.set_identifier(identifier);
}

void c_typecheck_baset::typecheck_c_bit_field_type(c_bit_field_typet &type)
{
  typecheck_type(type.underlying_type());

  mp_integer i;

  {
    exprt &width_expr=static_cast<exprt &>(type.add(ID_size));

    typecheck_expr(width_expr);
    make_constant_index(width_expr);

    if(to_integer(to_constant_expr(width_expr), i))
    {
      throw errort().with_location(type.source_location())
        << "failed to convert bit field width";
    }

    if(i<0)
    {
      throw errort().with_location(type.source_location())
        << "bit field width is negative";
    }

    type.width(i);
    type.remove(ID_size);
  }

  const typet &underlying_type = type.underlying_type();

  std::size_t sub_width=0;

  if(underlying_type.id() == ID_bool)
  {
    // This is the 'proper' bool.
    sub_width=1;
  }
  else if(
    underlying_type.id() == ID_signedbv ||
    underlying_type.id() == ID_unsignedbv || underlying_type.id() == ID_c_bool)
  {
    sub_width = to_bitvector_type(underlying_type).get_width();
  }
  else if(underlying_type.id() == ID_c_enum_tag)
  {
    // These point to an enum, which has a sub-subtype,
    // which may be smaller or larger than int, and we thus have
    // to check.
    const auto &c_enum_type =
      to_c_enum_type(follow_tag(to_c_enum_tag_type(underlying_type)));

    if(c_enum_type.is_incomplete())
    {
      throw errort().with_location(type.source_location())
        << "bit field has incomplete enum type";
    }

    sub_width = to_bitvector_type(c_enum_type.underlying_type()).get_width();
  }
  else
  {
    throw errort().with_location(type.source_location())
      << "bit field with non-integer type: " << to_string(underlying_type);
  }

  if(i>sub_width)
  {
    throw errort().with_location(type.source_location())
      << "bit field (" << i << " bits) larger than type (" << sub_width
      << " bits)";
  }
}

void c_typecheck_baset::typecheck_typeof_type(typet &type)
{
  // save location
  source_locationt source_location=type.source_location();

  const bool unqualified = type.id() == ID_c_typeof_unqual;

  // retain the qualifiers as is
  c_qualifierst c_qualifiers;
  c_qualifiers.read(type);

  // retain GCC's packed and aligned attributes, as for typedef names
  const bool is_packed = type.get_bool(ID_C_packed);
  const irept alignment = type.find(ID_C_alignment);
  const irept declaration_alignment = type.find(ID_C_declaration_alignment);

  // C23 6.7.3.6p4 and p5: typeof yields the type of its operand and preserves
  // all qualifiers, as GCC's __typeof__ does. Only lvalues have qualified
  // types: the value of an expression that is not an lvalue, such as a cast or
  // a function call, has the unqualified type (C23 6.3.2.1p2, 6.5.5p6, and
  // 6.7.7.4 for the return type).
  bool keep_operand_qualifiers = type.id() == ID_typeof;

  const auto &as_expr = (const exprt &)type;

  if(!as_expr.has_operands())
  {
    typet t=static_cast<const typet &>(type.find(ID_type_arg));
    typecheck_type(t);
    type.swap(t);
  }
  else
  {
    exprt expr = to_unary_expr(as_expr).op();
    typecheck_expr(expr);

    // undo an implicit address-of
    if(expr.id()==ID_address_of &&
       expr.get_bool(ID_C_implicit))
    {
      expr = to_address_of_expr(expr).object();
    }

    // The type checker also marks conditional and comma expressions, and
    // casts to pointer types, as lvalues when their operands are (old GCC
    // extensions); in C, they are not.
    if(
      !expr.get_bool(ID_C_lvalue) || expr.id() == ID_if ||
      expr.id() == ID_comma || expr.id() == ID_typecast)
    {
      keep_operand_qualifiers = false;
    }

    // We use "bool" for the result of relational, equality and logical
    // operators, which have type "int" in C (C11 6.5.3.3, 6.5.8, 6.5.9,
    // 6.5.13, 6.5.14). An object declared as __CPROVER_bool keeps its type.
    if(expr.is_boolean() && !expr.get_bool(ID_C_lvalue))
      type = signed_int_type();
    else
      type.swap(expr.type());

    // the value of an expression of bit-precise integer type may have the
    // type of the value (see bitint_value_type), objects have the type of
    // objects
    if(is_bitint_type(type))
      type = bitint_object_type(type);

    // the alignment of a declaration is not part of the type
    remove_declaration_alignment(type);
  }

  if(keep_operand_qualifiers)
    c_qualifiers += c_qualifierst{type};

  if(unqualified)
  {
    // C23 6.7.3.6p5: typeof_unqual yields the non-atomic unqualified version
    // of the type; an array and its element type are identically qualified
    // (C23 6.2.5p31), so the qualifiers of the element type go as well
    typet *t = &type;
    while(true)
    {
      t->remove(ID_C_constant);
      t->remove(ID_C_volatile);
      t->remove(ID_C_restricted);
      t->remove(ID_C_atomic);
      if(t->id() != ID_array)
        break;
      t = &to_array_type(*t).element_type();
    }
  }

  type.add_source_location() = source_location;
  c_qualifiers.write(type);

  if(is_packed)
    type.set(ID_C_packed, true);
  if(alignment.is_not_nil())
    type.set(ID_C_alignment, alignment);
  if(declaration_alignment.is_not_nil())
    type.set(ID_C_declaration_alignment, declaration_alignment);
}

void c_typecheck_baset::typecheck_typedef_type(typet &type)
{
  const irep_idt &identifier = to_typedef_type(type).get_identifier();

  symbol_table_baset::symbolst::const_iterator s_it =
    symbol_table.symbols.find(identifier);

  if(s_it == symbol_table.symbols.end())
  {
    throw errort().with_location(type.source_location())
      << "typedef symbol '" << identifier << "' not found";
  }

  const symbolt &symbol = s_it->second;

  if(!symbol.is_type)
  {
    throw errort().with_location(type.source_location())
      << "expected type symbol for typedef";
  }

  // overwrite, but preserve (add) any qualifiers and other flags

  c_qualifierst c_qualifiers(type);
  bool is_packed = type.get_bool(ID_C_packed);
  // The alignment of the typedef'd type is that of the symbol; an alignment
  // supplied at the use site (e.g. a struct member declarator) applies to the
  // declared entity.
  const exprt declaration_alignment = declaration_alignment_of(type);

  c_qualifiers += c_qualifierst(symbol.type);
  type = symbol.type;
  c_qualifiers.write(type);

  // Packing is a property of a struct/union definition (recorded with the type
  // symbol, not with its tag type) or of a declared member. A packed attribute
  // on a typedef of any other type, e.g., `typedef int TI
  // __attribute__((packed));` or `typedef struct S __attribute__((packed))
  // TS;`, is ignored by GCC and Clang (with a warning), so the type of the
  // typedef does not retain it -- unless the use site itself requests packing.
  if(is_packed)
    type.set(ID_C_packed, true);
  else
    type.remove(ID_C_packed);

  if(declaration_alignment.is_not_nil())
    type.set(ID_C_declaration_alignment, declaration_alignment);

  // CPROVER extensions
  if(symbol.base_name == CPROVER_PREFIX "rational")
  {
    type=rational_typet();
  }
  else if(symbol.base_name == CPROVER_PREFIX "integer")
  {
    type=integer_typet();
  }
  else if(symbol.base_name == CPROVER_PREFIX "natural")
  {
    type = natural_typet();
  }
  else if(symbol.base_name == CPROVER_PREFIX "real")
  {
    type = real_typet();
  }
}

void c_typecheck_baset::adjust_function_parameter(typet &type) const
{
  if(type.id()==ID_array)
  {
    source_locationt source_location=type.source_location();
    type = pointer_type(to_array_type(type).element_type());
    type.add_source_location()=source_location;
  }
  else if(type.id()==ID_code)
  {
    // see ISO/IEC 9899:1999 page 199 clause 8,
    // may be hidden in typedef
    source_locationt source_location=type.source_location();
    type=pointer_type(type);
    type.add_source_location()=source_location;
  }
  else if(type.id()==ID_KnR)
  {
    // any KnR args without type yet?
    type=signed_int_type(); // the default is integer!
    // no source location
  }
}
