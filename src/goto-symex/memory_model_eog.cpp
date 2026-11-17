/*******************************************************************\

Module: Memory model for partial order concurrency: event order graph

Author: Kiro

\*******************************************************************/

/// \file
/// The event order graph (EOG) of a model of the solver (Yin et al., "On
/// Scheduling Constraint Abstraction for Multi-Threaded Program
/// Verification", IEEE TSE 46(5), 2020): its nodes are the events that the
/// model executes, its edges program order and the read-from choices of
/// the model. Orders derived with three rules (transitivity, and that no
/// write of a variable comes between a write and a read that reads from
/// it) that form a cycle show that no interleaving has these choices.

#include <util/simplify_expr.h>

#include <solvers/decision_procedure.h>

#include "memory_model_sc.h"

#include <algorithm>
#include <chrono>
#include <cstdint>

namespace
{
/// A directed graph with the reachability relation of its edges.
class order_grapht
{
public:
  explicit order_grapht(std::size_t nodes)
    : successors(nodes), reach(nodes, std::vector<uint64_t>(words(nodes), 0))
  {
  }

  std::size_t size() const
  {
    return successors.size();
  }

  void add_edge(std::size_t from, std::size_t to)
  {
    successors[from].push_back(to);
    ++edges;
  }

  /// Recompute reach from the edges (a search from each node).
  void close()
  {
    std::vector<std::size_t> stack;
    for(std::size_t start = 0; start < size(); ++start)
    {
      auto &row = reach[start];
      std::fill(row.begin(), row.end(), 0);
      stack.assign(successors[start].begin(), successors[start].end());
      while(!stack.empty())
      {
        const std::size_t n = stack.back();
        stack.pop_back();
        if(test(row, n))
          continue;
        set(row, n);
        for(const std::size_t s : successors[n])
        {
          if(!test(row, s))
            stack.push_back(s);
        }
      }
    }
  }

  /// Whether \p to is reachable from \p from by one edge or more.
  bool reaches(std::size_t from, std::size_t to) const
  {
    return test(reach[from], to);
  }

  bool has_cycle() const
  {
    for(std::size_t n = 0; n < size(); ++n)
    {
      if(reaches(n, n))
        return true;
    }
    return false;
  }

  std::size_t edges = 0;

private:
  std::vector<std::vector<std::size_t>> successors;
  std::vector<std::vector<uint64_t>> reach;

  static std::size_t words(std::size_t n)
  {
    return (n + 63) / 64;
  }
  static bool test(const std::vector<uint64_t> &row, std::size_t n)
  {
    return (row[n / 64] >> (n % 64)) & 1;
  }
  static void set(std::vector<uint64_t> &row, std::size_t n)
  {
    row[n / 64] |= uint64_t{1} << (n % 64);
  }
};
} // namespace

