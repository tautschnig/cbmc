/*******************************************************************\

Module: Candidate loop invariants for Houdini

Author: Kiro

\*******************************************************************/

/// \file
/// Candidate loop invariants for Houdini (see loop_invariant_candidates.h).

#include "loop_invariant_candidates.h"

#include <util/arith_tools.h>
#include <util/c_types.h>
#include <util/cprover_prefix.h>
#include <util/message.h>
#include <util/mp_arith.h>
#include <util/pointer_expr.h>
#include <util/pointer_predicates.h>
#include <util/prefix.h>
#include <util/std_expr.h>

#include <goto-programs/goto_model.h>

#include <ansi-c/c_expr.h>
#include <langapi/language_util.h>

#include <algorithm>
#include <map>
#include <set>

/// The prefix of the names of the candidates' variables (that of
/// houdini_symex_checkert::candidate_symbol_prefix) and of their
/// properties' descriptions.
static const char candidate_prefix[] = CPROVER_PREFIX "candidate$loop";
/// The progress counters of thread_modular.cpp (thread_modular$count$
/// <start routine>$<number>).
static const std::string progress_counter_prefix = "thread_modular$count$";
static const char property_prefix[] = "candidate invariant: ";

static bool is_integer(const typet &type)
{
  return type.id() == ID_signedbv || type.id() == ID_unsignedbv;
}

/// Whether \p function_id is a function of the program (not of the
/// library or of CPROVER).
static bool
is_program_function(const goto_modelt &goto_model, const irep_idt &function_id)
{
  if(has_prefix(id2string(function_id), CPROVER_PREFIX))
    return false;
  const symbolt *symbol = goto_model.symbol_table.lookup(function_id);
  return symbol != nullptr &&
         !has_prefix(id2string(symbol->location.get_file()), "<builtin");
}

/// The root variable of an lvalue (none under a dereference).
static const symbol_exprt *root_of(const exprt &lvalue)
{
  const exprt *e = &lvalue;
  while(e->id() == ID_member || e->id() == ID_index || e->id() == ID_typecast)
    e = &e->operands().front();
  return e->id() == ID_symbol ? &to_symbol_expr(*e) : nullptr;
}

namespace
{
class loop_candidatest
{
public:
  loop_candidatest(goto_modelt &goto_model, message_handlert &message_handler)
    : goto_model(goto_model), ns(goto_model.symbol_table), log(message_handler)
  {
  }

  void operator()();

private:
  goto_modelt &goto_model;
  const namespacet ns;
  messaget log;
  std::size_t total = 0;

