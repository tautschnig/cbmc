/*******************************************************************\

Module: Performance findings

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings
///
/// The analysis works on the goto program as produced by goto-cc, per
/// function, without the CPROVER library (so that calls to C library
/// functions stay calls) and before return values are removed. It has three
/// parts:
/// 1. Function summaries (compute_summaries): for every function with a body,
///    its effects on the caller's memory (pure, input/output, writes through
///    some arguments, unknown) and whether it is a traversal (a read-only
///    loop over an argument), computed as a fixpoint over the call graph from
///    local_may_aliast results. Library functions are described by the tables
///    in perf_library.cpp instead.
/// 2. Loop footprints (loop_contextt): for each natural loop, the variables
///    and memory it writes and the calls it makes.
/// 3. Detectors for F1, F2 and F4, which match a pattern and then check its
///    side conditions against the footprint.
///
/// Aliasing: local_may_aliast treats the initial values of distinct pointer
/// parameters (and global pointers) as distinct objects. To be conservative,
/// this analysis also considers two pointers may-aliased if both may point
/// to such "foreign" objects. A write through a pointer that
/// local_may_aliast cannot resolve may modify anything (as in CARAMEL-C).

#include "perf_findings.h"

#include <util/arith_tools.h>
#include <util/exit_codes.h>
#include <util/find_symbols.h>
#include <util/json.h>
#include <util/json_stream.h>
#include <util/message.h>
#include <util/mp_arith.h>
#include <util/namespace.h>
#include <util/options.h>
#include <util/pointer_expr.h>
#include <util/pointer_offset_size.h>
#include <util/simplify_expr.h>
#include <util/std_code.h>
#include <util/std_expr.h>
#include <util/string_constant.h>

#include <goto-programs/goto_model.h>

#include <analyses/local_may_alias.h>
#include <analyses/natural_loops.h>
#include <langapi/language_util.h>
#include <linking/static_lifetime_init.h>

#include "perf_bmc_check.h"
#include "perf_library.h"

#include <chrono>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>

std::string as_string(perf_evidencet evidence)
{
  switch(evidence)
  {
  case perf_evidencet::PROVEN:
    return "proven";
  case perf_evidencet::BOUNDED:
    return "bounded";
  case perf_evidencet::ASSUMED:
    return "assumed";
  case perf_evidencet::UNKNOWN:
    return "unknown";
  }
  UNREACHABLE;
}

/// Objects known to have a size of at most this many bytes are not
/// considered worth a finding: traversing them costs a constant.
static const std::size_t small_object_bytes = 64;

/// Functions with more instructions than this are not analysed: the memory
/// needed by local_may_aliast grows with the product of the number of
/// instructions and the number of pointer-valued objects. Their effects are
/// taken to be unknown.
static const std::size_t max_function_instructions = 10000;

/// \return true if \p goto_function is analysed
static bool analysed(const goto_functiont &goto_function)
{
  return goto_function.body_available() &&
         goto_function.body.instructions.size() <= max_function_instructions;
}

/// Loops with at most this many iterations (a constant) are not reported.
static const mp_integer small_trip_count = 64;

/// Loops with more instructions than this are not given to the bounded
/// check.
static const std::size_t max_bmc_loop_instructions = 300;

/// Size (in elements, including the terminator) of the strings used by the
/// bounded check.
static const std::size_t bmc_object_size = 16;

static const exprt &skip_typecast(const exprt &expr)
{
  const exprt *result = &expr;
  while(result->id() == ID_typecast)
    result = &to_typecast_expr(*result).op();
  return *result;
}

/// \return the name of the function called by \p function: the identifier of
///   a symbol, or the identifier of a function pointer variable that is
///   dereferenced (e.g. libxml2's `xmlRealloc`), or empty
static irep_idt callee_name(const exprt &function)
{
  const exprt &f = skip_typecast(function);
  if(f.id() == ID_symbol)
    return to_symbol_expr(f).identifier();
  if(f.id() == ID_dereference)
  {
    const exprt &pointer = skip_typecast(to_dereference_expr(f).pointer());
    if(pointer.id() == ID_symbol)
      return to_symbol_expr(pointer).identifier();
  }
  return irep_idt{};
}

/// The object that \p lhs writes to: strips member, index and typecast
/// operators.
static const exprt &lhs_root(const exprt &lhs)
{
  const exprt *result = &lhs;
  while(true)
  {
    if(result->id() == ID_member)
      result = &to_member_expr(*result).struct_op();
    else if(result->id() == ID_index)
      result = &to_index_expr(*result).array();
    else if(result->id() == ID_typecast)
      result = &to_typecast_expr(*result).op();
    else
      return *result;
  }
}

/// The syntactic base of pointer expression \p pointer: the pointer
/// variable or array it is computed from, ignoring offsets.
static std::optional<irep_idt> pointer_base(const exprt &pointer)
{
  const exprt &p = skip_typecast(pointer);
  if(p.id() == ID_symbol)
    return to_symbol_expr(p).identifier();
  if(p.id() == ID_plus || p.id() == ID_minus)
  {
    for(const auto &op : p.operands())
    {
      if(op.type().id() == ID_pointer)
        return pointer_base(op);
    }
    return {};
  }
  if(p.id() == ID_address_of)
  {
    const exprt &root = lhs_root(to_address_of_expr(p).object());
    if(root.id() == ID_symbol)
      return to_symbol_expr(root).identifier();
  }
  return {};
}

/// \return the string literal that \p expr points to, if any
static std::optional<std::string> string_literal(const exprt &expr)
{
  const exprt &e = skip_typecast(expr);
  if(e.id() != ID_address_of)
    return {};
  const exprt &object = to_address_of_expr(e).object();
  const exprt &array =
    object.id() == ID_index ? to_index_expr(object).array() : object;
  if(array.id() == ID_string_constant)
    return id2string(to_string_constant(array).value());
  return {};
}

/// Summary of a function with a body.
struct function_summaryt
{
  perf_effectst effects;
  perf_traversalt traversal;
  /// If set, the function returns (the start of) the object its argument
  /// with this index points to, or NULL, or a fresh object, but never a
  /// pointer it advanced (such as the end of the string it appended to).
  std::optional<std::size_t> returns_argument;
};

using summariest = std::map<irep_idt, function_summaryt>;

/// What a pointer may point to, as derived from local_may_aliast.
struct pointer_targetst
{
  /// May point anywhere.
  bool unknown = false;
  /// May point to an object that existed when the function was entered
  /// (the initial value of a parameter or global pointer, or a global).
  bool foreign = false;
  /// May point to memory allocated in this function.
  bool heap = false;
  /// Parameters (indices) whose initial value it may equal.
  std::set<std::size_t> parameters;
  /// Variables (local or global) whose address it may be.
  std::set<irep_idt> objects;
  /// Global pointer variables whose (initial) value it may have.
  std::set<irep_idt> global_pointers;
  /// May point to a string literal.
  bool string_literal = false;
};

/// Per-function context: alias information and helpers shared by the
/// summaries and the detectors.
class function_contextt
{
public:
  function_contextt(
    const irep_idt &function_id,
    const goto_functiont &goto_function,
    const namespacet &ns,
    const summariest &summaries)
    : function_id(function_id),
      goto_function(goto_function),
      ns(ns),
      summaries(summaries),
      local_may_alias(goto_function)
  {
    for(std::size_t i = 0; i < goto_function.parameter_identifiers.size(); ++i)
    {
      parameter_index[goto_function.parameter_identifiers[i]] = i;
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

  const irep_idt function_id;
  const goto_functiont &goto_function;
  const namespacet &ns;
  const summariest &summaries;
  local_may_aliast local_may_alias;
  std::map<irep_idt, std::size_t> parameter_index;
  /// Local pointers assigned the result of a call. local_may_aliast
  /// represents such a value by the variable alone, without any object.
  std::set<irep_idt> opaque_pointers;
  /// Global variables that some function of the model assigns or takes the
  /// address of; nullptr means all.
  const std::set<irep_idt> *modified_globals = nullptr;

  /// \return true if global pointer \p identifier always points to a string
  ///   literal of at most \p limit bytes: it is initialised to one, and no
  ///   function of the model assigns it or takes its address
  bool
  is_short_literal_pointer(const irep_idt &identifier, std::size_t limit) const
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

  bool is_global(const irep_idt &identifier) const
  {
    return !local_may_alias.locals.is_local(identifier);
  }

  bool is_dirty(const irep_idt &identifier) const
  {
    return local_may_alias.dirty(identifier);
  }

  std::string to_string(const exprt &expr) const
  {
    return from_expr(ns, function_id, expr);
  }

  /// \return the effects of calling \p callee: from the library tables, else
  ///   from the summary of its body, else unknown
  perf_effectst call_effects(const irep_idt &callee) const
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

  /// \return the traversal summary of \p callee if it is a read-only
  ///   traversal, or nullptr
  const perf_traversalt *call_traversal(const irep_idt &callee) const
  {
    if(const auto library = perf_library_traversal(callee))
      return library;
    const auto summary = summaries.find(callee);
    if(
      summary != summaries.end() &&
      !summary->second.traversal.arguments.empty() &&
      summary->second.effects.is_pure())
    {
      return &summary->second.traversal;
    }
    return nullptr;
  }

  /// \return the summary of \p callee's body, or nullptr
  const function_summaryt *body_summary(const irep_idt &callee) const
  {
    const auto summary = summaries.find(callee);
    return summary == summaries.end() ? nullptr : &summary->second;
  }

  pointer_targetst
  targets(goto_programt::const_targett t, const exprt &pointer) const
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
        if(opaque_pointers.count(to_symbol_expr(object).identifier()) != 0)
        {
          known = true;
          result.unknown = true;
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
        const exprt &root = lhs_root(target);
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

  /// Conservative may-alias: local_may_aliast, plus "both may point to
  /// objects that existed on function entry".
  bool may_alias(goto_programt::const_targett t, const exprt &a, const exprt &b)
    const
  {
    if(local_may_alias.aliases(t, a, b))
      return true;
    const pointer_targetst ta = targets(t, a);
    const pointer_targetst tb = targets(t, b);
    return ta.unknown || tb.unknown || (ta.foreign && tb.foreign);
  }

  /// The effect of a write through \p pointer, in terms of the caller.
  perf_effectst
  write_effect(goto_programt::const_targett t, const exprt &pointer) const
  {
    perf_effectst result;
    const pointer_targetst target = targets(t, pointer);
    if(target.unknown)
      result.unknown = true;
    for(const auto &object : target.objects)
    {
      if(is_global(object))
        result.unknown = true;
    }
    // A global pointer that is not a parameter.
    if(target.foreign && target.parameters.empty() && target.objects.empty())
      result.unknown = true;
    result.written_arguments = target.parameters;
    return result;
  }

  /// The effect of assigning to \p lhs, in terms of the caller.
  perf_effectst
  lhs_effect(goto_programt::const_targett t, const exprt &lhs) const
  {
    perf_effectst result;
    const exprt &root = lhs_root(lhs);
    if(root.id() == ID_symbol)
    {
      if(is_global(to_symbol_expr(root).identifier()))
        result.unknown = true;
    }
    else if(root.id() == ID_dereference)
      return write_effect(t, to_dereference_expr(root).pointer());
    else
      result.unknown = true;
    return result;
  }
};

/// Collect the dereferenced pointers in the parts of \p expr that are read.
static void
collect_dereferences(const exprt &expr, std::vector<exprt> &dereferences)
{
  if(expr.id() == ID_dereference)
    dereferences.push_back(to_dereference_expr(expr).pointer());
  for(const auto &op : expr.operands())
    collect_dereferences(op, dereferences);
}

/// \return the expressions that \p instruction reads
static std::vector<exprt> read_expressions(const goto_programt::instructiont &i)
{
  std::vector<exprt> result;
  auto add_lhs = [&result](const exprt &lhs)
  {
    // The sub-expressions of an lhs, other than the written object itself,
    // are read (indices, pointers that are dereferenced).
    if(lhs.id() == ID_index)
    {
      result.push_back(to_index_expr(lhs).index());
      if(to_index_expr(lhs).array().id() != ID_symbol)
        result.push_back(to_index_expr(lhs).array());
    }
    else if(lhs.id() == ID_member)
    {
      if(to_member_expr(lhs).struct_op().id() != ID_symbol)
        result.push_back(to_member_expr(lhs).struct_op());
    }
    else if(lhs.id() == ID_dereference)
      result.push_back(to_dereference_expr(lhs).pointer());
    else if(lhs.id() != ID_symbol && lhs.is_not_nil())
      result.push_back(lhs);
  };
  if(i.is_assign())
  {
    add_lhs(i.assign_lhs());
    result.push_back(i.assign_rhs());
  }
  else if(i.is_function_call())
  {
    add_lhs(i.call_lhs());
    result.push_back(i.call_function());
    for(const auto &argument : i.call_arguments())
      result.push_back(argument);
  }
  else if(i.has_condition())
    result.push_back(i.condition());
  else if(i.is_set_return_value())
    result.push_back(i.return_value());
  else if(i.is_other())
    result.push_back(i.get_other());
  return result;
}

/// Facts about one function body used to compute its summary.
struct body_factst
{
  struct call_sitet
  {
    irep_idt callee;
    /// The effect of writing through each argument.
    std::vector<perf_effectst> argument_writes;
    /// For each argument, the parameter whose object it points into, if it
    /// is exactly one.
    std::vector<std::optional<std::size_t>> pointer_parameter;
    /// For each argument, the parameter it is, if it is one.
    std::vector<std::optional<std::size_t>> value_parameter;
  };

  /// Where a returned pointer comes from.
  struct return_sourcet
  {
    enum class kindt
    {
      /// The unmodified value of a parameter.
      PARAMETER,
      /// A fresh allocation, or NULL.
      FRESH,
      /// The result of a call that is passed a parameter.
      CALL,
      /// Anything else.
      OTHER
    };
    kindt kind = kindt::OTHER;
    /// PARAMETER and CALL: the parameter.
    std::size_t parameter = 0;
    /// CALL: the callee and the index of the argument the parameter is
    /// passed as.
    irep_idt callee;
    std::size_t argument = 0;
  };

  perf_effectst own_effects;
  std::vector<return_sourcet> return_sources;
  std::vector<call_sitet> calls;
  /// Traversals by loops of the function itself.
  perf_traversalt own_traversal;
};

/// Find the loops of \p context's function that traverse a parameter.
static void
find_own_traversals(const function_contextt &context, perf_traversalt &dest)
{
  natural_loopst loops;
  loops(context.goto_function.body);
  std::set<std::size_t> seen;
  bool single_scan = false;
  bool comparison_scan = false;

  for(const auto &loop_entry : loops.loop_map)
  {
    const auto header = loop_entry.first;
    const auto &loop = loop_entry.second;

    std::set<irep_idt> assigned;
    for(const auto &t : loop)
    {
      if(t->is_assign() && t->assign_lhs().id() == ID_symbol)
        assigned.insert(to_symbol_expr(t->assign_lhs()).identifier());
      else if(t->is_function_call() && t->call_lhs().id() == ID_symbol)
        assigned.insert(to_symbol_expr(t->call_lhs()).identifier());
    }

    std::set<std::size_t> traversed;
    std::set<std::size_t> walked;
    for(const auto &t : loop)
    {
      // Array scans: reads through a pointer that changes in the loop and
      // points into exactly one parameter's object.
      std::vector<exprt> dereferences;
      for(const auto &read : read_expressions(*t))
        collect_dereferences(read, dereferences);
      for(const auto &pointer : dereferences)
      {
        bool varies = false;
        for(const auto &id : find_symbol_identifiers(pointer))
          varies |= assigned.count(id) != 0;
        if(!varies)
          continue;
        const pointer_targetst target = context.targets(t, pointer);
        if(!target.unknown && target.parameters.size() == 1)
          traversed.insert(*target.parameters.begin());
      }

      // List walks: q = q->next, where q starts as a parameter.
      if(t->is_assign() && t->assign_lhs().id() == ID_symbol)
      {
        const symbol_exprt &q = to_symbol_expr(t->assign_lhs());
        const exprt &rhs = skip_typecast(t->assign_rhs());
        if(
          q.type().id() == ID_pointer && rhs.id() == ID_member &&
          to_member_expr(rhs).struct_op().id() == ID_dereference &&
          skip_typecast(
            to_dereference_expr(to_member_expr(rhs).struct_op()).pointer()) ==
            q)
        {
          const pointer_targetst target = context.targets(header, q);
          if(target.parameters.size() == 1)
          {
            traversed.insert(*target.parameters.begin());
            walked.insert(*target.parameters.begin());
          }
        }
      }
    }

    // A length parameter: an integer parameter in an exit condition.
    std::set<std::size_t> length_parameters;
    for(const auto &t : loop)
    {
      if(!t->is_goto() || !t->has_condition())
        continue;
      bool exits = false;
      for(const auto &target : t->targets)
        exits |= !loop.contains(target);
      if(!exits)
        continue;
      for(const auto &id : find_symbol_identifiers(t->condition()))
      {
        const auto parameter = context.parameter_index.find(id);
        if(
          parameter != context.parameter_index.end() &&
          context.ns.lookup(id).type.id() != ID_pointer)
        {
          length_parameters.insert(parameter->second);
        }
      }
    }
    std::optional<std::size_t> length;
    if(length_parameters.size() == 1)
      length = *length_parameters.begin();

    for(const auto index : traversed)
    {
      const bool list = walked.count(index) != 0;
      if(seen.insert(index).second)
        dest.arguments.push_back({index, length, list});
      else if(list)
      {
        for(auto &argument : dest.arguments)
          argument.list |= argument.pointer == index;
      }
      dest.list |= list;
    }
    // A loop that scans two arguments in step is a comparison: it stops at
    // the first difference.
    if(traversed.size() == 1)
      single_scan = true;
    else if(traversed.size() >= 2)
      comparison_scan = true;
  }
  dest.comparison = comparison_scan && !single_scan;
}

/// Compute the facts about the body of \p context's function.
static body_factst compute_body_facts(const function_contextt &context)
{
  body_factst facts;
  const goto_programt &body = context.goto_function.body;
  forall_goto_program_instructions(t, body)
  {
    if(t->is_assign())
      facts.own_effects.join(context.lhs_effect(t, t->assign_lhs()));
    else if(t->is_function_call())
    {
      if(t->call_lhs().is_not_nil())
        facts.own_effects.join(context.lhs_effect(t, t->call_lhs()));
      body_factst::call_sitet call;
      call.callee = callee_name(t->call_function());
      if(call.callee.empty())
        facts.own_effects.unknown = true;
      for(const auto &argument : t->call_arguments())
      {
        if(argument.type().id() == ID_pointer)
        {
          call.argument_writes.push_back(context.write_effect(t, argument));
          const pointer_targetst target = context.targets(t, argument);
          if(!target.unknown && target.parameters.size() == 1)
            call.pointer_parameter.push_back(*target.parameters.begin());
          else
            call.pointer_parameter.push_back({});
        }
        else
        {
          call.argument_writes.emplace_back();
          call.pointer_parameter.push_back({});
        }
        const exprt &value = skip_typecast(argument);
        std::optional<std::size_t> value_parameter;
        if(value.id() == ID_symbol)
        {
          const auto parameter =
            context.parameter_index.find(to_symbol_expr(value).identifier());
          if(parameter != context.parameter_index.end())
            value_parameter = parameter->second;
        }
        call.value_parameter.push_back(value_parameter);
      }
      facts.calls.push_back(std::move(call));
    }
    else if(t->is_other())
    {
      const irep_idt &statement = t->get_other().get_statement();
      if(statement == ID_printf || statement == ID_output)
        facts.own_effects.io = true;
      else if(
        statement == ID_array_set || statement == ID_array_copy ||
        statement == ID_array_replace)
      {
        facts.own_effects.join(
          context.write_effect(t, t->get_other().operands().front()));
      }
      else if(statement != ID_fence && statement != ID_expression)
        facts.own_effects.unknown = true;
    }
    else if(
      t->is_start_thread() || t->is_end_thread() || t->is_throw() ||
      t->is_catch())
    {
      facts.own_effects.unknown = true;
    }
  }
  find_own_traversals(context, facts.own_traversal);

  // Where returned pointers come from.
  std::map<irep_idt, std::vector<goto_programt::const_targett>> definitions;
  forall_goto_program_instructions(t, body)
  {
    const exprt *lhs = t->is_assign()          ? &t->assign_lhs()
                       : t->is_function_call() ? &t->call_lhs()
                                               : nullptr;
    if(lhs != nullptr && lhs->id() == ID_symbol)
      definitions[to_symbol_expr(*lhs).identifier()].push_back(t);
  }
  using sourcet = body_factst::return_sourcet;
  std::set<irep_idt> visiting;
  std::function<void(const exprt &, std::size_t)> sources =
    [&](const exprt &value_full, std::size_t depth)
  {
    const exprt &value = skip_typecast(value_full);
    sourcet source;
    if(value.is_constant())
    {
      source.kind = sourcet::kindt::FRESH;
      facts.return_sources.push_back(source);
      return;
    }
    if(value.id() != ID_symbol || depth > 4)
    {
      facts.return_sources.push_back(source);
      return;
    }
    const irep_idt &id = to_symbol_expr(value).identifier();
    const auto definition = definitions.find(id);
    const auto parameter = context.parameter_index.find(id);
    if(definition == definitions.end())
    {
      if(parameter != context.parameter_index.end())
      {
        source.kind = sourcet::kindt::PARAMETER;
        source.parameter = parameter->second;
      }
      facts.return_sources.push_back(source);
      return;
    }
    if(!visiting.insert(id).second)
      return;
    for(const auto &t : definition->second)
    {
      if(t->is_assign())
      {
        sources(t->assign_rhs(), depth + 1);
        continue;
      }
      sourcet call_source;
      const irep_idt callee = callee_name(t->call_function());
      const auto effects = perf_library_effects(callee);
      if(
        effects.has_value() && effects->allocates && !effects->unknown &&
        effects->written_arguments.empty())
      {
        call_source.kind = sourcet::kindt::FRESH;
      }
      else
      {
        const auto &arguments = t->call_arguments();
        for(std::size_t i = 0; i < arguments.size(); ++i)
        {
          const exprt &argument = skip_typecast(arguments[i]);
          if(argument.id() != ID_symbol)
            continue;
          const auto p =
            context.parameter_index.find(to_symbol_expr(argument).identifier());
          if(p != context.parameter_index.end())
          {
            call_source.kind = sourcet::kindt::CALL;
            call_source.parameter = p->second;
            call_source.callee = callee;
            call_source.argument = i;
            break;
          }
        }
      }
      facts.return_sources.push_back(call_source);
    }
    visiting.erase(id);
  };
  forall_goto_program_instructions(t, body)
  {
    if(t->is_set_return_value() && t->return_value().type().id() == ID_pointer)
    {
      sources(t->return_value(), 0);
    }
  }
  return facts;
}

/// Compute the summaries of all functions with a body.
static summariest
compute_summaries(const goto_functionst &goto_functions, const namespacet &ns)
{
  summariest summaries;
  std::map<irep_idt, body_factst> facts;
  for(const auto &entry : goto_functions.function_map)
  {
    if(!analysed(entry.second))
      continue;
    function_contextt context{entry.first, entry.second, ns, summaries};
    facts.emplace(entry.first, compute_body_facts(context));
    summaries[entry.first].effects = facts[entry.first].own_effects;
  }

  auto callee_effects = [&summaries](const irep_idt &callee)
  {
    if(const auto library = perf_library_effects(callee))
      return *library;
    const auto summary = summaries.find(callee);
    if(summary != summaries.end())
      return summary->second.effects;
    perf_effectst unknown;
    unknown.unknown = true;
    return unknown;
  };

  // Effects: least fixpoint over the call graph.
  for(bool changed = true; changed;)
  {
    changed = false;
    for(const auto &entry : facts)
    {
      perf_effectst &effects = summaries[entry.first].effects;
      for(const auto &call : entry.second.calls)
      {
        if(call.callee.empty())
          continue;
        const perf_effectst callee = callee_effects(call.callee);
        perf_effectst effects_of_call;
        effects_of_call.io = callee.io;
        effects_of_call.allocates = callee.allocates;
        effects_of_call.unknown = callee.unknown;
        for(std::size_t i = 0; i < call.argument_writes.size(); ++i)
        {
          if(callee.writes_argument(i))
            effects_of_call.join(call.argument_writes[i]);
        }
        changed |= effects.join(effects_of_call);
      }
    }
  }

  // Traversals: functions that scan a parameter in a loop, or pass it to a
  // traversal. Wrappers of wrappers need more than one round. Only pure ones
  // are redundant traversals (F2); impure ones that also write through the
  // traversed argument are appenders (F4).
  for(const auto &entry : facts)
    summaries[entry.first].traversal = entry.second.own_traversal;
  for(std::size_t round = 0; round < 3; ++round)
  {
    for(const auto &entry : facts)
    {
      function_summaryt &summary = summaries[entry.first];
      std::set<std::size_t> known;
      for(const auto &argument : summary.traversal.arguments)
        known.insert(argument.pointer);
      bool any_comparison = summary.traversal.comparison;
      bool any_scan =
        !summary.traversal.arguments.empty() && !summary.traversal.comparison;
      for(const auto &call : entry.second.calls)
      {
        const perf_traversalt *callee = perf_library_traversal(call.callee);
        if(callee == nullptr && perf_library_effects(call.callee).has_value())
          continue;
        if(callee == nullptr)
        {
          const auto s = summaries.find(call.callee);
          if(s != summaries.end() && !s->second.traversal.arguments.empty())
            callee = &s->second.traversal;
        }
        if(callee == nullptr)
          continue;
        for(const auto &argument : callee->arguments)
        {
          if(argument.pointer >= call.pointer_parameter.size())
            continue;
          const auto parameter = call.pointer_parameter[argument.pointer];
          if(!parameter.has_value() || !known.insert(*parameter).second)
            continue;
          std::optional<std::size_t> length;
          if(
            argument.length.has_value() &&
            *argument.length < call.value_parameter.size())
          {
            length = call.value_parameter[*argument.length];
          }
          const bool list = callee->list || argument.list;
          summary.traversal.arguments.push_back({*parameter, length, list});
          summary.traversal.list |= list;
          if(callee->comparison)
            any_comparison = true;
          else
            any_scan = true;
        }
      }
      summary.traversal.comparison = any_comparison && !any_scan;
    }
  }

  // Functions that return (the start of) the object an argument points to.
  // Library functions do so if they append to or copy into their first
  // argument.
  auto returns_argument =
    [&summaries](const irep_idt &callee) -> std::optional<std::size_t>
  {
    if(
      perf_library_accumulator(callee) != nullptr ||
      perf_library_string_overwrite(callee))
    {
      return 0;
    }
    const auto summary = summaries.find(callee);
    if(summary == summaries.end())
      return {};
    return summary->second.returns_argument;
  };
  using sourcet = body_factst::return_sourcet;
  for(bool changed = true; changed;)
  {
    changed = false;
    for(const auto &entry : facts)
    {
      std::optional<std::size_t> result;
      bool valid = true;
      for(const auto &source : entry.second.return_sources)
      {
        if(source.kind == sourcet::kindt::FRESH)
          continue;
        std::optional<std::size_t> parameter;
        if(source.kind == sourcet::kindt::PARAMETER)
          parameter = source.parameter;
        else if(
          source.kind == sourcet::kindt::CALL &&
          returns_argument(source.callee) == source.argument)
        {
          parameter = source.parameter;
        }
        if(
          !parameter.has_value() || (result.has_value() && result != parameter))
        {
          valid = false;
          break;
        }
        result = parameter;
      }
      if(!valid)
        result.reset();
      auto &summary = summaries[entry.first];
      if(summary.returns_argument != result)
      {
        // Only grow from "unknown" to a parameter, to guarantee termination.
        if(!summary.returns_argument.has_value())
        {
          summary.returns_argument = result;
          changed = true;
        }
      }
    }
  }
  return summaries;
}

/// The footprint of one loop.
struct loop_contextt
{
  goto_programt::const_targett header;
  const natural_loopst::loopt *loop;
  /// Symbols assigned as a whole.
  std::set<irep_idt> assigned;
  /// Symbols of which a part (element or member) is assigned.
  std::set<irep_idt> partially_assigned;
  /// Symbols declared in the loop.
  std::set<irep_idt> declared;
  /// Assignments and calls whose left-hand side is not a symbol.
  std::vector<goto_programt::const_targett> memory_writes;
  std::vector<goto_programt::const_targett> calls;
  /// Instructions with an edge back to the header.
  std::vector<goto_programt::const_targett> latches;
  /// Instructions not handled by the footprint (assembly, threads).
  std::vector<goto_programt::const_targett> unhandled;

  bool contains(goto_programt::const_targett t) const
  {
    return loop->contains(t);
  }
};

/// Why a side condition failed.
struct interferencet
{
  /// If true, calls with unknown effects are not counted, but recorded in
  /// assumed_callees.
  bool ignore_unknown_calls = false;
  bool found = false;
  std::string reason;
  /// True if all interfering writes are direct assignments through the
  /// same base pointer as the traversed one (so a bounded check can decide
  /// whether they change the result).
  bool direct_writes_only = true;
  std::set<std::string> assumed_callees;

  void add(const std::string &why, bool direct)
  {
    if(!found)
      reason = why;
    found = true;
    direct_writes_only &= direct;
  }
};

static std::string line_of(const goto_programt::instructiont &instruction)
{
  const irep_idt &line = instruction.source_location().get_line();
  return line.empty() ? std::string{} : " (line " + id2string(line) + ")";
}

/// The detectors, run per function.
class perf_detectort
{
public:
  perf_detectort(
    const goto_modelt &goto_model,
    const function_contextt &context,
    const optionst &options,
    message_handlert &message_handler,
    std::vector<perf_findingt> &findings,
    std::vector<perf_findingt> &dropped)
    : goto_model(goto_model),
      context(context),
      options(options),
      message_handler(message_handler),
      findings(findings),
      dropped(dropped)
  {
  }

  /// Run all detectors on all loops.
  void operator()();

  std::size_t loops = 0;
  std::size_t bmc_checks = 0;
  double bmc_seconds = 0;

protected:
  const goto_modelt &goto_model;
  const function_contextt &context;
  const optionst &options;
  message_handlert &message_handler;
  std::vector<perf_findingt> &findings;
  std::vector<perf_findingt> &dropped;

  natural_loopst natural_loops;
  /// The innermost loop of each instruction.
  std::map<
    goto_programt::const_targett,
    goto_programt::const_targett,
    goto_programt::target_less_than>
    innermost;
  /// Local variables whose address escapes to a call with unknown effects
  /// or to memory.
  std::set<irep_idt> escaped;
  /// Local pointer variables whose value is stored to memory, to a global,
  /// or passed to a call with unknown effects other than as the first
  /// argument of an accumulating call.
  std::set<irep_idt> escaped_values;

  loop_contextt make_loop_context(
    goto_programt::const_targett header,
    const natural_loopst::loopt &loop) const;
  void compute_escaped();

  void object_interference(
    const loop_contextt &loop,
    goto_programt::const_targett at,
    const exprt &pointer,
    goto_programt::const_targett skip,
    interferencet &result) const;
  bool value_invariant(
    const loop_contextt &loop,
    goto_programt::const_targett at,
    const exprt &expr,
    goto_programt::const_targett skip,
    interferencet &result) const;
  bool address_invariant(
    const loop_contextt &loop,
    goto_programt::const_targett at,
    const exprt &object,
    goto_programt::const_targett skip,
    interferencet &result) const;

  bool lvalue_invariant(
    const loop_contextt &loop,
    goto_programt::const_targett at,
    const exprt &lvalue,
    interferencet &result) const;

  bool executed_every_iteration(
    const loop_contextt &loop,
    goto_programt::const_targett t) const;
  bool continues_iterating(
    const loop_contextt &loop,
    goto_programt::const_targett t) const;
  bool live_after(const loop_contextt &loop, const irep_idt &identifier) const;
  std::string iterations(
    const loop_contextt &loop,
    std::optional<goto_programt::const_targett> call,
    const std::string &operation) const;
  bool compiler_may_hoist(const loop_contextt &loop) const;
  std::optional<mp_integer>
  constant_trip_count(const loop_contextt &loop) const;
  std::optional<bool> small_object(
    goto_programt::const_targett t,
    const exprt &pointer,
    const std::optional<exprt> &length) const;
  bool assigned_only_from(
    const loop_contextt &loop,
    const exprt &variable,
    goto_programt::const_targett call) const;

  perf_findingt make_record(
    const char *finding_class,
    const loop_contextt &loop,
    goto_programt::const_targett site) const;
  std::string call_text(goto_programt::const_targett call) const;

  void detect_f1(const loop_contextt &loop);
  void detect_f2(const loop_contextt &loop, goto_programt::const_targett call);
  void detect_f4(const loop_contextt &loop, goto_programt::const_targett call);
  void detect_f4_appender(
    const loop_contextt &loop,
    goto_programt::const_targett call);
  void detect_f4_realloc(
    const loop_contextt &loop,
    goto_programt::const_targett call,
    const perf_accumulatort &accumulator);
};

loop_contextt perf_detectort::make_loop_context(
  goto_programt::const_targett header,
  const natural_loopst::loopt &loop) const
{
  loop_contextt result;
  result.header = header;
  result.loop = &loop;
  auto add_write = [&result](goto_programt::const_targett t, const exprt &lhs)
  {
    if(lhs.is_nil())
      return;
    if(lhs.id() == ID_symbol)
      result.assigned.insert(to_symbol_expr(lhs).identifier());
    else
    {
      const exprt &root = lhs_root(lhs);
      if(root.id() == ID_symbol)
        result.partially_assigned.insert(to_symbol_expr(root).identifier());
      result.memory_writes.push_back(t);
    }
  };
  for(const auto &t : loop)
  {
    if(t->is_assign())
      add_write(t, t->assign_lhs());
    else if(t->is_function_call())
    {
      add_write(t, t->call_lhs());
      result.calls.push_back(t);
    }
    else if(t->is_decl())
      result.declared.insert(t->decl_symbol().identifier());
    else if(t->is_other())
    {
      const irep_idt &statement = t->get_other().get_statement();
      if(
        statement != ID_fence && statement != ID_expression &&
        statement != ID_printf && statement != ID_output)
      {
        result.unhandled.push_back(t);
      }
    }
    else if(t->is_start_thread() || t->is_throw() || t->is_catch())
      result.unhandled.push_back(t);

    for(const auto &successor : context.goto_function.body.get_successors(t))
    {
      if(successor == header)
      {
        result.latches.push_back(t);
        break;
      }
    }
  }
  return result;
}

void perf_detectort::compute_escaped()
{
  const goto_programt &body = context.goto_function.body;
  // Copies between local pointers, `x = e`: if x escapes, so do the
  // variables in e.
  std::vector<std::pair<irep_idt, find_symbols_sett>> copies;
  auto add_values = [this](const exprt &expr)
  {
    for(const auto &id : find_symbol_identifiers(expr))
    {
      if(!context.is_global(id))
        escaped_values.insert(id);
    }
  };
  forall_goto_program_instructions(t, body)
  {
    if(t->is_function_call())
    {
      const irep_idt callee = callee_name(t->call_function());
      const perf_effectst effects = context.call_effects(callee);
      const auto &arguments = t->call_arguments();
      const bool accumulating = perf_library_accumulator(callee) != nullptr;
      for(std::size_t i = 0; i < arguments.size(); ++i)
      {
        if(
          arguments[i].type().id() == ID_pointer && effects.unknown &&
          !(accumulating && i == 0))
        {
          add_values(arguments[i]);
        }
      }
      if(t->call_lhs().is_not_nil() && t->call_lhs().id() != ID_symbol)
        add_values(t->call_lhs());
      if(!effects.unknown)
        continue;
      for(const auto &argument : t->call_arguments())
      {
        if(argument.type().id() != ID_pointer)
          continue;
        for(const auto &object : context.targets(t, argument).objects)
          escaped.insert(object);
      }
    }
    else if(t->is_assign() && t->assign_rhs().type().id() == ID_pointer)
    {
      const exprt &root = lhs_root(t->assign_lhs());
      if(
        root.id() == ID_symbol &&
        !context.is_global(to_symbol_expr(root).identifier()) &&
        t->assign_lhs().id() == ID_symbol)
      {
        copies.emplace_back(
          to_symbol_expr(root).identifier(),
          find_symbol_identifiers(t->assign_rhs()));
        continue;
      }
      add_values(t->assign_rhs());
      for(const auto &object : context.targets(t, t->assign_rhs()).objects)
        escaped.insert(object);
    }
  }
  for(bool changed = true; changed;)
  {
    changed = false;
    for(const auto &copy : copies)
    {
      if(escaped_values.count(copy.first) == 0)
        continue;
      for(const auto &id : copy.second)
      {
        if(!context.is_global(id))
          changed |= escaped_values.insert(id).second;
      }
    }
  }
}

void perf_detectort::object_interference(
  const loop_contextt &loop,
  goto_programt::const_targett at,
  const exprt &pointer,
  goto_programt::const_targett skip,
  interferencet &result) const
{
  const pointer_targetst target = context.targets(at, pointer);
  const std::optional<irep_idt> base = pointer_base(pointer);
  const std::string text = "`" + context.to_string(pointer) + "`";

  for(const auto &t : loop.memory_writes)
  {
    if(t == skip)
      continue;
    const exprt &lhs = t->is_assign() ? t->assign_lhs() : t->call_lhs();
    const exprt &root = lhs_root(lhs);
    bool may_write = false;
    bool direct = false;
    bool entry_alias_only = false;
    if(root.id() == ID_symbol)
    {
      const irep_idt &identifier = to_symbol_expr(root).identifier();
      if(target.objects.count(identifier) != 0)
        may_write = true;
      else if(context.is_global(identifier))
        may_write = target.unknown || target.foreign;
      else if(context.is_dirty(identifier))
        may_write = target.unknown;
      direct = base.has_value() && *base == identifier && t->is_assign();
    }
    else if(root.id() == ID_dereference)
    {
      const exprt &written = to_dereference_expr(root).pointer();
      may_write = context.may_alias(t, written, pointer);
      entry_alias_only =
        may_write && !context.local_may_alias.aliases(t, written, pointer) &&
        !context.targets(t, written).unknown && !target.unknown;
      direct =
        t->is_assign() && base.has_value() && pointer_base(written) == base;
    }
    else
      may_write = true;

    if(may_write)
    {
      result.add(
        "`" + context.to_string(lhs) + "`" + line_of(*t) +
          " may modify the object " + text + " points to" +
          (entry_alias_only ? " (if both pointed to the same object on entry)"
                            : ""),
        direct);
    }
  }

  for(const auto &t : loop.calls)
  {
    if(t == skip)
      continue;
    const irep_idt callee = callee_name(t->call_function());
    const perf_effectst effects = context.call_effects(callee);
    const std::string callee_text =
      callee.empty() ? "a function pointer" : "`" + id2string(callee) + "`";
    if(effects.unknown)
    {
      bool reachable = target.unknown || target.foreign || target.heap;
      for(const auto &object : target.objects)
        reachable |= context.is_global(object) || escaped.count(object) != 0;
      // A callee that is passed a pointer that may point to the object is not
      // assumed to leave it alone; only indirect reachability (through
      // globals or escaped pointers) is.
      bool passed = false;
      for(const auto &argument : t->call_arguments())
      {
        if(argument.type().id() == ID_pointer)
          passed |= context.local_may_alias.aliases(t, argument, pointer);
      }
      if(!reachable && !passed)
        continue;
      if(result.ignore_unknown_calls && !passed)
      {
        result.assumed_callees.insert(
          callee.empty() ? "<function pointer>" : id2string(callee));
      }
      else
      {
        result.add(
          "call to " + callee_text + line_of(*t) +
            " with unknown effects may modify the object " + text +
            " points to",
          false);
      }
      continue;
    }
    const auto &arguments = t->call_arguments();
    for(std::size_t i = 0; i < arguments.size(); ++i)
    {
      if(
        effects.writes_argument(i) && arguments[i].type().id() == ID_pointer &&
        context.may_alias(t, arguments[i], pointer))
      {
        result.add(
          callee_text + line_of(*t) + " writes through argument " +
            std::to_string(i + 1) + ", which may point to the object " + text +
            " points to",
          false);
      }
    }
  }
}

bool perf_detectort::address_invariant(
  const loop_contextt &loop,
  goto_programt::const_targett at,
  const exprt &object,
  goto_programt::const_targett skip,
  interferencet &result) const
{
  if(object.id() == ID_symbol)
  {
    const irep_idt &identifier = to_symbol_expr(object).identifier();
    if(loop.declared.count(identifier) != 0)
    {
      result.add(
        "`" + context.to_string(object) + "` is declared in the loop", false);
      return false;
    }
    return true;
  }
  if(object.id() == ID_index)
  {
    const index_exprt &index = to_index_expr(object);
    return address_invariant(loop, at, index.array(), skip, result) &&
           value_invariant(loop, at, index.index(), skip, result);
  }
  if(object.id() == ID_member)
  {
    return address_invariant(
      loop, at, to_member_expr(object).struct_op(), skip, result);
  }
  if(object.id() == ID_dereference)
  {
    return value_invariant(
      loop, at, to_dereference_expr(object).pointer(), skip, result);
  }
  if(object.id() == ID_string_constant)
    return true;
  if(object.id() == ID_typecast)
  {
    return address_invariant(
      loop, at, to_typecast_expr(object).op(), skip, result);
  }
  result.add(
    "cannot show that the address of `" + context.to_string(object) +
      "` is loop invariant",
    false);
  return false;
}

bool perf_detectort::value_invariant(
  const loop_contextt &loop,
  goto_programt::const_targett at,
  const exprt &expr,
  goto_programt::const_targett skip,
  interferencet &result) const
{
  if(expr.is_constant() || expr.id() == ID_string_constant)
    return true;
  if(expr.id() == ID_symbol)
  {
    const irep_idt &identifier = to_symbol_expr(expr).identifier();
    if(
      loop.assigned.count(identifier) != 0 ||
      loop.partially_assigned.count(identifier) != 0 ||
      loop.declared.count(identifier) != 0)
    {
      result.add(
        "`" + context.to_string(expr) + "` is assigned in the loop", false);
      return false;
    }
    if(
      expr.type().id() != ID_code &&
      (context.is_global(identifier) || context.is_dirty(identifier)))
    {
      interferencet local;
      local.ignore_unknown_calls = result.ignore_unknown_calls;
      object_interference(loop, at, address_of_exprt{expr}, skip, local);
      result.assumed_callees.insert(
        local.assumed_callees.begin(), local.assumed_callees.end());
      if(local.found)
      {
        result.add(local.reason, local.direct_writes_only);
        return false;
      }
    }
    return true;
  }
  if(expr.id() == ID_address_of)
  {
    return address_invariant(
      loop, at, to_address_of_expr(expr).object(), skip, result);
  }
  if(expr.id() == ID_dereference)
  {
    const exprt &pointer = to_dereference_expr(expr).pointer();
    if(!value_invariant(loop, at, pointer, skip, result))
      return false;
    interferencet local;
    local.ignore_unknown_calls = result.ignore_unknown_calls;
    object_interference(loop, at, pointer, skip, local);
    result.assumed_callees.insert(
      local.assumed_callees.begin(), local.assumed_callees.end());
    if(local.found)
    {
      result.add(local.reason, local.direct_writes_only);
      return false;
    }
    return true;
  }
  if(expr.id() == ID_side_effect || expr.id() == ID_nondet_symbol)
  {
    result.add("non-deterministic value", false);
    return false;
  }
  for(const auto &op : expr.operands())
  {
    if(!value_invariant(loop, at, op, skip, result))
      return false;
  }
  return true;
}

/// \return true if \p lvalue (with typecasts stripped) denotes the same
///   storage in every iteration of \p loop; its value may change
bool perf_detectort::lvalue_invariant(
  const loop_contextt &loop,
  goto_programt::const_targett at,
  const exprt &lvalue,
  interferencet &result) const
{
  const exprt &e = skip_typecast(lvalue);
  if(e.id() == ID_symbol)
    return address_invariant(loop, at, e, at, result);
  if(e.id() == ID_member)
    return lvalue_invariant(loop, at, to_member_expr(e).struct_op(), result);
  if(e.id() == ID_index)
  {
    return lvalue_invariant(loop, at, to_index_expr(e).array(), result) &&
           value_invariant(loop, at, to_index_expr(e).index(), at, result);
  }
  if(e.id() == ID_dereference)
  {
    return value_invariant(
      loop, at, to_dereference_expr(e).pointer(), at, result);
  }
  result.add("`" + context.to_string(e) + "` is not a variable", false);
  return false;
}

bool perf_detectort::executed_every_iteration(
  const loop_contextt &loop,
  goto_programt::const_targett t) const
{
  if(t == loop.header)
    return true;
  // Is there a path from the header back to the header that avoids t?
  std::set<goto_programt::const_targett, goto_programt::target_less_than>
    visited;
  std::vector<goto_programt::const_targett> work{loop.header};
  while(!work.empty())
  {
    const auto current = work.back();
    work.pop_back();
    for(const auto &successor :
        context.goto_function.body.get_successors(current))
    {
      if(successor == loop.header)
        return false;
      if(
        successor == t || !loop.contains(successor) ||
        !visited.insert(successor).second)
      {
        continue;
      }
      work.push_back(successor);
    }
  }
  return true;
}

bool perf_detectort::continues_iterating(
  const loop_contextt &loop,
  goto_programt::const_targett t) const
{
  // Is the header reachable from t within the loop?
  std::set<goto_programt::const_targett, goto_programt::target_less_than>
    visited;
  std::vector<goto_programt::const_targett> work{t};
  while(!work.empty())
  {
    const auto current = work.back();
    work.pop_back();
    for(const auto &successor :
        context.goto_function.body.get_successors(current))
    {
      if(successor == loop.header)
        return true;
      if(!loop.contains(successor) || !visited.insert(successor).second)
        continue;
      work.push_back(successor);
    }
  }
  return false;
}

/// \return true if \p instruction reads \p identifier
static bool
reads(const goto_programt::instructiont &instruction, const irep_idt &id)
{
  for(const auto &expr : read_expressions(instruction))
  {
    if(has_symbol_expr(expr, id, false))
      return true;
  }
  return false;
}

/// \return true if \p instruction overwrites all of \p identifier
static bool
kills(const goto_programt::instructiont &instruction, const irep_idt &id)
{
  if(instruction.is_assign())
  {
    const exprt &lhs = instruction.assign_lhs();
    return lhs.id() == ID_symbol && to_symbol_expr(lhs).identifier() == id;
  }
  if(instruction.is_function_call())
  {
    const exprt &lhs = instruction.call_lhs();
    return lhs.id() == ID_symbol && to_symbol_expr(lhs).identifier() == id;
  }
  if(instruction.is_decl())
    return instruction.decl_symbol().identifier() == id;
  if(instruction.is_dead())
    return instruction.dead_symbol().identifier() == id;
  return false;
}

bool perf_detectort::live_after(
  const loop_contextt &loop,
  const irep_idt &identifier) const
{
  if(context.is_global(identifier) || context.is_dirty(identifier))
    return true;
  std::set<goto_programt::const_targett, goto_programt::target_less_than>
    visited;
  std::vector<goto_programt::const_targett> work;
  for(const auto &t : *loop.loop)
  {
    for(const auto &successor : context.goto_function.body.get_successors(t))
    {
      if(!loop.contains(successor) && visited.insert(successor).second)
        work.push_back(successor);
    }
  }
  while(!work.empty())
  {
    const auto current = work.back();
    work.pop_back();
    if(reads(*current, identifier))
      return true;
    if(kills(*current, identifier))
      continue;
    for(const auto &successor :
        context.goto_function.body.get_successors(current))
    {
      if(visited.insert(successor).second)
        work.push_back(successor);
    }
  }
  return false;
}

std::string perf_detectort::iterations(
  const loop_contextt &loop,
  std::optional<goto_programt::const_targett> call,
  const std::string &operation) const
{
  // The exit condition closest to the header.
  std::optional<goto_programt::const_targett> best;
  for(const auto &t : *loop.loop)
  {
    if(!t->is_goto() || !t->has_condition() || t->condition().is_true())
      continue;
    bool exits = false;
    for(const auto &target : t->targets)
      exits |= !loop.contains(target);
    if(!exits)
      continue;
    if(!best.has_value() || t->location_number < (*best)->location_number)
    {
      best = t;
    }
  }
  if(!best.has_value())
    return "unknown (no conditional exit)";
  exprt condition = (*best)->condition();
  condition = condition.id() == ID_not ? to_not_expr(condition).op()
                                       : exprt{not_exprt{condition}};
  std::string text = context.to_string(condition);
  if(call.has_value() && (*call)->call_lhs().is_not_nil())
  {
    const std::string result = context.to_string((*call)->call_lhs());
    const auto position = text.find(result);
    if(position != std::string::npos)
    {
      text.replace(position, result.size(), operation);
      return "while " + text + " (the bound is the traversal itself: O(n^2))";
    }
  }
  return "while " + text;
}

/// \return the number of iterations of \p loop if it is a counting loop
///   with constant bounds, `for(v = k; v < c; v++)`, else an empty optional
std::optional<mp_integer>
perf_detectort::constant_trip_count(const loop_contextt &loop) const
{
  for(const auto &t : *loop.loop)
  {
    if(!t->is_goto() || !t->has_condition())
      continue;
    bool exits = false;
    for(const auto &target : t->targets)
      exits |= !loop.contains(target);
    if(!exits)
      continue;
    // The loop continues while `condition` holds.
    const exprt &guard = t->condition();
    if(guard.id() != ID_not)
      continue;
    const exprt &condition = to_not_expr(guard).op();
    if(
      condition.id() != ID_lt && condition.id() != ID_le &&
      condition.id() != ID_notequal)
    {
      continue;
    }
    const exprt &lhs = skip_typecast(to_binary_expr(condition).lhs());
    const auto bound =
      numeric_cast<mp_integer>(skip_typecast(to_binary_expr(condition).rhs()));
    if(lhs.id() != ID_symbol || !bound.has_value())
      continue;
    const irep_idt &variable = to_symbol_expr(lhs).identifier();
    // Only incremented by one in the loop.
    bool increments = false;
    bool other = false;
    for(const auto &u : *loop.loop)
    {
      const exprt *written = u->is_assign()          ? &u->assign_lhs()
                             : u->is_function_call() ? &u->call_lhs()
                                                     : nullptr;
      if(
        written == nullptr || written->id() != ID_symbol ||
        to_symbol_expr(*written).identifier() != variable)
      {
        continue;
      }
      const exprt &rhs = u->is_assign() ? skip_typecast(u->assign_rhs()) : lhs;
      const auto one =
        rhs.id() == ID_plus && rhs.operands().size() == 2
          ? numeric_cast<mp_integer>(skip_typecast(to_plus_expr(rhs).op1()))
          : std::optional<mp_integer>{};
      if(
        one.has_value() && *one == 1 &&
        skip_typecast(to_plus_expr(rhs).op0()) == lhs)
      {
        increments = true;
      }
      else
        other = true;
    }
    if(!increments || other || context.is_dirty(variable))
      continue;
    // Initialised to a constant just before the loop.
    auto before = loop.header;
    for(int i = 0;
        i < 4 && before != context.goto_function.body.instructions.begin();
        ++i)
    {
      --before;
      if(
        before->is_assign() && before->assign_lhs() == lhs &&
        !loop.contains(before))
      {
        const auto start =
          numeric_cast<mp_integer>(skip_typecast(before->assign_rhs()));
        if(!start.has_value())
          break;
        mp_integer count = *bound - *start;
        if(condition.id() == ID_le)
          count += 1;
        return count < 0 ? mp_integer{0} : count;
      }
    }
  }
  return {};
}

bool perf_detectort::compiler_may_hoist(const loop_contextt &loop) const
{
  if(!loop.memory_writes.empty() || !loop.unhandled.empty())
    return false;
  for(const auto &t : loop.calls)
  {
    if(!context.call_effects(callee_name(t->call_function())).is_pure())
      return false;
  }
  return true;
}

std::optional<bool> perf_detectort::small_object(
  goto_programt::const_targett t,
  const exprt &pointer,
  const std::optional<exprt> &length) const
{
  if(length.has_value())
  {
    const auto value = numeric_cast<mp_integer>(skip_typecast(*length));
    if(value.has_value() && *value <= small_object_bytes)
      return true;
  }
  const pointer_targetst target = context.targets(t, pointer);
  if(target.unknown || target.heap || !target.parameters.empty())
    return false;
  for(const auto &global : target.global_pointers)
  {
    if(!context.is_short_literal_pointer(global, small_object_bytes))
      return false;
  }
  for(const auto &object : target.objects)
  {
    const typet &type = context.ns.lookup(object).type;
    if(type.id() != ID_array)
      return false;
    const auto size = pointer_offset_size(type, context.ns);
    if(!size.has_value() || size->get() > small_object_bytes)
      return false;
  }
  return true;
}

bool perf_detectort::assigned_only_from(
  const loop_contextt &loop,
  const exprt &variable,
  goto_programt::const_targett call) const
{
  const exprt &var = skip_typecast(variable);
  const exprt &result = call->call_lhs();
  if(result.is_nil())
    return false;
  if(result == var)
    return true;
  // The results of this call and of other calls that reallocate or extend
  // the same variable (e.g. two realloc calls on different paths).
  std::set<exprt> derived{result};
  for(const auto &t : loop.calls)
  {
    if(
      t != call && t->call_lhs().is_not_nil() && !t->call_arguments().empty() &&
      skip_typecast(t->call_arguments().front()) == var)
    {
      const irep_idt name = callee_name(t->call_function());
      const perf_effectst effects = context.call_effects(name);
      if(
        perf_library_accumulator(name) != nullptr ||
        (effects.allocates && !effects.unknown && effects.writes_argument(0)))
      {
        derived.insert(t->call_lhs());
      }
    }
  }
  for(bool changed = true; changed;)
  {
    changed = false;
    for(const auto &t : *loop.loop)
    {
      if(
        t->is_assign() && t->assign_lhs().id() == ID_symbol &&
        derived.count(skip_typecast(t->assign_rhs())) != 0)
      {
        changed |= derived.insert(t->assign_lhs()).second;
      }
    }
  }
  bool found = false;
  for(const auto &t : *loop.loop)
  {
    if(t->is_assign() && t->assign_lhs() == var)
    {
      if(derived.count(skip_typecast(t->assign_rhs())) == 0)
        return false;
      found = true;
    }
    else if(t->is_function_call() && t->call_lhs() == var && t != call)
      return false;
  }
  return found;
}

std::string perf_detectort::call_text(goto_programt::const_targett call) const
{
  const irep_idt callee = callee_name(call->call_function());
  const symbolt *symbol = nullptr;
  std::string text;
  if(callee.empty())
    text = context.to_string(call->call_function());
  else if(!context.ns.lookup(callee, symbol))
    text = id2string(symbol->base_name);
  else
    text = id2string(callee);
  text += '(';
  bool first = true;
  for(const auto &argument : call->call_arguments())
  {
    if(!first)
      text += ", ";
    first = false;
    text += context.to_string(argument);
  }
  return text + ')';
}

perf_findingt perf_detectort::make_record(
  const char *finding_class,
  const loop_contextt &loop,
  goto_programt::const_targett site) const
{
  perf_findingt record;
  record.finding_class = finding_class;
  record.function = context.function_id;
  record.loop_location = loop.header->source_location();
  record.site_location = site->source_location();
  if(site->is_function_call())
  {
    record.callee = callee_name(site->call_function());
    record.operation = call_text(site);
  }
  return record;
}

void perf_detectort::detect_f2(
  const loop_contextt &loop,
  goto_programt::const_targett call)
{
  const irep_idt callee = callee_name(call->call_function());
  const perf_traversalt *traversal = context.call_traversal(callee);
  if(traversal == nullptr)
    return;
  const auto &arguments = call->call_arguments();

  perf_findingt record = make_record("F2", loop, call);
  auto drop = [this, &record](const std::string &reason)
  {
    record.reason = reason;
    dropped.push_back(record);
  };

  if(!executed_every_iteration(loop, call))
  {
    drop("not executed in every iteration");
    return;
  }

  // Are all arguments loop invariant (so that the call can be hoisted)?
  interferencet all_strict;
  bool all_invariant = true;
  for(const auto &argument : arguments)
  {
    if(!value_invariant(loop, call, argument, call, all_strict))
      all_invariant = false;
  }
  interferencet all_assumed;
  all_assumed.ignore_unknown_calls = true;
  bool all_assumed_invariant = true;
  for(const auto &argument : arguments)
  {
    if(!value_invariant(loop, call, argument, call, all_assumed))
      all_assumed_invariant = false;
  }

  struct candidatet
  {
    std::size_t argument;
    perf_evidencet evidence;
    std::set<std::string> assumed;
  };
  std::optional<candidatet> best;
  std::string first_reason;
  bool any_large = false;
  std::optional<interferencet> bmc_candidate;
  std::optional<std::size_t> bmc_argument;

  for(const auto &traversed : traversal->arguments)
  {
    if(traversed.pointer >= arguments.size())
      continue;
    const exprt &pointer = arguments[traversed.pointer];
    std::optional<exprt> length;
    if(traversed.length.has_value() && *traversed.length < arguments.size())
      length = arguments[*traversed.length];
    if(small_object(call, pointer, length).value_or(false))
      continue;
    any_large = true;

    auto check = [&](interferencet &why)
    {
      bool ok = value_invariant(loop, call, pointer, call, why);
      if(ok && length.has_value())
        ok = value_invariant(loop, call, *length, call, why);
      if(ok)
      {
        object_interference(loop, call, pointer, call, why);
        ok = !why.found;
      }
      return ok;
    };

    interferencet strict;
    if(check(strict))
    {
      best = candidatet{traversed.pointer, perf_evidencet::PROVEN, {}};
      break;
    }
    if(first_reason.empty())
      first_reason = strict.reason;

    interferencet assumed;
    assumed.ignore_unknown_calls = true;
    if(check(assumed))
    {
      if(!best.has_value())
      {
        best = candidatet{
          traversed.pointer, perf_evidencet::ASSUMED, assumed.assumed_callees};
      }
      continue;
    }
    if(
      strict.direct_writes_only && !traversed.length.has_value() &&
      !bmc_candidate.has_value())
    {
      bmc_candidate = strict;
      bmc_argument = traversed.pointer;
    }
  }

  if(!any_large)
  {
    drop("the traversed objects have a small constant size");
    return;
  }

  if(traversal->comparison)
  {
    // A comparison stops at the first difference: it is only redundant if
    // its result is invariant.
    if(!all_assumed_invariant)
    {
      drop("comparison with an argument that varies: " + all_assumed.reason);
      return;
    }
    if(best.has_value() && !all_invariant)
      best->evidence = perf_evidencet::ASSUMED;
  }

  if(!best.has_value() && bmc_candidate.has_value() && all_assumed_invariant)
  {
    // The only obstacles are writes into the traversed object itself. Check
    // whether they change the result of the call.
    // Keep the check cheap: innermost loops of moderate size only.
    bool eligible = !options.get_bool_option("perf-no-bmc") &&
                    call->call_lhs().is_not_nil() && loop.unhandled.empty() &&
                    loop.loop->size() <= max_bmc_loop_instructions;
    for(const auto &other : natural_loops.loop_map)
      eligible &= other.first == loop.header || !loop.contains(other.first);
    const exprt &pointer = skip_typecast(arguments[*bmc_argument]);
    eligible &= pointer.id() == ID_symbol;
    for(const auto &t : loop.calls)
    {
      if(t == call)
        continue;
      const perf_effectst effects =
        context.call_effects(callee_name(t->call_function()));
      eligible &= !effects.unknown && effects.written_arguments.empty() &&
                  !effects.written_arguments_from.has_value();
    }
    if(!eligible)
    {
      drop(first_reason);
      return;
    }
    perf_same_result_queryt query{
      context.function_id,
      loop.header,
      {loop.loop->begin(), loop.loop->end()},
      call,
      to_symbol_expr(pointer),
      bmc_object_size,
      bmc_object_size + 2};
    std::string detail;
    const auto start = std::chrono::steady_clock::now();
    const perf_bmc_resultt outcome =
      perf_check_same_result(goto_model, query, message_handler, detail);
    bmc_seconds +=
      std::chrono::duration<double>(std::chrono::steady_clock::now() - start)
        .count();
    ++bmc_checks;
    if(outcome == perf_bmc_resultt::FAILS)
    {
      drop(first_reason + "; bounded check: " + detail);
      return;
    }
    best = candidatet{
      *bmc_argument,
      outcome == perf_bmc_resultt::HOLDS ? perf_evidencet::BOUNDED
                                         : perf_evidencet::UNKNOWN,
      {}};
    record.notes.push_back(
      "the loop writes to the traversed object: " + first_reason);
    record.notes.push_back(
      "bounded check (result equal in two consecutive iterations from an "
      "arbitrary loop state, objects of up to " +
      std::to_string(bmc_object_size - 1) + " elements): " + detail);
  }

  if(!best.has_value())
  {
    drop(first_reason);
    return;
  }

  const exprt &pointer = arguments[best->argument];
  record.evidence = best->evidence;
  for(const auto &callee_name : best->assumed)
  {
    record.notes.push_back(
      "assumes that `" + callee_name + "` does not modify the object `" +
      context.to_string(pointer) + "` points to");
  }
  record.size_expression =
    "per iteration: O(size of the object `" + context.to_string(pointer) +
    "` points to); iterations: " + iterations(loop, call, record.operation);
  record.compiler_may_hoist = all_invariant && compiler_may_hoist(loop);
  if(traversal->list)
  {
    record.fix = all_invariant
                   ? "compute `" + record.operation + "` once before the loop"
                   : "keep the list in a structure with "
                     "constant-time access, or cache what the "
                     "loop looks up";
  }
  else if(all_assumed_invariant)
  {
    record.fix = "hoist `" + record.operation +
                 "` out of the loop: its result does not change between "
                 "iterations";
  }
  else
  {
    record.fix =
      "precompute a lookup structure (e.g. a table or index) for "
      "the object `" +
      context.to_string(pointer) +
      "` points to, instead of scanning it in every iteration";
  }
  findings.push_back(record);
}

/// \return true if \p expr multiplies a variable by a small constant
///   factor (not an element size) or shifts it left, as capacity doubling
///   does
static bool scales_variable(const exprt &expr)
{
  if(expr.id() == ID_mult || expr.id() == ID_shl)
  {
    bool has_variable = false;
    bool has_factor = expr.id() == ID_shl;
    for(const auto &op : expr.operands())
    {
      const exprt &o = skip_typecast(op);
      if(o.is_constant())
      {
        const auto value = numeric_cast<mp_integer>(o);
        has_factor |= value.has_value() && *value >= 2 && *value <= 4 &&
                      o.find(ID_C_c_sizeof_type).is_nil();
      }
      else if(!find_symbols(o).empty())
        has_variable = true;
    }
    if(has_variable && has_factor)
      return true;
  }
  for(const auto &op : expr.operands())
  {
    if(scales_variable(op))
      return true;
  }
  return false;
}

void perf_detectort::detect_f4_realloc(
  const loop_contextt &loop,
  goto_programt::const_targett call,
  const perf_accumulatort &accumulator)
{
  const auto &arguments = call->call_arguments();
  perf_findingt record = make_record("F4", loop, call);
  auto drop = [this, &record](const std::string &reason)
  {
    record.reason = reason;
    dropped.push_back(record);
  };
  if(accumulator.target >= arguments.size())
    return;
  for(const auto index : accumulator.size_arguments)
  {
    if(index >= arguments.size())
      return;
  }
  const exprt &pointer = arguments[accumulator.target];
  if(!assigned_only_from(loop, pointer, call))
  {
    drop("the reallocated block is not carried to the next iteration");
    return;
  }
  interferencet why;
  if(!lvalue_invariant(loop, call, pointer, why))
  {
    drop(
      "the reallocated pointer is stored in a different place in each "
      "iteration: " +
      why.reason);
    return;
  }

  // Expand variables that the loop assigns from other expressions (e.g. a
  // `new_size = len + n + 1` before the call).
  std::map<irep_idt, std::vector<exprt>> definitions;
  for(const auto &t : *loop.loop)
  {
    if(t->is_assign() && t->assign_lhs().id() == ID_symbol)
    {
      definitions[to_symbol_expr(t->assign_lhs()).identifier()].push_back(
        t->assign_rhs());
    }
    else if(t->is_function_call() && t->call_lhs().id() == ID_symbol)
    {
      definitions[to_symbol_expr(t->call_lhs()).identifier()].push_back(
        side_effect_expr_function_callt{
          t->call_function(), t->call_arguments(), t->call_lhs().type(), {}});
    }
  }

  // Classify the variables of the size expression by how the loop assigns
  // them:
  // - arithmetic: only `v = v + e` with e not mentioning v;
  // - geometric: `v = v * k`, `v = v + v / 2`, or a capacity computed as a
  //   multiple of another variable;
  // - content: `v = strlen(p)` for the reallocated pointer p;
  // - other assignments (per-iteration amounts, resets) are neutral, and
  //   variables computed from others are looked through.
  const exprt &pointer_value = skip_typecast(pointer);
  std::vector<std::string> growing;
  bool geometric = false;
  std::set<irep_idt> visited;

  std::function<void(const exprt &, std::size_t)> classify =
    [&](const exprt &expr, std::size_t depth)
  {
    for(const auto &id : find_symbol_identifiers(expr))
    {
      const auto definition = definitions.find(id);
      if(definition == definitions.end() || !visited.insert(id).second)
        continue;
      bool self_increment = true;
      bool content = false;
      bool other = false;
      std::string increment;
      for(const auto &rhs_full : definition->second)
      {
        const exprt &rhs = skip_typecast(rhs_full);
        if(rhs.id() == ID_side_effect)
        {
          const auto &call_expr = to_side_effect_expr_function_call(rhs);
          const perf_traversalt *traversal =
            perf_library_traversal(callee_name(call_expr.function()));
          self_increment = false;
          if(
            traversal != nullptr && !traversal->comparison &&
            !traversal->list && !call_expr.arguments().empty() &&
            skip_typecast(call_expr.arguments().front()) == pointer_value)
          {
            content = true;
          }
          else
            other = true;
          continue;
        }
        if(!has_symbol_expr(rhs, id, false))
        {
          self_increment = false;
          other = true;
          if(scales_variable(rhs))
            geometric = true;
          else if(depth < 3)
            classify(rhs, depth + 1);
          continue;
        }
        if(rhs.id() == ID_plus && rhs.operands().size() == 2)
        {
          const exprt &a = skip_typecast(to_plus_expr(rhs).op0());
          const exprt &b = skip_typecast(to_plus_expr(rhs).op1());
          const exprt *amount = nullptr;
          if(a.id() == ID_symbol && to_symbol_expr(a).identifier() == id)
            amount = &b;
          else if(b.id() == ID_symbol && to_symbol_expr(b).identifier() == id)
            amount = &a;
          if(amount != nullptr && !has_symbol_expr(*amount, id, false))
          {
            increment = context.to_string(*amount);
            continue;
          }
        }
        self_increment = false;
        if(rhs.id() == ID_minus)
          other = true;
        else
          geometric = true;
      }
      const std::string name = id2string(context.ns.lookup(id).base_name);
      if(self_increment && !increment.empty())
        growing.push_back("`" + name + "` grows by " + increment);
      else if(content && !other)
        growing.push_back("`" + name + "` is the length of the block");
    }
  };

  exprt size = arguments[accumulator.size_arguments.front()];
  for(std::size_t i = 1; i < accumulator.size_arguments.size(); ++i)
    size = mult_exprt{size, arguments[accumulator.size_arguments[i]]};
  classify(size, 0);

  if(geometric)
  {
    drop("the size grows geometrically");
    return;
  }
  if(growing.empty())
  {
    drop("the size does not grow by a recognised amount in the loop");
    return;
  }
  std::string what;
  for(const auto &g : growing)
    what += (what.empty() ? "" : ", ") + g;
  record.size_expression = "new size `" + context.to_string(size) +
                           "`: " + what +
                           "; each reallocation may copy the whole block, "
                           "O(n^2) bytes copied for n bytes appended";
  record.fix =
    "grow the capacity geometrically (e.g. double it) and keep the "
    "used size separately";
  findings.push_back(record);
}

void perf_detectort::detect_f4_appender(
  const loop_contextt &loop,
  goto_programt::const_targett call)
{
  // A function with a body that walks a list argument (or scans a string
  // argument) and writes through it, called on the same object in every
  // iteration: e.g. `list = append(list, x)` where append walks to the end.
  const irep_idt callee = callee_name(call->call_function());
  const function_summaryt *summary = context.body_summary(callee);
  if(
    summary == nullptr || summary->traversal.arguments.empty() ||
    perf_library_effects(callee).has_value())
  {
    return;
  }
  const auto &arguments = call->call_arguments();
  for(const auto &traversed : summary->traversal.arguments)
  {
    if(
      traversed.pointer >= arguments.size() ||
      !summary->effects.writes_argument(traversed.pointer))
    {
      continue;
    }
    const exprt &target = arguments[traversed.pointer];
    const bool list = summary->traversal.list && traversed.list;
    if(small_object(call, target, {}).value_or(false))
      continue;
    interferencet why;
    // `p = f(p, ...)` accumulates only if f returns the start of the object,
    // not a pointer to its end (as in `end = stpcpy(end, x)`).
    const bool rebound = summary->returns_argument == traversed.pointer &&
                         assigned_only_from(loop, target, call) &&
                         lvalue_invariant(loop, call, target, why);
    // Either the result is assigned back (`list = append(list, x)`), or the
    // callee walks a list argument and writes through it, and only through
    // it. (Scanning an array argument and writing through it, called with
    // the same array in each iteration, is often a store at an offset.)
    const bool known_writer =
      !summary->effects.unknown &&
      summary->effects.written_arguments.count(traversed.pointer) != 0;
    const bool invariant = !rebound && known_writer && list &&
                           value_invariant(loop, call, target, call, why);
    if(!rebound && !invariant)
      continue;
    perf_findingt record = make_record("F4", loop, call);
    record.notes.push_back(
      "`" + id2string(callee) + "` traverses its argument " +
      std::to_string(traversed.pointer + 1) +
      (summary->effects.unknown ? " and may write anything"
                                : " and writes through it") +
      " (inferred from its body)");
    if(summary->effects.unknown)
      record.evidence = perf_evidencet::ASSUMED;
    const std::string target_text = context.to_string(target);
    if(list)
    {
      record.size_expression = "each call walks the list `" + target_text +
                               "` that the loop extends: O(n^2) steps for n "
                               "elements";
      record.fix = "keep a pointer to the tail and append there";
    }
    else
    {
      record.size_expression = "each call scans `" + target_text +
                               "`, which the loop extends: O(n^2) for n "
                               "appended";
      record.fix =
        "keep the end (or length) of the accumulated object and "
        "append there";
    }
    findings.push_back(record);
    return;
  }
}

void perf_detectort::detect_f4(
  const loop_contextt &loop,
  goto_programt::const_targett call)
{
  const irep_idt callee = callee_name(call->call_function());
  const auto &arguments = call->call_arguments();

  // `strcpy(buf + strlen(buf), x)` and similar: the end of the buffer is
  // recomputed for every append.
  if(
    !arguments.empty() && arguments[0].type().id() == ID_pointer &&
    (perf_library_string_overwrite(callee) ||
     perf_library_accumulator(callee) != nullptr))
  {
    const exprt &destination = skip_typecast(arguments[0]);
    if(destination.id() == ID_plus && destination.operands().size() == 2)
    {
      const exprt &base = skip_typecast(to_plus_expr(destination).op0());
      const exprt &offset = skip_typecast(to_plus_expr(destination).op1());
      for(const auto &t : loop.calls)
      {
        const perf_traversalt *traversal =
          perf_library_traversal(callee_name(t->call_function()));
        if(
          traversal == nullptr || traversal->comparison ||
          traversal->arguments.size() != 1 || t->call_lhs() != offset ||
          t->call_arguments().empty() ||
          skip_typecast(t->call_arguments()[0]) != base)
        {
          continue;
        }
        perf_findingt record = make_record("F4", loop, call);
        interferencet why;
        if(!value_invariant(loop, call, base, call, why))
        {
          record.reason = "the buffer varies: " + why.reason;
          dropped.push_back(record);
          return;
        }
        record.size_expression =
          "each append first scans `" + context.to_string(base) +
          "` to its end: O(n^2) characters read for n appended";
        record.fix =
          "keep a pointer to (or the length of) the end of the "
          "string instead of calling `" +
          id2string(callee_name(t->call_function())) + "` before each append";
        record.notes.push_back(
          "end computed by `" + call_text(t) + "`" + line_of(*t));
        findings.push_back(record);
        return;
      }
    }
  }

  // `sprintf(buf, "%s...", buf, ...)`.
  if(const perf_formattert *formatter = perf_library_formatter(callee))
  {
    if(formatter->format + 1 < arguments.size())
    {
      const auto format = string_literal(arguments[formatter->format]);
      const exprt &destination =
        skip_typecast(arguments[formatter->destination]);
      if(
        format.has_value() && format->compare(0, 2, "%s") == 0 &&
        skip_typecast(arguments[formatter->format + 1]) == destination)
      {
        perf_findingt record = make_record("F4", loop, call);
        interferencet why;
        if(!value_invariant(loop, call, destination, call, why))
        {
          record.reason = "the buffer varies: " + why.reason;
          dropped.push_back(record);
          return;
        }
        record.size_expression =
          "each call copies all of `" + context.to_string(destination) +
          "` onto itself: O(n^2) characters copied for n appended";
        record.fix =
          "keep the current length and print at the end of the "
          "buffer (the return value of " +
          id2string(callee) +
          " is the length written); copying a buffer onto itself "
          "is also undefined behaviour";
        findings.push_back(record);
      }
    }
    return;
  }

  const perf_accumulatort *accumulator = perf_library_accumulator(callee);
  if(accumulator == nullptr)
  {
    detect_f4_appender(loop, call);
    return;
  }
  if(accumulator->kind == perf_accumulationt::REALLOC)
  {
    detect_f4_realloc(loop, call, *accumulator);
    return;
  }
  if(accumulator->target >= arguments.size())
    return;

  const exprt &target = arguments[accumulator->target];
  perf_findingt record = make_record("F4", loop, call);
  auto drop = [this, &record](const std::string &reason)
  {
    record.reason = reason;
    dropped.push_back(record);
  };

  interferencet strict;
  const bool rebound = assigned_only_from(loop, target, call);
  if(accumulator->kind == perf_accumulationt::STRING_CONCAT_NEW && !rebound)
  {
    drop("the result is not accumulated in the first argument");
    return;
  }
  if(
    rebound ? !lvalue_invariant(loop, call, target, strict)
            : !value_invariant(loop, call, target, call, strict))
  {
    drop("the target varies across iterations: " + strict.reason);
    return;
  }

  // Is the buffer reset (overwritten from its start) in the loop?
  const exprt &base = skip_typecast(target);
  for(const auto &t : loop.memory_writes)
  {
    const exprt &lhs = t->is_assign() ? t->assign_lhs() : t->call_lhs();
    bool resets = false;
    if(lhs.id() == ID_dereference)
    {
      const exprt &p = skip_typecast(to_dereference_expr(lhs).pointer());
      resets = p == base;
      if(p.id() == ID_plus && p.operands().size() == 2)
      {
        const auto offset =
          numeric_cast<mp_integer>(skip_typecast(to_plus_expr(p).op1()));
        resets = offset.has_value() && *offset == 0 &&
                 skip_typecast(to_plus_expr(p).op0()) == base;
      }
    }
    else if(lhs.id() == ID_index && base.id() == ID_address_of)
    {
      const auto index = numeric_cast<mp_integer>(to_index_expr(lhs).index());
      resets = index.has_value() && *index == 0 &&
               to_address_of_expr(base).object().id() == ID_index &&
               to_index_expr(to_address_of_expr(base).object()).array() ==
                 to_index_expr(lhs).array();
    }
    if(resets)
    {
      drop("the buffer is reset in the loop" + line_of(*t));
      return;
    }
  }
  // A local variable that only holds what the accumulating calls return,
  // and whose value is never stored or passed to a call with unknown effects:
  // other code cannot reach the buffer.
  std::optional<irep_idt> private_target;
  if(
    rebound && base.id() == ID_symbol &&
    !context.is_global(to_symbol_expr(base).identifier()) &&
    !context.is_dirty(to_symbol_expr(base).identifier()) &&
    escaped_values.count(to_symbol_expr(base).identifier()) == 0)
  {
    private_target = to_symbol_expr(base).identifier();
  }
  std::set<std::string> assumed;
  for(const auto &t : loop.calls)
  {
    if(t == call)
      continue;
    const irep_idt name = callee_name(t->call_function());
    const auto &args = t->call_arguments();
    if(
      perf_library_string_overwrite(name) && !args.empty() &&
      args[0].type().id() == ID_pointer &&
      skip_typecast(args[0]).id() != ID_plus &&
      context.may_alias(t, args[0], target))
    {
      drop(
        "the buffer may be reset in the loop by `" + id2string(name) + "`" +
        line_of(*t));
      return;
    }
    if(
      (name == "free" || name == "g_free" || name == "xmlFree") &&
      !args.empty() && skip_typecast(args[0]) == base)
    {
      drop("the buffer is freed in the loop" + line_of(*t));
      return;
    }
    const perf_effectst effects = context.call_effects(name);
    if(effects.unknown)
    {
      for(const auto &argument : args)
      {
        if(
          argument.type().id() == ID_pointer &&
          (private_target.has_value()
             ? has_symbol_expr(argument, *private_target, false)
             : context.may_alias(t, argument, target)))
        {
          assumed.insert(name.empty() ? "<function pointer>" : id2string(name));
        }
      }
    }
  }
  if(!assumed.empty())
  {
    record.evidence = perf_evidencet::ASSUMED;
    for(const auto &name : assumed)
    {
      record.notes.push_back(
        "assumes that `" + name + "` does not reset the buffer");
    }
  }

  const std::string target_text = context.to_string(target);
  switch(accumulator->kind)
  {
  case perf_accumulationt::STRING_APPEND:
    record.size_expression = "each call scans `" + target_text +
                             "` to its end: O(n^2) characters read for n "
                             "appended";
    record.fix =
      "keep a pointer to (or the length of) the end of the string "
      "and append there";
    break;
  case perf_accumulationt::STRING_CONCAT_NEW:
    record.size_expression = "each call copies all of `" + target_text +
                             "` into a new string: O(n^2) characters copied "
                             "for n appended";
    record.fix =
      "append into a growing buffer (e.g. a GString or a buffer "
      "with a length and geometric growth)";
    break;
  case perf_accumulationt::LIST_APPEND:
    record.size_expression = "each call walks the list `" + target_text +
                             "` to its end: O(n^2) steps for n elements";
    record.fix =
      "keep a pointer to the tail, or prepend and reverse once "
      "after the loop";
    break;
  case perf_accumulationt::REALLOC:
    UNREACHABLE;
  }
  findings.push_back(record);
}

void perf_detectort::detect_f1(const loop_contextt &loop)
{
  // Result flags: variables live after the loop that the loop only assigns
  // constants to, and does not read.
  std::map<irep_idt, exprt> flags;
  std::map<irep_idt, goto_programt::const_targett> flag_sites;
  std::optional<std::string> side_effect;
  std::set<irep_idt> inconsistent;

  for(const auto &t : *loop.loop)
  {
    if(t->is_assign())
    {
      const exprt &lhs = t->assign_lhs();
      if(lhs.id() != ID_symbol)
      {
        if(!side_effect.has_value())
          side_effect =
            "writes memory: `" + context.to_string(lhs) + "`" + line_of(*t);
        continue;
      }
      const irep_idt &identifier = to_symbol_expr(lhs).identifier();
      if(!live_after(loop, identifier))
        continue;
      const exprt &rhs = skip_typecast(t->assign_rhs());
      if(rhs.is_constant())
      {
        const auto existing = flags.find(identifier);
        if(existing == flags.end())
        {
          flags.emplace(identifier, rhs);
          flag_sites.emplace(identifier, t);
        }
        else if(existing->second != rhs)
          inconsistent.insert(identifier);
      }
      else if(!side_effect.has_value())
      {
        side_effect = "assigns a non-constant value to `" +
                      context.to_string(lhs) +
                      "`, which is used after the "
                      "loop" +
                      line_of(*t);
      }
    }
    else if(t->is_function_call())
    {
      const irep_idt callee = callee_name(t->call_function());
      if(!context.call_effects(callee).is_pure())
      {
        if(!side_effect.has_value())
        {
          side_effect = "calls " +
                        (callee.empty() ? std::string{"a function pointer"}
                                        : "`" + id2string(callee) + "`") +
                        line_of(*t) + ", which may have side effects";
        }
        continue;
      }
      const exprt &lhs = t->call_lhs();
      if(lhs.is_nil())
        continue;
      if(
        lhs.id() != ID_symbol ||
        live_after(loop, to_symbol_expr(lhs).identifier()))
      {
        if(!side_effect.has_value())
          side_effect = "the result of `" + call_text(t) +
                        "` is used after "
                        "the loop";
      }
    }
    else if(
      t->is_other() || t->is_start_thread() || t->is_throw() || t->is_catch() ||
      t->is_atomic_begin())
    {
      if(!side_effect.has_value())
        side_effect =
          "contains an instruction with possible side effects" + line_of(*t);
    }
  }

  // A loop that can also be left through another exit (a `return`, a `goto`
  // past the code after the loop) would behave differently after a `break`.
  std::set<goto_programt::const_targett, goto_programt::target_less_than> exits;
  for(const auto &t : *loop.loop)
  {
    for(const auto &successor : context.goto_function.body.get_successors(t))
    {
      if(!loop.contains(successor))
        exits.insert(successor);
    }
    if(t->is_set_return_value() && !side_effect.has_value())
      side_effect = "returns from the function inside the loop" + line_of(*t);
  }
  if(exits.size() > 1 && !side_effect.has_value())
    side_effect = "the loop has more than one exit";

  // Flags that are read in the loop (e.g. in its condition) already change
  // the loop's behaviour; inconsistent flags are not monotone.
  for(auto it = flags.begin(); it != flags.end();)
  {
    bool read =
      inconsistent.count(it->first) != 0 || context.is_dirty(it->first);
    for(const auto &t : *loop.loop)
      read |= reads(*t, it->first);
    if(read)
    {
      flag_sites.erase(it->first);
      it = flags.erase(it);
    }
    else
      ++it;
  }
  if(flags.empty())
    return;

  // Is there an iteration after the flags are set? (No `break` yet.)
  bool continues = false;
  for(const auto &site : flag_sites)
    continues |= continues_iterating(loop, site.second);
  if(!continues)
    return;

  const auto site = flag_sites.begin()->second;
  perf_findingt record = make_record("F1", loop, site);
  std::string assignments;
  std::string condition;
  for(const auto &flag : flags)
  {
    const symbol_exprt symbol = context.ns.lookup(flag.first).symbol_expr();
    assignments += (assignments.empty() ? "`" : ", `") +
                   context.to_string(symbol) + " = " +
                   context.to_string(flag.second) + "`";
    condition += (condition.empty() ? "" : " && ") + context.to_string(symbol) +
                 " == " + context.to_string(flag.second);
  }
  record.operation = assignments;
  if(side_effect.has_value())
  {
    record.reason = *side_effect;
    dropped.push_back(record);
    return;
  }
  record.size_expression =
    "the iterations after " + assignments +
    " have no effect; iterations: " + iterations(loop, {}, "");
  record.fix = flags.size() == 1
                 ? "add `break;` after " + assignments
                 : "add `if(" + condition + ") break;` after the assignments";
  findings.push_back(record);
}

void perf_detectort::operator()()
{
  natural_loops(context.goto_function.body);
  if(natural_loops.loop_map.empty())
    return;
  compute_escaped();

  for(const auto &loop : natural_loops.loop_map)
  {
    for(const auto &t : loop.second)
    {
      auto entry = innermost.find(t);
      if(
        entry == innermost.end() ||
        natural_loops.loop_map.at(entry->second).size() > loop.second.size())
      {
        innermost[t] = loop.first;
      }
    }
  }

  for(const auto &loop_entry : natural_loops.loop_map)
  {
    // `do { ... } while(0)`, as used in macros, has a back edge that is
    // never taken.
    bool iterates = false;
    for(const auto &t : loop_entry.second)
    {
      if(
        t->is_goto() && t->get_target() == loop_entry.first &&
        !simplify_expr(t->condition(), context.ns).is_false())
      {
        iterates = true;
      }
    }
    if(!iterates)
      continue;
    ++loops;
    const loop_contextt loop =
      make_loop_context(loop_entry.first, loop_entry.second);
    const std::size_t first_finding = findings.size();
    for(const auto &call : loop.calls)
    {
      if(innermost.at(call) != loop.header)
        continue;
      detect_f2(loop, call);
      detect_f4(loop, call);
    }
    detect_f1(loop);

    // A loop with a small constant number of iterations saves only a
    // constant amount of work.
    const auto trip_count = constant_trip_count(loop);
    if(
      trip_count.has_value() && *trip_count <= small_trip_count &&
      findings.size() > first_finding)
    {
      for(auto it = findings.begin() + first_finding; it != findings.end();
          ++it)
      {
        it->reason =
          "the loop runs at most " + integer2string(*trip_count) + " times";
        dropped.push_back(*it);
      }
      findings.resize(first_finding);
    }
  }
}

static json_objectt json_location(const source_locationt &location)
{
  json_objectt result;
  if(!location.get_file().empty())
    result["file"] = json_stringt{location.get_file()};
  if(!location.get_line().empty())
    result["line"] = json_numbert{id2string(location.get_line())};
  if(!location.get_working_directory().empty())
    result["workingDirectory"] = json_stringt{location.get_working_directory()};
  return result;
}

static json_objectt json_record(const perf_findingt &record, bool is_dropped)
{
  json_objectt result;
  result["class"] = json_stringt{record.finding_class};
  result["function"] = json_stringt{record.function};
  result["loop"] = json_location(record.loop_location);
  result["site"] = json_location(record.site_location);
  if(!record.callee.empty())
    result["callee"] = json_stringt{record.callee};
  if(!record.operation.empty())
    result["operation"] = json_stringt{record.operation};
  if(is_dropped)
    result["reason"] = json_stringt{record.reason};
  else
  {
    result["size"] = json_stringt{record.size_expression};
    result["fix"] = json_stringt{record.fix};
    result["evidence"] = json_stringt{as_string(record.evidence)};
    result["compilerMayHoist"] = jsont::json_boolean(record.compiler_may_hoist);
  }
  if(!record.notes.empty())
  {
    json_arrayt notes;
    for(const auto &note : record.notes)
      notes.push_back(json_stringt{note});
    result["notes"] = std::move(notes);
  }
  return result;
}

static std::string text_location(const source_locationt &location)
{
  std::string result = id2string(location.get_file());
  if(!location.get_line().empty())
    result += ":" + id2string(location.get_line());
  return result.empty() ? "<unknown>" : result;
}

static const char *class_description(const std::string &finding_class)
{
  if(finding_class == "F1")
    return "Resultless iterations: the loop continues after its result is "
           "fixed";
  if(finding_class == "F2")
    return "Redundant traversal: the loop traverses an object it does not "
           "modify in every iteration";
  return "Quadratic accumulation: each append costs time linear in the size "
         "accumulated so far";
}

static jsont sarif_report(const std::vector<perf_findingt> &findings)
{
  json_arrayt rules;
  for(const char *id : {"F1", "F2", "F4"})
  {
    json_objectt rule;
    rule["id"] = json_stringt{id};
    json_objectt description;
    description["text"] = json_stringt{class_description(id)};
    rule["shortDescription"] = std::move(description);
    rules.push_back(std::move(rule));
  }

  auto physical = [](const source_locationt &location)
  {
    json_objectt artifact;
    artifact["uri"] = json_stringt{location.get_file()};
    json_objectt region;
    if(!location.get_line().empty())
      region["startLine"] = json_numbert{id2string(location.get_line())};
    json_objectt result;
    result["artifactLocation"] = std::move(artifact);
    result["region"] = std::move(region);
    return result;
  };

  json_arrayt results;
  for(const auto &finding : findings)
  {
    json_objectt result;
    result["ruleId"] = json_stringt{finding.finding_class};
    result["level"] = json_stringt{"warning"};
    json_objectt message;
    message["text"] = json_stringt{
      (finding.operation.empty() ? std::string{} : finding.operation + ": ") +
      finding.size_expression + ". Fix: " + finding.fix};
    result["message"] = std::move(message);

    json_objectt location;
    location["physicalLocation"] = physical(finding.site_location);
    json_objectt logical;
    logical["fullyQualifiedName"] = json_stringt{finding.function};
    json_arrayt logical_locations;
    logical_locations.push_back(std::move(logical));
    location["logicalLocations"] = std::move(logical_locations);
    json_arrayt locations;
    locations.push_back(std::move(location));
    result["locations"] = std::move(locations);

    json_objectt loop;
    loop["physicalLocation"] = physical(finding.loop_location);
    json_objectt loop_message;
    loop_message["text"] = json_stringt{"loop"};
    loop["message"] = std::move(loop_message);
    json_arrayt related;
    related.push_back(std::move(loop));
    result["relatedLocations"] = std::move(related);

    json_objectt properties;
    properties["evidence"] = json_stringt{as_string(finding.evidence)};
    properties["compilerMayHoist"] =
      jsont::json_boolean(finding.compiler_may_hoist);
    if(!finding.notes.empty())
    {
      json_arrayt notes;
      for(const auto &note : finding.notes)
        notes.push_back(json_stringt{note});
      properties["notes"] = std::move(notes);
    }
    result["properties"] = std::move(properties);
    results.push_back(std::move(result));
  }

  json_objectt driver;
  driver["name"] = json_stringt{"goto-analyzer --perf-findings"};
  driver["rules"] = std::move(rules);
  json_objectt tool;
  tool["driver"] = std::move(driver);
  json_objectt run;
  run["tool"] = std::move(tool);
  run["results"] = std::move(results);
  json_arrayt runs;
  runs.push_back(std::move(run));

  json_objectt report;
  report["version"] = json_stringt{"2.1.0"};
  report["$schema"] =
    json_stringt{"https://json.schemastore.org/sarif-2.1.0.json"};
  report["runs"] = std::move(runs);
  return std::move(report);
}

int perf_findings(
  const goto_modelt &goto_model,
  const optionst &options,
  message_handlert &message_handler)
{
  messaget log{message_handler};
  const namespacet ns{goto_model.symbol_table};
  const auto start = std::chrono::steady_clock::now();

  const summariest summaries = compute_summaries(goto_model.goto_functions, ns);

  // Globals that are assigned, or whose address is taken, anywhere.
  std::set<irep_idt> modified_globals;
  std::function<void(const exprt &)> address_taken = [&](const exprt &e)
  {
    if(e.id() == ID_address_of)
    {
      const exprt &root = lhs_root(to_address_of_expr(e).object());
      if(root.id() == ID_symbol)
        modified_globals.insert(to_symbol_expr(root).identifier());
    }
    for(const auto &op : e.operands())
      address_taken(op);
  };
  for(const auto &entry : goto_model.goto_functions.function_map)
  {
    // The initialisation of globals does not modify them.
    if(entry.first == INITIALIZE_FUNCTION)
      continue;
    for(const auto &instruction : entry.second.body.instructions)
    {
      const exprt *lhs = instruction.is_assign() ? &instruction.assign_lhs()
                         : instruction.is_function_call()
                           ? &instruction.call_lhs()
                           : nullptr;
      if(lhs != nullptr && lhs_root(*lhs).id() == ID_symbol)
        modified_globals.insert(to_symbol_expr(lhs_root(*lhs)).identifier());
      for(const auto &e : read_expressions(instruction))
        address_taken(e);
    }
  }

  std::vector<perf_findingt> findings;
  std::vector<perf_findingt> dropped;
  std::size_t functions = 0;
  std::size_t loops = 0;
  std::size_t bmc_checks = 0;
  double bmc_seconds = 0;
  std::vector<std::pair<double, irep_idt>> function_seconds;

  std::size_t skipped_functions = 0;
  for(const auto &entry : goto_model.goto_functions.function_map)
  {
    if(!entry.second.body_available())
      continue;
    if(!analysed(entry.second))
    {
      ++skipped_functions;
      log.warning() << "perf-findings: skipping " << entry.first << " ("
                    << entry.second.body.instructions.size() << " instructions)"
                    << messaget::eom;
      continue;
    }
    ++functions;
    const auto function_start = std::chrono::steady_clock::now();
    function_contextt context{entry.first, entry.second, ns, summaries};
    context.modified_globals = &modified_globals;
    perf_detectort detector{
      goto_model, context, options, message_handler, findings, dropped};
    detector();
    loops += detector.loops;
    bmc_checks += detector.bmc_checks;
    bmc_seconds += detector.bmc_seconds;
    function_seconds.emplace_back(
      std::chrono::duration<double>(
        std::chrono::steady_clock::now() - function_start)
        .count(),
      entry.first);
  }
  const double seconds =
    std::chrono::duration<double>(std::chrono::steady_clock::now() - start)
      .count();

  std::map<std::string, std::size_t> finding_counts;
  std::map<std::string, std::size_t> dropped_counts;
  for(const auto &finding : findings)
    ++finding_counts[finding.finding_class + "/" + as_string(finding.evidence)];
  for(const auto &record : dropped)
    ++dropped_counts[record.finding_class];

  log.status() << "perf-findings: " << findings.size() << " findings, "
               << dropped.size() << " dropped candidates, " << functions
               << " functions, " << loops << " loops, " << seconds << " s"
               << messaget::eom;

  if(options.is_set("sarif"))
  {
    const std::string file = options.get_option("sarif");
    if(file == "-")
      std::cout << sarif_report(findings) << '\n';
    else
    {
      std::ofstream out{file};
      if(!out)
      {
        log.error() << "failed to open SARIF output '" << file << "'"
                    << messaget::eom;
        return CPROVER_EXIT_INTERNAL_ERROR;
      }
      out << sarif_report(findings) << '\n';
    }
  }

  if(options.get_bool_option("json"))
  {
    json_objectt report;
    json_arrayt findings_json;
    for(const auto &finding : findings)
      findings_json.push_back(json_record(finding, false));
    json_arrayt dropped_json;
    for(const auto &record : dropped)
      dropped_json.push_back(json_record(record, true));

    std::sort(
      function_seconds.begin(),
      function_seconds.end(),
      [](const auto &a, const auto &b) { return a.first > b.first; });
    json_arrayt slowest;
    for(std::size_t i = 0; i < function_seconds.size() && i < 5; ++i)
    {
      json_objectt f;
      f["function"] = json_stringt{function_seconds[i].second};
      f["seconds"] = json_numbert{std::to_string(function_seconds[i].first)};
      slowest.push_back(std::move(f));
    }
    json_objectt counts;
    for(const auto &c : finding_counts)
      counts[c.first] = json_numbert{std::to_string(c.second)};
    json_objectt dropped_by_class;
    for(const auto &c : dropped_counts)
      dropped_by_class[c.first] = json_numbert{std::to_string(c.second)};

    json_objectt statistics;
    statistics["functions"] = json_numbert{std::to_string(functions)};
    statistics["skippedFunctions"] =
      json_numbert{std::to_string(skipped_functions)};
    statistics["loops"] = json_numbert{std::to_string(loops)};
    statistics["seconds"] = json_numbert{std::to_string(seconds)};
    statistics["bmcChecks"] = json_numbert{std::to_string(bmc_checks)};
    statistics["bmcSeconds"] = json_numbert{std::to_string(bmc_seconds)};
    statistics["findings"] = std::move(counts);
    statistics["dropped"] = std::move(dropped_by_class);
    statistics["slowestFunctions"] = std::move(slowest);

    report["findings"] = std::move(findings_json);
    report["dropped"] = std::move(dropped_json);
    report["statistics"] = std::move(statistics);

    const std::string file = options.get_option("outfile");
    if(file.empty() || file == "-")
      std::cout << report << '\n';
    else
    {
      std::ofstream out{file};
      if(!out)
      {
        log.error() << "failed to open JSON output '" << file << "'"
                    << messaget::eom;
        return CPROVER_EXIT_INTERNAL_ERROR;
      }
      out << report << '\n';
    }
  }
  else if(!options.is_set("sarif"))
  {
    for(const auto &finding : findings)
    {
      std::cout << text_location(finding.site_location) << ": "
                << finding.finding_class << " [" << as_string(finding.evidence)
                << "] in " << finding.function;
      if(!finding.operation.empty())
        std::cout << ": " << finding.operation;
      std::cout << "\n  loop at " << text_location(finding.loop_location)
                << "\n  cost: " << finding.size_expression
                << "\n  fix: " << finding.fix << '\n';
      for(const auto &note : finding.notes)
        std::cout << "  note: " << note << '\n';
      if(finding.compiler_may_hoist)
        std::cout << "  note: an optimising compiler may already do this\n";
    }
    if(options.get_bool_option("perf-show-dropped"))
    {
      for(const auto &record : dropped)
      {
        std::cout << text_location(record.site_location) << ": dropped "
                  << record.finding_class << " candidate in "
                  << record.function;
        if(!record.operation.empty())
          std::cout << ": " << record.operation;
        std::cout << "\n  reason: " << record.reason << '\n';
      }
    }
  }

  return CPROVER_EXIT_SUCCESS;
}
