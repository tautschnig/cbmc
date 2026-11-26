/*******************************************************************\

Module: ANSI-C Linking

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// ANSI-C Linking

#include "casting_replace_symbol.h"

#include <util/arith_tools.h>
#include <util/byte_operators.h>
#include <util/c_types.h>
#include <util/pointer_expr.h>
#include <util/std_code.h>
#include <util/std_expr.h>

/// \return true iff \p type is a struct, union, complex, array or vector
///   type: a type that a type cast cannot convert to a type of another kind
static bool is_compound(const typet &type)
{
  return type.id() == ID_struct || type.id() == ID_struct_tag ||
         type.id() == ID_union || type.id() == ID_union_tag ||
         type.id() == ID_complex || type.id() == ID_array ||
         type.id() == ID_vector;
}

/// Reinterpret the bytes of \p value as \p type if either type is a compound
/// type (see \ref is_compound) and the other is not `void`.
static std::optional<exprt>
reinterpret_call_value(const exprt &value, const typet &type)
{
  if(
    value.type() == type || value.type().id() == ID_empty ||
    type.id() == ID_empty || (!is_compound(value.type()) && !is_compound(type)))
  {
    return {};
  }

  return make_byte_extract(value, from_integer(0, c_index_type()), type);
}

std::optional<exprt> reinterpret_call_argument(
  const code_typet &declared_type,
  const code_typet &linked_type,
  std::size_t index,
  const exprt &argument)
{
  // Without a parameter type in the declaration (a declaration without
  // prototype, or the variable arguments of one with an ellipsis), linking
  // did not compare the types, and goto-symex converts the argument.
  if(
    index >= declared_type.parameters().size() ||
    index >= linked_type.parameters().size() ||
    declared_type.parameters()[index].type() ==
      linked_type.parameters()[index].type())
  {
    return {};
  }

  return reinterpret_call_value(
    argument, linked_type.parameters()[index].type());
}

std::optional<exprt> reinterpret_call_result(
  const code_typet &declared_type,
  const exprt &result,
  const typet &type)
{
  // Linking did not compare the return type of an implicit declaration.
  if(declared_type.get_bool(ID_C_incomplete))
    return {};

  return reinterpret_call_value(result, type);
}

bool casting_replace_symbolt::replace(exprt &dest) const
{
  bool result = true; // unchanged

  // first look at type

  const exprt &const_dest(dest);
  if(have_to_replace(const_dest.type()))
    if(!replace_symbolt::replace(dest.type()))
      result = false;

  // now do expression itself

  if(!have_to_replace(dest))
    return result;

  if(dest.id() == ID_side_effect)
  {
    if(auto call = expr_try_dynamic_cast<side_effect_expr_function_callt>(dest))
    {
      if(!have_to_replace(call->function()))
        return replace_symbolt::replace(dest);

      exprt before = dest;
      code_typet type = to_code_type(call->function().type());

      result &= replace_symbolt::replace(call->function());

      const code_typet &linked_type = to_code_type(call->function().type());

      exprt::operandst &arguments = call->arguments();
      for(std::size_t i = 0; i < arguments.size(); ++i)
      {
        result &= replace_symbolt::replace(arguments[i]);

        if(
          auto reinterpreted =
            reinterpret_call_argument(type, linked_type, i, arguments[i]))
        {
          arguments[i] = std::move(*reinterpreted);
          result = false;
        }
      }

      if(type.return_type() != linked_type.return_type())
      {
        // A function declared here with a non-void return type may be defined
        // to return void: keep the declared type, goto conversion then
        // assigns a nondeterministic value if the result is used (see
        // goto_convertt::do_function_call_symbol). Otherwise, convert the
        // result to the declared type.
        if(linked_type.return_type().id() != ID_empty)
        {
          call->type() = linked_type.return_type();
          auto reinterpreted =
            reinterpret_call_result(type, *call, type.return_type());
          if(reinterpreted.has_value())
            dest = std::move(*reinterpreted);
          else
            dest = typecast_exprt(*call, type.return_type());
        }
        result = false;
      }

      return result;
    }
  }
  else if(dest.id() == ID_address_of)
  {
    pointer_typet ptr_type = to_pointer_type(dest.type());

    exprt &object = to_address_of_expr(dest).object();
    expr_mapt::const_iterator it = expr_map.end();
    if(
      object.id() == ID_symbol &&
      bindings.find(to_symbol_expr(object).identifier()) == bindings.end())
    {
      it = expr_map.find(to_symbol_expr(object).identifier());
    }

    if(it != expr_map.end())
    {
      // Take the address of the object as linked, not that of an access to
      // it as declared here (see replace_symbol_expr).
      source_locationt source_location{object.source_location()};
      object = it->second;
      object.add_source_location() = std::move(source_location);
      result = false;
    }
    else
      result &= replace_symbolt::replace(dest);

    address_of_exprt address_of = to_address_of_expr(dest);
    if(address_of.object().type() != ptr_type.base_type())
    {
      to_pointer_type(address_of.type()).base_type() =
        address_of.object().type();
      dest = typecast_exprt{address_of, std::move(ptr_type)};
      result = false;
    }

    return result;
  }

  return replace_symbolt::replace(dest);
}

/// Access \p expr, an object, as an object of type \p type: convert it if
/// that keeps the bits, for pointers and integers of the same width, and
/// reinterpret its bytes otherwise. Either can be assigned to.
static exprt access_as(const exprt &expr, const typet &type)
{
  const auto is_pointer_or_integer = [](const typet &t)
  {
    return t.id() == ID_pointer || t.id() == ID_signedbv ||
           t.id() == ID_unsignedbv;
  };

  if(
    is_pointer_or_integer(expr.type()) && is_pointer_or_integer(type) &&
    to_bitvector_type(expr.type()).get_width() ==
      to_bitvector_type(type).get_width())
  {
    return typecast_exprt{expr, type};
  }

  return make_byte_extract(expr, from_integer(0, c_index_type()), type);
}

bool casting_replace_symbolt::replace_symbol_expr(symbol_exprt &s) const
{
  expr_mapt::const_iterator it = expr_map.find(s.identifier());

  if(it == expr_map.end())
    return true;

  const exprt &e = it->second;

  source_locationt previous_source_location{s.source_location()};
  DATA_INVARIANT_WITH_DIAGNOSTICS(
    previous_source_location.is_not_nil(),
    "front-ends should construct symbol expressions with source locations",
    s.pretty());
  if(s.type().id() == ID_code && e.type().id() != ID_code)
  {
    // A function declared here was linked to an object of the same name (see
    // linkingt::object_overrides_function): as natively, calls and the
    // address of the function use the address of the object.
    const typet function_type = s.type();
    static_cast<exprt &>(s) = dereference_exprt{
      typecast_exprt{address_of_exprt{e}, pointer_type(function_type)}};
  }
  // Array types may differ in their sizes, and an array may be declared as a
  // pointer elsewhere. Otherwise, access the object as the type of this use:
  // the declarations and the definition of an object may differ in pointer
  // types, or in any other way (see linkingt::reinterpret_object_type), and
  // a translation unit accesses the object as it declares it.
  else if(
    e.type() == s.type() || e.type().id() == ID_code ||
    (e.type().id() == ID_array &&
     (s.type().id() == ID_array || s.type().id() == ID_pointer)))
  {
    static_cast<exprt &>(s) = e;
  }
  else
  {
    typet type = s.type();
    static_cast<exprt &>(s) = access_as(e, type);
  }
  s.add_source_location() = std::move(previous_source_location);

  return false;
}
