/*******************************************************************\

Module: Python front-end: generator bodies inlined at for loops

\*******************************************************************/

/// \file
/// PLR 6.2.9: calling a generator function runs nothing; its body runs as
/// the consumer asks for elements, up to the next yield each time. For a
/// `for` loop over a call of a generator function the order of effects is
/// therefore: the call's arguments, then the generator's body up to its
/// first yield, the target assignment and the loop body, the generator's
/// body up to its next yield, and so on. Inlining the generator's body at
/// the loop with each `yield e` replaced by `<target> = e; <loop body>`
/// gives exactly that order:
///
///     def g(n):              for v in g(k):
///         i = 0                  total += v
///         while i < n:
///             yield i * 2
///             i += 1
///
/// becomes (with g's locals renamed, so that they cannot clash with the
/// loop's scope)
///
///     __cbmc_fg0_n = k
///     __cbmc_fg0_i = 0
///     while __cbmc_fg0_i < __cbmc_fg0_n:
///         v = __cbmc_fg0_i * 2
///         total += v                  # `break` leaves the inlined body,
///         __cbmc_fg0_i += 1           # `continue` resumes after the yield
///
/// This is exact when nothing the generator does after a `break` (or an
/// exception) of the loop body is observable: in CPython the generator then
/// stays suspended and is closed later, which runs its `finally` clauses
/// and `__exit__` methods. Hence no yield may be inside a `try` or `with`
/// statement. The other restrictions keep the renaming simple and exact:
/// yields are statements, the generator has positional parameters only, no
/// nested function, class or lambda scopes, no global, nonlocal or import
/// statements, and `return` has no value. PEP 479: a StopIteration that
/// leaves the generator's code (not the loop body) is a RuntimeError.

#include <util/arith_tools.h>
#include <util/std_code.h>
#include <util/std_expr.h>

#include "python_converter.h"
#include "python_converter_helpers.h"
#include "python_types.h"
#include "python_value_type.h"

#include <functional>

namespace
{
/// At most this many yield statements: the loop body is copied per yield.
const std::size_t max_fused_yield_sites = 4;

const std::string fused_prefix = "__cbmc_fg";
} // namespace

const jsont *python_convertert::fused_generator_def(const std::string &name)
{
  if(!fused_generator_defs.has_value())
  {
    fused_generator_defs.emplace();
    const jsont &body = json_member(parse_tree.ast_json, "body");
    if(!body.is_array())
      return nullptr;
    // Names bound more than once at module level (by a def or otherwise)
    // may refer to something else at the loop.
    std::map<std::string, unsigned> bindings;
    for(const auto &st : as_array(body))
    {
      if(is_node_type(st, "FunctionDef") || is_node_type(st, "ClassDef"))
        ++bindings[json_string(json_member(st, "name"))];
    }
    for(const auto &st : as_array(body))
    {
      if(!is_node_type(st, "FunctionDef"))
        continue;
      const std::string fname = json_string(json_member(st, "name"));
      if(bindings[fname] != 1 || rebinds_name(body, fname))
        continue;
      const jsont &args = json_member(st, "args");
      auto empty = [&](const char *k)
      {
        const jsont &a = json_member(args, k);
        return a.is_null() || (a.is_array() && as_array(a).empty());
      };
      if(
        !empty("posonlyargs") || !empty("kwonlyargs") || !empty("defaults") ||
        !json_member(args, "vararg").is_null() ||
        !json_member(args, "kwarg").is_null())
        continue;
      const jsont &decos = json_member(st, "decorator_list");
      if(decos.is_array() && !as_array(decos).empty())
        continue;
      std::size_t yields = 0;
      bool ok = true;
      // in_guard: inside a try or with statement of the generator.
      std::function<void(const jsont &, bool, bool)> check =
        [&](const jsont &n, bool stmt_yield, bool in_guard)
      {
        if(!ok)
          return;
        if(n.is_array())
        {
          for(const auto &c : as_array(n))
            check(c, false, in_guard);
          return;
        }
        if(!n.is_object())
          return;
        const std::string t = json_string(json_member(n, "_type"));
        if(
          t == "FunctionDef" || t == "AsyncFunctionDef" || t == "ClassDef" ||
          t == "Lambda" || t == "Global" || t == "Nonlocal" || t == "Import" ||
          t == "ImportFrom" || t == "YieldFrom" || t == "Await")
        {
          ok = false;
          return;
        }
        if(t == "Yield")
        {
          if(!stmt_yield || in_guard)
          {
            ok = false;
            return;
          }
          ++yields;
        }
        if(t == "Return" && !json_member(n, "value").is_null())
        {
          ok = false;
          return;
        }
        const bool guard = in_guard || t == "Try" || t == "TryStar" ||
                           t == "With" || t == "AsyncWith";
        for(const auto &kv : to_json_object(n))
          if(kv.first != "_type")
            check(
              kv.second,
              t == "Expr" && kv.first == "value" &&
                is_node_type(kv.second, "Yield"),
              guard);
      };
      check(json_member(st, "body"), false, false);
      if(ok && yields > 0 && yields <= max_fused_yield_sites)
        (*fused_generator_defs)[fname] = &st;
    }
  }
  auto it = fused_generator_defs->find(name);
  return it == fused_generator_defs->end() ? nullptr : it->second;
}

