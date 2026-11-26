/*******************************************************************\

Module: Dynamic frame condition checking

Author: Remi Delmas, delmasrd@amazon.com

\*******************************************************************/
#include "dfcc_infer_loop_assigns.h"

#include <util/c_types.h>
#include <util/cprover_prefix.h>
#include <util/find_symbols.h>
#include <util/pointer_expr.h>
#include <util/prefix.h>
#include <util/std_code.h>

#include <goto-programs/goto_inline.h>
#include <goto-programs/pointer_arithmetic.h>

#include <analyses/local_may_alias.h>
#include <goto-instrument/contracts/utils.h>

#include "dfcc_is_cprover_symbol.h"
#include "dfcc_loop_nesting_graph.h"
#include "dfcc_root_object.h"
#include "dfcc_utils.h"

#include <algorithm>

/// Whether \p id is a havoc function of --thread-modular (the writes of
/// other threads to the objects that a mutex protects, which the thread's
/// acquisitions of the mutex call): unlike the rest of the runtime, see
/// dfcc_is_thread_modular_runtime_symbol, its writes are a loop's.
static bool is_havoc_function(const irep_idt &id)
{
  return id.starts_with(CPROVER_PREFIX "thread_modular_havoc$");
}

/// Builds a call expression `object_whole(expr)`
static exprt
make_object_whole_call_expr(const exprt &expr, const namespacet &ns)
{
  const symbolt &object_whole_sym = ns.lookup(CPROVER_PREFIX "object_whole");
  const code_typet &object_whole_code_type =
    to_code_type(object_whole_sym.type);
  return side_effect_expr_function_callt(
    object_whole_sym.symbol_expr(),
    {{expr}},
    object_whole_code_type.return_type(),
    expr.source_location());
}

/// Returns true iff \p expr contains at least one identifier found in
/// \p identifiers.
static bool
depends_on(const exprt &expr, std::unordered_set<irep_idt> identifiers)
{
  const std::unordered_set<irep_idt> ids = find_symbol_identifiers(expr);
  for(const auto &id : ids)
  {
    if(identifiers.find(id) != identifiers.end())
      return true;
  }
  return false;
}

/// Collect identifiers that are local to this loop.
/// A variable is a loop local if and only if it is declared inside the loop
/// (i.e., there is a DECL instruction for it in the loop body).  Variables
/// declared outside the loop are never considered loop locals, even when they
/// are only read or written inside the loop, because their storage persists
/// across iterations and they must be havoced to ensure soundness.
std::unordered_set<irep_idt> gen_loop_locals_set(
  goto_functiont &goto_function,
  const dfcc_loop_nesting_graph_nodet &loop_node)
{
  std::unordered_set<irep_idt> loop_locals;

  const auto &loop = loop_node.instructions;

  Forall_goto_program_instructions(i_it, goto_function.body)
  {
    // Only variables declared inside the loop are loop locals.
    if(i_it->is_decl() && loop.contains(i_it))
    {
      loop_locals.insert(i_it->decl_symbol().identifier());
    }
  }

  return loop_locals;
}

/// Find all identifiers in `src`.
static std::unordered_set<irep_idt>
find_symbol_identifiers(const goto_programt &src)
{
  std::unordered_set<irep_idt> identifiers;
  for(const auto &instruction : src.instructions)
  {
    // compute forward edges first
    switch(instruction.type())
    {
    case ASSERT:
    case ASSUME:
    case GOTO:
      find_symbols(instruction.condition(), identifiers);
      break;

    case FUNCTION_CALL:
      find_symbols(instruction.call_lhs(), identifiers);
      for(const auto &e : instruction.call_arguments())
        find_symbols(e, identifiers);
      break;
    case ASSIGN:
    case OTHER:

    case SET_RETURN_VALUE:
    case DECL:
    case DEAD:
      for(const auto &e : instruction.code().operands())
      {
        find_symbols(e, identifiers);
      }
      break;

    case END_THREAD:
    case END_FUNCTION:
    case ATOMIC_BEGIN:
    case ATOMIC_END:
    case SKIP:
    case LOCATION:
    case CATCH:
    case THROW:
    case START_THREAD:
      break;
    case NO_INSTRUCTION_TYPE:
    case INCOMPLETE_GOTO:
      UNREACHABLE;
      break;
    }
  }
  return identifiers;
}

/// The values that the instructions of \p loop assign to the pointers that
/// are not in \p visible: the parameters (and locals) of the inlined
/// callees, such as `x := &p->b` for an inlined call set(&p->b). (Those of
/// the loop only: the inlined calls elsewhere in \p program assign the same
/// parameters, with values that the loop does not see; \p program's for
/// the pointers that the loop does not assign.)
static std::map<irep_idt, std::set<exprt>> invisible_pointer_values(
  const goto_programt &program,
  const dfcc_loop_nesting_graph_nodet &loop,
  const std::unordered_set<irep_idt> &visible)
{
  auto collect = [&visible](
                   const goto_programt::instructiont &instruction,
                   std::map<irep_idt, std::set<exprt>> &values)
  {
    if(
      instruction.is_assign() && instruction.assign_lhs().id() == ID_symbol &&
      instruction.assign_lhs().type().id() == ID_pointer)
    {
      const irep_idt &id =
        to_symbol_expr(instruction.assign_lhs()).identifier();
      if(visible.count(id) == 0)
        values[id].insert(instruction.assign_rhs());
    }
  };
  std::map<irep_idt, std::set<exprt>> values;
  for(const auto &instruction : loop.instructions)
    collect(*instruction, values);
  std::map<irep_idt, std::set<exprt>> elsewhere;
  for(const auto &instruction : program.instructions)
    collect(instruction, elsewhere);
  for(auto &entry : elsewhere)
    values.emplace(entry.first, std::move(entry.second));
  return values;
}

