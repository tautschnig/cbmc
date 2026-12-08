/*******************************************************************\

Module: Performance findings: tests of caches and lazy initialisation

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings: tests of caches and of lazily initialised objects
/// (see perf_cache_tests.h)

#include "perf_cache_tests.h"

#include <util/expr_util.h>
#include <util/namespace.h>
#include <util/pointer_expr.h>
#include <util/std_expr.h>
#include <util/symbol.h>

#include <langapi/language_util.h>

#include <map>

namespace
{
using targett = goto_programt::const_targett;

/// \return \p expr without typecasts, also in its operands
exprt without_typecasts(const exprt &expr)
{
  if(expr.id() == ID_typecast)
    return without_typecasts(to_typecast_expr(expr).op());
  exprt result = expr;
  for(auto &op : result.operands())
    op = without_typecasts(op);
  return result;
}

/// \return true if \p e is a constant zero or a null pointer
bool is_zero_constant(const exprt &e)
{
  return e.is_constant() &&
         (e.is_zero() || to_constant_expr(e).is_null_pointer());
}

bool is_lvalue(const exprt &e)
{
  return (e.id() == ID_symbol && e.type().id() != ID_code) ||
         e.id() == ID_member || e.id() == ID_dereference || e.id() == ID_index;
}

/// \return true if the condition \p e (without typecasts) holds only if a
///   tested object is present: a pointer or flag that is not zero, or a key
///   that compares equal
bool present(const exprt &e);

/// \return true if the negation of \p e holds only if a tested object is
///   present
bool present_negated(const exprt &e)
{
  if(e.id() == ID_not)
    return present(to_not_expr(e).op());
  if(e.id() == ID_or)
  {
    for(const auto &op : e.operands())
    {
      if(present_negated(op))
        return true;
    }
    return false;
  }
  if(e.id() == ID_equal)
  {
    const auto &r = to_equal_expr(e);
    return (is_zero_constant(r.rhs()) && is_lvalue(r.lhs())) ||
           (is_zero_constant(r.lhs()) && is_lvalue(r.rhs()));
  }
  if(e.id() == ID_notequal)
  {
    const auto &r = to_notequal_expr(e);
    return !r.lhs().is_constant() && !r.rhs().is_constant();
  }
  return false;
}

bool present(const exprt &e)
{
  if(e.id() == ID_not)
    return present_negated(to_not_expr(e).op());
  if(e.id() == ID_and)
  {
    for(const auto &op : e.operands())
    {
      if(present(op))
        return true;
    }
    return false;
  }
  if(e.id() == ID_notequal)
  {
    const auto &r = to_notequal_expr(e);
    return (is_zero_constant(r.rhs()) && is_lvalue(r.lhs())) ||
           (is_zero_constant(r.lhs()) && is_lvalue(r.rhs()));
  }
  if(e.id() == ID_equal)
  {
    const auto &r = to_equal_expr(e);
    return !r.lhs().is_constant() && !r.rhs().is_constant();
  }
  return is_lvalue(e);
}

/// \return true if \p e (without typecasts) is an lvalue that outlives the
///   function: a static variable, or memory reached through a pointer
bool is_shared_lvalue(const exprt &e, const namespacet &ns)
{
  if(e.id() == ID_symbol)
  {
    const symbolt *symbol = nullptr;
    return !ns.lookup(to_symbol_expr(e).identifier(), symbol) &&
           symbol->is_static_lifetime;
  }
  if(e.id() == ID_member)
    return is_shared_lvalue(to_member_expr(e).compound(), ns);
  if(e.id() == ID_index)
    return is_shared_lvalue(to_index_expr(e).array(), ns);
  return e.id() == ID_dereference;
}

/// What a test reads, and what would fill it.
struct readst
{
  /// The lvalues the condition reads (without typecasts).
  std::set<exprt> lvalues;
  /// The pointers whose objects' members the condition reads.
  std::set<exprt> bases;
  /// The containers of lookups whose results the condition reads (the
  /// first argument of the call that defines a tested local variable).
  std::set<exprt> containers;
  /// Tested local variables that hold a lookup's result.
  std::set<irep_idt> found;
  /// The calls that define them (not fills).
  perf_target_sett lookups;
};

/// The definitions of the local variable \p id in \p body: a call's
/// result, possibly through temporaries, or an lvalue it is assigned.
void add_definitions(
  const goto_programt &body,
  const irep_idt &id,
  const namespacet &ns,
  readst &reads,
  std::size_t depth)
{
  if(depth > 3)
    return;
  for(auto t = body.instructions.begin(); t != body.instructions.end(); ++t)
  {
    // (a lookup returns the object it found; a predicate on an object, as
    // the kernel's buffer_uptodate(bh), is no lookup)
    if(
      t->is_function_call() && t->call_lhs().id() == ID_symbol &&
      to_symbol_expr(t->call_lhs()).identifier() == id &&
      t->call_lhs().type().id() == ID_pointer)
    {
      reads.found.insert(id);
      reads.lookups.insert(t);
      if(!t->call_arguments().empty())
      {
        const exprt first = without_typecasts(t->call_arguments().front());
        if(!first.is_constant())
          reads.containers.insert(first);
        if(first.id() == ID_address_of)
          reads.containers.insert(
            without_typecasts(to_address_of_expr(first).object()));
      }
    }
    else if(
      t->is_assign() && t->assign_lhs().id() == ID_symbol &&
      to_symbol_expr(t->assign_lhs()).identifier() == id)
    {
      const exprt rhs = without_typecasts(t->assign_rhs());
      if(rhs.id() == ID_symbol)
      {
        const symbolt *symbol = nullptr;
        if(
          !ns.lookup(to_symbol_expr(rhs).identifier(), symbol) &&
          !symbol->is_static_lifetime)
        {
          add_definitions(
            body, to_symbol_expr(rhs).identifier(), ns, reads, depth + 1);
          if(reads.found.count(to_symbol_expr(rhs).identifier()) != 0)
            reads.found.insert(id);
        }
      }
      else if(is_lvalue(rhs) && is_shared_lvalue(rhs, ns))
        reads.lvalues.insert(rhs);
    }
  }
}

readst reads_of(const goto_programt &body, const exprt &c, const namespacet &ns)
{
  readst reads;
  std::set<irep_idt> locals;
  c.visit_pre(
    [&](const exprt &e)
    {
      if(!is_lvalue(e))
        return;
      reads.lvalues.insert(e);
      if(e.id() == ID_member)
      {
        const exprt &compound = to_member_expr(e).compound();
        if(compound.id() == ID_dereference)
          reads.bases.insert(to_dereference_expr(compound).pointer());
      }
      else if(e.id() == ID_dereference)
        reads.bases.insert(to_dereference_expr(e).pointer());
      else if(e.id() == ID_symbol)
      {
        const symbolt *symbol = nullptr;
        if(
          !ns.lookup(to_symbol_expr(e).identifier(), symbol) &&
          !symbol->is_static_lifetime)
        {
          locals.insert(to_symbol_expr(e).identifier());
        }
      }
    });
  for(const auto &local : locals)
    add_definitions(body, local, ns, reads, 0);
  return reads;
}

/// \return true if the instruction \p t fills what \p reads describes
bool fills(targett t, const readst &reads, const namespacet &ns)
{
  auto found_member = [&reads](const exprt &lhs)
  {
    const exprt *base = nullptr;
    if(
      lhs.id() == ID_member &&
      to_member_expr(lhs).compound().id() == ID_dereference)
    {
      base = &to_dereference_expr(to_member_expr(lhs).compound()).pointer();
    }
    else if(lhs.id() == ID_dereference)
      base = &to_dereference_expr(lhs).pointer();
    return base != nullptr && base->id() == ID_symbol &&
           reads.found.count(to_symbol_expr(*base).identifier()) != 0;
  };
  auto written = [&](const exprt &raw)
  {
    const exprt lhs = without_typecasts(raw);
    return (reads.lvalues.count(lhs) != 0 && is_shared_lvalue(lhs, ns)) ||
           found_member(lhs);
  };
  if(t->is_assign())
    return written(t->assign_lhs());
  if(!t->is_function_call() || reads.lookups.count(t) != 0)
    return false;
  if(t->call_lhs().is_not_nil() && written(t->call_lhs()))
    return true;
  for(const auto &argument : t->call_arguments())
  {
    const exprt a = without_typecasts(argument);
    if(a.is_constant())
      continue;
    if(a.id() == ID_address_of)
    {
      const exprt object = without_typecasts(to_address_of_expr(a).object());
      if(reads.lvalues.count(object) != 0 && is_shared_lvalue(object, ns))
        return true;
    }
    if(reads.bases.count(a) != 0 || reads.containers.count(a) != 0)
      return true;
  }
  return false;
}

/// \return the instructions of \p scope reachable from \p start, not
///   taking the edges in \p cuts
perf_target_sett reach(
  const goto_programt &body,
  const perf_target_sett *scope,
  targett start,
  const std::map<targett, targett, goto_programt::target_less_than> &cuts)
{
  auto in_scope = [&](targett t)
  {
    return t != body.instructions.end() &&
           (scope == nullptr || scope->count(t) != 0);
  };
  perf_target_sett result;
  if(!in_scope(start))
    return result;
  std::vector<targett> work{start};
  result.insert(start);
  while(!work.empty())
  {
    const targett t = work.back();
    work.pop_back();
    const auto cut = cuts.find(t);
    for(const auto &next : body.get_successors(t))
    {
      if(cut != cuts.end() && cut->second == next)
        continue;
      if(in_scope(next) && result.insert(next).second)
        work.push_back(next);
    }
  }
  return result;
}

struct candidatet
{
  targett test;
  targett hit;
  targett miss;
  /// The fills of what the test reads, in program order.
  std::vector<targett> fills;
  /// What the miss edge reaches (with no edges cut: an inner test of the
  /// same object, as the second check of double-checked initialisation,
  /// does not hide the fill from the outer one).
  perf_target_sett miss_side;
};
} // namespace

std::vector<perf_cache_testt> perf_find_cache_tests(
  const goto_programt &body,
  const perf_target_sett *scope,
  goto_programt::const_targett start,
  const namespacet &ns,
  const std::function<bool(goto_programt::const_targett)> &no_fill,
  std::size_t max_tests)
{
  std::vector<perf_cache_testt> result;
  const std::map<targett, targett, goto_programt::target_less_than> none;
  const perf_target_sett reachable = reach(body, scope, start, none);
  std::vector<candidatet> candidates;
  // (in program order: sets of targets are ordered by address)
  for(auto t = body.instructions.begin(); t != body.instructions.end(); ++t)
  {
    if(reachable.count(t) == 0)
      continue;
    if(!t->is_goto() || t->condition().is_true() || t->condition().is_false())
      continue;
    const targett target = t->get_target();
    const targett next = std::next(t);
    if(target == next || next == body.instructions.end())
      continue;
    const exprt c = without_typecasts(t->condition());
    candidatet candidate{t, target, next, {}, {}};
    if(present_negated(c))
    {
      candidate.hit = next;
      candidate.miss = target;
    }
    else if(!present(c))
      continue;
    const readst reads = reads_of(body, c, ns);
    for(auto f = body.instructions.begin(); f != body.instructions.end(); ++f)
    {
      if(
        f != t && reachable.count(f) != 0 &&
        !(f->is_function_call() && no_fill(f)) && fills(f, reads, ns))
      {
        candidate.fills.push_back(f);
      }
    }
    if(candidate.fills.empty())
      continue;
    candidate.miss_side = reach(body, scope, candidate.miss, none);
    candidates.push_back(std::move(candidate));
    if(candidates.size() >= 4 * max_tests)
      break;
  }
  std::map<targett, targett, goto_programt::target_less_than> cuts;
  std::vector<bool> accepted(candidates.size(), false);
  for(bool changed = true; changed && result.size() < max_tests;)
  {
    changed = false;
    for(std::size_t i = 0; i < candidates.size(); ++i)
    {
      if(accepted[i])
        continue;
      const candidatet &candidate = candidates[i];
      const perf_target_sett hit = reach(body, scope, candidate.hit, cuts);
      for(const auto &f : candidate.fills)
      {
        if(candidate.miss_side.count(f) == 0 || hit.count(f) != 0)
          continue;
        accepted[i] = true;
        cuts[candidate.test] = candidate.miss;
        result.push_back({candidate.test, candidate.miss, f});
        changed = true;
        break;
      }
      if(result.size() >= max_tests)
        break;
    }
  }
  return result;
}

perf_target_sett perf_hit_path(
  const goto_programt &body,
  const perf_target_sett *scope,
  goto_programt::const_targett start,
  const std::vector<perf_cache_testt> &tests)
{
  std::map<targett, targett, goto_programt::target_less_than> cuts;
  for(const auto &test : tests)
    cuts[test.test] = test.miss;
  return reach(body, scope, start, cuts);
}

std::string perf_cache_test_text(
  const perf_cache_testt &test,
  const namespacet &ns,
  const irep_idt &function)
{
  const auto &location = test.test->source_location();
  const auto &fill = test.fill->source_location();
  return from_expr(ns, function, test.test->condition()) + " (" +
         id2string(location.get_file()) + ":" + id2string(location.get_line()) +
         "), filled at line " + id2string(fill.get_line());
}
