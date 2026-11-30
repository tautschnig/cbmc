/*******************************************************************\

Module: Field-sensitive SSA

Author: Michael Tautschnig

\*******************************************************************/

#include "field_sensitivity.h"

#include <util/arith_tools.h>
#include <util/byte_operators.h>
#include <util/c_types.h>
#include <util/expr_util.h>
#include <util/pointer_offset_size.h>

#include "goto_symex_state.h"
#include "simplify_expr_with_value_set.h"
#include "symex_target.h"

#define ENABLE_ARRAY_FIELD_SENSITIVITY

/// Whether the object that \p ssa_expr is (part of) is kept whole (see
/// field_sensitivityt): an object of static lifetime whose declared type is
/// a const-qualified struct or an array of const-qualified elements. The
/// decision rests on the symbol table rather than on the type of
/// \p ssa_expr, as the latter may differ in its qualifiers between uses of
/// the same object (for example, in C++ an argument converted to a const
/// parameter type), while the decision must be the same for all of them.
static bool is_undivided_constant(const namespacet &ns, const ssa_exprt &expr)
{
  const symbolt *symbol;
  if(ns.lookup(expr.get_object_name(), symbol) || !symbol->is_static_lifetime)
    return false;

  const typet &type = symbol->type;
  if(type.id() == ID_array)
    return to_array_type(type).element_type().get_bool(ID_C_constant);
  return (type.id() == ID_struct || type.id() == ID_struct_tag) &&
         type.get_bool(ID_C_constant);
}

std::size_t
field_sensitivityt::fields_of(const namespacet &ns, const typet &type) const
{
  const std::size_t limit = max_divided_fields() + 1;
  if(
    type.id() == ID_struct || type.id() == ID_struct_tag ||
    type.id() == ID_union || type.id() == ID_union_tag)
  {
    const auto cached = fields_cache.find(type);
    if(cached != fields_cache.end())
      return cached->second;
    const struct_union_typet::componentst &components =
      (type.id() == ID_struct_tag || type.id() == ID_union_tag)
        ? ns.follow_tag(to_struct_or_union_tag_type(type)).components()
        : to_struct_union_type(type).components();
    std::size_t result = 0;
    for(const auto &component : components)
      result = std::min(limit, result + fields_of(ns, component.type()));
    result = std::max(result, std::size_t{1});
    fields_cache.emplace(type, result);
    return result;
  }
#ifdef ENABLE_ARRAY_FIELD_SENSITIVITY
  if(type.id() == ID_array && to_array_type(type).size().is_constant())
  {
    const auto cached = fields_cache.find(type);
    if(cached != fields_cache.end())
      return cached->second;
    const auto &array_type = to_array_type(type);
    const mp_integer size =
      numeric_cast_v<mp_integer>(to_constant_expr(array_type.size()));
    const std::size_t result =
      is_divisible_array(ns, size, array_type.element_type())
        ? numeric_cast_v<std::size_t>(
            size * fields_of(ns, array_type.element_type()))
        : 1;
    fields_cache.emplace(type, result);
    return result;
  }
#endif
  return 1;
}

bool field_sensitivityt::is_divisible_array(
  const namespacet &ns,
  const mp_integer &size,
  const typet &element_type) const
{
  return size >= 0 && size <= max_field_sensitivity_array_size &&
         size * fields_of(ns, element_type) <= max_divided_fields();
}

/// The struct type of the elements of \p type, if it is an array of structs.
static const struct_typet *
element_struct_type(const namespacet &ns, const typet &type)
{
  if(type.id() != ID_array)
    return nullptr;
  const typet &element_type = to_array_type(type).element_type();
  if(element_type.id() == ID_struct_tag)
    return &ns.follow_tag(to_struct_tag_type(element_type));
  return type_try_dynamic_cast<struct_typet>(element_type);
}

/// The variable that array comprehensions of field sensitivity bind, of
/// \p type: a symbol of symex's symbol table, so that renaming treats it as
/// any other (local, unassigned) variable.
static symbol_exprt bound_index(
  const namespacet &ns,
  goto_symex_statet &state,
  const typet &type,
  const irep_idt &mode)
{
  const auto width = pointer_offset_bits(type, ns);
  const irep_idt identifier =
    "field_sensitivity::index$" + type.id_string() +
    (width.has_value() ? integer2string(width->get()) : "");
  const symbolt *existing;
  if(!ns.lookup(identifier, existing))
    return existing->symbol_expr();
  symbolt symbol{identifier, type, mode};
  symbol.base_name = "index";
  symbol.pretty_name = "index";
  symbol.is_thread_local = true;
  symbol.is_file_local = true;
  symbol.is_auxiliary = true;
  symbol.is_lvalue = true;
  state.symbol_table.insert(symbol);
  return symbol.symbol_expr();
}

/// The SSA symbol of the array of member \p component of the elements of
/// \p array (an SSA symbol without L2 index, whose levels it keeps).
/// \p expr (the original expression of an SSA symbol: a symbol, or members
/// and elements of one) with the types of the symbol table.
static exprt canonical_original_expr(const namespacet &ns, const exprt &expr)
{
  if(expr.id() == ID_symbol)
  {
    const symbolt *symbol;
    if(ns.lookup(to_symbol_expr(expr).get_identifier(), symbol))
      return expr;
    return symbol_exprt{symbol->name, symbol->type};
  }
  else if(expr.id() == ID_member)
  {
    exprt result = expr;
    to_member_expr(result).compound() =
      canonical_original_expr(ns, to_member_expr(expr).compound());
    const typet &compound_type = to_member_expr(result).compound().type();
    const irep_idt &name = to_member_expr(expr).get_component_name();
    if(compound_type.id() == ID_array)
    {
      // the array of a member of an array of structs
      const struct_typet *struct_type = element_struct_type(ns, compound_type);
      if(struct_type != nullptr && struct_type->has_component(name))
      {
        result.type() = array_typet{
          struct_type->get_component(name).type(),
          to_array_type(compound_type).size()};
      }
    }
    else if(
      compound_type.id() == ID_struct_tag || compound_type.id() == ID_struct)
    {
      const struct_typet &struct_type =
        compound_type.id() == ID_struct_tag
          ? ns.follow_tag(to_struct_tag_type(compound_type))
          : to_struct_type(compound_type);
      if(struct_type.has_component(name))
        result.type() = struct_type.get_component(name).type();
    }
    return result;
  }
  else if(expr.id() == ID_index)
  {
    exprt result = expr;
    to_index_expr(result).array() =
      canonical_original_expr(ns, to_index_expr(expr).array());
    const typet &array_type = to_index_expr(result).array().type();
    if(array_type.id() == ID_array)
      result.type() = to_array_type(array_type).element_type();
    return result;
  }
  return expr;
}