/// \p expr with each dereference of the address of an object of its type
/// (through casts) replaced by that object: `(*&q).tail` is `q.tail`.
static void simplify_dereferences(exprt &expr)
{
  for(auto &op : expr.operands())
    simplify_dereferences(op);
  if(expr.id() != ID_dereference)
    return;
  const exprt *pointer = &to_dereference_expr(expr).pointer();
  while(pointer->id() == ID_typecast)
    pointer = &to_typecast_expr(*pointer).op();
  if(
    pointer->id() == ID_address_of &&
    to_address_of_expr(*pointer).object().type() == expr.type())
  {
    expr = exprt{to_address_of_expr(*pointer).object()};
  }
}

/// \p lvalue with each dereference of the address of an lvalue (through
/// casts) replaced by that lvalue: `*(T *)&p->m` is `p->m`. Where a cast
/// changes the type, the whole lvalue replaces the access (a superset of
/// the bytes written).
static exprt dereference_addresses(const exprt &lvalue)
{
  if(lvalue.id() == ID_dereference)
  {
    const exprt *pointer = &to_dereference_expr(lvalue).pointer();
    while(pointer->id() == ID_typecast)
      pointer = &to_typecast_expr(*pointer).op();
    if(pointer->id() == ID_address_of)
      return dereference_addresses(to_address_of_expr(*pointer).object());
    return lvalue;
  }
  if(lvalue.id() == ID_member || lvalue.id() == ID_index)
  {
    exprt result = lvalue;
    exprt &compound = result.operands().front();
    const exprt simplified = dereference_addresses(compound);
    if(simplified.type() == compound.type())
      compound = simplified;
    else if(simplified != compound)
      return simplified;
    return result;
  }
  return lvalue;
}

/// Whether \p lvalue is (a part of) the object at a dereference, such as `*x`
/// or `x->f[i]`, rather than (a part of) a variable.
static bool is_dereference_rooted(const exprt &lvalue)
{
  const exprt *e = &lvalue;
  while(e->id() == ID_member || e->id() == ID_index || e->id() == ID_typecast)
    e = &e->operands().front();
  return e->id() == ID_dereference;
}

/// \p expr with the symbol \p id replaced by \p value (once: \p value, such
/// as `p->next` for `p`, may contain the symbol).
static void substitute(exprt &expr, const irep_idt &id, const exprt &value)
{
  if(expr.id() == ID_symbol && to_symbol_expr(expr).identifier() == id)
  {
    expr = typecast_exprt::conditional_cast(value, expr.type());
    return;
  }
  for(auto &op : expr.operands())
    substitute(op, id, value);
}

/// The targets that \p expr, which depends on no identifier in \p visible,
/// stands for in terms of the visible identifiers: with the pointers that
/// are not visible replaced by the values assigned to them (see
/// invisible_pointer_values), so that what a callee writes through its
/// parameters is what the caller passes. Nothing if that takes more than a
/// few values or steps, or if \p expr is not the object at a dereference
/// (the callee's variables themselves, such as its parameters, are not the
/// caller's).
static std::set<exprt> visible_targets(
  const exprt &expr,
  const std::map<irep_idt, std::set<exprt>> &values,
  const std::unordered_set<irep_idt> &visible)
{
  if(!is_dereference_rooted(expr))
    return {};
  std::set<exprt> current{expr};
  for(std::size_t step = 0; step < 3; ++step)
  {
    std::set<exprt> next;
    bool all_visible = true;
    for(const auto &e : current)
    {
      std::optional<irep_idt> invisible;
      for(const auto &id : find_symbol_identifiers(e))
      {
        if(visible.count(id) == 0 && values.count(id) != 0)
        {
          invisible = id;
          break;
        }
      }
      if(!invisible.has_value())
      {
        next.insert(e);
        continue;
      }
      all_visible = false;
      const auto &assigned = values.at(*invisible);
      if(assigned.size() > 4)
        return {};
      for(const auto &value : assigned)
      {
        exprt replaced = e;
        substitute(replaced, *invisible, value);
        simplify_dereferences(replaced);
        next.insert(dereference_addresses(replaced));
      }
    }
    if(next.size() > 8)
      return {};
    current = std::move(next);
    if(all_visible)
      break;
  }
  std::set<exprt> result;
  for(const auto &e : current)
  {
    // (lvalues only, such as done_lock for *(char *)&done_lock)
    if(
      depends_on(e, visible) &&
      (e.id() == ID_symbol || e.id() == ID_member || e.id() == ID_index ||
       e.id() == ID_dereference))
    {
      result.insert(e);
    }
  }
  return result;
}

/// The pointer symbol that \p lvalue writes through, if it is (a part of) the
/// object at a dereference of a symbol (with offset, through casts), such as
/// `x` for `x->m` or `*((T *)x + i)`.
static std::optional<irep_idt> dereferenced_symbol(const exprt &lvalue)
{
  const exprt *e = &lvalue;
  while(e->id() == ID_member || e->id() == ID_index || e->id() == ID_typecast)
    e = &e->operands().front();
  if(e->id() != ID_dereference)
    return {};
  const pointer_arithmetict ptr{to_dereference_expr(*e).pointer()};
  const exprt *pointer = &ptr.pointer;
  while(pointer->id() == ID_typecast)
    pointer = &to_typecast_expr(*pointer).op();
  if(pointer->id() != ID_symbol)
    return {};
  return to_symbol_expr(*pointer).identifier();
}

