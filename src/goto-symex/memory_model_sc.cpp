/*******************************************************************\

Module: Memory model for partial order concurrency

Author: Michael Tautschnig, michael.tautschnig@cs.ox.ac.uk

\*******************************************************************/

/// \file
/// Memory model for partial order concurrency

#include "memory_model_sc.h"

#include <util/expr_util.h>
#include <util/format_expr.h>
#include <util/simplify_expr.h>
#include <util/std_expr.h>

#include <solvers/decision_procedure.h>

#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <iterator>
#include <vector>

void memory_model_sct::
operator()(symex_target_equationt &equation, message_handlert &message_handler)
{
  messaget log{message_handler};
  log.statistics() << "Adding SC constraints" << messaget::eom;

  build_event_lists(equation, message_handler);
  build_clock_type();
  for(auto e = equation.SSA_steps.begin(); e != equation.SSA_steps.end(); ++e)
  {
    if(e->is_spawn())
      spawns.push_back(e);
  }

  if(lazy_scheduling)
  {
    deferred = std::make_unique<symex_target_equationt>(message_handler);
    program_equation = &equation;
  }
  read_from(equation);
  if(lazy_scheduling)
  {
    write_serialization_external(*deferred);
    program_order(*deferred);
    final_state_order(*deferred, AX_PROPAGATION);
    from_read(*deferred);
    std::size_t constraints = 0;
    for(const auto &step : deferred->SSA_steps)
      constraints += step.is_constraint();
    log.statistics() << "Scheduling constraint deferred: " << constraints
                     << " constraints" << messaget::eom;
    // The races' bounds (clocks of synchronising events) stay in the
    // equation; refine_scheduling refutes the races of a model with its
    // event order graph.
    if(data_race_check)
      data_races(equation);
    return;
  }
  if(getenv("A1_DROP") != nullptr)
  {
    if(data_race_check)
      data_races(equation);
    return;
  }
  write_serialization_external(equation);
  program_order(equation);
  final_state_order(equation, AX_PROPAGATION);
  if(data_race_check)
    data_races(equation);
  // Spike A1: A1_EAGER_FR keeps the from-read constraints with
  // --refine-concurrency (so that each model is one of the complete
  // encoding), A1_DROP leaves out the scheduling constraint.
  if(!lazy_from_read || getenv("A1_EAGER_FR") != nullptr)
    from_read(equation);
}

exprt memory_model_sct::before(event_it e1, event_it e2)
{
  return partial_order_concurrencyt::before(
    e1, e2, AX_PROPAGATION);
}

bool memory_model_sct::program_order_is_relaxed(
  partial_order_concurrencyt::event_it e1,
  partial_order_concurrencyt::event_it e2) const
{
  PRECONDITION(e1->is_shared_read() || e1->is_shared_write());
  PRECONDITION(e2->is_shared_read() || e2->is_shared_write());

  return false;
}

void memory_model_sct::build_per_thread_map(
  const symex_target_equationt &equation,
  per_thread_mapt &dest) const
{
  // this orders the events within a thread

  for(eventst::const_iterator
      e_it=equation.SSA_steps.begin();
      e_it!=equation.SSA_steps.end();
      e_it++)
  {
    // concurrency-related?
    if(!e_it->is_shared_read() &&
       !e_it->is_shared_write() &&
       !e_it->is_spawn() &&
       !e_it->is_memory_barrier()) continue;

    // a write that is no event (see build_event_lists)
    if(e_it->is_shared_write() && numbering.find(e_it) == numbering.end())
      continue;

    // The events of final atomic sections follow all others (see
    // final_state_order). They are the last events on their path, but not
    // in program order, which relates events on any path.
    if(is_final(e_it))
      continue;

    dest[e_it->source.thread_nr].push_back(e_it);
  }
}

void memory_model_sct::thread_spawn(
  symex_target_equationt &equation,
  const symex_target_equationt &source,
  const per_thread_mapt &per_thread_map)
{
  // thread spawn: the spawn precedes the first
  // instruction of the new thread in program order

  unsigned next_thread_id=0;
  for(eventst::const_iterator e_it = source.SSA_steps.begin();
      e_it != source.SSA_steps.end();
      e_it++)
  {
    if(e_it->is_spawn())
    {
      per_thread_mapt::const_iterator next_thread=
        per_thread_map.find(++next_thread_id);
      if(next_thread==per_thread_map.end())
        continue;

      // add a constraint for all events,
      // considering regression/cbmc-concurrency/pthread_create_tso1
      for(event_listt::const_iterator
          n_it=next_thread->second.begin();
          n_it!=next_thread->second.end();
          n_it++)
      {
        if(!(*n_it)->is_memory_barrier())
          add_constraint(
            equation,
            before(e_it, *n_it),
            "thread-spawn",
            e_it->source);
      }
    }
  }
}

