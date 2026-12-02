/*******************************************************************\

Module: Memory model for partial order concurrency

Author: Michael Tautschnig, michael.tautschnig@cs.ox.ac.uk

\*******************************************************************/

/// \file
/// Memory model for partial order concurrency

#include "memory_model.h"

#include <util/arith_tools.h>
#include <util/cprover_prefix.h>
#include <util/expr_util.h>
#include <util/namespace.h>
#include <util/simplify_expr.h>
#include <util/std_expr.h>
#include <util/symbol.h>

#include <cstdlib>
#include <set>
#include <tuple>
#include <vector>

memory_model_baset::memory_model_baset(const namespacet &_ns)
  : partial_order_concurrencyt(_ns), var_cnt(0)
{
}

memory_model_baset::~memory_model_baset()
{
}

symbol_exprt memory_model_baset::nondet_bool_symbol(const std::string &prefix)
{
  return symbol_exprt(
    "memory_model::choice_" + prefix + std::to_string(var_cnt++), bool_typet());
}

bool memory_model_baset::po(event_it e1, event_it e2)
{
  // within same thread
  if(e1->source.thread_nr == e2->source.thread_nr)
    return numbering[e1] < numbering[e2];
  else
  {
    // in general un-ordered, with exception of thread-spawning
    return false;
  }
}

void memory_model_baset::read_from(symex_target_equationt &equation)
{
  // We iterate over all the reads, and
  // make them match at least one
  // (internal or external) write.

  for(const auto &address : address_map)
  {
    for(const auto &read_event : address.second.reads)
    {
      exprt::operandst rf_choice_symbols;
      rf_choice_symbols.reserve(address.second.writes.size());

      // this is quadratic in #events per address
      for(const auto &write_event : address.second.writes)
      {
        // rf cannot contradict program order
        if(!po(read_event, write_event))
        {
          rf_choice_symbols.push_back(register_read_from_choice_symbol(
            read_event, write_event, equation));
        }
      }

      // uninitialised global symbol like symex_dynamic::dynamic_object*
      // or *$object
      if(!rf_choice_symbols.empty())
      {
        // Add the read's guard, each of the writes' guards is implied
        // by each entry in rf_some
        add_constraint(
          equation,
          implies_exprt{read_event->guard, disjunction(rf_choice_symbols)},
          "rf-some",
          read_event->source);
      }
    }
  }
}

symbol_exprt memory_model_baset::register_read_from_choice_symbol(
  const event_it &r,
  const event_it &w,
  symex_target_equationt &equation)
{
  symbol_exprt s = nondet_bool_symbol("rf");

  // record the symbol
  choice_symbols.emplace(std::make_pair(r, w), s);

  bool is_rfi = w->source.thread_nr == r->source.thread_nr;
  // Uses only the write's guard as precondition, read's guard
  // follows from rf_some. The guard is simplified already (by symex), and
  // simplifying it again for each read of the write, as add_constraint
  // would, dominated the memory model for goroutines with long guards:
  // only the equality is simplified.
  exprt equality = equal_exprt{r->ssa_lhs, w->ssa_lhs};
  simplify(equality, ns);
  equation.constraint(
    // We rely on the fact that there is at least
    // one write event that has guard 'true'.
    implies_exprt{s, and_exprt{w->guard, std::move(equality)}},
    is_rfi ? "rfi" : "rf",
    r->source);

  if(!is_rfi)
  {
    // if r reads from w, then w must have happened before r
    (deferred ? *deferred : equation)
      .constraint(implies_exprt{s, before(w, r)}, "rf-order", r->source);
  }

  return s;
}

/// Whether accesses of the object \p address are no accesses of the
/// program's (CBMC's and front-ends' own state).
static bool is_internal_object(const irep_idt &address)
{
  const std::string &name = id2string(address);
  return name.rfind(CPROVER_PREFIX, 0) == 0 || name.rfind("symex::", 0) == 0 ||
         name.rfind("go::$", 0) == 0;
}