/// The targets of the writes of \p loop: as infer_loop_assigns, from the
/// aliases that \p local_may_alias knows, except for
/// - the writes through the pointers of \p values (the inlined callees'
///   parameters, which visible_targets replaces by what the caller passes:
///   the aliases lose the offsets, such as of &p->m for p),
/// - the writes through pointers whose aliases it does not know (such as
///   `(p->q + i)->f`, with p->q loaded from memory), or at a dereference
///   within members or indices (such as `p->a.b`), which infer_loop_assigns
///   leaves out:
/// whose targets are their left-hand sides, as they are. In \p wholes: the
/// objects that the havoc_object statements of \p loop (such as those of
/// the summaries, see write_summary_bodiest) havoc whole, as *(char *)p.
static void infer_targets(
  const local_may_aliast &local_may_alias,
  const dfcc_loop_nesting_graph_nodet &loop,
  const std::map<irep_idt, std::set<exprt>> &values,
  assignst &assigns,
  assignst &wholes)
{
  // (as infer_loop_assigns: not CPROVER's own variables)
  // (but the runtimes' state that the loops change, see
  // dfcc_add_loop_target_symbol)
  auto not_cprover = [](const exprt &e)
  {
    return e.id() != ID_symbol ||
           !has_prefix(
             id2string(to_symbol_expr(e).identifier()), CPROVER_PREFIX) ||
           dfcc_is_loop_target_symbol(to_symbol_expr(e).identifier());
  };
  for(const auto &instruction : loop.instructions)
  {
    // (the whole object of a havoc_object, as *(char *)p, see
    // dfcc_infer_loop_assigns_for_loop)
    if(
      instruction->is_other() &&
      instruction->get_other().get_statement() == ID_havoc_object &&
      instruction->get_other().operands().size() == 1)
    {
      wholes.insert(dereference_exprt{typecast_exprt::conditional_cast(
        instruction->get_other().op0(), pointer_type(char_type()))});
      continue;
    }
    const exprt *lhs = nullptr;
    if(instruction->is_assign())
      lhs = &instruction->assign_lhs();
    else if(instruction->is_function_call())
      lhs = &instruction->call_lhs();
    if(lhs == nullptr || lhs->is_nil())
      continue;
    if(!is_dereference_rooted(*lhs))
    {
      // (variables and their parts)
      get_assigns_lhs(local_may_alias, instruction, *lhs, assigns, not_cprover);
      continue;
    }
    const auto pointer = dereferenced_symbol(*lhs);
    if(pointer.has_value() && values.count(*pointer) != 0)
    {
      assigns.insert(*lhs);
      continue;
    }
    // (infer_loop_assigns knows *v and v->m, with the aliases of v)
    if(
      lhs->id() == ID_dereference ||
      (lhs->id() == ID_member &&
       to_member_expr(*lhs).struct_op().id() == ID_dereference))
    {
      const exprt &dereference =
        lhs->id() == ID_dereference ? *lhs : to_member_expr(*lhs).struct_op();
      const pointer_arithmetict ptr{to_dereference_expr(dereference).pointer()};
      const auto aliases = local_may_alias.get(instruction, ptr.pointer);
      if(std::any_of(
           aliases.begin(),
           aliases.end(),
           [](const exprt &e) { return e.id() == ID_unknown; }))
      {
        assigns.insert(*lhs);
      }
      get_assigns_lhs(local_may_alias, instruction, *lhs, assigns, not_cprover);
    }
    else
      assigns.insert(*lhs);
  }
}

/// Infer loop assigns in the given `loop`. Loop assigns should depend
/// on some identifiers in `candidate_targets`. `function_assigns_map`
/// contains the function contracts used to infer loop assigns of
/// function_call instructions.
static assignst dfcc_infer_loop_assigns_for_loop(
  const local_may_aliast &local_may_alias,
  goto_functiont &goto_function,
  const dfcc_loop_nesting_graph_nodet &loop,
  const std::unordered_set<irep_idt> &candidate_targets,
  message_handlert &message_handler,
  const namespacet &ns)
{
  // infer (the targets that depend on no visible identifier, such as those
  // that inlined callees write through their parameters, in terms of the
  // visible ones, see visible_targets)
  const auto values =
    invisible_pointer_values(goto_function.body, loop, candidate_targets);
  assignst inferred, wholes;
  infer_targets(local_may_alias, loop, values, inferred, wholes);
  auto visible = [&](const exprt &expr)
  {
    return depends_on(expr, candidate_targets)
             ? std::set<exprt>{expr}
             : visible_targets(expr, values, candidate_targets);
  };
  assignst assigns;
  for(const auto &expr : inferred)
  {
    for(exprt target : visible(expr))
    {
      // (such as p->threads[i] for *(&p->threads[i]))
      simplify_dereferences(target);
      assigns.insert(target);
    }
  }
  // (the whole objects: as dereferences, which the widening below turns
  // into them)
  for(const auto &expr : wholes)
  {
    for(const auto &target : visible(expr))
      assigns.insert(dereference_exprt{address_of_exprt{target}});
  }

  // compute locals
  std::unordered_set<irep_idt> loop_locals =
    gen_loop_locals_set(goto_function, loop);

  // widen or drop targets that depend on loop-locals or are non-constant,
  // ie. depend on other locations assigned by the loop.
  // e.g: if the loop assigns {i, a[i]}, then a[i] is non-constant.
  havoc_utils_can_forward_propagatet is_constant(assigns, ns);
  assignst result;
  for(const auto &expr : assigns)
  {
    // Skip targets that only depend on non-visible identifiers.
    if(!depends_on(expr, candidate_targets))
    {
      continue;
    }

    if(depends_on(expr, loop_locals))
    {
      // Target depends on loop locals, attempt widening to the root object
      auto root_objects = dfcc_root_objects(expr);
      for(const auto &root_object : root_objects)
      {
        if(!depends_on(root_object, loop_locals))
        {
          address_of_exprt address_of_root_object(root_object);
          address_of_root_object.add_source_location() =
            root_object.source_location();
          result.emplace(
            make_object_whole_call_expr(address_of_root_object, ns));
        }
      }
    }
    else
    {
      address_of_exprt address_of_expr(expr);
      address_of_expr.add_source_location() = expr.source_location();
      // Widen assigns targets to object_whole if `expr` is a dereference or
      // with constant address.
      if(expr.id() == ID_dereference || !is_constant(address_of_expr))
      {
        // (but a target at a non-constant index of an array whose address
        // is constant, such as p->threads[i], to the array, p->threads,
        // rather than the whole object, *p; of an array of a constant size,
        // which DFCC havocs as a whole)
        auto fixed_array = [](const exprt &e)
        {
          return e.type().id() == ID_array &&
                 to_array_type(e.type()).size().is_constant();
        };
        const exprt *array = &expr;
        while(array->id() == ID_member || array->id() == ID_index)
        {
          array = &array->operands().front();
          if(
            array->id() != ID_dereference && fixed_array(*array) &&
            is_constant(address_of_exprt{*array}))
          {
            break;
          }
        }
        if(
          expr.id() != ID_dereference && array->id() != ID_dereference &&
          fixed_array(*array) && array != &expr)
        {
          result.emplace(*array);
        }
        else
        {
          // Target address is not constant, widening to the whole object
          result.emplace(make_object_whole_call_expr(address_of_expr, ns));
        }
      }
      else
      {
        result.emplace(expr);
      }
    }
  }

  return result;
}

