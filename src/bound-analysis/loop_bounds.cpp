/*******************************************************************\

Module: Loop bounds of GOTO functions

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Loop bounds of GOTO functions

#include "loop_bounds.h"

#include <util/arith_tools.h>
#include <util/bitvector_types.h>
#include <util/exception_utils.h>
#include <util/json.h>
#include <util/json_irep.h>
#include <util/mathematical_types.h>
#include <util/message.h>
#include <util/pointer_expr.h>
#include <util/std_expr.h>

#include "bound_algorithm.h"
#include "dcp_renaming.h"
#include "its_contextualize.h"
#include "its_solver.h"
#include "local_bounds.h"

#include <algorithm>
#include <chrono>
#include <ostream>
#include <sstream>

bool bound_assumptiont::operator<(const bound_assumptiont &other) const
{
  if(kind != other.kind)
    return kind < other.kind;
  if(description != other.description)
    return description < other.description;
  if(category != other.category)
    return category < other.category;
  // one assumption per source location: several instructions of one
  // expression may record the same assumption
  return source_location.as_string() < other.source_location.as_string();
}

namespace
{
using clockt = std::chrono::steady_clock;

double seconds_since(clockt::time_point start)
{
  return std::chrono::duration<double>(clockt::now() - start).count();
}

/// The more useful of two sound bounds \p a and \p b: their minimum if the
/// simplifier reduces it to one of them; otherwise the one of lower
/// asymptotic degree; otherwise \p a. Keeping an irreducible minimum would
/// be more precise but makes bounds hard to read.
bound_exprt tighter(const bound_exprt &a, const bound_exprt &b)
{
  const bound_exprt m = min(a, b);
  if(m == a || m == b)
    return m;
  return compare_asymptotic_degree(b, a) < 0 ? b : a;
}

/// tighter() over all of \p bounds, which must not be empty.
bound_exprt tightest(const std::vector<bound_exprt> &bounds)
{
  PRECONDITION(!bounds.empty());
  bound_exprt result = bounds.front();
  for(std::size_t i = 1; i < bounds.size(); ++i)
    result = tighter(result, bounds[i]);
  return result;
}

/// The result of the bound computation on one ITS.
struct its_analysist
{
  its_to_dcp_resultt abstraction;
  /// per requested set of transitions: a bound on their total number of
  /// executions
  std::vector<bound_exprt> bounds;
  /// per requested set of transitions: whether one of them has no local
  /// bound
  std::vector<bool> missing_local_bound;
  /// whether the ITS was contextualized
  bool contextualized = false;
  /// per ITS transition: the local bound set (on the renamed DCP)
  local_bound_mappingt local_bounds;
  /// the renamed DCP, used to print local bounds
  dcpt renamed;
  bool stratifiable = true;
  bool too_large = false;
  double abstraction_seconds = 0;
  double bound_seconds = 0;
  /// the DCP and the bounds, if requested
  std::string debug;
};

/// Runs abstraction, renaming, local bound inference and the bound
/// algorithms on \p its, and computes a bound on the total number of
/// executions of each set of transitions in \p wanted: the minimum over
/// the algorithm variants.
its_analysist analyse_its(
  const itst &original,
  const std::vector<std::vector<its_transitiont>> &original_wanted,
  const loop_bound_optionst &options,
  bool contextualize_its,
  message_handlert &message_handler)
{
  its_analysist result;
  auto start = clockt::now();
  if(original.transitions().size() > options.max_transitions)
  {
    result.too_large = true;
    result.bounds.assign(original_wanted.size(), bound_exprt::infinity());
    result.missing_local_bound.assign(original_wanted.size(), false);
    return result;
  }

  // contextualization ([T] Sect. 4.1.3), if the result is small enough
  std::optional<contextualized_itst> refined;
  if(contextualize_its)
  {
    its_solvert solver{original, message_handler};
    solver.deadline = options.abstraction.deadline;
    refined =
      contextualize(original, solver, options.max_contextualized_transitions);
  }
  result.contextualized = refined.has_value();
  const itst &its = refined.has_value() ? refined->its : original;
  std::vector<std::vector<its_transitiont>> wanted;
  for(const auto &set : original_wanted)
  {
    if(!refined.has_value())
    {
      wanted.push_back(set);
      continue;
    }
    std::vector<its_transitiont> copies;
    for(its_transitiont t = 0; t < refined->transition_origin.size(); ++t)
    {
      if(
        std::find(set.begin(), set.end(), refined->transition_origin[t]) !=
        set.end())
      {
        copies.push_back(t);
      }
    }
    wanted.push_back(std::move(copies));
  }

  result.abstraction = its_to_dcp(
    its,
    options.abstraction,
    message_handler,
    refined.has_value() ? refined->location_origin
                        : std::vector<its_locationt>{});
  result.abstraction_seconds = seconds_since(start);

  start = clockt::now();
  const dcpt &abstract = result.abstraction.dcp;
  if(abstract.transitions().size() > options.max_transitions)
  {
    result.too_large = true;
    result.bounds.assign(wanted.size(), bound_exprt::infinity());
    result.missing_local_bound.assign(wanted.size(), false);
    result.bound_seconds = seconds_since(start);
    return result;
  }

  dcp_renaming_resultt renaming = rename_variables(abstract);
  result.stratifiable = renaming.stratifiable;
  result.renamed = std::move(renaming.dcp);
  const dcpt &dcp = result.renamed;

  local_bound_optionst local_options;
  local_options.max_set_size = options.max_local_bound_set;
  local_options.complete_runs_only = options.complete_runs_only;
  result.local_bounds = find_local_bounds(dcp, local_options);
  // a second mapping that prefers large decrements (for integer division),
  // if it differs; the greedy choice is not always better
  local_options.prefer_large_decrements = true;
  const local_bound_mappingt large_decrements =
    find_local_bounds(dcp, local_options);
  local_options.prefer_large_decrements = false;
  bool differs = false;
  for(dcp_transitiont t = 0; t < large_decrements.size() && !differs; ++t)
  {
    differs = local_bound_set_to_string(dcp, large_decrements[t]) !=
              local_bound_set_to_string(dcp, result.local_bounds[t]);
  }

  // The path-sensitive variants ([T] Defs. 40 and 42) bound complete runs
  // only ([T] Theorems 5-7). For all runs, they are applied to the DCP
  // extended by a transition without constraints from every location to
  // the exit: every run of the DCP followed by such a transition is a
  // complete run of the extension, which is still fan-in free and
  // well-defined.
  dcpt extended = dcp;
  if(!options.complete_runs_only)
  {
    for(dcp_locationt l = 0; l < dcp.number_of_locations(); ++l)
    {
      if(l != dcp.exit())
      {
        extended.add_transition("stop" + std::to_string(l), l, dcp.exit(), {});
      }
    }
  }

  std::vector<bound_algorithmt> algorithms;
  bound_algorithm_optionst def27 = bound_algorithm_optionst::definition_27();
  def27.integer_division = true;
  def27.joint_bounds = true;
  algorithms.emplace_back(dcp, result.local_bounds, def27);
  bound_algorithm_optionst def31 = bound_algorithm_optionst::definition_31();
  def31.integer_division = true;
  def31.joint_bounds = true;
  algorithms.emplace_back(dcp, result.local_bounds, def31);
  if(differs)
  {
    algorithms.emplace_back(dcp, large_decrements, def27);
    algorithms.emplace_back(dcp, large_decrements, def31);
  }
  if(options.path_sensitive)
  {
    local_options.path_sensitive = true;
    local_options.complete_runs_only = true;
    local_options.max_paths = options.max_paths;
    const local_bound_mappingt path_sensitive =
      find_local_bounds(extended, local_options);
    bound_algorithm_optionst def40 = bound_algorithm_optionst::definition_40();
    def40.integer_division = true;
    def40.max_paths = options.max_paths;
    algorithms.emplace_back(extended, path_sensitive, def40);
    bound_algorithm_optionst def42 = bound_algorithm_optionst::definition_42();
    def42.integer_division = true;
    def42.max_paths = options.max_paths;
    algorithms.emplace_back(extended, path_sensitive, def42);
  }

  for(const auto &transitions : wanted)
  {
    std::vector<bound_exprt> bounds;
    for(auto &algorithm : algorithms)
      bounds.push_back(algorithm.joint_bound(transitions));
    result.bounds.push_back(tightest(bounds));
    bool missing = false;
    for(const its_transitiont t : transitions)
    {
      for(const local_boundt &b : result.local_bounds[t])
        missing |= !b.is_variable() && b.expression.is_infinity();
    }
    result.missing_local_bound.push_back(missing);
  }
  result.bound_seconds = seconds_since(start);

  if(options.record_dcp)
  {
    std::ostringstream out;
    abstract.output(out);
    if(!result.stratifiable)
      out << "// not stratifiable, renaming skipped\n";
    for(dcp_transitiont t = 0; t < dcp.transitions().size(); ++t)
    {
      out << "// " << dcp.transition(t).name << ": local bound "
          << local_bound_set_to_string(dcp, result.local_bounds[t]);
      std::vector<bound_exprt> bounds;
      for(auto &algorithm : algorithms)
        bounds.push_back(algorithm.transition_bound(t));
      out << ", bound " << tightest(bounds) << '\n';
    }
    result.debug = out.str();
  }
  return result;
}

/// The back edges of the loop with header \p header: the transitions into
/// \p header from a location of the loop.
std::vector<its_transitiont> back_edges(const itst &its, its_locationt header)
{
  std::vector<its_transitiont> result;
  for(its_transitiont t = 0; t < its.transitions().size(); ++t)
  {
    const auto &transition = its.transition(t);
    if(
      transition.target == header &&
      its.location(transition.source).loops.count(header) != 0)
    {
      result.push_back(t);
    }
  }
  return result;
}

/// The transitions that start an iteration of the loop with header
/// \p header: from \p header into the loop. Every execution of a back edge
/// ends an iteration started by one of them, so they are executed at least
/// as often as the back edges.
std::vector<its_transitiont>
iteration_starts(const itst &its, its_locationt header)
{
  std::vector<its_transitiont> result;
  for(its_transitiont t = 0; t < its.transitions().size(); ++t)
  {
    const auto &transition = its.transition(t);
    if(
      transition.source == header &&
      its.location(transition.target).loops.count(header) != 0)
    {
      result.push_back(t);
    }
  }
  return result;
}

/// \return the locations from which \p header is reachable, including
///   \p header
std::set<its_locationt> reaching(const itst &its, its_locationt header)
{
  std::set<its_locationt> result{header};
  bool changed = true;
  while(changed)
  {
    changed = false;
    for(const auto &t : its.transitions())
    {
      if(result.count(t.target) != 0 && result.insert(t.source).second)
        changed = true;
    }
  }
  return result;
}

/// \return the value of the ITS variable \p v as an expression of type
///   integer over the program symbols (pointers as their address, see
///   goto_to_its), or nil if no C expression denotes it
exprt variable_to_expr(its_vart v, const itst &its)
{
  const integer_typet integer;
  const exprt &e = its.variable(v).expression;
  if(e.is_nil())
    return nil_exprt{};
  if(e.type().id() == ID_pointer)
  {
    // the address in the flat address space of the ITS
    const std::size_t width = to_pointer_type(e.type()).get_width();
    return typecast_exprt{typecast_exprt{e, unsignedbv_typet{width}}, integer};
  }
  return typecast_exprt::conditional_cast(e, integer);
}

/// \return \p p as an expression of type integer over the program symbols,
///   or nil if a variable of \p p has no C expression (such as a terminator
///   variable `term(p)`)
exprt polynomial_to_expr(const its_polynomialt &p, const itst &its)
{
  const integer_typet integer;
  std::optional<exprt> sum;
  for(const auto &term : p.terms())
  {
    exprt product = from_integer(term.second, integer);
    for(const auto &factor : term.first)
    {
      const exprt v = variable_to_expr(factor.first, its);
      if(v.is_nil())
        return nil_exprt{};
      for(std::size_t i = 0; i < factor.second; ++i)
        product = mult_exprt{product, v};
    }
    sum = sum.has_value() ? exprt{plus_exprt{*sum, product}} : product;
  }
  return sum.has_value() ? *sum : from_integer(0, integer);
}

/// The symbolic constants of the DCP of \p analysis.
bound_symbolst symbols_of(const its_analysist &analysis, const itst &its)
{
  bound_symbolst result;
  for(const auto &entry : analysis.abstraction.norm_of_atom)
  {
    const its_normt &norm = analysis.abstraction.norms[entry.second];
    if(!norm.is_constant)
      continue;
    bound_symbolt symbol;
    symbol.name = norm.display;
    symbol.norm = norm.polynomial.to_string(
      [&its](its_vart v)
      {
        const auto &info = its.variable(v);
        return info.entry_value_of.has_value()
                 ? its.variable_name(*info.entry_value_of)
                 : its.variable_name(v);
      });
    symbol.value = polynomial_to_expr(norm.polynomial, its);
    result.emplace(symbol.name, std::move(symbol));
  }
  return result;
}

/// The ITS of the loop with header \p header, entered from an arbitrary
/// state: a fresh entry location with one transition to the header that
/// copies every program variable into an entry-value ghost, the transitions
/// between locations of the loop, and the transitions leaving the loop,
/// redirected to a fresh exit location. Entry values of the function become
/// ordinary (never updated) variables.
/// \param [out] new_header: the header in the new ITS
itst loop_its(const itst &its, its_locationt header, its_locationt &new_header)
{
  itst result;
  result.function = its.function;

  std::vector<its_vart> program_variables;
  for(its_vart v = 0; v < its.variables().size(); ++v)
  {
    its_variable_infot info = its.variable(v);
    if(info.kind == its_variable_infot::kindt::ENTRY_VALUE)
    {
      info.kind = its_variable_infot::kindt::PROGRAM;
      info.entry_value_of.reset();
    }
    else if(info.kind == its_variable_infot::kindt::PROGRAM)
      program_variables.push_back(v);
    result.add_variable(std::move(info));
  }
  std::map<its_vart, its_polynomialt> copy_in;
  for(const its_vart v : program_variables)
  {
    its_variable_infot info = its.variable(v);
    info.kind = its_variable_infot::kindt::ENTRY_VALUE;
    std::string name = id2string(info.name) + "@entry";
    while(result.find_variable(name).has_value())
      name += "'";
    info.name = name;
    info.entry_value_of = v;
    copy_in.emplace(
      result.add_variable(std::move(info)), its_polynomialt::variable(v));
  }

  its_location_infot entry_info;
  entry_info.kind = its_location_infot::kindt::ENTRY;
  entry_info.name = "start";
  const its_locationt entry = result.add_location(entry_info);
  result.set_entry(entry);
  its_location_infot exit_info;
  exit_info.kind = its_location_infot::kindt::EXIT;
  exit_info.name = "exit";
  const its_locationt exit_location = result.add_location(exit_info);
  result.set_exit(exit_location);

  std::map<its_locationt, its_locationt> location_map;
  for(its_locationt l = 0; l < its.locations().size(); ++l)
  {
    const auto &info = its.location(l);
    if(info.loops.count(header) == 0)
      continue;
    location_map.emplace(l, result.add_location(info));
  }
  for(const auto &entry_pair : location_map)
  {
    std::set<its_locationt> loops;
    for(const its_locationt l : its.location(entry_pair.first).loops)
    {
      const auto it = location_map.find(l);
      if(it != location_map.end())
        loops.insert(it->second);
    }
    result.location(entry_pair.second).loops = std::move(loops);
  }
  new_header = location_map.at(header);

  its_transition_infot enter;
  enter.source = entry;
  enter.target = new_header;
  enter.update = copy_in;
  enter.function = its.function;
  enter.source_location = its.location(header).source_location;
  result.add_transition(std::move(enter));

  for(const auto &t : its.transitions())
  {
    const auto source = location_map.find(t.source);
    if(source == location_map.end())
      continue;
    its_transition_infot copy = t;
    copy.source = source->second;
    const auto target = location_map.find(t.target);
    copy.target = target == location_map.end() ? exit_location : target->second;
    result.add_transition(std::move(copy));
  }
  return result;
}

/// Adds the names of the symbols occurring in \p bound to \p dest.
void collect_symbols(const bound_exprt &bound, std::set<irep_idt> &dest)
{
  if(bound.is_infinity())
    return;
  for(const auto &term : bound.polynomial())
  {
    for(const auto &factor : term.first)
    {
      if(factor.first.kind() == bound_factort::kindt::SYMBOL)
        dest.insert(factor.first.name());
      for(const auto &op : factor.first.operands())
        collect_symbols(op, dest);
    }
  }
}

/// The symbols of \p symbols that occur in one of \p bounds.
bound_symbolst used_symbols(
  const bound_symbolst &symbols,
  const std::vector<bound_exprt> &bounds)
{
  std::set<irep_idt> names;
  for(const auto &b : bounds)
    collect_symbols(b, names);
  bound_symbolst result;
  for(const auto &s : symbols)
  {
    if(names.count(s.first) != 0)
      result.insert(s);
  }
  return result;
}

/// Precision losses of transition \p t, by kind.
void collect_losses(
  const itst &its,
  its_transitiont t,
  std::map<std::string, std::size_t> &dest)
{
  for(const auto &reason : its.transition(t).dropped_conditions)
  {
    if(reason.is_precision_loss())
      ++dest[to_string(reason.kind)];
  }
  for(const its_vart v : its.temporaries_of(t))
  {
    const auto &reason = its.variable(v).reason;
    if(reason.has_value() && reason->is_precision_loss())
      ++dest[to_string(reason->kind)];
  }
}

std::string reason_for(const its_analysist &analysis, std::size_t set)
{
  if(analysis.too_large)
    return "the difference constraint program is too large";
  if(analysis.missing_local_bound[set])
  {
    return "no local bound: no norm decreases on every cycle through a "
           "back edge (no ranking function found)";
  }
  return "a local bound is not bounded in the inputs: it is reset to, or "
         "incremented by, a value without a bound";
}

/// The bounds of both variants of analyse_its, with and without
/// contextualization.
struct combined_analysist
{
  /// per requested set: the minimum of the bounds of both variants
  std::vector<bound_exprt> bounds;
  /// per requested set: why there is no bound, if there is none
  std::vector<std::string> reasons;
  bound_symbolst symbols;
  std::string debug;
  bool stratifiable = true;
  std::size_t norms = 0;
  std::size_t dcp_variables = 0;
  std::size_t dcp_constraints = 0;
  std::size_t solver_queries = 0;
  std::size_t sat_calls = 0;
  double abstraction_seconds = 0;
  double bound_seconds = 0;
};

/// Runs analyse_its without and, if enabled, small enough and before
/// \p deadline, with contextualization. Both are sound, and neither is
/// always more precise: contextualization separates the contexts of a
/// location, but the greedy choices of norms and local bounds can turn out
/// worse on the larger DCP.
combined_analysist analyse_variants(
  const itst &its,
  const std::vector<std::vector<its_transitiont>> &wanted,
  const loop_bound_optionst &options,
  const std::optional<clockt::time_point> &deadline,
  message_handlert &message_handler)
{
  combined_analysist result;
  std::vector<its_analysist> variants;
  variants.push_back(analyse_its(its, wanted, options, false, message_handler));
  if(
    options.contextualize &&
    (!deadline.has_value() || clockt::now() < *deadline))
  {
    its_analysist refined =
      analyse_its(its, wanted, options, true, message_handler);
    if(refined.contextualized)
      variants.push_back(std::move(refined));
  }

  for(std::size_t i = 0; i < wanted.size(); ++i)
  {
    std::vector<bound_exprt> bounds;
    for(const auto &v : variants)
      bounds.push_back(v.bounds[i]);
    result.bounds.push_back(tightest(bounds));
    result.reasons.push_back(
      result.bounds.back().is_infinity() ? reason_for(variants.front(), i)
                                         : std::string{});
  }

  for(const auto &v : variants)
  {
    const bound_symbolst symbols = symbols_of(v, its);
    result.symbols.insert(symbols.begin(), symbols.end());
    if(!v.debug.empty())
    {
      result.debug +=
        v.contextualized ? "// contextualized\n" : "// not contextualized\n";
      result.debug += v.debug;
    }
    result.stratifiable = result.stratifiable && v.stratifiable;
    result.norms += v.abstraction.statistics.norms;
    result.dcp_variables += v.abstraction.dcp.variables().size();
    result.dcp_constraints += v.abstraction.statistics.constraints;
    result.solver_queries += v.abstraction.statistics.solver.queries;
    result.sat_calls += v.abstraction.statistics.solver.sat_calls;
    result.abstraction_seconds += v.abstraction_seconds;
    result.bound_seconds += v.bound_seconds;
  }
  return result;
}

/// Pretty name of an assumption category.
std::string category_of(its_side_conditiont::kindt kind)
{
  return to_string(kind);
}
} // namespace

loop_bound_analysist::loop_bound_analysist(
  const goto_modelt &goto_model,
  loop_bound_optionst options,
  message_handlert &message_handler)
  : goto_model(goto_model),
    options(std::move(options)),
    message_handler(message_handler)
{
}

loop_bound_analysist::~loop_bound_analysist() = default;

const function_boundst &loop_bound_analysist::analyse(const irep_idt &function)
{
  const auto cached = cache.find(function);
  if(cached != cache.end())
    return cached->second;

  const auto start = clockt::now();
  function_boundst &result = cache[function];
  result.function = function;
  // the limit of options.max_seconds
  std::optional<clockt::time_point> limit;
  if(options.max_seconds > 0)
  {
    limit = start + std::chrono::duration_cast<clockt::duration>(
                      std::chrono::duration<double>(options.max_seconds));
  }
  auto out_of_time = [&limit]()
  { return limit.has_value() && clockt::now() >= *limit; };
  auto give_up = [&]() -> const function_boundst &
  {
    std::ostringstream limit_text;
    limit_text << options.max_seconds;
    result.error = "the loop bound analysis of the function took more than " +
                   limit_text.str() + " seconds";
    result.loops.clear();
    result.cost = bound_exprt::infinity();
    result.statistics.seconds = seconds_since(start);
    return result;
  };

  const auto f = goto_model.goto_functions.function_map.find(function);
  PRECONDITION(f != goto_model.goto_functions.function_map.end());
  PRECONDITION(f->second.body_available());
  const goto_programt &original = f->second.body;

  // the headers of the loops (targets of backward jumps) by position, and
  // the ids of the backward jumps
  std::map<std::size_t, std::vector<irep_idt>> loop_ids;
  {
    std::map<const goto_programt::instructiont *, std::size_t> position;
    std::size_t index = 0;
    for(const auto &instruction : original.instructions)
      position.emplace(&instruction, index++);
    for(const auto &instruction : original.instructions)
    {
      if(instruction.is_backwards_goto())
      {
        loop_ids[position.at(&*instruction.get_target())].push_back(
          goto_programt::loop_id(function, instruction));
      }
    }
  }

  // translate, after inlining in a private copy of the model
  const goto_modelt *model = &goto_model;
  std::map<unsigned, std::size_t> header_by_location_number;
  if(options.inline_limit > 0)
  {
    if(!working_copy)
    {
      working_copy = std::make_unique<goto_modelt>();
      working_copy->symbol_table = goto_model.symbol_table;
      working_copy->goto_functions.copy_from(goto_model.goto_functions);
      working_copy->goto_functions.update();
    }
    goto_programt &body =
      working_copy->goto_functions.function_map.at(function).body;
    std::map<std::size_t, goto_programt::targett> headers;
    std::size_t index = 0;
    for(auto it = body.instructions.begin(); it != body.instructions.end();
        ++it, ++index)
    {
      if(loop_ids.count(index) != 0)
        headers.emplace(index, it);
    }
    its_inline_callees(
      *working_copy, function, options.inline_limit, message_handler);
    working_copy->goto_functions.update();
    messaget{message_handler}.debug()
      << "loop bounds of " << function << ": " << body.instructions.size()
      << " instructions after inlining (" << original.instructions.size()
      << " before)" << messaget::eom;
    for(const auto &h : headers)
      header_by_location_number.emplace(h.second->location_number, h.first);
    model = working_copy.get();
  }
  else
  {
    std::size_t index = 0;
    for(auto it = original.instructions.begin();
        it != original.instructions.end();
        ++it, ++index)
    {
      if(loop_ids.count(index) != 0)
        header_by_location_number.emplace(it->location_number, index);
    }
  }

  const std::size_t size =
    model->goto_functions.function_map.at(function).body.instructions.size();
  if(options.max_instructions > 0 && size > options.max_instructions)
  {
    result.error = "more than " + std::to_string(options.max_instructions) +
                   " instructions after inlining (" + std::to_string(size) +
                   ")";
    result.cost = bound_exprt::infinity();
    result.statistics.seconds = seconds_since(start);
    return result;
  }

  if(out_of_time())
    return give_up();

  std::optional<itst> its;
  auto phase = clockt::now();
  try
  {
    // the write summaries of all functions, computed once; inlining does
    // not change what a function writes
    if(!context)
      context = std::make_unique<its_translation_contextt>(goto_model);
    if(out_of_time())
      return give_up();
    // the translation stops at the limit, too
    goto_to_its_optionst its_options = options.its;
    if(limit.has_value())
    {
      const double left =
        std::chrono::duration<double>(*limit - clockt::now()).count();
      if(its_options.max_seconds <= 0 || left < its_options.max_seconds)
        its_options.max_seconds = left;
    }
    its = goto_to_its(*model, function, its_options, *context, message_handler);
  }
  catch(const analysis_exceptiont &e)
  {
    result.error = e.what();
    result.cost = bound_exprt::infinity();
    result.statistics.seconds = seconds_since(start);
    return result;
  }
  result.statistics.its_seconds = seconds_since(phase);
  result.statistics.its_locations = its->locations().size();
  result.statistics.its_transitions = its->transitions().size();

  // the loops; for each, the back edges and the iteration starts
  std::vector<its_locationt> headers;
  std::vector<std::vector<its_transitiont>> wanted;
  for(its_locationt l = 0; l < its->locations().size(); ++l)
  {
    if(its->location(l).kind != its_location_infot::kindt::LOOP_HEADER)
      continue;
    headers.push_back(l);
    wanted.push_back(back_edges(*its, l));
    wanted.push_back(iteration_starts(*its, l));
  }

  if(out_of_time())
    return give_up();

  std::optional<clockt::time_point> deadline;
  if(options.time_budget_seconds > 0)
  {
    deadline =
      start + std::chrono::duration_cast<clockt::duration>(
                std::chrono::duration<double>(options.time_budget_seconds));
  }
  // the optional parts stop at the limit, too
  if(limit.has_value() && (!deadline.has_value() || *limit < *deadline))
    deadline = limit;
  // the solver queries stop at the limit
  loop_bound_optionst limited = options;
  limited.abstraction.deadline = limit;
  // without loops, there is nothing to bound
  combined_analysist analysis;
  try
  {
    if(!headers.empty())
      analysis =
        analyse_variants(*its, wanted, limited, deadline, message_handler);
  }
  catch(const analysis_exceptiont &)
  {
    return give_up();
  }
  if(out_of_time())
    return give_up();
  result.statistics.abstraction_seconds = analysis.abstraction_seconds;
  result.statistics.bound_seconds = analysis.bound_seconds;
  result.statistics.norms = analysis.norms;
  result.statistics.dcp_variables = analysis.dcp_variables;
  result.statistics.dcp_constraints = analysis.dcp_constraints;
  result.statistics.solver_queries = analysis.solver_queries;
  result.statistics.sat_calls = analysis.sat_calls;
  result.statistics.stratifiable = analysis.stratifiable;
  result.symbols = analysis.symbols;
  result.dcp = analysis.debug;

  std::set<bound_assumptiont> all_assumptions;
  for(std::size_t loop_index = 0; loop_index < headers.size(); ++loop_index)
  {
    const its_locationt h = headers[loop_index];
    loop_boundt loop;
    loop.function = function;
    const its_location_infot &info = its->location(h);
    loop.source_location = info.source_location;
    if(info.goto_location_number.has_value())
    {
      const auto it =
        header_by_location_number.find(*info.goto_location_number);
      if(it != header_by_location_number.end())
      {
        loop.header_index = it->second;
        loop.loop_ids = loop_ids.at(it->second);
      }
    }

    loop.bound = tighter(
      analysis.bounds[2 * loop_index], analysis.bounds[2 * loop_index + 1]);

    // assumptions and precision losses of the transitions reaching the loop
    const std::set<its_locationt> before = reaching(*its, h);
    std::set<bound_assumptiont> assumptions;
    for(its_transitiont t = 0; t < its->transitions().size(); ++t)
    {
      const auto &transition = its->transition(t);
      if(before.count(transition.target) == 0)
        continue;
      collect_losses(*its, t, loop.losses);
      const bool inside =
        info.loops.count(h) != 0 &&
        its->location(transition.source).loops.count(h) != 0 &&
        its->location(transition.target).loops.count(h) != 0;
      if(inside && !its->is_exact(t))
        loop.exact = false;
      for(const auto &side : transition.side_conditions)
      {
        bound_assumptiont a;
        a.kind = bound_assumptiont::kindt::SIDE_CONDITION;
        a.category = category_of(side.kind);
        a.description =
          side.constraint.to_string([&its](its_vart v)
                                    { return its->variable_name(v); }) +
          " (" + side.description + ")";
        a.source_location = side.source_location;
        a.goto_location_number = side.goto_location_number;
        assumptions.insert(a);
      }
      for(const auto &memory : transition.assumptions)
      {
        bound_assumptiont a;
        a.kind = bound_assumptiont::kindt::MEMORY;
        a.category = to_string(memory.kind);
        a.description = memory.description;
        a.source_location = memory.source_location;
        a.goto_location_number = memory.goto_location_number;
        assumptions.insert(a);
      }
    }
    for(const auto &reason : its->loop_control_losses(h))
      loop.control_losses.push_back(reason);
    if(options.complete_runs_only)
    {
      bound_assumptiont a;
      a.kind = bound_assumptiont::kindt::COMPLETE_RUNS;
      a.category = "complete runs";
      a.description =
        "the bound holds for runs that return from " + id2string(function);
      assumptions.insert(a);
    }
    loop.assumptions.assign(assumptions.begin(), assumptions.end());
    all_assumptions.insert(assumptions.begin(), assumptions.end());
    if(!loop.is_bounded())
      loop.reason = analysis.reasons[2 * loop_index];

    if(
      options.per_entry_bounds &&
      (!deadline.has_value() || clockt::now() < *deadline))
    {
      its_locationt new_header = 0;
      const itst sub = loop_its(*its, h, new_header);
      combined_analysist sub_analysis;
      try
      {
        sub_analysis = analyse_variants(
          sub,
          {back_edges(sub, new_header), iteration_starts(sub, new_header)},
          limited,
          deadline,
          message_handler);
      }
      catch(const analysis_exceptiont &)
      {
        return give_up();
      }
      loop.per_entry_bound =
        tighter(sub_analysis.bounds[0], sub_analysis.bounds[1]);
      loop.per_entry_symbols =
        used_symbols(sub_analysis.symbols, {*loop.per_entry_bound});
      loop.per_entry_dcp = sub_analysis.debug;
      result.statistics.solver_queries += sub_analysis.solver_queries;
      result.statistics.sat_calls += sub_analysis.sat_calls;
      if(out_of_time())
        return give_up();
    }

    result.loops.push_back(std::move(loop));
  }

  result.cost = bound_exprt{};
  std::vector<bound_exprt> bounds;
  for(const auto &loop : result.loops)
  {
    result.cost += loop.bound;
    bounds.push_back(loop.bound);
  }
  bounds.push_back(result.cost);
  result.symbols = used_symbols(result.symbols, bounds);
  result.assumptions.assign(all_assumptions.begin(), all_assumptions.end());
  result.statistics.seconds = seconds_since(start);
  return result;
}

const loop_boundt *loop_bound_analysist::loop_bound(
  const irep_idt &function,
  goto_programt::const_targett loop_header)
{
  const function_boundst &result = analyse(function);
  if(!result.error.empty())
    return nullptr;
  if(loop_header->is_backwards_goto())
    loop_header = loop_header->get_target();
  const goto_programt &body =
    goto_model.goto_functions.function_map.at(function).body;
  const std::size_t index = static_cast<std::size_t>(
    std::distance(body.instructions.begin(), loop_header));
  for(const auto &loop : result.loops)
  {
    if(loop.header_index == index && !loop.loop_ids.empty())
      return &loop;
  }
  return nullptr;
}

/// \return max(\p a, \p b) as a conditional expression
static exprt max_expr(const exprt &a, const exprt &b)
{
  return if_exprt{binary_relation_exprt{a, ID_ge, b}, a, b};
}

/// \return min(\p a, \p b) as a conditional expression
static exprt min_expr(const exprt &a, const exprt &b)
{
  return if_exprt{binary_relation_exprt{a, ID_le, b}, a, b};
}

static std::optional<exprt>
factor_to_expr(const bound_factort &factor, const bound_symbolst &symbols)
{
  const integer_typet integer;
  switch(factor.kind())
  {
  case bound_factort::kindt::SYMBOL:
  {
    const auto it = symbols.find(factor.name());
    if(it == symbols.end() || it->second.value.is_nil())
      return {};
    return max_expr(it->second.value, from_integer(0, integer));
  }
  case bound_factort::kindt::MAX:
  case bound_factort::kindt::MIN:
  {
    std::optional<exprt> result;
    for(const auto &op : factor.operands())
    {
      const auto e = bound_to_expr(op, symbols);
      if(!e.has_value())
        return {};
      if(!result.has_value())
        result = *e;
      else if(factor.kind() == bound_factort::kindt::MAX)
        result = max_expr(*result, *e);
      else
        result = min_expr(*result, *e);
    }
    return result;
  }
  case bound_factort::kindt::FLOOR_DIV:
  {
    // the dividend is non-negative, so truncating division is floor
    const auto e = bound_to_expr(factor.operands().front(), symbols);
    if(!e.has_value())
      return {};
    return exprt{div_exprt{*e, from_integer(factor.divisor(), integer)}};
  }
  }
  UNREACHABLE;
}

std::optional<exprt>
bound_to_expr(const bound_exprt &bound, const bound_symbolst &symbols)
{
  if(bound.is_infinity())
    return {};
  const integer_typet integer;
  std::optional<exprt> sum;
  for(const auto &term : bound.polynomial())
  {
    exprt product = from_integer(term.second, integer);
    for(const auto &factor : term.first)
    {
      const auto f = factor_to_expr(factor.first, symbols);
      if(!f.has_value())
        return {};
      for(std::size_t i = 0; i < factor.second; ++i)
        product = mult_exprt{product, *f};
    }
    sum = sum.has_value() ? exprt{plus_exprt{*sum, product}} : product;
  }
  return sum.has_value() ? *sum : from_integer(0, integer);
}

/// The symbols of \p symbols whose name does not show their norm.
static std::vector<const bound_symbolt *>
nontrivial_symbols(const bound_symbolst &symbols)
{
  std::vector<const bound_symbolt *> result;
  for(const auto &s : symbols)
  {
    const std::string &name = id2string(s.first);
    if(
      name != s.second.norm && name != "(" + s.second.norm + ")" &&
      name != "max(" + s.second.norm + ", 0)")
    {
      result.push_back(&s.second);
    }
  }
  return result;
}

static void output_symbols(
  std::ostream &out,
  const bound_symbolst &symbols,
  const std::string &indent,
  const std::string &heading)
{
  const auto shown = nontrivial_symbols(symbols);
  if(shown.empty())
    return;
  if(!heading.empty())
    out << indent << heading << '\n';
  for(const bound_symbolt *s : shown)
    out << indent << "  " << s->name << " = max(" << s->norm << ", 0)\n";
}

/// \return " at file:line" for \p location, or an empty string
static std::string at(const source_locationt &location)
{
  if(location.get_file().empty())
    return {};
  return " at " + id2string(location.get_file()) + ":" +
         id2string(location.get_line());
}

void output_function_bounds(std::ostream &out, const function_boundst &result)
{
  out << "Loop bounds of function " << result.function << '\n';
  if(!result.error.empty())
  {
    out << "  not analysed: " << result.error << '\n';
    return;
  }
  for(const auto &loop : result.loops)
  {
    out << "  loop";
    for(const auto &id : loop.loop_ids)
      out << ' ' << id;
    out << " at " << loop.source_location.as_string() << '\n';
    out << "    bound: " << loop.bound << " [" << complexity_class(loop.bound)
        << "]\n";
    if(!loop.reason.empty())
      out << "    reason: " << loop.reason << '\n';
    if(loop.per_entry_bound.has_value())
    {
      out << "    per entry: " << *loop.per_entry_bound << " ["
          << complexity_class(*loop.per_entry_bound)
          << "], over the values at loop entry\n";
      output_symbols(out, loop.per_entry_symbols, "    ", "");
      if(!loop.per_entry_dcp.empty())
        out << loop.per_entry_dcp;
    }
    if(!loop.losses.empty())
    {
      out << "    precision losses:";
      for(const auto &l : loop.losses)
        out << ' ' << l.first << " (" << l.second << ")";
      out << '\n';
    }
    if(!loop.is_bounded() && !loop.control_losses.empty())
    {
      out << "    control losses:\n";
      for(const auto &reason : loop.control_losses)
      {
        out << "      " << to_string(reason.kind) << ": " << reason.description
            << at(reason.source_location) << '\n';
      }
    }
  }
  out << "  cost (back edges): " << result.cost << " ["
      << complexity_class(result.cost) << "]\n";
  output_symbols(
    out, result.symbols, "  ", "symbols (values at function entry):");
  if(!result.assumptions.empty())
  {
    out << "  assumptions:\n";
    for(const auto &a : result.assumptions)
    {
      out << "    " << a.category << ": " << a.description
          << at(a.source_location) << '\n';
    }
  }
  if(!result.dcp.empty())
    out << "  difference constraint program:\n" << result.dcp;
}

static json_objectt bound_json(const bound_exprt &bound)
{
  json_objectt result;
  result["bounded"] = jsont::json_boolean(!bound.is_infinity());
  result["bound"] = json_stringt{bound.to_string()};
  result["class"] = json_stringt{complexity_class(bound)};
  return result;
}

static json_arrayt symbols_json(const bound_symbolst &symbols)
{
  json_arrayt result;
  for(const auto &s : symbols)
  {
    json_objectt symbol;
    symbol["name"] = json_stringt{s.first};
    symbol["norm"] = json_stringt{s.second.norm};
    result.push_back(std::move(symbol));
  }
  return result;
}

static json_arrayt
assumptions_json(const std::vector<bound_assumptiont> &assumptions)
{
  json_arrayt result;
  for(const auto &a : assumptions)
  {
    json_objectt assumption;
    assumption["kind"] = json_stringt{a.category};
    assumption["description"] = json_stringt{a.description};
    if(a.source_location.is_not_nil())
      assumption["sourceLocation"] = json(a.source_location);
    result.push_back(std::move(assumption));
  }
  return result;
}

json_objectt to_json(const function_boundst &result)
{
  json_objectt json_result;
  json_result["function"] = json_stringt{result.function};
  if(!result.error.empty())
  {
    json_result["analysed"] = jsont::json_boolean(false);
    json_result["error"] = json_stringt{result.error};
    return json_result;
  }
  json_result["analysed"] = jsont::json_boolean(true);

  json_arrayt &loops = json_result["loops"].make_array();
  for(const auto &loop : result.loops)
  {
    json_objectt l = bound_json(loop.bound);
    json_arrayt &ids = l["loopIds"].make_array();
    for(const auto &id : loop.loop_ids)
      ids.push_back(json_stringt{id});
    l["sourceLocation"] = json(loop.source_location);
    if(!loop.reason.empty())
      l["reason"] = json_stringt{loop.reason};
    if(loop.per_entry_bound.has_value())
    {
      json_objectt per_entry = bound_json(*loop.per_entry_bound);
      per_entry["symbols"] = symbols_json(loop.per_entry_symbols);
      l["perEntry"] = std::move(per_entry);
    }
    l["exact"] = jsont::json_boolean(loop.exact);
    json_arrayt &control_losses = l["controlLosses"].make_array();
    for(const auto &reason : loop.control_losses)
    {
      json_objectt loss;
      loss["kind"] = json_stringt{to_string(reason.kind)};
      loss["description"] = json_stringt{reason.description};
      if(reason.source_location.is_not_nil())
        loss["sourceLocation"] = json(reason.source_location);
      control_losses.push_back(std::move(loss));
    }
    json_objectt &losses = l["precisionLosses"].make_object();
    for(const auto &loss : loop.losses)
      losses[loss.first] = json_numbert{std::to_string(loss.second)};
    l["assumptions"] = assumptions_json(loop.assumptions);
    loops.push_back(std::move(l));
  }

  json_result["cost"] = bound_json(result.cost);
  json_result["symbols"] = symbols_json(result.symbols);
  json_result["assumptions"] = assumptions_json(result.assumptions);
  if(!result.dcp.empty())
    json_result["dcp"] = json_stringt{result.dcp};

  const function_bound_statisticst &s = result.statistics;
  json_objectt &statistics = json_result["statistics"].make_object();
  statistics["itsLocations"] = json_numbert{std::to_string(s.its_locations)};
  statistics["itsTransitions"] =
    json_numbert{std::to_string(s.its_transitions)};
  statistics["norms"] = json_numbert{std::to_string(s.norms)};
  statistics["dcpVariables"] = json_numbert{std::to_string(s.dcp_variables)};
  statistics["dcpConstraints"] =
    json_numbert{std::to_string(s.dcp_constraints)};
  statistics["solverQueries"] = json_numbert{std::to_string(s.solver_queries)};
  statistics["satCalls"] = json_numbert{std::to_string(s.sat_calls)};
  statistics["stratifiable"] = jsont::json_boolean(s.stratifiable);
  statistics["seconds"] = json_numbert{std::to_string(s.seconds)};
  statistics["itsSeconds"] = json_numbert{std::to_string(s.its_seconds)};
  statistics["abstractionSeconds"] =
    json_numbert{std::to_string(s.abstraction_seconds)};
  statistics["boundSeconds"] = json_numbert{std::to_string(s.bound_seconds)};
  return json_result;
}
