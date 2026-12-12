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
#include <util/config.h>
#include <util/decimal_float_bv.h>
#include <util/exception_utils.h>
#include <util/find_symbols.h>
#include <util/mathematical_types.h>
#include <util/message.h>
#include <util/namespace.h>
#include <util/pointer_expr.h>
#include <util/pointer_offset_size.h>
#include <util/simplify_expr.h>
#include <util/std_code.h>
#include <util/std_expr.h>

#include <goto-programs/goto_model.h>

#include <langapi/language_util.h>

#include <algorithm>
#include <chrono>
#include <limits>
#include <sstream>
#include <unordered_map>
#include <vector>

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
  /// polynomial over the pre-state; mutable, as reading a variable that
  /// became unknown (see havocked) creates its temporary
  mutable std::map<its_vart, its_polynomialt> values;
  /// The variables that became unknown on the path, with the reason; a
  /// temporary for the new value is created when the variable is read, or
  /// at the end of the path
  mutable std::map<its_vart, its_reasont> havocked;
  mutable its_conjunctiont guard;
  /// Assumptions made on the path; mutable, as evaluating an expression
  /// may add one
  mutable std::set<its_assumptiont> assumptions;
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

/// \return the constant 0 of \p type, with which a value of \p type is
///   compared when it is converted to a truth value (x != 0), or nothing
///   if \p type has none here (such as complex types). from_integer does
///   not take enumeration tag types, the types of C enumerations: their 0
///   is that of the enumeration type, with the tag type, as is_not_zero
///   makes it for the C front end.
std::optional<exprt> zero_of_type(const typet &type, const namespacet &ns)
{
  const irep_idt &id = type.id();
  if(id == ID_c_enum_tag)
  {
    exprt zero = from_integer(0, ns.follow_tag(to_c_enum_tag_type(type)));
    zero.type() = type;
    return zero;
  }
  if(
    id == ID_signedbv || id == ID_unsignedbv || id == ID_bv ||
    id == ID_c_enum || id == ID_c_bool || id == ID_bool ||
    id == ID_c_bit_field || id == ID_pointer || id == ID_floatbv ||
    id == ID_fixedbv || id == ID_integer || id == ID_natural ||
    id == ID_rational || id == ID_real)
  {
    return from_integer(0, type);
  }
  return {};
}

/// Thrown internally when an expression produces too many cases.
struct case_limit_exceededt
{
};

/// What a tracked variable (a GOTO symbol or a memory location) stands
/// for.
struct tracked_infot
{
  /// The symbol, or the normalised lvalue of the location
  exprt lvalue;
  /// The decomposition of lvalue
  its_lvalue_patht path;
  /// The tracked locations whose access path goes through this variable
  /// as the pointer to their root object
  std::vector<its_vart> dependents;
};

/// The writes of one instruction: the tracked variables they may modify.
struct instruction_effectst
{
  struct modificationt
  {
    its_vart variable;
    /// What may modify the variable
    std::string description;
    /// Whether the new value is an output of the environment (errno or
    /// optarg set by a library function) rather than a precision loss
    bool environment;
  };
  std::vector<modificationt> modified;
  /// NO_ALIAS assumptions that exclude further variables
  std::vector<its_assumptiont> assumptions;
};

class goto_to_its_convertert
{
public:
  goto_to_its_convertert(
    const goto_modelt &goto_model,
    const irep_idt &function,
    const goto_to_its_optionst &options,
    const its_translation_contextt &context,
    message_handlert &message_handler)
    : goto_model(goto_model),
      ns(goto_model.symbol_table),
      function(function),
      options(options),
      context(context),
      log(message_handler),
      body(get_body(goto_model, function)),
      points_to(
        body,
        goto_model.goto_functions.function_map.at(function)
          .parameter_identifiers,
        goto_model.goto_functions,
        ns,
        context.facts,
        options.assume_no_alias)
  {
    if(options.assume_no_alias)
    {
      sound_points_to = std::make_unique<its_points_tot>(
        body,
        goto_model.goto_functions.function_map.at(function)
          .parameter_identifiers,
        goto_model.goto_functions,
        ns,
        context.facts,
        false);
    }
  }

  itst operator()();

private:
  const goto_modelt &goto_model;
  const namespacet ns;
  const irep_idt function;
  const goto_to_its_optionst &options;
  const its_translation_contextt &context;
  messaget log;
  const goto_programt &body;
  /// The points-to analysis of the function, with the NO_ALIAS assumption
  /// if requested
  const its_points_tot points_to;
  /// Without the NO_ALIAS assumption, if points_to makes it
  std::unique_ptr<its_points_tot> sound_points_to;

  itst its;
  /// ITS variable of each tracked GOTO symbol
  std::map<irep_idt, its_vart> tracked;
  /// ITS variable of each tracked memory location (normalised lvalue)
  std::map<exprt, its_vart> tracked_locations;
  /// Tracked locations rooted at (a member or element of) a variable
  std::map<irep_idt, std::vector<its_vart>> locations_of_symbol;
  /// The variable for the errno object, if it is accessed
  std::optional<its_vart> errno_variable;
  /// For pointer variables p whose target is tested for zero, the
  /// terminator variable `term(p)`: the address of the first zero element at
  /// or after p in p's object, or the end of the object if there is none
  std::map<its_vart, its_vart> terminators;
  /// What each tracked variable stands for
  std::map<its_vart, tracked_infot> tracked_infos;
  /// Ghost variables holding the address of a variable, a string literal or
  /// a function
  std::map<exprt, its_vart> address_ghosts;
  /// The writes of each instruction, by location number
  std::map<unsigned, instruction_effectst> effects_cache;
  /// Names of ITS variables in use
  std::set<std::string> used_names;
  /// The tracked variables whose value may reach a condition of the
  /// function (an over-approximation of the variables that slicing keeps)
  std::set<its_vart> relevant;
  /// Tracked parameters, variables with static lifetime, and locations
  /// reached from them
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
  void collect_locations();
  void collect_terminators();
  /// If \p expr is `*p` (possibly converted) for a pointer variable p with a
  /// terminator variable, returns p
  std::optional<its_vart> terminated_pointer(const exprt &expr) const;
  /// If \p pointer is `q + k` or `q` for a pointer variable q with a
  /// terminator variable and a constant k >= 0 (in bytes), and q has the
  /// element size of \p target, returns q and k
  std::optional<std::pair<its_vart, mp_integer>>
  terminated_base(const exprt &pointer, its_vart target) const;
  /// Updates the terminator variable of \p p after an assignment of the
  /// value \p value to p, splitting \p state into \p dest. \p source is
  /// the value of q and of its terminator before the assignment if the
  /// right-hand side is `q + k` (terminated_base).
  void update_terminator(
    path_statet state,
    its_vart p,
    const std::optional<std::pair<its_polynomialt, its_polynomialt>> &source,
    const its_polynomialt &value,
    std::vector<path_statet> &dest);
  std::string unique_name(const std::string &base);
  /// The tracked variables occurring in \p expr
  std::set<its_vart> tracked_variables_in(const exprt &expr) const;
  void compute_relevant();
  /// Whether the write \p write may only modify \p v by violating the
  /// strict-aliasing rule (C11 6.5p7)
  bool
  excluded_by_strict_aliasing(const its_memory_writet &write, its_vart v) const;

  bool is_tracked_type(const typet &type) const;
  its_intervalt type_range(const typet &type) const;
  bool is_tracked_symbol(const symbolt &symbol) const;
  /// Whether the normalised lvalue \p lvalue can be a tracked location,
  /// given the locations tracked so far; sets \p path and \p base
  bool is_trackable_location(
    const exprt &lvalue,
    its_lvalue_patht &path,
    std::optional<its_vart> &base) const;
  /// Whether the location \p lvalue is reached from a parameter or a
  /// variable of static lifetime
  bool is_input_location(const exprt &lvalue) const;

  // memory
  /// \return the tracked variable for \p lvalue (normalised), if any
  std::optional<its_vart> tracked_variable(const exprt &lvalue) const;
  const instruction_effectst &effects(targett instruction);
  /// Sets the value of \p v on the path, and makes the locations that
  /// depend on v unknown.
  void set_value(
    path_statet &state,
    its_vart v,
    const its_polynomialt &value,
    bool dependents = true);
  /// Makes \p v (and the locations that depend on it) unknown on the
  /// path, with a temporary of reason \p reason created on demand.
  void havoc(path_statet &state, its_vart v, its_reasont reason) const;
  void havoc_dependents(path_statet &state, its_vart v) const;
  /// Makes the variables that the writes of the current instruction may
  /// modify unknown, except \p except.
  void apply_effects(
    path_statet &state,
    its_reasont::kindt kind,
    std::optional<its_vart> except);
  /// Creates the temporary of a variable that became unknown.
  void materialise(const path_statet &state, its_vart v);
  void add_assumption(
    const path_statet &state,
    its_assumptiont::kindt kind,
    const std::string &description,
    std::set<its_vart> variables) const;
  /// Records that the write to \p lhs stays within its object, if it is a
  /// write through a pointer or at an index that may be out of bounds (see
  /// its_assumptiont::all_variables).
  void add_write_assumption(const path_statet &state, const exprt &lhs) const;
  its_vart address_ghost(const exprt &object);
  std::optional<mp_integer> element_size(const typet &pointer_type) const;

