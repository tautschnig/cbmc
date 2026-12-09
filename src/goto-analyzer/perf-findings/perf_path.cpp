/*******************************************************************\

Module: Performance findings: fields and access paths

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings: fields and access paths

#include "perf_path.h"

#include <util/arith_tools.h>
#include <util/bitvector_types.h>
#include <util/c_types.h>
#include <util/expr_util.h>
#include <util/namespace.h>
#include <util/pointer_expr.h>
#include <util/std_expr.h>
#include <util/std_types.h>
#include <util/symbol.h>

#include <functional>
#include <tuple>

/// \return \p tag without the `tag-` prefix
static std::string tag_text(const irep_idt &tag)
{
  const std::string &s = id2string(tag);
  return s.compare(0, 4, "tag-") == 0 ? s.substr(4) : s;
}

std::string perf_fieldt::to_string() const
{
  if(tag.empty())
    return "*.*";
  return tag_text(tag) + "." + (member.empty() ? "*" : id2string(member));
}

void perf_type_factst::merge(const irep_idt &a, const irep_idt &b)
{
  const irep_idt ra = representative(a);
  const irep_idt rb = representative(b);
  if(ra != rb)
    parent[ra < rb ? rb : ra] = ra < rb ? ra : rb;
}

irep_idt perf_type_factst::representative(const irep_idt &tag) const
{
  irep_idt result = tag;
  for(auto it = parent.find(result); it != parent.end();
      it = parent.find(result))
  {
    result = it->second;
  }
  return result;
}

perf_type_factst
perf_type_factst::restricted(const std::set<irep_idt> &tags) const
{
  std::set<irep_idt> classes;
  for(const auto &tag : tags)
    classes.insert(representative(tag));
  std::set<irep_idt> kept = tags;
  perf_type_factst result;
  for(const auto &entry : parent)
  {
    if(classes.count(representative(entry.first)) != 0)
    {
      result.parent.insert(entry);
      kept.insert(entry.first);
      kept.insert(entry.second);
    }
  }
  const auto keep = [&kept](const perf_fieldt &field)
  { return field.tag.empty() || kept.count(field.tag) != 0; };
  for(const auto &field : address_taken)
  {
    if(keep(field))
      result.address_taken.insert(field);
  }
  for(const auto &entry : assigned_constants)
  {
    if(keep(entry.first))
      result.assigned_constants.insert(entry);
  }
  for(const auto &field : self_updated)
  {
    if(keep(field))
      result.self_updated.insert(field);
  }
  return result;
}

bool perf_type_factst::overlaps(
  const perf_fieldt &written,
  const perf_fieldt &read) const
{
  if(written.tag.empty() || read.tag.empty())
    return true;
  if(
    written.tag != read.tag &&
    (parent.empty() || representative(written.tag) != representative(read.tag)))
  {
    return false;
  }
  return written.member.empty() || read.member.empty() ||
         written.member == read.member;
}

bool perf_type_factst::is_address_taken(const perf_fieldt &field) const
{
  for(const auto &taken : address_taken)
  {
    if(overlaps(taken, field))
      return true;
  }
  return false;
}

/// \return the tag of the struct or union type that \p type points to, or
///   empty
static irep_idt pointee_tag(const typet &type)
{
  if(type.id() != ID_pointer)
    return {};
  const typet &pointee = to_pointer_type(type).base_type();
  if(pointee.id() == ID_struct_tag)
    return to_struct_tag_type(pointee).get_identifier();
  if(pointee.id() == ID_union_tag)
    return to_union_tag_type(pointee).get_identifier();
  return {};
}

/// \return true if \p type is a struct or union type, or an array of them
static bool is_compound(const typet &type)
{
  if(type.id() == ID_array)
    return is_compound(to_array_type(type).element_type());
  return type.id() == ID_struct_tag || type.id() == ID_union_tag ||
         type.id() == ID_struct || type.id() == ID_union;
}

void perf_type_factst::collect(const exprt &expr, const namespacet &ns)
{
  if(expr.id() == ID_address_of)
  {
    const exprt *object = &to_address_of_expr(expr).object();
    while(object->id() == ID_index)
      object = &to_index_expr(*object).array();
    if(object->id() == ID_member && !is_compound(object->type()))
    {
      if(const auto field = perf_member_field(*object, ns))
        address_taken.insert(*field);
    }
  }
  else if(expr.id() == ID_typecast)
  {
    const irep_idt to = pointee_tag(expr.type());
    const irep_idt from = pointee_tag(to_typecast_expr(expr).op().type());
    if(!to.empty() && !from.empty() && to != from)
      merge(to, from);
  }
  for(const auto &op : expr.operands())
    collect(op, ns);
}

/// \return true if \p value is worth recording as a limit stored in an
///   object of type \p type: positive and not the largest value of the type
static bool limit_value(const mp_integer &value, const typet &type)
{
  if(value <= 0)
    return false;
  if(type.id() != ID_signedbv && type.id() != ID_unsignedbv)
    return false;
  const std::size_t width = to_bitvector_type(type).get_width();
  const mp_integer largest =
    type.id() == ID_unsignedbv ? power(2, width) - 1 : power(2, width - 1) - 1;
  return value < largest;
}

void perf_type_factst::add_constant(
  const perf_fieldt &field,
  const mp_integer &index,
  const mp_integer &value)
{
  std::set<mp_integer> &values = assigned_constants[field][index];
  if(values.size() < max_assigned_constants)
    values.insert(value);
}

void perf_type_factst::collect_assignment(
  const exprt &lhs,
  const exprt &rhs,
  const namespacet &ns)
{
  if(lhs.type().id() != ID_signedbv && lhs.type().id() != ID_unsignedbv)
    return;
  mp_integer index = -1;
  const exprt *member = &lhs;
  if(member->id() == ID_index)
  {
    if(const auto i = numeric_cast<mp_integer>(to_index_expr(lhs).index()))
      index = *i;
    member = &to_index_expr(lhs).array();
  }
  const auto field = perf_member_field(*member, ns);
  if(!field.has_value())
    return;
  // Computed from the member's own value.
  std::function<bool(const exprt &)> reads = [&](const exprt &e)
  {
    if(e.id() == ID_member && perf_member_field(e, ns) == field)
      return true;
    for(const auto &op : e.operands())
    {
      if(reads(op))
        return true;
    }
    return false;
  };
  if(reads(rhs))
    self_updated.insert(*field);
  std::function<void(const exprt &)> add = [&](const exprt &e)
  {
    const exprt &v = skip_typecast(e);
    if(v.id() == ID_if)
    {
      add(to_if_expr(v).true_case());
      add(to_if_expr(v).false_case());
      return;
    }
    const auto value = numeric_cast<mp_integer>(v);
    if(value.has_value() && limit_value(*value, lhs.type()))
      add_constant(*field, index, *value);
  };
  add(rhs);
}

void perf_type_factst::collect_copy(
  const exprt &destination,
  const exprt &source,
  const namespacet &ns)
{
  // The array member: `s->m`, `&s->m` or `&s->m[0]`.
  auto array_of = [](const exprt &pointer) -> const exprt *
  {
    const exprt *e = &skip_typecast(pointer);
    if(e->id() == ID_address_of)
      e = &to_address_of_expr(*e).object();
    if(
      e->id() == ID_index &&
      numeric_cast<mp_integer>(to_index_expr(*e).index()) == 0)
    {
      e = &to_index_expr(*e).array();
    }
    return e->type().id() == ID_array ? e : nullptr;
  };
  const exprt *member = array_of(destination);
  const exprt *table = array_of(source);
  if(member == nullptr || table == nullptr || table->id() != ID_symbol)
    return;
  const auto field = perf_member_field(*member, ns);
  const symbolt *symbol = nullptr;
  if(
    !field.has_value() ||
    ns.lookup(to_symbol_expr(*table).get_identifier(), symbol) ||
    !symbol->is_static_lifetime || symbol->value.id() != ID_array)
  {
    return;
  }
  const typet &element = to_array_type(member->type()).element_type();
  mp_integer index = 0;
  for(const auto &op : symbol->value.operands())
  {
    const auto value = numeric_cast<mp_integer>(skip_typecast(op));
    if(value.has_value() && limit_value(*value, element))
      add_constant(*field, index, *value);
    ++index;
  }
}

std::optional<perf_fieldt>
perf_member_field(const exprt &member, const namespacet &ns)
{
  if(member.id() != ID_member)
    return {};
  const member_exprt &m = to_member_expr(member);
  const typet &type = m.struct_op().type();
  if(type.id() == ID_struct_tag)
  {
    return perf_fieldt{
      to_struct_tag_type(type).get_identifier(), m.get_component_name()};
  }
  if(type.id() == ID_union_tag)
    return perf_fieldt{to_union_tag_type(type).get_identifier(), irep_idt{}};
  return {};
}

static void whole_object_fields(
  const typet &type,
  const namespacet &ns,
  std::set<perf_fieldt> &dest)
{
  if(type.id() == ID_array)
  {
    whole_object_fields(to_array_type(type).element_type(), ns, dest);
    return;
  }
  if(type.id() != ID_struct_tag && type.id() != ID_union_tag)
    return;
  const irep_idt &tag = to_tag_type(type).get_identifier();
  if(!dest.insert(perf_fieldt{tag, irep_idt{}}).second)
    return;
  const symbolt *symbol = nullptr;
  if(ns.lookup(tag, symbol))
    return;
  if(symbol->type.id() != ID_struct && symbol->type.id() != ID_union)
    return;
  for(const auto &component : to_struct_union_type(symbol->type).components())
  {
    whole_object_fields(component.type(), ns, dest);
  }
}

std::set<perf_fieldt>
perf_whole_object_fields(const typet &type, const namespacet &ns)
{
  std::set<perf_fieldt> result;
  whole_object_fields(type, ns, result);
  return result;
}

bool perf_patht::append(const perf_path_stept &step)
{
  if(
    !steps.empty() && steps.back().dereference &&
    steps.back().field.tag.empty() && !step.dereference &&
    !step.field.tag.empty())
  {
    steps.back().field = step.field;
    return true;
  }
  if(!step.dereference && step.field.tag.empty())
    return true;
  if(steps.size() >= max_steps)
    return false;
  steps.push_back(step);
  return true;
}

std::optional<perf_patht>
perf_patht::operator+(const perf_path_stept &step) const
{
  perf_patht result = *this;
  if(!result.append(step))
    return {};
  return result;
}

std::optional<perf_fieldt> perf_patht::last_field() const
{
  if(steps.empty() || steps.back().field.tag.empty())
    return {};
  return steps.back().field;
}

std::set<perf_fieldt> perf_patht::loaded_fields() const
{
  std::set<perf_fieldt> result;
  for(std::size_t i = 1; i < steps.size(); ++i)
  {
    if(steps[i].dereference && !steps[i - 1].field.tag.empty())
      result.insert(steps[i - 1].field);
  }
  return result;
}

std::string perf_patht::to_string(const std::string &root_text) const
{
  std::string text = root_text;
  if(text.empty())
  {
    text = root == roott::PARAMETER ? "p" + std::to_string(parameter)
                                    : id2string(variable);
  }
  std::size_t first = 0;
  if(root != roott::VARIABLE && root != roott::GLOBAL)
  {
    // The root is the object the variable or parameter points to.
    if(steps.empty())
      return "*" + text;
    if(!steps.front().dereference)
    {
      text += "->" + id2string(steps.front().field.member);
      first = 1;
    }
    else
      text = "(*" + text + ")";
  }
  for(std::size_t i = first; i < steps.size(); ++i)
  {
    const perf_path_stept &step = steps[i];
    if(step.field.tag.empty())
      text = "*" + text;
    else
      text += (step.dereference ? "->" : ".") + id2string(step.field.member);
  }
  return text;
}

bool perf_patht::operator<(const perf_patht &other) const
{
  return std::tie(root, parameter, variable, steps) <
         std::tie(other.root, other.parameter, other.variable, other.steps);
}

bool perf_patht::operator==(const perf_patht &other) const
{
  return root == other.root && parameter == other.parameter &&
         variable == other.variable && steps == other.steps;
}

std::optional<perf_patht>
perf_substitute(const perf_patht &callee_path, const perf_patht &argument)
{
  if(callee_path.root == perf_patht::roott::GLOBAL)
    return callee_path;
  perf_patht result = argument;
  for(const auto &step : callee_path.steps)
  {
    if(!result.append(step))
      return {};
  }
  return result;
}
