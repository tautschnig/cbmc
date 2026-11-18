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
/// it) that form a cycle show that no interleaving has these choices. Each
/// edge records its reason, literals of the formula (guards of events and
/// read-from choices) under which it holds in every execution; the reason
/// of a cycle is the union of those of its edges.

#include <util/format_expr.h>
#include <util/simplify_expr.h>

#include <solvers/decision_procedure.h>

#include "memory_model_sc.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <queue>
#include <set>

namespace
{
/// A directed graph whose edges have reasons (indices), with the
/// reachability relation of its edges.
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

  void add_edge(
    std::size_t from,
    std::size_t to,
    std::size_t reason,
    std::size_t weight)
  {
    successors[from].push_back({to, reason, weight});
    ++edges;
  }

  /// The nodes on cycles.
  std::vector<std::size_t> on_cycles() const
  {
    std::vector<std::size_t> result;
    for(std::size_t n = 0; n < size(); ++n)
    {
      if(reaches(n, n))
        result.push_back(n);
    }
    return result;
  }

  /// Recompute reach from the edges (a search from each node).
  void close()
  {
    std::vector<std::size_t> stack;
    for(std::size_t start = 0; start < size(); ++start)
    {
      auto &row = reach[start];
      std::fill(row.begin(), row.end(), 0);
      stack.clear();
      for(const auto &edge : successors[start])
        stack.push_back(edge.to);
      while(!stack.empty())
      {
        const std::size_t n = stack.back();
        stack.pop_back();
        if(test(row, n))
          continue;
        set(row, n);
        for(const auto &edge : successors[n])
        {
          if(!test(row, edge.to))
            stack.push_back(edge.to);
        }
      }
    }
  }

  /// Whether \p to is reachable from \p from by one edge or more.
  bool reaches(std::size_t from, std::size_t to) const
  {
    return test(reach[from], to);
  }

  /// The reasons of the edges of a path of one edge or more from \p from to
  /// \p to, which must exist: one of least weight.
  std::vector<std::size_t> path(std::size_t from, std::size_t to) const
  {
    // Dijkstra, from the successors of from
    std::vector<std::size_t> distance(size(), SIZE_MAX);
    std::vector<std::pair<std::size_t, std::size_t>> parent(
      size(), {SIZE_MAX, SIZE_MAX});                    // (node, edge index)
    using entryt = std::pair<std::size_t, std::size_t>; // (distance, node)
    std::priority_queue<entryt, std::vector<entryt>, std::greater<entryt>>
      queue;
    const auto relax = [&](std::size_t n, std::size_t base)
    {
      for(std::size_t i = 0; i < successors[n].size(); ++i)
      {
        const auto &edge = successors[n][i];
        const std::size_t d = base + edge.weight;
        if(d < distance[edge.to])
        {
          distance[edge.to] = d;
          parent[edge.to] = {n, i};
          queue.emplace(d, edge.to);
        }
      }
    };
    relax(from, 0);
    while(!queue.empty())
    {
      const auto [d, n] = queue.top();
      queue.pop();
      if(d > distance[n])
        continue;
      if(n == to)
        break;
      relax(n, d);
    }
    PRECONDITION(parent[to].first != SIZE_MAX);
    std::vector<std::size_t> reasons;
    std::size_t n = to;
    do
    {
      const auto &p = parent[n];
      reasons.push_back(successors[p.first][p.second].reason);
      n = p.first;
    } while(n != from);
    return reasons;
  }

  std::size_t edges = 0;

private:
  struct edget
  {
    std::size_t to, reason, weight;
  };
  std::vector<std::vector<edget>> successors;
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
  if(getenv("A2_DUMP") != nullptr)
  {
    for(const auto &entry : node_of)
      std::cerr << "node " << entry.second << " thread "
                << entry.first->source.thread_nr << " #"
                << numbering[entry.first] << " "
                << (entry.first->is_shared_read()    ? "R "
                    : entry.first->is_shared_write() ? "W "
                                                     : "S ")
                << format(entry.first->ssa_lhs) << '\n';
  }
  order_grapht graph{nodes};

  // The reasons of the edges: the literals under which they hold; for an
  // edge of program order, its events (a path of such edges in a thread
  // holds if its first and last events are executed).
  struct reasont
  {
    std::vector<exprt> literals;
    std::optional<std::pair<event_it, event_it>> program_order;
  };
  std::vector<reasont> reasons;
  const auto reason = [&reasons](std::vector<exprt> literals)
  {
    reasons.push_back({std::move(literals), {}});
    return reasons.size() - 1;
  };
  const auto po_reason = [&reasons](event_it a, event_it b)
  {
    reasons.push_back({{}, std::make_pair(a, b)});
    return reasons.size() - 1;
  };