#if 0
void memory_model_sct::thread_spawn(
  symex_target_equationt &equation,
  const per_thread_mapt &per_thread_map)
{
  // thread spawn: the spawn precedes the first
  // instruction of the new thread in program order

  unsigned next_thread_id=0;
  for(eventst::const_iterator
      e_it=equation.SSA_steps.begin();
      e_it!=equation.SSA_steps.end();
      e_it++)
  {
    if(is_spawn(e_it))
    {
      per_thread_mapt::const_iterator next_thread=
        per_thread_map.find(++next_thread_id);
      if(next_thread==per_thread_map.end())
        continue;

      // For SC and several weaker memory models a memory barrier
      // at the beginning of a thread can simply be ignored, because
      // we enforce program order in the thread-spawn constraint
      // anyway. Memory models with cumulative memory barriers
      // require explicit handling of these.
      event_listt::const_iterator n_it=next_thread->second.begin();
      for( ;
          n_it!=next_thread->second.end() &&
          (*n_it)->is_memory_barrier();
          ++n_it)
      {
      }

      if(n_it!=next_thread->second.end())
        add_constraint(
          equation,
          before(e_it, *n_it),
          "thread-spawn",
          e_it->source);
    }
  }
}
#endif

void memory_model_sct::program_order(
  symex_target_equationt &equation)
{
  // the events are those of the program's equation, also when the
  // constraints go to the deferred one
  const symex_target_equationt &source =
    program_equation != nullptr ? *program_equation : equation;
  per_thread_mapt per_thread_map;
  build_per_thread_map(source, per_thread_map);

  thread_spawn(equation, source, per_thread_map);

  // iterate over threads

  for(per_thread_mapt::const_iterator
      t_it=per_thread_map.begin();
      t_it!=per_thread_map.end();
      t_it++)
  {
    const event_listt &events=t_it->second;

    // iterate over relevant events in the thread

    event_it previous=equation.SSA_steps.end();

    for(event_listt::const_iterator
        e_it=events.begin();
        e_it!=events.end();
        e_it++)
    {
      if((*e_it)->is_memory_barrier())
         continue;

      if(previous==equation.SSA_steps.end())
      {
        // first one?
        previous=*e_it;
        continue;
      }

      add_constraint(
        equation,
        before(previous, *e_it),
        "po",
        (*e_it)->source);

      previous=*e_it;
    }
  }
}

void memory_model_sct::write_serialization_external(
  symex_target_equationt &equation)
{
  for(address_mapt::const_iterator
      a_it=address_map.begin();
      a_it!=address_map.end();
      a_it++)
  {
    const a_rect &a_rec=a_it->second;

    // This is quadratic in the number of writes
    // per address. Perhaps some better encoding
    // based on 'places'?
    for(event_listt::const_iterator
        w_it1=a_rec.writes.begin();
        w_it1!=a_rec.writes.end();
        ++w_it1)
    {
      event_listt::const_iterator next=w_it1;
      ++next;

      for(event_listt::const_iterator w_it2=next;
          w_it2!=a_rec.writes.end();
          ++w_it2)
      {
        // external?
        if((*w_it1)->source.thread_nr==
           (*w_it2)->source.thread_nr)
          continue;

        // ws is a total order, no two elements have the same rank
        // s -> w_evt1 before w_evt2; !s -> w_evt2 before w_evt1

        symbol_exprt s=nondet_bool_symbol("ws-ext");

        // write-to-write edge
        add_constraint(
          equation,
          implies_exprt(s, before(*w_it1, *w_it2)),
          "ws-ext",
          (*w_it1)->source);

        add_constraint(
          equation,
          implies_exprt(not_exprt(s), before(*w_it2, *w_it1)),
          "ws-ext",
          (*w_it1)->source);
      }
    }
  }
}

