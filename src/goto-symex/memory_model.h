/*******************************************************************\

Module: Memory models for partial order concurrency

Author: Michael Tautschnig, michael.tautschnig@cs.ox.ac.uk

\*******************************************************************/

/// \file
/// Memory models for partial order concurrency

#ifndef CPROVER_GOTO_SYMEX_MEMORY_MODEL_H
#define CPROVER_GOTO_SYMEX_MEMORY_MODEL_H

#include "partial_order_concurrency.h"

#include <memory>

class decision_proceduret;

class memory_model_baset : public partial_order_concurrencyt
{
public:
  explicit memory_model_baset(const namespacet &_ns);
  virtual ~memory_model_baset();

  virtual void operator()(symex_target_equationt &, message_handlert &) = 0;

  /// Do not add the from-read constraints to the equation (operator()):
  /// refine_from_read adds those that a model of the solver violates.
  void set_lazy_from_read()
  {
    lazy_from_read = true;
  }

  /// Do not add the scheduling constraint (program order, write
  /// serialisation, from-read, the order of read-from and of final
  /// atomic sections) to the equation (operator()): refine_from_read
  /// checks the event order graph of each model and excludes the models
  /// whose graph has a cycle (see memory_model_eog.cpp), and adds the
  /// scheduling constraint if it cannot tell.
  void set_lazy_scheduling()
  {
    lazy_scheduling = true;
  }

  /// With set_lazy_from_read, add to \p decision_procedure, whose last
  /// result was satisfiable, the from-read constraints that its model
  /// violates (each at most once).
  /// \return the number of constraints added: if none, the model satisfies
  ///   all of them, as if operator() had added them.
  /// \param give_up: with set_lazy_scheduling, the solver gave up on the
  ///   abstraction (a resource limit): add the scheduling constraint.
  virtual std::size_t
  refine_from_read(decision_proceduret &decision_procedure, bool give_up)
  {
    return 0;
  }

  /// Add a property per access site (of a plain, i.e., non-synchronising,
  /// access) that fails if the access may race with an access of another
  /// thread (see data_races).
  void set_data_race_check()
  {
    data_race_check = true;
    keep_unread_writes = true;
  }

protected:
  bool lazy_from_read = false;
  bool lazy_scheduling = false;
  /// With lazy_scheduling, the equation that holds the scheduling
  /// constraint until refine_from_read adds it to the decision procedure.
  std::unique_ptr<symex_target_equationt> deferred;
  bool data_race_check = false;

  /// The data-race properties (see set_data_race_check). Two conflicting
  /// accesses (of the same object, by distinct threads, at least one a
  /// write and at least one plain) race if they are unordered by
  /// happens-before: program order and the order of synchronising events
  /// (those of atomic sections and spawns). That is: some execution has a
  /// point in time after the last synchronising event that precedes each
  /// of them in its thread (for a synchronising access, the access itself;
  /// for a thread's first events, its spawn), and before the next one.
  void data_races(symex_target_equationt &equation);

  /// The conflicting pairs of accesses of the data-race check: (a, b, the
  /// condition under which they race).
  struct race_pairt
  {
    event_it a, b;
    exprt race;
  };
  std::vector<race_pairt> race_pairs;
  /// The condition under which each event synchronises (see data_races).
  std::map<event_it, exprt> sync_conditions;
  /// The spawn of each thread (but the first).
  std::map<unsigned, event_it> spawn_events;

  /// In-thread program order
  /// \param e1: preceding event
  /// \param e2: following event
  /// \return true if e1 precedes e2 in program order
  bool po(event_it e1, event_it e2);

  // produce fresh symbols
  unsigned var_cnt;
  symbol_exprt nondet_bool_symbol(const std::string &prefix);

  // This gives us the choice symbol for an R-W pair;
  // built by the method below.
  typedef std::map<std::pair<event_it, event_it>, symbol_exprt> choice_symbolst;
  choice_symbolst choice_symbols;

  /// For each read `r` from every address we collect the choice symbols `S`
  ///   via \ref register_read_from_choice_symbol (for potential read-write
  ///   pairs) and add a constraint r.guard => \/S.
  /// \param equation: symex equation where the new constraint should be added
  void read_from(symex_target_equationt &equation);

  /// Introduce a new choice symbol `s` for the pair (\p r, \p w)
  /// add constraint s => (w.guard /\ r.lhs=w.lhs)
  /// add constraint s => before(w,r) [if \p w is from another thread]
  /// \param r: read event
  /// \param w: write event
  /// \param equation: symex equation where the new constraints should be added
  /// \return the new choice symbol
  symbol_exprt register_read_from_choice_symbol(
    const event_it &r,
    const event_it &w,
    symex_target_equationt &equation);

  // maps thread numbers to an event list
  typedef std::map<unsigned, event_listt> per_thread_mapt;
};

#endif // CPROVER_GOTO_SYMEX_MEMORY_MODEL_H
