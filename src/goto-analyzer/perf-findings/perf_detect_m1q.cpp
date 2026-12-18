/*******************************************************************\

Module: Performance findings: M1q quadratic retained copies

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings: M1q, quadratic retained copies: each iteration of a
/// loop makes a copy (or an allocation) whose size grows with the
/// iterations, and keeps it past the iteration (stores it per item), so
/// that the copies take O(n^2) bytes where one shared copy and a length or
/// a link per item take O(n): building each prefix of a path, a snapshot of
/// a growing buffer per item, a list whose nodes each keep the full path of
/// their suffix (see doc/perf-analysis/design/memory-efficiency.md,
/// section 4.5). The growth uses F7's facts (perf_detect_f7.cpp): sizes
/// that calls in the loop increase, from their summaries.

#include <util/arith_tools.h>
#include <util/expr_util.h>
#include <util/find_symbols.h>
#include <util/json.h>
#include <util/pointer_expr.h>
#include <util/replace_symbol.h>
#include <util/std_code.h>
#include <util/std_expr.h>
#include <util/symbol.h>

#include "perf_detector.h"
#include "perf_findings.h"
#include "perf_library.h"
#include "perf_util.h"

#include <algorithm>
#include <cctype>
#include <functional>

namespace
{
/// A function that returns a fresh block: a copy of the contents of some of
/// its arguments, or a block whose size some of its arguments give.
struct m1q_copiert
{
  /// The arguments whose contents (strings, arrays) the block copies.
  std::vector<std::size_t> sources;
  /// The arguments that the size of the block grows with.
  std::vector<std::size_t> sizes;
  /// All arguments from this one on are sources (formatters,
  /// concatenations).
  std::optional<std::size_t> variadic;
  /// The block is returned through this pointer argument (asprintf).
  std::optional<std::size_t> result;
};

m1q_copiert duplicate(std::size_t source)
{
  m1q_copiert c;
  c.sources = {source};
  return c;
}

m1q_copiert bounded(std::size_t source, std::size_t size)
{
  m1q_copiert c;
  c.sources = {source};
  c.sizes = {size};
  return c;
}

m1q_copiert allocation(std::vector<std::size_t> sizes)
{
  m1q_copiert c;
  c.sizes = std::move(sizes);
  return c;
}

m1q_copiert formatted(std::size_t from)
{
  m1q_copiert c;
  c.variadic = from;
  return c;
}

/// \return the C library functions that return fresh blocks
const std::map<std::string, m1q_copiert> &m1q_copiers()
{
  static const std::map<std::string, m1q_copiert> table{
    // duplicates of a string
    {"strdup", duplicate(0)},
    {"__strdup", duplicate(0)},
    {"wcsdup", duplicate(0)},
    {"xstrdup", duplicate(0)},
    {"g_strdup", duplicate(0)},
    {"estrdup", duplicate(0)},
    {"CRYPTO_strdup", duplicate(0)},
    {"apr_pstrdup", duplicate(1)},
    {"talloc_strdup", duplicate(1)},
    // bounded duplicates
    {"strndup", bounded(0, 1)},
    {"__strndup", bounded(0, 1)},
    {"xstrndup", bounded(0, 1)},
    {"g_strndup", bounded(0, 1)},
    {"xmemdup", bounded(0, 1)},
    {"ximemdup", bounded(0, 1)},
    {"ximemdup0", bounded(0, 1)},
    {"memdup", bounded(0, 1)},
    {"g_memdup", bounded(0, 1)},
    {"g_memdup2", bounded(0, 1)},
    {"CRYPTO_strndup", bounded(0, 1)},
    {"CRYPTO_memdup", bounded(0, 1)},
    {"apr_pstrndup", bounded(1, 2)},
    {"apr_pstrmemdup", bounded(1, 2)},
    {"apr_pmemdup", bounded(1, 2)},
    {"talloc_strndup", bounded(1, 2)},
    {"_talloc_memdup", bounded(1, 2)},
    // formatters and concatenations that return a new string
    {"xasprintf", formatted(1)},
    {"g_strdup_printf", formatted(1)},
    {"g_strconcat", formatted(0)},
    {"g_strjoin", formatted(0)},
    {"g_build_filename", formatted(0)},
    {"g_build_path", formatted(0)},
    {"concat", formatted(0)},
    {"apr_pstrcat", formatted(1)},
    {"apr_psprintf", formatted(2)},
    {"talloc_asprintf", formatted(2)},
    {"xmlStrncatNew", formatted(0)},
    // allocations whose contents are written afterwards
    {"malloc", allocation({0})},
    {"calloc", allocation({0, 1})},
    {"xmalloc", allocation({0})},
    {"xzalloc", allocation({0})},
    {"xcalloc", allocation({0, 1})},
    {"xnmalloc", allocation({0, 1})},
    {"xinmalloc", allocation({0, 1})},
    {"ximalloc", allocation({0})},
    {"xcharalloc", allocation({0})},
    {"g_malloc", allocation({0})},
    {"g_malloc0", allocation({0})},
    {"g_try_malloc", allocation({0})},
    {"g_malloc_n", allocation({0, 1})},
    {"g_malloc0_n", allocation({0, 1})},
    {"emalloc", allocation({0})},
    {"ecalloc", allocation({0, 1})},
    {"CRYPTO_malloc", allocation({0})},
    {"CRYPTO_zalloc", allocation({0})},
    {"sqlite3_malloc", allocation({0})},
    {"sqlite3_malloc64", allocation({0})},
    {"apr_palloc", allocation({1})},
    {"apr_pcalloc", allocation({1})},
    {"_talloc_array", allocation({1, 2})},
  };
  return table;
}

/// \return true if \p text starts with \p prefix
bool starts_with(const std::string &text, const std::string &prefix)
{
  return text.compare(0, prefix.size(), prefix) == 0;
}

/// \return the copier \p name is: a function of the C library tables, or a
///   JVM method that returns a new string or array (a StringBuilder's
///   toString, String.substring and concat, Arrays.copyOf)
std::optional<m1q_copiert> m1q_copier(const irep_idt &name)
{
  std::string n = id2string(name);
  static const std::string alias = "__internal_alias";
  if(
    n.size() > alias.size() &&
    n.compare(n.size() - alias.size(), alias.size(), alias) == 0)
  {
    n.resize(n.size() - alias.size());
  }
  if(starts_with(n, "rpl_"))
    n = n.substr(4);
  if(starts_with(n, "perf_jvm::StringBuilder.toString:"))
    return duplicate(0);
  if(starts_with(n, "java::java.lang.String.substring:(II)"))
  {
    m1q_copiert c = bounded(0, 1);
    c.sizes.push_back(2);
    return c;
  }
  if(starts_with(n, "java::java.lang.String.substring:(I)"))
    return bounded(0, 1);
  if(starts_with(n, "java::java.lang.String.concat:"))
  {
    m1q_copiert c = duplicate(0);
    c.sources.push_back(1);
    return c;
  }
  if(starts_with(n, "java::java.util.Arrays.copyOf:"))
    return bounded(0, 1);
  if(starts_with(n, "java::java.util.Arrays.copyOfRange:"))
  {
    m1q_copiert c = bounded(0, 1);
    c.sizes.push_back(2);
    return c;
  }
  if(n.find("makeConcatWithConstants") != std::string::npos)
    return formatted(0);
  if(n == "asprintf" || n == "__asprintf")
  {
    m1q_copiert c = formatted(2);
    c.result = 0;
    return c;
  }
  const auto entry = m1q_copiers().find(n);
  if(entry == m1q_copiers().end())
    return {};
  return entry->second;
}

/// \return the arguments of a call of \p c that the size of the copy grows
///   with: the size arguments if it has any (a bounded copy such as
///   strndup copies at most that many bytes of its source), else the
///   sources
std::vector<std::size_t>
size_arguments(const m1q_copiert &c, std::size_t arguments)
{
  if(!c.sizes.empty())
    return c.sizes;
  std::vector<std::size_t> result = c.sources;
  if(c.variadic.has_value())
  {
    for(std::size_t i = *c.variadic; i < arguments; ++i)
      result.push_back(i);
  }
  return result;
}

/// \return true if \p name releases memory or an object: free and its
///   relatives, and by name functions that free, destroy or unreference
bool m1q_releases(const irep_idt &name)
{
  const std::string &n = id2string(name);
  if(starts_with(n, "java::") || starts_with(n, "perf_jvm::"))
    return false;
  for(const char *word :
      {"free", "destroy", "unref", "delete", "dispose", "release", "Free"})
  {
    if(n.find(word) != std::string::npos)
      return true;
  }
  return false;
}

/// \return true if \p name inserts its other arguments into the container
///   its first argument (or for tsearch, its second) holds
bool m1q_inserts(const irep_idt &name)
{
  static const std::set<std::string> names{
    "g_hash_table_insert",
    "g_hash_table_replace",
    "g_hash_table_add",
    "g_tree_insert",
    "g_tree_replace",
    "g_ptr_array_add",
    "g_ptr_array_insert",
    "g_array_append_vals",
    "g_array_prepend_vals",
    "g_array_insert_vals",
    "g_queue_push_head",
    "g_queue_push_tail",
    "g_queue_push_nth",
    "g_queue_insert_sorted",
    "g_list_append",
    "g_list_prepend",
    "g_list_insert",
    "g_list_insert_sorted",
    "g_list_insert_before",
    "g_slist_append",
    "g_slist_prepend",
    "g_slist_insert",
    "g_slist_insert_sorted",
    "g_sequence_append",
    "g_sequence_prepend",
    "g_sequence_insert_sorted",
    "apr_hash_set",
    "apr_table_setn",
    "apr_table_addn",
    "tsearch",
    "hsearch"};
  return names.count(id2string(name)) != 0;
}

/// \return true if \p name is a JVM constructor
bool jvm_constructor(const irep_idt &name)
{
  const std::string &n = id2string(name);
  return starts_with(n, "java::") && n.find(".<init>:") != std::string::npos;
}

/// \return true if \p name returns the length of the string its first
///   argument points to
bool string_length(const irep_idt &name)
{
  static const std::set<std::string> names{
    "strlen", "__builtin_strlen", "strnlen", "wcslen", "g_utf8_strlen"};
  return names.count(id2string(name)) != 0;
}

/// \return true if \p expr is an allocation side effect (C++ and JVM new)
bool allocate_side_effect(const exprt &expr)
{
  const exprt &e = skip_typecast(expr);
  return e.id() == ID_side_effect &&
         (to_side_effect_expr(e).get_statement() == ID_allocate ||
          to_side_effect_expr(e).get_statement() == ID_cpp_new ||
          to_side_effect_expr(e).get_statement() == ID_java_new);
}

/// \return the symbol that \p expr is, after typecasts, if any
std::optional<irep_idt> symbol_of(const exprt &expr)
{
  const exprt &e = skip_typecast(expr);
  if(e.id() != ID_symbol)
    return {};
  return to_symbol_expr(e).get_identifier();
}

/// \return the variable at the root of the lvalue or pointer \p expr
///   (`a` for `a[i]`, `p` for `p->next->name`), if any
std::optional<irep_idt> root_symbol(const exprt &expr)
{
  const exprt *e = &skip_typecast(expr);
  while(true)
  {
    if(e->id() == ID_symbol)
      return to_symbol_expr(*e).get_identifier();
    if(e->id() == ID_member)
      e = &skip_typecast(to_member_expr(*e).compound());
    else if(e->id() == ID_index)
      e = &skip_typecast(to_index_expr(*e).array());
    else if(e->id() == ID_dereference)
      e = &skip_typecast(to_dereference_expr(*e).pointer());
    else if(e->id() == ID_address_of)
      e = &skip_typecast(to_address_of_expr(*e).object());
    else if(e->id() == ID_plus && e->operands().size() == 2)
    {
      const exprt &a = skip_typecast(e->operands()[0]);
      e = a.type().id() == ID_pointer ? &a : &skip_typecast(e->operands()[1]);
    }
    else
      return {};
  }
}

/// \return true if \p a and \p b point to the start of the same buffer:
///   equal after typecasts, or the same array (`buf` and `&buf[0]`)
bool same_buffer(const exprt &a, const exprt &b)
{
  auto start = [](const exprt &x) -> exprt
  {
    const exprt &e = skip_typecast(x);
    if(e.id() == ID_address_of)
    {
      const exprt &o = to_address_of_expr(e).object();
      if(o.id() == ID_index && to_index_expr(o).index().is_zero())
        return skip_typecast(to_index_expr(o).array());
    }
    return e;
  };
  return start(a) == start(b);
}

/// The instructions of a function that assign each symbol as a whole
/// (assignments and call results).
using definitionst =
  std::map<irep_idt, std::vector<goto_programt::const_targett>>;

definitionst definitions_of(const goto_programt &body)
{
  definitionst result;
  forall_goto_program_instructions(t, body)
  {
    if(t->is_assign())
    {
      if(const auto s = symbol_of(t->assign_lhs()))
        result[*s].push_back(t);
    }
    else if(t->is_function_call())
    {
      if(const auto s = symbol_of(t->call_lhs()))
        result[*s].push_back(t);
    }
  }
  return result;
}

/// The view of a function body that m1q_wrapper resolves expressions in:
/// its parameters and definitions.
struct callee_viewt
{
  const goto_programt &body;
  std::set<irep_idt> parameters;
  definitionst definitions;
};

/// \return \p expr with the locals of \p view that have a single
///   assignment (not a call) replaced by their values, up to \p depth
exprt substitute_locals(
  const exprt &expr,
  const callee_viewt &view,
  std::size_t depth)
{
  if(depth > 6)
    return expr;
  if(expr.id() == ID_symbol)
  {
    const irep_idt &id = to_symbol_expr(expr).get_identifier();
    if(view.parameters.count(id) != 0)
      return expr;
    const auto d = view.definitions.find(id);
    if(
      d != view.definitions.end() && d->second.size() == 1 &&
      d->second.front()->is_assign() &&
      !allocate_side_effect(d->second.front()->assign_rhs()))
    {
      return substitute_locals(
        d->second.front()->assign_rhs(), view, depth + 1);
    }
    return expr;
  }
  exprt result = expr;
  for(auto &op : result.operands())
    op = substitute_locals(op, view, depth + 1);
  return result;
}

/// \return true if all symbols of \p expr are parameters of \p view (or
///   globals, which are not in its definitions)
bool parameters_only(const exprt &expr, const callee_viewt &view)
{
  for(const auto &id : find_symbol_identifiers(expr))
  {
    if(view.parameters.count(id) == 0 && view.definitions.count(id) != 0)
      return false;
  }
  return true;
}
} // namespace

std::optional<std::vector<exprt>>
perf_detectort::m1q_wrapper(const irep_idt &function, std::size_t depth) const
{
  if(depth == 0)
  {
    const auto cached = m1q_wrappers.find(function);
    if(cached != m1q_wrappers.end())
      return cached->second;
    // (a recursive wrapper is not a copier)
    m1q_wrappers.emplace(function, std::nullopt);
  }
  if(depth > 2)
    return {};
  const auto f = goto_model.goto_functions.function_map.find(function);
  if(f == goto_model.goto_functions.function_map.end())
    return {};
  const goto_functiont &goto_function = f->second;
  if(
    !goto_function.body_available() ||
    goto_function.body.instructions.size() > 2000)
  {
    return {};
  }
  callee_viewt view{
    goto_function.body,
    {goto_function.parameter_identifiers.begin(),
     goto_function.parameter_identifiers.end()},
    definitions_of(goto_function.body)};

  // The leaves of an expression of the callee that a copy depends on:
  // expressions rooted at its parameters.
  std::function<void(const exprt &, std::vector<exprt> &, std::size_t)> leaves;
  // The arguments of the calls that take the object of the fresh local `o`
  // (or a copy of it) first: what is written into it (`memcpy(o, s, n)`,
  // `sb.append(s)`, `new StringBuilder(n)`).
  auto contents =
    [&](const irep_idt &o, std::vector<exprt> &result, std::size_t d)
  {
    std::set<irep_idt> aliases{o};
    for(bool changed = true; changed;)
    {
      changed = false;
      for(const auto &entry : view.definitions)
      {
        for(const auto &t : entry.second)
        {
          const auto from = t->is_assign() ? symbol_of(t->assign_rhs())
                                           : std::optional<irep_idt>{};
          if(
            from.has_value() && aliases.count(*from) != 0 &&
            aliases.insert(entry.first).second)
          {
            changed = true;
          }
        }
      }
    }
    forall_goto_program_instructions(t, view.body)
    {
      if(!t->is_function_call() || t->call_arguments().empty())
        continue;
      const auto first = symbol_of(t->call_arguments().front());
      if(!first.has_value() || aliases.count(*first) == 0)
        continue;
      if(m1q_releases(perf_callee_name(t->call_function())))
        continue;
      for(std::size_t i = 1; i < t->call_arguments().size(); ++i)
        leaves(t->call_arguments()[i], result, d + 1);
    }
  };
  leaves = [&](const exprt &expr, std::vector<exprt> &result, std::size_t d)
  {
    if(d > 8)
      return;
    const exprt &e = skip_typecast(expr);
    if(e.is_constant())
      return;
    if(e.id() == ID_symbol)
    {
      const irep_idt &id = to_symbol_expr(e).get_identifier();
      if(view.parameters.count(id) != 0)
      {
        result.push_back(e);
        return;
      }
      const auto defs = view.definitions.find(id);
      if(defs == view.definitions.end() || defs->second.size() > 4)
        return;
      for(const auto &t : defs->second)
      {
        if(t->is_assign())
        {
          if(allocate_side_effect(t->assign_rhs()))
            contents(id, result, d);
          else
            leaves(t->assign_rhs(), result, d + 1);
          continue;
        }
        const irep_idt callee = perf_callee_name(t->call_function());
        const auto &arguments = t->call_arguments();
        if(string_length(callee) && !arguments.empty())
          leaves(arguments.front(), result, d + 1);
        else if(const auto c = m1q_copier(callee))
        {
          for(const auto i : size_arguments(*c, arguments.size()))
          {
            if(i < arguments.size())
              leaves(arguments[i], result, d + 1);
          }
        }
      }
      return;
    }
    if(e.id() == ID_member || e.id() == ID_dereference)
    {
      // `tail->_asString`, `((perf$collection *)s)->size`: the member read,
      // if it is rooted at a parameter once the locals are substituted
      const exprt substituted = substitute_locals(e, view, 0);
      if(parameters_only(substituted, view))
        result.push_back(substituted);
      return;
    }
    if(e.id() == ID_index)
    {
      leaves(to_index_expr(e).array(), result, d + 1);
      return;
    }
    for(const auto &op : e.operands())
      leaves(op, result, d + 1);
  };

  std::vector<exprt> result;
  bool copies = false;
  forall_goto_program_instructions(t, view.body)
  {
    if(!t->is_set_return_value())
      continue;
    const exprt &value = skip_typecast(t->return_value());
    if(value.is_constant())
      continue;
    const auto r = symbol_of(value);
    if(!r.has_value() || view.parameters.count(*r) != 0)
      return {};
    // The returned variable holds the result of a copy, or the copy of a
    // nested wrapper, on every definition.
    std::set<irep_idt> seen;
    std::vector<irep_idt> work{*r};
    while(!work.empty())
    {
      const irep_idt v = work.back();
      work.pop_back();
      if(!seen.insert(v).second)
        continue;
      const auto defs = view.definitions.find(v);
      if(defs == view.definitions.end())
        return {};
      for(const auto &d : defs->second)
      {
        if(d->is_assign())
        {
          const exprt &rhs = skip_typecast(d->assign_rhs());
          if(rhs.is_constant())
            continue;
          const auto from = symbol_of(rhs);
          if(!from.has_value() || view.parameters.count(*from) != 0)
            return {};
          work.push_back(*from);
          continue;
        }
        const irep_idt callee = perf_callee_name(d->call_function());
        const auto &arguments = d->call_arguments();
        if(const auto c = m1q_copier(callee))
        {
          if(c->result.has_value())
            return {};
          for(const auto i : size_arguments(*c, arguments.size()))
          {
            if(i < arguments.size())
              leaves(arguments[i], result, 0);
          }
          copies = true;
          continue;
        }
        const auto nested = m1q_wrapper(callee, depth + 1);
        if(!nested.has_value())
          return {};
        // the nested wrapper's leaves in terms of this function's
        // arguments, then of its parameters
        const auto g = goto_model.goto_functions.function_map.find(callee);
        replace_symbolt replace;
        const auto &parameters = g->second.parameter_identifiers;
        for(std::size_t i = 0; i < parameters.size() && i < arguments.size();
            ++i)
        {
          const symbolt *p = nullptr;
          if(context.ns.lookup(parameters[i], p))
            continue;
          replace.insert(
            p->symbol_expr(),
            typecast_exprt::conditional_cast(arguments[i], p->type));
        }
        for(exprt leaf : *nested)
        {
          replace(leaf);
          leaves(leaf, result, 0);
        }
        copies = true;
      }
    }
  }
  if(!copies)
    return {};
  if(depth == 0)
    m1q_wrappers[function] = result;
  return result;
}

std::optional<std::pair<std::vector<exprt>, exprt>>
perf_detectort::m1q_copy(goto_programt::const_targett call) const
{
  const auto &arguments = call->call_arguments();
  const irep_idt name = perf_callee_name(call->call_function());
  std::vector<exprt> atoms;
  std::optional<exprt> result;
  if(call->call_lhs().is_not_nil())
    result = call->call_lhs();
  std::optional<m1q_copiert> copier = m1q_copier(name);
  if(!copier.has_value())
  {
    // a wrapper named after what it wraps (inn's `x_strndup(s, n, file,
    // line)`), by its parameters: a body may hide the bound of the copy
    const symbolt *symbol = nullptr;
    const std::string &n = id2string(name);
    auto ends_with = [&n](const std::string &suffix)
    {
      return n.size() > suffix.size() &&
             n.compare(n.size() - suffix.size(), suffix.size(), suffix) == 0;
    };
    if(
      !context.ns.lookup(name, symbol) && symbol->type.id() == ID_code &&
      !starts_with(n, "java::"))
    {
      const auto &parameters = to_code_type(symbol->type).parameters();
      auto kind = [&parameters](std::size_t i) {
        return i < parameters.size() ? parameters[i].type().id() : irep_idt{};
      };
      auto integer = [&kind](std::size_t i)
      { return kind(i) == ID_unsignedbv || kind(i) == ID_signedbv; };
      // (a string of any character width; a first parameter that points to
      // something else, a structure or void, is a pool or a context:
      // binutils' `_bfd_elf_attr_strdup(abfd, s)`)
      auto string = [&parameters](std::size_t i)
      {
        if(i >= parameters.size() || parameters[i].type().id() != ID_pointer)
          return false;
        const typet &base = to_pointer_type(parameters[i].type()).base_type();
        return base.id() == ID_signedbv || base.id() == ID_unsignedbv;
      };
      if(
        (ends_with("strndup") || ends_with("memdup")) &&
        kind(0) == ID_pointer && integer(1))
      {
        copier = bounded(0, 1);
      }
      else if(ends_with("strdup") && string(0))
        copier = duplicate(0);
      else if(ends_with("strdup") && kind(0) == ID_pointer && string(1))
        copier = duplicate(1);
      else if(ends_with("malloc") && integer(0))
        copier = allocation({0});
      else if(ends_with("calloc") && integer(0) && integer(1))
        copier = allocation({0, 1});
    }
  }
  if(const auto &c = copier)
  {
    for(const auto i : size_arguments(*c, arguments.size()))
    {
      if(i >= arguments.size())
        continue;
      // A formatted number adds to the copy but does not make it grow
      // with the number's value: it only counts as a part of the copy (a
      // copy that extends itself must add something to itself).
      if(
        c->variadic.has_value() && i >= *c->variadic &&
        skip_typecast(arguments[i]).type().id() != ID_pointer)
      {
        atoms.push_back(from_integer(0, signedbv_typet{32}));
      }
      else
        atoms.push_back(arguments[i]);
    }
    if(c->result.has_value())
    {
      result.reset();
      if(*c->result < arguments.size())
      {
        const exprt &a = skip_typecast(arguments[*c->result]);
        if(a.id() == ID_address_of)
          result = to_address_of_expr(a).object();
      }
    }
  }
  else
  {
    const std::vector<irep_idt> targets = context.call_targets(call);
    if(
      targets.size() != 1 || call->call_function().id() != ID_symbol ||
      perf_library_effects(targets.front()).has_value())
    {
      return {};
    }
    const auto wrapper = m1q_wrapper(targets.front(), 0);
    if(!wrapper.has_value())
      return {};
    const auto f = goto_model.goto_functions.function_map.find(name);
    replace_symbolt replace;
    const auto &parameters = f->second.parameter_identifiers;
    for(std::size_t i = 0; i < parameters.size() && i < arguments.size(); ++i)
    {
      const symbolt *p = nullptr;
      if(context.ns.lookup(parameters[i], p))
        continue;
      replace.insert(
        p->symbol_expr(),
        typecast_exprt::conditional_cast(arguments[i], p->type));
    }
    for(exprt leaf : *wrapper)
    {
      replace(leaf);
      atoms.push_back(leaf);
    }
  }
  if(!result.has_value() || atoms.empty())
    return {};
  // (distinct atoms, in order)
  std::vector<exprt> distinct;
  for(const auto &a : atoms)
  {
    if(std::find(distinct.begin(), distinct.end(), a) == distinct.end())
      distinct.push_back(a);
  }
  return std::make_pair(distinct, *result);
}

bool perf_detectort::m1q_throws(const irep_idt &function, std::size_t depth)
  const
{
  const auto cached = m1q_throwing.find(function);
  if(cached != m1q_throwing.end())
    return cached->second;
  // (a recursive function is taken to return)
  m1q_throwing[function] = false;
  const auto f = goto_model.goto_functions.function_map.find(function);
  if(
    depth > 4 || f == goto_model.goto_functions.function_map.end() ||
    !f->second.body_available())
  {
    return false;
  }
  const goto_programt &body = f->second.body;
  // is the end reachable without a throw (a jump that replaced one, or a
  // call of a function whose every path throws)?
  std::set<unsigned> seen;
  std::vector<goto_programt::const_targett> work{body.instructions.begin()};
  bool returns = false;
  bool throws = false;
  while(!work.empty() && !returns)
  {
    const auto t = work.back();
    work.pop_back();
    if(!seen.insert(t->location_number).second)
      continue;
    if(
      std::find(t->labels.begin(), t->labels.end(), perf_throw_label) !=
      t->labels.end())
    {
      throws = true;
      continue;
    }
    if(
      t->is_function_call() && t->call_function().id() == ID_symbol &&
      m1q_throws(
        to_symbol_expr(t->call_function()).get_identifier(), depth + 1))
    {
      throws = true;
      continue;
    }
    if(t->is_end_function())
    {
      returns = true;
      break;
    }
    for(const auto &successor : body.get_successors(t))
      work.push_back(successor);
  }
  const bool result = !returns && throws;
  m1q_throwing[function] = result;
  return result;
}

bool perf_detectort::m1q_fresh(
  const loop_contextt &loop,
  const irep_idt &identifier) const
{
  // (through copies: `n = (struct node *)return_value_malloc`)
  irep_idt v = identifier;
  for(std::size_t depth = 0; depth < 4; ++depth)
  {
    const auto defs = context.definitions.find(v);
    if(defs == context.definitions.end())
      return false;
    std::optional<irep_idt> from;
    for(const auto &d : defs->second)
    {
      if(!loop.contains(d))
        continue;
      if(d->is_assign() && allocate_side_effect(d->assign_rhs()))
        return true;
      if(
        d->is_function_call() &&
        m1q_copier(perf_callee_name(d->call_function())).has_value())
      {
        return true;
      }
      if(d->is_assign() && !from.has_value())
        from = symbol_of(d->assign_rhs());
    }
    if(!from.has_value())
      return false;
    v = *from;
  }
  return false;
}

/// \return the constant that \p rhs adds to \p identifier (`v + 1`,
///   `1 + v`, `v - 1`), or 0 for a variable amount, if \p rhs is an
///   increment or decrement of \p identifier; none otherwise
static std::optional<mp_integer>
increment_of(const exprt &rhs, const irep_idt &identifier)
{
  const exprt &e = skip_typecast(rhs);
  if((e.id() != ID_plus && e.id() != ID_minus) || e.operands().size() != 2)
    return {};
  for(std::size_t i = 0; i < 2; ++i)
  {
    if(e.id() == ID_minus && i == 1)
      break;
    const auto s = symbol_of(e.operands()[i]);
    if(!s.has_value() || *s != identifier)
      continue;
    const exprt &other = skip_typecast(e.operands()[1 - i]);
    const auto value = numeric_cast<mp_integer>(other);
    if(value.has_value() && *value != 0)
      return *value;
    if(!value.has_value())
      return mp_integer{0};
  }
  return {};
}

std::optional<perf_detectort::m1q_growtht> perf_detectort::m1q_buffer_growth(
  const loop_contextt &loop,
  const exprt &pointer,
  const std::set<irep_idt> &copies,
  const std::vector<f7_sitet> &growths,
  std::size_t depth,
  std::string &why) const
{
  const exprt &p = skip_typecast(pointer);
  const std::string text = context.to_string(p);
  std::optional<m1q_growtht> result;
  for(const auto &t : loop.calls)
  {
    const auto &arguments = t->call_arguments();
    if(arguments.empty())
      continue;
    const irep_idt name = perf_callee_name(t->call_function());
    const exprt &first = skip_typecast(arguments.front());
    const bool at_start = same_buffer(first, p);
    // a copy into the buffer itself overwrites it (`strcpy(buf, s)`,
    // `sprintf(buf, ...)`, `g_string_assign`, `g_string_truncate`)
    const std::string &n = id2string(name);
    if(
      at_start && (n == "strcpy" || n == "sprintf" || n == "snprintf" ||
                   n == "memcpy" || n == "strncpy" || n == "stpcpy" ||
                   n == "memset" || starts_with(n, "__builtin___strcpy") ||
                   starts_with(n, "__builtin___sprintf") ||
                   starts_with(n, "__builtin___snprintf") ||
                   starts_with(n, "__builtin___memcpy") ||
                   starts_with(n, "__builtin___memset") ||
                   n == "g_string_assign" || n == "g_string_truncate" ||
                   n == "g_string_set_size" || n == "g_string_printf"))
    {
      why = "`" + id2string(name) + "` overwrites `" + text + "`" +
            perf_line_of(*t);
      return {};
    }
    if(result.has_value())
      continue;
    // appends: strcat and relatives, GString appends, and the summaries'
    // accumulations of string appends
    if(const auto *accumulator = context.call_accumulator(name))
    {
      if(
        accumulator->kind == perf_accumulationt::STRING_APPEND &&
        accumulator->target < arguments.size() &&
        same_buffer(arguments[accumulator->target], p))
      {
        result = m1q_growtht{
          m1q_growtht::kindt::BUFFER,
          text,
          "`" + id2string(name) + "` appends to it" + perf_line_of(*t),
          false,
          false};
        continue;
      }
    }
    if(
      at_start &&
      (starts_with(n, "g_string_append") ||
       starts_with(n, "g_string_prepend") || starts_with(n, "g_string_insert")))
    {
      result = m1q_growtht{
        m1q_growtht::kindt::BUFFER,
        text,
        "`" + id2string(name) + "` appends to it" + perf_line_of(*t),
        false,
        false};
      continue;
    }
    // a copy to the end: `memcpy(buf + len, s, n)` with a growing `len`
    if(
      (n == "memcpy" || n == "strcpy" || n == "stpcpy" || n == "sprintf" ||
       n == "snprintf" || n == "strncpy" || n == "memmove" ||
       starts_with(n, "__builtin___memcpy") ||
       starts_with(n, "__builtin___strcpy") ||
       starts_with(n, "__builtin___sprintf") ||
       starts_with(n, "__builtin___snprintf")) &&
      first.id() == ID_plus)
    {
      // the buffer and the offsets of `(buf + len) + 1`
      const exprt *start = &first;
      std::vector<const exprt *> offsets;
      while(start->id() == ID_plus && start->operands().size() == 2 &&
            skip_typecast(start->operands()[0]).type().id() == ID_pointer)
      {
        offsets.push_back(&start->operands()[1]);
        start = &skip_typecast(start->operands()[0]);
      }
      if(!same_buffer(*start, p))
        continue;
      for(const exprt *offset : offsets)
      {
        std::string ignored;
        const auto g =
          m1q_growth(loop, *offset, false, copies, growths, depth + 1, ignored);
        if(g.has_value())
        {
          result = m1q_growtht{
            m1q_growtht::kindt::BUFFER,
            text,
            "`" + id2string(name) + "` writes at its end, at `" +
              context.to_string(*offset) + "`; " + g->how,
            g->constant,
            g->assumed};
          break;
        }
      }
      continue;
    }
    if(const function_summaryt *summary = context.body_summary(name))
    {
      for(const auto &a : summary->accumulations)
      {
        if(
          a.kind == perf_accumulationt::STRING_APPEND &&
          a.object.root == perf_patht::roott::PARAMETER &&
          a.object.parameter < arguments.size() &&
          same_buffer(arguments[a.object.parameter], p))
        {
          result = m1q_growtht{
            m1q_growtht::kindt::BUFFER,
            text,
            "`" + id2string(name) + "` appends to it (from its summary)" +
              perf_line_of(*t),
            false,
            summary->effects.unknown};
        }
      }
    }
  }
  if(result.has_value())
    return result;
  // a size of the object that a call in the loop grows (a StringBuilder's
  // append, a dynamic buffer's add)
  for(const auto &g : growths)
  {
    if(!same_buffer(g.base, p) || g.own)
      continue;
    const function_summaryt *summary = context.body_summary(g.callee);
    return m1q_growtht{
      m1q_growtht::kindt::BUFFER,
      text,
      "`" + id2string(g.callee) + "` grows it by " +
        (g.increment.empty() ? std::string{"1"} : g.increment) +
        " per call (from its summary)" + perf_line_of(*g.call),
      false,
      summary != nullptr && summary->effects.unknown};
  }
  return {};
}

std::optional<perf_detectort::m1q_growtht> perf_detectort::m1q_growth(
  const loop_contextt &loop,
  const exprt &expr,
  bool content,
  const std::set<irep_idt> &copies,
  const std::vector<f7_sitet> &growths,
  std::size_t depth,
  std::string &why) const
{
  if(depth > 6)
    return {};
  const exprt &e = skip_typecast(expr);
  if(e.is_constant())
    return {};
  if(e.id() == ID_symbol)
  {
    const irep_idt &v = to_symbol_expr(e).get_identifier();
    const std::string text = context.to_string(e);
    std::vector<goto_programt::const_targett> in_loop;
    const auto defs = context.definitions.find(v);
    if(defs != context.definitions.end())
    {
      for(const auto &d : defs->second)
      {
        if(loop.contains(d))
          in_loop.push_back(d);
      }
    }
    if(in_loop.empty())
    {
      if(content)
        return m1q_buffer_growth(loop, e, copies, growths, depth, why);
      return {};
    }
    const bool carried = loop.declared.count(v) == 0;
    bool increments = true;
    bool any_increment = false;
    bool constant = true;
    bool self = true;
    std::string increment_line;
    for(const auto &d : in_loop)
    {
      if(d->is_assign())
      {
        const exprt &rhs = skip_typecast(d->assign_rhs());
        const auto step = increment_of(rhs, v);
        if(step.has_value())
        {
          any_increment = true;
          constant &= *step != 0;
          if(increment_line.empty())
            increment_line = perf_line_of(*d);
        }
        else
          increments = false;
        const auto from = symbol_of(rhs);
        if(
          !from.has_value() ||
          (copies.count(*from) == 0 && !m1q_fresh(loop, *from)) ||
          !m1q_extends(d, v, 0))
        {
          self = false;
        }
      }
      else
      {
        increments = false;
        if(copies.count(v) == 0 || !m1q_extends(d, v, 0))
          self = false;
      }
    }
    if(carried && increments && any_increment)
    {
      // A pointer advanced by a variable amount over a buffer of items
      // (`p += strlen(p) + 1`) selects the items, not suffixes.
      if(content && !constant)
        return {};
      // A loop that ends items with a zero byte (`*p++ = 0`) copies items
      // (tokens), not suffixes.
      if(content)
      {
        for(const auto &t : *loop.loop)
        {
          if(
            t->is_assign() && t->assign_lhs().id() != ID_symbol &&
            (t->assign_lhs().type().id() == ID_signedbv ||
             t->assign_lhs().type().id() == ID_unsignedbv) &&
            t->assign_lhs().type().get_size_t(ID_width) == 8 &&
            skip_typecast(t->assign_rhs()).is_zero())
          {
            why = "the loop ends each item with a zero byte" +
                  perf_line_of(*t) + ": the copies of `" + text +
                  "` are items, not suffixes";
            return {};
          }
        }
      }
      return m1q_growtht{
        content ? m1q_growtht::kindt::CURSOR : m1q_growtht::kindt::COUNTER,
        text,
        "the loop " +
          std::string{
            e.type().id() == ID_pointer ? "advances `" : "increases `"} +
          text + "` by " + (constant ? "a constant" : "a variable amount") +
          increment_line,
        constant,
        false};
    }
    if(carried && self && content)
    {
      return m1q_growtht{
        m1q_growtht::kindt::SELF,
        text,
        "the loop sets `" + text +
          "` to the copy, or to an object that keeps the copy" +
          perf_line_of(*in_loop.front()) +
          ": each copy contains the previous one",
        true,
        false};
    }
    if(any_increment)
    {
      why = "`" + text + "` grows but is also reset in the loop" +
            perf_line_of(*in_loop.front());
      return {};
    }
    if(in_loop.size() != 1)
      return {};
    // recomputed in every iteration: what it is computed from
    const auto &d = in_loop.front();
    if(d->is_assign())
    {
      return m1q_growth(
        loop, d->assign_rhs(), content, copies, growths, depth + 1, why);
    }
    const irep_idt callee = perf_callee_name(d->call_function());
    const auto &arguments = d->call_arguments();
    if(string_length(callee) && !arguments.empty())
    {
      return m1q_growth(
        loop, arguments.front(), true, copies, growths, depth + 1, why);
    }
    if(d->call_lhs().type().id() == ID_pointer)
    {
      if(const auto copy = m1q_copy(d))
      {
        for(const auto &atom : copy->first)
        {
          if(
            const auto g = m1q_growth(
              loop,
              atom,
              atom.type().id() == ID_pointer,
              copies,
              growths,
              depth + 1,
              why))
          {
            return g;
          }
        }
      }
    }
    return {};
  }
  if(e.id() == ID_member || e.id() == ID_dereference)
  {
    // a member that a call in the loop, or the loop itself, increases
    const auto path = context.lvalue_path(e, true);
    if(path.has_value())
    {
      for(const auto &g : growths)
      {
        const auto object = context.value_path(g.base, true);
        if(!object.has_value())
          continue;
        const auto size = perf_substitute(g.path, *object);
        if(!size.has_value() || !(*size == *path))
          continue;
        if(const auto limited = f7_limited(loop, g, true))
        {
          why = "`" + context.to_string(e) + "` grows but " + *limited;
          return {};
        }
        const function_summaryt *summary =
          g.own ? nullptr : context.body_summary(g.callee);
        const bool constant_step =
          !g.increment.empty() &&
          std::all_of(
            g.increment.begin(),
            g.increment.end(),
            [](char c) { return std::isdigit(c) != 0; });
        return m1q_growtht{
          m1q_growtht::kindt::MEMBER,
          context.to_string(e),
          "`" + id2string(g.callee) + "` grows it by " +
            (g.increment.empty() ? std::string{"1"} : g.increment) +
            " per call (from its summary)" + perf_line_of(*g.call),
          constant_step || g.increment.empty(),
          summary != nullptr && summary->effects.unknown};
      }
      // own increments of the member, and no other assignment of it
      std::optional<m1q_growtht> own;
      for(const auto &t : *loop.loop)
      {
        if(!t->is_assign())
          continue;
        const auto written = context.lvalue_path(t->assign_lhs(), true);
        if(!written.has_value() || !(*written == *path))
          continue;
        const exprt &rhs = skip_typecast(t->assign_rhs());
        bool step = false;
        bool constant_step = false;
        if(
          (rhs.id() == ID_plus || rhs.id() == ID_minus) &&
          rhs.operands().size() == 2)
        {
          for(std::size_t i = 0; i < 2 && !step; ++i)
          {
            const auto read =
              context.lvalue_path(skip_typecast(rhs.operands()[i]), true);
            if(read.has_value() && *read == *path)
            {
              step = true;
              constant_step =
                numeric_cast<mp_integer>(skip_typecast(rhs.operands()[1 - i]))
                  .has_value();
            }
          }
        }
        if(!step)
        {
          why = "`" + context.to_string(e) + "` is assigned in the loop" +
                perf_line_of(*t);
          return {};
        }
        if(!own.has_value())
        {
          // (a pointer member that the loop advances is a cursor)
          own = m1q_growtht{
            e.type().id() == ID_pointer ? m1q_growtht::kindt::CURSOR
                                        : m1q_growtht::kindt::MEMBER,
            context.to_string(e),
            "the loop increases it" + perf_line_of(*t),
            constant_step,
            false};
        }
      }
      if(own.has_value())
        return own;
    }
    // the object it is read from: `tail->_asString` when the loop sets
    // `tail` to the object that keeps the copy
    const exprt *base = nullptr;
    if(e.id() == ID_dereference)
      base = &to_dereference_expr(e).pointer();
    else
    {
      const exprt &compound = skip_typecast(to_member_expr(e).compound());
      if(compound.id() == ID_dereference)
        base = &to_dereference_expr(compound).pointer();
    }
    // (not an element `*(a + i)`: its contents have nothing to do with
    // the index)
    if(base == nullptr || !root_symbol(*base).has_value())
      return {};
    for(const exprt *b = &skip_typecast(*base);;)
    {
      if(b->id() == ID_symbol)
        break;
      if(b->id() == ID_member)
        b = &skip_typecast(to_member_expr(*b).compound());
      else if(b->id() == ID_dereference)
        b = &skip_typecast(to_dereference_expr(*b).pointer());
      else
        return {};
    }
    // (only an object that the loop replaces by one that keeps the copy,
    // or a buffer that it appends to: a pointer that the loop advances
    // selects another element in each iteration, `*l` for `l++`)
    const auto g =
      m1q_growth(loop, *base, true, copies, growths, depth + 1, why);
    if(
      !g.has_value() || g->kind == m1q_growtht::kindt::CURSOR ||
      g->kind == m1q_growtht::kindt::COUNTER)
    {
      return {};
    }
    return g;
  }
  if(e.id() == ID_if)
  {
    // `tail ? tail->full : NULL`
    for(const exprt *op :
        {&to_if_expr(e).true_case(), &to_if_expr(e).false_case()})
    {
      if(
        const auto g =
          m1q_growth(loop, *op, content, copies, growths, depth + 1, why))
      {
        return g;
      }
    }
    return {};
  }
  if(e.id() == ID_address_of)
  {
    const exprt &object = to_address_of_expr(e).object();
    if(object.id() == ID_index)
    {
      // `&s[i]`: a suffix if `i` grows by a constant
      const auto base = m1q_growth(
        loop,
        to_index_expr(object).array(),
        true,
        copies,
        growths,
        depth + 1,
        why);
      if(base.has_value())
        return base;
      const auto index = m1q_growth(
        loop,
        to_index_expr(object).index(),
        false,
        copies,
        growths,
        depth + 1,
        why);
      if(index.has_value() && index->constant)
      {
        m1q_growtht g = *index;
        g.kind = m1q_growtht::kindt::CURSOR;
        return g;
      }
    }
    return {};
  }
  if((e.id() == ID_plus || e.id() == ID_minus) && e.type().id() == ID_pointer)
  {
    // `s + i`: a suffix if `i` grows by a constant
    for(const auto &op : e.operands())
    {
      const bool pointer = skip_typecast(op).type().id() == ID_pointer;
      const auto g =
        m1q_growth(loop, op, pointer, copies, growths, depth + 1, why);
      if(g.has_value() && (pointer || g->constant))
      {
        m1q_growtht result = *g;
        if(!pointer)
          result.kind = m1q_growtht::kindt::CURSOR;
        return result;
      }
    }
    return {};
  }
  if(
    e.id() == ID_plus || e.id() == ID_minus || e.id() == ID_mult ||
    e.id() == ID_pointer_offset)
  {
    // a length: any operand that grows (pointers in a difference, `p - s`,
    // as positions); a difference only if what is subtracted does not
    // change in the loop (`p - q` with `q = p + 1` after each item is the
    // length of an item, not a prefix)
    if(e.id() == ID_minus || e.id() == ID_pointer_offset)
    {
      const exprt &subtracted =
        e.id() == ID_minus ? to_minus_expr(e).rhs() : e.operands().front();
      for(const auto &id : find_symbol_identifiers(subtracted))
      {
        const auto defs = context.definitions.find(id);
        if(defs == context.definitions.end())
          continue;
        for(const auto &d : defs->second)
        {
          if(loop.contains(d))
            return {};
        }
      }
      if(e.id() == ID_pointer_offset)
        return {};
      return m1q_growth(
        loop, to_minus_expr(e).lhs(), false, copies, growths, depth + 1, why);
    }
    for(const auto &op : e.operands())
    {
      if(
        const auto g =
          m1q_growth(loop, op, false, copies, growths, depth + 1, why))
      {
        return g;
      }
    }
    return {};
  }
  return {};
}

perf_detectort::m1q_retentiont perf_detectort::m1q_store(
  const loop_contextt &loop,
  goto_programt::const_targett site,
  const exprt &lhs,
  goto_programt::const_targett at,
  const std::set<irep_idt> &copies,
  const std::vector<f7_sitet> &growths,
  std::size_t depth) const
{
  m1q_retentiont r;
  const exprt *index = nullptr;
  const exprt *base = nullptr;
  if(lhs.id() == ID_index)
  {
    index = &to_index_expr(lhs).index();
    base = &to_index_expr(lhs).array();
  }
  else if(lhs.id() == ID_dereference)
  {
    const exprt &p = skip_typecast(to_dereference_expr(lhs).pointer());
    if(p.id() == ID_plus && p.operands().size() == 2)
    {
      base = &p.operands()[0];
      index = &p.operands()[1];
    }
    else
      base = &p;
  }
  else if(lhs.id() == ID_member)
  {
    const exprt &c = skip_typecast(to_member_expr(lhs).compound());
    if(c.id() == ID_dereference)
      base = &to_dereference_expr(c).pointer();
    else if(c.id() == ID_index)
    {
      index = &to_index_expr(c).index();
      base = &to_index_expr(c).array();
    }
    else
      base = &c;
  }
  std::string ignored;
  const bool varying_index =
    index != nullptr &&
    m1q_growth(loop, *index, false, copies, growths, 0, ignored).has_value();
  const auto root =
    base != nullptr ? root_symbol(*base) : std::optional<irep_idt>{};
  bool varying_base = false;
  bool fresh_base = false;
  if(root.has_value() && symbol_of(*base) == root)
  {
    const auto defs = context.definitions.find(*root);
    if(defs != context.definitions.end())
    {
      for(const auto &d : defs->second)
        varying_base |= loop.contains(d);
    }
    fresh_base = m1q_fresh(loop, *root);
  }
  if(fresh_base && depth < 2)
  {
    m1q_retentiont kept =
      m1q_retention(loop, site, {*root}, copies, growths, depth + 1);
    if(kept.kind == m1q_retentiont::kindt::PER_ITEM)
    {
      kept.how = "is stored into `" + context.to_string(lhs) +
                 "` of a new object" + perf_line_of(*at) + ", which " +
                 kept.how;
    }
    return kept;
  }
  if(varying_index || varying_base)
  {
    r.kind = m1q_retentiont::kindt::PER_ITEM;
    r.how =
      "is stored into `" + context.to_string(lhs) + "`" + perf_line_of(*at);
    r.container = root;
  }
  else
  {
    r.kind = m1q_retentiont::kindt::FIXED;
    r.how = "is stored into `" + context.to_string(lhs) +
            "`, the same location in every iteration" + perf_line_of(*at);
  }
  return r;
}

perf_detectort::m1q_retentiont perf_detectort::m1q_retention(
  const loop_contextt &loop,
  goto_programt::const_targett site,
  const std::set<irep_idt> &values,
  const std::set<irep_idt> &copies,
  const std::vector<f7_sitet> &growths,
  std::size_t depth) const
{
  m1q_retentiont best;
  auto uses = [&](const exprt &e)
  {
    const auto s = symbol_of(e);
    return s.has_value() && values.count(*s) != 0;
  };
  for(const auto &i : *loop.loop)
  {
    if(i == site)
      continue;
    if(i->is_function_call())
    {
      const auto &arguments = i->call_arguments();
      std::optional<std::size_t> used;
      for(std::size_t a = 0; a < arguments.size() && !used; ++a)
      {
        if(uses(arguments[a]))
          used = a;
      }
      if(!used.has_value())
        continue;
      const irep_idt name = perf_callee_name(i->call_function());
      m1q_retentiont r;
      if(m1q_throws(name, 0))
      {
        // the message of an exception: the loop ends there
        r.kind = m1q_retentiont::kindt::FREED;
        r.how = "`" + call_text(i) +
                "` always throws: the copy is made for an error" +
                perf_line_of(*i);
        best = m1q_retentiont::stronger(best, r);
        continue;
      }
      const perf_accumulatort *accumulator = context.call_accumulator(name);
      if(
        accumulator != nullptr &&
        accumulator->kind == perf_accumulationt::REALLOC &&
        accumulator->target == *used)
      {
        // one block that grows (F4's realloc growth), not a copy per item
        r.kind = m1q_retentiont::kindt::FREED;
        r.how = "`" + id2string(name) + "` reallocates it" + perf_line_of(*i);
        best = m1q_retentiont::stronger(best, r);
        continue;
      }
      if(m1q_releases(name))
      {
        r.kind = m1q_retentiont::kindt::FREED;
        r.how = "`" + id2string(name) + "` frees it" + perf_line_of(*i);
        best = m1q_retentiont::stronger(best, r);
        continue;
      }
      if(m1q_inserts(name) && *used != 0)
      {
        r.kind = m1q_retentiont::kindt::PER_ITEM;
        r.how = "`" + call_text(i) + "` inserts it" + perf_line_of(*i);
        r.container = root_symbol(arguments.front());
        best = m1q_retentiont::stronger(best, r);
        continue;
      }
      if(
        jvm_constructor(name) && *used != 0 &&
        symbol_of(arguments.front()).has_value() &&
        m1q_fresh(loop, *symbol_of(arguments.front())) && depth < 2)
      {
        // a constructor of an object the loop allocates keeps it: the
        // object's own retention decides
        const irep_idt object = *symbol_of(arguments.front());
        m1q_retentiont kept =
          m1q_retention(loop, site, {object}, copies, growths, depth + 1);
        if(kept.kind == m1q_retentiont::kindt::PER_ITEM)
        {
          kept.how = "`" + call_text(i) + "` keeps it in a new object" +
                     perf_line_of(*i) + ", which " + kept.how;
        }
        best = m1q_retentiont::stronger(best, kept);
        continue;
      }
      const std::vector<irep_idt> targets = context.call_targets(i);
      const function_summaryt *summary =
        targets.size() == 1 ? context.body_summary(targets.front()) : nullptr;
      // a collection rooted at another argument (or a global) that the
      // callee grows: the callee may add the copy to it
      std::optional<std::size_t> grown;
      if(summary != nullptr)
      {
        auto other = [&](const perf_patht &path)
        {
          if(path.root == perf_patht::roott::GLOBAL)
            return true;
          if(
            path.root != perf_patht::roott::PARAMETER ||
            path.parameter == *used || path.parameter >= arguments.size())
          {
            return false;
          }
          if(!grown.has_value())
            grown = path.parameter;
          return true;
        };
        bool any = false;
        for(const auto &g : summary->grown_fields)
          any |= other(g.first);
        for(const auto &g : summary->grown_lists)
          any |= other(g);
        if(!any)
          grown.reset();
        else if(!grown.has_value())
          grown = *used;
      }
      if(grown.has_value())
      {
        r.kind = m1q_retentiont::kindt::PER_ITEM;
        r.how = "`" + call_text(i) +
                "` grows a collection with it (from its summary)" +
                perf_line_of(*i);
        if(*grown != *used)
          r.container = root_symbol(arguments[*grown]);
        r.assumed = summary->effects.unknown;
        best = m1q_retentiont::stronger(best, r);
        continue;
      }
      const bool known = summary != nullptr ||
                         (targets.size() == 1 &&
                          perf_library_effects(targets.front()).has_value());
      if(
        !known ||
        (summary != nullptr && (summary->effects.unknown ||
                                !summary->effects.written_fields.empty())))
      {
        r.kind = m1q_retentiont::kindt::MAYBE;
        r.how = "`" + call_text(i) + "` may keep it" +
                (known ? std::string{" (it writes members)"}
                       : std::string{" (its effects are unknown)"}) +
                perf_line_of(*i);
        r.assumed = true;
        best = m1q_retentiont::stronger(best, r);
      }
      continue;
    }
    if(!i->is_assign() || !uses(i->assign_rhs()))
      continue;
    const exprt &lhs = i->assign_lhs();
    if(lhs.id() != ID_symbol)
    {
      best = m1q_retentiont::stronger(
        best, m1q_store(loop, site, lhs, i, copies, growths, depth));
      continue;
    }
    // `head = node` with the old head kept in the node: a chain
    const irep_idt &v = to_symbol_expr(lhs).get_identifier();
    if(loop.declared.count(v) != 0 || values.count(v) != 0)
      continue;
    for(const auto &j : *loop.loop)
    {
      bool linked = false;
      if(j->is_assign() && symbol_of(j->assign_rhs()) == v)
      {
        const auto root = root_symbol(j->assign_lhs());
        linked = j->assign_lhs().id() != ID_symbol && root.has_value() &&
                 values.count(*root) != 0;
      }
      else if(
        j->is_function_call() && !j->call_arguments().empty() &&
        uses(j->call_arguments().front()))
      {
        for(std::size_t a = 1; a < j->call_arguments().size(); ++a)
          linked |= symbol_of(j->call_arguments()[a]) == v;
      }
      if(linked)
      {
        m1q_retentiont r;
        r.kind = m1q_retentiont::kindt::PER_ITEM;
        r.how = "is linked into the chain `" + context.to_string(lhs) + "`" +
                perf_line_of(*i);
        r.container = v;
        best = m1q_retentiont::stronger(best, r);
        break;
      }
    }
  }
  return best;
}

bool perf_detectort::m1q_extends(
  goto_programt::const_targett definition,
  const irep_idt &variable,
  std::size_t depth) const
{
  if(depth > 4)
    return true;
  if(definition->is_function_call())
  {
    const auto copy = m1q_copy(definition);
    // (not a copy: an object that the loop allocates, kept as before)
    if(!copy.has_value())
      return true;
    // (an object of constant size, `malloc(sizeof *n)`: a node that may
    // keep the copy, kept as a JVM `new`)
    bool constant = true;
    for(const auto &atom : copy->first)
    {
      if(has_symbol_expr(atom, variable, false))
        return true;
      constant &= skip_typecast(atom).is_constant();
    }
    return constant;
  }
  if(!definition->is_assign())
    return true;
  // through copies in locals: `v = (char *)return_value_f`
  const auto from = symbol_of(definition->assign_rhs());
  if(!from.has_value())
    return true;
  const auto defs = context.definitions.find(*from);
  if(defs == context.definitions.end() || defs->second.size() != 1)
    return true;
  return m1q_extends(defs->second.front(), variable, depth + 1);
}

void perf_detectort::detect_m1q(const loop_contextt &loop)
{
  // the copies of the loop, and the variables that hold them
  std::vector<std::pair<goto_programt::const_targett, std::vector<exprt>>>
    sites;
  std::set<irep_idt> copies;
  for(const auto &t : loop.calls)
  {
    if(const auto copy = m1q_copy(t))
    {
      if(const auto s = symbol_of(copy->second))
        copies.insert(*s);
      if(
        innermost.at(t) == loop.header && continues_iterating(loop, t) &&
        once_region(loop).count(t->location_number) == 0)
      {
        sites.emplace_back(t, copy->first);
      }
    }
  }
  if(sites.empty())
    return;
  // copies of them in locals
  auto aliases = [&](std::set<irep_idt> &values)
  {
    for(bool changed = true; changed;)
    {
      changed = false;
      for(const auto &i : *loop.loop)
      {
        if(!i->is_assign())
          continue;
        const auto to = symbol_of(i->assign_lhs());
        const auto from = symbol_of(i->assign_rhs());
        if(
          to.has_value() && from.has_value() && values.count(*from) != 0 &&
          !context.is_global(*to) && values.insert(*to).second)
        {
          changed = true;
        }
      }
    }
  };
  aliases(copies);
  const std::vector<f7_sitet> growths = f7_sites(loop, true);

  for(const auto &site : sites)
  {
    const goto_programt::const_targett t = site.first;
    const std::vector<exprt> &atoms = site.second;
    std::optional<m1q_growtht> growth;
    std::string why;
    for(const auto &atom : atoms)
    {
      std::string reason;
      auto g = m1q_growth(
        loop,
        atom,
        skip_typecast(atom).type().id() == ID_pointer,
        copies,
        growths,
        0,
        reason);
      // a copy that only extends itself must add something to it
      if(
        g.has_value() && g->kind == m1q_growtht::kindt::SELF &&
        atoms.size() < 2)
      {
        g.reset();
      }
      if(why.empty())
        why = reason;
      if(
        g.has_value() &&
        (!growth.has_value() || (g->constant && !growth->constant)))
      {
        growth = g;
      }
    }
    perf_findingt record = make_record("M1q", loop, t);
    record.work.kind = perf_workt::kindt::RETAINED_COPIES;
    if(!growth.has_value())
    {
      if(!why.empty())
      {
        record.reason = "no evidence that the copy grows: " + why;
        dropped.push_back(record);
      }
      continue;
    }

    // the lvalue that receives the copy: a variable (and its copies in
    // locals), or a location that the call stores it to
    const exprt receiver = m1q_copy(t)->second;
    m1q_retentiont kept;
    if(const auto s = symbol_of(receiver))
    {
      std::set<irep_idt> held{*s};
      aliases(held);
      kept = m1q_retention(loop, t, held, copies, growths, 0);
    }
    else
    {
      kept = m1q_store(loop, t, receiver, t, copies, growths, 0);
      // (a copy stored into memory may still be freed from there)
      for(const auto &i : *loop.loop)
      {
        if(
          i->is_function_call() &&
          m1q_releases(perf_callee_name(i->call_function())))
        {
          for(const auto &a : i->call_arguments())
          {
            if(skip_typecast(a) == receiver)
            {
              kept.kind = m1q_retentiont::kindt::FREED;
              kept.how = "`" + call_text(i) + "` frees it" + perf_line_of(*i);
            }
          }
        }
      }
    }
    // A copy from a pool (APR, talloc, nginx) stays in the pool until the
    // pool is cleared or destroyed, wherever the copy goes: kept, unless
    // the loop clears that pool.
    if(
      kept.kind != m1q_retentiont::kindt::FREED &&
      kept.kind != m1q_retentiont::kindt::PER_ITEM &&
      !t->call_arguments().empty())
    {
      const std::string callee =
        id2string(perf_callee_name(t->call_function()));
      if(
        starts_with(callee, "apr_p") || starts_with(callee, "talloc_") ||
        starts_with(callee, "_talloc_") || starts_with(callee, "ngx_p"))
      {
        const auto pool = root_symbol(t->call_arguments().front());
        std::optional<std::string> cleared;
        for(const auto &i : loop.calls)
        {
          const std::string n = id2string(perf_callee_name(i->call_function()));
          if(
            (n == "apr_pool_clear" || n == "apr_pool_destroy" ||
             n == "talloc_free" || n == "_talloc_free" ||
             n == "talloc_free_children" || n == "ngx_destroy_pool" ||
             n == "ngx_reset_pool") &&
            !i->call_arguments().empty() && pool.has_value() &&
            root_symbol(i->call_arguments().front()) == pool)
          {
            cleared = "`" + n + "` clears the pool" + perf_line_of(*i);
          }
        }
        if(cleared.has_value())
        {
          kept.kind = m1q_retentiont::kindt::FREED;
          kept.how = *cleared;
        }
        else
        {
          kept.kind = m1q_retentiont::kindt::PER_ITEM;
          kept.how = "is allocated from the pool `" +
                     context.to_string(t->call_arguments().front()) +
                     "`, which keeps every copy until it is cleared";
          kept.container = pool;
        }
      }
    }
    if(
      kept.kind != m1q_retentiont::kindt::PER_ITEM &&
      kept.kind != m1q_retentiont::kindt::MAYBE)
    {
      record.reason =
        kept.kind == m1q_retentiont::kindt::FREED
          ? (kept.how.find(" frees it") == std::string::npos
               ? "the copy is not kept: " + kept.how
               : "the copy is freed in the same iteration: " + kept.how)
        : kept.kind == m1q_retentiont::kindt::FIXED
          ? "the copy " + kept.how + ": the previous one is overwritten"
          : std::string{"the copy is neither kept nor freed in the loop"};
      dropped.push_back(record);
      continue;
    }

    // Freed after the loop: a release of the container outside the loop.
    std::optional<std::string> freed_after;
    if(kept.container.has_value())
    {
      forall_goto_program_instructions(i, context.goto_function.body)
      {
        if(
          loop.contains(i) || !i->is_function_call() ||
          !m1q_releases(perf_callee_name(i->call_function())))
        {
          continue;
        }
        for(const auto &a : i->call_arguments())
        {
          if(has_symbol_expr(a, *kept.container, false))
          {
            freed_after = "`" + call_text(i) + "`" + perf_line_of(*i);
            break;
          }
        }
        if(freed_after.has_value())
          break;
      }
    }

    const std::string &what = growth->what;
    record.notes.push_back(
      "the copy's size grows with `" + what + "`: " + growth->how);
    record.notes.push_back(
      std::string{"the copy "} +
      (starts_with(kept.how, "`") ? "is passed on: " : "") + kept.how);
    if(freed_after.has_value())
    {
      record.notes.push_back(
        "the copies are freed only after the loop: " + *freed_after +
        " (peak memory is still quadratic)");
    }
    else
      record.notes.push_back("the copies are kept past the loop");
    if(growth->assumed || kept.assumed)
      record.evidence = perf_evidencet::ASSUMED;
    if(growth->assumed)
    {
      record.notes.push_back(
        "assumes that the calls with unknown effects in the loop do not "
        "reset `" +
        what + "`");
    }
    record.size_expression =
      "each iteration keeps a copy whose size grows with `" + what +
      "`: O(n^2) bytes for n iterations, where one copy and a length or a "
      "link per item take O(n)";
    record.fix =
      "keep one copy and store a length, an offset or a link to the "
      "previous item per item (a shared prefix), or build the value of an "
      "item only when it is needed";
    json_objectt details;
    details["retention"] =
      json_stringt{freed_after.has_value() ? "freed after the loop" : "kept"};
    details["growth"] = json_stringt{
      growth->kind == m1q_growtht::kindt::COUNTER  ? "counter"
      : growth->kind == m1q_growtht::kindt::CURSOR ? "suffix"
      : growth->kind == m1q_growtht::kindt::MEMBER ? "member"
      : growth->kind == m1q_growtht::kindt::BUFFER ? "buffer"
                                                   : "self"};
    details["constantGrowth"] = jsont::json_boolean(growth->constant);
    record.details = std::move(details);
    findings.push_back(record);
  }
}

void perf_m1q_rank(std::vector<perf_findingt> &findings)
{
  struct rankedt
  {
    int rank;
    perf_findingt record;
  };
  std::vector<perf_findingt> result;
  std::vector<rankedt> ranked;
  for(auto &f : findings)
  {
    if(f.finding_class != "M1q" || !f.details.is_object())
    {
      result.push_back(std::move(f));
      continue;
    }
    const json_objectt &details = to_json_object(f.details);
    const perf_size_categoryt category =
      f.size.has_value() ? f.size->category : perf_size_categoryt::UNKNOWN;
    // the size category first, then copies kept past the loop before those
    // freed after it, then proven before assumed, then growth by a
    // constant before growth by a variable amount
    const int tier = category == perf_size_categoryt::LARGE     ? 3
                     : category == perf_size_categoryt::UNKNOWN ? 2
                                                                : 1;
    const int kept = details["retention"].value == "kept" ? 2 : 1;
    const int evidence = f.evidence == perf_evidencet::PROVEN ? 2 : 1;
    const int constant = details["constantGrowth"].is_true() ? 2 : 1;
    const int rank = tier * 1000 + kept * 100 + evidence * 10 + constant;
    f.notes.push_back("rank: " + std::to_string(rank));
    f.score = rank;
    ranked.push_back({rank, std::move(f)});
  }
  // (equal ranks in the order of their loops and sites in the source)
  std::stable_sort(
    ranked.begin(),
    ranked.end(),
    [](const rankedt &a, const rankedt &b)
    {
      if(a.rank != b.rank)
        return a.rank > b.rank;
      auto position = [](const source_locationt &l)
      {
        return std::make_tuple(
          id2string(l.get_file()),
          l.get_line().empty() ? 0 : std::stoul(id2string(l.get_line())));
      };
      return std::make_pair(
               position(a.record.loop_location),
               position(a.record.site_location)) <
             std::make_pair(
               position(b.record.loop_location),
               position(b.record.site_location));
    });
  for(auto &r : ranked)
    result.push_back(std::move(r.record));
  findings = std::move(result);
}
