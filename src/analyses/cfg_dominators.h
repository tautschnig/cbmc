/*******************************************************************\

Module: Compute dominators for CFG of goto_function

Author: Georg Weissenbacher, georg@weissenbacher.name

\*******************************************************************/

/// \file
/// Compute dominators for CFG of goto_function

#ifndef CPROVER_ANALYSES_CFG_DOMINATORS_H
#define CPROVER_ANALYSES_CFG_DOMINATORS_H

#include <goto-programs/cfg.h>
#include <goto-programs/goto_functions.h>
#include <goto-programs/goto_program.h>

#include <algorithm>
#include <iosfwd>
#include <limits>
#include <list>
#include <map>
#include <set>
#include <utility>
#include <vector>

/// Dominator graph. This computes a control-flow graph (see \ref cfgt) and
/// decorates it with dominator sets per program point, following
/// "A Simple, Fast Dominance Algorithm" by Cooper et al.
/// Templated over the program type (P) and program point type (T), which need
/// to be supported by \ref cfgt. Can compute either dominators or
/// postdominators depending on template parameter `post_dom`.
/// Use \ref cfg_dominators_templatet::dominates to directly query dominance,
/// or \ref cfg_dominators_templatet::get_node to get the \ref cfgt graph node
/// corresponding to a program point, including the in- and out-edges provided
/// by \ref cfgt as well as the dominator set computed by this class.
/// See also https://en.wikipedia.org/wiki/Dominator_(graph_theory)
template <class P, class T, bool post_dom>
class cfg_dominators_templatet
{
public:
  typedef std::set<T, typename P::target_less_than> target_sett;

  struct nodet
  {
    target_sett dominators;
  };

  typedef procedure_local_cfg_baset<nodet, P, T> cfgt;
  cfgt cfg;

  void operator()(P &program);

  /// Get the graph node (which gives dominators, predecessors and successors)
  /// for \p program_point
  const typename cfgt::nodet &get_node(const T &program_point) const
  {
    return cfg.get_node(program_point);
  }

  /// Get the graph node (which gives dominators, predecessors and successors)
  /// for \p program_point
  typename cfgt::nodet &get_node(const T &program_point)
  {
    return cfg.get_node(program_point);
  }

  /// Get the graph node index for \p program_point
  typename cfgt::entryt get_node_index(const T &program_point) const
  {
    return cfg.get_node_index(program_point);
  }

  /// Returns true if the program point corresponding to \p rhs_node is
  /// dominated by program point \p lhs. Saves node lookup compared to the
  /// dominates overload that takes two program points, so this version is
  /// preferable if you intend to check more than one potential dominator.
  /// Note by definition all program points dominate themselves.
  bool dominates(T lhs, const nodet &rhs_node) const
  {
    return rhs_node.dominators.count(lhs);
  }

  /// Returns true if program point \p lhs dominates \p rhs.
  /// Note by definition all program points dominate themselves.
  bool dominates(T lhs, T rhs) const
  {
    return dominates(lhs, get_node(rhs));
  }

  /// Returns true if the program point for \p program_point_node is reachable
  /// from the entry point. Saves a lookup compared to the overload taking a
  /// program point, so use this overload if you already have the node.
  bool program_point_reachable(const nodet &program_point_node) const
  {
    // Dominator analysis walks from the entry point, so a side-effect is to
    // identify unreachable program points (those which don't dominate even
    // themselves).
    return !program_point_node.dominators.empty();
  }

  /// Returns true if the program point for \p program_point_node is reachable
  /// from the entry point. Saves a lookup compared to the overload taking a
  /// program point, so use this overload if you already have the node.
  bool program_point_reachable(T program_point) const
  {
    // Dominator analysis walks from the entry point, so a side-effect is to
    // identify unreachable program points (those which don't dominate even
    // themselves).
    return program_point_reachable(get_node(program_point));
  }

  T entry_node;

  void output(std::ostream &) const;

protected:
  void initialise(P &program);
  void fixedpoint(P &program);
};

/// Print the result of the dominator computation
template <class P, class T, bool post_dom>
std::ostream &operator << (
  std::ostream &out,
  const cfg_dominators_templatet<P, T, post_dom> &cfg_dominators)
{
  cfg_dominators.output(out);
  return out;
}

/// Compute dominators
template <class P, class T, bool post_dom>
void cfg_dominators_templatet<P, T, post_dom>::operator()(P &program)
{
  initialise(program);
  fixedpoint(program);
}