static ssa_exprt member_array(
  const namespacet &ns,
  goto_symex_statet &state,
  const ssa_exprt &array,
  const struct_typet::componentt &component)
{
  // The original expression is part of the symbol: build it from the types
  // of the symbol table, which renaming does not change, so that all
  // symbols of this array are equal (renaming sets their type).
  const exprt compound = canonical_original_expr(ns, array.get_original_expr());
  ssa_exprt result = array;
  // (built as such: the constructor of member_exprt takes structs and unions
  // only, see member_exprt::validate)
  exprt member{
    ID_member,
    array_typet{component.type(), to_array_type(compound.type()).size()},
    {compound}};
  member.set(ID_component_name, component.get_name());
  result.set_expression(std::move(member));
  // the type of the symbol is that of array, renamed as array is
  result.type() = state.member_array_type(
    array, result.get_l1_object_identifier(), component.type(), ns);
  result.update_type();
  return result;
}

bool field_sensitivityt::is_divided_by_member(
  const namespacet &ns,
  const typet &type) const
{
  if(max_field_sensitivity_array_size == 0)
    return false;
  const struct_typet *struct_type = element_struct_type(ns, type);
  if(struct_type == nullptr || struct_type->components().empty())
    return false;
  const array_typet &array_type = to_array_type(type);
  return !array_type.size().is_constant() ||
         !is_divisible_array(
           ns,
           numeric_cast_v<mp_integer>(to_constant_expr(array_type.size())),
           array_type.element_type());
}

/// The element `array[i]` of an array divided by member of which \p expr
/// is a member (possibly of a member), with `array` an SSA symbol without
/// L2 index, together with the components that \p expr selects (outermost
/// last) and whether `array` had an L2 index; nothing if \p expr is not
/// such a member.
static std::optional<std::tuple<ssa_exprt, exprt, std::vector<irep_idt>, bool>>
member_of_element_rec(
  const field_sensitivityt &field_sensitivity,
  const namespacet &ns,
  const exprt &expr)
{
  if(expr.id() != ID_member)
    return {};
  const member_exprt &member = to_member_expr(expr);
  const exprt &compound = member.compound();
  if(compound.id() == ID_index)
  {
    const index_exprt &index = to_index_expr(compound);
    const exprt &array = index.array();
    if(
      (!is_ssa_expr(array) && array.id() != ID_symbol) ||
      !field_sensitivity.is_divided_by_member(ns, array.type()))
    {
      return {};
    }
    ssa_exprt ssa = is_ssa_expr(array) ? to_ssa_expr(array) : ssa_exprt{array};
    if(is_undivided_constant(ns, ssa))
      return {};
    const bool was_l2 = !ssa.get_level_2().empty();
    ssa.remove_level_2();
    return std::make_tuple(
      std::move(ssa),
      index.index(),
      std::vector<irep_idt>{member.get_component_name()},
      was_l2);
  }
  auto inner = member_of_element_rec(field_sensitivity, ns, compound);
  if(inner.has_value())
    std::get<2>(*inner).push_back(member.get_component_name());
  return inner;
}

std::optional<exprt> field_sensitivityt::member_of_element(
  const namespacet &ns,
  goto_symex_statet &state,
  const exprt &expr,
  bool rename_to_l2) const
{
  auto element = member_of_element_rec(*this, ns, expr);
  if(!element.has_value())
    return {};
  // (of L1, whose identifier its members' arrays need, see member_array)
  ssa_exprt array = state.rename_ssa<L1>(std::get<0>(*element), ns).get();
  const std::vector<irep_idt> &components = std::get<2>(*element);
  // the arrays of members (of members) as long as they are divided by member
  auto it = components.begin();
  for(; it != components.end() && is_divided_by_member(ns, array.type()); ++it)
  {
    const auto &component =
      element_struct_type(ns, array.type())->get_component(*it);
    if(component.is_nil())
      return {};
    array = member_array(ns, state, array, component);
  }
  if(it == components.begin())
    return {};
  exprt result = index_exprt{
    rename_to_l2 && std::get<3>(*element) ? state.rename(exprt{array}, ns).get()
                                          : exprt{array},
    std::get<1>(*element)};
  // the remaining members, of an element that is not divided by member
  for(; it != components.end(); ++it)
  {
    const typet &type = result.type();
    const struct_union_typet &struct_type =
      type.id() == ID_struct_tag ? static_cast<const struct_union_typet &>(
                                     ns.follow_tag(to_struct_tag_type(type)))
                                 : to_struct_union_type(type);
    const auto &component = struct_type.get_component(*it);
    result = member_exprt{std::move(result), *it, component.type()};
  }
  return result;
}

exprt field_sensitivityt::get_member_arrays(
  const namespacet &ns,
  goto_symex_statet &state,
  const ssa_exprt &array,
  bool disjoined_fields_only,
  bool rename_to_l2) const
{
  // the access that expands the array concerns it, not its members' arrays
  state.pending_array_index.make_nil();
  state.pending_byte_range.reset();

  ssa_exprt l1_array = array;
  rename_to_l2 = rename_to_l2 || !l1_array.get_level_2().empty();
  l1_array.remove_level_2();

  exprt::operandst member_arrays;
  for(const auto &component :
      element_struct_type(ns, array.type())->components())
  {
    const ssa_exprt member = member_array(ns, state, l1_array, component);
    if(is_divided_by_member(ns, member.type()))
    {
      member_arrays.push_back(get_member_arrays(
        ns, state, member, disjoined_fields_only, rename_to_l2));
    }
    else
    {
      exprt field = get_fields(ns, state, member, disjoined_fields_only);
      member_arrays.push_back(
        rename_to_l2 ? state.rename(std::move(field), ns).get()
                     : std::move(field));
    }
  }
  return field_sensitive_ssa_exprt{array, std::move(member_arrays)};
}

exprt field_sensitivityt::element_of_member_arrays(
  const namespacet &ns,
  const exprt &member_arrays,
  const exprt &index) const
{
  if(
    member_arrays.id() != ID_field_sensitive_ssa ||
    !is_divided_by_member(ns, member_arrays.type()))
  {
    return index_exprt{member_arrays, index};
  }
  const typet &element_type =
    to_array_type(member_arrays.type()).element_type();
  exprt::operandst members;
  members.reserve(member_arrays.operands().size());
  for(const exprt &member_array : member_arrays.operands())
    members.push_back(element_of_member_arrays(ns, member_array, index));
  return struct_exprt{std::move(members), element_type};
}

