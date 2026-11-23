/*******************************************************************\

Module: Translation of GOTO functions into integer transition systems

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Translation of GOTO functions into integer transition systems

#include "goto_to_its.h"
#include <goto-programs/goto_inline_class.h>

#include <util/arith_tools.h>
#include <util/bitvector_expr.h>
#include <util/bitvector_types.h>
#include <util/c_types.h>
#include <util/exception_utils.h>
#include <util/find_symbols.h>
#include <util/mathematical_types.h>
#include <util/message.h>
#include <util/namespace.h>
#include <util/pointer_expr.h>
#include <util/simplify_expr.h>
#include <util/std_code.h>
#include <util/std_expr.h>

#include <goto-programs/goto_model.h>

#include <analyses/cfg_dominators.h>
#include <langapi/language_util.h>

#include <algorithm>
#include <sstream>

namespace
{
using targett = goto_programt::const_targett;
/// Orders instructions by their location number, so that the translation
/// does not depend on memory addresses (unlike
/// goto_programt::target_less_than).
struct target_lesst
{
  bool operator()(const targett &a, const targett &b) const
  {
    return a->location_number < b->location_number;
  }
};

/// One case of a translated value: the constraints selecting the case, the
/// side conditions of the arithmetic performed, and the value.
struct value_caset
{
  its_conjunctiont constraints;
  std::vector<its_side_conditiont> side_conditions;
  its_polynomialt value;
};

using value_casest = std::vector<value_caset>;

/// One disjunct of a translated condition.
struct condition_caset
{
  its_conjunctiont constraints;
  std::vector<its_side_conditiont> side_conditions;
};

/// A translated condition: a disjunction of cases, plus the parts that
/// could not be translated and were treated as true.
struct conditiont
{
  std::vector<condition_caset> cases;
  std::vector<its_reasont> dropped;
};

/// The state of the symbolic execution of one path.
struct path_statet
{
  targett pc;
  /// Current value of each variable that was changed on the path, as a
  /// polynomial over the pre-state
  std::map<its_vart, its_polynomialt> values;
  its_conjunctiont guard;
  std::vector<its_side_conditiont> side_conditions;
  std::vector<its_reasont> dropped;
  std::vector<unsigned> path;
  source_locationt source_location;
  /// True only before the first instruction of a path that starts at a
  /// cut point
  bool at_start = false;
  /// The temporary standing for each memory read (through a pointer or
  /// from an array) on the path since the last write that may change it, so
  /// that reading the same location twice yields the same value
  mutable std::map<exprt, its_polynomialt> memory_reads;

  /// Forgets the memory reads that mention \p identifier.
  void forget_reads_of(const irep_idt &identifier) const
  {
    for(auto it = memory_reads.begin(); it != memory_reads.end();)
    {
      if(has_symbol_expr(it->first, identifier, false))
        it = memory_reads.erase(it);
      else
        ++it;
    }
  }
};

/// A transition found by path enumeration.
struct found_transitiont
{
  its_locationt source;
  its_locationt target;
  path_statet state;
};

/// \return a short textual form of \p expr for diagnostics, in the syntax
///   of the language of \p function
std::string
describe(const namespacet &ns, const irep_idt &function, const exprt &expr)
{
  std::string result = from_expr(ns, function, expr);
  if(result.size() > 80)
    result = result.substr(0, 77) + "...";
  return result;
}

/// \return the value of \p expr if it simplifies to an integer constant
std::optional<mp_integer>
constant_value(const exprt &expr, const namespacet &ns)
{
  return numeric_cast<mp_integer>(simplify_expr(expr, ns));
}

/// Thrown internally when an expression produces too many cases.
struct case_limit_exceededt
{
};

class goto_to_its_convertert
{
public:
  goto_to_its_convertert(
    const goto_modelt &goto_model,
    const irep_idt &function,
    const goto_to_its_optionst &options,
    message_handlert &message_handler)
    : goto_model(goto_model),
      ns(goto_model.symbol_table),
      function(function),
      options(options),
      log(message_handler),
      body(get_body(goto_model, function))
  {
  }

  itst operator()();

private:
  const goto_modelt &goto_model;
  const namespacet ns;
  const irep_idt function;
  const goto_to_its_optionst &options;
  messaget log;
  const goto_programt &body;

  itst its;
  /// ITS variable of each tracked GOTO symbol
  std::map<irep_idt, its_vart> tracked;
  /// Tracked variables that a write through a pointer or a call may modify
  std::vector<its_vart> indirectly_modifiable;
  /// Tracked parameters and variables with static lifetime
  std::vector<its_vart> inputs;

  std::map<targett, std::vector<targett>, target_lesst> successors;
  std::map<targett, std::size_t, target_lesst> predecessor_count;
  /// Natural loop body of each loop header
  std::map<targett, std::set<targett, target_lesst>, target_lesst> loops;
  /// The ITS location of each cut point
  std::map<targett, its_locationt, target_lesst> cut_points;
  its_locationt entry_location = 0;
  its_locationt exit_location = 0;

  static const goto_programt &
  get_body(const goto_modelt &goto_model, const irep_idt &function);

  // set-up
  void compute_cfg();
  void check_reducible_and_find_loops();
  void collect_variables();
  bool is_tracked_type(const typet &type) const;
  its_intervalt type_range(const typet &type) const;
  bool is_tracked_symbol(const symbolt &symbol) const;

  // path enumeration
  void add_cut_point(targett t, its_location_infot::kindt kind);
  /// Enumerates the paths from every location; stops at the first location
  /// with more than \p limit paths and returns its instruction.
  std::optional<targett>
  enumerate_all(std::size_t limit, std::vector<found_transitiont> &dest);
  /// Enumerates all paths, adding auxiliary locations as needed.
  std::vector<found_transitiont> enumerate_paths();
  void add_transitions(std::vector<found_transitiont> &found);
  bool enumerate(
    its_locationt source,
    targett start,
    bool start_is_cut_point,
    std::size_t limit,
    std::vector<found_transitiont> &dest);
  void execute(path_statet state, std::vector<path_statet> &dest);
  void execute_assign(
    const exprt &lhs,
    const exprt &rhs,
    path_statet state,
    std::vector<path_statet> &dest);
  void execute_call(path_statet state, std::vector<path_statet> &dest);
  void havoc_indirect(
    path_statet &state,
    its_reasont::kindt kind,
    const std::string &description);
  void branch(
    path_statet state,
    const exprt &condition,
    bool negate,
    targett successor,
    bool is_branch,
    bool taken,
    std::vector<path_statet> &dest);
  /// The instructions reachable from \p start without passing a cut point
  /// that are join points (more than one predecessor), or, if
  /// \p splitting_points is set, that may split a path (conditional jumps,
  /// assumptions and assignments).
  std::set<targett, target_lesst>
  new_cut_points_from(targett start, bool splitting_points) const;

  // expressions
  its_reasont make_reason(
    its_reasont::kindt kind,
    const std::string &description,
    const path_statet &state) const;
  value_casest fresh_value(const typet &type, its_reasont reason);
  its_polynomialt fresh_variable(
    const typet &type,
    its_reasont reason,
    its_conjunctiont &constraints);
  value_casest value(const exprt &expr, const path_statet &state);
  value_casest memory_read(const exprt &expr, const path_statet &state);
  value_casest value_arithmetic(const exprt &expr, const path_statet &state);
  value_casest value_typecast(const exprt &expr, const path_statet &state);
  value_casest value_division(const exprt &expr, const path_statet &state);
  value_casest value_shift(const exprt &expr, const path_statet &state);
  value_casest value_bitand(const exprt &expr, const path_statet &state);
  value_casest value_of_condition(const exprt &expr, const path_statet &state);
  value_casest floor_division(
    const value_casest &dividend,
    const mp_integer &divisor,
    bool remainder,
    bool truncate,
    const typet &type,
    const path_statet &state);
  void check_range(
    value_caset &value_case,
    const typet &type,
    its_side_conditiont::kindt kind,
    const exprt &expr,
    const path_statet &state) const;
  conditiont
  condition(const exprt &expr, bool negate, const path_statet &state);
  conditiont relation(
    const irep_idt &id,
    const exprt &lhs,
    const exprt &rhs,
    bool negate,
    const path_statet &state);
  conditiont
  unknown_condition(const exprt &expr, const path_statet &state) const;
  bool add_constraints(
    its_conjunctiont &dest,
    const its_conjunctiont &constraints,
    const its_conjunctiont &context) const;

  std::function<its_intervalt(its_vart)> ranges() const
  {
    return [this](its_vart v) { return its.range(v); };
  }

  its_polynomialt current_value(its_vart v, const path_statet &state) const
  {
    auto it = state.values.find(v);
    if(it == state.values.end())
      return its_polynomialt::variable(v);
    return it->second;
  }

  void check_cases(std::size_t n) const
  {
    if(n > options.max_cases)
      throw case_limit_exceededt{};
  }
};

const goto_programt &goto_to_its_convertert::get_body(
  const goto_modelt &goto_model,
  const irep_idt &function)
{
  auto it = goto_model.goto_functions.function_map.find(function);
  if(it == goto_model.goto_functions.function_map.end())
    throw invalid_input_exceptiont{
      "function '" + id2string(function) + "' not found"};
  if(!it->second.body_available())
    throw invalid_input_exceptiont{
      "function '" + id2string(function) + "' has no body"};
  return it->second.body;
}

void goto_to_its_convertert::compute_cfg()
{
  for(auto it = body.instructions.begin(); it != body.instructions.end(); ++it)
  {
    PRECONDITION_WITH_DIAGNOSTICS(
      it == body.instructions.begin() ||
        std::prev(it)->location_number < it->location_number,
      "location numbers must be up to date");
    auto list = body.get_successors(it);
    // a jump whose condition is false, as in do { ... } while(0), is not an
    // edge; with it, macros would yield spurious loops
    if(
      it->is_goto() && !it->condition().is_true() &&
      simplify_expr(it->condition(), ns).is_false())
    {
      list.remove(it->get_target());
      if(std::next(it) != body.instructions.end())
      {
        list.remove(std::next(it));
        list.push_back(std::next(it));
      }
    }
    successors[it].assign(list.begin(), list.end());
    predecessor_count.emplace(it, 0);
  }
  for(const auto &entry : successors)
    for(const auto &s : entry.second)
      ++predecessor_count[s];
}

void goto_to_its_convertert::check_reducible_and_find_loops()
{
  cfg_dominatorst dominators;
  dominators(body);

  // iterative depth-first search; an edge to an instruction on the stack is
  // retreating, and the CFG is reducible iff every retreating edge is a back
  // edge (its target dominates its source)
  std::map<targett, int, target_lesst> state; // 1 on stack, 2 finished
  std::vector<std::pair<targett, std::size_t>> stack;
  std::vector<std::pair<targett, targett>> back_edges;
  const targett start = body.instructions.begin();
  stack.emplace_back(start, 0);
  state[start] = 1;
  while(!stack.empty())
  {
    auto &top = stack.back();
    const auto &succ = successors.at(top.first);
    if(top.second == succ.size())
    {
      state[top.first] = 2;
      stack.pop_back();
      continue;
    }
    const targett next = succ[top.second++];
    auto s = state.find(next);
    if(s == state.end())
    {
      state[next] = 1;
      stack.emplace_back(next, 0);
    }
    else if(s->second == 1)
    {
      if(!dominators.dominates(next, top.first))
      {
        throw analysis_exceptiont{
          "irreducible control flow in function '" + id2string(function) +
          "': the jump at " + top.first->source_location().as_string() +
          " enters a loop whose header " + next->source_location().as_string() +
          " does not dominate it"};
      }
      back_edges.emplace_back(top.first, next);
    }
  }

  // predecessors, for the natural loops
  std::map<targett, std::vector<targett>, target_lesst> predecessors;
  for(const auto &entry : successors)
    if(state.count(entry.first) != 0)
      for(const auto &s : entry.second)
        predecessors[s].push_back(entry.first);

  for(const auto &edge : back_edges)
  {
    auto &loop = loops[edge.second];
    loop.insert(edge.second);
    std::vector<targett> worklist;
    if(loop.insert(edge.first).second)
      worklist.push_back(edge.first);
    while(!worklist.empty())
    {
      const targett t = worklist.back();
      worklist.pop_back();
      for(const auto &p : predecessors[t])
        if(loop.insert(p).second)
          worklist.push_back(p);
    }
  }
}

bool goto_to_its_convertert::is_tracked_type(const typet &type) const
{
  const irep_idt &id = type.id();
  if(id == ID_c_bit_field)
  {
    const typet &underlying = to_c_bit_field_type(type).underlying_type();
    return underlying.id() == ID_signedbv || underlying.id() == ID_unsignedbv ||
           underlying.id() == ID_c_bool || underlying.id() == ID_c_enum_tag ||
           underlying.id() == ID_c_enum;
  }
  return id == ID_signedbv || id == ID_unsignedbv || id == ID_c_bool ||
         id == ID_bool || id == ID_c_enum || id == ID_c_enum_tag ||
         id == ID_integer || id == ID_natural;
}

its_intervalt goto_to_its_convertert::type_range(const typet &type) const
{
  const irep_idt &id = type.id();
  if(id == ID_signedbv)
  {
    const auto &bv = to_signedbv_type(type);
    return its_intervalt{bv.smallest(), bv.largest()};
  }
  if(id == ID_unsignedbv)
  {
    const auto &bv = to_unsignedbv_type(type);
    return its_intervalt{bv.smallest(), bv.largest()};
  }
  if(id == ID_c_bool || id == ID_bool)
    return its_intervalt{mp_integer{0}, mp_integer{1}};
  if(id == ID_c_enum)
    return type_range(to_c_enum_type(type).underlying_type());
  if(id == ID_c_enum_tag)
    return type_range(ns.follow_tag(to_c_enum_tag_type(type)));
  if(id == ID_natural)
    return its_intervalt{mp_integer{0}, {}};
  if(id == ID_c_bit_field)
  {
    const auto &bit_field = to_c_bit_field_type(type);
    const std::size_t width = bit_field.get_width();
    const its_intervalt underlying = type_range(bit_field.underlying_type());
    if(underlying.lower.has_value() && *underlying.lower < 0)
      return its_intervalt{-power(2, width - 1), power(2, width - 1) - 1};
    if(bit_field.underlying_type().id() == ID_c_bool)
      return underlying;
    return its_intervalt{mp_integer{0}, power(2, width) - 1};
  }
  return {};
}

bool goto_to_its_convertert::is_tracked_symbol(const symbolt &symbol) const
{
  if(symbol.is_type || symbol.is_macro || !is_tracked_type(symbol.type))
    return false;
  const std::string &name = id2string(symbol.name);
  if(name.rfind(CPROVER_PREFIX, 0) == 0)
    return false;
  return true;
}

/// Adds the root symbol of the object of every address-of in \p expr.
void collect_address_taken(const exprt &expr, std::set<irep_idt> &dest)
{
  expr.visit_pre(
    [&dest](const exprt &e)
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
        dest.insert(to_symbol_expr(*object).get_identifier());
    });
}

/// Calls \p f on every expression of \p instruction.
void visit_instruction(
  const goto_programt::instructiont &instruction,
  const std::function<void(const exprt &)> &f)
{
  if(instruction.has_condition())
    f(instruction.condition());
  if(instruction.is_other())
    f(instruction.get_other());
  else
    instruction.apply(f);
}

void goto_to_its_convertert::collect_variables()
{
  std::set<irep_idt> address_taken;
  for(const auto &f : goto_model.goto_functions.function_map)
    for(const auto &instruction : f.second.body.instructions)
      visit_instruction(
        instruction,
        [&address_taken](const exprt &e)
        { collect_address_taken(e, address_taken); });
  for(const auto &entry : goto_model.symbol_table.symbols)
    collect_address_taken(entry.second.value, address_taken);

  // tracked symbols in order of first occurrence, parameters first
  std::vector<irep_idt> order;
  std::set<irep_idt> seen;
  auto consider = [&](const irep_idt &identifier)
  {
    if(!seen.insert(identifier).second)
      return;
    const symbolt *symbol = nullptr;
    if(ns.lookup(identifier, symbol) || !is_tracked_symbol(*symbol))
      return;
    order.push_back(identifier);
  };
  const auto &goto_function =
    goto_model.goto_functions.function_map.at(function);
  for(const auto &p : goto_function.parameter_identifiers)
    if(!p.empty())
      consider(p);
  for(const auto &instruction : body.instructions)
    visit_instruction(
      instruction,
      [&consider](const exprt &e)
      {
        e.visit_pre(
          [&consider](const exprt &sub)
          {
            if(sub.id() == ID_symbol)
              consider(to_symbol_expr(sub).get_identifier());
          });
      });

  std::set<std::string> used_names;
  auto unique_name = [&used_names](const std::string &base)
  {
    std::string candidate = base;
    for(std::size_t i = 2; !used_names.insert(candidate).second; ++i)
      candidate = base + "_" + std::to_string(i);
    return candidate;
  };

  for(const auto &identifier : order)
  {
    const symbolt &symbol = ns.lookup(identifier);
    its_variable_infot info;
    info.kind = its_variable_infot::kindt::PROGRAM;
    info.name = unique_name(
      id2string(symbol.base_name.empty() ? symbol.name : symbol.base_name));
    info.origin = identifier;
    info.range = type_range(symbol.type);
    const its_vart v = its.add_variable(info);
    tracked.emplace(identifier, v);
    const bool is_input = symbol.is_parameter || symbol.is_static_lifetime;
    if(is_input)
      inputs.push_back(v);
    if(symbol.is_static_lifetime || address_taken.count(identifier) != 0)
      indirectly_modifiable.push_back(v);
  }

  if(options.entry_values)
  {
    for(const auto v : inputs)
    {
      its_variable_infot info = its.variable(v);
      info.kind = its_variable_infot::kindt::ENTRY_VALUE;
      info.name = unique_name(id2string(info.name) + "#entry");
      info.entry_value_of = v;
      its.add_variable(info);
    }
  }
}

its_reasont goto_to_its_convertert::make_reason(
  its_reasont::kindt kind,
  const std::string &description,
  const path_statet &state) const
{
  its_reasont reason;
  reason.kind = kind;
  reason.description = description;
  reason.source_location = state.pc->source_location();
  reason.goto_location_number = state.pc->location_number;
  return reason;
}

its_polynomialt goto_to_its_convertert::fresh_variable(
  const typet &type,
  its_reasont reason,
  its_conjunctiont &constraints)
{
  const its_intervalt range = type_range(type);
  const its_vart v = its.add_temporary(std::move(reason), range);
  const its_polynomialt pv = its_polynomialt::variable(v);
  // as for program variables (itst::add_range_facts), only a lower bound 0
  // and the range of Booleans are made explicit
  if(range.lower && *range.lower == 0)
  {
    constraints.add(its_constraintt::ge(pv, its_polynomialt::constant(0)));
    if(range.upper && *range.upper == 1)
      constraints.add(its_constraintt::le(pv, its_polynomialt::constant(1)));
  }
  return pv;
}

value_casest
goto_to_its_convertert::fresh_value(const typet &type, its_reasont reason)
{
  value_caset result;
  result.value = fresh_variable(type, std::move(reason), result.constraints);
  return {result};
}

bool goto_to_its_convertert::add_constraints(
  its_conjunctiont &dest,
  const its_conjunctiont &constraints,
  const its_conjunctiont &context) const
{
  for(const auto &c : constraints.constraints())
  {
    // detect constraints contradicting the context and the variable ranges
    if(c.kind() == its_constraintt::kindt::EQ)
    {
      const its_intervalt b = context.bounds(c.lhs(), ranges());
      if((b.lower && *b.lower > c.bound()) || (b.upper && *b.upper < c.bound()))
      {
        return false;
      }
    }
    else if(
      !c.is_true() && !c.is_false() && context.implies(c.negate(), ranges()))
      return false;
    if(!dest.add(c))
      return false;
  }
  return true;
}

void goto_to_its_convertert::check_range(
  value_caset &value_case,
  const typet &type,
  its_side_conditiont::kindt kind,
  const exprt &expr,
  const path_statet &state) const
{
  // enumerations and bit-fields are checked against the range of their
  // bit-vector representation
  const typet &bv_type =
    type.id() == ID_c_enum_tag ? ns.follow_tag(to_c_enum_tag_type(type)) : type;
  if(
    bv_type.id() != ID_signedbv && bv_type.id() != ID_unsignedbv &&
    bv_type.id() != ID_c_enum && bv_type.id() != ID_c_bit_field)
  {
    return;
  }
  const its_intervalt range = type_range(bv_type);
  if(!range.lower.has_value() || !range.upper.has_value())
    return;
  const std::size_t width =
    bv_type.id() == ID_c_enum
      ? to_bitvector_type(to_c_enum_type(bv_type).underlying_type()).get_width()
      : to_bitvector_type(bv_type).get_width();
  // earlier side conditions on the path are assumed to hold
  its_conjunctiont context = state.guard;
  context.add(value_case.constraints);
  for(const auto &side : state.side_conditions)
    context.add(side.constraint);
  for(const auto &side : value_case.side_conditions)
    context.add(side.constraint);
  std::vector<its_constraintt> needed;
  needed.push_back(its_constraintt::ge(
    value_case.value, its_polynomialt::constant(*range.lower)));
  needed.push_back(its_constraintt::le(
    value_case.value, its_polynomialt::constant(*range.upper)));
  for(const auto &c : needed)
  {
    if(context.implies(c, ranges()))
      continue;
    its_side_conditiont side{
      kind,
      c,
      state.pc->source_location(),
      describe(ns, function, expr) + " (" +
        (*range.lower < 0 ? "signed" : "unsigned") + " " +
        std::to_string(width) + " bit)",
      state.pc->location_number};
    value_case.side_conditions.push_back(std::move(side));
  }
}

/// Combines two case lists pairwise with \p op on the values.
template <typename opt>
value_casest combine(
  const value_casest &a,
  const value_casest &b,
  std::size_t max_cases,
  opt op)
{
  value_casest result;
  for(const auto &x : a)
    for(const auto &y : b)
    {
      value_caset c = x;
      if(!c.constraints.add(y.constraints))
        continue;
      c.side_conditions.insert(
        c.side_conditions.end(),
        y.side_conditions.begin(),
        y.side_conditions.end());
      c.value = op(x.value, y.value);
      result.push_back(std::move(c));
      if(result.size() > max_cases)
        throw case_limit_exceededt{};
    }
  return result;
}

value_casest
goto_to_its_convertert::value(const exprt &expr, const path_statet &state)
{
  try
  {
    const typet &type = expr.type();
    const irep_idt &id = expr.id();

    if(type.id() == ID_floatbv || type.id() == ID_fixedbv)
      return fresh_value(
        type,
        make_reason(
          its_reasont::kindt::FLOAT, describe(ns, function, expr), state));
    if(!is_tracked_type(type))
    {
      return fresh_value(
        integer_typet{},
        make_reason(
          type.id() == ID_pointer ? its_reasont::kindt::POINTER
                                  : its_reasont::kindt::UNSUPPORTED,
          "value of type " + id2string(type.id()) + ": " +
            describe(ns, function, expr),
          state));
    }

    if(id == ID_constant)
    {
      if(expr.is_true() && type.id() == ID_bool)
        return {value_caset{{}, {}, its_polynomialt::constant(1)}};
      if(expr.is_false() && type.id() == ID_bool)
        return {value_caset{{}, {}, its_polynomialt::constant(0)}};
      const auto v = numeric_cast<mp_integer>(expr);
      if(v.has_value())
        return {value_caset{{}, {}, its_polynomialt::constant(*v)}};
    }
    else if(id == ID_symbol)
    {
      auto it = tracked.find(to_symbol_expr(expr).get_identifier());
      if(it != tracked.end())
        return {value_caset{{}, {}, current_value(it->second, state)}};
      return fresh_value(
        type,
        make_reason(
          its_reasont::kindt::UNSUPPORTED,
          "untracked variable " + describe(ns, function, expr),
          state));
    }
    else if(
      id == ID_plus || id == ID_minus || id == ID_mult || id == ID_unary_minus)
    {
      // pointer differences
      for(const auto &op : expr.operands())
      {
        if(op.type().id() == ID_pointer)
        {
          return fresh_value(
            type,
            make_reason(
              its_reasont::kindt::POINTER,
              describe(ns, function, expr),
              state));
        }
      }
      return value_arithmetic(expr, state);
    }
    else if(id == ID_unary_plus)
      return value(to_unary_plus_expr(expr).op(), state);
    else if(id == ID_typecast)
      return value_typecast(expr, state);
    else if(id == ID_div || id == ID_mod)
      return value_division(expr, state);
    else if(id == ID_shl || id == ID_ashr || id == ID_lshr)
      return value_shift(expr, state);
    else if(id == ID_bitand)
      return value_bitand(expr, state);
    else if(id == ID_if)
    {
      const auto &if_expr = to_if_expr(expr);
      value_casest result;
      for(const bool negate : {false, true})
      {
        const conditiont c = condition(if_expr.cond(), negate, state);
        if(!c.dropped.empty())
          return fresh_value(
            type,
            make_reason(
              c.dropped.front().kind,
              "conditional expression " + describe(ns, function, expr),
              state));
        const value_casest branch_value =
          value(negate ? if_expr.false_case() : if_expr.true_case(), state);
        for(const auto &cc : c.cases)
          for(const auto &vc : branch_value)
          {
            value_caset r = vc;
            if(!r.constraints.add(cc.constraints))
              continue;
            r.side_conditions.insert(
              r.side_conditions.end(),
              cc.side_conditions.begin(),
              cc.side_conditions.end());
            result.push_back(std::move(r));
            check_cases(result.size());
          }
      }
      return result;
    }
    else if(
      id == ID_side_effect &&
      to_side_effect_expr(expr).get_statement() == ID_nondet)
    {
      const irep_idt &origin = expr.get(ID_C_identifier);
      return fresh_value(
        type,
        make_reason(
          its_reasont::kindt::NONDET,
          origin.empty() ? std::string{"nondet value"}
                         : "return value of " + id2string(origin),
          state));
    }
    else if(type.id() == ID_bool || type.id() == ID_c_bool)
    {
      if(
        id == ID_not || id == ID_and || id == ID_or || id == ID_implies ||
        id == ID_equal || id == ID_notequal || id == ID_lt || id == ID_le ||
        id == ID_gt || id == ID_ge)
      {
        return value_of_condition(expr, state);
      }
    }
    else if(id == ID_dereference || id == ID_index || id == ID_member)
      return memory_read(expr, state);
    else if(
      id == ID_bitor || id == ID_bitxor || id == ID_bitnot ||
      id == ID_bitnand || id == ID_bitnor || id == ID_bitxnor)
    {
      return fresh_value(
        type,
        make_reason(
          its_reasont::kindt::BITWISE, describe(ns, function, expr), state));
    }

    return fresh_value(
      type,
      make_reason(
        its_reasont::kindt::UNSUPPORTED,
        id2string(id) + ": " + describe(ns, function, expr),
        state));
  }
  catch(const case_limit_exceededt &)
  {
    return fresh_value(
      expr.type(),
      make_reason(
        its_reasont::kindt::CASE_SPLIT_LIMIT,
        describe(ns, function, expr),
        state));
  }
}

value_casest
goto_to_its_convertert::memory_read(const exprt &expr, const path_statet &state)
{
  auto it = state.memory_reads.find(expr);
  if(it != state.memory_reads.end())
    return {value_caset{{}, {}, it->second}};
  bool through_pointer = false;
  expr.visit_pre(
    [&through_pointer](const exprt &e)
    {
      if(e.id() == ID_dereference)
        through_pointer = true;
    });
  const auto kind = through_pointer         ? its_reasont::kindt::POINTER
                    : expr.id() == ID_index ? its_reasont::kindt::ARRAY
                                            : its_reasont::kindt::UNSUPPORTED;
  value_casest result = fresh_value(
    expr.type(), make_reason(kind, describe(ns, function, expr), state));
  // a volatile object may change between two reads
  if(!expr.type().get_bool(ID_C_volatile))
    state.memory_reads.emplace(expr, result.front().value);
  return result;
}

value_casest goto_to_its_convertert::value_arithmetic(
  const exprt &expr,
  const path_statet &state)
{
  const irep_idt &id = expr.id();
  PRECONDITION(!expr.operands().empty());
  value_casest result = value(expr.operands().front(), state);
  if(id == ID_unary_minus)
  {
    for(auto &c : result)
      c.value = -c.value;
  }
  for(std::size_t i = 1; i < expr.operands().size(); ++i)
  {
    const value_casest next = value(expr.operands()[i], state);
    result = combine(
      result,
      next,
      options.max_cases,
      [&id](const its_polynomialt &a, const its_polynomialt &b)
      {
        if(id == ID_plus)
          return a + b;
        if(id == ID_minus)
          return a - b;
        return a * b;
      });
  }
  const auto kind = expr.type().id() == ID_unsignedbv
                      ? its_side_conditiont::kindt::UNSIGNED_OVERFLOW
                      : its_side_conditiont::kindt::SIGNED_OVERFLOW;
  for(auto &c : result)
    check_range(c, expr.type(), kind, expr, state);
  return result;
}

value_casest goto_to_its_convertert::value_of_condition(
  const exprt &expr,
  const path_statet &state)
{
  value_casest result;
  for(const bool negate : {false, true})
  {
    const conditiont c = condition(expr, negate, state);
    if(!c.dropped.empty())
      return fresh_value(
        bool_typet{},
        make_reason(
          c.dropped.front().kind,
          "value of " + describe(ns, function, expr),
          state));
    for(const auto &cc : c.cases)
    {
      result.push_back(value_caset{
        cc.constraints,
        cc.side_conditions,
        its_polynomialt::constant(negate ? 0 : 1)});
      check_cases(result.size());
    }
  }
  return result;
}

value_casest goto_to_its_convertert::value_typecast(
  const exprt &expr,
  const path_statet &state)
{
  const exprt &op = to_typecast_expr(expr).op();
  const typet &type = expr.type();
  const typet &op_type = op.type();

  if(type.id() == ID_bool || type.id() == ID_c_bool)
  {
    // (bool)x is x != 0
    return value_of_condition(
      notequal_exprt{op, from_integer(0, op_type)}, state);
  }
  if(op_type.id() == ID_bool)
    return value_of_condition(op, state);
  if(op_type.id() == ID_pointer)
    return fresh_value(
      type,
      make_reason(
        its_reasont::kindt::POINTER, describe(ns, function, expr), state));
  if(op_type.id() == ID_floatbv || op_type.id() == ID_fixedbv)
    return fresh_value(
      type,
      make_reason(
        its_reasont::kindt::FLOAT, describe(ns, function, expr), state));
  if(!is_tracked_type(op_type))
    return fresh_value(
      type,
      make_reason(
        its_reasont::kindt::UNSUPPORTED, describe(ns, function, expr), state));

  value_casest result = value(op, state);
  const its_intervalt from = type_range(op_type);
  const its_intervalt to = type_range(type);
  const bool fits = (!to.lower || (from.lower && *from.lower >= *to.lower)) &&
                    (!to.upper || (from.upper && *from.upper <= *to.upper));
  if(fits)
    return result;
  for(auto &c : result)
  {
    // constants are converted with the wrap-around semantics of the
    // target type (two's complement for signed types, as GCC does)
    const auto constant = c.value.constant_value();
    if(constant.has_value() && to.lower && to.upper)
    {
      const mp_integer modulus = *to.upper - *to.lower + 1;
      mp_integer v = (*constant - *to.lower) % modulus;
      if(v < 0)
        v += modulus;
      c.value = its_polynomialt::constant(v + *to.lower);
      continue;
    }
    check_range(c, type, its_side_conditiont::kindt::CONVERSION, expr, state);
  }
  return result;
}

value_casest goto_to_its_convertert::floor_division(
  const value_casest &dividend,
  const mp_integer &divisor,
  bool remainder,
  bool truncate,
  const typet &type,
  const path_statet &state)
{
  PRECONDITION(divisor > 0);
  value_casest result;
  const its_polynomialt d = its_polynomialt::constant(divisor);
  const its_polynomialt d_minus_1 = its_polynomialt::constant(divisor - 1);
  for(const auto &c : dividend)
  {
    its_conjunctiont context = state.guard;
    context.add(c.constraints);
    const its_intervalt b = context.bounds(c.value, ranges());
    const bool non_negative = b.lower && *b.lower >= 0;
    const bool negative = b.upper && *b.upper < 0;
    // e = d * q + r, where for floor division 0 <= r <= d - 1, and for
    // truncating division of a negative e, -(d - 1) <= r <= 0
    for(const bool negative_case : {false, true})
    {
      if(negative_case ? (non_negative || !truncate) : negative && truncate)
        continue;
      value_caset r = c;
      const std::string what = " of division by " + integer2string(divisor);
      const its_polynomialt q = fresh_variable(
        type,
        make_reason(its_reasont::kindt::AUXILIARY, "quotient" + what, state),
        r.constraints);
      const its_polynomialt rem = fresh_variable(
        type,
        make_reason(its_reasont::kindt::AUXILIARY, "remainder" + what, state),
        r.constraints);
      bool ok = true;
      if(truncate && !non_negative)
      {
        ok &= r.constraints.add(
          negative_case
            ? its_constraintt::le(c.value, its_polynomialt::constant(-1))
            : its_constraintt::ge(c.value, its_polynomialt::constant(0)));
      }
      ok &= r.constraints.add(its_constraintt::eq(c.value, d * q + rem));
      if(negative_case)
      {
        ok &= r.constraints.add(its_constraintt::ge(rem, -d_minus_1));
        ok &= r.constraints.add(
          its_constraintt::le(rem, its_polynomialt::constant(0)));
      }
      else
      {
        ok &= r.constraints.add(
          its_constraintt::ge(rem, its_polynomialt::constant(0)));
        ok &= r.constraints.add(its_constraintt::le(rem, d_minus_1));
      }
      if(!ok)
        continue;
      r.value = remainder ? rem : q;
      result.push_back(std::move(r));
      check_cases(result.size());
    }
  }
  return result;
}

value_casest goto_to_its_convertert::value_division(
  const exprt &expr,
  const path_statet &state)
{
  const auto &binary = to_binary_expr(expr);
  const value_casest divisor_cases = value(binary.op1(), state);
  std::optional<mp_integer> divisor;
  if(divisor_cases.size() == 1 && divisor_cases.front().constraints.is_true())
    divisor = divisor_cases.front().value.constant_value();
  if(!divisor.has_value() || *divisor == 0)
    return fresh_value(
      expr.type(),
      make_reason(
        its_reasont::kindt::UNSUPPORTED,
        "division by a non-constant: " + describe(ns, function, expr),
        state));

  const bool remainder = expr.id() == ID_mod;
  value_casest dividend = value(binary.op0(), state);
  mp_integer d = *divisor;
  if(d < 0)
  {
    // trunc(e / -d) = -trunc(e / d); e % -d = e % d
    d.negate();
    if(!remainder)
    {
      value_casest result =
        floor_division(dividend, d, false, true, expr.type(), state);
      for(auto &c : result)
      {
        c.value = -c.value;
        check_range(
          c,
          expr.type(),
          its_side_conditiont::kindt::SIGNED_OVERFLOW,
          expr,
          state);
      }
      return result;
    }
  }
  return floor_division(dividend, d, remainder, true, expr.type(), state);
}

value_casest
goto_to_its_convertert::value_shift(const exprt &expr, const path_statet &state)
{
  const auto &shift = to_shift_expr(expr);
  const auto distance = constant_value(shift.distance(), ns);
  const typet &type = expr.type();
  if(
    !distance.has_value() || *distance < 0 ||
    (type.id() != ID_signedbv && type.id() != ID_unsignedbv) ||
    *distance >= to_bitvector_type(type).get_width())
  {
    return fresh_value(
      type,
      make_reason(
        its_reasont::kindt::BITWISE, describe(ns, function, expr), state));
  }
  const mp_integer factor = power(2, *distance);
  value_casest operand = value(shift.op(), state);
  if(expr.id() == ID_shl)
  {
    const auto kind = type.id() == ID_unsignedbv
                        ? its_side_conditiont::kindt::UNSIGNED_OVERFLOW
                        : its_side_conditiont::kindt::SIGNED_OVERFLOW;
    for(auto &c : operand)
    {
      c.value *= factor;
      check_range(c, type, kind, expr, state);
    }
    return operand;
  }
  if(expr.id() == ID_lshr && type.id() == ID_signedbv)
  {
    // a logical shift of a negative value is not a division
    for(const auto &c : operand)
    {
      its_conjunctiont context = state.guard;
      context.add(c.constraints);
      const its_intervalt b = context.bounds(c.value, ranges());
      if(!b.lower || *b.lower < 0)
        return fresh_value(
          type,
          make_reason(
            its_reasont::kindt::BITWISE, describe(ns, function, expr), state));
    }
  }
  // an arithmetic right shift is floor division
  return floor_division(operand, factor, false, false, type, state);
}

value_casest goto_to_its_convertert::value_bitand(
  const exprt &expr,
  const path_statet &state)
{
  // x & (2^k - 1) for non-negative x is x mod 2^k
  if(expr.operands().size() == 2)
  {
    for(std::size_t i = 0; i < 2; ++i)
    {
      const auto mask = constant_value(expr.operands()[i], ns);
      if(!mask.has_value() || *mask < 0 || !is_power_of_two(*mask + 1))
        continue;
      value_casest operand = value(expr.operands()[1 - i], state);
      bool non_negative = true;
      for(const auto &c : operand)
      {
        its_conjunctiont context = state.guard;
        context.add(c.constraints);
        const its_intervalt b = context.bounds(c.value, ranges());
        non_negative &= b.lower && *b.lower >= 0;
      }
      if(!non_negative)
        break;
      return floor_division(
        operand, *mask + 1, true, false, expr.type(), state);
    }
  }
  return fresh_value(
    expr.type(),
    make_reason(
      its_reasont::kindt::BITWISE, describe(ns, function, expr), state));
}

conditiont goto_to_its_convertert::unknown_condition(
  const exprt &expr,
  const path_statet &state) const
{
  its_reasont::kindt kind = its_reasont::kindt::UNSUPPORTED;
  expr.visit_pre(
    [&kind](const exprt &e)
    {
      if(e.type().id() == ID_pointer || e.id() == ID_dereference)
        kind = its_reasont::kindt::POINTER;
      else if(
        (e.type().id() == ID_floatbv || e.type().id() == ID_fixedbv) &&
        kind != its_reasont::kindt::POINTER)
      {
        kind = its_reasont::kindt::FLOAT;
      }
    });
  conditiont result;
  result.cases.emplace_back();
  result.dropped.push_back(
    make_reason(kind, describe(ns, function, expr), state));
  return result;
}

/// Disjunction of two conditions.
conditiont disjoin(conditiont a, conditiont b)
{
  a.cases.insert(a.cases.end(), b.cases.begin(), b.cases.end());
  a.dropped.insert(a.dropped.end(), b.dropped.begin(), b.dropped.end());
  return a;
}

/// Conjunction of two conditions, by distribution.
conditiont conjoin(const conditiont &a, const conditiont &b, std::size_t limit)
{
  conditiont result;
  result.dropped = a.dropped;
  result.dropped.insert(
    result.dropped.end(), b.dropped.begin(), b.dropped.end());
  for(const auto &x : a.cases)
    for(const auto &y : b.cases)
    {
      condition_caset c = x;
      if(!c.constraints.add(y.constraints))
        continue;
      c.side_conditions.insert(
        c.side_conditions.end(),
        y.side_conditions.begin(),
        y.side_conditions.end());
      result.cases.push_back(std::move(c));
      if(result.cases.size() > limit)
        throw case_limit_exceededt{};
    }
  return result;
}

conditiont goto_to_its_convertert::relation(
  const irep_idt &id,
  const exprt &lhs,
  const exprt &rhs,
  bool negate,
  const path_statet &state)
{
  if(!is_tracked_type(lhs.type()) || !is_tracked_type(rhs.type()))
    return unknown_condition(binary_exprt{lhs, id, rhs, bool_typet{}}, state);

  irep_idt rel = id;
  if(negate)
  {
    if(id == ID_equal)
      rel = ID_notequal;
    else if(id == ID_notequal)
      rel = ID_equal;
    else if(id == ID_lt)
      rel = ID_ge;
    else if(id == ID_le)
      rel = ID_gt;
    else if(id == ID_gt)
      rel = ID_le;
    else
      rel = ID_lt;
  }

  const value_casest a = value(lhs, state);
  const value_casest b = value(rhs, state);
  conditiont result;
  for(const auto &x : a)
    for(const auto &y : b)
    {
      condition_caset base;
      base.constraints = x.constraints;
      if(!base.constraints.add(y.constraints))
        continue;
      base.side_conditions = x.side_conditions;
      base.side_conditions.insert(
        base.side_conditions.end(),
        y.side_conditions.begin(),
        y.side_conditions.end());
      std::vector<its_constraintt> disjuncts;
      if(rel == ID_equal)
        disjuncts.push_back(its_constraintt::eq(x.value, y.value));
      else if(rel == ID_notequal)
      {
        disjuncts.push_back(its_constraintt::lt(x.value, y.value));
        disjuncts.push_back(its_constraintt::gt(x.value, y.value));
      }
      else if(rel == ID_lt)
        disjuncts.push_back(its_constraintt::lt(x.value, y.value));
      else if(rel == ID_le)
        disjuncts.push_back(its_constraintt::le(x.value, y.value));
      else if(rel == ID_gt)
        disjuncts.push_back(its_constraintt::gt(x.value, y.value));
      else
        disjuncts.push_back(its_constraintt::ge(x.value, y.value));
      for(const auto &d : disjuncts)
      {
        condition_caset c = base;
        if(!c.constraints.add(d))
          continue;
        result.cases.push_back(std::move(c));
        check_cases(result.cases.size());
      }
    }
  return result;
}

conditiont goto_to_its_convertert::condition(
  const exprt &expr,
  bool negate,
  const path_statet &state)
{
  try
  {
    const irep_idt &id = expr.id();
    if(expr.is_true() || expr.is_false())
    {
      conditiont result;
      if(expr.is_true() != negate)
        result.cases.emplace_back();
      return result;
    }
    if(id == ID_not)
      return condition(to_not_expr(expr).op(), !negate, state);
    if(id == ID_and || id == ID_or)
    {
      // conjunction unless (and, negated) or (or, not negated)
      const bool conjunction = (id == ID_and) != negate;
      conditiont result;
      if(conjunction)
        result.cases.emplace_back();
      for(const auto &op : expr.operands())
      {
        conditiont c = condition(op, negate, state);
        if(conjunction)
          result = conjoin(result, c, options.max_cases);
        else
        {
          result = disjoin(std::move(result), std::move(c));
          check_cases(result.cases.size());
        }
      }
      return result;
    }
    if(id == ID_implies)
    {
      const auto &implies = to_implies_expr(expr);
      return condition(
        or_exprt{not_exprt{implies.lhs()}, implies.rhs()}, negate, state);
    }
    if(
      id == ID_equal || id == ID_notequal || id == ID_lt || id == ID_le ||
      id == ID_gt || id == ID_ge)
    {
      const auto &binary = to_binary_expr(expr);
      return relation(id, binary.lhs(), binary.rhs(), negate, state);
    }
    if(id == ID_if)
    {
      const auto &if_expr = to_if_expr(expr);
      conditiont result = conjoin(
        condition(if_expr.cond(), false, state),
        condition(if_expr.true_case(), negate, state),
        options.max_cases);
      return disjoin(
        std::move(result),
        conjoin(
          condition(if_expr.cond(), true, state),
          condition(if_expr.false_case(), negate, state),
          options.max_cases));
    }
    if(id == ID_typecast && expr.type().id() == ID_bool)
    {
      const exprt &op = to_typecast_expr(expr).op();
      if(is_tracked_type(op.type()))
        return relation(
          ID_notequal, op, from_integer(0, op.type()), negate, state);
    }
    if(
      (expr.type().id() == ID_bool || expr.type().id() == ID_c_bool) &&
      (id == ID_symbol ||
       (id == ID_side_effect &&
        to_side_effect_expr(expr).get_statement() == ID_nondet)))
    {
      // a Boolean variable or nondet Boolean b: b != 0
      return relation(
        ID_notequal, expr, from_integer(0, expr.type()), negate, state);
    }
    return unknown_condition(expr, state);
  }
  catch(const case_limit_exceededt &)
  {
    conditiont result = unknown_condition(expr, state);
    result.dropped.front().kind = its_reasont::kindt::CASE_SPLIT_LIMIT;
    return result;
  }
}

void goto_to_its_convertert::branch(
  path_statet state,
  const exprt &cond,
  bool negate,
  targett successor,
  bool is_branch,
  bool taken,
  std::vector<path_statet> &dest)
{
  const conditiont c = condition(cond, negate, state);
  for(const auto &reason : c.dropped)
  {
    its_reasont r = reason;
    if(is_branch)
      r.branch_taken = taken;
    state.dropped.push_back(std::move(r));
  }
  for(const auto &cc : c.cases)
  {
    path_statet next = state;
    if(!add_constraints(next.guard, cc.constraints, state.guard))
      continue;
    next.side_conditions.insert(
      next.side_conditions.end(),
      cc.side_conditions.begin(),
      cc.side_conditions.end());
    next.pc = successor;
    dest.push_back(std::move(next));
  }
}

void goto_to_its_convertert::havoc_indirect(
  path_statet &state,
  its_reasont::kindt kind,
  const std::string &description)
{
  state.memory_reads.clear();
  for(const auto v : indirectly_modifiable)
  {
    const symbolt &symbol = ns.lookup(its.variable(v).origin);
    its_conjunctiont constraints;
    const its_polynomialt value = fresh_variable(
      symbol.type,
      make_reason(
        kind, description + " may modify " + its.variable_name(v), state),
      constraints);
    state.values[v] = value;
    state.guard.add(constraints);
  }
}

/// Whether \p lhs denotes (part of) a variable, as opposed to an object
/// accessed through a pointer.
bool is_direct_lvalue(const exprt &lhs)
{
  const exprt *e = &lhs;
  while(e->id() == ID_member || e->id() == ID_index ||
        e->id() == ID_byte_update_little_endian ||
        e->id() == ID_byte_update_big_endian || e->id() == ID_typecast)
  {
    if(e->operands().empty())
      return false;
    if(e->id() == ID_index && e->operands().front().type().id() == ID_pointer)
      return false;
    e = &e->operands().front();
  }
  return e->id() == ID_symbol;
}

void goto_to_its_convertert::execute_assign(
  const exprt &lhs,
  const exprt &rhs,
  path_statet state,
  std::vector<path_statet> &dest)
{
  if(lhs.id() == ID_symbol)
  {
    const irep_idt &identifier = to_symbol_expr(lhs).get_identifier();
    auto it = tracked.find(identifier);
    if(it == tracked.end())
    {
      state.forget_reads_of(identifier);
      dest.push_back(std::move(state));
      return;
    }
    const value_casest cases = value(rhs, state);
    state.forget_reads_of(identifier);
    for(const auto &c : cases)
    {
      path_statet next = state;
      if(!add_constraints(next.guard, c.constraints, state.guard))
        continue;
      next.side_conditions.insert(
        next.side_conditions.end(),
        c.side_conditions.begin(),
        c.side_conditions.end());
      next.values[it->second] = c.value;
      dest.push_back(std::move(next));
    }
    return;
  }
  if(!is_direct_lvalue(lhs))
  {
    havoc_indirect(
      state,
      its_reasont::kindt::MEMORY_WRITE,
      "assignment to " + describe(ns, function, lhs));
  }
  else
  {
    // a write to (part of) a variable that is not tracked, e.g. an array
    for(const auto &identifier : find_symbol_identifiers(lhs))
      state.forget_reads_of(identifier);
  }
  dest.push_back(std::move(state));
}

/// Whether a function without body is assumed to only return a
/// non-deterministic value.
bool is_pure_nondet(const irep_idt &name)
{
  const std::string &s = id2string(name);
  return s.rfind("nondet", 0) == 0 || s.rfind("__VERIFIER_nondet", 0) == 0 ||
         s.rfind(CPROVER_PREFIX, 0) == 0;
}

void goto_to_its_convertert::execute_call(
  path_statet state,
  std::vector<path_statet> &dest)
{
  const exprt &callee = state.pc->call_function();
  const exprt &lhs = state.pc->call_lhs();
  std::string description = "call to " + describe(ns, function, callee);
  bool pure = false;
  bool has_body = false;
  if(callee.id() == ID_symbol)
  {
    const irep_idt &name = to_symbol_expr(callee).get_identifier();
    auto f = goto_model.goto_functions.function_map.find(name);
    has_body = f != goto_model.goto_functions.function_map.end() &&
               f->second.body_available();
    pure = !has_body && is_pure_nondet(name);
    description += has_body ? " (not inlined)" : " (no body)";
  }

  if(lhs.is_not_nil() && lhs.id() == ID_symbol)
  {
    auto it = tracked.find(to_symbol_expr(lhs).get_identifier());
    if(it != tracked.end())
    {
      its_conjunctiont constraints;
      state.values[it->second] = fresh_variable(
        lhs.type(),
        make_reason(
          pure       ? its_reasont::kindt::NONDET
          : has_body ? its_reasont::kindt::CALL
                     : its_reasont::kindt::EXTERNAL,
          "return value of " + describe(ns, function, callee),
          state),
        constraints);
      state.guard.add(constraints);
    }
  }
  if(lhs.is_not_nil())
  {
    for(const auto &identifier : find_symbol_identifiers(lhs))
      state.forget_reads_of(identifier);
  }
  if(!pure)
    havoc_indirect(state, its_reasont::kindt::CALL, description);
  else if(lhs.is_not_nil() && !is_direct_lvalue(lhs))
  {
    havoc_indirect(
      state,
      its_reasont::kindt::MEMORY_WRITE,
      "assignment to " + describe(ns, function, lhs));
  }
  dest.push_back(std::move(state));
}

void goto_to_its_convertert::execute(
  path_statet state,
  std::vector<path_statet> &dest)
{
  const targett pc = state.pc;
  state.path.push_back(pc->location_number);
  if(state.path.size() == 1)
    state.source_location = pc->source_location();
  const targett next = std::next(pc);

  switch(pc->type())
  {
  case GOTO:
  {
    const targett target = pc->get_target();
    if(pc->condition().is_true())
    {
      state.pc = target;
      dest.push_back(std::move(state));
      return;
    }
    if(simplify_expr(pc->condition(), ns).is_false())
    {
      state.pc = next;
      dest.push_back(std::move(state));
      return;
    }
    branch(state, pc->condition(), false, target, true, true, dest);
    branch(state, pc->condition(), true, next, true, false, dest);
    return;
  }
  case ASSUME:
    branch(state, pc->condition(), false, next, false, false, dest);
    return;
  case ASSIGN:
  {
    const std::size_t first = dest.size();
    execute_assign(pc->assign_lhs(), pc->assign_rhs(), std::move(state), dest);
    for(std::size_t i = first; i < dest.size(); ++i)
      dest[i].pc = next;
    return;
  }
  case DECL:
  {
    state.forget_reads_of(pc->decl_symbol().get_identifier());
    auto it = tracked.find(pc->decl_symbol().get_identifier());
    if(it != tracked.end())
    {
      its_conjunctiont constraints;
      state.values[it->second] = fresh_variable(
        pc->decl_symbol().type(),
        make_reason(
          its_reasont::kindt::UNINITIALISED,
          "declaration of " + describe(ns, function, pc->decl_symbol()),
          state),
        constraints);
      state.guard.add(constraints);
    }
    state.pc = next;
    dest.push_back(std::move(state));
    return;
  }
  case FUNCTION_CALL:
  {
    const std::size_t first = dest.size();
    execute_call(std::move(state), dest);
    for(std::size_t i = first; i < dest.size(); ++i)
      dest[i].pc = next;
    return;
  }
  case OTHER:
  {
    const irep_idt &statement = pc->get_other().get_statement();
    if(
      statement != ID_expression && statement != ID_printf &&
      statement != ID_input && statement != ID_output && statement != ID_fence)
    {
      havoc_indirect(
        state,
        its_reasont::kindt::MEMORY_WRITE,
        "statement " + id2string(statement));
    }
    state.pc = next;
    dest.push_back(std::move(state));
    return;
  }
  case DEAD:
    state.forget_reads_of(pc->dead_symbol().get_identifier());
    state.pc = next;
    dest.push_back(std::move(state));
    return;
  case ASSERT:
  case SKIP:
  case LOCATION:
  case ATOMIC_BEGIN:
  case ATOMIC_END:
  case SET_RETURN_VALUE:
    state.pc = next;
    dest.push_back(std::move(state));
    return;
  case END_FUNCTION:
  case END_THREAD:
    // handled by enumerate
    UNREACHABLE;
  case START_THREAD:
  case THROW:
  case CATCH:
    throw analysis_exceptiont{
      "unsupported instruction in function '" + id2string(function) + "' at " +
      pc->source_location().as_string() +
      ": threads and exceptions are not supported"};
  case INCOMPLETE_GOTO:
  case NO_INSTRUCTION_TYPE:
    break;
  }
  UNREACHABLE;
}

bool goto_to_its_convertert::enumerate(
  its_locationt source,
  targett start,
  bool start_is_cut_point,
  std::size_t limit,
  std::vector<found_transitiont> &dest)
{
  std::vector<path_statet> stack;
  path_statet initial;
  initial.pc = start;
  initial.at_start = start_is_cut_point;
  stack.push_back(std::move(initial));
  std::size_t found = 0;

  while(!stack.empty())
  {
    path_statet state = std::move(stack.back());
    stack.pop_back();

    if(!state.at_start)
    {
      auto cut = cut_points.find(state.pc);
      if(cut != cut_points.end())
      {
        dest.push_back(
          found_transitiont{source, cut->second, std::move(state)});
        ++found;
        continue;
      }
      if(state.pc->is_end_function() || state.pc->is_end_thread())
      {
        state.path.push_back(state.pc->location_number);
        if(state.path.size() == 1)
          state.source_location = state.pc->source_location();
        dest.push_back(
          found_transitiont{source, exit_location, std::move(state)});
        ++found;
        continue;
      }
    }
    state.at_start = false;

    std::vector<path_statet> successor_states;
    execute(std::move(state), successor_states);
    for(auto &s : successor_states)
      stack.push_back(std::move(s));

    if(found + stack.size() > limit)
      return false;
  }
  return true;
}

std::set<targett, target_lesst> goto_to_its_convertert::new_cut_points_from(
  targett start,
  bool splitting_points) const
{
  std::set<targett, target_lesst> visited;
  std::set<targett, target_lesst> result;
  std::vector<targett> worklist{start};
  visited.insert(start);
  while(!worklist.empty())
  {
    const targett t = worklist.back();
    worklist.pop_back();
    for(const auto &s : successors.at(t))
    {
      if(cut_points.count(s) != 0 || !visited.insert(s).second)
        continue;
      const bool is_join = predecessor_count.at(s) > 1;
      const bool may_split = (s->is_goto() && !s->condition().is_true()) ||
                             s->is_assume() || s->is_assign();
      if(
        (splitting_points ? may_split : is_join) && !s->is_end_function() &&
        !s->is_end_thread())
      {
        result.insert(s);
      }
      worklist.push_back(s);
    }
  }
  return result;
}

void goto_to_its_convertert::add_cut_point(
  targett t,
  its_location_infot::kindt kind)
{
  its_location_infot info;
  info.kind = kind;
  info.name =
    std::string{kind == its_location_infot::kindt::LOOP_HEADER ? "h" : "a"} +
    std::to_string(t->location_number);
  info.goto_location_number = t->location_number;
  info.source_location = t->source_location();
  cut_points.emplace(t, its.add_location(info));
}

std::optional<targett> goto_to_its_convertert::enumerate_all(
  std::size_t limit,
  std::vector<found_transitiont> &dest)
{
  if(!enumerate(entry_location, body.instructions.begin(), false, limit, dest))
    return body.instructions.begin();
  for(const auto &cut : cut_points)
    if(!enumerate(cut.second, cut.first, true, limit, dest))
      return cut.first;
  return {};
}

std::vector<found_transitiont> goto_to_its_convertert::enumerate_paths()
{
  std::vector<found_transitiont> found;
  while(true)
  {
    found.clear();
    const auto overflow_start = enumerate_all(options.max_paths, found);
    if(!overflow_start.has_value())
      return found;

    // first the join points; if there are none, the paths split within
    // instructions (case splits of conditions and values), so every
    // instruction that may split becomes a location
    auto new_cut_points = new_cut_points_from(*overflow_start, false);
    if(new_cut_points.empty())
      new_cut_points = new_cut_points_from(*overflow_start, true);
    if(!new_cut_points.empty())
    {
      log.debug() << "ITS translation of " << function << ": adding "
                  << new_cut_points.size() << " auxiliary locations"
                  << messaget::eom;
      for(const auto &j : new_cut_points)
        add_cut_point(j, its_location_infot::kindt::AUXILIARY);
      continue;
    }

    log.warning() << "ITS translation of " << function << ": more than "
                  << options.max_paths << " paths from instruction "
                  << (*overflow_start)->location_number << " ("
                  << (*overflow_start)->source_location().as_string()
                  << ") that cannot be split" << messaget::eom;
    // last resort: a larger limit for all locations
    found.clear();
    const std::size_t hard_limit = 16 * options.max_paths;
    if(enumerate_all(hard_limit, found).has_value())
    {
      throw analysis_exceptiont{
        "ITS translation of '" + id2string(function) +
        "': too many paths (more than " + std::to_string(hard_limit) +
        " from one location)"};
    }
    return found;
  }
}

void goto_to_its_convertert::add_transitions(
  std::vector<found_transitiont> &found)
{
  // ghost copies of the entry values
  std::map<its_vart, its_vart> entry_values;
  for(its_vart v = 0; v < its.variables().size(); ++v)
  {
    const auto &info = its.variable(v);
    if(info.kind == its_variable_infot::kindt::ENTRY_VALUE)
      entry_values.emplace(v, *info.entry_value_of);
  }

  for(auto &f : found)
  {
    its_transition_infot t;
    t.source = f.source;
    t.target = f.target;
    t.guard = std::move(f.state.guard);
    for(const auto &entry : f.state.values)
      if(entry.second != its_polynomialt::variable(entry.first))
        t.update.insert(entry);
    if(f.source == entry_location)
      for(const auto &entry : entry_values)
        t.update[entry.first] = its_polynomialt::variable(entry.second);
    std::set<its_side_conditiont> sides(
      f.state.side_conditions.begin(), f.state.side_conditions.end());
    t.side_conditions.assign(sides.begin(), sides.end());
    std::set<its_reasont> dropped(
      f.state.dropped.begin(), f.state.dropped.end());
    t.dropped_conditions.assign(dropped.begin(), dropped.end());
    t.function = function;
    t.goto_paths.push_back(std::move(f.state.path));
    t.source_location = f.state.source_location;
    its.add_transition(std::move(t));
  }
}

itst goto_to_its_convertert::operator()()
{
  its.function = function;
  compute_cfg();
  check_reducible_and_find_loops();
  collect_variables();

  its_location_infot entry_info;
  entry_info.kind = its_location_infot::kindt::ENTRY;
  entry_info.name = "start";
  entry_location = its.add_location(entry_info);
  its.set_entry(entry_location);
  its_location_infot exit_info;
  exit_info.kind = its_location_infot::kindt::EXIT;
  exit_info.name = "exit";
  exit_location = its.add_location(exit_info);
  its.set_exit(exit_location);
  for(const auto &loop : loops)
    add_cut_point(loop.first, its_location_infot::kindt::LOOP_HEADER);

  std::vector<found_transitiont> found = enumerate_paths();

  // the loops containing each location
  for(const auto &loop : loops)
  {
    const its_locationt header = cut_points.at(loop.first);
    for(const auto &cut : cut_points)
      if(loop.second.count(cut.first) != 0)
        its.location(cut.second).loops.insert(header);
  }

  add_transitions(found);

  if(options.slice)
    its.remove_irrelevant_variables();
  its.project_temporaries();
  if(options.slice)
    its.remove_irrelevant_variables();
  its.merge_duplicate_transitions();
  its.add_range_facts();

  const auto errors = its.check_well_formed();
  INVARIANT(
    errors.empty(),
    "ITS translation yields a well-formed ITS: " +
      (errors.empty() ? std::string{} : errors.front()));
  return std::move(its);
}
} // namespace

itst goto_to_its(
  const goto_modelt &goto_model,
  const irep_idt &function,
  const goto_to_its_optionst &options,
  message_handlert &message_handler)
{
  return goto_to_its_convertert{
    goto_model, function, options, message_handler}();
}

std::size_t its_inline_callees(
  goto_modelt &goto_model,
  const irep_idt &function,
  std::size_t size_limit,
  message_handlert &message_handler)
{
  auto &functions = goto_model.goto_functions;
  auto it = functions.function_map.find(function);
  if(it == functions.function_map.end() || !it->second.body_available())
    return 0;

  auto eligible = [&](const irep_idt &callee)
  {
    if(callee == function)
      return false;
    auto f = functions.function_map.find(callee);
    if(f == functions.function_map.end() || !f->second.body_available())
      return false;
    const auto &instructions = f->second.body.instructions;
    if(instructions.size() > size_limit)
      return false;
    return std::none_of(
      instructions.begin(),
      instructions.end(),
      [](const auto &i) { return i.is_backwards_goto(); });
  };

  const namespacet ns{goto_model.symbol_table};
  std::size_t inlined = 0;
  for(std::size_t depth = 0; depth < 8; ++depth)
  {
    goto_programt &body = functions.function_map.at(function).body;
    goto_inlinet::call_listt calls;
    for(auto i_it = body.instructions.begin(); i_it != body.instructions.end();
        ++i_it)
    {
      if(!i_it->is_function_call() || i_it->call_function().id() != ID_symbol)
        continue;
      if(eligible(to_symbol_expr(i_it->call_function()).get_identifier()))
        calls.emplace_back(i_it, false);
    }
    if(calls.empty())
      break;
    goto_inlinet inliner{functions, ns, message_handler, false, false};
    inliner.goto_inline(calls, body, false);
    inlined += calls.size();
    functions.update();
  }
  return inlined;
}