  // path enumeration
  void add_cut_point(targett t, its_location_infot::kindt kind);
  /// Enumerates the paths from every location; stops at the first location
  /// with more than \p limit paths and returns its instruction.
  std::optional<targett>
  enumerate_all(std::size_t limit, std::vector<found_transitiont> &dest);
  /// Enumerates all paths, adding auxiliary locations as needed.
  std::vector<found_transitiont> enumerate_paths();
  /// When the translation started.
  const std::chrono::steady_clock::time_point started =
    std::chrono::steady_clock::now();
  /// Throws an analysis_exceptiont if the translation has taken longer than
  /// options.max_seconds.
  void check_time() const;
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
  value_casest value_address(const exprt &object, const path_statet &state);
  value_casest
  value_pointer_arithmetic(const exprt &expr, const path_statet &state);
  value_casest value_arithmetic(const exprt &expr, const path_statet &state);
  value_casest value_typecast(const exprt &expr, const path_statet &state);
  value_casest value_division(const exprt &expr, const path_statet &state);
  value_casest value_shift(const exprt &expr, const path_statet &state);
  value_casest value_bitwise(const exprt &expr, const path_statet &state);
  /// The case \p operand (the value of x) with the value `x & mask`, for
  /// a non-negative \p mask, encoded with auxiliary variables for groups
  /// of bits (computed directly if x is a constant); empty if the
  /// constraints become infeasible
  std::optional<value_caset> mask_value(
    const value_caset &operand,
    const mp_integer &mask,
    const exprt &expr,
    const path_statet &state);
  value_casest value_of_condition(const exprt &expr, const path_statet &state);
  /// The quotient (or, with \p remainder, the remainder) of the division
  /// of each case of \p dividend by the positive \p divisor, rounding
  /// towards zero with \p truncate and towards minus infinity otherwise.
  /// Encoded with auxiliary variables `e = divisor * q + r`, or computed
  /// directly if the dividend is a constant.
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