/// The offset, in the array of member \p component of an array of
/// \p element_type, of the element at byte \p offset of that array, if
/// \p offset is a multiple of the element size (a constant, or a product
/// with it).
static std::optional<exprt> member_array_offset(
  const namespacet &ns,
  const exprt &offset,
  const typet &element_type,
  const struct_typet::componentt &component)
{
  const auto element_size = pointer_offset_size(element_type, ns);
  const auto member_size = pointer_offset_size(component.type(), ns);
  if(
    !element_size.has_value() || !member_size.has_value() ||
    *element_size == bytest{0})
    return {};
  const typet &type = offset.type();
  exprt element;
  if(const auto constant = numeric_cast<mp_integer>(offset))
  {
    if(*constant % element_size->get() != 0)
      return {};
    element = from_integer(*constant / element_size->get(), type);
  }
  else if(offset.id() == ID_mult && offset.operands().size() == 2)
  {
    const exprt &op0 = to_mult_expr(offset).op0();
    const exprt &op1 = to_mult_expr(offset).op1();
    if(numeric_cast<mp_integer>(op0) == element_size->get())
      element = op1;
    else if(numeric_cast<mp_integer>(op1) == element_size->get())
      element = op0;
    else
      return {};
  }
  else
    return {};
  return exprt{mult_exprt{element, from_integer(*member_size, type)}};
}

exprt field_sensitivityt::member_array_of(
  const namespacet &ns,
  goto_symex_statet &state,
  const exprt &value,
  const struct_typet::componentt &component) const
{
  const array_typet &type = to_array_type(value.type());
  const array_typet member_type{component.type(), type.size()};
  const value_sett &value_set = state.value_set;
  const auto member_of = [&](const exprt &element)
  {
    return simplify_opt(
      member_exprt{element, component.get_name(), component.type()},
      value_set,
      ns);
  };

  if(is_ssa_expr(value) && is_divided_by_member(ns, value.type()))
  {
    // the member's array, in its latest version if value is renamed
    ssa_exprt array = to_ssa_expr(value);
    const bool was_l2 = !array.get_level_2().empty();
    array.remove_level_2();
    const ssa_exprt member = member_array(ns, state, array, component);
    return was_l2 ? state.rename(exprt{member}, ns).get() : exprt{member};
  }
  else if(value.id() == ID_with && value.operands().size() % 2 == 1)
  {
    const with_exprt &with = to_with_expr(value);
    exprt result = member_array_of(ns, state, with.old(), component);
    for(std::size_t i = 1; i < value.operands().size(); i += 2)
    {
      exprt new_value = member_of(value.operands()[i + 1]);
      // an update that keeps the value of this member is none
      if(
        new_value.id() == ID_index &&
        to_index_expr(new_value).array() == result &&
        to_index_expr(new_value).index() == value.operands()[i])
      {
        continue;
      }
      result = with_exprt{
        std::move(result), value.operands()[i], std::move(new_value)};
    }
    return result;
  }
  else if(value.id() == ID_if)
  {
    const if_exprt &if_expr = to_if_expr(value);
    exprt true_case =
      member_array_of(ns, state, if_expr.true_case(), component);
    exprt false_case =
      member_array_of(ns, state, if_expr.false_case(), component);
    if(true_case == false_case)
      return true_case;
    return if_exprt{
      if_expr.cond(), std::move(true_case), std::move(false_case)};
  }
  else if(value.id() == ID_array_of)
  {
    return array_of_exprt{
      member_of(to_array_of_expr(value).what()), member_type};
  }
  else if(value.id() == ID_array)
  {
    exprt::operandst elements;
    elements.reserve(value.operands().size());
    for(const exprt &element : value.operands())
      elements.push_back(member_of(element));
    return array_exprt{std::move(elements), member_type};
  }
  else if(value.id() == ID_array_comprehension)
  {
    const array_comprehension_exprt &comprehension =
      to_array_comprehension_expr(value);
    exprt body = member_of(comprehension.body());
    // [a[j] | j] is a
    if(
      body.id() == ID_index &&
      to_index_expr(body).index() == comprehension.arg() &&
      to_index_expr(body).array().type() == member_type &&
      !has_subexpr(
        to_index_expr(body).array(),
        [&comprehension](const exprt &e) { return e == comprehension.arg(); }))
    {
      return to_index_expr(body).array();
    }
    // [e | j] where e does not depend on j is array_of(e)
    if(!has_subexpr(
         body,
         [&comprehension](const exprt &e) { return e == comprehension.arg(); }))
    {
      return array_of_exprt{std::move(body), member_type};
    }
    return array_comprehension_exprt{
      comprehension.arg(), std::move(body), member_type};
  }
  else if(value.id() == ID_nondet_symbol)
  {
    return nondet_symbol_exprt{
      id2string(to_nondet_symbol_expr(value).get_identifier()) + ".." +
        id2string(component.get_name()),
      member_type};
  }
  else if(
    (value.id() == ID_byte_update_little_endian ||
     value.id() == ID_byte_update_big_endian) &&
    to_byte_update_expr(value).value().type().id() == ID_array &&
    to_array_type(to_byte_update_expr(value).value().type()).element_type() ==
      type.element_type())
  {
    // an update of whole elements by elements: the same of the members'
    // arrays
    const byte_update_exprt &update = to_byte_update_expr(value);
    if(
      auto offset = member_array_offset(
        ns, update.offset(), type.element_type(), component))
    {
      return byte_update_exprt{
        update.id(),
        member_array_of(ns, state, update.op(), component),
        *offset,
        member_array_of(ns, state, update.value(), component),
        update.get_bits_per_byte()};
    }
  }
  else if(
    (value.id() == ID_byte_extract_little_endian ||
     value.id() == ID_byte_extract_big_endian) &&
    to_byte_extract_expr(value).op().type().id() == ID_array &&
    to_array_type(to_byte_extract_expr(value).op().type()).element_type() ==
      type.element_type())
  {
    // whole elements of an array of the same elements: the same of the
    // members' arrays
    const byte_extract_exprt &extract = to_byte_extract_expr(value);
    if(
      auto offset = member_array_offset(
        ns, extract.offset(), type.element_type(), component))
    {
      return byte_extract_exprt{
        extract.id(),
        member_array_of(ns, state, extract.op(), component),
        *offset,
        extract.get_bits_per_byte(),
        member_type};
    }
  }

  // any other value: the member of each element (value is renamed already,
  // and so the bound variable is)
  const symbol_exprt index = to_symbol_expr(
    state
      .rename(
        exprt{bound_index(ns, state, type.index_type(), language_mode)}, ns)
      .get());
  return array_comprehension_exprt{
    index, member_of(index_exprt{value, index}), member_type};
}