/// Initialises the elements of the fixed point analysis
template <class P, class T, bool post_dom>
void cfg_dominators_templatet<P, T, post_dom>::initialise(P &program)
{
  cfg(program);
}

/// Computes the MOP for the dominator analysis
template <class P, class T, bool post_dom>
void cfg_dominators_templatet<P, T, post_dom>::fixedpoint(P &program)
{
  std::list<T> worklist;

  if(cfgt::nodes_empty(program))
    return;

  if(post_dom)
    entry_node = cfgt::get_last_node(program);
  else
    entry_node = cfgt::get_first_node(program);
  typename cfgt::nodet &n = cfg.get_node(entry_node);
  n.dominators.insert(entry_node);

  for(typename cfgt::edgest::const_iterator
      s_it=(post_dom?n.in:n.out).begin();
      s_it!=(post_dom?n.in:n.out).end();
      ++s_it)
    worklist.push_back(cfg[s_it->first].PC);

  // A program may have multiple "exit" nodes when self loops or assume(false)
  // instructions are present.
  if(post_dom)
  {
    for(auto &cfg_entry : cfg.entry_map)
    {
      if(cfg[cfg_entry.second].PC == entry_node)
        continue;

      typename cfgt::nodet &n_it = cfg[cfg_entry.second];
      if(
        n_it.out.empty() ||
        (n_it.out.size() == 1 && n_it.out.begin()->first == cfg_entry.second))
      {
        n_it.dominators.insert(cfg[cfg_entry.second].PC);
        for(const auto &predecessor : n_it.in)
          worklist.push_back(cfg[predecessor.first].PC);
      }
    }
  }

  while(!worklist.empty())
  {
    // get node from worklist
    T current=worklist.front();
    worklist.pop_front();

    bool changed=false;
    typename cfgt::nodet &node = cfg.get_node(current);
    if(node.dominators.empty())
    {
      for(const auto &edge : (post_dom ? node.out : node.in))
        if(!cfg[edge.first].dominators.empty())
        {
          node.dominators=cfg[edge.first].dominators;
          node.dominators.insert(current);
          changed=true;
        }
    }

    // compute intersection of predecessors
    for(const auto &edge : (post_dom ? node.out : node.in))
    {
      const target_sett &other=cfg[edge.first].dominators;
      if(other.empty())
        continue;

      typename target_sett::const_iterator n_it=node.dominators.begin();
      typename target_sett::const_iterator o_it=other.begin();

      // in-place intersection. not safe to use set_intersect
      while(n_it!=node.dominators.end() && o_it!=other.end())
      {
        if(*n_it==current)
          ++n_it;
        else if(typename P::target_less_than()(*n_it, *o_it))
        {
          changed=true;
          node.dominators.erase(n_it++);
        }
        else if(typename P::target_less_than()(*o_it, *n_it))
          ++o_it;
        else
        {
          ++n_it;
          ++o_it;
        }
      }

      while(n_it!=node.dominators.end())
      {
        if(*n_it==current)
          ++n_it;
        else
        {
          changed=true;
          node.dominators.erase(n_it++);
        }
      }
    }

    if(changed) // fixed point for node reached?
    {
      for(const auto &edge : (post_dom ? node.in : node.out))
      {
        worklist.push_back(cfg[edge.first].PC);
      }
    }
  }
}

/// Pretty-print a single node in the dominator tree. Supply a specialisation if
/// operator<< is not sufficient.
/// \param node: node to print
/// \param out: stream to pretty-print it to
template <class T>
void dominators_pretty_print_node(const T &node, std::ostream &out)
{
  out << node;
}

inline void dominators_pretty_print_node(
  const goto_programt::targett& target,
  std::ostream& out)
{
  out << target->code().pretty();
}

/// Print the result of the dominator computation
template <class P, class T, bool post_dom>
void cfg_dominators_templatet<P, T, post_dom>::output(std::ostream &out) const
{
  for(const auto &node : cfg.entries())
  {
    auto n=node.first;

    dominators_pretty_print_node(n, out);
    if(post_dom)
      out << " post-dominated by ";
    else
      out << " dominated by ";
    bool first=true;
    for(const auto &d : cfg[node.second].dominators)
    {
      if(!first)
        out << ", ";
      first=false;
      dominators_pretty_print_node(d, out);
    }
    out << "\n";
  }
}