  // program order: two executed events of a thread
  for(const auto &thread : per_thread)
  {
    for(std::size_t i = 1; i < thread.second.size(); ++i)
    {
      const event_it a = thread.second[i - 1], b = thread.second[i];
      if(node_of[a] != node_of[b])
        graph.add_edge(node_of[a], node_of[b], po_reason(a, b), 2);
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
      const event_it first = thread->second.front();
      graph.add_edge(
        spawn->second,
        node_of[first],
        reason({spawns[n]->guard, first->guard}),
        2);
    }
  }
  // final atomic sections
  for(const auto &entry : node_of)
  {
    const std::size_t why = reason({entry.first->guard});
    if(is_final(entry.first))
      graph.add_edge(final_node, entry.second, why, 1);
    else
      graph.add_edge(entry.second, final_node, why, 1);
  }

  // read-from: (write, read, the reason (the choice and the read's guard))
  struct rft
  {
    event_it w, r;
    std::size_t why;
  };
  std::vector<rft> read_from;
  for(const auto &choice : choice_symbols)
  {
    const event_it r = choice.first.first;
    const event_it w = choice.first.second;
    if(node_of.count(r) == 0 || !holds(choice.second))
      continue;
    // the choice implies the write's guard
    if(node_of.count(w) == 0)
      continue;
    if(getenv("A2_DUMP") != nullptr)
      std::cerr << "rf " << node_of[w] << " -> " << node_of[r] << '\n';
    const std::size_t why = reason({choice.second, r->guard});
    read_from.push_back({w, r, why});
    if(node_of[w] != node_of[r])
      graph.add_edge(node_of[w], node_of[r], why, 2);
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

  // Whether a precedes b, and why.
  const auto precedes = [&](event_it a, event_it b)
  {
    const std::size_t na = node_of[a], nb = node_of[b];
    return na == nb ? numbering[a] < numbering[b] : graph.reaches(na, nb);
  };
  const auto why_precedes = [&](event_it a, event_it b)
  {
    const std::size_t na = node_of[a], nb = node_of[b];
    if(na == nb)
      return std::vector<std::size_t>{po_reason(a, b)};
    return graph.path(na, nb);
  };
  // the literals of the reasons \p whys (of the edges of a path, in either
  // order), and \p more: of consecutive edges of program order in a
  // thread, only the guards of the first and the last event
  const auto literals =
    [&](const std::vector<std::size_t> &whys, std::vector<exprt> more)
  {
    std::optional<std::pair<event_it, event_it>> run;
    const auto end_run = [&]()
    {
      if(run.has_value())
      {
        more.push_back(run->first->guard);
        more.push_back(run->second->guard);
        run.reset();
      }
    };
    for(const std::size_t why : whys)
    {
      const reasont &r = reasons[why];
      if(r.program_order.has_value())
      {
        const event_it a = r.program_order->first;
        const event_it b = r.program_order->second;
        if(
          run.has_value() &&
          run->first->source.thread_nr == a->source.thread_nr)
        {
          if(numbering[a] < numbering[run->first])
            run->first = a;
          if(numbering[b] > numbering[run->second])
            run->second = b;
        }
        else
        {
          end_run();
          run = std::make_pair(a, b);
        }
        continue;
      }
      end_run();
      more.insert(more.end(), r.literals.begin(), r.literals.end());
    }
    end_run();
    return more;
  };

  // Derived orders (rules 2 and 3), until a fixpoint or a cycle.
  std::optional<std::vector<exprt>> cycle;
  std::vector<std::vector<exprt>> cycles;
  for(bool changed = true; changed && !cycle.has_value();)
  {
    graph.close();
    ++result.rounds;
    const auto on_cycles = graph.on_cycles();
    if(!on_cycles.empty())
    {
      // A cycle through each of (up to 64 of) the nodes on cycles: each
      // gives a refinement.
      const std::size_t step = std::max<std::size_t>(1, on_cycles.size() / 64);
      for(std::size_t i = 0; i < on_cycles.size(); i += step)
        cycles.push_back(literals(graph.path(on_cycles[i], on_cycles[i]), {}));
      cycle = cycles.front();
      break;
    }
    changed = false;
    // b must precede a, for the reasons \p why
    const auto order = [&](event_it b, event_it a, std::vector<exprt> why)
    {
      if(node_of[a] == node_of[b])
      {
        // in an atomic section: in program order, or a contradiction
        if(numbering[b] >= numbering[a])
        {
          cycle = literals({}, why);
          cycles.push_back(*cycle);
        }
        return;
      }
      const std::size_t weight = why.size();
      graph.add_edge(node_of[b], node_of[a], reason(std::move(why)), weight);
      ++result.derived;
      changed = true;
    };
    for(const auto &rf : read_from)
    {
      for(const event_it other : writes[address(rf.w)])
      {
        if(other == rf.w)
          continue;
        // rule 2: a write that precedes the read precedes the write it
        // reads from
        if(precedes(other, rf.r) && !precedes(other, rf.w))
        {
          auto whys = why_precedes(other, rf.r);
          whys.push_back(rf.why);
          order(other, rf.w, literals(whys, {other->guard}));
        }
        // rule 3: a write that follows the write read from follows the read
        if(
          !cycle.has_value() && precedes(rf.w, other) && !precedes(rf.r, other))
        {
          auto whys = why_precedes(rf.w, other);
          whys.push_back(rf.why);
          order(rf.r, other, literals(whys, {other->guard}));
        }
        if(cycle.has_value())
          break;
      }
      if(cycle.has_value())
        break;
    }
  }

  // Data races (spike A4): a race of a and b in the model needs the bound
  // before each (the clock of the last synchronising event of its thread
  // before it, or of its spawn) to be less than the bound after the other
  // (of the first synchronising event after it). If the graph orders a
  // synchronising event after b before (or at) one before a, no execution
  // with the reasons of that order has the race.
  if(!cycle.has_value() && !race_pairs.empty())
  {
    const auto synchronises = [&](event_it e, bool own)
    {
      const auto sc = sync_conditions.find(e);
      if(sc == sync_conditions.end() || !holds(sc->second))
        return false;
      return own || holds(e->access_condition);
    };
    // the reasons for e to be a synchronising event of its thread
    const auto sync_literals = [&](event_it e, bool own)
    {
      std::vector<exprt> literals{e->guard, sync_conditions.at(e)};
      if(!own)
        literals.push_back(e->access_condition);
      return literals;
    };
    // the last synchronising event before a (or a itself, or a's spawn)
    const auto before =
      [&](event_it a) -> std::optional<std::pair<event_it, bool>>
    {
      const auto &events = per_thread[a->source.thread_nr];
      std::optional<std::pair<event_it, bool>> found;
      for(const event_it e : events)
      {
        if(numbering[e] > numbering[a])
          break;
        if(synchronises(e, e == a))
          found = std::make_pair(e, e == a);
      }
      if(!found.has_value() && a->source.thread_nr != 0)
      {
        const auto spawn = spawn_events.find(a->source.thread_nr);
        if(spawn != spawn_events.end() && node_of.count(spawn->second) != 0)
          found = std::make_pair(spawn->second, true);
      }
      return found;
    };
    // the first synchronising event after b (or b itself)
    const auto after =
      [&](event_it b) -> std::optional<std::pair<event_it, bool>>
    {
      for(const event_it e : per_thread[b->source.thread_nr])
      {
        if(numbering[e] < numbering[b])
          continue;
        if(synchronises(e, e == b))
          return std::make_pair(e, e == b);
      }
      return {};
    };
    // why next (after b) is at or before previous (before a)
    const auto refute =
      [&](event_it a, event_it b) -> std::optional<std::vector<exprt>>
    {
      const auto previous = before(a);
      const auto next = after(b);
      if(!previous.has_value() || !next.has_value())
        return {};
      const std::size_t np = node_of[previous->first];
      const std::size_t nn = node_of[next->first];
      std::vector<std::size_t> whys;
      if(np != nn)
      {
        if(!graph.reaches(nn, np))
          return {};
        whys = graph.path(nn, np);
      }
      auto sync = sync_literals(previous->first, previous->second);
      for(auto &l : sync_literals(next->first, next->second))
        sync.push_back(std::move(l));
      return literals(whys, std::move(sync));
    };
    for(const auto &pair : race_pairs)
    {
      if(!holds(pair.race))
        continue;
      ++result.races;
      auto why = refute(pair.a, pair.b);
      if(!why.has_value())
        why = refute(pair.b, pair.a);
      if(!why.has_value())
      {
        ++result.unrefuted_races;
        continue;
      }
      why->push_back(pair.race);
      cycles.push_back(std::move(*why));
    }
  }

  result.infeasible = cycle.has_value();
  std::set<std::set<exprt>> distinct;
  for(const auto &literals_of_cycle : cycles)
  {
    // without duplicates, and without true
    std::set<exprt> unique;
    for(const exprt &literal : literals_of_cycle)
    {
      if(!literal.is_true())
        unique.insert(literal);
    }
    if(!unique.empty() && distinct.insert(unique).second)
      result.reasons.emplace_back(unique.begin(), unique.end());
  }
  result.nodes = nodes;
  result.edges = graph.edges;
  result.seconds =
    std::chrono::duration<double>(std::chrono::steady_clock::now() - start)
      .count();
  return result;
}
