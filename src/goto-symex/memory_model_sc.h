/*******************************************************************\

Module: Memory models for partial order concurrency

Author: Michael Tautschnig, michael.tautschnig@cs.ox.ac.uk

\*******************************************************************/

/// \file
/// Memory models for partial order concurrency

#ifndef CPROVER_GOTO_SYMEX_MEMORY_MODEL_SC_H
#define CPROVER_GOTO_SYMEX_MEMORY_MODEL_SC_H

#include "memory_model.h"

#include <set>
#include <tuple>
#include <vector>

class memory_model_sct:public memory_model_baset
{
public:
  explicit memory_model_sct(const namespacet &_ns):
    memory_model_baset(_ns)
  {
  }

  virtual void operator()(symex_target_equationt &equation, message_handlert &);

  std::size_t refine_from_read(
    decision_proceduret &decision_procedure,
    bool give_up) override;

  /// The result of check_event_order_graph.
  struct eog_checkt
  {
    /// whether orders derived from the graph form a cycle: no
    /// interleaving has the read-from choices of the model
    bool infeasible = false;
    std::size_t nodes = 0;
    std::size_t edges = 0;
    std::size_t derived = 0;
    std::size_t rounds = 0;
    double seconds = 0;
    /// if infeasible: literals of the formula (guards and read-from
    /// choices) that are true in the model and that no execution makes
    /// all true
    std::vector<exprt::operandst> reasons;
    /// races of the model, and how many of them the graph does not refute
    std::size_t races = 0;
    std::size_t unrefuted_races = 0;
  };

  /// Build the event order graph of the model of \p decision_procedure
  /// (whose last result was satisfiable): the executed events, ordered by
  /// program order (with spawns and final atomic sections) and the
  /// read-from choices of the model; derive orders until a fixpoint (see
  /// memory_model_eog.cpp).
  eog_checkt check_event_order_graph(decision_proceduret &decision_procedure);

protected:
  /// With lazy_scheduling: exclude the model of \p decision_procedure if
  /// its event order graph has a cycle, else add the scheduling constraint.
  std::size_t
  refine_scheduling(decision_proceduret &decision_procedure, bool give_up);
  /// whether refine_scheduling has added the scheduling constraint
  bool scheduling_added = false;
  /// the clauses refine_scheduling has added
  std::set<exprt> scheduling_clauses;
  std::size_t scheduling_refinements = 0;
  /// The message handler of operator(), for the statistics of the
  /// refinements.
  message_handlert *refine_message_handler = nullptr;

  /// The spawn events of the equation, in its order: the nth spawns thread
  /// n (see thread_spawn).
  std::vector<event_it> spawns;

  /// The from-read constraints added by refine_from_read: (read, the write
  /// it reads from, the other write).
  std::set<std::tuple<event_it, event_it, event_it>> refined_from_read;

  virtual exprt before(event_it e1, event_it e2);
  virtual bool program_order_is_relaxed(
    partial_order_concurrencyt::event_it e1,
    partial_order_concurrencyt::event_it e2) const;

  void build_per_thread_map(
    const symex_target_equationt &equation,
    per_thread_mapt &dest) const;
  void thread_spawn(
    symex_target_equationt &equation,
    const symex_target_equationt &source,
    const per_thread_mapt &per_thread_map);
  /// With lazy_scheduling, the program's equation, whose events the
  /// constraints of the deferred equation order.
  const symex_target_equationt *program_equation = nullptr;
  void program_order(symex_target_equationt &equation);
  void from_read(symex_target_equationt &equation);
  void write_serialization_external(symex_target_equationt &equation);
};

#endif // CPROVER_GOTO_SYMEX_MEMORY_MODEL_SC_H