void memory_model_baset::data_races(symex_target_equationt &equation)
{
  // A bound of the interval of an event in its thread: whether there is a
  // synchronising event (has), and its clock.
  struct boundt
  {
    exprt has;
    exprt clock;
  };

  // whether the object (or an enclosing one) is of an atomic type
  const auto is_atomic_object = [this](event_it e)
  {
    // Comments such as the qualifier may differ between equal types in the
    // equation (which shares them): the symbol's own type has it.
    const symbolt *symbol;
    if(
      !ns.lookup(to_ssa_expr(e->ssa_lhs).get_object_name(), symbol) &&
      symbol->type.get_bool(ID_C_atomic))
    {
      return true;
    }
    for(const exprt *object = &to_ssa_expr(e->ssa_lhs).get_original_expr();;
        object = &object->operands().front())
    {
      const typet &type = object->type().id() == ID_struct_tag
                            ? static_cast<const typet &>(ns.follow_tag(
                                to_struct_tag_type(object->type())))
                            : object->type();
      if(type.get_bool(ID_C_atomic) || object->type().get_bool(ID_C_atomic))
        return true;
      if(object->id() != ID_member && object->id() != ID_index)
        return false;
    }
  };
  // whether the event is part of an atomic section of the program (not
  // one internal to symex)
  const auto in_section = [&equation](event_it e)
  {
    return e->atomic_section_id != 0 &&
           equation.internal_atomic_sections.count(e->atomic_section_id) == 0;
  };
  // When the event synchronises: always (true), never (false: a plain
  // access), or unless its atomic section only observes (see
  // __CPROVER_atomic_observe).
  const auto sync_condition =
    [&equation, &is_atomic_object, &in_section](event_it e)
  {
    if(e->is_spawn())
      return exprt{true_exprt{}};
    if(e->plain_access)
      return exprt{false_exprt{}};
    if(!in_section(e) && (e->plain_lvalue || !is_atomic_object(e)))
      return exprt{false_exprt{}};
    const auto observes =
      equation.observing_atomic_sections.find(e->atomic_section_id);
    if(
      e->atomic_section_id != 0 &&
      observes != equation.observing_atomic_sections.end())
    {
      return boolean_negate(observes->second);
    }
    return exprt{true_exprt{}};
  };
  // initial values are no accesses
  const auto is_init = [](event_it e)
  { return !e->is_spawn() && e->ssa_lhs.get_level_2().empty(); };

  // The events of each thread in program order, and the spawn of each
  // thread (the nth spawn spawns thread n).
  per_thread_mapt per_thread;
  std::map<unsigned, event_it> spawn_of;
  unsigned spawns = 0;
  for(auto e = equation.SSA_steps.begin(); e != equation.SSA_steps.end(); ++e)
  {
    if(e->is_spawn())
      spawn_of.emplace(++spawns, e);
    if(numbering.find(e) == numbering.end() || is_final(e) || is_init(e))
      continue;
    // Accesses that the front-end does not count (e.g., the models' own
    // state outside their atomic sections, see ID_C_no_data_race).
    if(
      !e->is_spawn() && !e->plain_access &&
      e->source.pc->source_location().get_bool(ID_C_no_data_race) &&
      !in_section(e))
    {
      continue;
    }
    per_thread[e->source.thread_nr].push_back(e);
  }

  const exprt zero = from_integer(0, clock_type);
  std::size_t bound_cnt = 0;
  // A fresh symbol equal to \p value: the bounds of consecutive events
  // share them, so that the formula stays linear in the events.
  const auto fresh = [&](const exprt &value, const typet &type, event_it e)
  {
    if(value.is_constant() || value.id() == ID_symbol)
      return value;
    symbol_exprt symbol{"race$bound$" + std::to_string(++bound_cnt), type};
    add_constraint(equation, equal_exprt{symbol, value}, "race", e->source);
    return exprt{symbol};
  };

  std::map<event_it, exprt> sync;
  std::set<event_it> plain;
  std::map<event_it, boundt> previous, next;
  for(const auto &thread : per_thread)
  {
    const event_listt &events = thread.second;
    for(const event_it &e : events)
    {
      sync[e] = sync_condition(e);
      // a plain access (not one in an atomic section, also not one that
      // only observes); an access through an lvalue that is not atomic is
      // plain even if the object is atomic (C11 5.1.2.4 decides per access)
      if(
        !e->is_spawn() &&
        (e->plain_access ||
         (!in_section(e) && (e->plain_lvalue || !is_atomic_object(e)))))
      {
        plain.insert(e);
      }
    }

    // The bound of event e, and the bound after it (\p bound before it).
    const auto step = [&](const event_it &e, boundt &bound, boundt &own)
    {
      const exprt &sc = sync[e];
      if(sc.is_false())
      {
        own = bound;
        return;
      }
      const exprt c = clock(e, AX_PROPAGATION);
      own = sc.is_true()
              ? boundt{true_exprt{}, c}
              : boundt{
                  fresh(or_exprt{sc, bound.has}, bool_typet{}, e),
                  fresh(if_exprt{sc, c, bound.clock}, clock_type, e)};
      const exprt happens = conjunction({e->guard, e->access_condition, sc});
      bound = {
        fresh(or_exprt{happens, bound.has}, bool_typet{}, e),
        fresh(if_exprt{happens, c, bound.clock}, clock_type, e)};
    };

    boundt bound{false_exprt{}, zero};
    const auto spawn = spawn_of.find(thread.first);
    if(thread.first != 0 && spawn != spawn_of.end())
      bound = {true_exprt{}, clock(spawn->second, AX_PROPAGATION)};
    for(const event_it &e : events)
      step(e, bound, previous[e]);

    bound = {false_exprt{}, zero};
    for(auto it = events.rbegin(); it != events.rend(); ++it)
      step(*it, bound, next[*it]);
  }

  if(lazy_scheduling)
  {
    sync_conditions = sync;
    spawn_events = spawn_of;
  }

  // Accesses of instructions without a location (e.g., of code that a
  // front-end generates) are reported at the last location of their thread
  // before them.
  std::map<event_it, symex_targett::sourcet> located;
  {
    std::map<unsigned, symex_targett::sourcet> last;
    for(auto it = equation.SSA_steps.begin(); it != equation.SSA_steps.end();
        ++it)
    {
      const unsigned thread = it->source.thread_nr;
      if(!it->source.pc->source_location().get_line().empty())
        last.insert_or_assign(thread, it->source);
      else if(previous.find(it) != previous.end())
      {
        const auto l = last.find(thread);
        if(l != last.end())
          located.emplace(it, l->second);
      }
    }
  }
  const auto source_of = [&located](event_it e)
  {
    const auto l = located.find(e);
    return l == located.end() ? e->source : l->second;
  };

  // b may be scheduled within the interval of a (strictly after the bound
  // before a, if any, and before the bound after b, if any)
  const auto precedes = [](const boundt &before, const boundt &after)
  {
    return or_exprt{
      not_exprt{before.has},
      not_exprt{after.has},
      binary_relation_exprt{before.clock, ID_lt, after.clock}};
  };

  // the races of each plain access with each other access, by their sites
  struct sitet
  {
    event_it access;
    event_it other;
    irep_idt object;
    exprt::operandst races;
  };
  std::map<std::tuple<irep_idt, unsigned, irep_idt, irep_idt, unsigned>, sitet>
    sites;

  for(const auto &a_rec : address_map)
  {
    if(is_internal_object(a_rec.first))
      continue;
    // the objects of invalid dereferences, which other properties report
    const event_listt &any =
      a_rec.second.reads.empty() ? a_rec.second.writes : a_rec.second.reads;
    if(!any.empty())
    {
      const symbolt *object;
      if(
        !ns.lookup(
          to_ssa_expr(any.front()->ssa_lhs).get_object_name(), object) &&
        object->type.get_bool(ID_C_is_failed_symbol))
      {
        continue;
      }
    }

    event_listt events;
    for(const auto &list : {a_rec.second.reads, a_rec.second.writes})
    {
      for(const event_it &e : list)
      {
        if(previous.find(e) != previous.end())
          events.push_back(e);
      }
    }

    for(std::size_t i = 0; i < events.size(); ++i)
    {
      for(std::size_t j = i + 1; j < events.size(); ++j)
      {
        const event_it a = events[i], b = events[j];
        // at least one plain access (an access in an atomic section, also
        // one that only observes, races with a plain one)
        const bool plain_a = plain.count(a) != 0;
        const bool plain_b = plain.count(b) != 0;
        if(
          a->source.thread_nr == b->source.thread_nr ||
          (!a->is_shared_write() && !b->is_shared_write()) ||
          (!plain_a && !plain_b))
        {
          continue;
        }

        exprt::operandst conditions{
          a->guard, a->access_condition, b->guard, b->access_condition};
        // accesses of distinct elements of an array that field sensitivity
        // does not divide do not race (see SSA_stept::access_index);
        // converting b's index to the type of a's keeps equal indices equal
        // (it may make distinct ones equal, which only adds races)
        if(a->access_index.is_not_nil() && b->access_index.is_not_nil())
        {
          conditions.push_back(equal_exprt{
            a->access_index,
            typecast_exprt::conditional_cast(
              b->access_index, a->access_index.type())});
        }
        conditions.push_back(precedes(previous[a], next[b]));
        conditions.push_back(precedes(previous[b], next[a]));
        const exprt race = conjunction(conditions);
        if(lazy_scheduling)
          race_pairs.push_back({a, b, race});
        for(const event_it &e : {a, b})
        {
          if(plain.count(e) == 0)
            continue;
          const event_it other = e == a ? b : a;
          const symex_targett::sourcet &at = source_of(e);
          const symex_targett::sourcet &with = source_of(other);
          auto &site = sites
                         .emplace(
                           std::make_tuple(
                             at.function_id,
                             at.pc->location_number,
                             a_rec.first,
                             with.function_id,
                             with.pc->location_number),
                           sitet{e, other, a_rec.first, {}})
                         .first->second;
          site.races.push_back(race);
        }
      }
    }
  }

  // A property per pair of sites: the access and the one it races with.
  std::map<irep_idt, std::size_t> per_function;
  for(auto &site : sites)
  {
    const event_it e = site.second.access;
    const event_it other = site.second.other;
    const symex_targett::sourcet source = source_of(e);
    const irep_idt &function = source.function_id;
    const source_locationt &where = source_of(other).pc->source_location();
    std::string with = std::string{"the "} +
                       (other->is_shared_write() ? "write" : "read") + " in " +
                       id2string(source_of(other).function_id);
    if(!where.get_line().empty())
      with += " line " + id2string(where.get_line());
    equation.assertion(
      true_exprt{},
      not_exprt{disjunction(site.second.races)},
      id2string(function) + ".data-race." +
        std::to_string(++per_function[function]),
      "data race on " + id2string(site.second.object) + " with " + with,
      source);
  }
}
