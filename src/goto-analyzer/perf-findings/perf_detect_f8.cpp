/*******************************************************************\

Module: Performance findings: F8 invalidated text caches

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings: F8, an invalidated text cache. Text-merging code
/// appends to the last text node in place, with geometric growth, while a
/// cache in a context object says that the node's buffer is its own
/// (libxml2's `ctxt->nodemem` and `ctxt->nodelen` in `xmlSAX2Text`,
/// libxslt's `ctxt->lasttext` in `xsltAddTextString`); otherwise it
/// appends by copying the whole text (`xmlTextConcat`,
/// `xmlNodeAddContent`) and re-establishes the cache. The appends with a
/// cache are summary facts (function_summaryt::cached_appends). Code that
/// invalidates such a cache between two appends to the same text makes
/// each append after it copy the text: a loop that alternates them costs
/// O(n^2). Two shapes of invalidation are reported, in the function that
/// invalidates (where the fixes go):
/// - an assignment of the value for which the append copies
///   (`ctxt->nodemem = 0` in libxml2's `xmlParseReference` before 2.13);
/// - a temporary redirection of a pointer member of the cache's object to
///   another output (`ctxt->insert = fake; ...; ctxt->insert = old;` in
///   libxslt's `xsltEvalTemplateString` and `xsltEvalVariable`) that
///   restores the member but not the cache, which the appends into the
///   temporary output overwrite.
/// No loop is needed in the function: the cost arises in its callers.

#include <util/arith_tools.h>
#include <util/expr_util.h>
#include <util/find_symbols.h>
#include <util/pointer_expr.h>
#include <util/std_expr.h>

#include "perf_detector.h"
#include "perf_util.h"

/// \return the integer value of \p expr if it is a constant (a null
///   pointer is 0)
static std::optional<mp_integer> constant_of(const exprt &expr)
{
  const exprt &e = skip_typecast(expr);
  if(e.id() != ID_constant)
    return {};
  if(e.type().id() == ID_pointer)
  {
    if(to_constant_expr(e).is_null_pointer())
      return mp_integer{0};
    return {};
  }
  mp_integer value;
  if(to_integer(to_constant_expr(e), value))
    return {};
  return value;
}

/// \return the tag of the struct type that the members of \p path select
///   last (the type of the node whose member the path ends at)
static irep_idt node_tag(const perf_patht &path)
{
  irep_idt tag;
  for(const auto &step : path.steps)
  {
    if(!step.field.tag.empty())
      tag = step.field.tag;
  }
  return tag;
}

/// \return the members of the cache of \p fact as text, e.g. `lasttext`
static std::string cache_text(const perf_cached_appendt &fact)
{
  std::string result;
  for(const auto &field : fact.cache)
  {
    if(!result.empty())
      result += ", ";
    result += "`" + id2string(field.member) + "`";
  }
  return result;
}

perf_findingt perf_detectort::f8_record(goto_programt::const_targett site) const
{
  perf_findingt record;
  record.finding_class = "F8";
  record.function = context.function_id;
  record.loop_location =
    context.goto_function.body.instructions.front().source_location();
  record.site_location = site->source_location();
  record.evidence = perf_evidencet::ASSUMED;
  return record;
}

void perf_detectort::detect_f8()
{
  if(cached_appends == nullptr || cached_appends->empty())
    return;
  forall_goto_program_instructions(t, context.goto_function.body)
  {
    if(!t->is_assign() || t->assign_lhs().id() != ID_member)
      continue;
    detect_f8_invalidation(t);
    detect_f8_redirect(t);
  }
}

void perf_detectort::detect_f8_invalidation(
  goto_programt::const_targett assignment)
{
  const exprt &lhs = assignment->assign_lhs();
  const auto field = perf_member_field(lhs, context.ns);
  const auto value = constant_of(assignment->assign_rhs());
  if(!field.has_value() || !value.has_value())
    return;
  const function_summaryt *own = context.body_summary(context.function_id);
  for(const auto &fact : *cached_appends)
  {
    if(
      !fact.invalid.has_value() || *fact.invalid != *value ||
      !(fact.invalid_field == *field) || fact.function == context.function_id)
    {
      continue;
    }
    // A function that appends with the same cache keeps it itself; one that
    // writes a member of the target's path moves the target (a new
    // element), after which the old text is not appended to.
    bool skip = false;
    if(own != nullptr)
    {
      for(const auto &other : own->cached_appends)
        skip |= other.cache.count(*field) != 0;
      for(const auto &step : fact.target.steps)
      {
        skip |= !step.field.member.empty() &&
                step.field.tag != node_tag(fact.target) &&
                own->own_written_fields.count(step.field) != 0;
      }
    }
    if(skip)
      continue;
    perf_findingt record = f8_record(assignment);
    record.callee = fact.function;
    record.operation = context.to_string(lhs) + " = " +
                       context.to_string(assignment->assign_rhs());
    record.size_expression =
      "the assignment disables the in-place append of `" +
      id2string(fact.function) + "`: the next append to the text (`" +
      fact.target.to_string() + "` there) copies it (" + fact.slow +
      "); n appends with this code between them copy O(n^2) characters";
    record.fix =
      "keep the cache valid (update it to the text's new "
      "length), or append through the cached path";
    record.notes.push_back(
      "`" + id2string(fact.function) + "` appends in place only while " +
      cache_text(fact) + " is valid, and copies the whole text when `" +
      id2string(fact.invalid_field.member) + "` is " + integer2string(*value) +
      " (from its summary)");
    record.notes.push_back(
      "assumes that the text stays the last one between the assignment and "
      "the next append (a caller alternates appends and this code)");
    findings.push_back(record);
    return;
  }
}

/// \return true if \p expr mentions \p what (structurally)
static bool mentions(const exprt &expr, const exprt &what)
{
  if(expr == what)
    return true;
  for(const auto &op : expr.operands())
  {
    if(mentions(op, what))
      return true;
  }
  return false;
}

/// Add to \p calls the calls whose results local \p identifier holds, also
/// through local copies (goto-cc's `return_value_f = f(); x =
/// return_value_f;`).
/// \return false if \p identifier is also assigned anything else
static bool call_definitions(
  const function_contextt &context,
  const irep_idt &identifier,
  std::vector<goto_programt::const_targett> &calls,
  std::size_t depth = 0)
{
  if(context.is_global(identifier) || depth > 3)
    return false;
  const auto definitions = context.definitions.find(identifier);
  if(definitions == context.definitions.end() || definitions->second.empty())
    return false;
  for(const auto &d : definitions->second)
  {
    if(d->is_function_call())
    {
      calls.push_back(d);
      continue;
    }
    const exprt &rhs = skip_typecast(d->assign_rhs());
    // An initialisation to NULL.
    if(constant_of(rhs) == mp_integer{0})
      continue;
    if(
      rhs.id() != ID_symbol ||
      !call_definitions(
        context, to_symbol_expr(rhs).identifier(), calls, depth + 1))
    {
      return false;
    }
  }
  return true;
}

void perf_detectort::detect_f8_redirect(goto_programt::const_targett assignment)
{
  const exprt &lhs = assignment->assign_lhs();
  if(lhs.type().id() != ID_pointer)
    return;
  const typet &pointee = to_pointer_type(lhs.type()).base_type();
  if(pointee.id() != ID_struct_tag)
    return;
  const irep_idt &pointee_tag = to_struct_tag_type(pointee).get_identifier();
  const auto member = perf_member_field(lhs, context.ns);
  if(!member.has_value())
    return;

  // The value: a local assigned only the result of calls that are not
  // passed the old value (a temporary output, not a child of the old one).
  const exprt &rhs = assignment->assign_rhs();
  const exprt &value = skip_typecast(rhs);
  if(value.id() != ID_symbol)
    return;
  const irep_idt &identifier = to_symbol_expr(value).identifier();
  std::vector<goto_programt::const_targett> producers;
  if(!call_definitions(context, identifier, producers) || producers.empty())
    return;
  for(const auto &d : producers)
  {
    for(const auto &argument : d->call_arguments())
    {
      if(mentions(argument, lhs))
        return;
    }
  }

  // The restore: `lhs = old` after the assignment, with `old = lhs` before
  // it; calls between them.
  std::optional<goto_programt::const_targett> restore;
  std::optional<goto_programt::const_targett> first_call;
  irep_idt saved;
  for(auto t = std::next(assignment);
      t != context.goto_function.body.instructions.end();
      ++t)
  {
    if(t->is_function_call() && !first_call.has_value())
      first_call = t;
    if(!t->is_assign() || t->assign_lhs() != lhs)
      continue;
    const exprt &r = skip_typecast(t->assign_rhs());
    if(r.id() != ID_symbol || context.is_global(to_symbol_expr(r).identifier()))
      continue;
    // The saved copy: one definition other than an initialisation to NULL.
    std::optional<goto_programt::const_targett> definition;
    std::size_t loads = 0;
    const auto definitions =
      context.definitions.find(to_symbol_expr(r).identifier());
    if(definitions == context.definitions.end())
      continue;
    for(const auto &s : definitions->second)
    {
      if(s->is_assign() && constant_of(s->assign_rhs()) == mp_integer{0})
        continue;
      ++loads;
      definition = s;
    }
    if(
      loads == 1 && (*definition)->is_assign() &&
      !context.is_dirty(to_symbol_expr(r).identifier()) &&
      skip_typecast((*definition)->assign_rhs()) == lhs &&
      (*definition)->location_number < assignment->location_number)
    {
      restore = t;
      saved = to_symbol_expr(r).identifier();
      break;
    }
  }
  if(
    !restore.has_value() || !first_call.has_value() ||
    (*first_call)->location_number > (*restore)->location_number)
  {
    return;
  }
  // A value linked to the old output (passed with the saved copy) is a
  // child of it.
  for(const auto &d : producers)
  {
    for(const auto &argument : d->call_arguments())
    {
      if(has_symbol_expr(argument, saved, false))
        return;
    }
  }
  forall_goto_program_instructions(t, context.goto_function.body)
  {
    if(!t->is_function_call())
      continue;
    bool with_value = false, with_old = false;
    for(const auto &argument : t->call_arguments())
    {
      with_value |= has_symbol_expr(argument, identifier, false);
      with_old |=
        has_symbol_expr(argument, saved, false) || mentions(argument, lhs);
    }
    if(with_value && with_old)
      return;
  }

  const function_summaryt *own = context.body_summary(context.function_id);
  for(const auto &fact : *cached_appends)
  {
    if(fact.function == context.function_id)
      continue;
    // The cache is a member of the redirected member's object, and the
    // append's text is in a node of the member's type.
    bool same_object = false;
    for(const auto &field : fact.cache)
      same_object |= field.tag == member->tag;
    if(!same_object || node_tag(fact.target) != pointee_tag)
      continue;
    // The function restores the cache itself.
    bool restores = false;
    if(own != nullptr)
    {
      for(const auto &field : fact.cache)
        restores |= own->own_written_fields.count(field) != 0;
    }
    if(restores)
      return;
    perf_findingt record = f8_record(assignment);
    record.callee = fact.function;
    record.operation = context.to_string(lhs) + " = " + context.to_string(rhs);
    record.size_expression =
      "appends into the temporary output overwrite the cache " +
      cache_text(fact) + " of `" + id2string(fact.function) +
      "`, which this function does not restore: after it returns, the next "
      "append to the caller's text copies it (" +
      fact.slow +
      "); n appends with a call of this function between them "
      "copy O(n^2) characters";
    record.fix = "save and restore " + cache_text(fact) + " with `" +
                 context.to_string(lhs) + "`";
    record.notes.push_back(
      "`" + context.to_string(lhs) + "` is restored" + perf_line_of(**restore) +
      ", " + cache_text(fact) + " is not");
    record.notes.push_back(
      "assumes that the calls between (`" +
      id2string(perf_callee_name((*first_call)->call_function())) + "`" +
      perf_line_of(**first_call) + ") append text through `" +
      context.to_string(lhs) + "`");
    findings.push_back(record);
    return;
  }
}