namespace
{
/// \p type, or the type its tag names.
const typet &follow_tags(const typet &type, const namespacet &ns)
{
  if(type.id() == ID_struct_tag)
    return ns.follow_tag(to_struct_tag_type(type));
  if(type.id() == ID_union_tag)
    return ns.follow_tag(to_union_tag_type(type));
  if(type.id() == ID_c_enum_tag)
    return ns.follow_tag(to_c_enum_tag_type(type));
  return type;
}

/// The objects a pointer-valued expression of a function may point into,
/// flow-insensitively: globals, locals of the function (including its
/// parameter variables), the objects its parameters point to on entry, or
/// objects the analysis cannot name (`unknown`).
struct originst
{
  std::set<irep_idt> globals;
  std::set<irep_idt> locals;
  std::set<std::size_t> parameters;
  bool unknown = false;

  /// Add \p other to this. Returns true if this changed.
  bool merge(const originst &other)
  {
    const std::size_t size = globals.size() + locals.size() + parameters.size();
    const bool was_unknown = unknown;
    globals.insert(other.globals.begin(), other.globals.end());
    locals.insert(other.locals.begin(), other.locals.end());
    parameters.insert(other.parameters.begin(), other.parameters.end());
    unknown |= other.unknown;
    return was_unknown != unknown ||
           size != globals.size() + locals.size() + parameters.size();
  }
};

/// What a function, its callees included, may write outside its own locals,
/// and what its result may point to.
struct write_summaryt
{
  /// Globals it may write, whole.
  std::set<irep_idt> globals;
  /// Parameters through which it may write, into the whole object they point
  /// to on entry.
  std::set<std::size_t> parameters;
  /// It may write through a pointer whose target the analysis cannot name.
  bool unknown = false;
  originst result;

  bool operator==(const write_summaryt &other) const
  {
    return globals == other.globals && parameters == other.parameters &&
           unknown == other.unknown && result.globals == other.result.globals &&
           result.locals == other.result.locals &&
           result.parameters == other.result.parameters &&
           result.unknown == other.result.unknown;
  }
};

/// Computes `write_summaryt`s, flow-insensitively, over the bodies in a
/// `goto_functionst`.
class write_summariest
{
public:
  write_summariest(const goto_functionst &goto_functions, const namespacet &ns)
    : goto_functions(goto_functions), ns(ns)
  {
  }

  /// The summaries of \p roots and of every function they call, transitively.
  void compute(const std::vector<irep_idt> &roots)
  {
    std::vector<irep_idt> work = roots;
    std::set<irep_idt> seen(roots.begin(), roots.end());
    while(!work.empty())
    {
      const irep_idt id = work.back();
      work.pop_back();
      functions.push_back(id);
      for(const auto &instruction : body_of(id).instructions)
      {
        if(
          instruction.is_function_call() &&
          instruction.call_function().id() == ID_symbol)
        {
          const irep_idt &callee =
            to_symbol_expr(instruction.call_function()).identifier();
          if(has_body(callee) && seen.insert(callee).second)
            work.push_back(callee);
        }
      }
    }
    // Iterate to a fixpoint for recursive functions: summaries only grow.
    bool changed = true;
    while(changed)
    {
      changed = false;
      for(const auto &id : functions)
      {
        write_summaryt summary = analyze(id);
        if(!(summary == summaries[id]))
        {
          summaries[id] = std::move(summary);
          changed = true;
        }
      }
    }
  }

  const write_summaryt &operator[](const irep_idt &id)
  {
    return summaries[id];
  }

  bool has_pointers(const typet &type)
  {
    auto entry = pointer_types.find(type);
    if(entry != pointer_types.end())
      return entry->second;
    // Assume none while the type is visited, for recursive types.
    pointer_types[type] = false;
    bool result = false;
    if(type.id() == ID_pointer)
      result = true;
    else if(
      type.id() == ID_struct_tag || type.id() == ID_union_tag ||
      type.id() == ID_c_enum_tag)
    {
      result = has_pointers(follow_tags(type, ns));
    }
    else if(type.id() == ID_struct || type.id() == ID_union)
    {
      for(const auto &component : to_struct_union_type(type).components())
        result = result || has_pointers(component.type());
    }
    else if(type.id() == ID_array || type.id() == ID_vector)
      result = has_pointers(to_type_with_subtype(type).subtype());
    pointer_types[type] = result;
    return result;
  }

private:
  const goto_functionst &goto_functions;
  const namespacet &ns;
  std::vector<irep_idt> functions;
  std::map<irep_idt, write_summaryt> summaries;
  /// The function that analyze looks at.
  irep_idt analyzed;
  std::unordered_map<typet, bool, irep_hash> pointer_types;

  // State of the function being analyzed.
  std::map<irep_idt, originst> variables;
  std::map<irep_idt, std::size_t> parameter_index;
  write_summaryt current;
  bool variables_changed = false;

