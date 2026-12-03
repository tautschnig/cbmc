/*******************************************************************\

Module: Compute dominators for CFG of goto_function

Author: Georg Weissenbacher, georg@weissenbacher.name

\*******************************************************************/

/// \file
/// Compute dominators for CFG of goto_function

#ifndef CPROVER_ANALYSES_CFG_DOMINATORS_H
#define CPROVER_ANALYSES_CFG_DOMINATORS_H

#include <util/range.h>

#include <goto-programs/cfg.h>
#include <goto-programs/goto_functions.h>
#include <goto-programs/goto_program.h>

#include <algorithm>
#include <iosfwd>
#include <iterator>
#include <limits>
#include <optional>
#include <utility>
#include <vector>

/// Dominator tree. This computes a control-flow graph (see \ref cfgt) and the
/// dominators of its program points or, if template parameter `post_dom` is
/// true, their post-dominators. A program point A dominates a program point B
/// if every path from the entry point (the first program point) to B passes
/// through A. A post-dominates B if every path from B to an exit passes
/// through A, where the exits are the last program point and every program
/// point without successors other than itself (such as `assume(false)` or a
/// self loop). Every program point dominates itself. Program points that are
/// not reachable from the entry point (for post-dominators: from which no exit
/// is reachable) neither dominate nor are dominated by any program point, not
/// even themselves; see \ref program_point_reachable.
///
/// The dominators of a program point form a chain from the program point via
/// its immediate dominator to the entry point (or to an exit). This class
/// stores only the immediate dominator of each program point, computed
/// following "A Simple, Fast Dominance Algorithm" by Cooper, Harvey and
/// Kennedy, and the numbers at which a depth-first traversal of the resulting
/// dominator tree enters and leaves each program point. Memory is linear in
/// the number of program points and \ref dominates takes constant time. Use
/// \ref dominators to iterate over the dominators of a program point, nearest
/// first, and \ref immediate_dominator to get the nearest one.
///
/// Templated over the program type (P) and program point type (T), which need
/// to be supported by \ref cfgt. Use \ref get_node to get the \ref cfgt graph
/// node corresponding to a program point, which gives its in- and out-edges;
/// queries taking such a node save a lookup of the program point.
/// See also https://en.wikipedia.org/wiki/Dominator_(graph_theory)
template <class P, class T, bool post_dom>
class cfg_dominators_templatet
{
public:
  /// The position of a graph node in the dominator tree, which can only be
  /// read through the member functions of \ref cfg_dominators_templatet
  class nodet
  {
    friend class cfg_dominators_templatet;

    static constexpr std::size_t no_index =
      std::numeric_limits<std::size_t>::max();

    /// Graph node index of the immediate dominator, or \ref no_index for
    /// unreachable nodes and for the entry (exit) nodes
    std::size_t immediate_dominator = no_index;

    /// The numbers at which a depth-first traversal of the dominator tree
    /// enters and leaves the node, starting from 1; 0 for unreachable nodes
    std::size_t enter_number = 0;
    std::size_t leave_number = 0;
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

  /// Get the graph node (which gives predecessors and successors) for
  /// \p program_point
  typename cfgt::nodet &get_node(const T &program_point)
  {
    return cfg.get_node(program_point);
  }

  /// Get the graph node index for \p program_point
  entryt get_node_index(const T &program_point) const
  {
    return cfg.get_node_index(program_point);
  }

  /// Returns true if the program point corresponding to \p rhs_node is
  /// dominated by program point \p lhs. Saves node lookup compared to the
  /// dominates overload that takes two program points, so this version is
  /// preferable if you intend to check more than one potential dominator.
  /// Program points that are not part of the program do not dominate any
  /// program point.
  bool dominates(const T &lhs, const nodet &rhs_node) const;

  /// Returns true if program point \p lhs dominates \p rhs, which must be a
  /// program point of the program.
  bool dominates(const T &lhs, const T &rhs) const
  {
    return dominates(lhs, get_node(rhs));
  }

  /// Returns true if the program point for \p program_point_node is reachable
  /// from the entry point (for post-dominators: if an exit is reachable from
  /// it). Saves a lookup compared to the overload taking a program point, so
  /// use this overload if you already have the node.
  bool program_point_reachable(const nodet &program_point_node) const
  {
    return program_point_node.enter_number != 0;
  }

  /// Returns true if \p program_point is reachable from the entry point (for
  /// post-dominators: if an exit is reachable from \p program_point).
  bool program_point_reachable(const T &program_point) const
  {
    return program_point_reachable(get_node(program_point));
  }