std::optional<codet>
python_convertert::try_fused_generator_for(const jsont &stmt)
{
  const jsont &iter = json_member(stmt, "iter");
  if(
    !is_node_type(iter, "Call") ||
    !is_node_type(json_member(iter, "func"), "Name"))
    return std::nullopt;
  const std::string gname =
    json_string(json_member(json_member(iter, "func"), "id"));
  if(fusing_generators.count(gname) != 0)
    return std::nullopt;
  const jsont *def = fused_generator_def(gname);
  if(def == nullptr)
    return std::nullopt;
  // A class body resolves names in the class namespace first.
  if(current_function.empty() && !current_class.empty())
    return std::nullopt;
  // The loop's scope must be the module or a function of it (not a nested
  // function, whose free names may be its enclosing function's locals).
  if(!enclosing_functions.empty())
    return std::nullopt;

  const jsont &call_args = json_member(iter, "args");
  const jsont &keywords = json_member(iter, "keywords");
  const jsont &params = json_member(json_member(*def, "args"), "args");
  const std::size_t n_params = params.is_array() ? as_array(params).size() : 0;
  if(
    !call_args.is_array() || as_array(call_args).size() != n_params ||
    (keywords.is_array() && !as_array(keywords).empty()))
    return std::nullopt;
  for(const auto &a : as_array(call_args))
    if(is_node_type(a, "Starred"))
      return std::nullopt;

  // The generator's locals (PLR 4.2.1: the names its body binds, and its
  // parameters) and the plain-Assign ones among them (UnboundLocalError is
  // tracked for those, as in a function).
  const jsont &gbody = json_member(*def, "body");
  std::set<std::string> assigned, excluded, non_plain, other;
  collect_assigned_locals(gbody, assigned, excluded, non_plain);
  collect_other_bindings(gbody, other);
  std::set<std::string> locals = assigned;
  locals.insert(other.begin(), other.end());
  std::vector<std::string> param_names;
  if(params.is_array())
    for(const auto &p : as_array(params))
    {
      param_names.push_back(json_string(json_member(p, "arg")));
      locals.insert(param_names.back());
    }

  // The generator's free names refer to module globals (or builtins). They
  // must mean the same at the loop: not bound in the loop's function.
  if(!current_function.empty())
  {
    std::set<std::string> scope_names;
    auto fb = function_bodies_by_name.find(current_function);
    if(fb == function_bodies_by_name.end())
      return std::nullopt;
    std::set<std::string> s_ex, s_np;
    collect_assigned_locals(*fb->second, scope_names, s_ex, s_np);
    collect_other_bindings(*fb->second, scope_names);
    for(const auto &st : as_array(*fb->second))
      if(
        is_node_type(st, "FunctionDef") ||
        is_node_type(st, "AsyncFunctionDef") || is_node_type(st, "ClassDef"))
        scope_names.insert(json_string(json_member(st, "name")));
    if(const symbolt *fs = symbol_table.lookup("python::" + current_function))
      if(fs->type.id() == ID_code)
        for(const auto &p : to_code_type(fs->type).parameters())
          scope_names.insert(id2string(p.get_base_name()));
    std::set<std::string> free;
    std::function<void(const jsont &)> names = [&](const jsont &n)
    {
      if(n.is_array())
      {
        for(const auto &c : as_array(n))
          names(c);
        return;
      }
      if(!n.is_object())
        return;
      if(is_node_type(n, "Name"))
        free.insert(json_string(json_member(n, "id")));
      for(const auto &kv : to_json_object(n))
        if(kv.first != "_type")
          names(kv.second);
    };
    names(gbody);
    free.insert(gname);
    for(const auto &f : free)
      if(
        locals.count(f) == 0 && scope_names.count(f) != 0 &&
        global_names.count(f) == 0)
        return std::nullopt;
  }

  static unsigned fused_ctr = 0;
  const unsigned id = fused_ctr++;
  const std::string prefix = fused_prefix + std::to_string(id) + "_";
  std::map<std::string, std::string> ren;
  for(const auto &l : locals)
    ren[l] = prefix + l;
  // The yielded value, evaluated by the generator (" yield" is no Python
  // name: the renaming never matches it).
  const std::string yield_tmp = prefix + "yielded";
  ren[" yield"] = yield_tmp;

  const jsont &target = json_member(stmt, "target");
  const jsont &loop_body = json_member(stmt, "body");
  // The inlined body: g's body renamed, yields and returns replaced.
  std::function<jsont(const jsont &)> rewrite = [&](const jsont &n) -> jsont
  {
    if(n.is_array())
    {
      json_arrayt a;
      for(const auto &c : as_array(n))
        a.push_back(rewrite(c));
      return std::move(a);
    }
    if(!n.is_object())
      return n;
    const std::string t = json_string(json_member(n, "_type"));
    if(t == "Expr" && is_node_type(json_member(n, "value"), "Yield"))
    {
      // <yielded> = <value> (by the generator), <target> = <yielded>,
      // then the loop body.
      auto located = [&](const char *type)
      {
        json_objectt o;
        for(const char *k :
            {"lineno", "col_offset", "end_lineno", "end_col_offset"})
          o[k] = json_member(n, k);
        o["_type"] = json_stringt{type};
        return o;
      };
      auto tmp_name = [&](const char *ctx_type)
      {
        json_objectt nm = located("Name");
        nm["id"] = json_stringt{yield_tmp};
        json_objectt ctx;
        ctx["_type"] = json_stringt{ctx_type};
        nm["ctx"] = std::move(ctx);
        return nm;
      };
      json_objectt eval = located("Assign");
      {
        json_arrayt targets;
        targets.push_back(tmp_name("Store"));
        eval["targets"] = std::move(targets);
      }
      const jsont &yv = json_member(json_member(n, "value"), "value");
      if(yv.is_null())
      {
        json_objectt none = located("Constant");
        none["value"] = json_nullt{};
        eval["value"] = std::move(none);
      }
      else
        eval["value"] = rewrite(yv);
      json_objectt assign = located("Assign");
      json_arrayt targets;
      targets.push_back(target);
      assign["targets"] = std::move(targets);
      assign["value"] = tmp_name("Load");
      json_objectt marker;
      for(const char *k :
          {"lineno", "col_offset", "end_lineno", "end_col_offset"})
        marker[k] = json_member(n, k);
      marker["_type"] = json_stringt{"CbmcFusedYield"};
      marker["fused"] = json_numbert{std::to_string(id)};
      json_arrayt mbody;
      mbody.push_back(std::move(eval));
      mbody.push_back(std::move(assign));
      for(const auto &s : as_array(loop_body))
        mbody.push_back(s);
      marker["body"] = std::move(mbody);
      return std::move(marker);
    }
    if(t == "Return")
    {
      json_objectt r;
      for(const char *k :
          {"lineno", "col_offset", "end_lineno", "end_col_offset"})
        r[k] = json_member(n, k);
      r["_type"] = json_stringt{"CbmcFusedReturn"};
      r["fused"] = json_numbert{std::to_string(id)};
      return std::move(r);
    }
    json_objectt o;
    for(const auto &kv : to_json_object(n))
    {
      const bool name_field =
        (t == "Name" && kv.first == "id") ||
        ((t == "ExceptHandler" || t == "MatchAs" || t == "MatchStar") &&
         kv.first == "name") ||
        (t == "MatchMapping" && kv.first == "rest");
      if(name_field && kv.second.is_string())
      {
        auto r = ren.find(kv.second.value);
        o[kv.first] = r == ren.end() ? kv.second : json_stringt{r->second};
      }
      else
        o[kv.first] = rewrite(kv.second);
    }
    return std::move(o);
  };
  json_arrayt fused;
  // PLR 6.3.4: the arguments, evaluated at the call, bind the parameters
  // (the bindings are invisible to the later arguments: fresh names).
  {
    auto arg_it = as_array(call_args).begin();
    for(const auto &p : param_names)
    {
      json_objectt assign;
      for(const char *k :
          {"lineno", "col_offset", "end_lineno", "end_col_offset"})
        assign[k] = json_member(iter, k);
      assign["_type"] = json_stringt{"Assign"};
      json_objectt tn;
      for(const char *k :
          {"lineno", "col_offset", "end_lineno", "end_col_offset"})
        tn[k] = json_member(iter, k);
      tn["_type"] = json_stringt{"Name"};
      tn["id"] = json_stringt{ren.at(p)};
      json_objectt ctx;
      ctx["_type"] = json_stringt{"Store"};
      tn["ctx"] = std::move(ctx);
      json_arrayt targets;
      targets.push_back(std::move(tn));
      assign["targets"] = std::move(targets);
      assign["value"] = *arg_it++;
      fused.push_back(std::move(assign));
    }
  }
  const std::size_t n_bindings = param_names.size();
  for(const auto &s : as_array(gbody))
    fused.push_back(rewrite(s));
  fused_asts.push_back(std::move(fused));
  const jsont &fused_body = fused_asts.back();

  const source_locationt loc = get_location(stmt);
  auto bool_symbol = [&](const std::string &base) -> symbol_exprt
  {
    const irep_idt sid{qualify_name(base)};
    if(symbol_table.lookup(sid) == nullptr)
    {
      symbolt s{sid, bool_typet{}, "python"};
      s.base_name = base;
      s.is_lvalue = true;
      s.is_state_var = true;
      s.is_static_lifetime = current_function.empty();
      symbol_table.add(s);
    }
    return symbol_table.lookup_ref(sid).symbol_expr();
  };
  fused_loopt &fl = fused_loops[id];
  fl.end_label = prefix + "end";
  fl.done_label = prefix + "done";
  fl.gen_running = bool_symbol(prefix + "running");

  // The names of the inlined body are new: no tracked facts, and the
  // consumer-scope pre-scans (escapes, empty-container element types,
  // None rebinding) see them.
  {
    std::set<std::string> fresh;
    for(const auto &[l, r] : ren)
      fresh.insert(r);
    forget_tracked_values(fresh);
  }
  collect_escaped_mutables(fused_body);
  collect_empty_list_inferred_types(fused_body);
  collect_tagged_rebound_names(fused_body);

  // UnboundLocalError for the generator's plain-Assign locals, as in a
  // function: flags false at the start (each generator instance starts
  // with no bound locals).
  std::vector<std::string> bit_names;
  for(const auto &a : assigned)
    if(
      non_plain.count(a) == 0 && other.count(a) == 0 &&
      excluded.count(a) == 0 &&
      std::find(param_names.begin(), param_names.end(), a) == param_names.end())
      bit_names.push_back(ren.at(a));

  code_blockt result;
  for(const auto &b : bit_names)
  {
    current_function_bit_locals.insert(b);
    result.add(code_frontend_assignt{bool_symbol(b + "$bound"), false_exprt{}});
  }
  result.add(code_frontend_assignt{fl.gen_running, false_exprt{}});

  fusing_generators.insert(gname);
  ++fused_depth;
  std::size_t k = 0;
  for(const auto &s : as_array(fused_body))
  {
    if(k++ == n_bindings)
      result.add(code_frontend_assignt{fl.gen_running, true_exprt{}});
    result.add(convert_statement(s));
  }
  if(n_bindings == as_array(fused_body).size())
    result.add(code_frontend_assignt{fl.gen_running, true_exprt{}});
  --fused_depth;
  fusing_generators.erase(gname);

  // The generator finished (fell off its end or returned).
  result.add(code_labelt{fl.done_label, code_skipt{}});
  // PEP 479: a StopIteration leaving the generator's code is replaced by a
  // RuntimeError (whose __cause__ it is).
  const symbolt *exc = symbol_table.lookup("python::__exception_active");
  const symbolt *exc_type = symbol_table.lookup("python::__exception_type");
  if(exc != nullptr && exc_type != nullptr)
  {
    code_blockt convert_stop;
    if(const symbolt *cause = symbol_table.lookup("python::__exception_cause"))
      convert_stop.add(
        code_frontend_assignt{cause->symbol_expr(), exc_type->symbol_expr()});
    convert_stop.add(code_frontend_assignt{
      exc_type->symbol_expr(),
      from_integer(exception_type_hash("RuntimeError"), exc_type->type)});
    if(const symbolt *v = symbol_table.lookup("python::__exception_value"))
      convert_stop.add(code_frontend_assignt{
        v->symbol_expr(), null_pointer_exprt{to_pointer_type(v->type)}});
    code_ifthenelset pep479{
      and_exprt{
        exc->symbol_expr(),
        fl.gen_running,
        exception_code_matches(exc_type->symbol_expr(), {"StopIteration"})},
      std::move(convert_stop)};
    pep479.set(ID_python_exc_observer, true);
    result.add(std::move(pep479));
  }
  // PLR 8.3: the else clause runs when the loop was not left by break.
  const jsont &orelse = json_member(stmt, "orelse");
  if(orelse.is_array())
    for(const auto &s : as_array(orelse))
      result.add(convert_statement(s));
  result.add(code_labelt{fl.end_label, code_skipt{}});

  // Each generator instance has its own locals (PLR 4.2.2, 6.2.9): in a
  // function, declare them for the extent of the loop.
  if(!current_function.empty())
  {
    code_blockt decls;
    auto add_decl = [&](const irep_idt &sid)
    {
      const symbolt *s = symbol_table.lookup(sid);
      if(
        s != nullptr && !s->is_static_lifetime && !s->is_parameter &&
        s->type.id() != ID_code && s->type.id() != ID_empty)
        decls.add(code_frontend_declt{s->symbol_expr()});
    };
    for(const auto &[l, r] : ren)
    {
      const std::string q = qualify_name(r);
      add_decl(irep_idt{q});
      add_decl(irep_idt{q + "$bound"});
      for(unsigned v = 1;; ++v)
      {
        const irep_idt vid{q + "__v" + std::to_string(v)};
        if(symbol_table.lookup(vid) == nullptr)
          break;
        add_decl(vid);
      }
    }
    add_decl(fl.gen_running.get_identifier());
    auto &stmts = result.statements();
    stmts.insert(
      stmts.begin(), decls.statements().begin(), decls.statements().end());
  }
  for(const auto &b : bit_names)
    current_function_bit_locals.erase(b);
  result.add_source_location() = loc;
  return std::optional<codet>{std::move(result)};
}