  bool has_body(const irep_idt &id) const
  {
    auto entry = goto_functions.function_map.find(id);
    return entry != goto_functions.function_map.end() &&
           entry->second.body_available();
  }

  const goto_programt &body_of(const irep_idt &id) const
  {
    return goto_functions.function_map.at(id).body;
  }

  bool is_global(const irep_idt &id) const
  {
    const symbolt *symbol;
    return !ns.lookup(id, symbol) && symbol->is_static_lifetime;
  }

  write_summaryt analyze(const irep_idt &id)
  {
    const goto_functiont &function = goto_functions.function_map.at(id);
    analyzed = id;
    variables.clear();
    parameter_index.clear();
    current = write_summaryt();
    // (the runtime of --thread-modular writes no object of the caller's:
    // its havocs are other threads' writes, see
    // dfcc_is_thread_modular_runtime_symbol; but for the havoc functions
    // that the acquisitions call directly, which keep their bodies, see
    // write_summary_bodiest)
    if(dfcc_is_thread_modular_runtime_symbol(id) && !is_havoc_function(id))
      return current;
    for(std::size_t i = 0; i < function.parameter_identifiers.size(); ++i)
    {
      const irep_idt &parameter = function.parameter_identifiers[i];
      parameter_index[parameter] = i;
      variables[parameter].parameters.insert(i);
    }
    do
    {
      variables_changed = false;
      for(const auto &instruction : function.body.instructions)
        analyze(instruction);
    } while(variables_changed);
    return current;
  }

  void analyze(const goto_programt::instructiont &instruction)
  {
    if(instruction.is_assign())
      write(instruction.assign_lhs(), origins(instruction.assign_rhs()));
    else if(instruction.is_set_return_value())
      current.result.merge(origins(instruction.return_value()));
    else if(instruction.is_function_call())
      call(instruction);
    else if(instruction.is_other())
    {
      const codet &code = instruction.get_other();
      const irep_idt &statement = code.get_statement();
      // (not the havocs of the runtime of --thread-modular, of what a read
      // without the mutex sees: other threads' writes, which each access of
      // the thread checks or havocs again)
      if(
        (statement == ID_array_set || statement == ID_array_copy ||
         statement == ID_array_replace || statement == ID_havoc_object) &&
        !analyzed.starts_with(CPROVER_PREFIX "thread_modular_"))
      {
        originst content;
        content.unknown = true;
        write_through(origins(code.op0()), content);
      }
    }
  }

  void call(const goto_programt::instructiont &instruction)
  {
    const exprt &function = instruction.call_function();
    const exprt &lhs = instruction.call_lhs();
    originst unknown;
    unknown.unknown = true;
    if(function.id() != ID_symbol)
    {
      current.unknown = true;
      if(lhs.is_not_nil())
        write(lhs, unknown);
      return;
    }
    const irep_idt &callee = to_symbol_expr(function).identifier();
    if(!has_body(callee))
    {
      // Built-ins write nothing but their result; any other function without
      // a body may write anything.
      if(!dfcc_is_cprover_function_symbol(callee))
        current.unknown = true;
      if(lhs.is_not_nil())
        write(lhs, unknown);
      return;
    }
    const write_summaryt summary = summaries[callee];
    const auto &arguments = instruction.call_arguments();
    current.globals.insert(summary.globals.begin(), summary.globals.end());
    current.unknown |= summary.unknown;
    for(const auto i : summary.parameters)
    {
      if(i < arguments.size())
        write_through(origins(arguments[i]), unknown);
      else
        current.unknown = true;
    }
    if(lhs.is_not_nil())
    {
      originst result;
      result.globals = summary.result.globals;
      result.unknown = summary.result.unknown || !summary.result.locals.empty();
      for(const auto i : summary.result.parameters)
      {
        if(i < arguments.size())
          result.merge(origins(arguments[i]));
        else
          result.unknown = true;
      }
      write(lhs, result);
    }
  }

  /// Records that \p content may be written into the objects of \p target.
  void write_through(const originst &target, const originst &content)
  {
    current.globals.insert(target.globals.begin(), target.globals.end());
    current.parameters.insert(
      target.parameters.begin(), target.parameters.end());
    current.unknown |= target.unknown;
    for(const auto &local : target.locals)
      variables_changed |= variables[local].merge(content);
  }

  /// Records an assignment of \p content to \p lhs.
  void write(const exprt &lhs, const originst &content)
  {
    if(lhs.id() == ID_symbol)
    {
      const irep_idt &id = to_symbol_expr(lhs).identifier();
      if(is_global(id))
        current.globals.insert(id);
      else
        variables_changed |= variables[id].merge(content);
    }
    else if(
      lhs.id() == ID_member || lhs.id() == ID_index ||
      lhs.id() == ID_byte_extract_little_endian ||
      lhs.id() == ID_byte_extract_big_endian || lhs.id() == ID_typecast)
    {
      write(lhs.operands().front(), content);
    }
    else if(lhs.id() == ID_dereference)
      write_through(origins(to_dereference_expr(lhs).pointer()), content);
    else if(lhs.id() == ID_if)
    {
      write(to_if_expr(lhs).true_case(), content);
      write(to_if_expr(lhs).false_case(), content);
    }
    else
      current.unknown = true;
  }

  /// The objects whose address is `&object`.
  originst object_origins(const exprt &object)
  {
    originst result;
    if(object.id() == ID_symbol)
    {
      const irep_idt &id = to_symbol_expr(object).identifier();
      if(is_global(id))
        result.globals.insert(id);
      else
        result.locals.insert(id);
    }
    else if(
      object.id() == ID_member || object.id() == ID_index ||
      object.id() == ID_byte_extract_little_endian ||
      object.id() == ID_byte_extract_big_endian)
    {
      return object_origins(object.operands().front());
    }
    else if(object.id() == ID_dereference)
      return origins(to_dereference_expr(object).pointer());
    else if(object.id() == ID_string_constant || object.id() == ID_constant)
    {
    }
    else
      result.unknown = true;
    return result;
  }