  /// Returns the immediate dominator of the program point of \p node, or an
  /// empty optional if the program point is an entry point (for
  /// post-dominators: an exit) or not reachable
  std::optional<T> immediate_dominator(const typename cfgt::nodet &node) const
  {
    if(node.immediate_dominator == nodet::no_index)
      return {};
    return cfg[node.immediate_dominator].PC;
  }

  /// Returns the immediate dominator of \p program_point, or an empty optional
  /// if \p program_point is an entry point (for post-dominators: an exit) or
  /// not reachable
  std::optional<T> immediate_dominator(const T &program_point) const
  {
    return immediate_dominator(get_node(program_point));
  }

  /// Iterator over the dominators of a program point, see \ref dominators
  class dominator_iteratort
  {
  public:
    using iterator_category = std::forward_iterator_tag;
    using value_type = T;
    using difference_type = std::ptrdiff_t;
    using pointer = const T *;
    using reference = const T &;

    dominator_iteratort(const cfgt &cfg, const typename cfgt::nodet *node)
      : cfg(&cfg), node(node)
    {
    }

    reference operator*() const
    {
      return node->PC;
    }

    pointer operator->() const
    {
      return &node->PC;
    }

    dominator_iteratort &operator++()
    {
      if(node->immediate_dominator == nodet::no_index)
        node = nullptr;
      else
        node = &(*cfg)[node->immediate_dominator];
      return *this;
    }

    dominator_iteratort operator++(int)
    {
      dominator_iteratort result{*this};
      ++*this;
      return result;
    }

    bool operator==(const dominator_iteratort &other) const
    {
      return node == other.node;
    }

    bool operator!=(const dominator_iteratort &other) const
    {
      return node != other.node;
    }

  private:
    const cfgt *cfg;
    /// the current node, or nullptr past the end of the chain
    const typename cfgt::nodet *node;
  };

  /// Returns the program points that dominate the program point of \p node:
  /// the program point itself, its immediate dominator, that one's immediate
  /// dominator, and so on up to an entry point (for post-dominators: an
  /// exit). The range is empty if the program point is not reachable.
  ranget<dominator_iteratort> dominators(const typename cfgt::nodet &node) const
  {
    return ranget<dominator_iteratort>{
      dominator_iteratort{cfg, program_point_reachable(node) ? &node : nullptr},
      dominator_iteratort{cfg, nullptr}};
  }

  /// Returns the program points that dominate \p program_point, nearest
  /// first, starting with \p program_point itself, see the overload taking a
  /// graph node
  ranget<dominator_iteratort> dominators(const T &program_point) const
  {
    return dominators(get_node(program_point));
  }

  /// The first program point (for post-dominators: the last one), unless the
  /// program is empty
  T entry_node;

  void output(std::ostream &) const;

protected:
  void number_tree(const std::vector<entryt> &immediate_dominators);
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
  cfg(program);

  if(cfgt::nodes_empty(program))
    return;

  // The graph nodes are numbered from 0 to size - 1. A virtual root with index
  // size is the immediate dominator of the entry nodes, which have no
  // dominators other than themselves: the first node or, for post-dominators,
  // the last node and all nodes without successors other than themselves.
  const std::size_t size = cfg.size();
  const entryt root = size;
  const entryt unreachable = std::numeric_limits<entryt>::max();

  if(post_dom)
    entry_node = cfgt::get_last_node(program);
  else
    entry_node = cfgt::get_first_node(program);

  std::vector<bool> is_entry(size, false);
  std::vector<entryt> entries;
  const entryt first_entry = cfg.get_node_index(entry_node);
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

  // For dominators, the edges of the graph; for post-dominators, the reversed
  // edges.
  auto successors = [this](entryt index) -> const typename cfgt::edgest &
  { return post_dom ? cfg[index].in : cfg[index].out; };
  auto predecessors = [this](entryt index) -> const typename cfgt::edgest &
  { return post_dom ? cfg[index].out : cfg[index].in; };

