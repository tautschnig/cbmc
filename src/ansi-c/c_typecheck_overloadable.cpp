/*******************************************************************\

Module: ANSI-C Language Type Checking

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Clang's overloadable functions in C,
/// https://clang.llvm.org/docs/AttributeReference.html#overloadable

#include <util/arith_tools.h>
#include <util/c_types.h>
#include <util/config.h>
#include <util/pointer_expr.h>
#include <util/prefix.h>
#include <util/std_types.h>
#include <util/symbol_table_base.h>

#include "c_qualifiers.h"
#include "c_storage_spec.h"
#include "c_typecheck_base.h"
#include "expr2c.h"

#include <algorithm>
#include <optional>

/// \param type: a type
/// \return \p type without top-level qualifiers
static typet unqualified(typet type)
{
  c_qualifierst::clear(type);
  return type;
}

/// Type equality that, unlike irept's, includes the qualifiers of the types
/// that pointer, array and function types are made of, but not those of the
/// types themselves.
/// \param a: a type
/// \param b: another type
/// \return whether \p a and \p b are the same type up to their top-level
///   qualifiers
static bool same_type(const typet &a, const typet &b)
{
  if(a != b)
    return false;

  if(a.id() == ID_pointer || a.id() == ID_array || a.id() == ID_vector)
  {
    const typet &a_sub = to_type_with_subtype(a).subtype();
    const typet &b_sub = to_type_with_subtype(b).subtype();
    return c_qualifierst{a_sub} == c_qualifierst{b_sub} &&
           same_type(a_sub, b_sub);
  }
  else if(a.id() == ID_code)
  {
    const code_typet &a_code = to_code_type(a);
    const code_typet &b_code = to_code_type(b);
    if(!same_type(a_code.return_type(), b_code.return_type()))
      return false;
    for(std::size_t i = 0; i < a_code.parameters().size(); ++i)
    {
      if(!same_type(
           a_code.parameters()[i].type(), b_code.parameters()[i].type()))
      {
        return false;
      }
    }
  }

  return true;
}

/// \param type: type of a parameter
/// \return whether the parameter has Clang's pass_object_size or
///   pass_dynamic_object_size attribute
static bool has_pass_object_size(const typet &type)
{
  return type.find(ID_C_pass_object_size).is_not_nil();
}

/// \param code_type: type of a function
/// \return whether a parameter of the function has Clang's pass_object_size
///   or pass_dynamic_object_size attribute
static bool has_pass_object_size_parameter(const code_typet &code_type)
{
  return std::any_of(
    code_type.parameters().begin(),
    code_type.parameters().end(),
    [](const code_typet::parametert &parameter)
    { return has_pass_object_size(parameter.type()); });
}

std::vector<irep_idt> c_typecheck_baset::typecheck_clang_function_attributes(
  const c_storage_spect &spec,
  symbolt &symbol)
{
  code_typet &code_type = to_code_type(symbol.type);

  if(spec.has_unsupported_enable_if)
  {
    error().source_location = symbol.location;
    error() << "enable_if attribute of '" << symbol.base_name
            << "' with a condition other than a non-zero integer constant is "
            << "not supported" << eom;
    throw 0;
  }

  for(auto &parameter : code_type.parameters())
  {
    if(!has_pass_object_size(parameter.type()))
      continue;

    // the type of __builtin_object_size, 0 to 3
    irept &pass_object_size = parameter.type().add(ID_C_pass_object_size);
    exprt &object_size_type =
      static_cast<exprt &>(pass_object_size.add(ID_size));
    typecheck_expr(object_size_type);
    implicit_typecast(object_size_type, signed_int_type());
    make_constant(object_size_type);
    const auto value = numeric_cast<mp_integer>(object_size_type);
    if(!value.has_value() || *value < 0 || *value > 3)
    {
      error().source_location = symbol.location;
      error() << pass_object_size.id() << " attribute of '" << symbol.base_name
              << "' requires a constant 0, 1, 2 or 3" << eom;
      throw 0;
    }
  }

  if(spec.is_unavailable)
    code_type.set(ID_C_unavailable, true);
  if(!spec.enable_if_conditions.empty())
    code_type.add(ID_C_enable_if).get_sub() = spec.enable_if_conditions;

  if(!spec.is_overloadable)
    return {};

  if(!spec.asm_label.empty() || !spec.alias.empty())
  {
    error().source_location = symbol.location;
    error() << "overloadable function '" << symbol.base_name
            << "' with an asm label or alias is not supported" << eom;
    throw 0;
  }

  code_type.set(ID_C_overloadable, true);

  const irep_idt plain_name = symbol.name;
  symbol.name =
    mangle_overloadable_function(symbol, spec.is_static && !spec.is_extern);
  // as for asm labels, the base name is the name, so that the base name is a
  // suffix of the name (symbolt::is_well_formed)
  symbol.pretty_name = symbol.base_name;
  symbol.base_name = symbol.name;
  overloadable_functions[plain_name].insert(symbol.name);

  // The body refers to the parameters by the names that the parser gave
  // them, which are those of any function with the same identifier.
  std::vector<irep_idt> renamed_parameters;
  if(symbol.value.is_not_nil())
  {
    for(const auto &parameter : code_type.parameters())
    {
      const irep_idt &base_name = parameter.get_base_name();
      if(base_name.empty())
        continue;

      const irep_idt old_name =
        id2string(plain_name) + "::" + id2string(base_name);
      if(!asm_label_map
            .emplace(
              old_name, id2string(symbol.name) + "::" + id2string(base_name))
            .second)
      {
        error().source_location = symbol.location;
        error() << "overloadable function '" << plain_name
                << "' whose parameter '" << base_name << "' is renamed is "
                << "not supported" << eom;
        throw 0;
      }
      renamed_parameters.push_back(old_name);
    }
  }

  return renamed_parameters;
}

/// Mangling of C types following the Itanium C++ ABI (5.1, "External Names
/// (a.k.a. Mangling)"), with its substitutions of repeated types, as Clang
/// does for overloadable functions.
class overloadable_manglert
{
public:
  overloadable_manglert(
    const namespacet &_ns,
    const source_locationt &_source_location,
    messaget &_log)
    : ns(_ns), source_location(_source_location), log(_log)
  {
  }

  /// \param type: a type
  /// \return the mangled \p type, using and adding substitution candidates
  std::string mangle(const typet &type)
  {
    const std::string key = expand(type);
    if(const auto builtin = builtin_type(type))
      return *builtin;

    const auto seen = std::find(candidates.begin(), candidates.end(), key);
    if(seen != candidates.end())
      return substitution(static_cast<std::size_t>(seen - candidates.begin()));

    std::string result;
    const std::string qualifiers = cv_qualifiers(type);
    if(!qualifiers.empty())
      result = qualifiers + mangle(unqualified(type));
    else
      result = mangle_unqualified(type);

    candidates.push_back(key);
    return result;
  }

  /// \param code_type: a function type
  /// \return the mangled parameter types of \p code_type (Itanium's
  ///   \<bare-function-type\>), each followed by Clang's mangling of a
  ///   pass_object_size attribute
  std::string mangle_parameters(const code_typet &code_type)
  {
    std::string result;
    for(const auto &parameter : code_type.parameters())
    {
      result += mangle(unqualified(parameter.type()));

      const irept &pass_object_size =
        parameter.type().find(ID_C_pass_object_size);
      if(pass_object_size.is_not_nil())
      {
        // a vendor qualifier, U17pass_object_size1 or
        // U25pass_dynamic_object_size0 (Clang's CXXNameMangler)
        const std::string name =
          id2string(pass_object_size.id()) +
          integer2string(object_size_type(pass_object_size));
        result += "U" + std::to_string(name.size()) + name;
      }
    }

    if(code_type.has_ellipsis())
      result += "z";
    else if(code_type.parameters().empty())
      result += "v";

    return result;
  }

  /// \param constant: an integer constant
  /// \return the mangled literal (Itanium's \<expr-primary\>)
  std::string mangle_literal(const exprt &constant)
  {
    const auto value = numeric_cast<mp_integer>(constant);
    const auto type = builtin_type(constant.type());
    if(!value.has_value() || !type.has_value())
      unsupported(constant.type());
    const std::string digits =
      *value < 0 ? "n" + integer2string(-*value) : integer2string(*value);
    return "L" + *type + digits + "E";
  }

private:
  const namespacet &ns;
  const source_locationt &source_location;
  messaget &log;
  /// the expanded manglings of the substitution candidates seen so far
  std::vector<std::string> candidates;

  [[noreturn]] void unsupported(const typet &type)
  {
    log.error().source_location = source_location;
    log.error() << "overloadable function with a parameter of type '"
                << type2c(type, ns) << "' is not supported" << messaget::eom;
    throw 0;
  }

  /// \param pass_object_size: the attribute, whose argument has been type
  ///   checked by typecheck_clang_function_attributes
  /// \return the attribute's argument, the type of __builtin_object_size
  static mp_integer object_size_type(const irept &pass_object_size)
  {
    return numeric_cast_v<mp_integer>(to_constant_expr(
      static_cast<const exprt &>(pass_object_size.find(ID_size))));
  }

  static std::string substitution(std::size_t index)
  {
    // S_, S0_, ..., S9_, SA_, ..., SZ_, S10_, ...
    if(index == 0)
      return "S_";
    std::size_t number = index - 1;
    std::string digits;
    do
    {
      const std::size_t digit = number % 36;
      digits.insert(
        digits.begin(),
        static_cast<char>(digit < 10 ? '0' + digit : 'A' + (digit - 10)));
      number /= 36;
    } while(number != 0);
    return "S" + digits + "_";
  }

  static std::string source_name(const irep_idt &name)
  {
    return std::to_string(name.size()) + id2string(name);
  }

  static std::string cv_qualifiers(const typet &type)
  {
    const c_qualifierst qualifiers{type};
    std::string result;
    if(qualifiers.is_restricted)
      result += "r";
    if(qualifiers.is_volatile)
      result += "V";
    if(qualifiers.is_constant)
      result += "K";
    return result;
  }

  /// \return the mangling of a builtin type, which is not a substitution
  ///   candidate, or an empty optional for other types
  std::optional<std::string> builtin_type(const typet &type)
  {
    if(!cv_qualifiers(type).empty())
      return {};

    const irep_idt &c_type = type.get(ID_C_c_type);

    if(type.id() == ID_empty)
      return "v";
    else if(type.id() == ID_c_bool)
      return "b";
    else if(type.id() == ID_signedbv || type.id() == ID_unsignedbv)
    {
      const bool is_signed = type.id() == ID_signedbv;
      if(c_type == ID_char)
        return "c";
      else if(c_type == ID_signed_char)
        return "a";
      else if(c_type == ID_unsigned_char)
        return "h";
      else if(c_type == ID_signed_short_int)
        return "s";
      else if(c_type == ID_unsigned_short_int)
        return "t";
      else if(c_type == ID_signed_int)
        return "i";
      else if(c_type == ID_unsigned_int)
        return "j";
      else if(c_type == ID_signed_long_int)
        return "l";
      else if(c_type == ID_unsigned_long_int)
        return "m";
      else if(c_type == ID_signed_long_long_int)
        return "x";
      else if(c_type == ID_unsigned_long_long_int)
        return "y";
      else if(c_type == ID_signed_int128)
        return "n";
      else if(c_type == ID_unsigned_int128)
        return "o";
      else if(
        c_type == ID_wchar_t || c_type == ID_char16_t || c_type == ID_char32_t)
      {
        // typedefs of integer types in C
        const std::size_t width = to_bitvector_type(type).get_width();
        if(width == config.ansi_c.short_int_width)
          return is_signed ? "s" : "t";
        else if(width == config.ansi_c.int_width)
          return is_signed ? "i" : "j";
      }
    }
    else if(type.id() == ID_floatbv)
    {
      if(c_type == ID_float)
        return "f";
      else if(c_type == ID_double)
        return "d";
      else if(c_type == ID_long_double)
        return "e";
      else if(c_type == ID_gcc_float16)
        return "DF16_";
    }

    if(
      type.id() == ID_signedbv || type.id() == ID_unsignedbv ||
      type.id() == ID_floatbv || type.id() == ID_bool)
    {
      unsupported(type);
    }

    return {};
  }

  /// \return the name of a struct, union or enumeration type for mangling:
  ///   its tag, or the name of the typedef that names an anonymous one
  irep_idt tag_name(const typet &type)
  {
    const irep_idt &identifier = type.get(ID_identifier);
    const symbolt &tag_symbol = ns.lookup(identifier);
    const irep_idt &tag = tag_symbol.type.get(ID_tag);
    if(!tag.empty() && !has_prefix(id2string(tag), "#anon"))
      return tag;
    const irep_idt &typedef_name = type.get(ID_C_typedef);
    if(!typedef_name.empty())
      return typedef_name;

    // the type may have lost the typedef name, as with transparent unions:
    // use the only typedef of this type
    std::optional<irep_idt> only_typedef;
    for(const auto &entry : ns.get_symbol_table().symbols)
    {
      const symbolt &symbol = entry.second;
      if(symbol.is_type && symbol.is_macro && unqualified(symbol.type) == type)
      {
        if(only_typedef.has_value())
          unsupported(type);
        only_typedef = symbol.base_name;
      }
    }
    if(!only_typedef.has_value())
      unsupported(type);
    return *only_typedef;
  }

  std::string mangle_unqualified(const typet &type)
  {
    if(type.id() == ID_pointer)
      return "P" + mangle(to_pointer_type(type).base_type());
    else if(
      type.id() == ID_struct_tag || type.id() == ID_union_tag ||
      type.id() == ID_c_enum_tag)
    {
      return source_name(tag_name(type));
    }
    else if(type.id() == ID_code)
    {
      const code_typet &code_type = to_code_type(type);
      return "F" + mangle(code_type.return_type()) +
             mangle_parameters(code_type) + "E";
    }
    else if(type.id() == ID_array)
    {
      const array_typet &array_type = to_array_type(type);
      std::string size;
      if(array_type.size().is_not_nil())
      {
        const auto size_int = numeric_cast<mp_integer>(array_type.size());
        if(!size_int.has_value())
          unsupported(type);
        size = integer2string(*size_int);
      }
      return "A" + size + "_" + mangle(array_type.element_type());
    }
    else if(type.id() == ID_complex)
      return "C" + mangle(to_complex_type(type).subtype());
    else
      unsupported(type);
  }

  /// \return the mangling of \p type without substitutions, which identifies
  ///   the type for substitutions
  std::string expand(const typet &type)
  {
    overloadable_manglert expander{ns, source_location, log};
    // the expander's own substitutions are those within type, which are the
    // same for equal types
    return cv_qualifiers(type) + expander.mangle_without_qualifiers(type);
  }

  std::string mangle_without_qualifiers(const typet &type)
  {
    const typet type_without_qualifiers = unqualified(type);
    if(const auto builtin = builtin_type(type_without_qualifiers))
      return *builtin;
    return mangle_unqualified(type_without_qualifiers);
  }
};

std::string c_typecheck_baset::mangle_overloadable_function(
  const symbolt &symbol,
  bool internal_linkage)
{
  overloadable_manglert mangler{*this, symbol.location, *this};
  const code_typet &code_type = to_code_type(symbol.type);
  std::string result = std::string{"_Z"} + (internal_linkage ? "L" : "") +
                       std::to_string(symbol.base_name.size()) +
                       id2string(symbol.base_name);

  // Clang's vendor qualifier for enable_if attributes, with the conditions
  // as template arguments: _Z1fUa9enable_ifILi1EEi
  const irept &enable_if = code_type.find(ID_C_enable_if);
  if(enable_if.is_not_nil())
  {
    result += "Ua9enable_ifI";
    for(const auto &condition : enable_if.get_sub())
      result += mangler.mangle_literal(static_cast<const exprt &>(condition));
    result += "E";
  }

  return result + mangler.mangle_parameters(code_type);
}

namespace
{
/// The implicit conversion sequences that overload resolution compares,
/// coarsened to what goto-cc can rank: the identity conversion is better than
/// any other standard conversion sequence ([over.ics.rank] 3.2.1 of the C++
/// standard), which is better than an ellipsis conversion sequence
/// ([over.ics.rank] 2). goto-cc cannot rank two different non-identity
/// standard conversions against each other.
enum class conversiont
{
  IDENTITY,
  STANDARD,
  ELLIPSIS,
  NOT_VIABLE,
  // Clang's last resort, used only if no function is viable otherwise:
  // conversions between pointers to incompatible types
  INCOMPATIBLE_POINTER,
  // a conversion for which goto-cc does not know whether it is viable
  UNKNOWN
};

struct candidatet
{
  irep_idt name;
  const code_typet *type;
  std::vector<conversiont> conversions;
};

enum class comparisont
{
  BETTER,
  WORSE,
  EQUAL,
  INCOMPARABLE,
  UNKNOWN
};
} // namespace

/// \param expr: an expression
/// \return whether \p expr is a null pointer constant
static bool is_null_pointer_constant(const exprt &expr)
{
  if(expr.id() == ID_typecast && expr.type().id() == ID_pointer)
    return is_null_pointer_constant(to_typecast_expr(expr).op());
  if(!expr.is_constant())
    return false;
  if(expr.type().id() == ID_pointer)
    return to_constant_expr(expr).is_null_pointer();
  return (expr.type().id() == ID_signedbv ||
          expr.type().id() == ID_unsignedbv) &&
         expr.is_zero();
}

/// Classify the implicit conversion of an argument to a parameter type.
/// \param argument: the argument, type checked
/// \param parameter_type: the type of the parameter
/// \return the conversion
static conversiont
classify_conversion(const exprt &argument, const typet &parameter_type)
{
  // lvalue-to-rvalue, array-to-pointer and function-to-pointer conversions
  typet argument_type = unqualified(argument.type());
  if(argument_type.id() == ID_array)
    argument_type = pointer_type(to_array_type(argument_type).element_type());
  else if(argument_type.id() == ID_code)
    argument_type = pointer_type(argument_type);

  const typet parameter = unqualified(parameter_type);

  if(same_type(argument_type, parameter))
    return conversiont::IDENTITY;

  const auto is_arithmetic = [](const typet &type)
  {
    return type.id() == ID_signedbv || type.id() == ID_unsignedbv ||
           type.id() == ID_floatbv || type.id() == ID_c_bool;
  };

  if(is_arithmetic(parameter))
  {
    // arithmetic conversions, and the boolean conversion of pointers
    if(
      is_arithmetic(argument_type) ||
      (parameter.id() == ID_c_bool && argument_type.id() == ID_pointer))
    {
      return conversiont::STANDARD;
    }
    else if(
      argument_type.id() == ID_struct_tag ||
      argument_type.id() == ID_union_tag || argument_type.id() == ID_pointer)
    {
      // Clang: "no known conversion from 'char *' to 'int'"
      return conversiont::NOT_VIABLE;
    }
    else
      return conversiont::UNKNOWN;
  }
  else if(parameter.id() == ID_pointer)
  {
    if(is_null_pointer_constant(argument))
      return conversiont::STANDARD;
    else if(argument_type.id() != ID_pointer)
    {
      // Clang: "no known conversion from 'int' to 'char *'"
      return argument_type.id() == ID_struct_tag ||
                 argument_type.id() == ID_union_tag ||
                 is_arithmetic(argument_type)
               ? conversiont::NOT_VIABLE
               : conversiont::UNKNOWN;
    }

    const typet &from = to_pointer_type(argument_type).base_type();
    const typet &to = to_pointer_type(parameter).base_type();
    const c_qualifierst from_qualifiers{from};
    const c_qualifierst to_qualifiers{to};

    if(unqualified(from) == unqualified(to))
    {
      // a qualification conversion that adds qualifiers to the pointed-to
      // type; others, at deeper levels, are not ranked here
      if(
        from_qualifiers.is_subset_of(to_qualifiers) &&
        same_type(unqualified(from), unqualified(to)))
      {
        return conversiont::STANDARD;
      }
      return conversiont::UNKNOWN;
    }
    else if(to.id() == ID_empty && from.id() != ID_code)
    {
      // a pointer conversion to void *
      return from_qualifiers.is_subset_of(to_qualifiers) ? conversiont::STANDARD
                                                         : conversiont::UNKNOWN;
    }
    else
      return conversiont::INCOMPATIBLE_POINTER;
  }
  else if(parameter.id() == ID_struct_tag || parameter.id() == ID_union_tag)
    return conversiont::NOT_VIABLE;
  else
    return conversiont::UNKNOWN;
}

/// Compare two viable functions as in [over.match.best] of the C++ standard,
/// with Clang's additional rules for functions with enable_if and
/// pass_object_size attributes (clang/lib/Sema/SemaOverload.cpp,
/// isBetterOverloadCandidate).
/// \return whether \p a is better than \p b
static comparisont compare(const candidatet &a, const candidatet &b)
{
  bool better = false, worse = false;

  for(std::size_t i = 0; i < a.conversions.size(); ++i)
  {
    const conversiont ca = a.conversions[i];
    const conversiont cb = b.conversions[i];
    if(ca == cb)
    {
      // different standard conversions are not ranked here
      if(
        ca == conversiont::STANDARD &&
        !same_type(
          unqualified(a.type->parameters()[i].type()),
          unqualified(b.type->parameters()[i].type())))
      {
        return comparisont::UNKNOWN;
      }
    }
    else if(ca < cb)
      better = true;
    else
      worse = true;
  }

  if(better && worse)
    return comparisont::INCOMPARABLE;
  else if(better)
    return comparisont::BETTER;
  else if(worse)
    return comparisont::WORSE;

  // the implicit conversions are the same: a function with an enable_if
  // attribute is better than one without, and if neither or both have one, a
  // function with a pass_object_size parameter is better than one without
  const bool enable_if_a = a.type->find(ID_C_enable_if).is_not_nil();
  const bool enable_if_b = b.type->find(ID_C_enable_if).is_not_nil();
  if(enable_if_a && enable_if_b)
    return comparisont::UNKNOWN; // Clang compares the conditions
  else if(enable_if_a != enable_if_b)
    return enable_if_a ? comparisont::BETTER : comparisont::WORSE;

  const bool pass_object_size_a = has_pass_object_size_parameter(*a.type);
  const bool pass_object_size_b = has_pass_object_size_parameter(*b.type);
  if(pass_object_size_a != pass_object_size_b)
    return pass_object_size_a ? comparisont::BETTER : comparisont::WORSE;

  return comparisont::EQUAL;
}

std::optional<irep_idt>
c_typecheck_baset::plain_function(const irep_idt &identifier) const
{
  // the function may have been renamed by an asm label, as glibc does with
  // _FILE_OFFSET_BITS=64 (open is open64)
  const auto renamed = asm_label_map.find(identifier);
  const irep_idt &name =
    renamed == asm_label_map.end() ? identifier : renamed->second;
  const symbolt *symbol = symbol_table.lookup(name);
  if(symbol != nullptr && symbol->type.id() == ID_code && !symbol->is_type)
    return name;
  return {};
}

irep_idt c_typecheck_baset::resolve_overloaded_call(
  const irep_idt &identifier,
  const std::set<irep_idt> &overloads,
  const side_effect_expr_function_callt &expr)
{
  const exprt::operandst &arguments = expr.arguments();
  const source_locationt &source_location = expr.function().source_location();

  std::vector<irep_idt> names{overloads.begin(), overloads.end()};
  if(const auto plain = plain_function(identifier))
    names.push_back(*plain);

  std::vector<candidatet> viable, incompatible_pointers;
  bool unknown_viability = false;

  for(const auto &name : names)
  {
    const code_typet &code_type = to_code_type(lookup(name).type);
    const auto &parameters = code_type.parameters();
    if(
      arguments.size() < parameters.size() ||
      (arguments.size() > parameters.size() && !code_type.has_ellipsis()))
    {
      continue;
    }

    candidatet candidate{name, &code_type, {}};
    bool not_viable = false, incompatible_pointer = false;
    for(std::size_t i = 0; i < arguments.size(); ++i)
    {
      const conversiont conversion =
        i < parameters.size()
          ? classify_conversion(arguments[i], parameters[i].type())
          : conversiont::ELLIPSIS;
      if(conversion == conversiont::NOT_VIABLE)
        not_viable = true;
      else if(conversion == conversiont::INCOMPATIBLE_POINTER)
        incompatible_pointer = true;
      else if(conversion == conversiont::UNKNOWN)
        unknown_viability = true;
      candidate.conversions.push_back(conversion);
    }

    if(not_viable)
      continue;
    else if(incompatible_pointer)
      incompatible_pointers.push_back(std::move(candidate));
    else
      viable.push_back(std::move(candidate));
  }

  const auto not_supported = [&](const std::string &reason)
  {
    error().source_location = source_location;
    error() << "cannot resolve the call of overloaded function '" << identifier
            << "': " << reason << eom;
    throw 0;
  };

  if(unknown_viability)
    not_supported("an implicit conversion that goto-cc does not rank");

  if(viable.empty())
  {
    if(incompatible_pointers.empty())
    {
      error().source_location = source_location;
      error() << "no matching function for call to '" << identifier << "'"
              << eom;
      throw 0;
    }
    not_supported("only conversions between incompatible pointer types");
  }

  bool unknown = false;
  std::optional<std::size_t> best;
  for(std::size_t i = 0; i < viable.size() && !best.has_value(); ++i)
  {
    bool better_than_all = true;
    for(std::size_t j = 0; j < viable.size(); ++j)
    {
      if(i == j)
        continue;
      const comparisont comparison = compare(viable[i], viable[j]);
      if(comparison == comparisont::UNKNOWN)
        unknown = true;
      if(comparison != comparisont::BETTER)
        better_than_all = false;
    }
    if(better_than_all)
      best = i;
  }

  if(!best.has_value())
  {
    if(unknown)
      not_supported("goto-cc does not rank the viable functions");
    error().source_location = source_location;
    error() << "call to '" << identifier << "' is ambiguous" << eom;
    throw 0;
  }

  const candidatet &chosen = viable[*best];
  if(chosen.type->get_bool(ID_C_unavailable))
  {
    error().source_location = source_location;
    error() << "'" << identifier << "' is unavailable" << eom;
    throw 0;
  }

  return chosen.name;
}

irep_idt c_typecheck_baset::resolve_overloaded_function_designator(
  const irep_idt &identifier,
  const std::set<irep_idt> &overloads,
  const source_locationt &source_location)
{
  std::vector<irep_idt> names{overloads.begin(), overloads.end()};
  if(const auto plain = plain_function(identifier))
    names.push_back(*plain);

  // Clang does not take the address of a function with pass_object_size
  // parameters
  names.erase(
    std::remove_if(
      names.begin(),
      names.end(),
      [this](const irep_idt &name) {
        return has_pass_object_size_parameter(to_code_type(lookup(name).type));
      }),
    names.end());

  if(names.size() != 1)
  {
    error().source_location = source_location;
    error() << "use of overloaded function '" << identifier << "' other than "
            << "in a call is not supported unless only one of the functions "
            << "can have its address taken" << eom;
    throw 0;
  }

  return names.front();
}