  its_polynomialt current_value(its_vart v, const path_statet &state)
  {
    if(state.havocked.count(v) != 0)
      materialise(state, v);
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

namespace
{
/// The dominator tree of a function body, on the edges of
/// goto_programt::get_successors (as cfg_dominatorst): the immediate
/// dominators by the iterative algorithm of Cooper, Harvey and Kennedy ("A
/// Simple, Fast Dominance Algorithm", 2001), one entry per instruction.
/// cfg_dominatorst stores the set of all dominators of each instruction,
/// whose total size is quadratic in straight-line code: 27 GB for one
/// Rust function after inlining (rust-viability.md section 19.2).
class dominator_treet
{
public:
  explicit dominator_treet(const goto_programt &body)
  {
    forall_goto_program_instructions(it, body)
    {
      index.emplace(it->location_number, nodes.size());
      nodes.push_back(it);
    }
    const std::size_t n = nodes.size();
    if(n == 0)
      return;
    std::vector<std::vector<std::size_t>> successors(n), predecessors(n);
    for(std::size_t i = 0; i < n; ++i)
    {
      for(const auto &s : body.get_successors(nodes[i]))
      {
        const std::size_t j = index.at(s->location_number);
        successors[i].push_back(j);
        predecessors[j].push_back(i);
      }
    }
    // reverse postorder from the entry
    order.assign(n, none);
    std::vector<std::size_t> postorder;
    std::vector<std::size_t> next(n, 0);
    std::vector<bool> visited(n, false);
    std::vector<std::size_t> stack{0};
    visited[0] = true;
    while(!stack.empty())
    {
      const std::size_t i = stack.back();
      if(next[i] < successors[i].size())
      {
        const std::size_t j = successors[i][next[i]++];
        if(!visited[j])
        {
          visited[j] = true;
          stack.push_back(j);
        }
        continue;
      }
      postorder.push_back(i);
      stack.pop_back();
    }
    std::vector<std::size_t> rpo{postorder.rbegin(), postorder.rend()};
    for(std::size_t k = 0; k < rpo.size(); ++k)
      order[rpo[k]] = k;
    idom.assign(n, none);
    idom[0] = 0;
    for(bool changed = true; changed;)
    {
      changed = false;
      for(const std::size_t b : rpo)
      {
        if(b == 0)
          continue;
        std::size_t candidate = none;
        for(const std::size_t p : predecessors[b])
        {
          if(idom[p] == none)
            continue;
          candidate = candidate == none ? p : intersect(p, candidate);
        }
        if(candidate != none && idom[b] != candidate)
        {
          idom[b] = candidate;
          changed = true;
        }
      }
    }
  }

  /// \return true if \p a dominates \p b (every instruction that is
  ///   reachable from the entry dominates itself; an unreachable one is
  ///   dominated by nothing, as in cfg_dominatorst)
  bool dominates(targett a, targett b) const
  {
    const std::size_t i = index.at(a->location_number);
    std::size_t j = index.at(b->location_number);
    if(idom[j] == none || idom[i] == none)
      return false;
    while(j != i && j != 0)
      j = idom[j];
    return j == i;
  }

private:
  static constexpr std::size_t none = std::numeric_limits<std::size_t>::max();
  std::vector<goto_programt::const_targett> nodes;
  std::unordered_map<unsigned, std::size_t> index;
  std::vector<std::size_t> order;
  std::vector<std::size_t> idom;

  std::size_t intersect(std::size_t a, std::size_t b) const
  {
    while(a != b)
    {
      while(order[a] > order[b])
        a = idom[a];
      while(order[b] > order[a])
        b = idom[b];
    }
    return a;
  }
};
} // namespace

void goto_to_its_convertert::check_reducible_and_find_loops()
{
  const dominator_treet dominators{body};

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

/// Whether \p type is a binary or decimal floating-point type or a
/// fixed-point type, whose values the ITS does not represent.
static bool is_floating_point_type(const typet &type)
{
  return type.id() == ID_floatbv || type.id() == ID_fixedbv ||
         is_decimal_floating_point_type(type);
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
  if(id == ID_pointer)
    return options.track_memory;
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
  if(id == ID_pointer)
  {
    // addresses in a flat address space
    const std::size_t width = to_pointer_type(type).get_width();
    return its_intervalt{mp_integer{0}, power(2, width) - 1};
  }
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

/// \return the number of dereferences in \p expr
std::size_t dereferences(const exprt &expr)
{
  std::size_t n = 0;
  expr.visit_pre(
    [&n](const exprt &e)
    {
      if(e.id() == ID_dereference)
        ++n;
    });
  return n;
}

std::string goto_to_its_convertert::unique_name(const std::string &base)
{
  std::string candidate = base;
  for(std::size_t i = 2; !used_names.insert(candidate).second; ++i)
    candidate = base + "_" + std::to_string(i);
  return candidate;
}

void goto_to_its_convertert::collect_variables()
{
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

  for(const auto &identifier : order)
  {
    const symbolt &symbol = ns.lookup(identifier);
    its_variable_infot info;
    info.kind = its_variable_infot::kindt::PROGRAM;
    info.name = unique_name(
      id2string(symbol.base_name.empty() ? symbol.name : symbol.base_name));
    info.origin = identifier;
    info.expression = symbol.symbol_expr();
    info.range = type_range(symbol.type);
    const its_vart v = its.add_variable(info);
    tracked.emplace(identifier, v);
    tracked_infot &tracked_info = tracked_infos[v];
    tracked_info.lvalue = symbol.symbol_expr();
    tracked_info.path = *its_decompose_lvalue(tracked_info.lvalue, ns);
    if(symbol.is_parameter || symbol.is_static_lifetime)
      inputs.push_back(v);
  }

  if(options.track_memory)
  {
    collect_locations();
    collect_terminators();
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

std::set<its_vart>
goto_to_its_convertert::tracked_variables_in(const exprt &expr) const
{
  std::set<its_vart> result;
  expr.visit_pre(
    [this, &result](const exprt &e)
    {
      if(e.id() == ID_symbol)
      {
        auto it = tracked.find(to_symbol_expr(e).get_identifier());
        if(it != tracked.end())
          result.insert(it->second);
      }
      else if(
        options.track_memory &&
        (e.id() == ID_member || e.id() == ID_index || e.id() == ID_dereference))
      {
        auto it = tracked_locations.find(its_normalise_lvalue(e, ns));
        if(it != tracked_locations.end())
          result.insert(it->second);
      }
    });
  return result;
}

void goto_to_its_convertert::compute_relevant()
{
  // the values flowing into each tracked variable by assignments
  std::map<its_vart, std::set<its_vart>> sources;
  std::vector<its_vart> worklist;
  auto mark = [this, &worklist](its_vart v)
  {
    if(relevant.insert(v).second)
      worklist.push_back(v);
  };
  for(const auto &instruction : body.instructions)
  {
    if(
      (instruction.is_goto() || instruction.is_assume()) &&
      !instruction.condition().is_true())
    {
      for(const auto v : tracked_variables_in(instruction.condition()))
        mark(v);
      instruction.condition().visit_pre(
        [&](const exprt &e)
        {
          const auto p = terminated_pointer(e);
          if(p.has_value())
          {
            mark(*p);
            mark(terminators.at(*p));
          }
        });
    }
    else if(instruction.is_assign())
    {
      const exprt &lhs = instruction.assign_lhs();
      const auto target = tracked_variable(
        lhs.id() == ID_symbol ? lhs : its_normalise_lvalue(lhs, ns));
      if(target.has_value())
      {
        const auto vars = tracked_variables_in(instruction.assign_rhs());
        sources[*target].insert(vars.begin(), vars.end());
        // the terminator of the target derives from the one of the source
        auto z = terminators.find(*target);
        if(z != terminators.end())
        {
          sources[z->second].insert(*target);
          sources[z->second].insert(vars.begin(), vars.end());
          const auto base = terminated_base(instruction.assign_rhs(), *target);
          if(base.has_value())
            sources[z->second].insert(terminators.at(base->first));
        }
      }
    }
  }
  while(!worklist.empty())
  {
    const its_vart v = worklist.back();
    worklist.pop_back();
    auto it = sources.find(v);
    if(it != sources.end())
      for(const auto w : it->second)
        mark(w);
  }
}

std::optional<its_vart>
goto_to_its_convertert::terminated_pointer(const exprt &expr) const
{
  const exprt *e = &expr;
  while(e->id() == ID_typecast)
    e = &to_typecast_expr(*e).op();
  if(e->id() != ID_dereference)
    return {};
  const exprt &pointer = to_dereference_expr(*e).pointer();
  if(pointer.id() != ID_symbol)
    return {};
  const auto p = tracked_variable(pointer);
  if(!p.has_value() || terminators.count(*p) == 0)
    return {};
  return p;
}

std::optional<std::pair<its_vart, mp_integer>>
goto_to_its_convertert::terminated_base(const exprt &pointer, its_vart target)
  const
{
  const auto base = its_pointer_base(pointer, ns);
  if(!base.second.has_value() || *base.second < 0 || *base.second % 8 != 0)
    return {};
  if(base.first.id() != ID_symbol)
    return {};
  const auto q = tracked_variable(base.first);
  if(!q.has_value() || terminators.count(*q) == 0)
    return {};
  // the terminator is the first zero element of the pointer's element type
  const auto size = element_size(base.first.type());
  if(
    !size.has_value() ||
    size != element_size(tracked_infos.at(target).lvalue.type()))
  {
    return {};
  }
  return {{*q, *base.second / 8}};
}

void goto_to_its_convertert::collect_terminators()
{
  // pointer variables that move through an object: p = p + k, p++
  std::set<irep_idt> moving;
  for(const auto &instruction : body.instructions)
  {
    if(
      instruction.is_assign() && instruction.assign_lhs().id() == ID_symbol &&
      instruction.assign_lhs().type().id() == ID_pointer)
    {
      const auto base = its_pointer_base(instruction.assign_rhs(), ns);
      if(
        base.first == instruction.assign_lhs() &&
        base.second != std::optional<mp_integer>{0})
      {
        moving.insert(
          to_symbol_expr(instruction.assign_lhs()).get_identifier());
      }
    }
  }
  // and those that copy them, as in `while(*s++)`
  for(bool changed = true; changed;)
  {
    changed = false;
    for(const auto &instruction : body.instructions)
    {
      if(
        !instruction.is_assign() ||
        instruction.assign_lhs().id() != ID_symbol ||
        instruction.assign_lhs().type().id() != ID_pointer)
      {
        continue;
      }
      const auto base = its_pointer_base(instruction.assign_rhs(), ns);
      if(
        base.first.id() == ID_symbol &&
        moving.count(to_symbol_expr(base.first).get_identifier()) != 0)
      {
        changed |=
          moving
            .insert(to_symbol_expr(instruction.assign_lhs()).get_identifier())
            .second;
      }
    }
  }
  // moving pointer variables whose target is compared with a constant
  // (zero for a terminating zero element or null pointer)
  std::set<irep_idt> tested;
  auto is_constant = [this](const exprt &e)
  { return constant_value(e, ns).has_value(); };
  auto consider = [&](const exprt &e)
  {
    const exprt *d = &e;
    while(d->id() == ID_typecast)
      d = &to_typecast_expr(*d).op();
    if(d->id() != ID_dereference)
      return;
    const exprt &pointer = to_dereference_expr(*d).pointer();
    if(
      pointer.id() == ID_symbol && tracked_variable(pointer).has_value() &&
      is_tracked_type(d->type()) &&
      moving.count(to_symbol_expr(pointer).get_identifier()) != 0)
    {
      tested.insert(to_symbol_expr(pointer).get_identifier());
    }
  };
  for(const auto &instruction : body.instructions)
  {
    if(!instruction.is_goto() && !instruction.is_assume())
      continue;
    instruction.condition().visit_pre(
      [&](const exprt &e)
      {
        if(
          (e.id() == ID_equal || e.id() == ID_notequal || e.id() == ID_lt ||
           e.id() == ID_le || e.id() == ID_gt || e.id() == ID_ge) &&
          e.operands().size() == 2)
        {
          const auto &b = to_binary_expr(e);
          if(is_constant(b.op1()))
            consider(b.op0());
          else if(is_constant(b.op0()))
            consider(b.op1());
        }
      });
  }
  // and the pointer variables whose values they are derived from
  for(bool changed = true; changed;)
  {
    changed = false;
    for(const auto &instruction : body.instructions)
    {
      if(
        !instruction.is_assign() ||
        instruction.assign_lhs().id() != ID_symbol ||
        tested.count(
          to_symbol_expr(instruction.assign_lhs()).get_identifier()) == 0)
      {
        continue;
      }
      const auto base = its_pointer_base(instruction.assign_rhs(), ns);
      if(
        base.first.id() == ID_symbol && base.first.type().id() == ID_pointer &&
        tracked_variable(base.first).has_value())
      {
        changed |=
          tested.insert(to_symbol_expr(base.first).get_identifier()).second;
      }
    }
  }
  for(const auto &identifier : tested)
  {
    const its_vart p = tracked.at(identifier);
    its_variable_infot info;
    info.kind = its_variable_infot::kindt::PROGRAM;
    info.name = unique_name("term(" + its.variable_name(p) + ")");
    info.origin = identifier;
    info.range = its.range(p);
    const its_vart z = its.add_variable(info);
    terminators.emplace(p, z);
    // z depends on p, and on any write into p's object
    tracked_infot &tracked_info = tracked_infos[z];
    const exprt pointer = tracked_infos.at(p).lvalue;
    const typet &target = to_pointer_type(pointer.type()).base_type();
    tracked_info.lvalue = dereference_exprt{pointer};
    tracked_info.path.through_pointer = true;
    tracked_info.path.root = pointer;
    tracked_info.path.type = target;
    // a step at an unknown index: the whole object from p on
    tracked_info.path.steps.push_back(
      {irep_idt{},
       exprt{ID_unknown, c_index_type()},
       array_typet{target, nil_exprt{}}});
    tracked_infos.at(p).dependents.push_back(z);
    const symbolt &symbol = ns.lookup(identifier);
    if(symbol.is_parameter || symbol.is_static_lifetime)
      inputs.push_back(z);
  }
}

std::optional<its_vart>
goto_to_its_convertert::tracked_variable(const exprt &lvalue) const
{
  if(lvalue.id() == ID_symbol)
  {
    auto it = tracked.find(to_symbol_expr(lvalue).get_identifier());
    if(it != tracked.end())
      return it->second;
    return {};
  }
  auto it = tracked_locations.find(lvalue);
  if(it != tracked_locations.end())
    return it->second;
  return {};
}

bool goto_to_its_convertert::is_trackable_location(
  const exprt &lvalue,
  its_lvalue_patht &path,
  std::optional<its_vart> &base) const
{
  if(!is_tracked_type(lvalue.type()))
    return false;
  bool is_volatile = false;
  lvalue.visit_pre(
    [&is_volatile](const exprt &e)
    {
      if(e.type().get_bool(ID_C_volatile))
        is_volatile = true;
    });
  if(is_volatile || dereferences(lvalue) > options.max_dereferences)
    return false;
  const auto decomposed = its_decompose_lvalue(lvalue, ns);
  if(!decomposed.has_value())
    return false;
  for(const auto &step : decomposed->steps)
  {
    if(step.index.is_nil())
    {
      if(
        step.aggregate_type.id() == ID_union ||
        step.aggregate_type.id() == ID_union_tag)
      {
        return false;
      }
    }
    else if(!step.index.is_constant())
      return false;
  }
  if(decomposed->through_pointer)
  {
    // the pointer must be tracked, with a constant offset
    const auto pointer = its_pointer_base(decomposed->root, ns);
    if(!pointer.second.has_value())
      return false;
    base = tracked_variable(pointer.first);
    if(!base.has_value())
      return false;
  }
  else
  {
    const irep_idt &identifier =
      to_symbol_expr(decomposed->root).get_identifier();
    const symbolt *symbol = nullptr;
    if(
      decomposed->steps.empty() || ns.lookup(identifier, symbol) ||
      symbol->is_type || symbol->type.id() == ID_code ||
      id2string(identifier).rfind(CPROVER_PREFIX, 0) == 0)
    {
      return false;
    }
    base.reset();
  }
  path = *decomposed;
  return true;
}

bool goto_to_its_convertert::is_input_location(const exprt &lvalue) const
{
  exprt e = lvalue;
  // follow the access path down to its innermost variable
  for(std::size_t i = 0; i <= options.max_dereferences + 1; ++i)
  {
    const auto path = its_decompose_lvalue(e, ns);
    if(!path.has_value())
      return false;
    if(!path->through_pointer)
    {
      const symbolt *symbol = nullptr;
      return !ns.lookup(to_symbol_expr(path->root).get_identifier(), symbol) &&
             (symbol->is_parameter || symbol->is_static_lifetime);
    }
    e = its_pointer_base(path->root, ns).first;
  }
  return false;
}

void goto_to_its_convertert::collect_locations()
{
  // candidate locations, in order of first occurrence
  std::vector<exprt> candidates;
  std::set<exprt> seen;
  for(const auto &instruction : body.instructions)
  {
    visit_instruction(
      instruction,
      [&](const exprt &e)
      {
        e.visit_pre(
          [&](const exprt &sub)
          {
            if(
              (sub.id() == ID_member || sub.id() == ID_index ||
               sub.id() == ID_dereference) &&
              is_tracked_type(sub.type()))
            {
              exprt normalised = its_normalise_lvalue(sub, ns);
              if(seen.insert(normalised).second)
                candidates.push_back(std::move(normalised));
            }
          });
      });
  }
  // pointers to the root object before the locations reached through them
  std::stable_sort(
    candidates.begin(),
    candidates.end(),
    [](const exprt &a, const exprt &b)
    { return dereferences(a) < dereferences(b); });

  for(const auto &lvalue : candidates)
  {
    its_lvalue_patht path;
    std::optional<its_vart> base;
    if(!is_trackable_location(lvalue, path, base))
      continue;
    // every pointer returned by __errno_location points to the same object,
    // so all of them access one variable, which does not change when the
    // pointer does
    if(
      path.through_pointer && path.steps.empty() &&
      its_pointer_base(path.root, ns).second == mp_integer{0} &&
      points_to.roots(path.root) ==
        its_rootst{
          its_object_roott{its_object_roott::kindt::ERRNO, irep_idt{}, 0}})
    {
      if(!errno_variable.has_value())
      {
        its_variable_infot info;
        info.kind = its_variable_infot::kindt::PROGRAM;
        info.name = unique_name("errno");
        info.origin = "errno";
        info.range = type_range(lvalue.type());
        errno_variable = its.add_variable(info);
        tracked_infot &tracked_info = tracked_infos[*errno_variable];
        tracked_info.lvalue = lvalue;
        tracked_info.path = path;
        inputs.push_back(*errno_variable);
      }
      if(its.range(*errno_variable) == type_range(lvalue.type()))
      {
        tracked_locations.emplace(lvalue, *errno_variable);
        continue;
      }
    }
    its_variable_infot info;
    info.kind = its_variable_infot::kindt::PROGRAM;
    info.name = unique_name(describe(ns, function, lvalue));
    exprt root = lvalue;
    while(root.id() != ID_symbol)
    {
      const auto p = its_decompose_lvalue(root, ns);
      root = p->through_pointer ? its_pointer_base(p->root, ns).first : p->root;
    }
    info.origin = to_symbol_expr(root).get_identifier();
    info.expression = lvalue;
    info.range = type_range(lvalue.type());
    const its_vart v = its.add_variable(info);
    tracked_locations.emplace(lvalue, v);
    tracked_infot &tracked_info = tracked_infos[v];
    tracked_info.lvalue = lvalue;
    tracked_info.path = path;
    if(base.has_value())
      tracked_infos.at(*base).dependents.push_back(v);
    else
      locations_of_symbol[to_symbol_expr(path.root).get_identifier()].push_back(
        v);
    if(is_input_location(lvalue))
      inputs.push_back(v);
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
  // bit-vector representation; pointers are not checked (pointer
  // arithmetic stays in the object, see VALID_POINTER)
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

void goto_to_its_convertert::materialise(const path_statet &state, its_vart v)
{
  auto it = state.havocked.find(v);
  if(it == state.havocked.end())
    return;
  its_reasont reason = std::move(it->second);
  state.havocked.erase(it);
  const its_intervalt range = its.range(v);
  const its_vart t = its.add_temporary(std::move(reason), range);
  const its_polynomialt pt = its_polynomialt::variable(t);
  // as in fresh_variable
  if(range.lower && *range.lower == 0)
  {
    state.guard.add(its_constraintt::ge(pt, its_polynomialt::constant(0)));
    if(range.upper && *range.upper == 1)
      state.guard.add(its_constraintt::le(pt, its_polynomialt::constant(1)));
  }
  state.values[v] = pt;
}

void goto_to_its_convertert::set_value(
  path_statet &state,
  its_vart v,
  const its_polynomialt &value,
  bool dependents)
{
  state.havocked.erase(v);
  state.values[v] = value;
  if(dependents)
    havoc_dependents(state, v);
}

void goto_to_its_convertert::havoc(
  path_statet &state,
  its_vart v,
  its_reasont reason) const
{
  state.values.erase(v);
  state.havocked[v] = std::move(reason);
  havoc_dependents(state, v);
}

void goto_to_its_convertert::havoc_dependents(path_statet &state, its_vart v)
  const
{
  auto it = tracked_infos.find(v);
  if(it == tracked_infos.end())
    return;
  for(const auto d : it->second.dependents)
  {
    // the location is now reached through another pointer value
    havoc(
      state,
      d,
      make_reason(
        its_reasont::kindt::POINTER,
        its.variable_name(d) + " after a change of " + its.variable_name(v),
        state));
  }
}

void goto_to_its_convertert::add_assumption(
  const path_statet &state,
  its_assumptiont::kindt kind,
  const std::string &description,
  std::set<its_vart> variables) const
{
  if(variables.empty())
    return;
  its_assumptiont assumption;
  assumption.kind = kind;
  assumption.description = description;
  assumption.source_location = state.pc->source_location();
  assumption.goto_location_number = state.pc->location_number;
  assumption.variables = std::move(variables);
  state.assumptions.insert(std::move(assumption));
}

/// Whether a write to \p lhs, were it invalid, could write outside the
/// object that \p lhs denotes: \p lhs contains a dereference, or an index
/// that is not a constant within the size of its array.
static bool may_write_out_of_bounds(const exprt &lhs, const namespacet &ns)
{
  bool result = false;
  lhs.visit_pre(
    [&result, &ns](const exprt &e)
    {
      if(e.id() == ID_dereference)
        result = true;
      else if(e.id() == ID_index)
      {
        const index_exprt &index = to_index_expr(e);
        const auto i =
          numeric_cast<mp_integer>(simplify_expr(index.index(), ns));
        const typet &array = index.array().type();
        const auto size = array.id() == ID_array
                            ? numeric_cast<mp_integer>(
                                simplify_expr(to_array_type(array).size(), ns))
                            : std::optional<mp_integer>{};
        if(!i.has_value() || !size.has_value() || *i < 0 || *i >= *size)
          result = true;
      }
    });
  return result;
}

void goto_to_its_convertert::add_write_assumption(
  const path_statet &state,
  const exprt &lhs) const
{
  if(!may_write_out_of_bounds(lhs, ns))
    return;
  its_assumptiont assumption;
  assumption.kind = its_assumptiont::kindt::VALID_POINTER;
  assumption.description =
    "the write of " + describe(ns, function, lhs) + " stays within its object";
  assumption.source_location = state.pc->source_location();
  assumption.goto_location_number = state.pc->location_number;
  assumption.all_variables = true;
  state.assumptions.insert(std::move(assumption));
}

const instruction_effectst &goto_to_its_convertert::effects(targett instruction)
{
  auto cached = effects_cache.find(instruction->location_number);
  if(cached != effects_cache.end())
    return cached->second;
  instruction_effectst &result = effects_cache[instruction->location_number];
  std::vector<its_memory_writet> writes;
  its_instruction_writes(
    *instruction,
    points_to,
    &context.summaries,
    goto_model.goto_functions,
    ns,
    [&writes](const its_memory_writet &w) { writes.push_back(w); });
  if(writes.empty())
    return result;
  const its_points_tot &sound =
    sound_points_to != nullptr ? *sound_points_to : points_to;
  for(const auto &entry : tracked_infos)
  {
    const its_vart v = entry.first;
    const tracked_infot &info = entry.second;
    std::vector<its_assumptiont> assumptions;
    bool modified = false;
    // a documented output of a library function that writes exactly this
    // variable (such as optarg for getopt) determines its new value, even if
    // other writes of the call may alias it
    for(const auto &w : writes)
    {
      if(
        w.environment && w.kind == its_memory_writet::kindt::LVALUE &&
        w.lvalue == info.lvalue)
      {
        result.modified.push_back({v, w.description, true});
        modified = true;
        break;
      }
    }
    for(const auto &w : writes)
    {
      if(modified)
        break;
      if(!its_may_modify(w, info.lvalue, info.path, sound, ns))
        continue;
      std::string what = w.description;
      if(
        w.kind == its_memory_writet::kindt::LVALUE &&
        what.rfind("assignment", 0) == 0)
      {
        what += " to " + describe(ns, function, w.lvalue);
      }
      std::optional<its_assumptiont::kindt> assumed;
      if(options.assume_strict_aliasing && excluded_by_strict_aliasing(w, v))
        assumed = its_assumptiont::kindt::STRICT_ALIASING;
      else if(
        sound_points_to != nullptr &&
        !its_may_modify(w, info.lvalue, info.path, points_to, ns))
      {
        assumed = its_assumptiont::kindt::NO_ALIAS;
      }
      if(!assumed.has_value())
      {
        result.modified.push_back({v, std::move(what), w.environment});
        modified = true;
        break;
      }
      its_assumptiont assumption;
      assumption.kind = *assumed;
      assumption.description =
        what + " does not modify " + its.variable_name(v);
      assumption.source_location = instruction->source_location();
      assumption.goto_location_number = instruction->location_number;
      assumption.variables = {v};
      assumptions.push_back(std::move(assumption));
    }
    if(!modified)
    {
      result.assumptions.insert(
        result.assumptions.end(), assumptions.begin(), assumptions.end());
    }
  }
  return result;
}

/// The scalar representation of \p type for the strict-aliasing rule: the
/// underlying type of enumerations and bit-fields.
static typet aliasing_type(const typet &type, const namespacet &ns)
{
  if(type.id() == ID_c_enum_tag)
    return aliasing_type(ns.follow_tag(to_c_enum_tag_type(type)), ns);
  if(type.id() == ID_c_enum)
    return to_c_enum_type(type).underlying_type();
  if(type.id() == ID_c_bit_field)
    return aliasing_type(to_c_bit_field_type(type).underlying_type(), ns);
  return type;
}

bool goto_to_its_convertert::excluded_by_strict_aliasing(
  const its_memory_writet &write,
  its_vart v) const
{
  // only writes of a known scalar lvalue type; OBJECT, ROOTS and STREAMS
  // writes may be byte-wise
  if(write.kind != its_memory_writet::kindt::LVALUE)
    return false;
  const typet written = aliasing_type(write.lvalue.type(), ns);
  const typet location = aliasing_type(tracked_infos.at(v).lvalue.type(), ns);
  auto is_integer = [](const typet &t)
  {
    return t.id() == ID_signedbv || t.id() == ID_unsignedbv ||
           t.id() == ID_c_bool || t.id() == ID_bool;
  };
  auto is_scalar = [&is_integer](const typet &t)
  { return is_integer(t) || t.id() == ID_pointer || t.id() == ID_floatbv; };
  if(!is_scalar(written) || !is_scalar(location))
    return false;
  // character types may access (the bytes of) any object, so a write of a
  // character type may modify any location, and a location of a character
  // type may be part of an object of any type
  auto is_character = [&is_integer](const typet &t)
  {
    return is_integer(t) && t.id() != ID_bool &&
           to_bitvector_type(t).get_width() == config.ansi_c.char_width;
  };
  if(is_character(written) || is_character(location))
    return false;
  if(written.id() == ID_pointer || location.id() == ID_pointer)
    return written.id() != location.id();
  if(written.id() == ID_floatbv || location.id() == ID_floatbv)
    return written != location;
  // signed and unsigned variants of the same type are compatible
  const bool written_bool =
    written.id() == ID_c_bool || written.id() == ID_bool;
  const bool location_bool =
    location.id() == ID_c_bool || location.id() == ID_bool;
  if(written_bool || location_bool)
    return written_bool != location_bool;
  return to_bitvector_type(written).get_width() !=
         to_bitvector_type(location).get_width();
}

void goto_to_its_convertert::apply_effects(
  path_statet &state,
  its_reasont::kindt kind,
  std::optional<its_vart> except)
{
  const instruction_effectst &e = effects(state.pc);
  for(const auto &entry : e.modified)
  {
    if(except.has_value() && entry.variable == *except)
      continue;
    havoc(
      state,
      entry.variable,
      make_reason(
        entry.environment ? its_reasont::kindt::EXTERNAL : kind,
        entry.description + " may modify " + its.variable_name(entry.variable),
        state));
  }
  state.assumptions.insert(e.assumptions.begin(), e.assumptions.end());
}

its_vart goto_to_its_convertert::address_ghost(const exprt &object)
{
  auto it = address_ghosts.find(object);
  if(it != address_ghosts.end())
    return it->second;
  its_variable_infot info;
  info.kind = its_variable_infot::kindt::PROGRAM;
  if(object.id() == ID_symbol)
  {
    const irep_idt &identifier = to_symbol_expr(object).get_identifier();
    const symbolt *symbol = nullptr;
    info.name = unique_name(
      "&" + (ns.lookup(identifier, symbol) || symbol->base_name.empty()
               ? id2string(identifier)
               : id2string(symbol->base_name)));
    info.origin = identifier;
  }
  else
    info.name = unique_name("&literal");
  info.expression = address_of_exprt{object};
  // objects have non-null addresses
  info.range =
    its_intervalt{mp_integer{1}, type_range(pointer_type(empty_typet{})).upper};
  const its_vart v = its.add_variable(info);
  address_ghosts.emplace(object, v);
  return v;
}

std::optional<mp_integer>
goto_to_its_convertert::element_size(const typet &pointer_type) const
{
  const typet &base = to_pointer_type(pointer_type).base_type();
  // arithmetic on void pointers is byte-wise (GCC extension)
  if(base.id() == ID_empty)
    return mp_integer{1};
  const auto size = pointer_offset_size(base, ns);
  if(!size.has_value() || size->get() <= 0)
    return {};
  return size->get();
}

value_casest goto_to_its_convertert::value_address(
  const exprt &object,
  const path_statet &state)
{
  const auto path = its_decompose_lvalue(object, ns);
  value_casest result;
  if(!path.has_value())
  {
    // the element of a string literal
    const exprt *e = &object;
    mp_integer offset = 0;
    if(
      e->id() == ID_index &&
      to_index_expr(*e).array().id() == ID_string_constant)
    {
      const auto index =
        numeric_cast<mp_integer>(simplify_expr(to_index_expr(*e).index(), ns));
      if(!index.has_value())
        return fresh_value(
          pointer_type(object.type()),
          make_reason(
            its_reasont::kindt::POINTER,
            "address of " + describe(ns, function, object),
            state));
      offset = *index;
      e = &to_index_expr(*e).array();
    }
    if(e->id() != ID_string_constant)
    {
      return fresh_value(
        pointer_type(object.type()),
        make_reason(
          its_reasont::kindt::POINTER,
          "address of " + describe(ns, function, object),
          state));
    }
    // the range of the ghost excludes the null pointer
    const its_vart ghost = address_ghost(*e);
    value_caset c;
    c.value =
      its_polynomialt::variable(ghost) + its_polynomialt::constant(offset);
    return {c};
  }

  if(path->through_pointer)
    result = value(path->root, state);
  else
  {
    value_caset c;
    c.value = its_polynomialt::variable(address_ghost(path->root));
    result.push_back(std::move(c));
  }

  for(const auto &step : path->steps)
  {
    if(step.index.is_nil())
    {
      const typet &type =
        step.aggregate_type.id() == ID_struct_tag
          ? ns.follow_tag(to_struct_tag_type(step.aggregate_type))
          : step.aggregate_type;
      if(type.id() == ID_union || step.aggregate_type.id() == ID_union_tag)
        continue;
      std::optional<bytest> offset;
      if(type.id() == ID_struct)
        offset = member_offset(to_struct_type(type), step.component, ns);
      if(!offset.has_value())
        return fresh_value(
          pointer_type(object.type()),
          make_reason(
            its_reasont::kindt::POINTER,
            "address of " + describe(ns, function, object),
            state));
      for(auto &c : result)
        c.value += its_polynomialt::constant(offset->get());
    }
    else
    {
      const auto size = pointer_offset_size(
        to_array_type(step.aggregate_type).element_type(), ns);
      if(!size.has_value())
        return fresh_value(
          pointer_type(object.type()),
          make_reason(
            its_reasont::kindt::POINTER,
            "address of " + describe(ns, function, object),
            state));
      const value_casest index = value(step.index, state);
      result = combine(
        result,
        index,
        options.max_cases,
        [&size](const its_polynomialt &a, const its_polynomialt &b)
        {
          its_polynomialt scaled = b;
          scaled *= size->get();
          return a + scaled;
        });
    }
  }
  return result;
}

value_casest goto_to_its_convertert::value_pointer_arithmetic(
  const exprt &expr,
  const path_statet &state)
{
  auto unknown = [&]()
  {
    return fresh_value(
      expr.type(),
      make_reason(
        its_reasont::kindt::POINTER, describe(ns, function, expr), state));
  };
  if(!options.track_memory)
    return unknown();

  if(expr.type().id() == ID_pointer)
  {
    // p + i, i + p, p - i: the address moves by i elements
    if(expr.id() != ID_plus && expr.id() != ID_minus)
      return unknown();
    const auto size = element_size(expr.type());
    if(!size.has_value())
      return unknown();
    value_casest result;
    bool first = true;
    for(const auto &op : expr.operands())
    {
      const bool is_pointer = op.type().id() == ID_pointer;
      if(is_pointer && !first && expr.id() == ID_minus)
        return unknown();
      value_casest v = value(op, state);
      if(!is_pointer)
      {
        for(auto &c : v)
          c.value *= *size;
      }
      if(first)
      {
        result = std::move(v);
        first = false;
        continue;
      }
      result = combine(
        result,
        v,
        options.max_cases,
        [&expr](const its_polynomialt &a, const its_polynomialt &b)
        { return expr.id() == ID_plus ? a + b : a - b; });
    }
    return result;
  }

  // the difference of two pointers into the same object, in elements
  if(
    expr.id() != ID_minus || expr.operands().size() != 2 ||
    to_minus_expr(expr).op0().type().id() != ID_pointer ||
    to_minus_expr(expr).op1().type().id() != ID_pointer)
  {
    return unknown();
  }
  const auto &minus = to_minus_expr(expr);
  const auto size = element_size(minus.op0().type());
  if(!size.has_value())
    return unknown();
  value_casest difference = combine(
    value(minus.op0(), state),
    value(minus.op1(), state),
    options.max_cases,
    [](const its_polynomialt &a, const its_polynomialt &b) { return a - b; });
  for(const auto &c : difference)
  {
    add_assumption(
      state,
      its_assumptiont::kindt::VALID_POINTER,
      describe(ns, function, minus.op0()) + " and " +
        describe(ns, function, minus.op1()) +
        " point into the same object (difference " +
        describe(ns, function, expr) + ")",
      c.value.variables());
  }
  // within an object, the difference of the addresses is a multiple of the
  // element size, so floor division is exact
  value_casest result =
    *size == 1
      ? difference
      : floor_division(difference, *size, false, false, expr.type(), state);
  for(auto &c : result)
    check_range(
      c, expr.type(), its_side_conditiont::kindt::SIGNED_OVERFLOW, expr, state);
  return result;
}

value_casest
goto_to_its_convertert::value(const exprt &expr, const path_statet &state)
{
  try
  {
    const typet &type = expr.type();
    const irep_idt &id = expr.id();

    if(is_floating_point_type(type))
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
      // pointer arithmetic and pointer differences
      for(const auto &op : expr.operands())
      {
        if(op.type().id() == ID_pointer)
          return value_pointer_arithmetic(expr, state);
      }
      return value_arithmetic(expr, state);
    }
    else if(id == ID_address_of)
    {
      if(!options.track_memory)
        return fresh_value(
          type,
          make_reason(
            its_reasont::kindt::POINTER, describe(ns, function, expr), state));
      return value_address(to_address_of_expr(expr).object(), state);
    }
    else if(id == ID_dereference || id == ID_index || id == ID_member)
    {
      if(options.track_memory)
      {
        const exprt lvalue = its_normalise_lvalue(expr, ns);
        const auto v = tracked_variable(lvalue);
        if(v.has_value())
        {
          const auto &path = tracked_infos.at(*v).path;
          if(path.through_pointer)
          {
            add_assumption(
              state,
              its_assumptiont::kindt::VALID_POINTER,
              describe(ns, function, path.root) + " is valid (read of " +
                its.variable_name(*v) + ")",
              {*v});
          }
          return {value_caset{{}, {}, current_value(*v, state)}};
        }
      }
      return memory_read(expr, state);
    }
    else if(id == ID_unary_plus)
      return value(to_unary_plus_expr(expr).op(), state);
    else if(id == ID_typecast)
      return value_typecast(expr, state);
    else if(id == ID_div || id == ID_mod)
      return value_division(expr, state);
    else if(id == ID_shl || id == ID_ashr || id == ID_lshr)
      return value_shift(expr, state);
    else if(
      id == ID_bitand || id == ID_bitor || id == ID_bitxor || id == ID_bitnot)
    {
      return value_bitwise(expr, state);
    }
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
    else if(id == ID_bitnand || id == ID_bitnor || id == ID_bitxnor)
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
    const std::optional<exprt> zero = zero_of_type(op_type, ns);
    if(!zero.has_value())
      return fresh_value(
        type,
        make_reason(
          its_reasont::kindt::UNSUPPORTED,
          describe(ns, function, expr),
          state));
    return value_of_condition(notequal_exprt{op, *zero}, state);
  }
  if(op_type.id() == ID_bool)
    return value_of_condition(op, state);
  if(op_type.id() == ID_pointer && !options.track_memory)
    return fresh_value(
      type,
      make_reason(
        its_reasont::kindt::POINTER, describe(ns, function, expr), state));
  if(is_floating_point_type(op_type))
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
    if(type.id() == ID_pointer)
    {
      // a negative integer becomes a large address
      return fresh_value(
        type,
        make_reason(
          its_reasont::kindt::POINTER, describe(ns, function, expr), state));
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
    if(const auto e = c.value.constant_value())
    {
      // a constant, such as SIZE_MAX / 2 in a C expression: auxiliary
      // variables would only add large constants to the guards
      mp_integer q = *e / divisor; // rounds towards zero
      if(!truncate && *e < 0 && q * divisor != *e)
        q -= 1;
      value_caset r = c;
      r.value = its_polynomialt::constant(remainder ? *e - q * divisor : q);
      result.push_back(std::move(r));
      check_cases(result.size());
      continue;
    }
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
      // the range of an auxiliary variable is its range in the definition
      // (for slicing, see itst::remove_irrelevant_variables)
      const its_polynomialt rem = its_polynomialt::variable(its.add_temporary(
        make_reason(its_reasont::kindt::AUXILIARY, "remainder" + what, state),
        negative_case ? its_intervalt{-(divisor - 1), mp_integer{0}}
                      : its_intervalt{mp_integer{0}, divisor - 1}));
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

std::optional<value_caset> goto_to_its_convertert::mask_value(
  const value_caset &operand,
  const mp_integer &mask,
  const exprt &expr,
  const path_statet &state)
{
  PRECONDITION(mask >= 0);
  value_caset r = operand;
  if(mask == 0)
  {
    r.value = its_polynomialt::constant(0);
    return r;
  }
  // the groups of equal bits of the mask, from the least significant one
  struct groupt
  {
    std::size_t low;
    std::size_t length;
    bool ones;
  };
  std::vector<groupt> groups;
  std::size_t width = 0;
  for(mp_integer m = mask; m != 0; m /= 2, ++width)
  {
    const bool bit = m % 2 == 1;
    if(groups.empty() || groups.back().ones != bit)
      groups.push_back({width, 1, bit});
    else
      ++groups.back().length;
  }
  const mp_integer modulus = power(2, width);

  if(const auto e = operand.value.constant_value())
  {
    // in two's complement, x & mask depends on x mod 2^width only
    mp_integer low = *e % modulus; // rounds towards zero
    if(low < 0)
      low += modulus;
    r.value = its_polynomialt::constant(bitwise_and(low, mask));
    return r;
  }

  // in two's complement, x & mask depends on x mod 2^width only, also for
  // negative x: x = 2^width * q + sum of 2^low * d over the groups, where
  // 0 <= d < 2^length, and x & mask is the sum over the groups of ones
  its_conjunctiont context = state.guard;
  context.add(operand.constraints);
  const its_intervalt b = context.bounds(operand.value, ranges());
  const bool in_range =
    b.lower && *b.lower >= 0 && b.upper && *b.upper < modulus;
  const std::string what = describe(ns, function, expr);
  its_polynomialt sum;
  bool ok = true;
  // the ranges of the auxiliary variables are their ranges in the
  // definition (for slicing, see itst::remove_irrelevant_variables)
  if(!in_range)
  {
    // floor(x / 2^width) is bounded by the bounds of x
    auto floor_div = [&modulus](const mp_integer &a)
    {
      mp_integer quotient = a / modulus;
      if(a < 0 && quotient * modulus != a)
        quotient -= 1;
      return quotient;
    };
    its_intervalt range;
    if(b.lower)
      range.lower = floor_div(*b.lower);
    if(b.upper)
      range.upper = floor_div(*b.upper);
    // The bounds of q are not added to the guard. q is determined by x
    // (x = 2^width * q + d with 0 <= d < 2^width), so its bounds follow
    // from those of x: from constraints of the guard, or from the range of
    // the type of x, which holds in every state of the program but is not
    // part of the guard (itst::add_range_facts). Leaving them out thus
    // admits no additional state of the program, and keeps constants such
    // as 2^61 - 1 out of the guards, which KoAT2 cannot handle (it converts
    // coefficients to OCaml machine integers).
    its_polynomialt q = its_polynomialt::variable(its.add_temporary(
      make_reason(its_reasont::kindt::AUXILIARY, "quotient of " + what, state),
      range));
    q *= modulus;
    sum += q;
  }
  its_polynomialt value;
  for(const auto &g : groups)
  {
    const its_polynomialt d = its_polynomialt::variable(its.add_temporary(
      make_reason(
        its_reasont::kindt::AUXILIARY,
        "bits " + std::to_string(g.low) + " to " +
          std::to_string(g.low + g.length - 1) + " of " + what,
        state),
      its_intervalt{mp_integer{0}, power(2, g.length) - 1}));
    ok &=
      r.constraints.add(its_constraintt::ge(d, its_polynomialt::constant(0)));
    ok &= r.constraints.add(its_constraintt::le(
      d, its_polynomialt::constant(power(2, g.length) - 1)));
    its_polynomialt scaled = d;
    scaled *= power(2, g.low);
    sum += scaled;
    if(g.ones)
      value += scaled;
  }
  ok &= r.constraints.add(its_constraintt::eq(operand.value, sum));
  if(!ok)
    return {};
  r.value = value;
  return r;
}

value_casest goto_to_its_convertert::value_bitwise(
  const exprt &expr,
  const path_statet &state)
{
  const irep_idt &id = expr.id();
  const typet &type = expr.type();
  auto unknown = [&]()
  {
    return fresh_value(
      type,
      make_reason(
        its_reasont::kindt::BITWISE, describe(ns, function, expr), state));
  };
  if(type.id() != ID_signedbv && type.id() != ID_unsignedbv)
    return unknown();

  if(id == ID_bitnot)
  {
    // ~x is -x - 1 in two's complement, and 2^w - 1 - x for unsigned x
    value_casest result = value(to_bitnot_expr(expr).op(), state);
    const mp_integer offset =
      type.id() == ID_unsignedbv ? *type_range(type).upper : mp_integer{-1};
    for(auto &c : result)
      c.value = its_polynomialt::constant(offset) - c.value;
    return result;
  }

  if(expr.operands().size() != 2)
    return unknown();
  std::optional<mp_integer> constant;
  std::size_t constant_index = 0;
  for(std::size_t i = 0; i < 2 && !constant.has_value(); ++i)
  {
    constant = constant_value(expr.operands()[i], ns);
    constant_index = i;
  }
  if(!constant.has_value())
    return unknown();

  const value_casest operand =
    value(expr.operands()[1 - constant_index], state);
  // x & c for c < 0 is x - (x & ~c), and the identities
  // x | c = x + c - (x & c) and x ^ c = x + c - 2 (x & c) hold for all
  // integers in two's complement
  const bool negative = *constant < 0;
  const mp_integer mask = negative ? -*constant - 1 : *constant;
  const its_polynomialt c = its_polynomialt::constant(*constant);
  value_casest result;
  for(const auto &op : operand)
  {
    auto r = mask_value(op, mask, expr, state);
    if(!r.has_value())
      continue;
    const its_polynomialt x_and_c = negative ? op.value - r->value : r->value;
    if(id == ID_bitand)
      r->value = x_and_c;
    else if(id == ID_bitor)
      r->value = op.value + c - x_and_c;
    else
    {
      its_polynomialt twice = x_and_c;
      twice *= 2;
      r->value = op.value + c - twice;
    }
    result.push_back(std::move(*r));
  }
  return result;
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
        is_floating_point_type(e.type()) && kind != its_reasont::kindt::POINTER)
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

  // *p == 0 and *p != 0 for a pointer with a terminator variable z: as p <= z
  // and every element in [p, z) is non-zero, *p == 0 iff p == z (a read at
  // the end of the object is undefined); as z - p is a multiple of the
  // element size s, *p != 0 iff p + s <= z
  {
    const exprt *other = nullptr;
    std::optional<its_vart> p = terminated_pointer(lhs);
    if(p.has_value())
      other = &rhs;
    else if((p = terminated_pointer(rhs)).has_value())
      other = &lhs;
    const auto zero = other == nullptr ? std::optional<mp_integer>{}
                                       : constant_value(*other, ns);
    if(
      zero.has_value() && *zero == 0 && (rel == ID_equal || rel == ID_notequal))
    {
      const its_vart z = terminators.at(*p);
      const its_polynomialt pv = current_value(*p, state);
      const its_polynomialt zv = current_value(z, state);
      add_assumption(
        state,
        its_assumptiont::kindt::VALID_POINTER,
        its.variable_name(*p) + " is valid (zero test of *" +
          its.variable_name(*p) + ")",
        {*p, z});
      const auto size = element_size(tracked_infos.at(*p).lvalue.type());
      condition_caset c;
      if(rel == ID_equal)
        c.constraints.add(its_constraintt::eq(pv, zv));
      else
        c.constraints.add(its_constraintt::le(
          pv + its_polynomialt::constant(size.value_or(1)), zv));
      conditiont result;
      result.cases.push_back(std::move(c));
      return result;
    }
  }

  // *p compared with a constant such that the comparison implies *p != 0:
  // then p + s <= term(p), which bounds scans such as while(*p == ' ') p++
  std::optional<its_constraintt> implied;
  {
    std::optional<its_vart> p = terminated_pointer(lhs);
    std::optional<mp_integer> k;
    irep_idt r = rel;
    if(p.has_value())
      k = constant_value(rhs, ns);
    else if((p = terminated_pointer(rhs)).has_value())
    {
      k = constant_value(lhs, ns);
      // the relation with the operands swapped
      r = rel == ID_lt   ? ID_gt
          : rel == ID_le ? ID_ge
          : rel == ID_gt ? ID_lt
          : rel == ID_ge ? ID_le
                         : rel;
    }
    if(
      k.has_value() && ((r == ID_equal && *k != 0) || (r == ID_gt && *k >= 0) ||
                        (r == ID_ge && *k >= 1) || (r == ID_lt && *k <= 0) ||
                        (r == ID_le && *k <= -1)))
    {
      const auto size = element_size(tracked_infos.at(*p).lvalue.type());
      implied = its_constraintt::le(
        current_value(*p, state) + its_polynomialt::constant(size.value_or(1)),
        current_value(terminators.at(*p), state));
      add_assumption(
        state,
        its_assumptiont::kindt::VALID_POINTER,
        its.variable_name(*p) + " is valid (read of *" + its.variable_name(*p) +
          ")",
        {*p, terminators.at(*p)});
    }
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
      if(
        lhs.type().id() == ID_pointer &&
        (rel == ID_lt || rel == ID_le || rel == ID_gt || rel == ID_ge))
      {
        std::set<its_vart> variables = x.value.variables();
        y.value.collect_variables(variables);
        add_assumption(
          state,
          its_assumptiont::kindt::VALID_POINTER,
          describe(ns, function, lhs) + " and " + describe(ns, function, rhs) +
            " point into the same object (comparison)",
          variables);
      }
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
        if(implied.has_value() && !c.constraints.add(*implied))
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
      {
        const std::optional<exprt> zero = zero_of_type(op.type(), ns);
        if(zero.has_value())
          return relation(ID_notequal, op, *zero, negate, state);
      }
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

void goto_to_its_convertert::update_terminator(
  path_statet state,
  its_vart p,
  const std::optional<std::pair<its_polynomialt, its_polynomialt>> &source,
  const its_polynomialt &value,
  std::vector<path_statet> &dest)
{
  const its_vart z = terminators.at(p);
  auto unknown = [&](path_statet &s)
  {
    // the terminator of another object, or after the old terminator
    its_conjunctiont constraints;
    const its_polynomialt fresh = fresh_variable(
      pointer_type(empty_typet{}),
      make_reason(
        its_reasont::kindt::POINTER,
        "terminator of " + its.variable_name(p) + " after an assignment",
        s),
      constraints);
    constraints.add(its_constraintt::ge(fresh, value));
    s.guard.add(constraints);
    set_value(s, z, fresh, false);
  };
  if(!source.has_value())
  {
    unknown(state);
    dest.push_back(std::move(state));
    return;
  }
  // p = q + k with k >= 0: if p <= term(q), the first zero at or after p
  // is term(q); q <= term(q) holds by definition
  const its_polynomialt &q = source->first;
  const its_polynomialt &zq = source->second;
  for(const bool within : {true, false})
  {
    if(!within && value == q)
      continue;
    path_statet next = state;
    its_conjunctiont constraints;
    constraints.add(its_constraintt::le(q, zq));
    constraints.add(
      within ? its_constraintt::le(value, zq) : its_constraintt::gt(value, zq));
    if(!add_constraints(next.guard, constraints, state.guard))
      continue;
    if(within)
      set_value(next, z, zq, false);
    else
      unknown(next);
    dest.push_back(std::move(next));
  }
}

void goto_to_its_convertert::execute_assign(
  const exprt &original_lhs,
  const exprt &original_rhs,
  path_statet state,
  std::vector<path_statet> &dest)
{
  // an assignment to a typecast (as the C front end produces for
  // bit-fields) assigns the converted value to the operand
  const exprt *lhs_ptr = &original_lhs;
  exprt rhs = original_rhs;
  while(lhs_ptr->id() == ID_typecast)
  {
    lhs_ptr = &to_typecast_expr(*lhs_ptr).op();
    rhs = typecast_exprt::conditional_cast(rhs, lhs_ptr->type());
  }
  const exprt &lhs = *lhs_ptr;
  const exprt lvalue =
    lhs.id() == ID_symbol ? lhs : its_normalise_lvalue(lhs, ns);
  const auto target = tracked_variable(lvalue);
  // the alias analysis decides which variables the write leaves unchanged
  // on the assumption that it stays within its object
  add_write_assumption(state, lhs);
  if(target.has_value() && options.slice && relevant.count(*target) == 0)
  {
    // the value cannot reach a condition, so it is not computed; slicing
    // removes the variable
    for(const auto &identifier : find_symbol_identifiers(lhs))
      state.forget_reads_of(identifier);
    if(!is_direct_lvalue(lhs))
      state.memory_reads.clear();
    havoc(
      state,
      *target,
      make_reason(
        its_reasont::kindt::UNSUPPORTED,
        "value of " + its.variable_name(*target) +
          ", which does not reach a condition",
        state));
    apply_effects(state, its_reasont::kindt::MEMORY_WRITE, *target);
    dest.push_back(std::move(state));
    return;
  }
  if(target.has_value())
  {
    const value_casest cases = value(rhs, state);
    for(const auto &identifier : find_symbol_identifiers(lhs))
      state.forget_reads_of(identifier);
    if(!is_direct_lvalue(lhs))
      state.memory_reads.clear();
    // the source of the terminator of a pointer, before the assignment
    std::optional<std::pair<its_polynomialt, its_polynomialt>> source;
    if(terminators.count(*target) != 0)
    {
      const auto base = terminated_base(rhs, *target);
      if(base.has_value())
      {
        source = std::make_pair(
          current_value(base->first, state),
          current_value(terminators.at(base->first), state));
      }
    }
    for(const auto &c : cases)
    {
      path_statet next = state;
      if(!add_constraints(next.guard, c.constraints, state.guard))
        continue;
      next.side_conditions.insert(
        next.side_conditions.end(),
        c.side_conditions.begin(),
        c.side_conditions.end());
      // the value is a polynomial over the pre-state of the transition, so
      // the order of the updates does not matter
      set_value(next, *target, c.value, false);
      apply_effects(next, its_reasont::kindt::MEMORY_WRITE, *target);
      havoc_dependents(next, *target);
      // a zero written at p is the terminator of p
      if(
        lvalue.id() == ID_dereference && c.value.is_zero() &&
        to_dereference_expr(lvalue).pointer().id() == ID_symbol)
      {
        const auto p = tracked_variable(to_dereference_expr(lvalue).pointer());
        if(p.has_value() && terminators.count(*p) != 0)
          set_value(next, terminators.at(*p), current_value(*p, next), false);
      }
      if(terminators.count(*target) != 0)
        update_terminator(std::move(next), *target, source, c.value, dest);
      else
        dest.push_back(std::move(next));
    }
    return;
  }
  if(lhs.id() == ID_symbol)
  {
    // an untracked variable, e.g. a struct or an array
    state.forget_reads_of(to_symbol_expr(lhs).get_identifier());
  }
  else if(!is_direct_lvalue(lhs))
    state.memory_reads.clear();
  else
  {
    for(const auto &identifier : find_symbol_identifiers(lhs))
      state.forget_reads_of(identifier);
  }
  apply_effects(state, its_reasont::kindt::MEMORY_WRITE, {});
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
  bool pure = false;
  bool has_body = false;
  if(callee.id() == ID_symbol)
  {
    const irep_idt &name = to_symbol_expr(callee).get_identifier();
    auto f = goto_model.goto_functions.function_map.find(name);
    has_body = f != goto_model.goto_functions.function_map.end() &&
               f->second.body_available();
    pure = !has_body && is_pure_nondet(name);
  }

  std::optional<its_vart> target;
  if(lhs.is_not_nil())
  {
    add_write_assumption(state, lhs);
    target = tracked_variable(
      lhs.id() == ID_symbol ? lhs : its_normalise_lvalue(lhs, ns));
    for(const auto &identifier : find_symbol_identifiers(lhs))
      state.forget_reads_of(identifier);
  }
  if(target.has_value())
  {
    its_conjunctiont constraints;
    const its_polynomialt result = fresh_variable(
      lhs.type(),
      make_reason(
        pure       ? its_reasont::kindt::NONDET
        : has_body ? its_reasont::kindt::CALL
                   : its_reasont::kindt::EXTERNAL,
        "return value of " + describe(ns, function, callee),
        state),
      constraints);
    state.guard.add(constraints);
    set_value(state, *target, result, false);
  }
  if(!pure || (lhs.is_not_nil() && !is_direct_lvalue(lhs)))
    state.memory_reads.clear();
  apply_effects(
    state,
    pure ? its_reasont::kindt::MEMORY_WRITE : its_reasont::kindt::CALL,
    target);
  if(target.has_value())
    havoc_dependents(state, *target);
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
    const irep_idt &identifier = pc->decl_symbol().get_identifier();
    state.forget_reads_of(identifier);
    const its_reasont reason = make_reason(
      its_reasont::kindt::UNINITIALISED,
      "declaration of " + describe(ns, function, pc->decl_symbol()),
      state);
    // the variable, its members and elements, and its address are new
    auto it = tracked.find(identifier);
    if(it != tracked.end())
      havoc(state, it->second, reason);
    auto locations = locations_of_symbol.find(identifier);
    if(locations != locations_of_symbol.end())
      for(const auto v : locations->second)
        havoc(state, v, reason);
    auto ghost = address_ghosts.find(pc->decl_symbol());
    if(ghost != address_ghosts.end())
      havoc(state, ghost->second, reason);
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
      state.memory_reads.clear();
      apply_effects(state, its_reasont::kindt::MEMORY_WRITE, {});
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

void goto_to_its_convertert::check_time() const
{
  if(
    options.max_seconds > 0 &&
    std::chrono::duration<double>(std::chrono::steady_clock::now() - started)
        .count() > options.max_seconds)
  {
    throw analysis_exceptiont{
      "ITS translation of '" + id2string(function) + "': more than " +
      std::to_string(options.max_seconds) + " seconds"};
  }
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
  std::size_t steps = 0;

  while(!stack.empty())
  {
    if(++steps % 1024 == 0)
      check_time();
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
    check_time();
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
    // the variables that became unknown and were not read again
    while(!f.state.havocked.empty())
      materialise(f.state, f.state.havocked.begin()->first);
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
    t.assumptions.assign(
      f.state.assumptions.begin(), f.state.assumptions.end());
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
  compute_relevant();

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

its_translation_contextt::its_translation_contextt(
  const goto_modelt &goto_model)
  : facts(its_compute_model_facts(
      goto_model.goto_functions,
      goto_model.symbol_table)),
    summaries(
      goto_model.goto_functions,
      namespacet{goto_model.symbol_table},
      facts)
{
}

itst goto_to_its(
  const goto_modelt &goto_model,
  const irep_idt &function,
  const goto_to_its_optionst &options,
  const its_translation_contextt &context,
  message_handlert &message_handler)
{
  return goto_to_its_convertert{
    goto_model, function, options, context, message_handler}();
}

itst goto_to_its(
  const goto_modelt &goto_model,
  const irep_idt &function,
  const goto_to_its_optionst &options,
  message_handlert &message_handler)
{
  const its_translation_contextt context{goto_model};
  return goto_to_its(goto_model, function, options, context, message_handler);
}

std::size_t its_inline_callees(
  goto_modelt &goto_model,
  const irep_idt &function,
  std::size_t size_limit,
  std::size_t max_instructions,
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
    std::size_t size = body.instructions.size();
    bool exhausted = false;
    for(auto i_it = body.instructions.begin(); i_it != body.instructions.end();
        ++i_it)
    {
      if(!i_it->is_function_call() || i_it->call_function().id() != ID_symbol)
        continue;
      const irep_idt &callee =
        to_symbol_expr(i_it->call_function()).get_identifier();
      if(!eligible(callee))
        continue;
      const std::size_t callee_size =
        functions.function_map.at(callee).body.instructions.size();
      if(max_instructions > 0 && size + callee_size > max_instructions)
      {
        exhausted = true;
        continue;
      }
      size += callee_size;
      calls.emplace_back(i_it, false);
    }
    if(calls.empty())
      break;
    goto_inlinet inliner{functions, ns, message_handler, false, false};
    inliner.goto_inline(calls, body, false);
    inlined += calls.size();
    functions.update();
    if(exhausted)
      break;
  }
  return inlined;
}