codet python_convertert::convert_fused_yield(const jsont &stmt)
{
  const unsigned id = std::stoul(json_member(stmt, "fused").value);
  const fused_loopt fl = fused_loops.at(id);
  static unsigned site_ctr = 0;
  const irep_idt cont_label{
    fused_prefix + std::to_string(id) + "_cont" + std::to_string(site_ctr++)};
  code_blockt b;
  // The first statement evaluates the yielded value (the generator's code);
  // then the target assignment and the loop body run: an exception from
  // there on is not the generator's.
  const auto &stmts = as_array(json_member(stmt, "body"));
  auto it = stmts.begin();
  b.add(convert_statement(*it++));
  b.add(code_frontend_assignt{fl.gen_running, false_exprt{}});
  // The loop body's break and continue bind to the fused loop, not to a
  // loop of the generator around this yield (PLR 7.9, 7.10).
  loop_break_flags.push_back(irep_idt{});
  code_blockt body;
  for(; it != stmts.end(); ++it)
    body.add(convert_statement(*it));
  loop_break_flags.pop_back();
  std::function<void(codet &)> redirect = [&](codet &c)
  {
    const irep_idt &st = c.get_statement();
    if(st == ID_break)
    {
      c = code_gotot{fl.end_label};
      return;
    }
    if(st == ID_continue)
    {
      c = code_gotot{cont_label};
      return;
    }
    // A loop of the body binds its own break and continue.
    if(st == ID_while || st == ID_dowhile || st == ID_for)
      return;
    for(auto &op : c.operands())
      if(op.id() == ID_code)
        redirect(to_code(op));
  };
  redirect(body);
  for(auto &s : body.statements())
    b.add(std::move(s));
  b.add(code_labelt{cont_label, code_skipt{}});
  // The generator resumes after the yield.
  b.add(code_frontend_assignt{fl.gen_running, true_exprt{}});
  return std::move(b);
}

codet python_convertert::convert_fused_return(const jsont &stmt)
{
  const unsigned id = std::stoul(json_member(stmt, "fused").value);
  return code_gotot{fused_loops.at(id).done_label};
}
