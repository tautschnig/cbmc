/*******************************************************************\

Module: Performance findings: F7 accumulation quadratics

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings: F7, accumulation quadratics: each iteration of a
/// loop walks a collection, at a cost linear in its current size, and grows
/// the same collection by a constant number of items. The walk and the
/// growth may be in different callees, several calls down, in the
/// candidates of a call through a function pointer, or in an inner loop of
/// the same function (see doc/perf-analysis/design/accumulation-detector.md).

#include <util/arith_tools.h>
#include <util/expr_util.h>
#include <util/find_symbols.h>
#include <util/options.h>
#include <util/pointer_expr.h>
#include <util/simplify_expr.h>
#include <util/std_code.h>
#include <util/std_expr.h>
#include <util/std_types.h>
#include <util/symbol.h>

#include "perf_body_facts.h"
#include "perf_detector.h"
#include "perf_library.h"
#include "perf_util.h"

#include <cctype>

/// \return the path \p path of a callee in terms of the call's argument
///   \p argument, as text
static std::string
argument_path_text(const perf_patht &path, std::string argument)
{
  if(path.steps.empty())
    return argument;
  perf_patht p = path;
  // A list rooted at a global `g` (argument `&g`): the object is `g`.
  if(
    argument.size() > 1 && argument[0] == '&' &&
    argument.find_first_of(" +-*&()[]", 1) == std::string::npos)
  {
    p.root = perf_patht::roott::VARIABLE;
    argument = argument.substr(1);
  }
  else if(argument.find_first_of(" +-*&()[]") != std::string::npos)
    argument = "(" + argument + ")";
  if(
    !p.steps.empty() && p.steps.back().dereference &&
    p.steps.back().field.tag.empty())
  {
    p.steps.pop_back();
  }
  return p.to_string(argument);
}

/// \param path: a path of a callee's summary
/// \param arguments: the arguments of a call of the callee
/// \param ns: the namespace
/// \return the expression that \p path is rooted at in the caller: the
///   argument for a path rooted at a parameter, the address of the global
///   for a path rooted at a global; none if there is no such argument
static std::optional<exprt> f7_base(
  const perf_patht &path,
  const exprt::operandst &arguments,
  const namespacet &ns)
{
  if(path.root == perf_patht::roott::GLOBAL)
  {
    const symbolt *symbol = nullptr;
    if(ns.lookup(path.variable, symbol))
      return {};
    return exprt{address_of_exprt{symbol->symbol_expr()}};
  }
  if(
    path.root != perf_patht::roott::PARAMETER ||
    path.parameter >= arguments.size())
    return {};
  return skip_typecast(arguments[path.parameter]);
}

/// \return \p path of a callee's summary rooted at the parameter that
///   f7_base returns the argument of: a path rooted at a global becomes one
///   rooted at a parameter pointing to the global
static perf_patht f7_callee_path(const perf_patht &path)
{
  if(path.root != perf_patht::roott::GLOBAL)
    return path;
  perf_patht result;
  result.steps = path.steps;
  return result;
}

/// \return \p base and \p path with the members that \p path selects
///   within the object \p base points to moved into \p base (`p` and
///   `p->items.len` become `&p->items` and `len`), so that a walk through
///   `p` and a growth through `q = &p->items` name the same collection
static std::pair<exprt, std::vector<perf_path_stept>>
f7_normalised(const exprt &base, const perf_patht &path, const namespacet &ns)
{
  exprt b = base;
  std::vector<perf_path_stept> steps = path.steps;
  while(steps.size() > 1 && !steps.front().dereference &&
        b.type().id() == ID_pointer &&
        to_pointer_type(b.type()).base_type().id() == ID_struct_tag)
  {
    const struct_tag_typet &tag =
      to_struct_tag_type(to_pointer_type(b.type()).base_type());
    const perf_fieldt &field = steps.front().field;
    const struct_typet &s = ns.follow_tag(tag);
    if(
      field.tag != tag.get_identifier() || field.member.empty() ||
      !s.has_component(field.member))
    {
      break;
    }
    const exprt object = b.id() == ID_address_of
                           ? to_address_of_expr(b).object()
                           : exprt{dereference_exprt{b}};
    b = address_of_exprt{
      member_exprt{object, field.member, s.get_component(field.member).type()}};
    steps.erase(steps.begin());
  }
  return {b, steps};
}

/// \return true if \p path names a list (the first element, reached by a
///   dereference of the head holder) rather than an integer location
static bool is_list(const perf_patht &path)
{
  return !path.steps.empty() && path.steps.back().dereference &&
         path.steps.back().field.tag.empty();
}

/// \return true if \p increment, as source text, is a positive integer
///   constant (possibly with a suffix such as `1u` or `1ul`)
static bool constant_increment(const std::string &increment)
{
  std::size_t digits = 0;
  while(digits < increment.size() && std::isdigit(increment[digits]))
    ++digits;
  if(digits == 0 || increment.find_first_not_of('0') >= digits)
    return false;
  return increment.find_first_not_of("uUlL", digits) == std::string::npos;
}

/// \return the smallest of \p caps whose value is known, else the first
static std::optional<perf_finding_capt>
smallest_cap(const std::vector<perf_finding_capt> &caps)
{
  std::optional<perf_finding_capt> result;
  for(const auto &cap : caps)
  {
    if(
      !result.has_value() ||
      (cap.value.has_value() &&
       (!result->value.has_value() || *cap.value < *result->value)))
    {
      result = cap;
    }
  }
  return result;
}

/// Record \p cap in \p record: as the finding's cap if its value is known;
/// a limit of unknown value (a member that the model never stores a
/// constant in) may be a capacity that the input sets, so it is only noted.
static void
set_cap(perf_findingt &record, const std::optional<perf_finding_capt> &cap)
{
  if(!cap.has_value())
    return;
  if(cap->value.has_value())
  {
    record.cap = cap;
    record.notes.push_back("cap: " + cap->text);
  }
  else
    record.notes.push_back("not taken as a cap: " + cap->text);
}

bool perf_detectort::lazily_assigned(
  const loop_contextt &loop,
  const irep_idt &identifier) const
{
  // Every assignment of the variable in the loop runs only when the
  // variable is NULL: `if(seq == NULL) seq = create();`.
  const auto definitions = context.definitions.find(identifier);
  if(definitions == context.definitions.end())
    return false;
  const symbol_exprt *symbol = nullptr;
  auto null_edge = [&](goto_programt::const_targett g)
    -> std::optional<goto_programt::const_targett>
  {
    exprt c = skip_typecast(g->condition());
    bool polarity = true;
    while(c.id() == ID_not)
    {
      polarity = !polarity;
      c = skip_typecast(to_not_expr(c).op());
    }
    if(c.id() != ID_equal && c.id() != ID_notequal)
      return {};
    const exprt &a = skip_typecast(to_binary_expr(c).lhs());
    const exprt &b = skip_typecast(to_binary_expr(c).rhs());
    const exprt &other = a.id() == ID_symbol ? b : a;
    const exprt &variable = a.id() == ID_symbol ? a : b;
    if(
      variable.id() != ID_symbol ||
      to_symbol_expr(variable).identifier() != identifier ||
      !(other.is_constant() && to_constant_expr(other).is_null_pointer()))
    {
      return {};
    }
    symbol = &to_symbol_expr(variable);
    // The jump is taken when the variable is NULL if the (negated)
    // condition says `== NULL`.
    const bool jump_if_null = (c.id() == ID_equal) == polarity;
    return jump_if_null ? g->get_target() : std::next(g);
  };
  bool any = false;
  for(const auto &d : definitions->second)
  {
    if(!loop.contains(d))
      continue;
    any = true;
    bool guarded = false;
    for(const auto &g : *loop.loop)
    {
      if(!g->is_goto() || !g->has_condition() || g->targets.size() != 1)
        continue;
      const auto edge = null_edge(g);
      if(!edge.has_value())
        continue;
      // Is d reachable from the header, within the loop, without the edge?
      std::set<unsigned> seen{loop.header->location_number};
      std::vector<goto_programt::const_targett> work{loop.header};
      bool reached = false;
      while(!work.empty() && !reached)
      {
        const auto t = work.back();
        work.pop_back();
        for(const auto &successor :
            context.goto_function.body.get_successors(t))
        {
          if((t == g && successor == *edge) || !loop.contains(successor))
            continue;
          if(successor == d)
            reached = true;
          if(seen.insert(successor->location_number).second)
            work.push_back(successor);
        }
      }
      if(!reached)
      {
        guarded = true;
        break;
      }
    }
    if(!guarded)
      return false;
  }
  return any && symbol != nullptr;
}

std::optional<std::string> perf_detectort::f7_limited(
  const loop_contextt &loop,
  const f7_sitet &walk,
  bool decreases) const
{
  // A call in the loop that resets or decreases the collection, or compares
  // its size with a constant capacity.
  for(const auto &t : loop.calls)
  {
    const auto &arguments = t->call_arguments();
    for(const auto &target : context.call_targets(t))
    {
      const function_summaryt *summary = context.body_summary(target);
      if(summary == nullptr)
        continue;
      // A call that may increase the size in net (it also resets or
      // decreases it on other paths) is growth, not a limit.
      bool net = false;
      for(const auto &path : summary->net_grown_fields)
      {
        net |= path.steps == walk.path.steps &&
               f7_base(path, arguments, context.ns) == walk.base;
      }
      if(net)
        continue;
      for(const auto &pair :
          {std::make_pair(&summary->reset_fields, "resets"),
           std::make_pair(&summary->shrunk_fields, "decreases"),
           std::make_pair(&summary->reset_lists, "empties")})
      {
        for(const auto &path : *pair.first)
        {
          if(
            path.steps == walk.path.steps &&
            f7_base(path, arguments, context.ns) == walk.base &&
            (decreases || pair.first != &summary->shrunk_fields))
          {
            return "`" + id2string(target) + "` " + pair.second + " " +
                   (f7_list(walk.path, walk.base).value_or(false)
                      ? "the list"
                      : "the size") +
                   perf_line_of(*t);
          }
        }
      }
    }
  }
  return {};
}

bool perf_detectort::f7_truncations_only(
  const loop_contextt &loop,
  const f7_sitet &walk) const
{
  for(const auto &t : loop.calls)
  {
    const auto &arguments = t->call_arguments();
    for(const auto &target : context.call_targets(t))
    {
      const function_summaryt *summary = context.body_summary(target);
      if(summary == nullptr)
        continue;
      for(const auto &path : summary->shrunk_fields)
      {
        if(
          path.steps == walk.path.steps &&
          f7_base(path, arguments, context.ns) == walk.base &&
          summary->truncated_fields.count(path) == 0)
        {
          return false;
        }
      }
    }
  }
  return true;
}

/// \return the type of member \p field, if it can be looked up
static std::optional<typet>
member_type(const namespacet &ns, const perf_fieldt &field)
{
  const symbolt *tag = nullptr;
  if(field.member.empty() || ns.lookup(field.tag, tag))
    return {};
  const typet &type = tag->type;
  if(type.id() != ID_struct && type.id() != ID_union)
    return {};
  for(const auto &component : to_struct_union_type(type).components())
  {
    if(component.get_name() == field.member)
      return component.type();
  }
  return {};
}

/// \return the members that may hold the head of a list at a run-time
///   offset in a struct member (`*p->headers_in` for nginx's
///   `(ngx_table_elt_t **)((char *)&r->headers_in + offset)`): the pointer
///   members of the struct, if \p path is such a head; else none
static std::optional<std::set<perf_fieldt>>
offset_head_members(const namespacet &ns, const perf_patht &path)
{
  if(
    path.steps.size() < 2 || !path.steps.back().field.tag.empty() ||
    !path.steps.back().dereference)
  {
    return {};
  }
  const perf_fieldt &member = path.steps[path.steps.size() - 2].field;
  const auto type = member_type(ns, member);
  if(!type.has_value() || type->id() != ID_struct_tag)
    return {};
  const irep_idt &tag = to_struct_tag_type(*type).get_identifier();
  std::set<perf_fieldt> result;
  for(const auto &component :
      ns.follow_tag(to_struct_tag_type(*type)).components())
  {
    if(component.type().id() == ID_pointer)
      result.insert(perf_fieldt{tag, component.get_name()});
  }
  return result;
}

/// \return true if \p type is an integer type
static bool integer_type(const typet &type)
{
  return type.id() == ID_signedbv || type.id() == ID_unsignedbv ||
         type.id() == ID_c_bit_field;
}

std::optional<bool>
perf_detectort::f7_list(const perf_patht &path, const exprt &base) const
{
  if(is_list(path))
  {
    // The head is a pointer loaded from memory (not the node a parameter
    // points to, such as the node a tree insertion climbs from), to a
    // struct: a pointer to an integer is a size kept elsewhere.
    // The dereferences at the end of the path, and the member they start
    // from: `*p->head`, or `**p->buckets` for an array of heads that a
    // pointer points to (paths do not distinguish array elements).
    std::size_t i = path.steps.size();
    std::size_t dereferences = 0;
    while(i > 0 && path.steps[i - 1].field.tag.empty())
    {
      dereferences += path.steps[i - 1].dereference ? 1 : 0;
      --i;
    }
    // The member's own step may dereference before selecting it.
    std::optional<typet> type;
    if(i > 0)
      type = member_type(context.ns, path.steps[i - 1].field);
    else if(base.is_not_nil() && base.type().id() == ID_pointer)
    {
      // Only dereferences of what the argument points to (a head holder
      // passed by address, or a global).
      type = to_pointer_type(base.type()).base_type();
    }
    else
      return {};
    // A head at a run-time offset in a struct member (nginx's
    // `(ngx_table_elt_t **)((char *)&r->headers_in + offset)`): the path
    // dereferences the struct itself; the head is one of its pointer
    // members.
    if(
      type.has_value() && dereferences == 1 &&
      (type->id() == ID_struct_tag || type->id() == ID_union_tag))
    {
      return true;
    }
    for(; type.has_value() && dereferences > 0; --dereferences)
    {
      if(type->id() == ID_array)
        type = to_array_type(*type).element_type();
      if(type->id() != ID_pointer)
        return {};
      type = to_pointer_type(*type).base_type();
    }
    // An array of heads (buckets).
    if(type.has_value() && type->id() == ID_array)
      type = to_array_type(*type).element_type();
    if(!type.has_value())
      return {};
    if(type->id() == ID_struct_tag || type->id() == ID_union_tag)
      return true;
    if(integer_type(*type))
      return false;
    return {};
  }
  // A size: an integer member.
  const auto field = path.last_field();
  if(!field.has_value())
    return {};
  const auto type = member_type(context.ns, *field);
  if(type.has_value() && integer_type(*type))
    return false;
  return {};
}

const std::set<unsigned> &
perf_detectort::once_region(const loop_contextt &loop) const
{
  auto entry = once_regions.find(loop.header->location_number);
  if(entry == once_regions.end())
  {
    entry = once_regions
              .emplace(
                loop.header->location_number,
                perf_once_region(context, true, loop.loop))
              .first;
  }
  return entry->second;
}

std::vector<perf_detectort::f7_sitet>
perf_detectort::f7_sites(const loop_contextt &loop, bool growth) const
{
  std::vector<f7_sitet> result;
  const std::set<unsigned> &once = once_region(loop);
  for(const auto &t : loop.calls)
  {
    if(
      growth &&
      (!continues_iterating(loop, t) || once.count(t->location_number) != 0))
      continue;
    const irep_idt name = perf_callee_name(t->call_function());
    const std::vector<irep_idt> targets = context.call_targets(t);
    const bool through_pointer = targets.size() != 1 ||
                                 targets.front() != name ||
                                 t->call_function().id() != ID_symbol;
    const auto &arguments = t->call_arguments();
    for(const auto &target : targets)
    {
      if(perf_library_effects(target).has_value())
        continue;
      const function_summaryt *summary = context.body_summary(target);
      if(summary == nullptr)
        continue;
      auto add = [&](const perf_patht &path, const std::string &increment)
      {
        const auto base = f7_base(path, arguments, context.ns);
        if(
          !base.has_value() ||
          !f7_list(f7_callee_path(path), *base).has_value())
          return;
        f7_sitet site;
        site.call = t;
        site.callee = target;
        site.through_pointer = through_pointer;
        site.base = *base;
        site.path = f7_callee_path(path);
        site.summary_path = path;
        site.increment = increment;
        const auto bucket = summary->buckets.find(path);
        if(bucket != summary->buckets.end())
          site.bucket = bucket->second;
        result.push_back(site);
      };
      // A walk that consumes the collection (it is emptied on every path
      // through the walk: `drain(..)`, a walk and a `clear`) costs O(n)
      // once per n additions: not a walk per iteration.
      auto consumed = [&](const perf_patht &path)
      { return !growth && summary->consumed_paths.count(path) != 0; };
      // Through a function pointer only the steps of one candidate (walk
      // and growth in the same call) make a finding; the growths of all
      // candidates count as growth, not as resets.
      for(const auto &step : summary->steps)
      {
        if(!consumed(step.first))
          add(step.first, step.second);
      }
      if(through_pointer && !growth)
        continue;
      if(growth)
      {
        for(const auto &grown : summary->grown_fields)
          add(grown.first, grown.second);
        for(const auto &list : summary->grown_lists)
          add(list, "1");
      }
      else
      {
        for(const auto &path : summary->cost.paths)
        {
          if(!consumed(path))
            add(path, {});
        }
      }
    }
  }
  return result;
}

bool perf_detectort::in_inner_loop(
  const loop_contextt &loop,
  goto_programt::const_targett a,
  goto_programt::const_targett b) const
{
  for(const auto &inner : natural_loops.loop_map)
  {
    if(
      inner.first != loop.header && loop.contains(inner.first) &&
      inner.second.contains(a) && inner.second.contains(b))
    {
      return true;
    }
  }
  return false;
}

void perf_detectort::detect_f7(const loop_contextt &loop)
{
  detect_f7_nested(loop);
  const std::vector<f7_sitet> walks = f7_sites(loop, false);
  if(walks.empty())
    return;
  const std::vector<f7_sitet> growths = f7_sites(loop, true);
  for(const auto &walk : walks)
  {
    std::set<irep_idt> growing;
    std::optional<f7_sitet> growth;
    const auto walked = f7_normalised(walk.base, walk.path, context.ns);
    for(const auto &g : growths)
    {
      if(
        (g.base != walk.base || g.path.steps != walk.path.steps) &&
        f7_normalised(g.base, g.path, context.ns) != walked)
      {
        continue;
      }
      // Every call that grows the collection is not a reset of it.
      growing.insert(g.callee);
      growing.insert(perf_callee_name(g.call->call_function()));
      // A growth through a function pointer counts only together with the
      // walk of the same candidate.
      if(
        (g.through_pointer || walk.through_pointer) &&
        (g.call != walk.call || g.callee != walk.callee))
      {
        continue;
      }
      // Prefer growth by a constant, then by the walking call itself.
      const bool constant = constant_increment(g.increment);
      if(
        !growth.has_value() ||
        (constant && !constant_increment(growth->increment)) ||
        (constant == constant_increment(growth->increment) &&
         g.call == walk.call && growth->call != walk.call))
      {
        growth = g;
      }
    }
    // Reported at the innermost loop that repeats both.
    if(!growth.has_value())
      growth = f7_own_growth(loop, walk);
    if(!growth.has_value() || in_inner_loop(loop, walk.call, growth->call))
      continue;
    f7_report(loop, walk, *growth, growing);
  }
}

std::optional<perf_detectort::f7_sitet> perf_detectort::f7_own_growth(
  const loop_contextt &loop,
  const f7_sitet &walk) const
{
  // Sizes only: a list that the loop links into is not an increment.
  if(f7_list(walk.path, walk.base).value_or(true))
    return {};
  const auto object = context.value_path(walk.base, true);
  if(!object.has_value())
    return {};
  const auto size = perf_substitute(walk.path, *object);
  if(!size.has_value())
    return {};
  for(const auto &t : *loop.loop)
  {
    if(!t->is_assign())
      continue;
    const auto path = context.lvalue_path(t->assign_lhs(), true);
    if(
      !path.has_value() || !(*path == *size) || !continues_iterating(loop, t) ||
      once_region(loop).count(t->location_number) != 0)
    {
      continue;
    }
    const exprt &rhs = skip_typecast(t->assign_rhs());
    if(rhs.id() != ID_plus || rhs.operands().size() != 2)
      continue;
    for(std::size_t i = 0; i < 2; ++i)
    {
      const auto value =
        numeric_cast<mp_integer>(skip_typecast(rhs.operands()[1 - i]));
      const auto read =
        context.lvalue_path(skip_typecast(rhs.operands()[i]), true);
      if(value.has_value() && *value >= 1 && read.has_value() && *read == *size)
      {
        f7_sitet growth;
        growth.call = t;
        growth.own = true;
        growth.base = walk.base;
        growth.path = walk.path;
        growth.increment = integer2string(*value);
        return growth;
      }
    }
  }
  return {};
}

bool perf_detectort::f7_may_write_size(
  const exprt &lhs,
  const perf_fieldt &size) const
{
  if(const auto written = context.typed_member(lhs))
    return context.type_facts.overlaps(*written, size);
  const typet &type = lhs.type();
  // A write of a whole struct or union writes all its members.
  if(
    type.id() == ID_struct_tag || type.id() == ID_union_tag ||
    type.id() == ID_struct || type.id() == ID_union)
  {
    for(const auto &field : perf_whole_object_fields(type, context.ns))
    {
      if(context.type_facts.overlaps(field, size))
        return true;
    }
    return false;
  }
  if(lhs.id() == ID_member)
  {
    const auto field = perf_member_field(lhs, context.ns);
    if(field.has_value() && context.type_facts.overlaps(*field, size))
      return true;
  }
  // A write through a pointer to a scalar (or into an array reached through
  // a pointer) can modify the member only if its address is taken, and
  // only with an integer value: not a pointer or floating-point value.
  return context.type_facts.is_address_taken(size) && type.id() != ID_pointer &&
         type.id() != ID_floatbv;
}

void perf_detectort::f7_report(
  const loop_contextt &loop,
  const f7_sitet &walk,
  const f7_sitet &growth,
  const std::set<irep_idt> &growing)
{
  if(
    f4_reported.count(
      {loop.header->location_number, walk.call->location_number}) != 0)
  {
    return;
  }
  const std::string text =
    argument_path_text(walk.path, context.to_string(walk.base));
  if(!edited.insert({loop.header->location_number, text}).second)
    return;
  perf_findingt record = make_record("F7", loop, walk.call);
  if(walk.callee != record.callee)
    record.callee = walk.callee;
  const bool list = f7_list(walk.path, walk.base).value_or(false);
  // One finding per loop and call: further collections are notes.
  const auto key =
    std::make_pair(loop.header->location_number, walk.call->location_number);

  if(walk.bucket.has_value() && !walk.bucket->fixed)
  {
    record.reason =
      "`" + text + "` is one bucket of the table at `" +
      argument_path_text(walk.bucket->array, context.to_string(walk.base)) +
      "`, whose bucket array may be reallocated as it grows (amortised "
      "constant per call)";
    dropped.push_back(record);
    return;
  }
  // Candidates that the default mode drops and --perf-recall reports with
  // low confidence (the reasons are joined).
  auto low_confidence = [&](const std::string &reason)
  {
    if(!recall())
    {
      record.reason = reason;
      dropped.push_back(record);
      return false;
    }
    record.low_confidence = record.low_confidence.has_value()
                              ? *record.low_confidence + "; " + reason
                              : reason;
    return true;
  };
  if(!list && !constant_increment(growth.increment))
  {
    if(!low_confidence(
         "`" + text + "` grows by a variable amount (" + growth.increment +
         "), not by a constant number of items: a byte count or a cursor "
         "rather than a number of items, unless each growth adds at least "
         "one item"))
    {
      return;
    }
  }
  // Conditional growth. A collection rooted at a global is the same object
  // in every iteration, so the identity side conditions hold trivially; but
  // a growing call may grow it only on a rare path (a per-connection or
  // per-table list): only growth on every call, or for a new key, counts.
  // A growth only for a new key happens at most once if the key is the
  // same in every iteration.
  const bool global = walk.summary_path.root == perf_patht::roott::GLOBAL ||
                      growth.summary_path.root == perf_patht::roott::GLOBAL;
  const f7_conditiont condition = f7_condition(loop, walk, growth);
  const std::string grower =
    growth.own ? std::string{"the loop"} : "`" + id2string(growth.callee) + "`";
  std::optional<std::string> new_key_note;
  if(
    condition.known && condition.kind == perf_growth_conditiont::kindt::NEW_KEY)
  {
    if(f7_key_invariant(loop, condition))
    {
      if(!low_confidence(
           grower + " grows `" + text + "` only for a new key (" +
           condition.text +
           "), and the key is the same in every iteration: at most one "
           "growth"))
      {
        return;
      }
    }
    else if(global && condition.also_guarded)
    {
      if(!low_confidence(
           "`" + text + "` is rooted at a global, and " + grower +
           " grows it only for a new key (" + condition.text +
           ") and under another condition"))
      {
        return;
      }
    }
    else
    {
      new_key_note = grower + " grows it only for a new key (" +
                     condition.text +
                     "): n iterations with D distinct keys cost O(n*D), "
                     "quadratic if the keys are mostly distinct";
    }
  }
  else if(
    global && !(condition.known &&
                condition.kind == perf_growth_conditiont::kindt::UNCONDITIONAL))
  {
    if(!low_confidence(
         "`" + text +
         "` is rooted at a global: the same object in every iteration, but " +
         grower +
         (condition.known && !condition.text.empty()
            ? " grows it only if " + condition.text
            : std::string{" may grow it only on some of its paths"})))
    {
      return;
    }
  }
  {
    std::optional<std::string> limited =
      list ? std::optional<std::string>{}
           : growth_limited(walk.path, growing, false);
    if(!limited.has_value())
      limited = f7_limited(loop, walk);
    // An edit in place: a call in the loop decreases the size and another
    // increases it by a variable amount (glib's g_string_replace erases and
    // inserts per match), or only truncates it to a position (url's path
    // parser: each `..` truncates the serialization to a slash and searches
    // it from its end, and the part before the path stays). Each iteration
    // costs O(size) whether or not the size grows; reported with
    // --perf-recall only.
    const bool edit = limited.has_value() && !list &&
                      (!constant_increment(growth.increment) ||
                       f7_truncations_only(loop, walk)) &&
                      recall() &&
                      !growth_limited(walk.path, growing, false).has_value() &&
                      !f7_limited(loop, walk, false).has_value();
    if(edit)
    {
      low_confidence(
        "the loop also decreases `" + text + "` (" + *limited +
        "): an edit in place, each iteration costs O(`" + text +
        "`) whether or not it grows");
    }
    else if(limited.has_value())
    {
      record.reason = "no evidence that `" + text + "` grows: " + *limited;
      dropped.push_back(record);
      return;
    }
  }
  // Growth only while the collection is empty (`if(!c->head) init(c);`)
  // happens once until it is emptied.
  if(
    const function_summaryt *summary =
      growth.own ? nullptr : context.body_summary(growth.callee))
  {
    if(summary->empty_growth.count(growth.path) != 0)
    {
      record.reason = "no evidence that `" + text + "` grows: `" +
                      id2string(growth.callee) +
                      "` only grows it while it is empty (a lazy "
                      "initialisation)" +
                      perf_line_of(*growth.call);
      dropped.push_back(record);
      return;
    }
  }

  {
    std::optional<std::string> reason =
      f7_judge(loop, walk, growth, growing, text, record);
    if(reason.has_value())
    {
      // The loop switches the collection only on some paths (a parser's
      // current element, set by another kind of token): runs of iterations
      // on the other paths walk and grow the same collection.
      if(const auto restricted = f7_without_switches(loop, walk, growth))
      {
        const loop_contextt runs =
          make_loop_context(loop.header, restricted->first);
        perf_findingt trial = record;
        if(!f7_judge(runs, walk, growth, growing, text, trial).has_value())
        {
          record = trial;
          record.evidence = perf_evidencet::ASSUMED;
          record.notes.push_back(
            "assumes runs of iterations that do not switch the collection: "
            "the loop may switch or write it only on other paths (lines " +
            restricted->second + "): " + *reason);
          reason.reset();
        }
      }
      if(reason.has_value())
      {
        record.reason = *reason;
        dropped.push_back(record);
        return;
      }
    }
  }
  if(new_key_note.has_value())
  {
    record.notes.push_back(*new_key_note);
  }
  else if(
    condition.known &&
    condition.kind == perf_growth_conditiont::kindt::GUARDED &&
    !condition.text.empty())
  {
    record.notes.push_back(grower + " grows it only if " + condition.text);
  }
  std::set<irep_idt> skip = growing;
  skip.insert(walk.callee);
  for(const auto &name : skip)
  {
    const function_summaryt *summary = context.body_summary(name);
    if(summary != nullptr && summary->effects.unknown)
    {
      record.evidence = perf_evidencet::ASSUMED;
      record.notes.push_back(
        "assumes that `" + id2string(name) + "` does not reset `" + text +
        "` (it calls functions with unknown effects)");
    }
  }
  if(walk.through_pointer)
  {
    record.evidence = perf_evidencet::ASSUMED;
    record.notes.push_back(
      "assumes that the call through a function pointer calls `" +
      id2string(walk.callee) + "` (one of its candidates)");
  }

  const std::string grows_by =
    growth.increment.empty() ? std::string{"1"} : growth.increment;
  const std::string what = list ? "the list `" + text + "`" : "`" + text + "`";
  const std::string walks = "`" + id2string(walk.callee) +
                            "` takes time linear in " +
                            (list ? "the length of " : "the value of ") + what;
  if(growth.call == walk.call && growth.callee == walk.callee)
  {
    record.notes.push_back(
      walks + " and grows it by " + grows_by + " per call (from its summary)");
  }
  else
  {
    record.notes.push_back(walks + " (from its summary)");
    if(growth.own)
    {
      record.notes.push_back(
        "the loop increases it by " + grows_by + perf_line_of(*growth.call));
    }
    else
    {
      record.notes.push_back(
        "`" + id2string(growth.callee) + "` grows it by " + grows_by +
        " per call (from its summary)" + perf_line_of(*growth.call));
    }
  }
  if(walk.bucket.has_value())
  {
    record.notes.push_back(
      "the collection is one bucket of the fixed-size array `" +
      argument_path_text(walk.bucket->array, context.to_string(walk.base)) +
      "`: O(n^2 / buckets)");
  }
  record.size_expression =
    "each iteration costs O(" + std::string{list ? "length of " : ""} + "`" +
    text + "`) and grows it by " + grows_by + ": O(n^2) for n iterations";
  set_cap(record, f7_cap(loop, walk, growth));
  record.fix = list ? "keep a pointer to the tail, or an index (e.g. a hash "
                      "table) of the list, instead of walking it per call"
                    : "keep an index (e.g. a hash table) of the collection, "
                      "or add without searching or moving and sort or "
                      "deduplicate once after the loop";
  auto &by_call =
    record.low_confidence.has_value() ? f7_low_reported : f7_reported;
  const auto first_reported = by_call.find(key);
  if(first_reported != by_call.end())
  {
    perf_findingt &first = findings[first_reported->second];
    first.notes.push_back(
      "also: " + record.size_expression + " (" + record.notes.front() + ")");
    return;
  }
  by_call.emplace(key, findings.size());
  findings.push_back(record);
}

bool perf_detectort::recall() const
{
  return options.get_bool_option("perf-recall");
}

std::optional<std::string> perf_detectort::f7_judge(
  const loop_contextt &loop,
  const f7_sitet &walk,
  const f7_sitet &growth,
  const std::set<irep_idt> &growing,
  const std::string &text,
  perf_findingt &record) const
{
  // A local collection replaced in each iteration before the walk
  // (`let mut parts = vec![]` in the loop's body) accumulates only within
  // the iteration.
  if(const auto fresh = fresh_in_iteration(loop, walk.base, walk.call))
  {
    return "`" + text + "` is created anew in each iteration" +
           perf_line_of(**fresh) + ", before the walk";
  }
  const bool list = f7_list(walk.path, walk.base).value_or(false);
  // The pointers loaded on the way to the collection (other than the holder
  // of a list's head, which an insertion writes) must not change in the
  // loop, also not in the own code of the calls that walk and grow it
  // (their callees' writes are field-based and include rare cleanup paths):
  // otherwise each call may walk a different collection.
  std::set<perf_fieldt> way = walk.path.loaded_fields();
  if(list && walk.path.steps.size() >= 2)
    way.erase(walk.path.steps[walk.path.steps.size() - 2].field);
  for(const auto &t : loop.calls)
  {
    for(const auto &target : context.call_targets(t))
    {
      const function_summaryt *summary = context.body_summary(target);
      if(summary == nullptr)
        continue;
      for(const auto &written : summary->own_written_fields)
      {
        for(const auto &field : way)
        {
          if(context.type_facts.overlaps(written, field))
          {
            return "`" + id2string(target) + "` writes `" + field.to_string() +
                   "`" + perf_line_of(*t) + ", on the way to `" + text +
                   "`: each call may walk a different collection";
          }
        }
      }
      // A callee that stores a new pointer (not NULL, as cleanup code does)
      // in a member on the way: `am->state = to` for a new automaton state.
      for(const auto &switched : summary->switched_fields)
      {
        for(const auto &field : way)
        {
          if(context.type_facts.overlaps(switched, field))
          {
            return "`" + id2string(target) +
                   "` or a function it calls stores a new pointer in `" +
                   field.to_string() + "`" + perf_line_of(*t) +
                   ", on the way to `" + text +
                   "`: each call may walk a different collection";
          }
        }
      }
    }
  }

  // The object must be the same in every iteration, and the members on the
  // way must not be reset other than by the calls that grow it.
  // The size itself: calls that reset or decrease it were checked above
  // (path-based, f7_limited); field-based writes by calls would include the
  // growth. Direct writes in the loop are checked here.
  std::set<perf_fieldt> fields = walk.path.loaded_fields();
  // A head at a run-time offset in a struct member is one of its pointer
  // members: writes of its other members do not change the list.
  if(list)
  {
    if(const auto heads = offset_head_members(context.ns, walk.path))
    {
      fields.erase(walk.path.steps[walk.path.steps.size() - 2].field);
      fields.insert(heads->begin(), heads->end());
    }
  }
  if(const auto size = walk.path.last_field())
  {
    for(const auto &t : loop.memory_writes)
    {
      // The loop's own increments of the size are its growth.
      if(growth.own && t == growth.call)
        continue;
      const exprt &lhs = t->is_assign() ? t->assign_lhs() : t->call_lhs();
      if(
        f7_may_write_size(lhs, *size) &&
        context.may_alias(t, address_of_exprt{lhs}, walk.base))
      {
        const std::string written_text = context.to_string(lhs);
        return "the loop writes `" + written_text + "`" + perf_line_of(*t) +
               (written_text == text ? std::string{}
                                     : ", which may be `" + text + "`");
      }
    }
  }
  std::set<irep_idt> skip = growing;
  skip.insert(walk.callee);
  // A pointer that the loop assigns only while it is NULL (lazy creation)
  // is the same object once it is set.
  const bool lazy =
    walk.base.id() == ID_symbol &&
    lazily_assigned(loop, to_symbol_expr(walk.base).identifier());
  auto check = [&](interferencet &why)
  {
    if(lazy || value_invariant(loop, walk.call, walk.base, walk.call, why))
      field_interference(loop, fields, &walk.base, walk.call, skip, why);
    return !why.found;
  };
  interferencet strict;
  if(!check(strict))
  {
    interferencet assumed;
    assumed.ignore_unknown_calls = true;
    assumed.trust_summaries = true;
    if(!check(assumed))
    {
      std::string reason =
        "the collection may differ between iterations: " + strict.reason;
      if(assumed.reason != strict.reason)
        reason += "; also " + assumed.reason;
      return reason;
    }
    record.evidence = perf_evidencet::ASSUMED;
    for(const auto &name : assumed.assumed_callees)
    {
      record.notes.push_back(
        "assumes that `" + name + "` does not reset `" + text + "`");
    }
  }
  if(lazy)
  {
    record.notes.push_back(
      "`" + context.to_string(walk.base) +
      "` is assigned in the loop only while it is NULL");
  }
  return {};
}

/// \return the location numbers of the instructions of \p loop on a cycle
///   through its header that avoids the instructions \p avoid
static std::set<unsigned> cycles_avoiding(
  const function_contextt &context,
  const loop_contextt &loop,
  const std::set<unsigned> &avoid)
{
  const auto &body = context.goto_function.body;
  std::set<unsigned> forward{loop.header->location_number};
  std::vector<goto_programt::const_targett> work{loop.header};
  while(!work.empty())
  {
    const auto t = work.back();
    work.pop_back();
    for(const auto &successor : body.get_successors(t))
    {
      if(
        loop.contains(successor) && successor != loop.header &&
        avoid.count(successor->location_number) == 0 &&
        forward.insert(successor->location_number).second)
      {
        work.push_back(successor);
      }
    }
  }
  // Backward: those from which the header is reached avoiding them.
  std::map<unsigned, std::vector<goto_programt::const_targett>> predecessors;
  for(const auto &t : *loop.loop)
  {
    for(const auto &successor : body.get_successors(t))
      predecessors[successor->location_number].push_back(t);
  }
  std::set<unsigned> backward;
  for(const auto &t : loop.latches)
  {
    if(
      forward.count(t->location_number) != 0 &&
      backward.insert(t->location_number).second)
    {
      work.push_back(t);
    }
  }
  while(!work.empty())
  {
    const auto t = work.back();
    work.pop_back();
    if(t == loop.header)
      continue;
    for(const auto &predecessor : predecessors[t->location_number])
    {
      if(
        loop.contains(predecessor) &&
        forward.count(predecessor->location_number) != 0 &&
        backward.insert(predecessor->location_number).second)
      {
        work.push_back(predecessor);
      }
    }
  }
  return backward;
}

std::optional<std::pair<natural_loopst::loopt, std::string>>
perf_detectort::f7_without_switches(
  const loop_contextt &loop,
  const f7_sitet &walk,
  const f7_sitet &growth) const
{
  // The instructions that may switch the collection or write the members
  // it is reached through: assignments of the pointer it is reached
  // through, direct writes of those members, and calls that write them (in
  // their own code, by storing a new pointer, or with unknown effects).
  // Writes of the collection itself (its size, or a list's head holder)
  // are not avoided: a reset on another path still limits the runs.
  std::set<perf_fieldt> way = walk.path.loaded_fields();
  if(
    f7_list(walk.path, walk.base).value_or(false) &&
    walk.path.steps.size() >= 2)
    way.erase(walk.path.steps[walk.path.steps.size() - 2].field);
  std::set<unsigned> candidates;
  auto on_way = [&](const perf_fieldt &written)
  {
    for(const auto &field : way)
    {
      if(context.type_facts.overlaps(written, field))
        return true;
    }
    return false;
  };
  for(const auto &t : *loop.loop)
  {
    if(t == walk.call || t == growth.call)
      continue;
    if(t->is_assign() || t->is_function_call())
    {
      const exprt &lhs = t->is_assign() ? t->assign_lhs() : t->call_lhs();
      if(lhs.is_not_nil() && lhs == walk.base)
        candidates.insert(t->location_number);
      else if(lhs.is_not_nil() && lhs.id() != ID_symbol)
      {
        if(const auto field = perf_member_field(lhs, context.ns))
        {
          if(on_way(*field))
            candidates.insert(t->location_number);
        }
      }
    }
    if(!t->is_function_call())
      continue;
    const perf_effectst effects = context.call_effects(t);
    bool writes = effects.unknown || effects.untyped_writes_anywhere;
    for(const auto &written : effects.written_fields)
      writes |= on_way(written);
    for(const auto &target : context.call_targets(t))
    {
      const function_summaryt *summary = context.body_summary(target);
      if(summary == nullptr)
        continue;
      for(const auto &switched : summary->switched_fields)
        writes |= on_way(switched);
    }
    if(writes)
      candidates.insert(t->location_number);
  }
  if(candidates.empty())
    return {};
  auto keeps_steps = [&](const std::set<unsigned> &cycles)
  {
    return cycles.count(walk.call->location_number) != 0 &&
           cycles.count(growth.call->location_number) != 0 &&
           cycles.count(loop.header->location_number) != 0;
  };
  // Those on every cycle through the walk and the growth cannot be avoided.
  std::set<unsigned> avoid;
  for(const auto &candidate : candidates)
  {
    if(keeps_steps(cycles_avoiding(context, loop, {candidate})))
      avoid.insert(candidate);
  }
  if(avoid.empty())
    return {};
  const std::set<unsigned> cycles = cycles_avoiding(context, loop, avoid);
  if(!keeps_steps(cycles))
    return {};
  std::string lines;
  std::size_t listed = 0;
  for(const auto &t : *loop.loop)
  {
    if(avoid.count(t->location_number) == 0)
      continue;
    if(++listed > 6)
    {
      lines += ", ...";
      break;
    }
    lines +=
      (lines.empty() ? "" : ", ") + id2string(t->source_location().get_line());
  }
  natural_loopst::loopt restricted;
  for(const auto &t : *loop.loop)
  {
    if(cycles.count(t->location_number) != 0)
      restricted.insert_instruction(t);
  }
  return std::make_pair(std::move(restricted), lines);
}

void perf_detectort::detect_f7_nested(const loop_contextt &loop)
{
  // Exit conditions of the outer loop: a variable they mention counts the
  // loop's own iterations, not collected items.
  std::vector<exprt> exits;
  for(const auto &t : *loop.loop)
  {
    if(!t->is_goto() || !t->has_condition())
      continue;
    for(const auto &target : t->targets)
    {
      if(!loop.contains(target))
        exits.push_back(t->condition());
    }
  }
  const std::set<unsigned> once = perf_once_region(context, true, loop.loop);
  for(const auto &inner : natural_loops.loop_map)
  {
    if(inner.first == loop.header || !loop.contains(inner.first))
      continue;
    // An inner loop on a path that leaves the outer loop (followed by
    // `return` or a call that does not return) runs once.
    if(
      !continues_iterating(loop, inner.first) ||
      once.count(inner.first->location_number) != 0)
    {
      continue;
    }
    const auto bound = perf_counted_bound(context, inner.second);
    if(!bound.has_value() || bound->bounds.size() != 1)
      continue;
    const exprt &b = skip_typecast(bound->bounds.front());
    if(detect_f7_nested_size(loop, inner.first, inner.second, b))
      continue;
    if(b.id() != ID_symbol)
      continue;
    const irep_idt &v = to_symbol_expr(b).identifier();
    if(context.is_global(v) || context.is_dirty(v))
      continue;
    bool in_exit = false;
    for(const auto &exit : exits)
      in_exit |= has_symbol_expr(exit, v, false);
    if(in_exit)
      continue;
    // All assignments to v in the outer loop are increments by constants
    // outside the inner loop, at least one of them repeats, and none is in
    // the inner loop.
    const auto definitions = context.definitions.find(v);
    if(definitions == context.definitions.end())
      continue;
    std::optional<goto_programt::const_targett> increment;
    bool valid = true;
    for(const auto &d : definitions->second)
    {
      if(!loop.contains(d))
        continue;
      if(inner.second.contains(d) || !d->is_assign())
      {
        valid = false;
        break;
      }
      const exprt &rhs = skip_typecast(d->assign_rhs());
      if(
        rhs.id() != ID_plus || rhs.operands().size() != 2 ||
        skip_typecast(to_plus_expr(rhs).op0()) != b ||
        !skip_typecast(to_plus_expr(rhs).op1()).is_constant())
      {
        valid = false;
        break;
      }
      if(continues_iterating(loop, d) && once.count(d->location_number) == 0)
      {
        increment = d;
      }
    }
    if(!valid || !increment.has_value())
      continue;
    const std::string name = id2string(context.ns.lookup(v).base_name);
    if(!edited.insert({loop.header->location_number, name}).second)
      continue;
    perf_findingt record = make_record("F7", loop, inner.first);
    f7_nested.insert(
      {loop.header->location_number, inner.first->location_number});
    record.operation = "inner loop over `" + name + "` items";
    record.notes.push_back(
      "the inner loop" + perf_line_of(*inner.first) + " runs `" + name +
      "` times, and the loop increases `" + name + "` by " +
      context.to_string(
        to_plus_expr(skip_typecast((*increment)->assign_rhs())).op1()) +
      perf_line_of(**increment));
    record.size_expression = "each iteration costs O(`" + name +
                             "`) and grows it: O(n^2) for n iterations";
    record.fix =
      "keep an index (e.g. a hash set) of the items collected so far instead "
      "of searching them in every iteration";
    set_cap(
      record,
      smallest_cap(
        f7_loop_caps(loop, *increment, context.lvalue_path(b, true), b)));
    findings.push_back(record);
  }
}

bool perf_detectort::detect_f7_nested_size(
  const loop_contextt &loop,
  goto_programt::const_targett inner_header,
  const natural_loopst::loopt &inner,
  const exprt &bound)
{
  // The bound is a size in memory (`j < out.len`, read through a local with
  // a single definition, as Rust's `out.len()` after perf_rust_lower), and
  // a call of the outer loop, outside the inner loop, grows that size by a
  // constant: the inner loop walks the collection the outer loop grows.
  exprt size = bound;
  if(size.id() == ID_symbol)
  {
    const auto definition =
      context.single_definition(to_symbol_expr(size).identifier());
    if(!definition.has_value())
      return false;
    size = skip_typecast((*definition)->assign_rhs());
  }
  if(size.id() != ID_member && size.id() != ID_dereference)
    return false;
  const auto path = context.lvalue_path(size, true);
  if(!path.has_value())
    return false;
  for(const auto &growth : f7_sites(loop, true))
  {
    if(inner.contains(growth.call) || !constant_increment(growth.increment))
      continue;
    const auto object = context.value_path(growth.base, true);
    if(!object.has_value())
      continue;
    const auto grown = perf_substitute(growth.path, *object);
    if(!grown.has_value() || !(*grown == *path))
      continue;
    const std::string name = context.to_string(size);
    perf_findingt record = make_record("F7", loop, inner_header);
    // The evidence of growth that the other F7 findings need (f7_report):
    // the growing function does not also reset or decrease the size (a
    // parser that sets the word count to 0 and then counts the words of one
    // command), no call of the loop resets or decreases it, and the loop
    // does not write it (`set.nelem = 0` before the set is refilled).
    if(const auto limited = f7_nested_size_limited(loop, growth, name))
    {
      record.reason = "no evidence that `" + name + "` grows: " + *limited;
      dropped.push_back(record);
      return false;
    }
    if(!edited.insert({loop.header->location_number, name}).second)
      return true;
    f7_nested.insert(
      {loop.header->location_number, inner_header->location_number});
    record.operation = "inner loop over `" + name + "` items";
    record.notes.push_back(
      "the inner loop" + perf_line_of(*inner_header) + " runs `" + name +
      "` times, and `" + call_text(growth.call) + "`" +
      perf_line_of(*growth.call) + " grows it by " + growth.increment +
      " (from the summary of `" + id2string(growth.callee) + "`)");
    record.size_expression = "each iteration costs O(`" + name +
                             "`) and grows it: O(n^2) for n iterations";
    record.fix =
      "keep an index (e.g. a hash set) of the items collected so far instead "
      "of searching them in every iteration";
    findings.push_back(record);
    return true;
  }
  return false;
}

std::optional<std::string> perf_detectort::f7_nested_size_limited(
  const loop_contextt &loop,
  const f7_sitet &growth,
  const std::string &name) const
{
  if(
    const auto limited = growth_limited(
      growth.summary_path, std::set<irep_idt>{growth.callee}, false))
  {
    return limited;
  }
  if(const auto limited = f7_limited(loop, growth))
    return limited;
  const auto size = growth.path.last_field();
  if(!size.has_value())
    return {};
  for(const auto &t : loop.memory_writes)
  {
    const exprt &lhs = t->is_assign() ? t->assign_lhs() : t->call_lhs();
    // Writes of the member or of a struct that contains it; a write of an
    // integer through a pointer (`*d = ...` for the items of `data` in
    // num-bigint's from_radix_digits_be) writes the items, not the size.
    const typet &type = lhs.type();
    if(
      !context.typed_member(lhs).has_value() && lhs.id() != ID_member &&
      type.id() != ID_struct_tag && type.id() != ID_union_tag &&
      type.id() != ID_struct && type.id() != ID_union)
    {
      continue;
    }
    if(
      !f7_may_write_size(lhs, *size) ||
      !context.may_alias(t, address_of_exprt{lhs}, growth.base))
    {
      continue;
    }
    // The loop's own increments (`cd->names_found++`) are growth too.
    if(t->is_assign())
    {
      const exprt &rhs = skip_typecast(t->assign_rhs());
      if(rhs.id() == ID_plus && rhs.operands().size() == 2)
      {
        bool increment = false;
        for(std::size_t i = 0; i < 2; ++i)
        {
          const auto value =
            numeric_cast<mp_integer>(skip_typecast(rhs.operands()[1 - i]));
          increment |= value.has_value() && *value >= 1 &&
                       skip_typecast(rhs.operands()[i]) == lhs;
        }
        if(increment)
          continue;
      }
    }
    const std::string written = context.to_string(lhs);
    return "the loop writes `" + written + "`" + perf_line_of(*t) +
           (written == name ? std::string{} : ", which may be `" + name + "`");
  }
  return {};
}

/// \return true if \p target is reachable from the header of \p loop within
///   the loop without the edge from \p from to \p to
static bool reaches_in_loop_without(
  const function_contextt &context,
  const loop_contextt &loop,
  goto_programt::const_targett from,
  goto_programt::const_targett to,
  goto_programt::const_targett target)
{
  if(target == loop.header)
    return true;
  std::set<unsigned> seen{loop.header->location_number};
  std::vector<goto_programt::const_targett> work{loop.header};
  while(!work.empty())
  {
    const auto t = work.back();
    work.pop_back();
    for(const auto &successor : context.goto_function.body.get_successors(t))
    {
      if((t == from && successor == to) || !loop.contains(successor))
        continue;
      if(successor == target)
        return true;
      if(seen.insert(successor->location_number).second)
        work.push_back(successor);
    }
  }
  return false;
}

bool perf_detectort::f7_counter_grown(
  const loop_contextt &loop,
  const perf_patht &counter) const
{
  // An increment in the loop: `c = c + k`.
  for(const auto &t : *loop.loop)
  {
    if(!t->is_assign())
      continue;
    const auto path = context.lvalue_path(t->assign_lhs(), true);
    if(!path.has_value() || !(*path == counter))
      continue;
    const exprt &rhs = skip_typecast(t->assign_rhs());
    if(rhs.id() == ID_plus && rhs.operands().size() == 2)
    {
      for(const auto &op : rhs.operands())
      {
        const auto value = numeric_cast<mp_integer>(skip_typecast(op));
        if(value.has_value() && *value >= 1)
          return true;
      }
    }
  }
  // A call that increases it (unconditionally, given its arguments).
  for(const auto &t : loop.calls)
  {
    if(!continues_iterating(loop, t))
      continue;
    const auto &arguments = t->call_arguments();
    for(const auto &target : context.call_targets(t))
    {
      const function_summaryt *summary = context.body_summary(target);
      if(summary == nullptr)
        continue;
      for(const auto &grown : summary->grown_fields)
      {
        const perf_patht &path = grown.first;
        const auto base = f7_base(path, arguments, context.ns);
        if(!base.has_value() || !constant_increment(grown.second))
          continue;
        const auto object = context.value_path(*base, true);
        if(!object.has_value())
          continue;
        const auto substituted = perf_substitute(f7_callee_path(path), *object);
        if(!substituted.has_value() || !(*substituted == counter))
          continue;
        const auto flag = summary->flag_growth.find(path);
        if(flag == summary->flag_growth.end())
          return true;
        const std::optional<std::size_t> parameter = flag->second.parameter;
        if(
          parameter.has_value() && *parameter < arguments.size() &&
          perf_flag_set(arguments[*parameter], flag->second.mask) == true)
        {
          return true;
        }
      }
    }
  }
  return false;
}

perf_finding_capt perf_detectort::f7_cap_value(
  const perf_capt &cap,
  const std::string &counter,
  bool size) const
{
  perf_finding_capt result;
  std::string limit;
  if(cap.value.has_value())
  {
    result.value = cap.value;
    const std::string value = integer2string(*cap.value);
    limit = cap.text == value ? value : "`" + cap.text + "` = " + value;
  }
  else if(
    cap.field.has_value() && context.type_facts.self_updated.count(*cap.field))
  {
    // A capacity or counter that grows, not a configuration value.
    limit = "`" + cap.text +
            "`, which the model computes from its own value (a capacity or "
            "counter that grows)";
  }
  else if(cap.field.has_value())
  {
    limit = "the configuration value `" + cap.text + "`";
    std::set<mp_integer> values;
    const auto field = context.type_facts.assigned_constants.find(*cap.field);
    if(field != context.type_facts.assigned_constants.end())
    {
      const auto index = field->second.find(cap.index.value_or(-1));
      if(index != field->second.end())
        values = index->second;
    }
    if(values.empty())
      limit += " (its value is not known)";
    else
    {
      result.value = *values.rbegin();
      std::string texts;
      for(const auto &v : values)
        texts += (texts.empty() ? "" : ", ") + integer2string(v);
      limit += " (default " + integer2string(*result.value) +
               ": the largest of the constants the model stores in `" +
               cap.field->to_string() +
               (cap.index.has_value() ? "[" + integer2string(*cap.index) + "]"
                                      : std::string{}) +
               "`: " + texts + ")";
    }
  }
  result.text = std::string{size ? "the size" : "the counter"} + " `" +
                counter + "` is compared with " + limit +
                " before each growth (in `" + id2string(cap.function) + "`)";
  return result;
}

std::vector<perf_finding_capt> perf_detectort::f7_loop_caps(
  const loop_contextt &loop,
  goto_programt::const_targett target,
  const std::optional<perf_patht> &size,
  const exprt &size_expression) const
{
  std::vector<perf_finding_capt> result;
  for(const auto &g : *loop.loop)
  {
    if(!g->is_goto() || !g->has_condition())
      continue;
    for(const auto &test : perf_limit_tests(context, g))
    {
      // The loop reaches the target only on the edge where the counter is
      // below the limit.
      if(reaches_in_loop_without(context, loop, g, test.below, target))
        continue;
      const exprt &counter = skip_typecast(test.counter);
      const auto path = context.lvalue_path(counter, true);
      const bool is_size =
        (size_expression.is_not_nil() &&
         counter == skip_typecast(size_expression)) ||
        (path.has_value() && size.has_value() && *path == *size);
      // A local variable compared in the loop is its own index (the trip
      // count), unless it is the size of the collection.
      if(
        !is_size && (counter.id() == ID_symbol || !path.has_value() ||
                     !f7_counter_grown(loop, *path)))
      {
        continue;
      }
      if(const auto cap = perf_cap_of(context, test))
        result.push_back(
          f7_cap_value(*cap, context.to_string(counter), is_size));
    }
  }
  return result;
}

std::optional<perf_finding_capt> perf_detectort::f7_cap(
  const loop_contextt &loop,
  const f7_sitet &walk,
  const f7_sitet &growth) const
{
  std::vector<perf_finding_capt> caps;
  // The collection's size (or the list), in terms of the function.
  std::optional<perf_patht> size;
  if(const auto object = context.value_path(walk.base, true))
    size = perf_substitute(walk.path, *object);
  // Limits that the growing callee checks first.
  const function_summaryt *summary =
    growth.own ? nullptr : context.body_summary(growth.callee);
  if(summary != nullptr)
  {
    const auto &arguments = growth.call->call_arguments();
    const auto entry = summary->caps.find(growth.summary_path);
    if(entry != summary->caps.end())
    {
      for(const auto &cap : entry->second)
      {
        const auto cap_base = f7_base(cap.counter, arguments, context.ns);
        if(!cap_base.has_value())
          continue;
        const exprt &base = *cap_base;
        std::optional<perf_patht> counter;
        if(const auto object = context.value_path(base, true))
          counter = perf_substitute(f7_callee_path(cap.counter), *object);
        const bool is_size =
          (base == walk.base && cap.counter.steps == walk.path.steps) ||
          (counter.has_value() && size.has_value() && *counter == *size);
        if(
          !is_size &&
          !(counter.has_value() && f7_counter_grown(loop, *counter)))
          continue;
        caps.push_back(f7_cap_value(
          cap,
          argument_path_text(cap.counter, context.to_string(base)),
          is_size));
      }
    }
  }
  // Limits that the loop checks before the growing call.
  const auto own = f7_loop_caps(loop, growth.call, size, nil_exprt{});
  caps.insert(caps.end(), own.begin(), own.end());
  // A constant that a call in the loop compares the size with, before or
  // after the growth (a fixed capacity, or an error once it is exceeded).
  if(caps.empty() && !f7_list(walk.path, walk.base).value_or(false))
  {
    for(const auto &t : loop.calls)
    {
      const auto &call_arguments = t->call_arguments();
      for(const auto &target : context.call_targets(t))
      {
        const function_summaryt *summary = context.body_summary(target);
        if(summary == nullptr)
          continue;
        for(const auto &entry : summary->bounded_values)
        {
          const perf_patht &path = entry.first;
          if(
            path.steps == walk.path.steps &&
            f7_base(path, call_arguments, context.ns) == walk.base)
          {
            perf_finding_capt cap;
            cap.value = entry.second;
            cap.text =
              "`" + id2string(target) + "` compares the size `" +
              argument_path_text(walk.path, context.to_string(walk.base)) +
              "` with " + integer2string(entry.second) + perf_line_of(*t);
            caps.push_back(cap);
          }
        }
      }
    }
  }
  return smallest_cap(caps);
}

perf_detectort::f7_conditiont perf_detectort::callee_growth_condition(
  goto_programt::const_targett call,
  const irep_idt &callee,
  const perf_patht &path) const
{
  f7_conditiont result;
  const function_summaryt *summary = context.body_summary(callee);
  if(summary == nullptr)
    return result;
  const auto entry = summary->growth_conditions.find(path);
  if(entry == summary->growth_conditions.end())
    return result;
  const perf_growth_conditiont &condition = entry->second;
  result.known = true;
  result.kind = condition.kind;
  result.also_guarded = condition.also_guarded;
  result.key_other = condition.key_other;
  result.text = condition.text;
  const auto &arguments = call->call_arguments();
  for(const auto k : condition.key_parameters)
  {
    if(k < arguments.size())
      result.key.emplace_back(call, arguments[k]);
    else
      result.key_other = true;
  }
  return result;
}

perf_detectort::f7_conditiont perf_detectort::f7_condition(
  const loop_contextt &loop,
  const f7_sitet &walk,
  const f7_sitet &growth) const
{
  using kindt = perf_growth_conditiont::kindt;
  f7_conditiont result;
  if(growth.own)
  {
    result.known = true;
    result.kind = kindt::UNCONDITIONAL;
  }
  else
  {
    result =
      callee_growth_condition(growth.call, growth.callee, growth.summary_path);
  }
  // A lookup in the loop: the growth only runs on one edge of a test of the
  // result of a call that walks the same collection (the walking call, or
  // another one).
  for(const auto &t : loop.calls)
  {
    if(
      t == growth.call || !t->is_function_call() ||
      t->call_lhs().id() != ID_symbol)
    {
      continue;
    }
    const auto &arguments = t->call_arguments();
    for(const auto &target : context.call_targets(t))
    {
      const function_summaryt *summary = context.body_summary(target);
      if(summary == nullptr || perf_library_effects(target).has_value())
        continue;
      for(const auto &path : summary->cost.paths)
      {
        const auto base = f7_base(path, arguments, context.ns);
        if(
          !base.has_value() || !(*base == walk.base) ||
          f7_callee_path(path).steps != walk.path.steps)
        {
          continue;
        }
        if(const auto lookup = f7_lookup(loop, t, target, path, growth, result))
          return *lookup;
      }
    }
  }
  return result;
}

std::optional<perf_detectort::f7_conditiont> perf_detectort::f7_lookup(
  const loop_contextt &loop,
  goto_programt::const_targett search,
  const irep_idt &callee,
  const perf_patht &path,
  const f7_sitet &growth,
  const f7_conditiont &inner) const
{
  using kindt = perf_growth_conditiont::kindt;
  std::set<irep_idt> results{to_symbol_expr(search->call_lhs()).identifier()};
  for(std::size_t round = 0; round < 2; ++round)
  {
    for(const auto &t : *loop.loop)
    {
      if(
        t->is_assign() && t->assign_lhs().id() == ID_symbol &&
        skip_typecast(t->assign_rhs()).id() == ID_symbol &&
        results.count(
          to_symbol_expr(skip_typecast(t->assign_rhs())).identifier()) != 0)
      {
        results.insert(to_symbol_expr(t->assign_lhs()).identifier());
      }
    }
  }
  for(const auto &g : *loop.loop)
  {
    if(
      !g->is_goto() || !g->has_condition() || g->condition().is_true() ||
      g->targets.size() != 1 || g->get_target() == std::next(g))
    {
      continue;
    }
    bool tests = false;
    for(const auto &symbol : find_symbol_identifiers(g->condition()))
      tests |= results.count(symbol) != 0;
    if(!tests)
      continue;
    for(const auto &edge : {g->get_target(), std::next(g)})
    {
      if(reaches_in_loop_without(context, loop, g, edge, growth.call))
        continue;
      // The growth must need the edge on which the search found nothing.
      const exprt on_edge = simplify_expr(
        edge == g->get_target() ? g->condition()
                                : boolean_negate(g->condition()),
        context.ns);
      bool not_found = false;
      for(const auto &symbol : results)
        not_found |= perf_not_found_test(on_edge, symbol);
      if(!not_found)
        return {};
      f7_conditiont combined;
      combined.known = true;
      combined.kind = kindt::NEW_KEY;
      combined.also_guarded =
        !inner.known || inner.kind == kindt::GUARDED || inner.also_guarded;
      const auto &arguments = search->call_arguments();
      for(std::size_t i = 0; i < arguments.size(); ++i)
      {
        if(path.root == perf_patht::roott::PARAMETER && path.parameter == i)
          continue;
        combined.key.emplace_back(search, arguments[i]);
      }
      if(inner.known && inner.kind == kindt::NEW_KEY)
      {
        combined.key.insert(
          combined.key.end(), inner.key.begin(), inner.key.end());
        combined.key_other = inner.key_other;
      }
      combined.text = "the search by `" + id2string(callee) + "`" +
                      perf_line_of(*search) + " finds no match";
      return combined;
    }
  }
  return {};
}

bool perf_detectort::f7_key_invariant(
  const loop_contextt &loop,
  const f7_conditiont &condition) const
{
  if(condition.key_other)
    return false;
  for(const auto &entry : condition.key)
  {
    const goto_programt::const_targett call = entry.first;
    const exprt &argument = entry.second;
    const exprt &e = skip_typecast(argument);
    if(e.is_constant() || e.id() == ID_string_constant)
      continue;
    if(e.id() == ID_address_of)
    {
      const exprt &object = to_address_of_expr(e).object();
      if(
        object.id() == ID_string_constant ||
        (object.id() == ID_index &&
         to_index_expr(object).array().id() == ID_string_constant))
      {
        continue;
      }
    }
    interferencet why;
    if(!value_invariant(loop, call, argument, call, why))
      return false;
    // A pointer argument: the key is (read from) the object it points to,
    // which the loop must not change (a string, or a struct whose members
    // are the key, such as curl's pollset filled per transfer).
    if(e.type().id() == ID_pointer)
    {
      // (calls with unknown effects count: dropping a finding needs proof)
      interferencet local;
      object_interference(loop, call, argument, call, local);
      if(local.found)
        return false;
    }
  }
  return true;
}