/// Dominator tree. Like \ref cfg_dominators_templatet this computes a
/// control-flow graph (see \ref cfgt) and the dominators (or post-dominators)
/// of each program point, with the same entry (or exit) nodes. Instead of a set
/// of dominators per program point, which takes memory quadratic in the length
/// of straight-line code, it only stores the immediate dominator of each
/// program point, computed following "A Simple, Fast Dominance Algorithm" by
/// Cooper, Harvey and Kennedy, and the pre- and post-order numbers of the
/// program points in the dominator tree, which answer dominance queries in
/// constant time.
template <class P, class T, bool post_dom>
class cfg_dominator_tree_templatet
{
public:
  struct nodet
  {
  };

  typedef procedure_local_cfg_baset<nodet, P, T> cfgt;
  typedef typename cfgt::entryt entryt;
  cfgt cfg;

  void operator()(P &program);

  /// Get the graph node (which gives predecessors and successors) for
  /// \p program_point
  const typename cfgt::nodet &get_node(const T &program_point) const
  {
    return cfg.get_node(program_point);
  }

  /// Returns true if program point \p lhs dominates the program point of the
  /// graph node with index \p rhs_index. A program point that is not reachable
  /// from the entry point (for post-dominators: from which no exit node is
  /// reachable) neither dominates nor is dominated by any program point;
  /// all other program points dominate themselves.
  bool dominates(const T &lhs, entryt rhs_index) const;

  /// Returns true if program point \p lhs dominates program point \p rhs.
  bool dominates(const T &lhs, const T &rhs) const
  {
    return dominates(lhs, cfg.get_node_index(rhs));
  }

  /// Returns true if \p program_point is reachable from the entry point (for
  /// post-dominators: if an exit node is reachable from \p program_point).
  bool program_point_reachable(const T &program_point) const
  {
    return immediate_dominator.at(cfg.get_node_index(program_point)) !=
           unreachable;
  }

protected:
  static constexpr entryt unreachable = std::numeric_limits<entryt>::max();

  /// Per graph node, and for a virtual root node with index cfg.size() whose
  /// successors are the entry (or exit) nodes: the index of the immediate
  /// dominator, or \ref unreachable
  std::vector<entryt> immediate_dominator;

  /// Per graph node: the numbers at which a depth-first traversal of the
  /// dominator tree enters and leaves the node
  std::vector<std::size_t> enter_number, leave_number;

  /// The range of location numbers of the program's instructions
  std::size_t first_location_number = 0, last_location_number = 0;

  const typename cfgt::edgest &dominator_successors(entryt index) const
  {
    return post_dom ? cfg[index].in : cfg[index].out;
  }

  const typename cfgt::edgest &dominator_predecessors(entryt index) const
  {
    return post_dom ? cfg[index].out : cfg[index].in;
  }

  void number_tree(entryt root);
};

