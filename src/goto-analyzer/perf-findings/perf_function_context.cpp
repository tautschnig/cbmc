/*******************************************************************\

Module: Performance findings: per-function alias information

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings: per-function alias information

#include "perf_function_context.h"

#include <util/cprover_prefix.h>
#include <util/expr_util.h>
#include <util/namespace.h>
#include <util/pointer_expr.h>
#include <util/prefix.h>
#include <util/std_code.h>
#include <util/std_expr.h>
#include <util/string_constant.h>
#include <util/symbol.h>

#include <langapi/language_util.h>

#include "perf_library.h"
#include "perf_util.h"

#include <algorithm>

function_contextt::function_contextt(
  const irep_idt &function_id,
  const goto_functiont &goto_function,
  const namespacet &ns,
  const summariest &summaries,
  const perf_type_factst &type_facts)
  : function_id{function_id},
    goto_function{goto_function},
    ns{ns},
    summaries{summaries},
    type_facts{type_facts},
    local_may_alias{goto_function}
{
  for(std::size_t i = 0; i < goto_function.parameter_identifiers.size(); ++i)
  {
    parameter_index[goto_function.parameter_identifiers[i]] = i;
  }
  const symbolt *symbol = nullptr;
  if(!ns.lookup(function_id, symbol) && symbol->type.id() == ID_code)
  {
    const auto &parameters = to_code_type(symbol->type).parameters();
    if(parameters.size() == goto_function.parameter_identifiers.size())
    {
      // (an irep comment, so that it does not take part in type equality)
      static const irep_idt rust_reference{"#rust_reference"};
      for(const auto &parameter : parameters)
        rust_references.push_back(parameter.get(rust_reference));
    }
  }
  const symbolt *function_symbol = nullptr;
  jvm = !ns.lookup(function_id, function_symbol) &&
        function_symbol->mode == ID_java;
  forall_goto_program_instructions(t, goto_function.body)
  {
    const exprt *lhs = t->is_assign()          ? &t->assign_lhs()
                       : t->is_function_call() ? &t->call_lhs()
                                               : nullptr;
    if(lhs != nullptr && lhs->id() == ID_symbol)
      definitions[to_symbol_expr(*lhs).identifier()].push_back(t);
  }
  for(const auto &instruction : goto_function.body.instructions)
  {
    if(
      instruction.is_function_call() &&
      instruction.call_lhs().id() == ID_symbol &&
      instruction.call_lhs().type().id() == ID_pointer)
    {
      opaque_pointers.insert(
        to_symbol_expr(instruction.call_lhs()).identifier());
    }
  }
}

bool function_contextt::is_short_literal_pointer(
  const irep_idt &identifier,
  std::size_t limit) const
{
  if(modified_globals == nullptr || modified_globals->count(identifier) != 0)
    return false;
  const symbolt *symbol = nullptr;
  if(ns.lookup(identifier, symbol) || !symbol->is_file_local)
    return false;
  const exprt &value = skip_typecast(symbol->value);
  if(value.id() != ID_address_of)
    return false;
  const exprt &object = to_address_of_expr(value).object();
  const exprt &array =
    object.id() == ID_index ? to_index_expr(object).array() : object;
  return array.id() == ID_string_constant &&
         to_string_constant(array).value().size() <= limit;
}

std::string function_contextt::to_string(const exprt &expr) const
{
  return from_expr(ns, function_id, expr);
}

perf_effectst function_contextt::call_effects(const irep_idt &callee) const
{
  if(callee.empty())
  {
    perf_effectst effects;
    effects.unknown = true;
    return effects;
  }
  if(const auto library = perf_library_effects(callee))
    return *library;
  const auto summary = summaries.find(callee);
  if(summary != summaries.end())
    return summary->second.effects;
  perf_effectst effects;
  effects.unknown = true;
  return effects;
}

std::vector<irep_idt>
function_contextt::call_targets(goto_programt::const_targett call) const
{
  return call_targets(call, perf_function_pointerst::max_candidates);
}

std::vector<irep_idt> function_contextt::call_targets(
  goto_programt::const_targett call,
  std::size_t limit) const
{
  const irep_idt callee = perf_callee_name(call->call_function());
  if(
    !callee.empty() &&
    (perf_library_effects(callee).has_value() || summaries.count(callee) != 0 ||
     call->call_function().id() == ID_symbol))
  {
    return {callee};
  }
  // A local function pointer that the function only assigns addresses of
  // functions: `add = unique ? add_unique : add_any; add(set, x);`.
  const exprt &f = skip_typecast(call->call_function());
  if(
    f.id() == ID_dereference &&
    skip_typecast(to_dereference_expr(f).pointer()).id() == ID_symbol)
  {
    const irep_idt &pointer =
      to_symbol_expr(skip_typecast(to_dereference_expr(f).pointer()))
        .identifier();
    const auto assignments = definitions.find(pointer);
    if(
      !is_global(pointer) && !is_dirty(pointer) &&
      parameter_index.count(pointer) == 0 && assignments != definitions.end())
    {
      std::vector<irep_idt> result;
      bool all = true;
      for(const auto &t : assignments->second)
      {
        const exprt &value =
          t->is_assign() ? skip_typecast(t->assign_rhs()) : exprt{};
        if(
          value.id() == ID_address_of &&
          to_address_of_expr(value).object().id() == ID_symbol &&
          to_address_of_expr(value).object().type().id() == ID_code)
        {
          const irep_idt &target =
            to_symbol_expr(to_address_of_expr(value).object()).identifier();
          if(std::find(result.begin(), result.end(), target) == result.end())
            result.push_back(target);
        }
        else
          all = false;
      }
      if(all && !result.empty())
        return result;
    }
  }
  if(function_pointers != nullptr)
  {
    if(
      const auto targets =
        function_pointers->candidates(call->call_function(), ns, limit))
    {
      return *targets;
    }
  }
  return {};
}

perf_effectst
function_contextt::call_effects(goto_programt::const_targett call) const
{
  const std::vector<irep_idt> targets = call_targets(call);
  if(targets.empty())
    return call_effects(irep_idt{});
  perf_effectst result;
  for(const auto &target : targets)
    result.join(call_effects(target));
  return result;
}

const perf_traversalt *
function_contextt::call_traversal(const irep_idt &callee) const
{
  if(const auto library = perf_library_traversal(callee))
    return library;
  const auto summary = summaries.find(callee);
  if(
    summary == summaries.end() || summary->second.traversal.arguments.empty() ||
    summary->second.effects.unknown)
  {
    return nullptr;
  }
  // The function must not modify what it traverses (it may write other
  // memory, e.g. a cache of its result, and allocate).
  const perf_effectst &effects = summary->second.effects;
  for(const auto &argument : summary->second.traversal.arguments)
  {
    if(effects.writes_argument(argument.pointer))
      return nullptr;
    if(
      argument.reads_untyped &&
      (!effects.written_globals.empty() || !effects.written_arguments.empty()))
    {
      return nullptr;
    }
    for(const auto &written : effects.written_fields)
    {
      for(const auto &read : argument.read_fields)
      {
        if(type_facts.overlaps(written, read))
          return nullptr;
      }
    }
  }
  return &summary->second.traversal;
}

const perf_accumulatort *
function_contextt::call_accumulator(const irep_idt &callee) const
{
  if(const auto library = perf_library_accumulator(callee))
    return library;
  const auto summary = summaries.find(callee);
  if(summary == summaries.end() || !summary->second.accumulator.has_value())
    return nullptr;
  return &*summary->second.accumulator;
}

pointer_targetst function_contextt::targets(
  goto_programt::const_targett t,
  const exprt &pointer) const
{
  pointer_targetst result;
  // local_may_aliast gives the result of a call, and an uninitialised
  // pointer, an alias set without any object: it may point anywhere.
  bool known = false;
  for(const exprt &object : local_may_alias.get(t, pointer))
  {
    if(
      object.id() == ID_symbol &&
      parameter_index.count(to_symbol_expr(object).identifier()) == 0 &&
      !is_global(to_symbol_expr(object).identifier()))
    {
      // Another local pointer: its own targets are in the same set, unless
      // it holds the result of a call, which may point anywhere.
      const irep_idt &identifier = to_symbol_expr(object).identifier();
      if(opaque_pointers.count(identifier) != 0)
      {
        known = true;
        call_result_targets(identifier, result);
      }
      continue;
    }
    known = true;
    if(object.id() == ID_unknown || object.id() == ID_integer_address_object)
      result.unknown = true;
    else if(object.id() == ID_null_object)
    {
    }
    else if(object.id() == ID_dynamic_object)
      result.heap = true;
    else if(object.id() == ID_symbol)
    {
      const irep_idt &identifier = to_symbol_expr(object).identifier();
      const auto parameter = parameter_index.find(identifier);
      if(parameter != parameter_index.end())
      {
        result.parameters.insert(parameter->second);
        result.foreign = true;
      }
      else if(is_global(identifier))
      {
        result.foreign = true;
        result.global_pointers.insert(identifier);
      }
    }
    else if(object.id() == ID_address_of)
    {
      const exprt &target = to_address_of_expr(object).object();
      const exprt &root = perf_lhs_root(target);
      if(root.id() == ID_string_constant)
        result.string_literal = true;
      else if(root.id() == ID_symbol)
      {
        const irep_idt &identifier = to_symbol_expr(root).identifier();
        result.objects.insert(identifier);
        if(is_global(identifier))
          result.foreign = true;
      }
      else
        result.unknown = true;
    }
    else
      result.unknown = true;
  }
  if(!known)
    result.unknown = true;
  return result;
}

void function_contextt::call_result_targets(
  const irep_idt &identifier,
  pointer_targetst &result) const
{
  const auto definitions = this->definitions.find(identifier);
  if(definitions == this->definitions.end())
  {
    result.unknown = true;
    return;
  }
  // A reallocation in a loop reaches its own result.
  if(!resolving.insert(identifier).second)
  {
    result.heap = true;
    return;
  }
  for(const auto &t : definitions->second)
  {
    if(!t->is_function_call())
    {
      result.unknown = true;
      continue;
    }
    const irep_idt callee = perf_callee_name(t->call_function());
    const auto library = perf_library_effects(callee);
    const auto *summary = body_summary(callee);
    const perf_accumulatort *accumulator = call_accumulator(callee);
    if(
      accumulator != nullptr &&
      accumulator->kind == perf_accumulationt::REALLOC &&
      accumulator->target < t->call_arguments().size())
    {
      // A reallocation: the block the argument points to, moved.
      const pointer_targetst block =
        targets(t, t->call_arguments()[accumulator->target]);
      result.unknown |= block.unknown;
      result.foreign |= block.foreign;
      result.heap = true;
      result.parameters.insert(
        block.parameters.begin(), block.parameters.end());
      result.objects.insert(block.objects.begin(), block.objects.end());
      result.global_pointers.insert(
        block.global_pointers.begin(), block.global_pointers.end());
    }
    else if(
      (library.has_value() && library->allocates && !library->unknown &&
       !library->untyped_writes_anywhere &&
       library->written_arguments.empty() && accumulator == nullptr &&
       !perf_library_string_overwrite(callee)) ||
      (summary != nullptr && summary->returns_fresh))
    {
      // Fresh memory (malloc, strdup, a constructor).
      result.heap = true;
    }
    else
      result.unknown = true;
  }
  resolving.erase(identifier);
}

/// \return the allocation that \p pointer, a local of a JVM function, holds
///   in all its definitions (through copies), if there is one
static std::optional<goto_programt::const_targett> jvm_allocation_site(
  const function_contextt &context,
  const exprt &pointer,
  std::size_t depth = 0)
{
  const exprt &p = skip_typecast(pointer);
  if(p.id() != ID_symbol || depth > 4)
    return {};
  const irep_idt &identifier = to_symbol_expr(p).identifier();
  if(
    context.parameter_index.count(identifier) != 0 ||
    context.is_global(identifier))
    return {};
  const auto d = context.definitions.find(identifier);
  if(d == context.definitions.end() || d->second.empty())
    return {};
  std::optional<goto_programt::const_targett> site;
  for(const auto &definition : d->second)
  {
    if(!definition->is_assign())
      return {};
    const exprt &rhs = skip_typecast(definition->assign_rhs());
    std::optional<goto_programt::const_targett> s;
    if(
      rhs.id() == ID_side_effect &&
      to_side_effect_expr(rhs).get_statement() == ID_allocate)
    {
      s = definition;
    }
    else
      s = jvm_allocation_site(context, rhs, depth + 1);
    if(!s.has_value() || (site.has_value() && *site != *s))
      return {};
    site = s;
  }
  return site;
}

bool function_contextt::distinct_jvm_objects(const exprt &a, const exprt &b)
  const
{
  if(!jvm)
    return false;
  const auto site_a = jvm_allocation_site(*this, a);
  const auto site_b = jvm_allocation_site(*this, b);
  if(site_a.has_value() && site_b.has_value())
    return *site_a != *site_b;
  auto unassigned_parameter = [this](const exprt &pointer)
  {
    const exprt &p = skip_typecast(pointer);
    return p.id() == ID_symbol &&
           parameter_index.count(to_symbol_expr(p).identifier()) != 0 &&
           definitions.count(to_symbol_expr(p).identifier()) == 0;
  };
  return (site_a.has_value() && unassigned_parameter(b)) ||
         (site_b.has_value() && unassigned_parameter(a));
}

bool function_contextt::may_alias(
  goto_programt::const_targett t,
  const exprt &a,
  const exprt &b) const
{
  // Rust: a `&mut` reference parameter does not alias any other reference
  // parameter while the function runs (not even through pointers derived
  // from them, which are in their referents).
  const auto pa = reference_parameter(a);
  const auto pb = reference_parameter(b);
  if(pa.has_value() && pb.has_value() && distinct_references(*pa, *pb))
    return false;
  if(distinct_jvm_objects(a, b))
    return false;
  if(local_may_alias.aliases(t, a, b))
    return true;
  const pointer_targetst ta = targets(t, a);
  const pointer_targetst tb = targets(t, b);
  return ta.unknown || tb.unknown || (ta.foreign && tb.foreign);
}

std::optional<std::size_t>
function_contextt::reference_parameter(const exprt &pointer) const
{
  const exprt *p = &skip_typecast(pointer);
  for(std::size_t depth = 0; depth < 16; ++depth)
  {
    if(p->id() == ID_symbol)
    {
      const irep_idt &identifier = to_symbol_expr(*p).identifier();
      const auto parameter = parameter_index.find(identifier);
      if(
        parameter == parameter_index.end() ||
        parameter->second >= rust_references.size() ||
        rust_references[parameter->second].empty() ||
        definitions.count(identifier) != 0 || is_dirty(identifier))
      {
        return {};
      }
      return parameter->second;
    }
    if(p->id() != ID_address_of)
      return {};
    // the object of `&...`: a member or element of the referent
    const exprt *object = &to_address_of_expr(*p).object();
    while(object->id() == ID_member || object->id() == ID_index)
      object = &to_multi_ary_expr(*object).op0();
    if(object->id() != ID_dereference)
      return {};
    p = &skip_typecast(to_dereference_expr(*object).pointer());
  }
  return {};
}

bool function_contextt::distinct_references(std::size_t i, std::size_t j) const
{
  if(i == j || i >= rust_references.size() || j >= rust_references.size())
    return false;
  const irep_idt &ri = rust_references[i];
  const irep_idt &rj = rust_references[j];
  return !ri.empty() && !rj.empty() && (ri == "mut" || rj == "mut");
}

/// \return true if \p identifier is a global of CBMC's pointer
///   instrumentation that a model assigns but the program does not read
///   (Kani's models update `__CPROVER_dead_object` at every `StorageDead`)
static bool instrumentation_global(const irep_idt &identifier)
{
  return identifier == "__CPROVER_dead_object";
}

perf_effectst function_contextt::write_effect(
  goto_programt::const_targett t,
  const exprt &pointer) const
{
  perf_effectst result;
  const pointer_targetst target = targets(t, pointer);
  if(target.unknown)
    result.untyped_writes_anywhere = true;
  for(const auto &object : target.objects)
  {
    // (Functions are not written.)
    const symbolt *symbol = nullptr;
    if(
      is_global(object) && !instrumentation_global(object) &&
      (ns.lookup(object, symbol) || symbol->type.id() != ID_code))
    {
      result.written_globals.insert(object);
    }
  }
  // A global pointer that is not a parameter.
  if(target.foreign && target.parameters.empty() && target.objects.empty())
    result.untyped_writes_anywhere = true;
  result.written_arguments = target.parameters;
  // A write of a whole struct through the pointer writes its members.
  const exprt &p = skip_typecast(pointer);
  if(p.type().id() == ID_pointer)
  {
    for(const auto &field :
        perf_whole_object_fields(to_pointer_type(p.type()).base_type(), ns))
    {
      result.written_fields.insert(field);
    }
  }
  return result;
}

std::optional<perf_fieldt>
function_contextt::typed_member(const exprt &lhs) const
{
  const exprt *e = &lhs;
  while(e->id() == ID_index &&
        to_index_expr(*e).array().type().id() == ID_array)
  {
    e = &to_index_expr(*e).array();
  }
  if(e->id() != ID_member)
    return {};
  const auto field = perf_member_field(*e, ns);
  if(!field.has_value() || type_facts.is_address_taken(*field))
    return {};
  // An array member is accessed through pointers once it decays; its
  // address is then taken. A struct member is written as a whole.
  const typet &type = e->type();
  if(type.id() == ID_struct_tag || type.id() == ID_union_tag)
    return {};
  return field;
}

perf_effectst function_contextt::lhs_effect(
  goto_programt::const_targett t,
  const exprt &lhs) const
{
  perf_effectst result;
  const exprt &root = perf_lhs_root(lhs);
  if(const auto field = typed_member(lhs))
  {
    // A member whose address is not taken can only be accessed as that
    // member: describe the write by the member alone.
    if(root.id() == ID_symbol && !is_global(to_symbol_expr(root).identifier()))
    {
      return result;
    }
    result.written_fields.insert(*field);
    return result;
  }
  if(root.id() == ID_symbol)
  {
    const irep_idt &identifier = to_symbol_expr(root).identifier();
    if(is_global(identifier) && !instrumentation_global(identifier))
      result.written_globals.insert(identifier);
  }
  else if(root.id() == ID_dereference)
  {
    // A member (or an element of an array member) written through a
    // pointer, whose address is taken elsewhere: still only that member is
    // written, not the whole object the pointer points to (field-based, as
    // in typed_member; pointers to scalars that alias the member are
    // written through as untyped writes, which are recorded where they
    // occur).
    const exprt *e = &lhs;
    while(e->id() == ID_index &&
          to_index_expr(*e).array().type().id() == ID_array)
    {
      e = &to_index_expr(*e).array();
    }
    if(e->id() == ID_member)
    {
      if(const auto field = perf_member_field(*e, ns))
      {
        result.written_fields = perf_whole_object_fields(lhs.type(), ns);
        result.written_fields.insert(*field);
        return result;
      }
    }
    result = write_effect(t, to_dereference_expr(root).pointer());
    // Only what lhs denotes is written, not all of the object the pointer
    // points to.
    result.written_fields = perf_whole_object_fields(lhs.type(), ns);
  }
  else
    result.unknown = true;
  return result;
}

std::optional<goto_programt::const_targett>
function_contextt::single_definition(const irep_idt &identifier) const
{
  const auto definition = definitions.find(identifier);
  if(
    definition == definitions.end() || definition->second.size() != 1 ||
    !definition->second.front()->is_assign() || is_dirty(identifier) ||
    is_global(identifier))
  {
    return {};
  }
  return definition->second.front();
}

std::optional<perf_patht> function_contextt::value_path(
  const exprt &pointer,
  bool locals,
  std::optional<goto_programt::const_targett> at) const
{
  return value_path(pointer, locals, at, 0);
}

std::optional<perf_patht>
function_contextt::lvalue_path(const exprt &lvalue, bool locals) const
{
  return lvalue_path(lvalue, locals, {}, 0);
}

bool function_contextt::unassigned_before(
  const irep_idt &identifier,
  goto_programt::const_targett at) const
{
  auto entry = reached_by_assignment.find(identifier);
  if(entry == reached_by_assignment.end())
  {
    std::set<unsigned> &reached = reached_by_assignment[identifier];
    std::vector<goto_programt::const_targett> work;
    const auto definitions = this->definitions.find(identifier);
    if(definitions != this->definitions.end())
      work = definitions->second;
    while(!work.empty())
    {
      const auto t = work.back();
      work.pop_back();
      for(const auto &successor : goto_function.body.get_successors(t))
      {
        if(reached.insert(successor->location_number).second)
          work.push_back(successor);
      }
    }
    entry = reached_by_assignment.find(identifier);
  }
  return entry->second.count(at->location_number) == 0;
}

bool function_contextt::is_global_root(const irep_idt &identifier) const
{
  if(
    !is_global(identifier) || parameter_index.count(identifier) != 0 ||
    has_prefix(id2string(identifier), CPROVER_PREFIX))
  {
    return false;
  }
  const symbolt *symbol = nullptr;
  return !ns.lookup(identifier, symbol) && symbol->is_static_lifetime &&
         !symbol->is_type && symbol->type.id() != ID_code;
}

std::optional<perf_patht> function_contextt::value_path(
  const exprt &pointer,
  bool locals,
  std::optional<goto_programt::const_targett> at,
  std::size_t depth) const
{
  if(depth > 8)
    return {};
  const exprt &p = skip_typecast(pointer);
  if(p.id() == ID_symbol)
  {
    const irep_idt &identifier = to_symbol_expr(p).identifier();
    // In summaries: the object a global pointer points to.
    if(!locals && p.type().id() == ID_pointer && is_global_root(identifier))
    {
      auto result = lvalue_path(p, locals, at, depth + 1);
      if(!result.has_value() || !result->append(perf_path_stept{true, {}}))
        return {};
      return result;
    }
    const auto parameter = parameter_index.find(identifier);
    if(
      parameter != parameter_index.end() && !is_dirty(identifier) &&
      (definitions.count(identifier) == 0 ||
       (at.has_value() && unassigned_before(identifier, *at))))
    {
      perf_patht result;
      result.parameter = parameter->second;
      return result;
    }
    if(const auto definition = single_definition(identifier))
    {
      if(
        auto result =
          value_path((*definition)->assign_rhs(), locals, {}, depth + 1))
      {
        return result;
      }
    }
    if(!locals || p.type().id() != ID_pointer)
      return {};
    perf_patht result;
    result.root = perf_patht::roott::POINTEE;
    result.variable = identifier;
    return result;
  }
  if(p.id() == ID_address_of)
    return lvalue_path(to_address_of_expr(p).object(), locals, at, depth + 1);
  if((p.id() == ID_plus || p.id() == ID_minus) && p.type().id() == ID_pointer)
  {
    for(const auto &op : p.operands())
    {
      if(op.type().id() == ID_pointer)
        return value_path(op, locals, at, depth + 1);
    }
    return {};
  }
  if(p.id() == ID_member || p.id() == ID_index || p.id() == ID_dereference)
  {
    // A pointer loaded from memory: the object it points to.
    auto result = lvalue_path(p, locals, at, depth + 1);
    if(!result.has_value() || !result->append(perf_path_stept{true, {}}))
      return {};
    return result;
  }
  return {};
}

std::optional<perf_patht> function_contextt::lvalue_path(
  const exprt &lvalue,
  bool locals,
  std::optional<goto_programt::const_targett> at,
  std::size_t depth) const
{
  if(depth > 8)
    return {};
  if(lvalue.id() == ID_typecast)
    return lvalue_path(to_typecast_expr(lvalue).op(), locals, at, depth + 1);
  if(lvalue.id() == ID_dereference)
  {
    return value_path(
      to_dereference_expr(lvalue).pointer(), locals, at, depth + 1);
  }
  if(lvalue.id() == ID_member)
  {
    const auto field = perf_member_field(lvalue, ns);
    auto result =
      lvalue_path(to_member_expr(lvalue).struct_op(), locals, at, depth + 1);
    if(
      !field.has_value() || !result.has_value() ||
      !result->append(perf_path_stept{false, *field}))
    {
      return {};
    }
    return result;
  }
  if(lvalue.id() == ID_index)
  {
    const exprt &array = to_index_expr(lvalue).array();
    if(array.type().id() == ID_array)
      return lvalue_path(array, locals, at, depth + 1);
    return {};
  }
  if(
    lvalue.id() == ID_symbol && !locals &&
    is_global_root(to_symbol_expr(lvalue).identifier()))
  {
    perf_patht result;
    result.root = perf_patht::roott::GLOBAL;
    result.variable = to_symbol_expr(lvalue).identifier();
    return result;
  }
  if(lvalue.id() == ID_symbol && locals)
  {
    perf_patht result;
    result.root = perf_patht::roott::VARIABLE;
    result.variable = to_symbol_expr(lvalue).identifier();
    return result;
  }
  return {};
}