exprt field_sensitivityt::apply(
  const namespacet &ns,
  goto_symex_statet &state,
  ssa_exprt ssa_expr,
  bool write) const
{
  if(write)
    return std::move(ssa_expr);
  else
    return get_fields(ns, state, ssa_expr, true);
}

exprt field_sensitivityt::apply_byte_extract(
  const namespacet &ns,
  goto_symex_statet &state,
  const byte_extract_exprt &be,
  bool write) const
{
  if(be.op().type().id() != ID_union && be.op().type().id() != ID_union_tag)
    return be;

  // For non-constant offsets, decompose through the widest union member so
  // that field sensitivity can process the resulting struct/array expression.
  // This avoids materialising the full union as a flat bitvector in the SMT
  // encoding. The operand need not be an SSA expression (e.g., it may be an
  // index into an array of unions when array field sensitivity is disabled).
  if(!be.offset().is_constant())
  {
    const union_typet &union_type =
      be.op().type().id() == ID_union_tag
        ? ns.follow_tag(to_union_tag_type(be.op().type()))
        : to_union_type(be.op().type());

    const auto union_size = pointer_offset_bits(union_type, ns);
    const auto widest = union_type.find_widest_union_component(ns);
    if(
      widest.has_value() && union_size.has_value() &&
      widest->second == *union_size)
    {
      byte_extract_exprt new_be{
        be.id(),
        member_exprt{be.op(), widest->first.get_name(), widest->first.type()},
        be.offset(),
        be.get_bits_per_byte(),
        be.type()};
      return apply(ns, state, std::move(new_be), write);
    }

    return be;
  }

  if(!is_ssa_expr(be.op()))
    return be;

  const union_typet &type = be.op().type().id() == ID_union_tag
                              ? ns.follow_tag(to_union_tag_type(be.op().type()))
                              : to_union_type(be.op().type());
  for(const auto &comp : type.components())
  {
    ssa_exprt tmp = to_ssa_expr(be.op());
    bool was_l2 = !tmp.get_level_2().empty();
    tmp.remove_level_2();
    const member_exprt member{tmp.get_original_expr(), comp};
    auto recursive_member =
      get_subexpression_at_offset(member, be.offset(), be.type(), ns);
    if(!recursive_member.has_value())
      continue;

    // We need to inspect the access path as the resulting expression may
    // involve index expressions. When array field sensitivity is disabled
    // or the size of the array that is indexed into is larger than
    // max_field_sensitivity_array_size then only the expression up to (but
    // excluding) said index expression can be turned into an ssa_exprt.
    exprt full_exprt = *recursive_member;
    exprt *for_ssa = &full_exprt;
    exprt *parent = for_ssa;
    while(parent->id() == ID_typecast)
      parent = &to_typecast_expr(*parent).op();
    while(parent->id() == ID_member || parent->id() == ID_index)
    {
      if(parent->id() == ID_member)
      {
        parent = &to_member_expr(*parent).compound();
      }
      else
      {
        parent = &to_index_expr(*parent).array();
#ifdef ENABLE_ARRAY_FIELD_SENSITIVITY
        if(
          !to_array_type(parent->type()).size().is_constant() ||
          !is_divisible_array(
            ns,
            numeric_cast_v<mp_integer>(
              to_constant_expr(to_array_type(parent->type()).size())),
            to_array_type(parent->type()).element_type()))
        {
          for_ssa = parent;
        }
#else
        for_ssa = parent;
#endif // ENABLE_ARRAY_FIELD_SENSITIVITY
      }
    }

    if(for_ssa->id() == ID_index || for_ssa->id() == ID_member)
    {
      tmp.type() = for_ssa->type();
      tmp.set_expression(*for_ssa);
      if(was_l2)
      {
        *for_ssa =
          apply(ns, state, state.rename(std::move(tmp), ns).get(), write);
      }
      else
        *for_ssa = apply(ns, state, std::move(tmp), write);

      return full_exprt;
    }
    else if(for_ssa->id() == ID_typecast)
    {
      if(was_l2)
      {
        *for_ssa = apply(ns, state, state.rename(*for_ssa, ns).get(), write);
      }
      else
        *for_ssa = apply(ns, state, std::move(*for_ssa), write);

      return full_exprt;
    }
  }

  return be;
}