void memory_model_sct::from_read(symex_target_equationt &equation)
{
  // from-read: (w', w) in ws and (w', r) in rf -> (r, w) in fr

  // The read-from choices of each write, in the order of choice_symbols, so
  // that each pair of writes only visits the choices of these two writes
  // (rather than all choices, of all addresses).
  std::map<event_it, std::vector<choice_symbolst::const_iterator>> by_write;
  for(auto c_it = choice_symbols.begin(); c_it != choice_symbols.end(); ++c_it)
    by_write[c_it->first.second].push_back(c_it);
  const std::vector<choice_symbolst::const_iterator> no_choices;
  const auto choices_of = [&by_write, &no_choices](event_it w)
    -> const std::vector<choice_symbolst::const_iterator> &
  {
    const auto it = by_write.find(w);
    return it == by_write.end() ? no_choices : it->second;
  };

  for(address_mapt::const_iterator
      a_it=address_map.begin();
      a_it!=address_map.end();
      a_it++)
  {
    const a_rect &a_rec=a_it->second;

    // This is quadratic in the number of writes per address.
    for(event_listt::const_iterator
        w_prime=a_rec.writes.begin();
        w_prime!=a_rec.writes.end();
        ++w_prime)
    {
      event_listt::const_iterator next=w_prime;
      ++next;

      for(event_listt::const_iterator w=next;
          w!=a_rec.writes.end();
          ++w)
      {
        exprt ws1, ws2;

        if(po(*w_prime, *w) &&
           !program_order_is_relaxed(*w_prime, *w))
        {
          ws1=true_exprt();
          ws2=false_exprt();
        }
        else if(po(*w, *w_prime) &&
                !program_order_is_relaxed(*w, *w_prime))
        {
          ws1=false_exprt();
          ws2=true_exprt();
        }
        else
        {
          ws1=before(*w_prime, *w);
          ws2=before(*w, *w_prime);
        }

        // The choices of w_prime and of w, merged in the order of
        // choice_symbols.
        const auto &choices_w_prime = choices_of(*w_prime);
        const auto &choices_w = choices_of(*w);
        std::vector<choice_symbolst::const_iterator> choices;
        choices.reserve(choices_w_prime.size() + choices_w.size());
        std::merge(
          choices_w_prime.begin(),
          choices_w_prime.end(),
          choices_w.begin(),
          choices_w.end(),
          std::back_inserter(choices),
          [](
            const choice_symbolst::const_iterator &a,
            const choice_symbolst::const_iterator &b)
          { return a->first < b->first; });

        for(const auto &c_it : choices)
        {
          event_it r=c_it->first.first;
          const exprt &rf = c_it->second;

          // The guards, the rf choice and the ws order (true, false or a
          // clock comparison) are simplified already: add the implication
          // without simplifying it again, which took most of the time of
          // the memory model.
          if(c_it->first.second == *w_prime && ws1 != false)
          {
            // the guard of w_prime follows from rf; with rfi
            // optimisation such as the previous write_symbol_primed
            // it would even be wrong to add this guard
            add_implication(
              equation,
              {r->guard, (*w)->guard, ws1, rf},
              before(r, *w),
              "fr",
              r->source);
          }
          else if(c_it->first.second == *w && ws2 != false)
          {
            // the guard of w follows from rf; with rfi
            // optimisation such as the previous write_symbol_primed
            // it would even be wrong to add this guard
            add_implication(
              equation,
              {r->guard, (*w_prime)->guard, ws2, rf},
              before(r, *w_prime),
              "fr",
              r->source);
          }
        }
      }
    }
  }
}