  void add(
    const irep_idt &function_id,
    goto_programt &body,
    goto_programt::targett head,
    goto_programt::targett latch,
    std::size_t loop_number);
};

void loop_candidatest::add(
  const irep_idt &function_id,
  goto_programt &body,
  goto_programt::targett head,
  goto_programt::targett latch,
  std::size_t loop_number)
{
  // the variables in scope at the head (declared before it, not in the
  // loop), and those of the loop
  std::set<irep_idt> declared_before, declared_in_loop;
  bool in_loop = false;
  for(auto it = body.instructions.begin(); it != body.instructions.end(); ++it)
  {
    if(it == head)
      in_loop = true;
    if(it->is_decl())
    {
      (in_loop ? declared_in_loop : declared_before)
        .insert(it->decl_symbol().identifier());
    }
    if(it == latch)
      break;
  }
  auto in_scope = [&](const symbol_exprt &symbol)
  {
    const irep_idt &id = symbol.identifier();
    if(has_prefix(id2string(id), CPROVER_PREFIX))
      return false;
    if(declared_in_loop.count(id) != 0)
      return false;
    const symbolt *s = goto_model.symbol_table.lookup(id);
    if(s == nullptr || s->is_type || s->type.id() == ID_code)
      return false;
    // (no temporaries of the front-end or of other passes, but the
    // progress counters of --thread-modular-infer)
    if(
      id2string(s->base_name).find('$') != std::string::npos &&
      !has_prefix(id2string(id), progress_counter_prefix))
    {
      return false;
    }
    return s->is_static_lifetime || s->is_parameter ||
           declared_before.count(id) != 0;
  };

  std::map<irep_idt, symbol_exprt> assigned, used;
  // (the progress counters of the thread whose start routine this is: a
  // loop of the thread relates them to its own variables)
  const std::string own_counters =
    progress_counter_prefix + id2string(function_id) + "$";
  for(const auto &entry : goto_model.symbol_table.symbols)
  {
    if(has_prefix(id2string(entry.first), own_counters))
      used.emplace(entry.first, entry.second.symbol_expr());
  }
  std::set<mp_integer> constants{0};
  auto add_constants = [&](const exprt &expr)
  {
    expr.visit_pre(
      [&](const exprt &e)
      {
        if(e.is_constant() && is_integer(e.type()) && constants.size() < 6)
        {
          const auto value = numeric_cast<mp_integer>(to_constant_expr(e));
          if(value.has_value())
            constants.insert(*value);
        }
      });
  };
  auto add_used = [&](const exprt &expr)
  {
    expr.visit_pre(
      [&](const exprt &e)
      {
        if(
          e.id() == ID_symbol &&
          (is_integer(e.type()) || e.type().id() == ID_pointer) &&
          in_scope(to_symbol_expr(e)))
        {
          used.emplace(to_symbol_expr(e).identifier(), to_symbol_expr(e));
        }
      });
  };
  // (the integer fields of the objects that pointers in scope point to,
  // such as a pool's count, and whether the loop writes them)
  std::map<exprt, bool> fields;
  std::set<irep_idt> pointers_assigned;
  auto add_fields = [&](const exprt &expr, bool written)
  {
    expr.visit_pre(
      [&](const exprt &e)
      {
        if(
          e.id() == ID_member && is_integer(e.type()) &&
          to_member_expr(e).struct_op().id() == ID_dereference)
        {
          const exprt *pointer =
            &to_dereference_expr(to_member_expr(e).struct_op()).pointer();
          while(pointer->id() == ID_typecast)
            pointer = &to_typecast_expr(*pointer).op();
          if(
            pointer->id() == ID_symbol && in_scope(to_symbol_expr(*pointer)) &&
            (fields.count(e) != 0 || fields.size() < 6))
          {
            fields[e] |= written && &e == &expr;
          }
        }
      });
  };
  for(auto it = head;; ++it)
  {
    if(
      it->is_assign() ||
      (it->is_function_call() && it->call_lhs().is_not_nil()))
    {
      const exprt &lhs = it->is_assign() ? it->assign_lhs() : it->call_lhs();
      const symbol_exprt *root = root_of(lhs);
      if(root != nullptr && lhs.id() == ID_symbol && in_scope(*root))
        assigned.emplace(root->identifier(), *root);
      if(lhs.id() == ID_symbol)
        pointers_assigned.insert(to_symbol_expr(lhs).identifier());
      if(lhs.id() != ID_symbol)
        add_used(lhs);
      add_fields(lhs, true);
    }
    if(it->is_assign())
    {
      add_constants(it->assign_rhs());
      add_used(it->assign_rhs());
      add_fields(it->assign_rhs(), false);
    }
    if(it->is_function_call())
    {
      for(const auto &arg : it->call_arguments())
        add_used(arg);
    }
    if(it->has_condition())
    {
      add_constants(it->condition());
      add_used(it->condition());
      add_fields(it->condition(), false);
    }
    if(it == latch)
      break;
  }
  // (not of the pointers that the loop changes)
  for(auto it = fields.begin(); it != fields.end();)
  {
    bool changed = false;
    it->first.visit_pre(
      [&](const exprt &e)
      {
        if(
          e.id() == ID_symbol &&
          pointers_assigned.count(to_symbol_expr(e).identifier()) != 0)
        {
          changed = true;
        }
      });
    it = changed ? fields.erase(it) : std::next(it);
  }

  std::vector<symbol_exprt> integers, pointers;
  std::set<irep_idt> seen;
  for(const auto &map : {assigned, used})
  {
    for(const auto &entry : map)
    {
      if(!seen.insert(entry.first).second)
        continue;
      if(is_integer(entry.second.type()) && integers.size() < 10)
        integers.push_back(entry.second);
      else if(entry.second.type().id() == ID_pointer && pointers.size() < 4)
        pointers.push_back(entry.second);
    }
  }

  // a comparison of integers (of a common type if theirs differ)
  auto compare = [](exprt a, const irep_idt &relation, exprt b) -> exprt
  {
    if(a.type() != b.type())
    {
      const std::size_t width = std::max(
        to_bitvector_type(a.type()).get_width(),
        to_bitvector_type(b.type()).get_width());
      const signedbv_typet common{width + 1};
      a = typecast_exprt{a, common};
      b = typecast_exprt{b, common};
    }
    return binary_relation_exprt{std::move(a), relation, std::move(b)};
  };
  const std::vector<irep_idt> orders{ID_le, ID_ge, ID_lt, ID_gt};
  std::vector<exprt> candidates;
  for(std::size_t i = 0; i < integers.size(); ++i)
  {
    const symbol_exprt &v = integers[i];
    for(const auto &c : constants)
    {
      const constant_exprt value = from_integer(c, v.type());
      if(numeric_cast<mp_integer>(value) != c)
        continue; // (not representable)
      candidates.push_back(binary_relation_exprt{v, ID_ge, value});
      candidates.push_back(binary_relation_exprt{v, ID_le, value});
      // (such as a seed that is never 0, whatever its sign)
      candidates.push_back(notequal_exprt{v, value});
    }
    for(std::size_t j = i + 1; j < integers.size(); ++j)
    {
      for(const irep_idt &relation : orders)
        candidates.push_back(compare(v, relation, integers[j]));
    }
    if(assigned.count(v.identifier()) != 0)
    {
      const history_exprt entry{v, ID_loop_entry};
      candidates.push_back(binary_relation_exprt{v, ID_ge, entry});
      candidates.push_back(binary_relation_exprt{v, ID_le, entry});
    }
    // bounds of indices
    for(const auto &p : pointers)
    {
      const object_size_exprt size{p, size_type()};
      candidates.push_back(compare(v, ID_lt, size));
      candidates.push_back(compare(v, ID_le, size));
    }
  }
  // (the fields of objects, against the constants and the integers, such
  // as a pool's count of threads against the index of the loop that
  // starts them; and against their values on entry if the loop writes
  // them)
  for(const auto &field : fields)
  {
    const exprt &f = field.first;
    for(const auto &c : constants)
    {
      const constant_exprt value = from_integer(c, f.type());
      if(numeric_cast<mp_integer>(value) != c)
        continue;
      candidates.push_back(binary_relation_exprt{f, ID_ge, value});
      candidates.push_back(binary_relation_exprt{f, ID_le, value});
    }
    for(const auto &v : integers)
    {
      candidates.push_back(compare(f, ID_le, v));
      candidates.push_back(compare(f, ID_ge, v));
    }
    if(field.second)
    {
      const history_exprt entry{f, ID_loop_entry};
      candidates.push_back(binary_relation_exprt{f, ID_ge, entry});
      candidates.push_back(binary_relation_exprt{f, ID_le, entry});
    }
  }
  // (and the other integer fields of the objects that the loop's pointers
  // point to, against their values on entry: the loop may pass the pointer
  // to functions that write some fields, where the loop's contract havocs
  // the others too, such as the fields that a pool's mutex protects, which
  // its acquisitions in the functions havoc where other threads may change
  // them, but which main keeps)
  std::size_t others = 0;
  for(const auto &p : pointers)
  {
    if(
      assigned.count(p.identifier()) != 0 ||
      to_pointer_type(p.type()).base_type().id() != ID_struct_tag)
    {
      continue;
    }
    const struct_tag_typet &tag =
      to_struct_tag_type(to_pointer_type(p.type()).base_type());
    const symbolt *s = goto_model.symbol_table.lookup(tag.get_identifier());
    if(s == nullptr || s->type.id() != ID_struct)
      continue;
    for(const auto &component : to_struct_type(s->type).components())
    {
      if(!is_integer(component.type()) || others >= 8)
        continue;
      const member_exprt f{
        dereference_exprt{p}, component.get_name(), component.type()};
      if(fields.count(f) != 0)
        continue;
      ++others;
      const history_exprt entry{f, ID_loop_entry};
      candidates.push_back(binary_relation_exprt{f, ID_ge, entry});
      candidates.push_back(binary_relation_exprt{f, ID_le, entry});
    }
  }
  // (a progress counter of the thread, against a variable that the loop
  // assigns: their difference never grows, or never shrinks, such as a
  // count of the increments under a condition and the loop's index)
  for(const auto &c : integers)
  {
    if(!has_prefix(id2string(c.identifier()), own_counters))
      continue;
    for(const auto &v : integers)
    {
      if(
        v.identifier() == c.identifier() ||
        assigned.count(v.identifier()) == 0 ||
        has_prefix(id2string(v.identifier()), progress_counter_prefix))
      {
        continue;
      }
      const signedbv_typet wide{
        std::max(
          to_bitvector_type(c.type()).get_width(),
          to_bitvector_type(v.type()).get_width()) +
        2};
      auto difference = [&wide](const exprt &a, const exprt &b) {
        return minus_exprt{typecast_exprt{a, wide}, typecast_exprt{b, wide}};
      };
      const exprt now = difference(c, v);
      const exprt entry = difference(
        history_exprt{c, ID_loop_entry}, history_exprt{v, ID_loop_entry});
      candidates.push_back(binary_relation_exprt{now, ID_le, entry});
      candidates.push_back(binary_relation_exprt{now, ID_ge, entry});
    }
  }
  for(std::size_t i = 0; i < pointers.size(); ++i)
  {
    const symbol_exprt &p = pointers[i];
    const pointer_offset_exprt offset{p, signed_size_type()};
    const object_size_exprt size{p, size_type()};
    candidates.push_back(
      binary_relation_exprt{offset, ID_ge, from_integer(0, offset.type())});
    candidates.push_back(compare(offset, ID_le, size));
    candidates.push_back(compare(offset, ID_lt, size));
    if(assigned.count(p.identifier()) != 0)
    {
      const history_exprt entry{p, ID_loop_entry};
      candidates.push_back(same_object(p, entry));
      candidates.push_back(binary_relation_exprt{
        offset, ID_ge, pointer_offset_exprt{entry, signed_size_type()}});
    }
    for(std::size_t j = i + 1; j < pointers.size(); ++j)
    {
      const symbol_exprt &q = pointers[j];
      candidates.push_back(same_object(p, q));
      const pointer_offset_exprt other{q, signed_size_type()};
      for(const irep_idt &relation : orders)
        candidates.push_back(binary_relation_exprt{offset, relation, other});
    }
  }
  if(candidates.empty())
  {
    // The loop gets the invariant true, as when Houdini drops all its
    // candidates: DFCC replaces it by its step, with the write set it
    // infers, rather than leaving it to the unwinding.
    const bool has_invariant =
      latch->condition().find(ID_C_spec_loop_invariant).is_not_nil();
    if(!has_invariant)
    {
      exprt invariant{irep_idt{}};
      invariant.add_to_operands(true_exprt{});
      latch->condition_nonconst().add(ID_C_spec_loop_invariant).swap(invariant);
    }
    return;
  }

  exprt invariant{irep_idt{}};
  const std::string loop_name =
    id2string(function_id) + "." + std::to_string(loop_number);
  for(const auto &candidate : candidates)
  {
    const std::string text =
      loop_name + ": " + from_expr(ns, function_id, candidate);
    const irep_idt id =
      candidate_prefix + std::to_string(std::hash<std::string>{}(text));
    if(!goto_model.symbol_table.has_symbol(id))
    {
      symbolt symbol{id, bool_typet{}, ID_C};
      symbol.base_name = id;
      symbol.pretty_name = text;
      symbol.is_static_lifetime = true;
      symbol.is_lvalue = true;
      symbol.value = exprt{ID_nondet};
      goto_model.symbol_table.add(symbol);
    }
    invariant.add_to_operands(
      or_exprt{not_exprt{symbol_exprt{id, bool_typet{}}}, candidate});
  }
  total += candidates.size();
  // (after the clauses that the loop has, such as the lock invariants of
  // --thread-modular-infer)
  exprt &existing = static_cast<exprt &>(
    latch->condition_nonconst().add(ID_C_spec_loop_invariant));
  if(existing.is_nil())
    existing.swap(invariant);
  else
  {
    for(auto &clause : invariant.operands())
      existing.add_to_operands(std::move(clause));
  }
}

void loop_candidatest::operator()()
{
  for(auto &f : goto_model.goto_functions.function_map)
  {
    if(!f.second.body_available() || !is_program_function(goto_model, f.first))
      continue;
    goto_programt &body = f.second.body;
    std::size_t loop_number = 0;
    for(auto it = body.instructions.begin(); it != body.instructions.end();
        ++it)
    {
      if(!it->is_backwards_goto())
        continue;
      ++loop_number;
      // (not for the loops that the program gives invariants; those of
      // the thread-modular pass, which are guarded candidates, it extends)
      const exprt &invariant = static_cast<const exprt &>(
        it->condition().find(ID_C_spec_loop_invariant));
      bool generated = invariant.is_not_nil();
      for(const auto &clause : invariant.operands())
      {
        // (!on || c, with on a candidate's variable)
        generated =
          generated && clause.id() == ID_or && clause.operands().size() == 2 &&
          clause.operands()[0].id() == ID_not &&
          to_not_expr(clause.operands()[0]).op().id() == ID_symbol &&
          has_prefix(
            id2string(to_symbol_expr(to_not_expr(clause.operands()[0]).op())
                        .identifier()),
            CPROVER_PREFIX "candidate$");
      }
      if(invariant.is_not_nil() && !generated)
        continue;
      add(f.first, body, it->get_target(), it, loop_number);
    }
  }
  log.status() << "Loop invariant candidates: " << total << messaget::eom;
}

/// The candidate's text of \p conjunct (`!on || c`), or empty.
std::string candidate_of(const namespacet &ns, const exprt &conjunct)
{
  if(conjunct.id() != ID_or || conjunct.operands().size() != 2)
    return {};
  const exprt &guard = conjunct.operands()[0];
  if(guard.id() != ID_not || to_not_expr(guard).op().id() != ID_symbol)
    return {};
  const irep_idt &id = to_symbol_expr(to_not_expr(guard).op()).identifier();
  // (H1's, or of other passes, such as --thread-modular-infer's clauses)
  if(!has_prefix(id2string(id), CPROVER_PREFIX "candidate$"))
    return {};
  return id2string(ns.lookup(id).pretty_name);
}
} // namespace