exprt field_sensitivityt::apply(
  const namespacet &ns,
  goto_symex_statet &state,
  exprt expr,
  bool write) const
{
  // a member of an element of an array divided by member is an element of
  // that member's array, which is the only one accessed
  if(expr.id() == ID_member)
  {
    if(auto element = member_of_element(ns, state, expr, true))
      return apply(ns, state, std::move(*element), write);
  }

  if(
    !write && expr.id() == ID_index &&
    is_ssa_expr(to_index_expr(expr).array()) &&
    is_divided_by_member(ns, to_index_expr(expr).array().type()) &&
    !is_undivided_constant(ns, to_ssa_expr(to_index_expr(expr).array())))
  {
    // an element of an array divided by member: the struct of the elements
    // of its members' arrays (the array itself has no value of its own)
    index_exprt &index = to_index_expr(expr);
    index.index() = apply(ns, state, std::move(index.index()), write);
    exprt member_arrays =
      get_member_arrays(ns, state, to_ssa_expr(index.array()), true);
    return simplify_opt(
      element_of_member_arrays(ns, member_arrays, index.index()),
      state.value_set,
      ns);
  }
  else if(
    !write && expr.id() == ID_index && is_ssa_expr(to_index_expr(expr).array()))
  {
    // Expand the array here, so that an element is accessed only if the
    // index is its own (see goto_symex_statet::access_context); a constant
    // index selects the element below.
    index_exprt &index = to_index_expr(expr);
    index.index() = apply(ns, state, std::move(index.index()), write);
    if(!index.index().is_constant())
    {
      state.pending_array_index = index.index();
      index.array() = get_fields(ns, state, to_ssa_expr(index.array()), true);
      state.pending_array_index.make_nil();
    }
  }
  else if(
    !write &&
    (expr.id() == ID_byte_extract_little_endian ||
     expr.id() == ID_byte_extract_big_endian) &&
    is_ssa_expr(to_byte_extract_expr(expr).op()) &&
    to_byte_extract_expr(expr).op().type().id() == ID_array)
  {
    // Expand the array here, so that an element is accessed only if its
    // bytes overlap the extracted ones (see access_context).
    byte_extract_exprt &be = to_byte_extract_expr(expr);
    be.offset() = apply(ns, state, std::move(be.offset()), write);
    const auto size = size_of_expr(be.type(), ns);
    if(size.has_value())
      state.pending_byte_range = std::make_pair(be.offset(), *size);
    be.op() = get_fields(ns, state, to_ssa_expr(be.op()), true);
    state.pending_byte_range.reset();
  }
  else if(expr.id() != ID_address_of)
  {
    Forall_operands(it, expr)
      *it = apply(ns, state, std::move(*it), write);
  }

  if(!write && is_ssa_expr(expr))
  {
    return get_fields(ns, state, to_ssa_expr(expr), true);
  }
  else if(
    !write && expr.id() == ID_member &&
    to_member_expr(expr).struct_op().id() == ID_struct)
  {
    return simplify_opt(std::move(expr), state.value_set, ns);
  }
#ifdef ENABLE_ARRAY_FIELD_SENSITIVITY
  else if(
    !write && expr.id() == ID_index &&
    to_index_expr(expr).array().id() == ID_array)
  {
    return simplify_opt(std::move(expr), state.value_set, ns);
  }
#endif // ENABLE_ARRAY_FIELD_SENSITIVITY
  else if(expr.id() == ID_member)
  {
    // turn a member-of-an-SSA-expression into a single SSA expression, thus
    // encoding the member as an individual symbol rather than only the full
    // struct
    member_exprt &member = to_member_expr(expr);

    // A write to a member of a union changes the bytes of the union, and so
    // the symbol of the union as a whole and the fields of its other members
    // as well: leave it to symex_assignt, which updates the union as a whole
    // (and through it all of these).  Writing only the member's fields left
    // the others stale, so that a write to another member of the same struct
    // (`u.s.e = 5' after `u.s.p[i] = 1') took the other fields' old values
    // from the symbol of the union.
    const bool union_write =
      write && (member.struct_op().type().id() == ID_union ||
                member.struct_op().type().id() == ID_union_tag);

    if(
      !union_write && is_ssa_expr(member.struct_op()) &&
      !is_undivided_constant(ns, to_ssa_expr(member.struct_op())) &&
      (member.struct_op().type().id() == ID_struct ||
       member.struct_op().type().id() == ID_struct_tag ||
       member.struct_op().type().id() == ID_union ||
       member.struct_op().type().id() == ID_union_tag))
    {
      // place the entire member expression, not just the struct operand, in an
      // SSA expression
      ssa_exprt tmp = to_ssa_expr(member.struct_op());
      bool was_l2 = !tmp.get_level_2().empty();

      tmp.remove_level_2();
      member.struct_op() = tmp.get_original_expr();
      tmp.set_expression(member);
      if(was_l2)
        return apply(ns, state, state.rename(std::move(tmp), ns).get(), write);
      else
        return apply(ns, state, std::move(tmp), write);
    }
  }
  else if(
    !write && (expr.id() == ID_byte_extract_little_endian ||
               expr.id() == ID_byte_extract_big_endian))
  {
    return apply_byte_extract(ns, state, to_byte_extract_expr(expr), write);
  }
#ifdef ENABLE_ARRAY_FIELD_SENSITIVITY
  else if(expr.id() == ID_index)
  {
    // turn a index-of-an-SSA-expression into a single SSA expression, thus
    // encoding the index access into an array as an individual symbol rather
    // than only the full array
    index_exprt &index = to_index_expr(expr);
    if(should_simplify)
    {
      simplify_expr_with_value_sett{state.value_set, language_mode, ns}
        .simplify(index.index());
    }

    if(
      is_ssa_expr(index.array()) && index.array().type().id() == ID_array &&
      !is_undivided_constant(ns, to_ssa_expr(index.array())) &&
      index.index().is_constant())
    {
      // place the entire index expression, not just the array operand, in an
      // SSA expression
      ssa_exprt tmp = to_ssa_expr(index.array());
      auto l2_index = state.rename(index.index(), ns).get();
      if(should_simplify)
      {
        simplify_expr_with_value_sett{state.value_set, language_mode, ns}
          .simplify(l2_index);
      }
      bool was_l2 = !tmp.get_level_2().empty();
      exprt l2_size =
        state.rename(to_array_type(index.array().type()).size(), ns).get();
      if(l2_size.is_nil() && index.array().id() == ID_symbol)
      {
        // In case the array type was incomplete, attempt to retrieve it from
        // the symbol table.
        const symbolt *array_from_symbol_table = ns.get_symbol_table().lookup(
          to_symbol_expr(index.array()).identifier());
        if(array_from_symbol_table != nullptr)
          l2_size = to_array_type(array_from_symbol_table->type).size();
      }

      if(
        l2_size.is_constant() &&
        is_divisible_array(
          ns,
          numeric_cast_v<mp_integer>(to_constant_expr(l2_size)),
          to_array_type(index.array().type()).element_type()))
      {
        if(l2_index.is_constant())
        {
          // place the entire index expression, not just the array operand,
          // in an SSA expression
          ssa_exprt ssa_array = to_ssa_expr(index.array());
          ssa_array.remove_level_2();
          index.array() = ssa_array.get_original_expr();
          index.index() = l2_index;
          tmp.set_expression(index);
          if(was_l2)
          {
            return apply(
              ns, state, state.rename(std::move(tmp), ns).get(), write);
          }
          else
            return apply(ns, state, std::move(tmp), write);
        }
        else if(!write)
        {
          // Expand the array and return `{array[0]; array[1]; ...}[index]`;
          // element i is accessed if index = i (see access_context)
          state.pending_array_index = index.index();
          exprt expanded_array =
            get_fields(ns, state, to_ssa_expr(index.array()), true);
          state.pending_array_index.make_nil();
          return index_exprt{std::move(expanded_array), index.index()};
        }
      }
    }
  }
#endif // ENABLE_ARRAY_FIELD_SENSITIVITY
  return expr;
}