std::size_t memory_model_sct::refine_scheduling(
  decision_proceduret &decision_procedure,
  bool give_up)
{
  if(scheduling_added)
    return 0;
  // Spike A2: A2_BUDGET bounds the number of refinements, after which the
  // scheduling constraint is added.
  static const char *budget = getenv("A2_BUDGET");
  const bool over_budget =
    budget != nullptr &&
    scheduling_refinements >= std::strtoul(budget, nullptr, 10);
  const eog_checkt eog =
    getenv("A2_FALLBACK") != nullptr || over_budget || give_up
      ? eog_checkt{}
      : check_event_order_graph(decision_procedure);
  // Clauses for cycles, or (without one) for the races of the model, if
  // the graph refutes all of them.
  if(!eog.infeasible && eog.unrefuted_races != 0)
  {
    if(getenv("A2_TRACE") != nullptr)
      std::cerr << "A4 races " << eog.races << " unrefuted "
                << eog.unrefuted_races << '\n';
  }
  const bool use_reasons = eog.infeasible || eog.unrefuted_races == 0;
  std::size_t added = 0;
  for(const auto &reason : eog.reasons)
  {
    if(!use_reasons)
      break;
    exprt clause = boolean_negate(conjunction(reason));
    if(!scheduling_clauses.insert(clause).second)
      continue;
    if(getenv("A2_TRACE_LITERALS") != nullptr)
    {
      std::cerr << "A2 clause of " << reason.size() << " literals\n";
      for(const auto &literal : reason)
        std::cerr << "  " << format(literal) << '\n';
    }
    decision_procedure.set_to_true(clause);
    ++added;
  }
  if(added != 0)
  {
    ++scheduling_refinements;
    if(getenv("A2_TRACE") != nullptr)
    {
      std::cerr << "A2 refinement " << scheduling_refinements << " clauses "
                << added << " nodes " << eog.nodes << " seconds " << eog.seconds
                << '\n';
    }
    return added;
  }
  // The graph does not show that the model is infeasible: decide exactly,
  // with the scheduling constraint.
  if(getenv("A2_TRACE") != nullptr)
  {
    std::cerr << "A2 adding the scheduling constraint after "
              << scheduling_refinements << " refinements\n";
  }
  for(const auto &step : deferred->SSA_steps)
  {
    if(step.is_constraint())
    {
      if(getenv("A2_DUMP") != nullptr)
        std::cerr << "deferred " << step.comment << ": "
                  << format(step.cond_expr) << '\n';
      decision_procedure.set_to_true(step.cond_expr);
      ++added;
    }
  }
  scheduling_added = true;
  return added;
}

std::size_t memory_model_sct::refine_from_read(
  decision_proceduret &decision_procedure,
  bool give_up)
{
  if(lazy_scheduling)
    return refine_scheduling(decision_procedure, give_up);
  if(getenv("A1_EOG") != nullptr)
  {
    const eog_checkt eog = check_event_order_graph(decision_procedure);
    std::cerr << "A1 EOG " << (eog.infeasible ? "infeasible" : "not-sure")
              << " nodes " << eog.nodes << " edges " << eog.edges << " derived "
              << eog.derived << " rounds " << eog.rounds << " seconds "
              << eog.seconds << '\n';
  }

  // The value of a Boolean expression in the model; an expression that is
  // not (or not entirely) in the formula may hold.
  const auto value = [&](const exprt &expr) -> std::optional<bool>
  {
    if(expr.is_true())
      return true;
    if(expr.is_false())
      return false;
    exprt v = decision_procedure.get(expr);
    simplify(v, ns);
    if(v.is_true())
      return true;
    if(v.is_false())
      return false;
    return {};
  };
  const auto may_hold = [&](const exprt &expr)
  { return value(expr) != std::optional<bool>{false}; };

  // The constraints of from_read are, for each read r that reads from a
  // write x (rf), and each other write y to the address, ordered after x
  // (ws): r happens before y (fr). Add those that the model violates.
  // Read all values first and only then add constraints: some solvers (such
  // as CaDiCaL) do not provide a model once clauses were added.
  std::vector<exprt> violated;
  for(const auto &choice : choice_symbols)
  {
    const event_it r = choice.first.first;
    const event_it x = choice.first.second;
    if(!may_hold(choice.second) || !may_hold(r->guard))
      continue;
    const auto address_it = address_map.find(address(r));
    if(address_it == address_map.end())
      continue;
    for(const event_it y : address_it->second.writes)
    {
      if(y == x)
        continue;
      exprt ws;
      if(po(x, y) && !program_order_is_relaxed(x, y))
        ws = true_exprt{};
      else if(po(y, x) && !program_order_is_relaxed(y, x))
        continue; // y precedes x: no constraint
      else
        ws = before(x, y);
      if(!may_hold(y->guard) || !may_hold(ws))
        continue;
      const exprt fr = before(r, y);
      if(value(fr) == std::optional<bool>{true})
        continue;
      // A constraint added before holds in the model.
      if(!refined_from_read.emplace(r, x, y).second)
        continue;
      if(
        auto constraint =
          implication({r->guard, y->guard, ws, choice.second}, fr))
      {
        violated.push_back(std::move(*constraint));
      }
    }
  }
  for(const exprt &constraint : violated)
    decision_procedure.set_to_true(constraint);
  return violated.size();
}