  /// The objects the pointers in the value of \p expr may point into.
  originst origins(const exprt &expr)
  {
    originst result;
    if(expr.id() == ID_address_of)
      return object_origins(to_address_of_expr(expr).object());
    if(!has_pointers(expr.type()) && expr.id() != ID_typecast)
      return result;
    if(expr.id() == ID_symbol)
    {
      const irep_idt &id = to_symbol_expr(expr).identifier();
      if(is_global(id))
        result.unknown = true;
      else
        result = variables[id];
    }
    else if(expr.id() == ID_dereference)
    {
      // A value loaded from memory: from the analysis' locals, or unknown.
      const originst target = origins(to_dereference_expr(expr).pointer());
      result.unknown =
        target.unknown || !target.globals.empty() || !target.parameters.empty();
      for(const auto &local : target.locals)
        result.merge(variables[local]);
    }
    else if(expr.id() == ID_typecast)
    {
      const exprt &op = to_typecast_expr(expr).op();
      if(!has_pointers(expr.type()))
        return result;
      // A pointer made from an integer may point anywhere.
      if(!has_pointers(op.type()))
        result.unknown = true;
      else
        result = origins(op);
    }
    else if(expr.id() == ID_constant || expr.id() == ID_nil)
    {
    }
    else if(expr.id() == ID_if)
    {
      result = origins(to_if_expr(expr).true_case());
      result.merge(origins(to_if_expr(expr).false_case()));
    }
    else if(expr.id() == ID_side_effect || expr.id() == ID_nondet_symbol)
      result.unknown = true;
    else
    {
      // Member and index of a value, pointer arithmetic, `with`, struct
      // literals...: the pointers in the result come from the operands.
      for(const auto &op : expr.operands())
        result.merge(origins(op));
    }
    return result;
  }
};

/// While it lives, replaces the body of each function that DFCC does not
/// instrument (`dfcc_is_cprover_function_symbol`) by a summary of its writes,
/// so that inlining it into the copy that the inference works on is cheap:
/// a tool may instrument every instruction of a loop with calls to such
/// functions (for example Kani's aliasing checks), and inlining their bodies
/// can then run out of memory. Their writes are not checked against a write
/// set, but the objects they write must still be havocked, so the summary
/// writes a nondeterministic value to:
/// - each global the function or its callees may write, whole;
/// - the whole object each pointer parameter it may write through points to;
/// - its result, which may point to the objects its result may point to.
/// A function that may write through a pointer the summary cannot name keeps
/// its body. The bodies are restored on destruction.
class write_summary_bodiest
{
public:
  write_summary_bodiest(goto_functionst &goto_functions, const namespacet &ns)
    : goto_functions(goto_functions)
  {
    std::vector<irep_idt> roots;
    for(const auto &entry : goto_functions.function_map)
    {
      // (and the functions of CPROVER's runtimes, such as that of
      // --thread-modular, whose checks at each access and tables of lock
      // invariants made the inlined copy of a thread's function too large;
      // not its havoc functions, the writes of other threads that the
      // acquisitions of the thread's loops call directly: field by field,
      // as their loops' write sets must name them)
      if(
        (dfcc_is_cprover_function_symbol(entry.first) ||
         entry.first.starts_with(CPROVER_PREFIX)) &&
        !is_havoc_function(entry.first) && entry.second.body_available())
      {
        roots.push_back(entry.first);
      }
    }
    write_summariest summaries(goto_functions, ns);
    summaries.compute(roots);
    for(const auto &id : roots)
    {
      goto_functiont &function = goto_functions.function_map.at(id);
      goto_programt body;
      if(make_body(id, function, summaries[id], summaries, ns, body))
      {
        saved.emplace_back(id, std::move(function.body));
        function.body = std::move(body);
      }
    }
  }

  ~write_summary_bodiest()
  {
    for(auto &entry : saved)
      goto_functions.function_map.at(entry.first).body =
        std::move(entry.second);
  }

private:
  goto_functionst &goto_functions;
  std::vector<std::pair<irep_idt, goto_programt>> saved;

  /// Appends a write of a nondeterministic value to the whole object
  /// \p pointer points to, for each pointer in the value of \p value: a
  /// havoc_object, which the inference counts as the whole object (see
  /// infer_targets), also where it replaces an inlined callee's parameter
  /// by the caller's argument. Returns false if it cannot find them all.
  static bool write_through(
    const exprt &value,
    write_summariest &summaries,
    const namespacet &ns,
    const source_locationt &location,
    goto_programt &body)
  {
    const typet &type = value.type();
    if(type.id() == ID_pointer)
    {
      codet havoc{ID_havoc_object};
      havoc.add_to_operands(value);
      body.add(goto_programt::make_other(havoc, location));
      return true;
    }
    if(!summaries.has_pointers(type))
      return true;
    if(type.id() == ID_struct_tag || type.id() == ID_struct)
    {
      for(const auto &component :
          to_struct_type(follow_tags(type, ns)).components())
      {
        if(!write_through(
             member_exprt(value, component), summaries, ns, location, body))
        {
          return false;
        }
      }
      return true;
    }
    return false;
  }