exprt field_sensitivityt::get_fields(
  const namespacet &ns,
  goto_symex_statet &state,
  const ssa_exprt &ssa_expr,
  bool disjoined_fields_only) const
{
  if(is_undivided_constant(ns, ssa_expr))
    return ssa_expr;

  if(
    ssa_expr.type().id() == ID_struct ||
    ssa_expr.type().id() == ID_struct_tag ||
    (!disjoined_fields_only && (ssa_expr.type().id() == ID_union ||
                                ssa_expr.type().id() == ID_union_tag)))
  {
    const struct_union_typet::componentst &components =
      (ssa_expr.type().id() == ID_struct_tag ||
       ssa_expr.type().id() == ID_union_tag)
        ? ns.follow_tag(to_struct_or_union_tag_type(ssa_expr.type()))
            .components()
        : to_struct_union_type(ssa_expr.type()).components();

    exprt::operandst fields;
    fields.reserve(components.size());

    const exprt &compound_op = ssa_expr.get_original_expr();

    for(const auto &comp : components)
    {
      ssa_exprt tmp = ssa_expr;
      bool was_l2 = !tmp.get_level_2().empty();
      tmp.remove_level_2();
      tmp.set_expression(
        member_exprt{compound_op, comp.get_name(), comp.type()});
      exprt field = get_fields(ns, state, tmp, disjoined_fields_only);
      if(was_l2)
      {
        fields.emplace_back(state.rename(std::move(field), ns).get());
      }
      else
        fields.emplace_back(std::move(field));
    }

    if(
      disjoined_fields_only && (ssa_expr.type().id() == ID_struct ||
                                ssa_expr.type().id() == ID_struct_tag))
    {
      return struct_exprt{std::move(fields), ssa_expr.type()};
    }
    else
      return field_sensitive_ssa_exprt{ssa_expr, std::move(fields)};
  }
  else if(is_divided_by_member(ns, ssa_expr.type()))
  {
    exprt member_arrays =
      get_member_arrays(ns, state, ssa_expr, disjoined_fields_only);
    if(!disjoined_fields_only)
      return member_arrays;
    // the array: at each index, the struct of its members' arrays there
    const array_typet &type = to_array_type(ssa_expr.type());
    // (renamed to L2 as the members' arrays are, if they are)
    symbol_exprt index =
      bound_index(ns, state, type.index_type(), language_mode);
    if(!ssa_expr.get_level_2().empty())
      index = to_symbol_expr(state.rename(exprt{index}, ns).get());
    exprt element = element_of_member_arrays(ns, member_arrays, index);
    return array_comprehension_exprt{index, std::move(element), type};
  }
#ifdef ENABLE_ARRAY_FIELD_SENSITIVITY
  else if(
    ssa_expr.type().id() == ID_array &&
    to_array_type(ssa_expr.type()).size().is_constant())
  {
    const mp_integer mp_array_size = numeric_cast_v<mp_integer>(
      to_constant_expr(to_array_type(ssa_expr.type()).size()));
    if(!is_divisible_array(
         ns, mp_array_size, to_array_type(ssa_expr.type()).element_type()))
      return ssa_expr;

    const array_typet &type = to_array_type(ssa_expr.type());
    const std::size_t array_size = numeric_cast_v<std::size_t>(mp_array_size);

    array_exprt::operandst elements;
    elements.reserve(array_size);

    const exprt &array = ssa_expr.get_original_expr();
    // the symbolic index of the access that expands the array, if any, or
    // the bytes that it extracts
    const exprt access_index = state.pending_array_index;
    state.pending_array_index.make_nil();
    const auto access_bytes = state.pending_byte_range;
    state.pending_byte_range.reset();
    const auto element_bytes = pointer_offset_size(type.element_type(), ns);

    for(std::size_t i = 0; i < array_size; ++i)
    {
      const index_exprt index(array, from_integer(i, type.index_type()));
      ssa_exprt tmp = ssa_expr;
      bool was_l2 = !tmp.get_level_2().empty();
      tmp.remove_level_2();
      tmp.set_expression(index);
      const bool in_context =
        access_index.is_not_nil() ||
        (access_bytes.has_value() && element_bytes.has_value());
      if(access_index.is_not_nil())
      {
        state.access_context.push_back(
          equal_exprt{access_index, from_integer(i, access_index.type())});
      }
      else if(in_context)
      {
        const exprt &offset = access_bytes->first;
        const typet &t = offset.type();
        state.access_context.push_back(and_exprt{
          binary_relation_exprt{
            from_integer(*element_bytes * i, t),
            ID_lt,
            plus_exprt{
              offset,
              typecast_exprt::conditional_cast(access_bytes->second, t)}},
          binary_relation_exprt{
            offset, ID_lt, from_integer(*element_bytes * (i + 1), t)}});
      }
      exprt element = get_fields(ns, state, tmp, disjoined_fields_only);
      if(was_l2)
      {
        elements.emplace_back(state.rename(std::move(element), ns).get());
      }
      else
        elements.emplace_back(std::move(element));
      if(in_context)
        state.access_context.pop_back();
    }

    if(disjoined_fields_only)
      return array_exprt(std::move(elements), type);
    else
      return field_sensitive_ssa_exprt{ssa_expr, std::move(elements)};
  }
#endif // ENABLE_ARRAY_FIELD_SENSITIVITY
  else
    return ssa_expr;
}

void field_sensitivityt::field_assignments(
  const namespacet &ns,
  goto_symex_statet &state,
  const ssa_exprt &lhs,
  const exprt &rhs,
  symex_targett &target,
  bool allow_pointer_unsoundness,
  const std::optional<std::pair<mp_integer, mp_integer>> &updated_bytes) const
{
  const exprt lhs_fs = get_fields(ns, state, lhs, false);

  if(lhs != lhs_fs)
  {
    field_assignments_rec(
      ns,
      state,
      lhs_fs,
      rhs,
      target,
      allow_pointer_unsoundness,
      updated_bytes,
      mp_integer{0});
    // Erase the composite symbol from our working state. Note that we need to
    // have it in the propagation table and the value set while doing the field
    // assignments, thus we cannot skip putting it in there above.
    if(is_divisible(ns, lhs, true))
    {
      state.propagation.erase_if_exists(lhs.identifier());
      state.value_set.erase_symbol(lhs, ns);
    }
  }
}

