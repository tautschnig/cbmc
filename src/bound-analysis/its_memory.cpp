/*******************************************************************\

Module: Memory abstraction of the GOTO-to-ITS translation

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Memory abstraction of the GOTO-to-ITS translation

#include "its_memory.h"

#include <util/arith_tools.h>
#include <util/c_types.h>
#include <util/namespace.h>
#include <util/pointer_expr.h>
#include <util/pointer_offset_size.h>
#include <util/replace_symbol.h>
#include <util/simplify_expr.h>
#include <util/std_code.h>
#include <util/std_expr.h>
#include <util/string_constant.h>
#include <util/symbol_table.h>

#include "its_library.h"

#include <memory>

bool its_object_roott::operator<(const its_object_roott &other) const
{
  if(kind != other.kind)
    return kind < other.kind;
  if(site != other.site)
    return site < other.site;
  return id2string(identifier) < id2string(other.identifier);
}

bool its_object_roott::operator==(const its_object_roott &other) const
{
  return kind == other.kind && site == other.site &&
         identifier == other.identifier;
}

std::string its_object_roott::to_string() const
{
  switch(kind)
  {
  case kindt::SYMBOL:
    return "object of " + id2string(identifier);
  case kindt::HEAP:
    return "objects allocated at instruction " + std::to_string(site);
  case kindt::PARAMETER:
    return "object pointed to by parameter " + id2string(identifier);
  case kindt::ERRNO:
    return "errno";
  case kindt::READ_ONLY:
    return "read-only object";
  case kindt::UNKNOWN:
    return "unknown object";
  }
  UNREACHABLE;
}

std::optional<its_lvalue_patht>
its_decompose_lvalue(const exprt &lvalue, const namespacet &)
{
  its_lvalue_patht path;
  path.type = lvalue.type();
  std::vector<its_lvalue_patht::stept> reversed;
  const exprt *e = &lvalue;
  while(true)
  {
    if(e->id() == ID_member)
    {
      const auto &member = to_member_expr(*e);
      reversed.push_back(
        {member.get_component_name(), nil_exprt{}, member.compound().type()});
      e = &member.compound();
    }
    else if(e->id() == ID_index)
    {
      const auto &index = to_index_expr(*e);
      if(index.array().type().id() != ID_array)
        return {};
      reversed.push_back({irep_idt{}, index.index(), index.array().type()});
      e = &index.array();
    }
    else if(e->id() == ID_symbol)
    {
      path.root = *e;
      break;
    }
    else if(e->id() == ID_dereference)
    {
      path.through_pointer = true;
      path.root = to_dereference_expr(*e).pointer();
      break;
    }
    else
      return {};
  }
  path.steps.assign(reversed.rbegin(), reversed.rend());
  return path;
}

static std::pair<exprt, std::optional<mp_integer>>
pointer_base(const exprt &pointer, const namespacet &ns);

/// \return \p pointer with constant offsets simplified and zero offsets
///   removed
static exprt normalise_pointer(const exprt &pointer, const namespacet &ns)
{
  if(
    (pointer.id() == ID_plus || pointer.id() == ID_minus) &&
    pointer.operands().size() == 2 &&
    to_binary_expr(pointer).op0().type().id() == ID_pointer)
  {
    binary_exprt result = to_binary_expr(pointer);
    result.op0() = normalise_pointer(result.op0(), ns);
    const auto offset =
      numeric_cast<mp_integer>(simplify_expr(result.op1(), ns));
    if(offset.has_value())
    {
      if(*offset == 0)
        return result.op0();
      result.op1() = from_integer(*offset, c_index_type());
    }
    return std::move(result);
  }
  if(pointer.id() == ID_typecast)
  {
    typecast_exprt result = to_typecast_expr(pointer);
    result.op() = normalise_pointer(result.op(), ns);
    return std::move(result);
  }
  if(pointer.id() == ID_address_of)
  {
    address_of_exprt result = to_address_of_expr(pointer);
    result.object() = its_normalise_lvalue(result.object(), ns);
    return std::move(result);
  }
  return its_normalise_lvalue(pointer, ns);
}

exprt its_normalise_lvalue(const exprt &lvalue, const namespacet &ns)
{
  // an assignment to a typecast writes its operand
  if(lvalue.id() == ID_typecast)
    return its_normalise_lvalue(to_typecast_expr(lvalue).op(), ns);
  if(lvalue.id() == ID_member)
  {
    member_exprt result = to_member_expr(lvalue);
    result.compound() = its_normalise_lvalue(result.compound(), ns);
    return std::move(result);
  }
  if(lvalue.id() == ID_index)
  {
    index_exprt result = to_index_expr(lvalue);
    result.array() = its_normalise_lvalue(result.array(), ns);
    const auto index =
      numeric_cast<mp_integer>(simplify_expr(result.index(), ns));
    if(index.has_value())
      result.index() = from_integer(*index, c_index_type());
    return std::move(result);
  }
  if(lvalue.id() == ID_dereference)
  {
    dereference_exprt result = to_dereference_expr(lvalue);
    result.pointer() = normalise_pointer(result.pointer(), ns);
    return std::move(result);
  }
  return lvalue;
}

std::pair<exprt, std::optional<mp_integer>>
its_pointer_base(const exprt &pointer, const namespacet &ns)
{
  return pointer_base(pointer, ns);
}

static std::pair<exprt, std::optional<mp_integer>>
pointer_base(const exprt &pointer, const namespacet &ns)
{
  if(
    pointer.id() == ID_typecast &&
    to_typecast_expr(pointer).op().type().id() == ID_pointer)
  {
    return pointer_base(to_typecast_expr(pointer).op(), ns);
  }
  if(
    (pointer.id() == ID_plus || pointer.id() == ID_minus) &&
    pointer.operands().size() == 2 &&
    to_binary_expr(pointer).op0().type().id() == ID_pointer)
  {
    const auto &binary = to_binary_expr(pointer);
    auto base = pointer_base(binary.op0(), ns);
    const auto offset =
      numeric_cast<mp_integer>(simplify_expr(binary.op1(), ns));
    const auto size =
      pointer_offset_bits(to_pointer_type(binary.op0().type()).base_type(), ns);
    if(!base.second.has_value() || !offset.has_value() || !size.has_value())
      return {base.first, {}};
    const mp_integer delta = *offset * size->get();
    return {
      base.first,
      pointer.id() == ID_plus ? *base.second + delta : *base.second - delta};
  }
  return {pointer, mp_integer{0}};
}

/// The bit range [first, second) of the location selected by the steps of
/// \p path, relative to the start of the root, if it is constant.
static std::optional<std::pair<mp_integer, mp_integer>>
bit_range(const its_lvalue_patht &path, const namespacet &ns)
{
  mp_integer offset = 0;
  for(const auto &step : path.steps)
  {
    if(step.index.is_nil())
    {
      const typet &type =
        step.aggregate_type.id() == ID_struct_tag
          ? ns.follow_tag(to_struct_tag_type(step.aggregate_type))
          : step.aggregate_type;
      if(type.id() == ID_struct)
      {
        const auto o =
          member_offset_bits(to_struct_type(type), step.component, ns);
        if(!o.has_value())
          return {};
        offset += o->get();
      }
      else if(type.id() != ID_union && step.aggregate_type.id() != ID_union_tag)
      {
        return {};
      }
    }
    else
    {
      const auto index = numeric_cast<mp_integer>(step.index);
      const auto size = pointer_offset_bits(
        to_array_type(step.aggregate_type).element_type(), ns);
      if(!index.has_value() || !size.has_value())
        return {};
      offset += *index * size->get();
    }
  }
  const auto size = pointer_offset_bits(path.type, ns);
  if(!size.has_value())
    return {};
  return {{offset, offset + size->get()}};
}

/// Whether the locations selected by \p a and \p b in the same root object
/// may overlap, where the roots start \p offset_a and \p offset_b bits
/// into the object (if known).
static bool steps_may_overlap(
  const its_lvalue_patht &a,
  const std::optional<mp_integer> &offset_a,
  const its_lvalue_patht &b,
  const std::optional<mp_integer> &offset_b,
  const namespacet &ns)
{
  if(offset_a.has_value() && offset_b.has_value())
  {
    const auto range_a = bit_range(a, ns);
    const auto range_b = bit_range(b, ns);
    if(range_a.has_value() && range_b.has_value())
    {
      const mp_integer a_lo = *offset_a + range_a->first;
      const mp_integer a_hi = *offset_a + range_a->second;
      const mp_integer b_lo = *offset_b + range_b->first;
      const mp_integer b_hi = *offset_b + range_b->second;
      return a_lo < b_hi && b_lo < a_hi;
    }
  }
  if(!offset_a.has_value() || !offset_b.has_value() || *offset_a != *offset_b)
    return true;
  // structural comparison: the first differing step decides
  for(std::size_t i = 0; i < a.steps.size() && i < b.steps.size(); ++i)
  {
    const auto &sa = a.steps[i];
    const auto &sb = b.steps[i];
    if(sa.aggregate_type != sb.aggregate_type)
      return true;
    if(sa.index.is_nil() != sb.index.is_nil())
      return true;
    if(sa.index.is_nil())
    {
      if(sa.component == sb.component)
        continue;
      const bool is_union = sa.aggregate_type.id() == ID_union ||
                            sa.aggregate_type.id() == ID_union_tag;
      return is_union;
    }
    const auto ia = numeric_cast<mp_integer>(sa.index);
    const auto ib = numeric_cast<mp_integer>(sb.index);
    if(ia.has_value() && ib.has_value())
    {
      if(*ia == *ib)
        continue;
      return false;
    }
    return true;
  }
  return true;
}

/// \return whether \p type is the C library's FILE type
static bool is_file_type(const typet &type)
{
  if(type.id() != ID_struct_tag)
    return false;
  const std::string &tag = id2string(to_struct_tag_type(type).get_identifier());
  return tag == "tag-_IO_FILE" || tag == "tag-__sFILE" || tag == "tag-_iobuf" ||
         tag == "tag-FILE";
}

/// \return whether some subexpression of \p expr is a FILE object
static bool accesses_file_object(const exprt &expr)
{
  bool result = false;
  expr.visit_pre(
    [&result](const exprt &e)
    {
      if(is_file_type(e.type()))
        result = true;
    });
  return result;
}

its_model_factst its_compute_model_facts(
  const goto_functionst &functions,
  const symbol_tablet &symbol_table)
{
  its_model_factst facts;
  auto collect = [&facts](const exprt &expr)
  {
    expr.visit_pre(
      [&facts](const exprt &e)
      {
        if(e.id() != ID_address_of)
          return;
        const exprt *object = &to_address_of_expr(e).object();
        while((object->id() == ID_member || object->id() == ID_index ||
               object->id() == ID_typecast ||
               object->id() == ID_byte_extract_little_endian ||
               object->id() == ID_byte_extract_big_endian) &&
              !object->operands().empty())
        {
          object = &object->operands().front();
        }
        if(object->id() == ID_symbol)
          facts.address_taken.insert(to_symbol_expr(*object).get_identifier());
      });
  };
  for(const auto &f : functions.function_map)
  {
    for(const auto &instruction : f.second.body.instructions)
    {
      if(instruction.has_condition())
        collect(instruction.condition());
      if(instruction.is_other())
        collect(instruction.get_other());
      else
        instruction.apply(collect);
    }
  }
  for(const auto &entry : symbol_table.symbols)
    collect(entry.second.value);
  return facts;
}

its_points_tot::its_points_tot(
  const goto_programt &body,
  const std::vector<irep_idt> &parameters,
  const goto_functionst &functions,
  const namespacet &ns,
  const its_model_factst &facts,
  bool no_alias)
  : functions(functions), ns(ns), facts(facts), no_alias(no_alias)
{
  for(const auto &p : parameters)
  {
    if(p.empty())
      continue;
    parameter_set.insert(p);
    its_object_roott root;
    root.kind = its_object_roott::kindt::PARAMETER;
    root.identifier = p;
    symbol_roots[p].insert(root);
  }

  // flow-insensitive fixpoint over the assignments to pointer variables
  for(bool changed = true; changed;)
  {
    changed = false;
    for(auto it = body.instructions.begin(); it != body.instructions.end();
        ++it)
    {
      const exprt *lhs = nullptr;
      its_rootst new_roots;
      if(it->is_assign())
      {
        lhs = &it->assign_lhs();
        if(!is_tracked_pointer_symbol(*lhs))
          continue;
        const exprt &rhs = it->assign_rhs();
        if(
          rhs.id() == ID_side_effect &&
          to_side_effect_expr(rhs).get_statement() == ID_allocate)
        {
          its_object_roott root;
          root.kind = its_object_roott::kindt::HEAP;
          root.site = it->location_number;
          new_roots.insert(root);
        }
        else
          new_roots = roots(rhs);
      }
      else if(it->is_function_call())
      {
        lhs = &it->call_lhs();
        if(!is_tracked_pointer_symbol(*lhs))
          continue;
        new_roots = call_result_roots(it);
      }
      else
        continue;
      const irep_idt &identifier = to_symbol_expr(*lhs).get_identifier();
      assigned.insert(identifier);
      auto &dest = symbol_roots[identifier];
      const std::size_t before = dest.size();
      dest.insert(new_roots.begin(), new_roots.end());
      changed |= dest.size() != before;
    }
  }

  // escaping objects
  for(auto it = body.instructions.begin(); it != body.instructions.end(); ++it)
  {
    switch(it->type())
    {
    case ASSIGN:
      escape(it->assign_lhs(), true);
      escape(it->assign_rhs(), is_tracked_pointer_symbol(it->assign_lhs()));
      break;
    case FUNCTION_CALL:
    {
      escape(it->call_lhs(), true);
      bool safe = false;
      const exprt &callee = it->call_function();
      if(callee.id() == ID_symbol)
      {
        const irep_idt &name = to_symbol_expr(callee).get_identifier();
        auto f = functions.function_map.find(name);
        if(f == functions.function_map.end() || !f->second.body_available())
        {
          const auto effects = its_library_effects(name);
          safe = effects.has_value() && !effects->captures_arguments;
        }
      }
      else
        escape(callee, true);
      for(const auto &argument : it->call_arguments())
        escape(argument, safe);
      break;
    }
    case GOTO:
    case ASSUME:
    case ASSERT:
      escape(it->condition(), true);
      break;
    case SET_RETURN_VALUE:
      escape(it->return_value(), false);
      break;
    case OTHER:
      for(const auto &op : it->get_other().operands())
        escape(op, false);
      break;
    case DECL:
    case DEAD:
    case SKIP:
    case LOCATION:
    case END_FUNCTION:
    case ATOMIC_BEGIN:
    case ATOMIC_END:
    case START_THREAD:
    case END_THREAD:
    case THROW:
    case CATCH:
    case INCOMPLETE_GOTO:
    case NO_INSTRUCTION_TYPE:
      break;
    }
  }
}

bool its_points_tot::is_tracked_pointer_symbol(const exprt &expr) const
{
  if(expr.id() != ID_symbol || expr.type().id() != ID_pointer)
    return false;
  const symbolt *symbol = nullptr;
  return !ns.lookup(to_symbol_expr(expr).get_identifier(), symbol) &&
         !symbol->is_static_lifetime;
}

void its_points_tot::mark_escaping(const its_rootst &roots)
{
  for(const auto &root : roots)
  {
    if(
      root.kind == its_object_roott::kindt::SYMBOL ||
      root.kind == its_object_roott::kindt::HEAP)
    {
      escaped.insert(root);
    }
  }
}

void its_points_tot::escape(const exprt &expr, bool safe)
{
  if(expr.is_nil())
    return;
  if(expr.type().id() == ID_pointer && !safe)
    mark_escaping(roots(expr));

  const irep_idt &id = expr.id();
  if(id == ID_dereference)
  {
    escape(to_dereference_expr(expr).pointer(), true);
    return;
  }
  if(id == ID_address_of)
  {
    // only the index expressions and dereferenced pointers of the object
    to_address_of_expr(expr).object().visit_pre(
      [this](const exprt &e)
      {
        if(e.id() == ID_index)
          escape(to_index_expr(e).index(), true);
        else if(e.id() == ID_dereference)
          escape(to_dereference_expr(e).pointer(), true);
      });
    return;
  }
  if(id == ID_typecast)
  {
    const exprt &op = to_typecast_expr(expr).op();
    // a pointer converted to an integer escapes
    if(expr.type().id() == ID_pointer)
      escape(op, safe);
    else
      escape(op, op.type().id() != ID_pointer || expr.type().id() == ID_bool);
    return;
  }
  if(
    (id == ID_plus || id == ID_minus) && expr.type().id() == ID_pointer &&
    expr.operands().size() == 2)
  {
    for(const auto &op : expr.operands())
      escape(op, op.type().id() == ID_pointer ? safe : true);
    return;
  }
  if(id == ID_if)
  {
    const auto &if_expr = to_if_expr(expr);
    escape(if_expr.cond(), true);
    escape(if_expr.true_case(), safe);
    escape(if_expr.false_case(), safe);
    return;
  }
  // comparisons, pointer differences and Boolean operators do not let
  // their operands escape; everything else (struct and array values,
  // side effects, ...) may store them
  const bool operands_safe =
    id == ID_equal || id == ID_notequal || id == ID_lt || id == ID_le ||
    id == ID_gt || id == ID_ge || id == ID_not || id == ID_and || id == ID_or ||
    id == ID_implies ||
    ((id == ID_minus || id == ID_plus) && expr.type().id() != ID_pointer) ||
    id == ID_member || id == ID_index;
  for(const auto &op : expr.operands())
    escape(op, operands_safe || op.type().id() != ID_pointer);
}

its_rootst its_points_tot::address_roots(const exprt &object) const
{
  const exprt *e = &object;
  while((e->id() == ID_member || e->id() == ID_index ||
         e->id() == ID_typecast || e->id() == ID_byte_extract_little_endian ||
         e->id() == ID_byte_extract_big_endian) &&
        !e->operands().empty())
  {
    e = &e->operands().front();
  }
  its_object_roott root;
  if(e->id() == ID_symbol)
  {
    if(e->type().id() == ID_code)
      root.kind = its_object_roott::kindt::READ_ONLY;
    else
    {
      root.kind = its_object_roott::kindt::SYMBOL;
      root.identifier = to_symbol_expr(*e).get_identifier();
    }
    return {root};
  }
  if(e->id() == ID_dereference)
    return roots(to_dereference_expr(*e).pointer());
  if(e->id() == ID_string_constant || e->id() == ID_constant)
  {
    root.kind = its_object_roott::kindt::READ_ONLY;
    return {root};
  }
  return {its_object_roott::unknown()};
}

its_rootst its_points_tot::roots(const exprt &expr) const
{
  const irep_idt &id = expr.id();
  if(id == ID_symbol)
  {
    if(expr.type().id() == ID_code)
    {
      its_object_roott root;
      root.kind = its_object_roott::kindt::READ_ONLY;
      return {root};
    }
    const irep_idt &identifier = to_symbol_expr(expr).get_identifier();
    const symbolt *symbol = nullptr;
    if(ns.lookup(identifier, symbol))
      return {its_object_roott::unknown()};
    its_rootst result;
    // variables of static lifetime and variables whose address is taken
    // may be changed through memory
    if(symbol->is_static_lifetime || facts.address_taken.count(identifier))
      result.insert(its_object_roott::unknown());
    auto it = symbol_roots.find(identifier);
    if(it != symbol_roots.end())
      result.insert(it->second.begin(), it->second.end());
    return result;
  }
  if(id == ID_address_of)
    return address_roots(to_address_of_expr(expr).object());
  if(id == ID_constant)
  {
    if(expr.is_zero() || to_constant_expr(expr).is_null_pointer())
      return {};
    return {its_object_roott::unknown()};
  }
  if(id == ID_typecast)
  {
    const exprt &op = to_typecast_expr(expr).op();
    if(op.type().id() == ID_pointer)
      return roots(op);
    if(op.is_constant() && op.is_zero())
      return {};
    return {its_object_roott::unknown()};
  }
  if(
    (id == ID_plus || id == ID_minus) && expr.type().id() == ID_pointer &&
    !expr.operands().empty())
  {
    for(const auto &op : expr.operands())
      if(op.type().id() == ID_pointer)
        return roots(op);
    return {its_object_roott::unknown()};
  }
  if(id == ID_if)
  {
    its_rootst result = roots(to_if_expr(expr).true_case());
    const its_rootst other = roots(to_if_expr(expr).false_case());
    result.insert(other.begin(), other.end());
    return result;
  }
  return {its_object_roott::unknown()};
}

its_rootst
its_points_tot::call_result_roots(goto_programt::const_targett call) const
{
  const exprt &callee = call->call_function();
  if(callee.id() != ID_symbol)
    return {its_object_roott::unknown()};
  const irep_idt &name = to_symbol_expr(callee).get_identifier();
  if(its_library_is_errno_location(name))
  {
    its_object_roott root;
    root.kind = its_object_roott::kindt::ERRNO;
    return {root};
  }
  auto f = functions.function_map.find(name);
  if(f != functions.function_map.end() && f->second.body_available())
    return {its_object_roott::unknown()};
  const auto effects = its_library_effects(name);
  if(!effects.has_value())
    return {its_object_roott::unknown()};
  its_rootst result;
  if(effects->returns_fresh)
  {
    its_object_roott root;
    root.kind = its_object_roott::kindt::HEAP;
    root.site = call->location_number;
    result.insert(root);
  }
  const auto &arguments = call->call_arguments();
  if(
    effects->returns_into_argument.has_value() &&
    *effects->returns_into_argument < arguments.size())
  {
    const its_rootst r = roots(arguments[*effects->returns_into_argument]);
    result.insert(r.begin(), r.end());
  }
  if(!effects->returns_fresh && !effects->returns_into_argument.has_value())
    result.insert(its_object_roott::unknown());
  return result;
}

bool its_points_tot::exposed_to_unknown(const its_object_roott &root) const
{
  // whether a pointer of unknown origin may point to the object \p root,
  // which is a SYMBOL or HEAP root
  if(root.kind == its_object_roott::kindt::SYMBOL)
  {
    const symbolt *symbol = nullptr;
    if(ns.lookup(root.identifier, symbol))
      return true;
    if(symbol->is_static_lifetime)
    {
      return !symbol->is_file_local ||
             facts.address_taken.count(root.identifier) != 0;
    }
  }
  return escaped.count(root) != 0;
}

bool its_points_tot::may_alias(
  const its_object_roott &a,
  const its_object_roott &b) const
{
  using kindt = its_object_roott::kindt;
  if(a.kind == kindt::READ_ONLY || b.kind == kindt::READ_ONLY)
    return false;
  if(a == b)
    return true;
  if(a.kind == kindt::ERRNO || b.kind == kindt::ERRNO)
    return false;
  const bool a_unknown = a.kind == kindt::UNKNOWN || a.kind == kindt::PARAMETER;
  const bool b_unknown = b.kind == kindt::UNKNOWN || b.kind == kindt::PARAMETER;
  if(a_unknown && b_unknown)
    return !no_alias || (a.kind == kindt::UNKNOWN && b.kind == kindt::UNKNOWN);
  if(!a_unknown && !b_unknown)
    return false;
  const its_object_roott &u = a_unknown ? a : b;
  const its_object_roott &o = a_unknown ? b : a;
  if(u.kind == kindt::PARAMETER)
  {
    // a parameter cannot point to an object created by this activation
    if(o.kind == kindt::HEAP)
      return false;
    const symbolt *symbol = nullptr;
    if(
      o.kind == kindt::SYMBOL && !ns.lookup(o.identifier, symbol) &&
      !symbol->is_static_lifetime)
    {
      return false;
    }
  }
  return exposed_to_unknown(o);
}

bool its_points_tot::may_alias(const its_rootst &a, const its_rootst &b) const
{
  for(const auto &x : a)
    for(const auto &y : b)
      if(may_alias(x, y))
        return true;
  return false;
}

/// \return the root of the variable \p symbol
static its_object_roott symbol_root(const exprt &symbol)
{
  its_object_roott root;
  root.kind = its_object_roott::kindt::SYMBOL;
  root.identifier = to_symbol_expr(symbol).get_identifier();
  return root;
}

/// The roots of the objects that an lvalue that cannot be decomposed may
/// access: the variables and the targets of the dereferenced pointers in
/// it.
static its_rootst
lvalue_roots(const exprt &lvalue, const its_points_tot &points_to)
{
  its_rootst result;
  const exprt *e = &lvalue;
  while(!e->operands().empty() &&
        (e->id() == ID_member || e->id() == ID_index ||
         e->id() == ID_typecast || e->id() == ID_byte_extract_little_endian ||
         e->id() == ID_byte_extract_big_endian || e->id() == ID_if))
  {
    if(e->id() == ID_if)
    {
      const its_rootst t = lvalue_roots(to_if_expr(*e).true_case(), points_to);
      const its_rootst f = lvalue_roots(to_if_expr(*e).false_case(), points_to);
      result.insert(t.begin(), t.end());
      result.insert(f.begin(), f.end());
      return result;
    }
    e = &e->operands().front();
  }
  if(e->id() == ID_symbol)
    result.insert(symbol_root(*e));
  else if(e->id() == ID_dereference)
  {
    const its_rootst r = points_to.roots(to_dereference_expr(*e).pointer());
    result.insert(r.begin(), r.end());
  }
  else
    result.insert(its_object_roott::unknown());
  return result;
}

/// \return whether a location with decomposition \p path may be in an
///   object with a root in \p roots
static bool location_in_roots(
  const its_lvalue_patht &path,
  const its_rootst &roots,
  const its_points_tot &points_to)
{
  if(path.through_pointer)
    return points_to.may_alias(points_to.roots(path.root), roots);
  return points_to.may_alias(its_rootst{symbol_root(path.root)}, roots);
}

bool its_may_modify(
  const its_memory_writet &write,
  const exprt &location,
  const its_lvalue_patht &path,
  const its_points_tot &points_to,
  const namespacet &ns)
{
  switch(write.kind)
  {
  case its_memory_writet::kindt::STREAMS:
    return accesses_file_object(location);
  case its_memory_writet::kindt::ROOTS:
    return location_in_roots(path, write.roots, points_to);
  case its_memory_writet::kindt::OBJECT:
  {
    if(path.through_pointer)
    {
      if(
        pointer_base(write.lvalue, ns).first ==
        pointer_base(path.root, ns).first)
      {
        return true;
      }
    }
    return location_in_roots(path, points_to.roots(write.lvalue), points_to);
  }
  case its_memory_writet::kindt::LVALUE:
  {
    const auto written = its_decompose_lvalue(write.lvalue, ns);
    if(!written.has_value())
      return location_in_roots(
        path, lvalue_roots(write.lvalue, points_to), points_to);
    if(!written->through_pointer && !path.through_pointer)
    {
      return written->root == path.root &&
             steps_may_overlap(
               *written, mp_integer{0}, path, mp_integer{0}, ns);
    }
    if(written->through_pointer && path.through_pointer)
    {
      const auto base_w = pointer_base(written->root, ns);
      const auto base_l = pointer_base(path.root, ns);
      if(base_w.first == base_l.first)
        return steps_may_overlap(
          *written, base_w.second, path, base_l.second, ns);
      return points_to.may_alias(
        points_to.roots(written->root), points_to.roots(path.root));
    }
    if(written->through_pointer)
      return points_to.may_alias(
        points_to.roots(written->root), its_rootst{symbol_root(path.root)});
    return points_to.may_alias(
      points_to.roots(path.root), its_rootst{symbol_root(written->root)});
  }
  }
  UNREACHABLE;
}

/// \return whether the printf-like call with format argument \p format may
///   write through its variadic arguments (a "%n" conversion)
static bool may_write_through_format(const exprt &format)
{
  const exprt *e = &format;
  while(e->id() == ID_typecast)
    e = &to_typecast_expr(*e).op();
  if(e->id() != ID_address_of)
    return true;
  const exprt &object = to_address_of_expr(*e).object();
  if(object.id() != ID_index)
    return true;
  const exprt &array = to_index_expr(object).array();
  if(array.id() != ID_string_constant)
    return true;
  return id2string(to_string_constant(array).value()).find("%n") !=
         std::string::npos;
}

/// \return whether calls of \p name without body only return a
///   non-deterministic value
static bool is_pure_nondet(const irep_idt &name)
{
  const std::string &s = id2string(name);
  return s.rfind("nondet", 0) == 0 || s.rfind("__VERIFIER_nondet", 0) == 0 ||
         s.rfind(CPROVER_PREFIX, 0) == 0;
}

void its_instruction_writes(
  const goto_programt::instructiont &instruction,
  const its_points_tot &points_to,
  const its_write_summariest *summaries,
  const goto_functionst &functions,
  const namespacet &ns,
  const std::function<void(const its_memory_writet &)> &f)
{
  auto lvalue_write = [&f, &ns](const exprt &lvalue, const std::string &what)
  {
    its_memory_writet w;
    w.kind = its_memory_writet::kindt::LVALUE;
    w.lvalue = its_normalise_lvalue(lvalue, ns);
    w.description = what;
    f(w);
  };
  auto object_write = [&f](const exprt &pointer, const std::string &what)
  {
    if(pointer.type().id() != ID_pointer)
      return;
    its_memory_writet w;
    w.kind = its_memory_writet::kindt::OBJECT;
    w.lvalue = pointer;
    w.description = what;
    f(w);
  };
  auto roots_write = [&f](its_object_roott::kindt kind, const std::string &what)
  {
    its_memory_writet w;
    w.kind = its_memory_writet::kindt::ROOTS;
    its_object_roott root;
    root.kind = kind;
    w.roots.insert(root);
    w.description = what;
    f(w);
  };
  auto streams_write = [&f](const std::string &what)
  {
    its_memory_writet w;
    w.kind = its_memory_writet::kindt::STREAMS;
    w.description = what;
    f(w);
  };

  if(instruction.is_assign())
  {
    lvalue_write(instruction.assign_lhs(), "assignment");
    return;
  }
  if(instruction.is_other())
  {
    const irep_idt &statement = instruction.get_other().get_statement();
    if(
      statement == ID_expression || statement == ID_printf ||
      statement == ID_input || statement == ID_output || statement == ID_fence)
    {
      return;
    }
    const std::string what = "statement " + id2string(statement);
    for(const auto &op : instruction.get_other().operands())
      object_write(op, what);
    roots_write(its_object_roott::kindt::UNKNOWN, what);
    return;
  }
  if(!instruction.is_function_call())
    return;

  if(instruction.call_lhs().is_not_nil())
    lvalue_write(instruction.call_lhs(), "assignment of the return value");

  const exprt &callee = instruction.call_function();
  const auto &arguments = instruction.call_arguments();
  auto unknown_call = [&](const std::string &what)
  {
    roots_write(its_object_roott::kindt::UNKNOWN, what);
    roots_write(its_object_roott::kindt::ERRNO, what);
    streams_write(what);
    for(const auto &argument : arguments)
      object_write(argument, what);
    // the callee may call back into the functions of the model that are
    // visible to it
    if(summaries != nullptr)
    {
      for(const auto &global : summaries->callback_globals())
      {
        const symbolt *symbol = nullptr;
        if(!ns.lookup(global, symbol))
          lvalue_write(symbol->symbol_expr(), what);
      }
    }
  };
  if(callee.id() != ID_symbol)
  {
    unknown_call("call through a function pointer");
    return;
  }
  const irep_idt &name = to_symbol_expr(callee).get_identifier();
  const std::string what = "call to " + id2string(name);
  auto function = functions.function_map.find(name);
  if(
    function != functions.function_map.end() &&
    function->second.body_available())
  {
    const its_write_summaryt *summary =
      summaries == nullptr ? nullptr : summaries->find(name);
    if(summary == nullptr)
    {
      unknown_call(what);
      return;
    }
    if(summary->unknown)
      roots_write(its_object_roott::kindt::UNKNOWN, what);
    if(summary->writes_errno)
      roots_write(its_object_roott::kindt::ERRNO, what);
    if(summary->writes_streams)
      streams_write(what);
    for(const auto &global : summary->globals)
    {
      const symbolt *symbol = nullptr;
      if(!ns.lookup(global, symbol))
        lvalue_write(symbol->symbol_expr(), what);
      else
        roots_write(its_object_roott::kindt::UNKNOWN, what);
    }
    const auto &parameters = function->second.parameter_identifiers;
    for(const auto &entry : summary->parameter_lvalues)
    {
      if(entry.first >= arguments.size() || entry.first >= parameters.size())
      {
        roots_write(its_object_roott::kindt::UNKNOWN, what);
        continue;
      }
      const symbolt &parameter = ns.lookup(parameters[entry.first]);
      exprt argument = arguments[entry.first];
      if(argument.type() != parameter.type)
        argument = typecast_exprt{argument, parameter.type};
      replace_symbolt replace;
      replace.insert(parameter.symbol_expr(), argument);
      for(exprt lvalue : entry.second)
      {
        replace(lvalue);
        lvalue_write(its_normalise_lvalue(lvalue, ns), what);
      }
    }
    for(const auto index : summary->parameter_objects)
    {
      if(index < arguments.size())
        object_write(arguments[index], what);
      else
        roots_write(its_object_roott::kindt::UNKNOWN, what);
    }
    return;
  }

  if(is_pure_nondet(name))
    return;
  const auto effects = its_library_effects(name);
  if(!effects.has_value())
  {
    unknown_call(what + " (no body)");
    return;
  }
  if(!its_library_is_errno_location(name))
  {
    // the library reports errors through errno
    its_memory_writet w;
    w.kind = its_memory_writet::kindt::ROOTS;
    w.roots.insert(
      its_object_roott{its_object_roott::kindt::ERRNO, irep_idt{}, 0});
    w.description = what;
    w.environment = true;
    f(w);
  }
  for(const auto index : effects->written_arguments)
    if(index < arguments.size())
      object_write(arguments[index], what);
  if(effects->written_arguments_from.has_value())
  {
    for(std::size_t i = *effects->written_arguments_from; i < arguments.size();
        ++i)
    {
      object_write(arguments[i], what);
    }
  }
  if(
    effects->printf_format.has_value() &&
    (*effects->printf_format >= arguments.size() ||
     may_write_through_format(arguments[*effects->printf_format])))
  {
    for(std::size_t i = *effects->printf_format + 1; i < arguments.size(); ++i)
      object_write(arguments[i], what);
  }
  for(const auto &global : effects->written_globals)
  {
    // documented outputs of the library function, such as optarg
    const symbolt *symbol = nullptr;
    if(!ns.lookup(global, symbol))
    {
      its_memory_writet w;
      w.kind = its_memory_writet::kindt::LVALUE;
      w.lvalue = symbol->symbol_expr();
      w.description = what;
      w.environment = true;
      f(w);
    }
  }
  if(effects->writes_streams)
    streams_write(what);
  if(effects->unknown)
    unknown_call(what);
}

bool its_write_summaryt::operator==(const its_write_summaryt &other) const
{
  return unknown == other.unknown && writes_errno == other.writes_errno &&
         writes_streams == other.writes_streams && globals == other.globals &&
         parameter_lvalues == other.parameter_lvalues &&
         parameter_objects == other.parameter_objects;
}

namespace
{
/// Adds the write \p write of a function to its summary \p summary.
class summary_buildert
{
public:
  summary_buildert(
    its_write_summaryt &summary,
    const its_points_tot &points_to,
    const goto_functiont &function,
    const namespacet &ns)
    : summary(summary), points_to(points_to), ns(ns)
  {
    const auto &parameters = function.parameter_identifiers;
    for(std::size_t i = 0; i < parameters.size(); ++i)
    {
      parameter_index.emplace(parameters[i], i);
      own.insert(parameters[i]);
    }
    for(const auto &instruction : function.body.instructions)
    {
      if(instruction.is_decl())
        own.insert(instruction.decl_symbol().get_identifier());
    }
  }

  void operator()(const its_memory_writet &write)
  {
    switch(write.kind)
    {
    case its_memory_writet::kindt::STREAMS:
      summary.writes_streams = true;
      return;
    case its_memory_writet::kindt::ROOTS:
      add_roots(write.roots);
      return;
    case its_memory_writet::kindt::OBJECT:
      add_roots(points_to.roots(write.lvalue));
      return;
    case its_memory_writet::kindt::LVALUE:
      add_lvalue(write.lvalue);
      return;
    }
  }

private:
  its_write_summaryt &summary;
  const its_points_tot &points_to;
  const namespacet &ns;
  std::map<irep_idt, std::size_t> parameter_index;
  /// The parameters and the local variables that the function declares
  std::set<irep_idt> own;

  void add_symbol(const irep_idt &identifier)
  {
    const symbolt *symbol = nullptr;
    if(ns.lookup(identifier, symbol))
      summary.unknown = true;
    else if(symbol->is_static_lifetime || own.count(identifier) == 0)
    {
      // a variable that callers may see: one of static lifetime, or a local
      // of another function, such as a variable of the enclosing function
      // that a GCC nested function accesses
      summary.globals.insert(identifier);
    }
  }

  void add_roots(const its_rootst &roots)
  {
    for(const auto &root : roots)
    {
      switch(root.kind)
      {
      case its_object_roott::kindt::SYMBOL:
        add_symbol(root.identifier);
        break;
      case its_object_roott::kindt::PARAMETER:
      {
        auto it = parameter_index.find(root.identifier);
        if(it != parameter_index.end())
          summary.parameter_objects.insert(it->second);
        else
          summary.unknown = true;
        break;
      }
      case its_object_roott::kindt::UNKNOWN:
        summary.unknown = true;
        break;
      case its_object_roott::kindt::ERRNO:
        summary.writes_errno = true;
        break;
      case its_object_roott::kindt::HEAP:
      case its_object_roott::kindt::READ_ONLY:
        break;
      }
    }
  }

  void add_lvalue(const exprt &lvalue)
  {
    const auto path = its_decompose_lvalue(lvalue, ns);
    if(!path.has_value())
    {
      add_roots(lvalue_roots(lvalue, points_to));
      return;
    }
    if(!path->through_pointer)
    {
      add_symbol(to_symbol_expr(path->root).get_identifier());
      return;
    }
    const bool constant_steps = std::all_of(
      path->steps.begin(),
      path->steps.end(),
      [](const its_lvalue_patht::stept &s)
      { return s.index.is_nil() || s.index.is_constant(); });
    // only lvalues whose root is the parameter itself (no casts, no
    // offsets), so that the summaries stay finite under recursion
    if(path->root.id() == ID_symbol && constant_steps)
    {
      const irep_idt &identifier = to_symbol_expr(path->root).get_identifier();
      auto it = parameter_index.find(identifier);
      if(it != parameter_index.end() && !points_to.is_assigned(identifier))
      {
        // a write to p->f, where p is a parameter that keeps its value
        summary.parameter_lvalues[it->second].insert(
          its_normalise_lvalue(lvalue, ns));
        return;
      }
    }
    add_roots(points_to.roots(path->root));
  }
};
} // namespace

its_write_summariest::its_write_summariest(
  const goto_functionst &functions,
  const namespacet &ns,
  const its_model_factst &facts)
{
  std::map<irep_idt, std::unique_ptr<its_points_tot>> points_to;
  for(const auto &f : functions.function_map)
  {
    if(!f.second.body_available())
      continue;
    points_to.emplace(
      f.first,
      std::make_unique<its_points_tot>(
        f.second.body,
        f.second.parameter_identifiers,
        functions,
        ns,
        facts,
        false));
    summaries[f.first];
  }

  // functions that code outside the model may call: those with external
  // linkage and those whose address is taken (but not the entry point and
  // initialisation code that CBMC adds)
  std::vector<irep_idt> visible;
  for(const auto &entry : summaries)
  {
    const symbolt *symbol = nullptr;
    if(id2string(entry.first).rfind(CPROVER_PREFIX, 0) == 0)
      continue;
    if(
      ns.lookup(entry.first, symbol) || !symbol->is_file_local ||
      facts.address_taken.count(entry.first) != 0)
    {
      visible.push_back(entry.first);
    }
  }

  // the summaries only grow, and they are bounded by the program text
  for(bool changed = true; changed;)
  {
    changed = false;
    for(const auto &f : visible)
    {
      const auto &globals = summaries.at(f).globals;
      const std::size_t before = callback_globals_set.size();
      callback_globals_set.insert(globals.begin(), globals.end());
      changed |= callback_globals_set.size() != before;
    }
    for(auto &entry : summaries)
    {
      const auto &function = functions.function_map.at(entry.first);
      const its_points_tot &pt = *points_to.at(entry.first);
      its_write_summaryt summary;
      summary_buildert builder{summary, pt, function, ns};
      // One std::function for the whole body: passing the builder itself
      // converts it at each call, which copies its map of parameters and
      // its set of locals per instruction (quadratic in the size of
      // functions with many locals, minutes for Rust models).
      const std::function<void(const its_memory_writet &)> add =
        [&builder](const its_memory_writet &write) { builder(write); };
      for(const auto &instruction : function.body.instructions)
        its_instruction_writes(instruction, pt, this, functions, ns, add);
      if(summary != entry.second)
      {
        entry.second = std::move(summary);
        changed = true;
      }
    }
  }
}

const its_write_summaryt *
its_write_summariest::find(const irep_idt &function) const
{
  auto it = summaries.find(function);
  return it == summaries.end() ? nullptr : &it->second;
}