  /// The summary body of \p id. Returns false if it should keep its body.
  static bool make_body(
    const irep_idt &id,
    const goto_functiont &function,
    const write_summaryt &summary,
    write_summariest &summaries,
    const namespacet &ns,
    goto_programt &body)
  {
    if(summary.unknown)
      return false;
    const symbolt &symbol = ns.lookup(id);
    const source_locationt &location = symbol.location;
    for(const auto &global : summary.globals)
    {
      const symbol_exprt target = ns.lookup(global).symbol_expr();
      body.add(goto_programt::make_assignment(
        target, side_effect_expr_nondett(target.type(), location), location));
    }
    for(const auto i : summary.parameters)
    {
      if(i >= function.parameter_identifiers.size())
        return false;
      const symbol_exprt parameter =
        ns.lookup(function.parameter_identifiers[i]).symbol_expr();
      if(!write_through(parameter, summaries, ns, location, body))
        return false;
    }
    const typet &return_type = to_code_type(symbol.type).return_type();
    if(return_type.id() != ID_empty)
    {
      exprt result = side_effect_expr_nondett(return_type, location);
      if(return_type.id() == ID_pointer && !summary.result.unknown)
      {
        // Choose among the objects the result may point into.
        std::vector<exprt> candidates;
        for(const auto &global : summary.result.globals)
        {
          candidates.push_back(typecast_exprt::conditional_cast(
            address_of_exprt(ns.lookup(global).symbol_expr()), return_type));
        }
        for(const auto i : summary.result.parameters)
        {
          if(i >= function.parameter_identifiers.size())
            return false;
          const symbol_exprt parameter =
            ns.lookup(function.parameter_identifiers[i]).symbol_expr();
          if(parameter.type().id() != ID_pointer)
            return false;
          candidates.push_back(
            typecast_exprt::conditional_cast(parameter, return_type));
        }
        for(const auto &candidate : candidates)
        {
          result = if_exprt(
            side_effect_expr_nondett(bool_typet(), location),
            candidate,
            result);
        }
      }
      else if(summaries.has_pointers(return_type) || summary.result.unknown)
      {
        // A result whose pointers the summary cannot name.
        if(summaries.has_pointers(return_type))
          return false;
      }
      body.add(goto_programt::make_set_return_value(result, location));
    }
    body.add(goto_programt::make_end_function(location));
    return true;
  }
};
} // namespace

/// Remove assignments to `__CPROVER_dead_object` to avoid aliasing all targets
/// that are assigned to `__CPROVER_dead_object`.
static void remove_dead_object_assignment(goto_functiont &goto_function)
{
  Forall_goto_program_instructions(i_it, goto_function.body)
  {
    if(i_it->is_assign())
    {
      auto &lhs = i_it->assign_lhs();

      // (and to the runtime state of --thread-modular, such as the pointer
      // to the object of the lock invariant that it evaluates, which the
      // program's pointers would alias likewise; its globals, not the
      // locals of its functions, such as the havoc functions' pointers to
      // the objects they havoc)
      if(
        lhs.id() == ID_symbol &&
        (to_symbol_expr(lhs).identifier() == CPROVER_PREFIX "dead_object" ||
         (dfcc_is_thread_modular_runtime_symbol(
            to_symbol_expr(lhs).identifier()) &&
          !dfcc_is_loop_target_symbol(to_symbol_expr(lhs).identifier()) &&
          id2string(to_symbol_expr(lhs).identifier()).find("::") ==
            std::string::npos)))
      {
        i_it->turn_into_skip();
      }
    }
  }
}

/// Whether the first parameter of \p code_type is the write set that DFCC adds
/// to the functions it instruments, see dfcc_utilst::add_parameter.
static bool has_write_set_parameter(const code_typet &code_type)
{
  const auto &parameters = code_type.parameters();
  return !parameters.empty() && parameters.front().get_base_name() ==
                                  dfcc_utilst::write_set_to_check_base_name;
}

/// DFCC instruments one function at a time: it adds the write set as the
/// first parameter of the function (see dfcc_utilst::add_parameter), and as
/// the first argument of the calls in its body of the functions it
/// instruments. Inlining, which binds the arguments of a call to the
/// parameters of the callee in order, then meets calls whose arguments do not
/// match those parameters: in a body that is not instrumented yet (such as the
/// copy of the function whose loops are inferred), a call of a function that
/// is instrumented already lacks the write set argument, and in a body that is
/// instrumented, a call of a function that is not instrumented yet has it.
/// This class makes them match, in a program and in the bodies of the
/// functions that inlining reaches from it: it adds a nil argument (meaning
/// "do not assign" to the inliner) for a write set parameter without an
/// argument, and removes a write set argument without a parameter. The bodies
/// of the functions are restored on destruction.
class write_set_argumentst
{
public:
  /// \param goto_functions: the functions that inlining \p program reaches
  /// \param [in,out] program: the program to inline, which keeps its changes
  /// \param write_set_type: the type of the write set arguments
  /// \param ns: the namespace
  write_set_argumentst(
    goto_functionst &goto_functions,
    goto_programt &program,
    const typet &write_set_type,
    const namespacet &ns)
    : goto_functions(goto_functions)
  {
    std::vector<irep_idt> work;
    std::unordered_set<irep_idt> seen;
    match(program, true, write_set_type, ns, seen, work);
    while(!work.empty())
    {
      const irep_idt id = work.back();
      work.pop_back();
      auto found = goto_functions.function_map.find(id);
      if(
        found == goto_functions.function_map.end() ||
        !found->second.body_available())
      {
        continue;
      }
      goto_programt &body = found->second.body;
      if(!match(body, false, write_set_type, ns, seen, work))
        continue;
      goto_programt matched;
      matched.copy_from(body);
      match(matched, true, write_set_type, ns, seen, work);
      saved.emplace_back(id, std::move(body));
      body = std::move(matched);
    }
  }

  ~write_set_argumentst()
  {
    for(auto &entry : saved)
      goto_functions.function_map.at(entry.first).body =
        std::move(entry.second);
  }

private:
  goto_functionst &goto_functions;
  std::vector<std::pair<irep_idt, goto_programt>> saved;