  // Number the nodes that are reachable from the root in post-order, ignoring
  // the edges into entry nodes.
  std::vector<std::size_t> post_order(size + 1, 0);
  std::vector<entryt> reverse_post_order;
  std::vector<bool> visited(size, false);
  std::size_t counter = 0;
  typedef typename cfgt::edgest::const_iterator edge_iteratort;
  std::vector<std::pair<entryt, edge_iteratort>> stack;
  for(const entryt entry : entries)
  {
    visited[entry] = true;
    stack.emplace_back(entry, successors(entry).begin());
    while(!stack.empty())
    {
      const entryt index = stack.back().first;
      edge_iteratort &edge = stack.back().second;
      if(edge != successors(index).end())
      {
        const entryt successor = edge->first;
        ++edge;
        if(!visited[successor] && !is_entry[successor])
        {
          visited[successor] = true;
          stack.emplace_back(successor, successors(successor).begin());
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

  std::vector<entryt> immediate_dominators(size + 1, unreachable);
  auto intersect =
    [&immediate_dominators, &post_order](entryt first, entryt second)
  {
    while(first != second)
    {
      while(post_order[first] < post_order[second])
        first = immediate_dominators[first];
      while(post_order[second] < post_order[first])
        second = immediate_dominators[second];
    }
    return first;
  };

  immediate_dominators[root] = root;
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
        for(const auto &edge : predecessors(index))
        {
          const entryt predecessor = edge.first;
          if(immediate_dominators[predecessor] == unreachable)
            continue;
          new_immediate_dominator =
            new_immediate_dominator == unreachable
              ? predecessor
              : intersect(predecessor, new_immediate_dominator);
        }
      }

      if(new_immediate_dominator != immediate_dominators[index])
      {
        immediate_dominators[index] = new_immediate_dominator;
        changed = true;
      }
    }
  }

  number_tree(immediate_dominators);
}

/// Store the immediate dominators in the graph nodes and number the nodes in
/// the order in which a depth-first traversal of the dominator tree enters and
/// leaves them.
/// \param immediate_dominators: per graph node, and for the virtual root with
///   index cfg.size(), the index of the immediate dominator, or the maximum
///   value of entryt for unreachable nodes
template <class P, class T, bool post_dom>
void cfg_dominators_templatet<P, T, post_dom>::number_tree(
  const std::vector<entryt> &immediate_dominators)
{
  const entryt root = cfg.size();
  const entryt unreachable = std::numeric_limits<entryt>::max();

  std::vector<std::vector<entryt>> children(root + 1);
  for(entryt index = 0; index < root; ++index)
  {
    const entryt immediate_dominator = immediate_dominators[index];
    if(immediate_dominator == unreachable)
      continue;
    children[immediate_dominator].push_back(index);
    if(immediate_dominator != root)
      cfg[index].immediate_dominator = immediate_dominator;
  }

  // the root has number 0, the nodes in the tree have positive numbers
  std::size_t counter = 0;
  std::vector<std::pair<entryt, std::size_t>> stack{{root, 0}};
  while(!stack.empty())
  {
    const entryt index = stack.back().first;
    std::size_t &next_child = stack.back().second;
    if(next_child < children[index].size())
    {
      const entryt child = children[index][next_child];
      ++next_child;
      cfg[child].enter_number = ++counter;
      stack.emplace_back(child, 0);
    }
    else
    {
      if(index != root)
        cfg[index].leave_number = ++counter;
      stack.pop_back();
    }
  }
}

template <class P, class T, bool post_dom>
bool cfg_dominators_templatet<P, T, post_dom>::dominates(
  const T &lhs,
  const nodet &rhs_node) const
{
  // program points of other programs do not dominate any program point
  const auto entry = cfg.entry_map.find(lhs);
  if(entry == cfg.entry_map.end())
    return false;
  const auto &lhs_node = cfg[entry->second];
  if(lhs_node.PC != lhs)
    return false;

  return program_point_reachable(lhs_node) &&
         lhs_node.enter_number <= rhs_node.enter_number &&
         rhs_node.leave_number <= lhs_node.leave_number;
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

/// Print the result of the dominator computation: for each program point, the
/// set of its dominators in the order of `P::target_less_than`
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
    const auto dominators_range = dominators(cfg[node.second]);
    std::vector<T> sorted_dominators(
      dominators_range.begin(), dominators_range.end());
    std::sort(
      sorted_dominators.begin(),
      sorted_dominators.end(),
      typename P::target_less_than{});
    bool first=true;
    for(const auto &d : sorted_dominators)
    {
      if(!first)
        out << ", ";
      first=false;
      dominators_pretty_print_node(d, out);
    }
    out << "\n";
  }
}

typedef cfg_dominators_templatet<
          const goto_programt, goto_programt::const_targett, false>
        cfg_dominatorst;

typedef cfg_dominators_templatet<
          const goto_programt, goto_programt::const_targett, true>
        cfg_post_dominatorst;

template<>
inline void dominators_pretty_print_node(
  const goto_programt::const_targett &node,
  std::ostream &out)
{
  out << node->location_number;
}

#endif // CPROVER_ANALYSES_CFG_DOMINATORS_H