/// Assign to the individual fields \p lhs_fs of a non-expanded symbol \p lhs.
/// This is required whenever prior steps have updated the full object rather
/// than individual fields, e.g., in case of assignments to an array at an
/// unknown index.
/// \param ns: a namespace to resolve type symbols/tag types
/// \param state: symbolic execution state
/// \param lhs_fs: expanded symbol
/// \param ssa_rhs: right-hand-side value to assign
/// \param target: symbolic execution equation store
/// \param allow_pointer_unsoundness: allow pointer unsoundness
void field_sensitivityt::field_assignments_rec(
  const namespacet &ns,
  goto_symex_statet &state,
  const exprt &lhs_fs,
  const exprt &ssa_rhs,
  symex_targett &target,
  bool allow_pointer_unsoundness,
  const std::optional<std::pair<mp_integer, mp_integer>> &updated_bytes,
  const std::optional<mp_integer> &offset) const
{
  // Fields outside the bytes that the assignment changes keep their values.
  if(updated_bytes.has_value() && offset.has_value())
  {
    const auto size = pointer_offset_size(lhs_fs.type(), ns);
    if(
      size.has_value() &&
      (*offset + size->get() <= updated_bytes->first ||
       *offset >= updated_bytes->first + updated_bytes->second))
    {
      return;
    }
  }

  if(is_ssa_expr(lhs_fs))
  {
    const ssa_exprt &l1_lhs = to_ssa_expr(lhs_fs);
    // A field that keeps its value (e.g., outside an update of other
    // elements) is not accessed (see goto_symex_statet::access_context).
    const bool keeps_value =
      is_ssa_expr(ssa_rhs) &&
      to_ssa_expr(ssa_rhs).get_l1_object_identifier() ==
        l1_lhs.get_l1_object_identifier() &&
      remove_level_2(to_ssa_expr(ssa_rhs)).get_identifier() ==
        l1_lhs.get_identifier();
    if(keeps_value)
      state.access_context.push_back(false_exprt{});
    const ssa_exprt ssa_lhs =
      state
        .assignment(l1_lhs, ssa_rhs, ns, true, true, allow_pointer_unsoundness)
        .get();
    if(keeps_value)
      state.access_context.pop_back();

    // do the assignment
    target.assignment(
      state.guard.as_expr(),
      ssa_lhs,
      ssa_lhs,
      ssa_lhs.get_original_expr(),
      ssa_rhs,
      state.source,
      symex_targett::assignment_typet::STATE);
    // Erase the composite symbol from our working state. Note that we need to
    // have it in the propagation table and the value set while doing the field
    // assignments, thus we cannot skip putting it in there above.
    if(is_divisible(ns, l1_lhs, true))
    {
      state.propagation.erase_if_exists(l1_lhs.identifier());
      state.value_set.erase_symbol(l1_lhs, ns);
    }
  }
  else if(
    lhs_fs.id() == ID_field_sensitive_ssa &&
    is_divided_by_member(ns, lhs_fs.type()))
  {
    // an array divided by member: assign each member's array (which have
    // no assignment of their own if they are divided by member, too)
    const struct_typet &struct_type = *element_struct_type(ns, lhs_fs.type());
    PRECONDITION(lhs_fs.operands().size() == struct_type.components().size());
    exprt::operandst::const_iterator fs_it = lhs_fs.operands().begin();
    for(const auto &component : struct_type.components())
    {
      // the rhs is renamed already: reads of its fields are no accesses
      state.access_context.push_back(false_exprt{});
      const exprt member_rhs =
        apply(ns, state, member_array_of(ns, state, ssa_rhs, component), false);
      state.access_context.pop_back();

      field_assignments_rec(
        ns,
        state,
        *fs_it,
        member_rhs,
        target,
        allow_pointer_unsoundness,
        updated_bytes,
        std::nullopt);
      ++fs_it;
    }
  }
  else if(
    ssa_rhs.type().id() == ID_struct || ssa_rhs.type().id() == ID_struct_tag)
  {
    const struct_typet &type =
      ssa_rhs.type().id() == ID_struct_tag
        ? ns.follow_tag(to_struct_tag_type(ssa_rhs.type()))
        : to_struct_type(ssa_rhs.type());
    const struct_union_typet::componentst &components = type.components();

    PRECONDITION(
      components.empty() ||
      (lhs_fs.has_operands() && lhs_fs.operands().size() == components.size()));

    exprt::operandst::const_iterator fs_it = lhs_fs.operands().begin();
    for(const auto &comp : components)
    {
      std::optional<mp_integer> member_offset_bytes;
      if(offset.has_value())
      {
        const auto m = member_offset(type, comp.get_name(), ns);
        if(m.has_value())
          member_offset_bytes = *offset + m->get();
      }
      // the rhs is renamed already: reads of its fields are no accesses
      state.access_context.push_back(false_exprt{});
      const exprt member_rhs = apply(
        ns,
        state,
        simplify_opt(
          member_exprt{ssa_rhs, comp.get_name(), comp.type()},
          state.value_set,
          ns),
        false);
      state.access_context.pop_back();

      const exprt &member_lhs = *fs_it;
      if(
        auto fs_ssa =
          expr_try_dynamic_cast<field_sensitive_ssa_exprt>(member_lhs))
      {
        field_assignments_rec(
          ns,
          state,
          fs_ssa->get_object_ssa(),
          member_rhs,
          target,
          allow_pointer_unsoundness,
          updated_bytes,
          member_offset_bytes);
      }

      field_assignments_rec(
        ns,
        state,
        member_lhs,
        member_rhs,
        target,
        allow_pointer_unsoundness,
        updated_bytes,
        member_offset_bytes);
      ++fs_it;
    }
  }
  else if(
    ssa_rhs.type().id() == ID_union || ssa_rhs.type().id() == ID_union_tag)
  {
    const union_typet &type =
      ssa_rhs.type().id() == ID_union_tag
        ? ns.follow_tag(to_union_tag_type(ssa_rhs.type()))
        : to_union_type(ssa_rhs.type());
    const struct_union_typet::componentst &components = type.components();

    PRECONDITION(
      components.empty() ||
      (lhs_fs.has_operands() && lhs_fs.operands().size() == components.size()));

    exprt::operandst::const_iterator fs_it = lhs_fs.operands().begin();
    for(const auto &comp : components)
    {
      // the rhs is renamed already: reads of its fields are no accesses
      state.access_context.push_back(false_exprt{});
      const exprt member_rhs = apply(
        ns,
        state,
        simplify_opt(
          make_byte_extract(
            ssa_rhs, from_integer(0, c_index_type()), comp.type()),
          state.value_set,
          ns),
        false);
      state.access_context.pop_back();

      const exprt &member_lhs = *fs_it;
      if(
        auto fs_ssa =
          expr_try_dynamic_cast<field_sensitive_ssa_exprt>(member_lhs))
      {
        field_assignments_rec(
          ns,
          state,
          fs_ssa->get_object_ssa(),
          member_rhs,
          target,
          allow_pointer_unsoundness,
          updated_bytes,
          offset);
      }

      field_assignments_rec(
        ns,
        state,
        member_lhs,
        member_rhs,
        target,
        allow_pointer_unsoundness,
        updated_bytes,
        offset);
      ++fs_it;
    }
  }
#ifdef ENABLE_ARRAY_FIELD_SENSITIVITY
  else if(const auto &type = type_try_dynamic_cast<array_typet>(ssa_rhs.type()))
  {
    const std::size_t array_size =
      numeric_cast_v<std::size_t>(to_constant_expr(type->size()));
    PRECONDITION(lhs_fs.operands().size() == array_size);

    if(!is_divisible_array(ns, array_size, type->element_type()))
      return;

    const auto element_size = pointer_offset_size(type->element_type(), ns);
    // An update of an array at symbolic indices writes element i only if
    // one of them is i (see access_context).
    exprt::operandst updated_indices;
    for(const exprt *update = &ssa_rhs; update->id() == ID_with;
        update = &to_with_expr(*update).old())
    {
      const with_exprt &with = to_with_expr(*update);
      if(with.operands().size() != 3)
      {
        updated_indices.clear();
        break;
      }
      updated_indices.push_back(with.where());
    }
    // A byte update (possibly under a guard) writes element i only if their
    // bytes overlap.
    const exprt *byte_update = &ssa_rhs;
    if(byte_update->id() == ID_if)
      byte_update = &to_if_expr(*byte_update).true_case();
    std::optional<exprt> update_offset, update_size;
    if(
      byte_update->id() == ID_byte_update_little_endian ||
      byte_update->id() == ID_byte_update_big_endian)
    {
      const byte_update_exprt &bu = to_byte_update_expr(*byte_update);
      update_size = size_of_expr(bu.value().type(), ns);
      if(update_size.has_value())
        update_offset = bu.offset();
    }
    const bool has_access_condition =
      !updated_indices.empty() ||
      (update_offset.has_value() && element_size.has_value());
    exprt::operandst::const_iterator fs_it = lhs_fs.operands().begin();
    for(std::size_t i = 0; i < array_size; ++i)
    {
      std::optional<mp_integer> element_offset;
      if(offset.has_value() && element_size.has_value())
        element_offset = *offset + element_size->get() * i;
      if(!updated_indices.empty())
      {
        exprt::operandst equal;
        for(const exprt &where : updated_indices)
          equal.push_back(equal_exprt{where, from_integer(i, where.type())});
        state.access_context.push_back(disjunction(equal));
      }
      else if(has_access_condition)
      {
        const typet &t = update_offset->type();
        const exprt begin = from_integer(*element_size * i, t);
        const exprt end = from_integer(*element_size * (i + 1), t);
        state.access_context.push_back(and_exprt{
          binary_relation_exprt{
            begin,
            ID_lt,
            plus_exprt{
              *update_offset,
              typecast_exprt::conditional_cast(*update_size, t)}},
          binary_relation_exprt{*update_offset, ID_lt, end}});
      }
      // the rhs is renamed already: reads of its fields are no accesses
      state.access_context.push_back(false_exprt{});
      const exprt index_rhs = apply(
        ns,
        state,
        simplify_opt(
          index_exprt{ssa_rhs, from_integer(i, type->index_type())},
          state.value_set,
          ns),
        false);
      state.access_context.pop_back();

      const exprt &index_lhs = *fs_it;
      if(
        auto fs_ssa =
          expr_try_dynamic_cast<field_sensitive_ssa_exprt>(index_lhs))
      {
        field_assignments_rec(
          ns,
          state,
          fs_ssa->get_object_ssa(),
          index_rhs,
          target,
          allow_pointer_unsoundness,
          updated_bytes,
          element_offset);
      }

      field_assignments_rec(
        ns,
        state,
        index_lhs,
        index_rhs,
        target,
        allow_pointer_unsoundness,
        updated_bytes,
        element_offset);
      if(has_access_condition)
        state.access_context.pop_back();
      ++fs_it;
    }
  }
#endif // ENABLE_ARRAY_FIELD_SENSITIVITY
  else if(lhs_fs.has_operands())
  {
    PRECONDITION(
      ssa_rhs.has_operands() &&
      lhs_fs.operands().size() == ssa_rhs.operands().size());

    exprt::operandst::const_iterator fs_it = lhs_fs.operands().begin();
    for(const exprt &op : ssa_rhs.operands())
    {
      if(auto fs_ssa = expr_try_dynamic_cast<field_sensitive_ssa_exprt>(*fs_it))
      {
        field_assignments_rec(
          ns,
          state,
          fs_ssa->get_object_ssa(),
          op,
          target,
          allow_pointer_unsoundness,
          updated_bytes,
          std::nullopt);
      }

      field_assignments_rec(
        ns,
        state,
        *fs_it,
        op,
        target,
        allow_pointer_unsoundness,
        updated_bytes,
        std::nullopt);
      ++fs_it;
    }
  }
  else
  {
    UNREACHABLE;
  }
}

bool field_sensitivityt::is_divisible(
  const namespacet &ns,
  const ssa_exprt &expr,
  bool disjoined_fields_only) const
{
  if(is_undivided_constant(ns, expr))
    return false;

  if(expr.type().id() == ID_struct || expr.type().id() == ID_struct_tag)
    return true;

  if(is_divided_by_member(ns, expr.type()))
    return true;

#ifdef ENABLE_ARRAY_FIELD_SENSITIVITY
  if(
    expr.type().id() == ID_array &&
    to_array_type(expr.type()).size().is_constant() &&
    is_divisible_array(
      ns,
      numeric_cast_v<mp_integer>(
        to_constant_expr(to_array_type(expr.type()).size())),
      to_array_type(expr.type()).element_type()))
  {
    return true;
  }
#endif

  if(
    !disjoined_fields_only &&
    (expr.type().id() == ID_union || expr.type().id() == ID_union_tag))
  {
    return true;
  }

  return false;
}

exprt field_sensitivityt::simplify_opt(
  exprt e,
  const value_sett &value_set,
  const namespacet &ns) const
{
  if(!should_simplify)
    return e;

  simplify_expr_with_value_sett{value_set, language_mode, ns}.simplify(e);
  return e;
}