  /// Adds the callees in \p program that are not in \p seen to \p seen and
  /// \p work, and returns whether the arguments of a call in \p program do
  /// not match the parameters of its callee; makes them match if \p apply.
  static bool match(
    goto_programt &program,
    bool apply,
    const typet &write_set_type,
    const namespacet &ns,
    std::unordered_set<irep_idt> &seen,
    std::vector<irep_idt> &work)
  {
    bool mismatch = false;
    for(auto &instruction : program.instructions)
    {
      if(
        !instruction.is_function_call() ||
        instruction.call_function().id() != ID_symbol)
      {
        continue;
      }

      const irep_idt &callee_id =
        to_symbol_expr(instruction.call_function()).identifier();
      if(seen.insert(callee_id).second)
        work.push_back(callee_id);

      const symbolt *callee = nullptr;
      if(ns.lookup(callee_id, callee) || callee->type.id() != ID_code)
        continue;

      const code_typet &callee_type = to_code_type(callee->type);
      auto &arguments = instruction.call_arguments();
      const bool has_argument =
        !arguments.empty() && (arguments.front().is_nil() ||
                               arguments.front().type() == write_set_type);
      if(has_write_set_parameter(callee_type))
      {
        if(has_argument)
          continue;
        mismatch = true;
        if(apply)
          arguments.insert(arguments.begin(), nil_exprt{});
      }
      else if(
        has_argument && !arguments.front().is_nil() &&
        (callee_type.parameters().empty() ||
         callee_type.parameters().front().type() != write_set_type))
      {
        // (the functions of the cprover_contracts library take a write set
        // as their first parameter of their own)
        mismatch = true;
        if(apply)
          arguments.erase(arguments.begin());
      }
    }
    return mismatch;
  }
};

void dfcc_infer_loop_assigns_for_function(
  std::map<std::size_t, assignst> &inferred_loop_assigns_map,
  goto_functionst &goto_functions,
  const goto_functiont &goto_function,
  const typet &write_set_type,
  message_handlert &message_handler,
  const namespacet &ns)
{
  messaget log(message_handler);

  // Collect all candidate targets---identifiers visible in `goto_function`.
  auto candidate_targets = find_symbol_identifiers(goto_function.body);
  // (but not the runtime state of --thread-modular, such as the pointer to
  // the object of the lock invariant that it evaluates: an alias of the
  // program's pointers that the runtime reassigns, through which targets
  // would widen to whole objects)
  for(auto it = candidate_targets.begin(); it != candidate_targets.end();)
  {
    if(
      dfcc_is_thread_modular_runtime_symbol(*it) &&
      !dfcc_is_loop_target_symbol(*it))
      it = candidate_targets.erase(it);
    else
      ++it;
  }

  // We infer loop assigns based on the copy of `goto_function`.
  goto_functiont goto_function_copy;
  goto_function_copy.copy_from(goto_function);

  // Build the loop id map before inlining attempt. So that we can later
  // distinguish loops in the original body and loops added by inlining.
  const auto loop_nesting_graph =
    build_loop_nesting_graph(goto_function_copy.body);
  auto topsorted = loop_nesting_graph.topsort();
  // skip function without loop.
  if(topsorted.empty())
    return;

  // Map from targett in `goto_function_copy` to loop number.
  std::
    unordered_map<goto_programt::const_targett, std::size_t, const_target_hash>
      loop_number_map;

  for(const auto id : topsorted)
  {
    loop_number_map.emplace(
      loop_nesting_graph[id].head, loop_nesting_graph[id].latch->loop_number);
  }

  // We avoid inlining `malloc` and `free` whose variables are not assigns.
  auto malloc_body = goto_functions.function_map.extract(irep_idt("malloc"));
  auto free_body = goto_functions.function_map.extract(irep_idt("free"));

  // Replace the bodies of the functions that DFCC does not instrument by
  // summaries of their writes, see `write_summary_bodiest`.
  write_summary_bodiest summary_bodies(goto_functions, ns);

  // Make the write set arguments of the calls match the parameters of their
  // callees, see `write_set_argumentst`.
  write_set_argumentst write_set_arguments(
    goto_functions, goto_function_copy.body, write_set_type, ns);

  // Inline all function calls in goto_function_copy; this is best-effort
  // inlining, we can safely ignore warnings here.
  null_message_handlert null_message_handler;
  goto_program_inline(
    goto_functions, goto_function_copy.body, ns, null_message_handler);
  // Update the body to make sure all goto correctly jump to valid targets.
  goto_function_copy.body.update();

  // The program's static-lifetime variables that the inlined callees
  // write are visible to the function too, even where it does not name
  // them (CPROVER's own state, which DFCC does not track, excepted).
  for(const auto &id : find_symbol_identifiers(goto_function_copy.body))
  {
    const symbolt *symbol = ns.get_symbol_table().lookup(id);
    if(
      symbol != nullptr && symbol->is_static_lifetime && !symbol->is_type &&
      symbol->type.id() != ID_code &&
      (!id.starts_with(CPROVER_PREFIX) || dfcc_is_loop_target_symbol(id)) &&
      !dfcc_is_cprover_static_symbol(id))
    {
      candidate_targets.insert(id);
    }
  }
  // Build the loop graph after inlining.
  const auto inlined_loop_nesting_graph =
    build_loop_nesting_graph(goto_function_copy.body);

  // Alias analysis.
  remove_dead_object_assignment(goto_function_copy);
  local_may_aliast local_may_alias(goto_function_copy);

  auto inlined_topsorted = inlined_loop_nesting_graph.topsort();

  for(const auto inlined_id : inlined_topsorted)
  {
    // We only infer loop assigns for loops in the original function.
    if(
      loop_number_map.find(inlined_loop_nesting_graph[inlined_id].head) !=
      loop_number_map.end())
    {
      const auto loop_number =
        loop_number_map[inlined_loop_nesting_graph[inlined_id].head];
      const auto inlined_loop = inlined_loop_nesting_graph[inlined_id];

      inferred_loop_assigns_map[loop_number] = dfcc_infer_loop_assigns_for_loop(
        local_may_alias,
        goto_function_copy,
        inlined_loop,
        candidate_targets,
        message_handler,
        ns);
    }
  }
  // Restore the function boyd of `malloc` and `free`.
  goto_functions.function_map.insert(std::move(malloc_body));
  goto_functions.function_map.insert(std::move(free_body));
}