void add_loop_invariant_candidates(
  goto_modelt &goto_model,
  message_handlert &message_handler)
{
  loop_candidatest{goto_model, message_handler}();
}

void label_loop_invariant_candidates(goto_modelt &goto_model)
{
  const namespacet ns{goto_model.symbol_table};
  for(auto &f : goto_model.goto_functions.function_map)
  {
    goto_programt &body = f.second.body;
    for(auto it = body.instructions.begin(); it != body.instructions.end();
        ++it)
    {
      if(!it->is_assert())
        continue;
      const irep_idt property_class =
        it->source_location().get_property_class();
      if(
        property_class != "loop_invariant_base" &&
        property_class != "loop_invariant_step")
      {
        continue;
      }
      exprt::operandst conjuncts;
      if(
        property_class == "loop_invariant_base" &&
        it->condition().id() == ID_symbol)
      {
        // assert(init) of `init := invariant` on entry: the candidates'
        // values there, in variables of their own (of the definition that
        // comes last before the assertion: the loop's instrumentation is
        // there twice where an enclosing loop's contract copies its body)
        const irep_idt init = to_symbol_expr(it->condition()).identifier();
        for(auto def = it; def != body.instructions.begin();)
        {
          --def;
          if(
            !def->is_assign() || def->assign_lhs().id() != ID_symbol ||
            to_symbol_expr(def->assign_lhs()).identifier() != init)
          {
            continue;
          }
          const exprt value = def->assign_rhs();
          exprt::operandst parts;
          if(value.id() == ID_and)
            parts = value.operands();
          else
            parts.push_back(value);
          goto_programt saves;
          for(const auto &part : parts)
          {
            if(candidate_of(ns, part).empty())
              continue;
            symbolt saved{
              id2string(init) + "$candidate" + std::to_string(conjuncts.size()),
              bool_typet{},
              ID_C};
            saved.base_name = saved.name;
            saved.is_static_lifetime = true;
            saved.is_lvalue = true;
            goto_model.symbol_table.insert(saved);
            saves.add(goto_programt::make_assignment(
              saved.symbol_expr(), part, def->source_location()));
            // (asserted as the candidate's conjunct)
            conjuncts.push_back(
              or_exprt{part.operands()[0], saved.symbol_expr()});
          }
          body.insert_before_swap(def, saves);
          break;
        }
        if(conjuncts.empty())
          continue;
      }
      else if(it->condition().id() == ID_and)
        conjuncts = it->condition().operands();
      else
        conjuncts.push_back(it->condition());
      exprt::operandst others;
      goto_programt split;
      for(const auto &conjunct : conjuncts)
      {
        const std::string text = candidate_of(ns, conjunct);
        if(text.empty())
        {
          others.push_back(conjunct);
          continue;
        }
        source_locationt location = it->source_location();
        location.set_property_class("candidate");
        location.set_comment(property_prefix + text);
        split.add(goto_programt::make_assertion(conjunct, location));
      }
      if(split.instructions.empty())
        continue;
      // (the base case's assertion of all of the invariant stays)
      if(property_class == "loop_invariant_step")
        it->condition_nonconst() = conjunction(others);
      const std::size_t n = split.instructions.size();
      body.insert_before_swap(it, split);
      std::advance(it, n);
    }
    body.update();
  }
}