memory_model_sct::eog_checkt memory_model_sct::check_event_order_graph(
  decision_proceduret &decision_procedure)
{
  const auto start = std::chrono::steady_clock::now();
  eog_checkt result;

  const auto holds = [&](const exprt &expr)
  {
    if(expr.is_true())
      return true;
    if(expr.is_false())
      return false;
    exprt v = decision_procedure.get(expr);
    simplify(v, ns);
    return v.is_true();
  };

  // The executed events of each thread, in program order.
  std::map<unsigned, std::vector<event_it>> per_thread;
  for(const auto &event_number : numbering)
  {
    if(holds(event_number.first->guard))
      per_thread[event_number.first->source.thread_nr].push_back(
        event_number.first);
  }
  for(auto &thread : per_thread)
  {
    std::sort(
      thread.second.begin(),
      thread.second.end(),
      [this](event_it a, event_it b) { return numbering[a] < numbering[b]; });
  }

  // Nodes: an event, or all events of an atomic section; and one node that
  // precedes the events of final atomic sections and follows all others.
  std::map<event_it, std::size_t> node_of;
  std::map<std::pair<unsigned, unsigned>, std::size_t> section_node;
  std::size_t nodes = 0;
  for(const auto &thread : per_thread)
  {
    for(const event_it e : thread.second)
    {
      if(e->atomic_section_id != 0)
      {
        auto entry = section_node.emplace(
          std::make_pair(thread.first, e->atomic_section_id), nodes);
        if(entry.second)
          ++nodes;
        node_of[e] = entry.first->second;
      }
      else
        node_of[e] = nodes++;
    }
  }
  const std::size_t final_node = nodes++;
  order_grapht graph{nodes};

  // program order
  for(const auto &thread : per_thread)
  {
    for(std::size_t i = 1; i < thread.second.size(); ++i)
    {
      const std::size_t a = node_of[thread.second[i - 1]];
      const std::size_t b = node_of[thread.second[i]];
      if(a != b)
        graph.add_edge(a, b);
    }
  }
  // spawns: the nth spawn of the equation spawns thread n
  for(std::size_t n = 0; n < spawns.size(); ++n)
  {
    const auto spawn = node_of.find(spawns[n]);
    const auto thread = per_thread.find(n + 1);
    if(
      spawn != node_of.end() && thread != per_thread.end() &&
      !thread->second.empty())
    {
      graph.add_edge(spawn->second, node_of[thread->second.front()]);
    }
  }
  // final atomic sections
  for(const auto &entry : node_of)
  {
    if(is_final(entry.first))
      graph.add_edge(final_node, entry.second);
    else
      graph.add_edge(entry.second, final_node);
  }

  // read-from
  std::vector<std::pair<event_it, event_it>> read_from; // (write, read)
  for(const auto &choice : choice_symbols)
  {
    const event_it r = choice.first.first;
    const event_it w = choice.first.second;
    if(node_of.count(r) == 0 || !holds(choice.second))
      continue;
    read_from.emplace_back(w, r);
    if(node_of.count(w) != 0 && node_of[w] != node_of[r])
      graph.add_edge(node_of[w], node_of[r]);
  }

  // the executed writes of each address
  std::map<irep_idt, std::vector<event_it>> writes;
  for(const auto &address : address_map)
  {
    for(const event_it w : address.second.writes)
    {
      if(node_of.count(w) != 0)
        writes[address.first].push_back(w);
    }
  }

  const auto precedes = [&](event_it a, event_it b)
  {
    const std::size_t na = node_of[a], nb = node_of[b];
    return na == nb ? numbering[a] < numbering[b] : graph.reaches(na, nb);
  };

  // Derived orders (rules 2 and 3), until a fixpoint or a cycle.
  bool infeasible = false;
  for(bool changed = true; changed && !infeasible;)
  {
    graph.close();
    ++result.rounds;
    if(graph.has_cycle())
    {
      infeasible = true;
      break;
    }
    changed = false;
    const auto order = [&](event_it a, event_it b)
    {
      // a must precede b
      if(node_of[a] == node_of[b])
      {
        if(numbering[a] >= numbering[b])
          infeasible = true;
        return;
      }
      graph.add_edge(node_of[a], node_of[b]);
      ++result.derived;
      changed = true;
    };
    for(const auto &rf : read_from)
    {
      const event_it w = rf.first, r = rf.second;
      if(node_of.count(w) == 0)
        continue;
      for(const event_it other : writes[address(w)])
      {
        if(other == w)
          continue;
        // rule 2: a write that precedes the read precedes the write it
        // reads from
        if(precedes(other, r) && !precedes(other, w))
          order(other, w);
        // rule 3: a write that follows the write read from follows the read
        if(!infeasible && precedes(w, other) && !precedes(r, other))
          order(r, other);
        if(infeasible)
          break;
      }
      if(infeasible)
        break;
    }
  }

  result.infeasible = infeasible;
  result.nodes = nodes;
  result.edges = graph.edges;
  result.seconds =
    std::chrono::duration<double>(std::chrono::steady_clock::now() - start)
      .count();
  return result;
}
