/*******************************************************************\

Module: Symbolic Execution

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Symbolic Execution: annotations of plain accesses for the data-race
/// check of the memory model, and whether accesses are atomic

#include <util/byte_operators.h>
#include <util/c_types.h>
#include <util/expr_util.h>
#include <util/pointer_expr.h>
#include <util/symbol_table_base.h>

#include "goto_symex.h"
#include "race_access.h"

#include <algorithm>

const irep_idt &race_index_step()
{
  static const irep_idt step{"[]"};
  return step;
}

const irep_idt &race_access_comment()
{
  static const irep_idt comment{"#race_access"};
  return comment;
}

/// \p type, or the struct or union that it is a tag of.
static const typet &follow_compound(const typet &type, const namespacet &ns)
{
  if(type.id() == ID_struct_tag || type.id() == ID_union_tag)
    return ns.follow_tag(to_struct_or_union_tag_type(type));
  return type;
}

bool race_step(race_objectt &object, const irep_idt &step, const namespacet &ns)
{
  const typet &type = follow_compound(object.type, ns);
  typet part;
  if(step == race_index_step())
  {
    if(type.id() == ID_array)
      part = to_array_type(type).element_type();
    else if(type.id() == ID_vector)
      part = to_vector_type(type).element_type();
    else
      return false;
  }
  else if(type.id() == ID_struct || type.id() == ID_union)
  {
    const struct_union_typet &compound = to_struct_union_type(type);
    if(step.empty() || !compound.has_component(step))
      return false;
    if(type.id() == ID_union && !object.union_prefix.has_value())
    {
      object.union_prefix = object.path.size();
      object.union_type = object.type;
      object.union_atomic = object.atomic;
    }
    part = compound.get_component(step).type();
  }
  else if((type.id() == ID_array || type.id() == ID_vector) && !step.empty())
  {
    // the array of a member of the elements of an array that field
    // sensitivity divides by member (see field_sensitivityt): the member of
    // any element
    race_objectt element = object;
    if(
      !race_step(element, race_index_step(), ns) ||
      !race_step(element, step, ns))
    {
      return false;
    }
    object = std::move(element);
    return true;
  }
  else
    return false;

  object.path.push_back(step);
  object.atomic = object.atomic || part.get_bool(ID_C_atomic);
  object.type = std::move(part);
  return true;
}

std::optional<race_objectt> race_object(const exprt &expr, const namespacet &ns)
{
  if(expr.id() == ID_symbol)
  {
    // a field-sensitive SSA expression: a part of its symbol's object
    if(
      is_ssa_expr(expr) &&
      to_ssa_expr(expr).get_original_expr().id() != ID_symbol)
    {
      return race_object(to_ssa_expr(expr).get_original_expr(), ns);
    }
    race_objectt object;
    object.object = is_ssa_expr(expr) ? to_ssa_expr(expr).get_object_name()
                                      : to_symbol_expr(expr).identifier();
    // (the types of expressions may lack the qualifier, which is a comment:
    // the equation shares equal types, see
    // symex_target_equationt::merge_ireps)
    const symbolt *symbol;
    object.type = ns.lookup(object.object, symbol) ? expr.type() : symbol->type;
    object.object_type = object.type;
    object.atomic = object.type.get_bool(ID_C_atomic);
    return object;
  }
  else if(expr.id() == ID_member)
  {
    auto object = race_object(to_member_expr(expr).compound(), ns);
    if(
      object.has_value() &&
      race_step(*object, to_member_expr(expr).get_component_name(), ns))
    {
      return object;
    }
  }
  else if(expr.id() == ID_index)
  {
    auto object = race_object(to_index_expr(expr).array(), ns);
    if(object.has_value() && race_step(*object, race_index_step(), ns))
      return object;
  }
  return {};
}

bool has_atomic_part(const typet &type, const namespacet &ns)
{
  const typet &compound = follow_compound(type, ns);
  if(compound.id() == ID_struct || compound.id() == ID_union)
  {
    for(const auto &component : to_struct_union_type(compound).components())
    {
      if(
        component.type().get_bool(ID_C_atomic) ||
        has_atomic_part(component.type(), ns))
      {
        return true;
      }
    }
    return false;
  }
  const typet *element = nullptr;
  if(compound.id() == ID_array)
    element = &to_array_type(compound).element_type();
  else if(compound.id() == ID_vector)
    element = &to_vector_type(compound).element_type();
  return element != nullptr &&
         (element->get_bool(ID_C_atomic) || has_atomic_part(*element, ns));
}

bool is_all_atomic(const typet &type, const namespacet &ns)
{
  if(type.get_bool(ID_C_atomic))
    return true;
  const typet &compound = follow_compound(type, ns);
  if(compound.id() == ID_struct || compound.id() == ID_union)
  {
    const auto &components = to_struct_union_type(compound).components();
    return !components.empty() &&
           std::all_of(
             components.begin(),
             components.end(),
             [&ns](const struct_union_typet::componentt &component)
             { return is_all_atomic(component.type(), ns); });
  }
  else if(compound.id() == ID_array)
    return is_all_atomic(to_array_type(compound).element_type(), ns);
  else if(compound.id() == ID_vector)
    return is_all_atomic(to_vector_type(compound).element_type(), ns);
  return false;
}

/// Whether \p irep, or a part of it that is no comment, has the atomic
/// qualifier.
static bool has_atomic_qualifier(const irept &irep)
{
  if(irep.get_bool(ID_C_atomic))
    return true;
  for(const auto &sub : irep.get_sub())
  {
    if(has_atomic_qualifier(sub))
      return true;
  }
  for(const auto &named : irep.get_named_sub())
  {
    if(!irept::is_comment(named.first) && has_atomic_qualifier(named.second))
      return true;
  }
  return false;
}

bool has_atomic_types(const symbol_table_baset &symbol_table)
{
  for(const auto &entry : symbol_table.symbols)
  {
    if(has_atomic_qualifier(entry.second.type))
      return true;
  }
  return false;
}

bool race_paths_overlap(const race_patht &a, const race_patht &b)
{
  const std::size_t common = std::min(a.size(), b.size());
  return std::equal(a.begin(), a.begin() + common, b.begin());
}

/// Notes that an access of \p object (\p read, \p write: of these kinds)
/// is atomic or not (\p atomic) as the program writes it, if the types
/// that it declares for \p object do not tell (see
/// goto_symex_statet::race_views). \p reinterpreted: the program accesses
/// the bytes of \p object as those of another type.
///
/// An atomic access is noted only where the declared types make the part
/// that the program accesses atomic: the view extends this to the parts
/// that the access also touches (the other members of a union, the array
/// that field sensitivity does not divide), whose plain accesses are all
/// noted (an atomic view of the instruction must not make an access that
/// is not noted atomic, which would hide its races). So an access through
/// an atomic lvalue of a part that is not declared atomic (`*(_Atomic int
/// *)&x` of `int x`) stays plain, and the plain accesses of the elements of
/// an array with atomic parts are noted.
static void note_race_view(
  goto_symex_statet &state,
  const namespacet &ns,
  const race_objectt &object,
  bool atomic,
  bool read,
  bool write,
  bool reinterpreted)
{
  if(reinterpreted)
  {
    // The bytes of the part as those of another type: the whole part. As
    // atomic, only a member of a union that declares atomic members (the C
    // front-end makes a member of a union a byte extract of the union),
    // whose plain accesses are all noted (as the union has an atomic part).
    bool note;
    if(atomic)
    {
      note = follow_compound(object.type, ns).id() == ID_union &&
             !object.atomic && has_atomic_part(object.type, ns);
    }
    else
      note = object.atomic || has_atomic_part(object.type, ns);
    if(note)
    {
      state.race_views.push_back(
        race_viewt{object.object, object.path, atomic, read, write});
    }
    return;
  }
  // (as atomic, the part must be declared atomic, see above)
  if(atomic && !object.atomic)
    return;
  // an access of a member of a union also accesses the others
  const bool in_union = object.union_prefix.has_value();
  const bool declared = in_union ? object.union_atomic : object.atomic;
  const typet &type = in_union ? object.union_type : object.type;
  race_patht path = object.path;
  if(in_union)
    path.resize(*object.union_prefix);
  // An object that field sensitivity does not divide (a large array) is
  // atomic only if all its parts are: the view of an atomic element (or of
  // a part of one) tells, and so do those of the plain accesses of its
  // elements.
  const bool element =
    std::find(path.begin(), path.end(), race_index_step()) != path.end() &&
    (atomic || has_atomic_part(object.object_type, ns));
  if(atomic != declared || has_atomic_part(type, ns) || element)
  {
    state.race_views.push_back(
      race_viewt{object.object, std::move(path), atomic, read, write});
  }
}

/// Whether the data-race check follows the lvalue \p expr: a symbol, a
/// dereference, members and elements of these, and byte extracts (the
/// bytes of a part as another type) of all these.
static bool is_race_lvalue(const exprt &expr)
{
  if(expr.id() == ID_symbol || expr.id() == ID_dereference)
    return true;
  else if(expr.id() == ID_member)
    return is_race_lvalue(to_member_expr(expr).compound());
  else if(expr.id() == ID_index)
    return is_race_lvalue(to_index_expr(expr).array());
  else if(
    expr.id() == ID_byte_extract_little_endian ||
    expr.id() == ID_byte_extract_big_endian)
  {
    return is_race_lvalue(to_byte_extract_expr(expr).op());
  }
  return false;
}

/// The step (see race_patht) to the part \p part of an lvalue (a member or
/// an element), or the empty one for a byte extract.
static irep_idt race_step_of(const exprt &part)
{
  if(part.id() == ID_member)
    return to_member_expr(part).get_component_name();
  else if(part.id() == ID_index)
    return race_index_step();
  return irep_idt{};
}

/// Notes the access of \p lvalue (see is_race_lvalue; \p write: a write,
/// else a read): with a symbol at its root, as note_race_view says; through
/// a dereference, the dereference is annotated (race_access_comment) with how
/// the program accesses the objects that it resolves to (see
/// goto_symext::note_race_dereference).
static void note_race_lvalue(
  exprt &lvalue,
  goto_symex_statet &state,
  const namespacet &ns,
  bool write)
{
  // the parts, from the root (a symbol or a dereference) to the lvalue
  std::vector<exprt *> chain;
  for(exprt *part = &lvalue;; part = &part->operands().front())
  {
    chain.push_back(part);
    if(part->id() == ID_symbol || part->id() == ID_dereference)
      break;
  }
  std::reverse(chain.begin(), chain.end());
  exprt &root = *chain.front();

  // The steps from the root to the first byte extract, if any; the access
  // is atomic if the lvalue or a part (or object) that contains it is of an
  // atomic type, as the program writes it after the last byte extract.
  race_patht steps;
  bool reinterpreted = false;
  std::size_t from = 0;
  bool through_union = false;
  for(std::size_t i = 1; i < chain.size(); ++i)
  {
    const irep_idt step = race_step_of(*chain[i]);
    if(step.empty())
    {
      reinterpreted = true;
      from = i;
    }
    else if(!reinterpreted)
      steps.push_back(step);
    const irep_idt &compound = chain[i - 1]->type().id();
    through_union =
      through_union || compound == ID_union || compound == ID_union_tag;
  }

  // a symbol whose declared types tell (see note_race_view): nothing to do
  const irep_idt &type_id = lvalue.type().id();
  const bool aggregate = type_id == ID_struct || type_id == ID_struct_tag ||
                         type_id == ID_union || type_id == ID_union_tag ||
                         type_id == ID_array || type_id == ID_vector;
  const bool element =
    std::find(steps.begin(), steps.end(), race_index_step()) != steps.end();
  if(
    root.id() == ID_symbol && !reinterpreted && !aggregate && !through_union &&
    !element)
  {
    return;
  }

  // the access as the program writes it: from the root, or from the last
  // byte extract (of the type that it extracts)
  race_objectt written;
  if(from == 0 && root.id() == ID_symbol)
  {
    auto object = race_object(root, ns);
    if(!object.has_value())
      return;
    written = std::move(*object);
  }
  else
  {
    written.type = chain[from]->type();
    written.atomic = written.type.get_bool(ID_C_atomic);
  }
  for(std::size_t i = from + 1; i < chain.size(); ++i)
  {
    if(!race_step(written, race_step_of(*chain[i]), ns))
    {
      written.type = chain[i]->type();
      written.atomic = written.atomic || written.type.get_bool(ID_C_atomic);
    }
  }

  if(root.id() == ID_dereference)
  {
    irept access{race_access_comment()};
    access.set(ID_atomic, written.atomic);
    access.set(ID_assign, write);
    for(const auto &step : steps)
      access.get_sub().emplace_back(step);
    // (a step that race_step does not follow)
    if(reinterpreted)
      access.get_sub().emplace_back(irep_idt{});
    root.set(race_access_comment(), std::move(access));
    return;
  }

  // the part of the symbol's object that the access is of: up to the first
  // byte extract, if any
  if(!reinterpreted)
  {
    note_race_view(state, ns, written, written.atomic, !write, write, false);
    return;
  }
  auto object = race_object(root, ns);
  if(!object.has_value())
    return;
  for(const auto &step : steps)
  {
    if(!race_step(*object, step, ns))
      break;
  }
  note_race_view(state, ns, *object, written.atomic, !write, write, true);
}

/// Notes the accesses of \p expr (see goto_symext::note_race_accesses): its
/// value is read if \p accessed (else, as under an address-of, only its
/// parts are evaluated), and the lvalue is written if \p write.
static void note_race_rec(
  exprt &expr,
  goto_symex_statet &state,
  const namespacet &ns,
  bool accessed,
  bool write)
{
  if(expr.id() == ID_address_of)
  {
    note_race_rec(to_address_of_expr(expr).object(), state, ns, false, false);
    return;
  }
  else if(is_race_lvalue(expr))
  {
    if(accessed)
      note_race_lvalue(expr, state, ns, write);
    // the values that the lvalue evaluates: indices, offsets, the pointer
    for(exprt *part = &expr; part->id() != ID_symbol;
        part = &part->operands().front())
    {
      if(part->id() == ID_dereference)
      {
        note_race_rec(
          to_dereference_expr(*part).pointer(), state, ns, true, false);
        break;
      }
      for(std::size_t i = 1; i < part->operands().size(); ++i)
        note_race_rec(part->operands()[i], state, ns, true, false);
    }
    return;
  }
  else if(write && expr.id() == ID_if)
  {
    note_race_rec(to_if_expr(expr).cond(), state, ns, true, false);
    note_race_rec(to_if_expr(expr).true_case(), state, ns, accessed, write);
    note_race_rec(to_if_expr(expr).false_case(), state, ns, accessed, write);
    return;
  }
  else if(write && expr.id() == ID_typecast)
  {
    note_race_rec(to_typecast_expr(expr).op(), state, ns, accessed, write);
    return;
  }

  for(auto &op : expr.operands())
    note_race_rec(op, state, ns, true, false);
}

void goto_symext::note_race_accesses(exprt &expr, statet &state, bool write)
{
  note_race_rec(expr, state, ns, true, write);
}

/// The objects that the resolution \p value of a dereference may be.
static void race_leaves(const exprt &value, std::vector<const exprt *> &leaves)
{
  if(value.id() == ID_if)
  {
    race_leaves(to_if_expr(value).true_case(), leaves);
    race_leaves(to_if_expr(value).false_case(), leaves);
  }
  else if(value.id() == ID_let)
    race_leaves(to_let_expr(value).where(), leaves);
  else
    leaves.push_back(&value);
}

void goto_symext::note_race_dereference(
  const typet &type,
  const irept &access,
  const exprt &value,
  statet &state)
{
  // how the program accesses the objects: as note_race_accesses noted, or
  // (without its annotation) as the dereference's type says
  bool atomic = type.get_bool(ID_C_atomic);
  bool read = true, write = true;
  race_patht steps;
  if(access.is_not_nil())
  {
    atomic = access.get_bool(ID_atomic);
    write = access.get_bool(ID_assign);
    read = !write;
    for(const auto &step : access.get_sub())
      steps.push_back(step.id());
  }
  std::vector<const exprt *> leaves;
  race_leaves(value, leaves);
  for(const exprt *leaf : leaves)
  {
    // the bytes of the object as those of another type
    bool reinterpreted = leaf->type() != type;
    while(leaf->id() == ID_byte_extract_little_endian ||
          leaf->id() == ID_byte_extract_big_endian || leaf->id() == ID_typecast)
    {
      leaf = &leaf->operands().front();
      reinterpreted = true;
    }
    auto object = race_object(*leaf, ns);
    if(!object.has_value())
      continue;
    for(std::size_t i = 0; !reinterpreted && i < steps.size(); ++i)
      reinterpreted = !race_step(*object, steps[i], ns);
    note_race_view(state, ns, *object, atomic, read, write, reinterpreted);
  }
}

void goto_symext::symex_race_access(
  statet &state,
  const exprt::operandst &arguments,
  bool write)
{
  // Without threads, or without the check, there is nothing to race with.
  if(
    !state.reachable || arguments.size() != 1 ||
    !symex_config.data_race_check || state.threads.size() <= 1)
  {
    symex_transition(state);
    return;
  }

  // The object of the pointer as the program typed it.
  exprt pointer = skip_typecast(arguments.front());
  if(
    pointer.type().id() != ID_pointer ||
    to_pointer_type(pointer.type()).base_type().id() == ID_empty)
  {
    pointer =
      typecast_exprt{arguments.front(), pointer_type(unsigned_char_type())};
  }
  const dereference_exprt object{pointer};

  state.plain_access = true;
  if(write)
  {
    // An assignment of the value it has, atomically: an access, but no
    // change.
    const bool own_section = state.atomic_section_id == 0;
    if(own_section)
    {
      symex_atomic_begin(state);
      target.internal_atomic_sections.insert(state.atomic_section_id);
    }
    const exprt lhs = clean_expr(object, state, true);
    const exprt rhs = clean_expr(object, state, false);
    symex_assign(state, lhs, rhs);
    if(own_section)
      symex_atomic_end(state);
  }
  else
  {
    const exprt read = clean_expr(object, state, false);
    const exprt renamed = state.rename(read, ns).get();
    (void)renamed;
  }
  state.plain_access = false;

  symex_transition(state);
}

void goto_symext::symex_atomic_observe(
  statet &state,
  const exprt::operandst &arguments)
{
  if(
    !state.reachable || arguments.size() != 1 ||
    !symex_config.data_race_check || state.atomic_section_id == 0)
  {
    symex_transition(state);
    return;
  }

  exprt condition = clean_expr(arguments.front(), state, false);
  exprt observes = and_exprt{
    state.guard.as_expr(), state.rename(std::move(condition), ns).get()};
  do_simplify(observes, state.value_set);
  auto entry =
    target.observing_atomic_sections.emplace(state.atomic_section_id, observes);
  if(!entry.second)
    entry.first->second = or_exprt{entry.first->second, std::move(observes)};

  symex_transition(state);
}