template <class P, class T, bool post_dom>
void cfg_dominator_tree_templatet<P, T, post_dom>::operator()(P &program)
{
  cfg(program);

  const std::size_t size = cfg.size();
  const entryt root = size;
  immediate_dominator.assign(size + 1, unreachable);
  enter_number.assign(size + 1, 0);
  leave_number.assign(size + 1, 0);

  if(cfgt::nodes_empty(program))
    return;

  first_location_number = cfgt::get_first_node(program)->location_number;
  last_location_number = cfgt::get_last_node(program)->location_number;

  // The entry nodes, which have no dominators other than themselves: as in
  // cfg_dominators_templatet the first node, or for post-dominators the last
  // node and all nodes without successors other than themselves.
  std::vector<bool> is_entry(size, false);
  std::vector<entryt> entries;
  const entryt first_entry = cfg.get_node_index(
    post_dom ? cfgt::get_last_node(program) : cfgt::get_first_node(program));
  entries.push_back(first_entry);
  is_entry[first_entry] = true;
  if(post_dom)
  {
    for(entryt index = 0; index < size; ++index)
    {
      const auto &out = cfg[index].out;
      if(
        index != first_entry &&
        (out.empty() || (out.size() == 1 && out.begin()->first == index)))
      {
        entries.push_back(index);
        is_entry[index] = true;
      }
    }
  }

  // Number the nodes reachable from the root in post-order.
  std::vector<std::size_t> post_order(size + 1, 0);
  std::vector<entryt> reverse_post_order;
  std::vector<bool> visited(size, false);
  std::size_t counter = 0;
  typedef typename cfgt::edgest::const_iterator edge_iteratort;
  std::vector<std::pair<entryt, edge_iteratort>> stack;
  for(const entryt entry : entries)
  {
    visited[entry] = true;
    stack.emplace_back(entry, dominator_successors(entry).begin());
    while(!stack.empty())
    {
      const entryt index = stack.back().first;
      edge_iteratort &edge = stack.back().second;
      if(edge != dominator_successors(index).end())
      {
        const entryt successor = edge->first;
        ++edge;
        if(!visited[successor] && !is_entry[successor])
        {
          visited[successor] = true;
          stack.emplace_back(
            successor, dominator_successors(successor).begin());
        }
      }
      else
      {
        post_order[index] = ++counter;
        reverse_post_order.push_back(index);
        stack.pop_back();
      }
    }
  }
  post_order[root] = ++counter;
  std::reverse(reverse_post_order.begin(), reverse_post_order.end());

  auto intersect = [this, &post_order](entryt first, entryt second)
  {
    while(first != second)
    {
      while(post_order[first] < post_order[second])
        first = immediate_dominator[first];
      while(post_order[second] < post_order[first])
        second = immediate_dominator[second];
    }
    return first;
  };

  immediate_dominator[root] = root;
  bool changed = true;
  while(changed)
  {
    changed = false;
    for(const entryt index : reverse_post_order)
    {
      entryt new_immediate_dominator = unreachable;
      if(is_entry[index])
        new_immediate_dominator = root;
      else
      {
        for(const auto &edge : dominator_predecessors(index))
        {
          const entryt predecessor = edge.first;
          if(immediate_dominator[predecessor] == unreachable)
            continue;
          new_immediate_dominator =
            new_immediate_dominator == unreachable
              ? predecessor
              : intersect(predecessor, new_immediate_dominator);
        }
      }

      if(new_immediate_dominator != immediate_dominator[index])
      {
        immediate_dominator[index] = new_immediate_dominator;
        changed = true;
      }
    }
  }

  number_tree(root);
}

/// Number the nodes of the dominator tree in the order in which a depth-first
/// traversal enters and leaves them.
/// \param root: the index of the virtual root node
template <class P, class T, bool post_dom>
void cfg_dominator_tree_templatet<P, T, post_dom>::number_tree(entryt root)
{
  std::vector<std::vector<entryt>> children(root + 1);
  for(entryt index = 0; index < root; ++index)
  {
    if(immediate_dominator[index] != unreachable)
      children[immediate_dominator[index]].push_back(index);
  }

  std::size_t counter = 0;
  std::vector<std::pair<entryt, std::size_t>> stack{{root, 0}};
  enter_number[root] = counter++;
  while(!stack.empty())
  {
    const entryt index = stack.back().first;
    std::size_t &next_child = stack.back().second;
    if(next_child < children[index].size())
    {
      const entryt child = children[index][next_child];
      ++next_child;
      enter_number[child] = counter++;
      stack.emplace_back(child, 0);
    }
    else
    {
      leave_number[index] = counter++;
      stack.pop_back();
    }
  }
}

template <class P, class T, bool post_dom>
bool cfg_dominator_tree_templatet<P, T, post_dom>::dominates(
  const T &lhs,
  entryt rhs_index) const
{
  PRECONDITION(rhs_index < cfg.size());
  // program points of other programs do not dominate any program point
  if(
    lhs->location_number < first_location_number ||
    lhs->location_number > last_location_number)
  {
    return false;
  }
  const entryt lhs_index = cfg.get_node_index(lhs);
  if(cfg[lhs_index].PC != lhs)
    return false;

  return immediate_dominator[lhs_index] != unreachable &&
         immediate_dominator[rhs_index] != unreachable &&
         enter_number[lhs_index] <= enter_number[rhs_index] &&
         leave_number[rhs_index] <= leave_number[lhs_index];
}

typedef cfg_dominators_templatet<
          const goto_programt, goto_programt::const_targett, false>
        cfg_dominatorst;

typedef cfg_dominators_templatet<
          const goto_programt, goto_programt::const_targett, true>
        cfg_post_dominatorst;

typedef cfg_dominator_tree_templatet<
  const goto_programt,
  goto_programt::const_targett,
  true>
  cfg_post_dominator_treet;

template<>
inline void dominators_pretty_print_node(
  const goto_programt::const_targett &node,
  std::ostream &out)
{
  out << node->location_number;
}

#endif // CPROVER_ANALYSES_CFG_DOMINATORS_H
