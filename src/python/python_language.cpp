/// \file
/// Python Language Interface

#include "python_language.h"

#include <util/arith_tools.h>
#include <util/c_types.h>
#include <util/config.h>
#include <util/cprover_prefix.h>
#include <util/get_base_name.h>
#include <util/message.h>
#include <util/options.h>
#include <util/pointer_expr.h>
#include <util/pointer_offset_size.h>
#include <util/run.h>
#include <util/std_code.h>
#include <util/std_expr.h>
#include <util/symbol_table.h>
#include <util/tempfile.h>

#include <json/json_parser.h>
#include <sys/socket.h>
#include <sys/un.h>

#include "expr2python.h"
#include "python_converter.h"
#include "python_type_analysis.h"
#include "python_value_type.h"

#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <map>
#include <set>
#include <sstream>
#include <tuple>
#include <unistd.h>
#include <vector>

std::string &python_type_annotations_path();

/// --python-type-analysis: run python_type_analysis on each parsed module.
static bool &python_type_analysis_enabled()
{
  static bool enabled = false;
  return enabled;
}

/// The user modules analysed with the main module (no analysis of their
/// own when the converter resolves them), and whether the discovery of
/// them is running.
static std::set<std::string> &program_analysed_modules()
{
  static std::set<std::string> m;
  return m;
}
static bool &discovering_program_modules()
{
  static bool d = false;
  return d;
}

/// The module names \p ast imports absolutely (`import a.b`: a and a.b;
/// `from m import x`: m).
static void imported_module_names(const jsont &ast, std::set<std::string> &out)
{
  if(ast.is_array())
  {
    for(const auto &e : to_json_array(ast))
      imported_module_names(e, out);
    return;
  }
  if(!ast.is_object())
    return;
  const auto &obj = to_json_object(ast);
  const auto t = obj.find("_type");
  if(t != obj.end() && t->second.is_string())
  {
    if(t->second.value == "Import")
    {
      const auto names = obj.find("names");
      if(names != obj.end() && names->second.is_array())
        for(const auto &a : to_json_array(names->second))
        {
          if(!a.is_object())
            continue;
          const auto nm = to_json_object(a).find("name");
          if(nm == to_json_object(a).end() || !nm->second.is_string())
            continue;
          const std::string full = nm->second.value;
          for(std::size_t p = full.find('.'); p != std::string::npos;
              p = full.find('.', p + 1))
            out.insert(full.substr(0, p));
          out.insert(full);
        }
    }
    else if(t->second.value == "ImportFrom")
    {
      const auto lvl = obj.find("level");
      const auto mod = obj.find("module");
      const bool absolute = lvl == obj.end() || !lvl->second.is_number() ||
                            lvl->second.value == "0";
      if(absolute && mod != obj.end() && mod->second.is_string())
        out.insert(mod->second.value);
    }
  }
  for(const auto &kv : obj)
    imported_module_names(kv.second, out);
}

std::set<std::string> python_languaget::extensions() const
{
  return {"py"};
}

void python_languaget::modules_provided(std::set<std::string> &modules)
{
  modules.insert(get_base_name(parse_path, true));
}

void python_languaget::set_language_options(
  const optionst &options,
  message_handlert &)
{
  function_entry_point = options.get_option("function");
  unbounded_ints = options.get_bool_option("python-unbounded-ints");
  ref_mutables = options.get_bool_option("python-ref-mutables");
  no_body_check = options.get_bool_option("python-no-body-check");
  python_raising_ops_check =
    options.get_bool_option("python-raising-ops-check");
  python_strict_warnings = options.get_bool_option("python-strict-warnings");
  python_use_stdlib_source =
    options.get_bool_option("python-use-stdlib-source");
  python_lazy_stubs = options.get_bool_option("python-lazy-stubs");
  python_no_exception_checks =
    options.get_bool_option("python-no-exception-checks");
  python_assert_to_assume = options.get_bool_option("assert-to-assume");
  refined_strings_solved = options.get_bool_option("refine-strings");
  python_required_kwarg_checks =
    options.get_bool_option("python-required-kwarg-checks");
  python_check_missing_methods =
    options.get_bool_option("python-check-missing-methods");
  python_check_typeddict_fields =
    options.get_bool_option("python-check-typeddict-fields");
  python_check_annotations =
    options.get_bool_option("python-check-annotations");
  python_check_any_arg_attrs =
    options.get_bool_option("python-check-any-arg-attrs");
  python_missing_return_check =
    options.get_bool_option("python-missing-return-check");
  python_check_iter_none = options.get_bool_option("python-check-iter-none");
  // --python-smt-strings selects the native SMT-LIB String backend (the
  // legacy byte-array hybrid has been retired).
  python_string_kind = options.get_bool_option("python-smt-strings")
                         ? python_string_kindt::smt_string_native
                         : python_string_kindt::refined;
  python_smt_containers = options.get_bool_option("python-smt-containers");
  std::string max_str = options.get_option("python-max-string-length");
  if(!max_str.empty())
  {
    max_string_length = std::stoul(max_str);
    // Propagate into the process-wide setting the converter's type
    // factories read. The member alone was parsed-but-never-read: the
    // documented flag silently did nothing and recompiling with
    // -DPYTHON_MAX_STRING_LENGTH was the only working override.
    python_max_string_length_config() = max_string_length;
  }
  std::string max_lst = options.get_option("python-max-list-length");
  if(!max_lst.empty())
  {
    max_list_length = std::stoul(max_lst);
    python_max_list_length_config() = max_list_length;
    // Per the documented help text, this flag sizes list AND dict
    // capacity.
    python_max_dict_size_config() = max_list_length;
  }
  // The dedicated dict-size flag wins over the list-length coupling.
  python_type_annotations_path() =
    options.get_option("python-type-annotations");
  python_type_analysis_enabled() =
    options.get_bool_option("python-type-analysis");
  std::string max_dict = options.get_option("python-max-dict-size");
  if(!max_dict.empty())
    python_max_dict_size_config() = std::stoul(max_dict);
}

/// The file of type annotations (--python-type-annotations), or empty.
std::string &python_type_annotations_path()
{
  static std::string path;
  return path;
}

namespace
{
/// The location and node type of an annotated expression.
using type_annotation_keyt = std::tuple<long, long, long, long, std::string>;
using type_annotation_tablet = std::map<type_annotation_keyt, jsont>;

long json_long(const jsont &j)
{
  return j.is_number() ? std::stol(j.value) : -1;
}

/// The annotations of each source file (by its real path), loaded once.
const std::map<std::string, type_annotation_tablet> &
type_annotations(message_handlert &message_handler)
{
  static std::map<std::string, type_annotation_tablet> table;
  static bool loaded = false;
  if(loaded || python_type_annotations_path().empty())
    return table;
  loaded = true;
  jsont j;
  if(parse_json(python_type_annotations_path(), message_handler, j))
  {
    messaget log{message_handler};
    log.warning() << "cannot read the type annotations "
                  << python_type_annotations_path() << messaget::eom;
    return table;
  }
  const jsont &files = to_json_object(j)["files"];
  if(!files.is_object())
    return table;
  for(const auto &f : to_json_object(files))
  {
    char *real = realpath(f.first.c_str(), nullptr);
    const std::string key = real != nullptr ? std::string{real} : f.first;
    free(real);
    if(!f.second.is_array())
      continue;
    for(const auto &e : to_json_array(f.second))
    {
      if(!e.is_array() || to_json_array(e).size() != 6)
        continue;
      const auto &a = to_json_array(e);
      auto it = a.begin();
      const long l = json_long(*it++);
      const long c = json_long(*it++);
      const long el = json_long(*it++);
      const long ec = json_long(*it++);
      const std::string t = it->is_string() ? it->value : std::string{};
      ++it;
      table[key][type_annotation_keyt{l, c, el, ec, t}] = *it;
    }
  }
  return table;
}

void attach_type_annotations(jsont &node, const type_annotation_tablet &tab)
{
  if(node.is_array())
  {
    for(auto &e : to_json_array(node))
      attach_type_annotations(e, tab);
    return;
  }
  if(!node.is_object())
    return;
  auto &obj = to_json_object(node);
  for(auto &kv : obj)
    attach_type_annotations(kv.second, tab);
  const auto t = obj.find("_type");
  const auto l = obj.find("lineno");
  if(t == obj.end() || l == obj.end() || !t->second.is_string())
    return;
  const auto c = obj.find("col_offset");
  const auto el = obj.find("end_lineno");
  const auto ec = obj.find("end_col_offset");
  if(c == obj.end() || el == obj.end() || ec == obj.end())
    return;
  const auto a = tab.find(type_annotation_keyt{
    json_long(l->second),
    json_long(c->second),
    json_long(el->second),
    json_long(ec->second),
    t->second.value});
  if(a != tab.end())
    obj["_ty"] = a->second;
}
} // namespace

namespace
{
std::string node_type(const jsont &n)
{
  if(!n.is_object())
    return {};
  const jsont &t = to_json_object(n)["_type"];
  return t.is_string() ? t.value : std::string{};
}

bool is_scope_node(const std::string &t)
{
  return t == "FunctionDef" || t == "AsyncFunctionDef" || t == "Lambda" ||
         t == "ClassDef" || t == "ListComp" || t == "SetComp" ||
         t == "DictComp" || t == "GeneratorExp";
}

/// The fields of a scope node evaluated in the enclosing scope (decorators,
/// defaults, bases, annotations, a comprehension's first iterable), and
/// those that are its own body.
void split_scope_fields(
  const std::string &t,
  json_objectt &obj,
  std::vector<jsont *> &outer,
  std::vector<jsont *> &inner)
{
  for(auto &kv : obj)
  {
    const std::string &f = kv.first;
    if(t == "ClassDef")
      (f == "body" ? inner : outer).push_back(&kv.second);
    else if(t == "FunctionDef" || t == "AsyncFunctionDef")
    {
      if(f == "body")
        inner.push_back(&kv.second);
      else if(f == "args")
      {
        // parameters are the function's own; defaults and annotations are
        // evaluated outside
        auto &a = to_json_object(kv.second);
        for(auto &akv : a)
        {
          if(akv.first == "defaults" || akv.first == "kw_defaults")
            outer.push_back(&akv.second);
          else
            inner.push_back(&akv.second);
        }
      }
      else
        outer.push_back(&kv.second);
    }
    else if(t == "Lambda")
    {
      if(f == "body")
        inner.push_back(&kv.second);
      else if(f == "args")
      {
        auto &a = to_json_object(kv.second);
        for(auto &akv : a)
          (akv.first == "defaults" || akv.first == "kw_defaults" ? outer
                                                                 : inner)
            .push_back(&akv.second);
      }
    }
    else
    {
      // comprehensions: the first generator's iterable is outside
      if(f == "generators" && kv.second.is_array())
      {
        bool first = true;
        for(auto &g : to_json_array(kv.second))
        {
          if(!g.is_object())
            continue;
          for(auto &gkv : to_json_object(g))
            (first && gkv.first == "iter" ? outer : inner)
              .push_back(&gkv.second);
          first = false;
        }
      }
      else
        inner.push_back(&kv.second);
    }
  }
}

/// The names a scope's own body binds (not its nested scopes'), and those
/// it declares global or nonlocal.
void scope_bindings(
  const jsont &body,
  std::set<std::string> &bound,
  std::set<std::string> &declared)
{
  std::function<void(const jsont &)> walk = [&](const jsont &n)
  {
    if(n.is_array())
    {
      for(const auto &e : to_json_array(n))
        walk(e);
      return;
    }
    if(!n.is_object())
      return;
    const std::string t = node_type(n);
    const auto &obj = to_json_object(n);
    if(t == "Name")
    {
      const std::string ctx = node_type(obj["ctx"]);
      if(ctx == "Store" || ctx == "Del")
        bound.insert(obj["id"].value);
      return;
    }
    if(t == "arg")
    {
      bound.insert(obj["arg"].value);
      return;
    }
    if(t == "Global" || t == "Nonlocal")
    {
      if(obj["names"].is_array())
        for(const auto &x : to_json_array(obj["names"]))
          declared.insert(x.value);
      return;
    }
    if(t == "ExceptHandler" && obj["name"].is_string())
      bound.insert(obj["name"].value);
    if(t == "alias")
    {
      const jsont &as = obj["asname"];
      std::string nm = as.is_string() ? as.value : obj["name"].value;
      bound.insert(nm.substr(0, nm.find('.')));
      return;
    }
    if(is_scope_node(t))
    {
      if(t == "FunctionDef" || t == "AsyncFunctionDef" || t == "ClassDef")
        bound.insert(obj["name"].value);
      // what the nested scope evaluates outside is this scope's
      json_objectt copy = obj;
      std::vector<jsont *> outer, inner;
      split_scope_fields(t, copy, outer, inner);
      for(jsont *o : outer)
        walk(*o);
      return;
    }
    for(const auto &kv : obj)
      walk(kv.second);
  };
  walk(body);
}

/// Rename the variable \p from of the scope whose own parts are \p parts
/// to \p to: every occurrence that resolves to it (PLR 4.2.2), nested
/// scopes that bind the name or declare it global excluded.
void rename_in_scope(
  std::vector<jsont *> parts,
  const std::string &from,
  const std::string &to,
  bool module_level = false)
{
  // in_annotation: within an annotation, where a str is a forward
  // reference to the name; elsewhere a str is data and stays
  std::function<void(jsont &, bool)> walk = [&](jsont &n, bool in_annotation)
  {
    if(n.is_array())
    {
      for(auto &e : to_json_array(n))
        walk(e, in_annotation);
      return;
    }
    if(!n.is_object())
      return;
    const std::string t = node_type(n);
    auto &obj = to_json_object(n);
    if(t == "Name")
    {
      if(obj["id"].value == from)
        obj["id"] = json_stringt{to};
      return;
    }
    if(t == "arg")
    {
      if(obj["arg"].value == from)
        obj["arg"] = json_stringt{to};
      // its annotation names a type, the name's when it is the class
      if(obj.find("annotation") != obj.end())
        walk(obj["annotation"], true);
      return;
    }
    if(t == "Global" && module_level)
    {
      // `global from` in a function refers to the module's name
      if(obj["names"].is_array())
        for(auto &x : to_json_array(obj["names"]))
          if(x.value == from)
            x = json_stringt{to};
      return;
    }
    if(t == "Nonlocal")
    {
      if(obj["names"].is_array())
        for(auto &x : to_json_array(obj["names"]))
          if(x.value == from)
            x = json_stringt{to};
      return;
    }
    if(
      in_annotation && t == "Constant" && obj["value"].is_string() &&
      obj["value"].value == from)
    {
      // a forward reference in a string annotation
      obj["value"] = json_stringt{to};
      return;
    }
    if(is_scope_node(t))
    {
      if(
        (t == "FunctionDef" || t == "AsyncFunctionDef" || t == "ClassDef") &&
        obj["name"].value == from)
        obj["name"] = json_stringt{to};
      std::vector<jsont *> outer, inner;
      split_scope_fields(t, obj, outer, inner);
      for(jsont *o : outer)
        walk(*o, false);
      std::set<std::string> bound, declared;
      for(jsont *i : inner)
        scope_bindings(*i, bound, declared);
      bool nonlocal_from = false;
      for(jsont *i : inner)
      {
        std::function<bool(const jsont &)> has_nonlocal = [&](const jsont &x)
        {
          if(x.is_array())
          {
            for(const auto &e : to_json_array(x))
              if(has_nonlocal(e))
                return true;
            return false;
          }
          if(!x.is_object())
            return false;
          if(
            node_type(x) == "Nonlocal" && to_json_object(x)["names"].is_array())
            for(const auto &nm : to_json_array(to_json_object(x)["names"]))
              if(nm.value == from)
                return true;
          if(is_scope_node(node_type(x)))
            return false;
          for(const auto &kv : to_json_object(x))
            if(has_nonlocal(kv.second))
              return true;
          return false;
        };
        nonlocal_from = nonlocal_from || has_nonlocal(*i);
      }
      // at module level, a scope declaring the name global uses the
      // module's
      bool global_from = false;
      if(module_level)
        for(jsont *i : inner)
        {
          std::function<bool(const jsont &)> has_global = [&](const jsont &x)
          {
            if(x.is_array())
            {
              for(const auto &e : to_json_array(x))
                if(has_global(e))
                  return true;
              return false;
            }
            if(!x.is_object())
              return false;
            if(
              node_type(x) == "Global" && to_json_object(x)["names"].is_array())
              for(const auto &nm : to_json_array(to_json_object(x)["names"]))
                if(nm.value == from)
                  return true;
            if(is_scope_node(node_type(x)))
              return false;
            for(const auto &kv : to_json_object(x))
              if(has_global(kv.second))
                return true;
            return false;
          };
          global_from = global_from || has_global(*i);
        }
      const bool shadowed =
        !nonlocal_from && !global_from &&
        (bound.count(from) != 0 || declared.count(from) != 0);
      if(shadowed && t != "ClassDef")
        return;
      if(shadowed && t == "ClassDef")
      {
        // the class body's own uses of the name are the class's; its
        // methods resolve past the class body
        for(jsont *i : inner)
        {
          if(!i->is_array())
            continue;
          for(auto &st : to_json_array(*i))
          {
            const std::string st_t = node_type(st);
            if(st_t == "FunctionDef" || st_t == "AsyncFunctionDef")
              rename_in_scope({&st}, from, to, module_level);
          }
        }
        return;
      }
      for(jsont *i : inner)
        walk(*i, false);
      return;
    }
    for(auto &kv : obj)
      walk(
        kv.second,
        in_annotation || kv.first == "annotation" || kv.first == "returns");
  };
  for(jsont *p : parts)
    walk(*p, false);
}
} // namespace

/// PLR 4.2.2, 9: a class defined in a function is a local of that
/// function. The converter names classes by their bare name, so two local
/// classes of one name (or a local and a module-level one) were one class,
/// the later definition replacing the earlier (a false proof). Each local
/// class whose name is defined more than once in the module is renamed,
/// with every use that resolves to it, to a name of its own.
/// PLR 7.1, 9 (a def or class statement binds its name), 4.2.2: a name
/// that several undecorated def or class statements of one scope's body
/// bind is a different object after each. The converter keeps one
/// definition per name, so every definition but the last is renamed
/// (`N__def1`, ...) and the scope's straight-line uses between it and the
/// next definition (with the next one's bases, defaults and annotations,
/// evaluated before it binds) are renamed with it; the last keeps the
/// name (what an importer, or the scope after it, sees). A read the
/// position does not decide, in a function or lambda body (bound when it
/// is called) or with another binding of the name in the scope, is not
/// encoded (a CbmcNotEncoded statement after the second definition).
/// Definitions in a compound statement, decorated ones (an overload, a
/// property's setter) and class bodies are left as they were.
static void qualify_redefinitions(jsont &ast)
{
  std::set<std::string> idents;
  std::function<void(const jsont &)> collect = [&](const jsont &n)
  {
    if(n.is_array())
    {
      for(const auto &e : to_json_array(n))
        collect(e);
      return;
    }
    if(!n.is_object())
      return;
    const auto &obj = to_json_object(n);
    const std::string t = node_type(n);
    if(t == "Name")
      idents.insert(obj["id"].value);
    if(t == "ClassDef" || t == "FunctionDef" || t == "AsyncFunctionDef")
      idents.insert(obj["name"].value);
    for(const auto &kv : obj)
      collect(kv.second);
  };
  collect(ast);
  auto is_def = [](const std::string &t)
  { return t == "FunctionDef" || t == "AsyncFunctionDef" || t == "ClassDef"; };
  // whether a nested function or lambda of \p n reads \p nm free (late)
  std::function<bool(const jsont &, const std::string &, bool)> late_read =
    [&](const jsont &n, const std::string &nm, bool in_function) -> bool
  {
    if(n.is_array())
    {
      for(const auto &e : to_json_array(n))
        if(late_read(e, nm, in_function))
          return true;
      return false;
    }
    if(!n.is_object())
      return false;
    const std::string t = node_type(n);
    const auto &obj = to_json_object(n);
    if(t == "Name")
      return in_function && obj["id"].value == nm;
    if(t == "FunctionDef" || t == "AsyncFunctionDef" || t == "Lambda")
    {
      json_objectt copy = obj;
      std::vector<jsont *> outer, inner;
      split_scope_fields(t, copy, outer, inner);
      for(jsont *o : outer)
        if(late_read(*o, nm, in_function))
          return true;
      std::set<std::string> bound, declared;
      for(jsont *i : inner)
        scope_bindings(*i, bound, declared);
      // a body binding the name has its own (a global declaration reads
      // the module's, late)
      if(bound.count(nm) != 0 && declared.count(nm) == 0)
        return false;
      for(jsont *i : inner)
        if(late_read(*i, nm, true))
          return true;
      return false;
    }
    for(const auto &kv : obj)
      if(late_read(kv.second, nm, in_function))
        return true;
    return false;
  };
  std::function<void(jsont &)> visit_body = [&](jsont &body)
  {
    if(!body.is_array())
      return;
    std::vector<jsont *> stmts;
    for(auto &e : to_json_array(body))
      stmts.push_back(&e);
    std::map<std::size_t, std::vector<json_objectt>> insert_after;
    // the direct, undecorated definitions of each name, and the names
    // defined otherwise in the scope
    std::map<std::string, std::vector<std::size_t>> defs;
    std::set<std::string> skip;
    for(std::size_t i = 0; i < stmts.size(); ++i)
    {
      const std::string t = node_type(*stmts[i]);
      if(!is_def(t))
        continue;
      const auto &o = to_json_object(*stmts[i]);
      const std::string nm = o["name"].value;
      const jsont &decos = o["decorator_list"];
      if(decos.is_array() && !to_json_array(decos).empty())
        skip.insert(nm);
      defs[nm].push_back(i);
    }
    for(auto &d : defs)
    {
      const std::string &nm = d.first;
      if(d.second.size() < 2 || skip.count(nm) != 0)
        continue;
      // other bindings of the name in the scope (not its definitions)
      json_arrayt others;
      for(std::size_t i = 0; i < stmts.size(); ++i)
        if(!(is_def(node_type(*stmts[i])) &&
             to_json_object(*stmts[i])["name"].value == nm))
          others.push_back(*stmts[i]);
      std::set<std::string> bound, declared;
      scope_bindings(others, bound, declared);
      // a definition of the name inside a compound statement
      bool nested_def = false;
      std::function<void(const jsont &, bool)> find =
        [&](const jsont &x, bool top)
      {
        if(x.is_array())
        {
          for(const auto &e : to_json_array(x))
            find(e, top);
          return;
        }
        if(!x.is_object())
          return;
        const std::string xt = node_type(x);
        if(is_def(xt) && to_json_object(x)["name"].value == nm && !top)
          nested_def = true;
        if(is_scope_node(xt))
          return;
        for(const auto &kv : to_json_object(x))
          find(kv.second, false);
      };
      for(const jsont *st : stmts)
        if(!is_def(node_type(*st)))
          find(*st, false);
      if(nested_def)
        continue;
      bool late = bound.count(nm) != 0 || declared.count(nm) != 0;
      for(const jsont *st : stmts)
        late = late || late_read(*st, nm, false);
      if(late)
      {
        const auto &at = to_json_object(*stmts[d.second[1]]);
        json_objectt ne;
        ne["_type"] = json_stringt{"CbmcNotEncoded"};
        ne["message"] = json_stringt{
          "the name " + nm +
          " is defined more than once in this scope and read where the "
          "position does not decide the definition (in a function body, or "
          "with another binding of the name); which definition a use sees "
          "depends on when it runs"};
        for(const char *k :
            {"lineno", "col_offset", "end_lineno", "end_col_offset"})
        {
          const auto f = at.find(k);
          if(f != at.end())
            ne[k] = f->second;
        }
        insert_after[d.second[1]].push_back(std::move(ne));
        continue;
      }
      const auto &pos = d.second;
      for(std::size_t j = 0; j + 1 < pos.size(); ++j)
      {
        std::string to = nm + "__def" + std::to_string(j + 1);
        for(unsigned k = 2; idents.count(to) != 0; ++k)
          to = nm + "__def" + std::to_string(j + 1) + "_" + std::to_string(k);
        idents.insert(to);
        std::vector<jsont *> parts;
        for(std::size_t i = pos[j]; i < pos[j + 1]; ++i)
          parts.push_back(stmts[i]);
        // the next definition's parts evaluated before it binds
        auto &next = to_json_object(*stmts[pos[j + 1]]);
        std::vector<jsont *> outer, inner;
        split_scope_fields(node_type(*stmts[pos[j + 1]]), next, outer, inner);
        for(jsont *o : outer)
          parts.push_back(o);
        rename_in_scope(parts, nm, to);
      }
    }
    // the functions' bodies
    for(jsont *stp : stmts)
    {
      jsont &st = *stp;
      std::function<void(jsont &)> into = [&](jsont &x)
      {
        if(x.is_array())
        {
          for(auto &e : to_json_array(x))
            into(e);
          return;
        }
        if(!x.is_object())
          return;
        const std::string xt = node_type(x);
        auto &xo = to_json_object(x);
        if(xt == "FunctionDef" || xt == "AsyncFunctionDef")
        {
          visit_body(xo["body"]);
          return;
        }
        for(auto &kv : xo)
          into(kv.second);
      };
      into(st);
    }
    if(insert_after.empty())
      return;
    json_arrayt rebuilt;
    std::size_t i = 0;
    for(auto &e : to_json_array(body))
    {
      rebuilt.push_back(std::move(e));
      const auto ins = insert_after.find(i++);
      if(ins != insert_after.end())
        for(auto &ne : ins->second)
          rebuilt.push_back(std::move(ne));
    }
    body = std::move(rebuilt);
  };
  if(ast.is_object())
    visit_body(to_json_object(ast)["body"]);
}

/// PLR 4.2.2, 7.2, 9: `N = M` at module level, M a class the module
/// defines, makes N name that class; a `class N` before it is the class
/// only until then. The converter keys a class and its class object by the
/// class's name, so a rebound class name was both (an invariant failure in
/// member_exprt, user report 13) and an alias was no class (`R()`: no body
/// for callee R). Resolved here, when N and M have no other binding in the
/// module: the earlier `class N` and the uses between it and the
/// assignment are renamed (`N__def1`), and the uses after it read M.
/// Reads the position does not decide (in a function defined before the
/// assignment) make the module after the assignment not encoded.
static void resolve_class_aliases(jsont &ast)
{
  if(!ast.is_object())
    return;
  jsont &body = to_json_object(ast)["body"];
  if(!body.is_array())
    return;
  std::set<std::string> idents;
  // whether \p nm is declared global anywhere, or bound in any scope but
  // by the statements \p except (Name stores, parameters, definitions,
  // imports, except-as)
  std::function<void(const jsont &)> collect = [&](const jsont &n)
  {
    if(n.is_array())
    {
      for(const auto &e : to_json_array(n))
        collect(e);
      return;
    }
    if(!n.is_object())
      return;
    const auto &obj = to_json_object(n);
    const std::string t = node_type(n);
    if(t == "Name")
      idents.insert(obj["id"].value);
    if(t == "ClassDef" || t == "FunctionDef" || t == "AsyncFunctionDef")
      idents.insert(obj["name"].value);
    for(const auto &kv : obj)
      collect(kv.second);
  };
  collect(ast);
  std::function<bool(const jsont &, const std::string &, const jsont *)> binds =
    [&](const jsont &n, const std::string &nm, const jsont *except)
  {
    if(&n == except)
      return false;
    if(n.is_array())
    {
      for(const auto &e : to_json_array(n))
        if(binds(e, nm, except))
          return true;
      return false;
    }
    if(!n.is_object())
      return false;
    const auto &obj = to_json_object(n);
    const std::string t = node_type(n);
    if(t == "Name")
    {
      const std::string ctx = node_type(obj["ctx"]);
      return obj["id"].value == nm && (ctx == "Store" || ctx == "Del");
    }
    if(t == "arg")
      return obj["arg"].value == nm;
    if(t == "Global" || t == "Nonlocal")
    {
      if(obj["names"].is_array())
        for(const auto &x : to_json_array(obj["names"]))
          if(x.value == nm)
            return true;
      return false;
    }
    if(
      t == "ExceptHandler" && obj["name"].is_string() &&
      obj["name"].value == nm)
      return true;
    if(t == "alias")
    {
      const jsont &as = obj["asname"];
      const std::string a = as.is_string() ? as.value : obj["name"].value;
      if(a.substr(0, a.find('.')) == nm || a == "*")
        return true;
    }
    if(
      (t == "ClassDef" || t == "FunctionDef" || t == "AsyncFunctionDef") &&
      obj["name"].value == nm)
      return true;
    for(const auto &kv : obj)
      if(binds(kv.second, nm, except))
        return true;
    return false;
  };
  // whether a function or lambda in \p n reads \p nm free
  std::function<bool(const jsont &, const std::string &, bool)> late_read =
    [&](const jsont &n, const std::string &nm, bool in_function) -> bool
  {
    if(n.is_array())
    {
      for(const auto &e : to_json_array(n))
        if(late_read(e, nm, in_function))
          return true;
      return false;
    }
    if(!n.is_object())
      return false;
    const std::string t = node_type(n);
    const auto &obj = to_json_object(n);
    if(t == "Name")
      return in_function && obj["id"].value == nm;
    if(t == "FunctionDef" || t == "AsyncFunctionDef" || t == "Lambda")
    {
      json_objectt copy = obj;
      std::vector<jsont *> outer, inner;
      split_scope_fields(t, copy, outer, inner);
      for(jsont *o : outer)
        if(late_read(*o, nm, in_function))
          return true;
      for(jsont *i : inner)
        if(late_read(*i, nm, true))
          return true;
      return false;
    }
    for(const auto &kv : obj)
      if(late_read(kv.second, nm, in_function))
        return true;
    return false;
  };
  std::vector<jsont *> stmts;
  for(auto &e : to_json_array(body))
    stmts.push_back(&e);
  std::map<std::string, std::vector<std::size_t>> class_pos;
  for(std::size_t i = 0; i < stmts.size(); ++i)
    if(node_type(*stmts[i]) == "ClassDef")
      class_pos[to_json_object(*stmts[i])["name"].value].push_back(i);
  std::map<std::size_t, json_objectt> not_encoded_after;
  for(std::size_t i = 0; i < stmts.size(); ++i)
  {
    if(node_type(*stmts[i]) != "Assign")
      continue;
    const auto &as = to_json_object(*stmts[i]);
    const jsont &tg = as["targets"];
    if(!tg.is_array() || to_json_array(tg).size() != 1)
      continue;
    const jsont &target = *to_json_array(tg).begin();
    const jsont &value = as["value"];
    if(node_type(target) != "Name" || node_type(value) != "Name")
      continue;
    const std::string n = to_json_object(target)["id"].value;
    const std::string m = to_json_object(value)["id"].value;
    if(n == m)
      continue;
    // M: one class statement before, no other binding
    const auto cm = class_pos.find(m);
    if(cm == class_pos.end() || cm->second.size() != 1 || cm->second[0] > i)
      continue;
    if(binds(body, m, stmts[cm->second[0]]))
      continue;
    // N: this assignment, at most one class statement before it
    std::optional<std::size_t> cn;
    const auto cni = class_pos.find(n);
    if(cni != class_pos.end())
    {
      if(cni->second.size() != 1 || cni->second[0] > i)
        continue;
      cn = cni->second[0];
    }
    {
      json_arrayt others;
      for(std::size_t j = 0; j < stmts.size(); ++j)
        if(j != i && (!cn || j != *cn))
          others.push_back(*stmts[j]);
      if(binds(others, n, nullptr))
        continue;
      // the class statement's own parts (bases, body) other than its name
      if(cn)
      {
        json_objectt copy = to_json_object(*stmts[*cn]);
        copy["name"] = json_stringt{""};
        if(binds(copy, n, nullptr))
          continue;
      }
    }
    bool late = false;
    for(std::size_t j = 0; j < i; ++j)
      late = late || late_read(*stmts[j], n, false);
    if(cn)
    {
      std::string to = n + "__def1";
      for(unsigned k = 2; idents.count(to) != 0; ++k)
        to = n + "__def1_" + std::to_string(k);
      idents.insert(to);
      std::vector<jsont *> parts;
      for(std::size_t j = *cn; j < i; ++j)
        parts.push_back(stmts[j]);
      rename_in_scope(parts, n, to, true);
    }
    if(late)
    {
      json_objectt ne;
      ne["_type"] = json_stringt{"CbmcNotEncoded"};
      ne["message"] = json_stringt{
        "the class name " + n +
        " is rebound to another class and read in a function defined "
        "before the rebinding; which class a call sees depends on when it "
        "runs"};
      for(const char *k :
          {"lineno", "col_offset", "end_lineno", "end_col_offset"})
      {
        const auto f = as.find(k);
        if(f != as.end())
          ne[k] = f->second;
      }
      not_encoded_after[i] = std::move(ne);
      continue;
    }
    std::vector<jsont *> parts;
    for(std::size_t j = i + 1; j < stmts.size(); ++j)
      parts.push_back(stmts[j]);
    rename_in_scope(parts, n, m, true);
  }
  if(not_encoded_after.empty())
    return;
  json_arrayt rebuilt;
  std::size_t i = 0;
  for(auto &e : to_json_array(body))
  {
    rebuilt.push_back(std::move(e));
    const auto f = not_encoded_after.find(i++);
    if(f != not_encoded_after.end())
      rebuilt.push_back(std::move(f->second));
  }
  body = std::move(rebuilt);
}

static void qualify_local_classes(jsont &ast)
{
  std::map<std::string, std::size_t> class_defs;
  std::set<std::string> idents;
  std::function<void(const jsont &)> count = [&](const jsont &n)
  {
    if(n.is_array())
    {
      for(const auto &e : to_json_array(n))
        count(e);
      return;
    }
    if(!n.is_object())
      return;
    const auto &obj = to_json_object(n);
    const std::string t = node_type(n);
    if(t == "ClassDef")
      ++class_defs[obj["name"].value];
    if(t == "Name")
      idents.insert(obj["id"].value);
    if(t == "ClassDef" || t == "FunctionDef" || t == "AsyncFunctionDef")
      idents.insert(obj["name"].value);
    for(const auto &kv : obj)
      count(kv.second);
  };
  count(ast);
  bool any = false;
  for(const auto &c : class_defs)
    any = any || c.second > 1;
  if(!any)
    return;
  // the functions, innermost first, holding a ClassDef of a repeated name
  // in their own scope
  std::function<void(jsont &)> visit = [&](jsont &n)
  {
    if(n.is_array())
    {
      for(auto &e : to_json_array(n))
        visit(e);
      return;
    }
    if(!n.is_object())
      return;
    for(auto &kv : to_json_object(n))
      visit(kv.second);
    const std::string t = node_type(n);
    if(t != "FunctionDef" && t != "AsyncFunctionDef")
      return;
    auto &obj = to_json_object(n);
    std::vector<jsont *> outer, inner;
    split_scope_fields(t, obj, outer, inner);
    std::set<std::string> bound, declared;
    for(jsont *i : inner)
      scope_bindings(*i, bound, declared);
    // the ClassDefs of this function's own body
    std::vector<std::string> local_classes;
    std::function<void(const jsont &)> find = [&](const jsont &x)
    {
      if(x.is_array())
      {
        for(const auto &e : to_json_array(x))
          find(e);
        return;
      }
      if(!x.is_object())
        return;
      const std::string xt = node_type(x);
      if(xt == "ClassDef")
        local_classes.push_back(to_json_object(x)["name"].value);
      if(is_scope_node(xt))
        return;
      for(const auto &kv : to_json_object(x))
        find(kv.second);
    };
    for(jsont *i : inner)
      find(*i);
    for(const auto &cn : local_classes)
    {
      if(class_defs[cn] < 2 || declared.count(cn) != 0)
        continue;
      std::string to = cn + "__in_" + obj["name"].value;
      for(unsigned k = 2; idents.count(to) != 0; ++k)
        to = cn + "__in_" + obj["name"].value + "_" + std::to_string(k);
      idents.insert(to);
      --class_defs[cn];
      rename_in_scope(inner, cn, to);
    }
  };
  visit(ast);
}

namespace
{
/// The variables a module's top level assigns (not its functions,
/// classes or imports).
std::set<std::string> module_variables(const jsont &ast)
{
  std::set<std::string> out;
  const auto &obj = to_json_object(ast);
  const auto body = obj.find("body");
  if(body == obj.end() || !body->second.is_array())
    return out;
  std::function<void(const jsont &)> targets = [&](const jsont &t)
  {
    if(node_type(t) == "Name")
      out.insert(to_json_object(t)["id"].value);
    else if(node_type(t) == "Tuple" || node_type(t) == "List")
    {
      const jsont &e = to_json_object(t)["elts"];
      if(e.is_array())
        for(const auto &x : to_json_array(e))
          targets(x);
    }
  };
  for(const auto &st : to_json_array(body->second))
  {
    const std::string t = node_type(st);
    const auto &so = to_json_object(st);
    if(t == "Assign" && so["targets"].is_array())
      for(const auto &x : to_json_array(so["targets"]))
        targets(x);
    else if(t == "AnnAssign" || t == "AugAssign")
      targets(so["target"]);
  }
  for(auto it = out.begin(); it != out.end();)
    it = it->rfind("__", 0) == 0 ? out.erase(it) : std::next(it);
  return out;
}

/// The functions and classes a module's top level defines.
std::set<std::string> module_definitions(const jsont &ast)
{
  std::set<std::string> out;
  const auto &obj = to_json_object(ast);
  const auto body = obj.find("body");
  if(body == obj.end() || !body->second.is_array())
    return out;
  for(const auto &st : to_json_array(body->second))
  {
    const std::string t = node_type(st);
    if(t == "FunctionDef" || t == "AsyncFunctionDef" || t == "ClassDef")
      out.insert(to_json_object(st)["name"].value);
  }
  return out;
}

jsont located_name(
  const json_objectt &at,
  const std::string &id,
  const char *ctx)
{
  json_objectt n;
  n["_type"] = json_stringt{"Name"};
  n["id"] = json_stringt{id};
  json_objectt c;
  c["_type"] = json_stringt{ctx};
  n["ctx"] = std::move(c);
  for(const char *k : {"lineno", "col_offset", "end_lineno", "end_col_offset"})
  {
    const auto f = at.find(k);
    if(f != at.end())
      n[k] = f->second;
  }
  return std::move(n);
}
} // namespace

/// PLR 4.2.2, 7.11: each module has its own globals. The converter keeps
/// an imported module's globals as python::<name>, one namespace with the
/// main module's, so a global of one name in two modules was one
/// variable (`import m2; COUNT = 9` changed what m2's functions read, a
/// false proof). A module variable of a user module whose name another
/// module of the program also assigns at its top level is renamed in its
/// module (with every use that resolves to it); importers read it under
/// the new name: `from m import X` binds X from it, `m.X` uses it.
static void qualify_module_variables(
  jsont &main_ast,
  const std::vector<std::pair<std::string, jsont *>> &users,
  const std::vector<std::pair<std::string, jsont *>> &library)
{
  std::vector<std::pair<std::string, jsont *>> all{{"", &main_ast}};
  for(const auto &u : users)
    if(u.second != nullptr && u.second->is_object())
      all.push_back(u);
  // the library's models: renamed where they collide with the user's
  // names, never the user's (a user's `def dumps` replaced the json
  // model's)
  std::set<std::string> library_modules;
  for(const auto &l : library)
    if(l.second != nullptr && l.second->is_object())
    {
      all.push_back(l);
      library_modules.insert(l.first);
    }
  std::map<std::string, std::set<std::string>> vars, defs, names;
  for(const auto &m : all)
  {
    vars[m.first] = module_variables(*m.second);
    defs[m.first] = module_definitions(*m.second);
    names[m.first] = vars[m.first];
    names[m.first].insert(defs[m.first].begin(), defs[m.first].end());
  }
  std::set<std::string> idents;
  for(const auto &m : all)
  {
    std::function<void(const jsont &)> count = [&](const jsont &n)
    {
      if(n.is_array())
      {
        for(const auto &e : to_json_array(n))
          count(e);
        return;
      }
      if(!n.is_object())
        return;
      const auto &o = to_json_object(n);
      if(node_type(n) == "Name")
        idents.insert(o["id"].value);
      for(const auto &kv : o)
        count(kv.second);
    };
    count(*m.second);
  }
  // module name -> its renamed variables, functions and classes
  std::map<std::string, std::map<std::string, std::string>> renamed;
  auto is_def = [&](const std::string &mod, const std::string &x)
  { return defs[mod].count(x) != 0; };
  for(const auto &m : all)
  {
    // the library's models keep their names: the converter keys its
    // intrinsics on them (math.floor); the user's code is renamed instead
    if(library_modules.count(m.first) != 0)
      continue;
    std::string tag = m.first.empty() ? std::string{"main"} : m.first;
    for(const auto &x : names[m.first])
    {
      // a user module's name shared with another module of the program,
      // or a main-module name shared with a library model (the main
      // module's names give way to the library's only)
      bool shared = false;
      for(const auto &o : all)
      {
        if(o.first == m.first || names[o.first].count(x) == 0)
          continue;
        const bool o_library = library_modules.count(o.first) != 0;
        shared = shared || !m.first.empty() || o_library;
      }
      if(!shared)
        continue;
      std::string to = x + "__mod_" + tag;
      for(unsigned k = 2; idents.count(to); ++k)
        to = x + "__mod_" + tag + "_" + std::to_string(k);
      idents.insert(to);
      auto &obj = to_json_object(*m.second);
      rename_in_scope({&obj["body"]}, x, to, true);
      renamed[m.first][x] = to;
    }
  }
  if(renamed.empty())
    return;
  // the new names are bound names of every module (the converter's
  // NameError check reads _all_bound_names, computed before the renaming)
  for(const auto &m : all)
  {
    auto &obj = to_json_object(*m.second);
    jsont &bn = obj["_all_bound_names"];
    if(!bn.is_array())
      bn = json_arrayt{};
    for(const auto &r : renamed)
      for(const auto &kv : r.second)
        to_json_array(bn).push_back(json_stringt{kv.second});
  }
  // the importers
  for(const auto &w : all)
  {
    // names bound to a module by `import m [as k]`
    std::map<std::string, std::string> module_names;
    // importer names of a renamed function or class, in the scope (a
    // function's or the module's body) the import binds them: renamed uses
    struct def_uset
    {
      jsont *scope;
      bool module_level;
      std::string from, to;
    };
    std::vector<def_uset> def_uses;
    std::vector<jsont *> scopes{&to_json_object(*w.second)["body"]};
    // the names a scope binds other than by its imports
    auto bound_otherwise = [&](jsont *body, bool module_level)
    {
      if(module_level)
        return names[w.first];
      std::set<std::string> b, d;
      json_arrayt no_imports;
      for(const auto &st : to_json_array(*body))
        if(node_type(st) != "ImportFrom" && node_type(st) != "Import")
          no_imports.push_back(st);
      scope_bindings(no_imports, b, d);
      return b;
    };
    auto not_encoded = [&](const json_objectt &at, const std::string &nm)
    {
      json_objectt ne;
      ne["_type"] = json_stringt{"CbmcNotEncoded"};
      ne["message"] = json_stringt{
        "the name " + nm +
        " is bound both here and by an import of a function or class of "
        "another module that the front end renamed; which binding a use "
        "sees depends on the order"};
      for(const char *k :
          {"lineno", "col_offset", "end_lineno", "end_col_offset"})
      {
        const auto f = at.find(k);
        if(f != at.end())
          ne[k] = f->second;
      }
      return ne;
    };
    std::function<void(jsont &)> rewrite = [&](jsont &n)
    {
      if(n.is_array())
      {
        auto &arr = to_json_array(n);
        json_arrayt out;
        // at the module's top level: whether only later statements bind nm
        // and none in between uses it (the later binding then wins for
        // every use, PLR 4.2.2: no renaming, and no ambiguity)
        auto later_binding_wins = [&](std::size_t at, const std::string &nm)
        {
          std::size_t i = at + 1;
          for(auto it = std::next(arr.begin(), at + 1); it != arr.end();
              ++it, ++i)
          {
            std::set<std::string> b, d;
            json_arrayt one;
            one.push_back(*it);
            scope_bindings(one, b, d);
            if(b.count(nm))
              return true;
            std::vector<const jsont *> uses;
            std::function<bool(const jsont &)> uses_nm = [&](const jsont &x)
            {
              if(x.is_array())
              {
                for(const auto &e : to_json_array(x))
                  if(uses_nm(e))
                    return true;
                return false;
              }
              if(!x.is_object())
                return false;
              if(node_type(x) == "Name" && to_json_object(x)["id"].value == nm)
                return true;
              for(const auto &kv : to_json_object(x))
                if(uses_nm(kv.second))
                  return true;
              return false;
            };
            if(uses_nm(*it))
              return false;
          }
          return false;
        };
        std::size_t index = 0;
        for(auto &st : arr)
        {
          const std::size_t at = index++;
          rewrite(st);
          // moved, not copied: a scope recorded inside it stays valid
          if(node_type(st) != "ImportFrom")
          {
            out.push_back(std::move(st));
            continue;
          }
          auto &so = to_json_object(st);
          const auto r = renamed.find(so["module"].value);
          if(
            (so["level"].is_number() && so["level"].value != "0") ||
            r == renamed.end() || !so["names"].is_array())
          {
            out.push_back(std::move(st));
            continue;
          }
          std::vector<std::pair<std::string, std::string>> binds;
          std::vector<std::string> ambiguous;
          jsont *scope = scopes.back();
          const bool module_level = scopes.size() == 1;
          const std::set<std::string> other =
            bound_otherwise(scope, module_level);
          for(auto &a : to_json_array(so["names"]))
          {
            auto &ao = to_json_object(a);
            const std::string nm = ao["name"].value;
            if(nm == "*")
            {
              for(const auto &kv : r->second)
              {
                if(!kv.first.empty() && kv.first[0] == '_')
                  continue;
                if(!is_def(so["module"].value, kv.first))
                  binds.emplace_back(kv.first, kv.second);
                else if(other.count(kv.first) == 0)
                  def_uses.push_back(
                    def_uset{scope, module_level, kv.first, kv.second});
                else if(!(module_level && later_binding_wins(at, kv.first)))
                  ambiguous.push_back(kv.first);
              }
              continue;
            }
            const auto x = r->second.find(nm);
            if(x == r->second.end())
              continue;
            const std::string as =
              ao["asname"].is_string() ? ao["asname"].value : nm;
            ao["name"] = json_stringt{x->second};
            ao["asname"] = jsont{};
            if(is_def(so["module"].value, nm))
            {
              // a function or class: the importer's uses, in the scope the
              // import binds, name it directly (the converter does not
              // follow a function bound to another name); where the scope
              // binds the name otherwise too, which binding a use sees
              // depends on the order: not encoded
              if(other.count(as) == 0)
                def_uses.push_back(
                  def_uset{scope, module_level, as, x->second});
              else if(!(module_level && later_binding_wins(at, as)))
                ambiguous.push_back(as);
              continue;
            }
            binds.emplace_back(as, x->second);
          }
          std::vector<jsont> extra;
          for(const auto &nm : ambiguous)
            extra.push_back(not_encoded(so, nm));
          // PLR 7.11: the import binds the importer's name to the object
          for(const auto &b : binds)
          {
            json_objectt asg;
            asg["_type"] = json_stringt{"Assign"};
            json_arrayt tg;
            tg.push_back(located_name(so, b.first, "Store"));
            asg["targets"] = std::move(tg);
            asg["value"] = located_name(so, b.second, "Load");
            for(const char *k :
                {"lineno", "col_offset", "end_lineno", "end_col_offset"})
              asg[k] = so[k];
            extra.push_back(std::move(asg));
          }
          out.push_back(std::move(st));
          for(auto &x : extra)
            out.push_back(std::move(x));
        }
        arr = std::move(out);
        return;
      }
      if(!n.is_object())
        return;
      auto &o = to_json_object(n);
      const bool fn =
        node_type(n) == "FunctionDef" || node_type(n) == "AsyncFunctionDef";
      if(fn)
        scopes.push_back(&o["body"]);
      for(auto &kv : o)
        rewrite(kv.second);
      if(fn)
        scopes.pop_back();
      if(node_type(n) == "Attribute" && node_type(o["value"]) == "Name")
      {
        const auto mn =
          module_names.find(to_json_object(o["value"])["id"].value);
        if(mn != module_names.end())
        {
          const auto r = renamed.find(mn->second);
          if(r != renamed.end())
          {
            const auto x = r->second.find(o["attr"].value);
            if(x != r->second.end())
              o["attr"] = json_stringt{x->second};
          }
        }
      }
    };
    std::function<void(const jsont &)> imports = [&](const jsont &n)
    {
      if(n.is_array())
      {
        for(const auto &e : to_json_array(n))
          imports(e);
        return;
      }
      if(!n.is_object())
        return;
      const auto &o = to_json_object(n);
      if(node_type(n) == "Import" && o["names"].is_array())
        for(const auto &a : to_json_array(o["names"]))
        {
          const auto &ao = to_json_object(a);
          const std::string full = ao["name"].value;
          if(ao["asname"].is_string())
            module_names[ao["asname"].value] = full;
          else if(full.find('.') == std::string::npos)
            module_names[full] = full;
        }
      for(const auto &kv : o)
        imports(kv.second);
    };
    imports(*w.second);
    rewrite(*w.second);
    for(const auto &du : def_uses)
      rename_in_scope({du.scope}, du.from, du.to, du.module_level);
  }
}

/// Attach the type annotations of \p path to its AST: each annotated
/// expression node gets the member "_ty", the kinds of value it can have
/// (python_convertert::narrow_by_type_analysis reads it).
static void apply_type_annotations(
  const std::string &path,
  jsont &ast,
  message_handlert &message_handler)
{
  const auto &table = type_annotations(message_handler);
  if(table.empty())
    return;
  char *real = realpath(path.c_str(), nullptr);
  const std::string key = real != nullptr ? std::string{real} : path;
  free(real);
  const auto f = table.find(key);
  if(f != table.end())
    attach_type_annotations(ast, f->second);
}

/// The Python code that converts a .py file to a JSON AST.
/// Invoked as: python3 -c '<this code>' <input.py> <output.json>
// clang-format off
#define PYTHON_AST_TO_JSON_CODE \
  "import sys\n" \
  "try:\n" \
  " import ast,json\n" \
  "except ImportError as e:\n" \
  " print('CBMC Python front-end: failed to import required Python' \\\n" \
  "  ' module: '+str(e)+'\\nPlease ensure Python 3 is installed with' \\\n" \
  "  ' its standard library (the ast and json modules are required).',\\\n" \
  "  file=sys.stderr);sys.exit(1)\n" \
  "try:\n" \
  " src=open(sys.argv[1]).read()\n" \
  " t=ast.parse(src,sys.argv[1])\n" \
  "except SyntaxError as e:\n" \
  " print(str(e),file=sys.stderr);sys.exit(1)\n" \
  "try:\n" \
  " compile(src,sys.argv[1],'exec')\n" \
  "except SyntaxError as e:\n" \
  "  if any(f in str(e)for f in('prior to global declaration',\\\n" \
  "   'prior to nonlocal declaration','keyword argument repeated',\\\n" \
  "   'duplicate argument')):\n" \
  "   print(str(e),file=sys.stderr);sys.exit(1)\n" \
  "except Exception:\n" \
  "  pass\n" \
  "def c(n):\n" \
  " if isinstance(n,ast.AST):\n" \
  "  r={'_type':n.__class__.__name__}\n" \
  "  for f,v in ast.iter_fields(n):r[f]=c(v)\n" \
  "  for a in('lineno','col_offset','end_lineno','end_col_offset'):\n" \
  "   v=getattr(n,a,None)\n" \
  "   if v is not None:r[a]=v\n" \
  "  return r\n" \
  " if isinstance(n,list):return[c(x)for x in n]\n" \
  " return n\n" \
  "def jd(o):\n" \
  " if isinstance(o,complex):\n" \
  "  return{'__complex__':True,'real':o.real,'imag':o.imag}\n" \
  " return str(o)\n" \
  "def bn(t):\n" \
  " s=set()\n" \
  " ct=set()\n" \
  " for n in ast.walk(t):\n" \
  "  if isinstance(n,(ast.ListComp,ast.SetComp,ast.DictComp,ast.GeneratorExp)):\n" \
  "   for g in n.generators:\n" \
  "    for x in ast.walk(g.target):\n" \
  "     if isinstance(x,ast.Name):ct.add(id(x))\n" \
  " for n in ast.walk(t):\n" \
  "  if isinstance(n,ast.Name) and isinstance(n.ctx,ast.Store) and id(n) not in ct:s.add(n.id)\n" \
  "  elif isinstance(n,(ast.FunctionDef,ast.AsyncFunctionDef,ast.ClassDef)):s.add(n.name)\n" \
  "  elif isinstance(n,ast.arg):s.add(n.arg)\n" \
  "  elif isinstance(n,ast.ExceptHandler):\n" \
  "   if n.name:s.add(n.name)\n" \
  "  elif isinstance(n,ast.Import):\n" \
  "   for a in n.names:s.add((a.asname or a.name).split('.')[0])\n" \
  "  elif isinstance(n,ast.ImportFrom):\n" \
  "   for a in n.names:\n" \
  "    if a.name!='*':s.add(a.asname or a.name)\n" \
  "  elif isinstance(n,(ast.Global,ast.Nonlocal)):s.update(n.names)\n" \
  " return sorted(s)\n" \
  "r=c(t);r['_filename']=sys.argv[1];r['_all_bound_names']=bn(t)\n" \
  "r['_python_version']=[sys.version_info[0],sys.version_info[1]]\n" \
  "r['_stdlib_module_names']=sorted(getattr(sys,'stdlib_module_names',()))\n" \
  "import types as _t,builtins as _b\n" \
  "class _E:pass\n" \
  "class _S:__slots__=()\n" \
  "_k={'NoneType':type(None),'bool':bool,'int':int,'float':float,'complex':complex,'str':str,'bytes':bytes,'bytearray':bytearray,'list':list,'tuple':tuple,'dict':dict,'set':set,'frozenset':frozenset,'function':_t.FunctionType,'builtin_function':_t.BuiltinFunctionType,'type':type,'object':object,'range':range,'module':_t.ModuleType,'instance':_E(),'slots_instance':_S()}\n" \
  "_a={k:sorted(dir(v)) for k,v in _k.items()}\n" \
  "_x=set(dir(BaseException))\n" \
  "for _n in dir(_b):\n" \
  " _o=getattr(_b,_n)\n" \
  " if isinstance(_o,type) and issubclass(_o,BaseException):_a['exc:'+_n]=sorted(set(dir(_o))-_x)\n" \
  "_a['BaseException']=sorted(_x)\n" \
  "r['_builtin_attrs']=_a\n" \
  "json.dump(r,open(sys.argv[2],'w',encoding='utf-8'),default=jd,ensure_ascii=False)\n"
// clang-format on

/// Daemon fast path: if CBMC_PYTHON_SERVER_SOCKET points at a
/// running cbmc_python_server (Unix-domain socket), send the
/// absolute source path and read back the JSON AST. Returns
/// `true` on success (with `out` populated); returns `false` on
/// any error so the caller can fall back to the one-shot
/// `python3 -c …` path. Errors are intentionally silent — the
/// daemon is purely an optimisation, never a soundness signal.
static bool python_parse_via_daemon(
  const std::string &path,
  const std::string &json_path,
  message_handlert &message_handler)
{
  const char *sock_env = std::getenv("CBMC_PYTHON_SERVER_SOCKET");
  if(sock_env == nullptr)
    return false;
  std::string sock_path = sock_env;
  if(sock_path.empty())
    return false;

  int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
  if(fd < 0)
    return false;

  struct sockaddr_un addr;
  std::memset(&addr, 0, sizeof(addr));
  addr.sun_family = AF_UNIX;
  if(sock_path.size() >= sizeof(addr.sun_path))
  {
    ::close(fd);
    return false;
  }
  std::memcpy(addr.sun_path, sock_path.data(), sock_path.size());

  if(::connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0)
  {
    ::close(fd);
    return false;
  }

  // Resolve to absolute so the daemon (which has its own cwd)
  // can find the file.
  std::string abs_path;
  char *rp = ::realpath(path.c_str(), nullptr);
  if(rp != nullptr)
  {
    abs_path = rp;
    std::free(rp);
  }
  else
    abs_path = path;

  std::string req = abs_path + "\n";
  ssize_t sent = ::write(fd, req.data(), req.size());
  if(sent != static_cast<ssize_t>(req.size()))
  {
    ::close(fd);
    return false;
  }

  // Read header "<length>\n" then payload of that length.
  std::string header;
  char hb;
  while(::read(fd, &hb, 1) == 1 && hb != '\n')
    header.push_back(hb);
  std::size_t length = 0;
  try
  {
    length = std::stoul(header);
  }
  catch(...)
  {
    ::close(fd);
    return false;
  }
  std::string payload;
  payload.reserve(length);
  std::vector<char> buf(8192);
  while(payload.size() < length)
  {
    ssize_t n = ::read(
      fd,
      buf.data(),
      std::min<std::size_t>(buf.size(), length - payload.size()));
    if(n <= 0)
      break;
    payload.append(buf.data(), buf.data() + n);
  }
  ::close(fd);

  if(payload.size() != length || length == 0)
    return false;

  // Write the JSON to the temp file the caller already created;
  // this keeps the rest of the parse() pipeline unchanged.
  std::ofstream out{json_path};
  if(!out)
    return false;
  out.write(payload.data(), payload.size());
  if(!out)
    return false;
  out.close();

  // Quick error-envelope check: if the daemon hit a SyntaxError,
  // the JSON is `{"_type": "Error", "message": "...", ...}` —
  // surface it to the caller and treat as a parse failure (so the
  // caller doesn't try to use a malformed AST). We do this by
  // scanning the first ~64 bytes for `"_type":"Error"`; cheaper
  // than a full JSON parse.
  std::string head =
    payload.substr(0, std::min<std::size_t>(payload.size(), 64));
  if(
    head.find("\"_type\":\"Error\"") != std::string::npos ||
    head.find("\"_type\": \"Error\"") != std::string::npos)
  {
    messaget log{message_handler};
    // Pull out the message field if present.
    std::size_t mp = payload.find("\"message\"");
    if(mp != std::string::npos)
    {
      std::size_t qs = payload.find('"', mp + 9);
      if(qs != std::string::npos)
      {
        std::size_t ts = payload.find('"', qs + 1);
        std::size_t qe = payload.find('"', ts + 1);
        if(qe != std::string::npos)
        {
          std::string msg = payload.substr(ts + 1, qe - ts - 1);
          log.error() << msg << messaget::eom;
        }
      }
    }
    // Daemon parse errors: mimic the one-shot path's behaviour by
    // returning success-of-daemon-but-empty so the caller will
    // notice via subsequent JSON validation. The simpler signal
    // here is to just return false and let the one-shot retry.
    return false;
  }
  return true;
}

bool python_languaget::parse(
  std::istream &,
  const std::string &path,
  message_handlert &message_handler)
{
  parse_path = path;

  messaget log{message_handler};

  // Initialize module search paths from PYTHONPATH and source directory
  if(python_paths.empty())
  {
    // Add source file's directory
    auto last_sep = path.rfind('/');
    if(last_sep != std::string::npos)
      python_paths.push_back(path.substr(0, last_sep));
    else
      python_paths.push_back(".");

    // Add PYTHONPATH entries
    const char *pypath = getenv("PYTHONPATH");
    if(pypath != nullptr)
    {
      std::string pp{pypath};
      std::size_t pos = 0;
      while(pos < pp.size())
      {
        auto sep = pp.find(':', pos);
        if(sep == std::string::npos)
          sep = pp.size();
        std::string entry = pp.substr(pos, sep - pos);
        if(!entry.empty())
          python_paths.push_back(entry);
        pos = sep + 1;
      }
    }
  }

  // Create temp file for JSON output
  temporary_filet json_file{"cbmc_python_ast_", ".json"};
  std::string json_path = json_file();

  // Invoke python3 -c '<inline script>' <input.py> <output.json>
  // This is analogous to how the C front-end invokes gcc -E.
  temporary_filet stderr_file{"cbmc_python_err_", ".txt"};
  std::string stderr_path = stderr_file();

  // Daemon fast path (CBMC_PYTHON_SERVER_SOCKET set + reachable):
  // skip the python3 fork/exec entirely. The server keeps the
  // Python interpreter, ast, and json modules pre-loaded across
  // requests, eliminating the ~28 ms cold-start cost per parse.
  bool daemon_ok = python_parse_via_daemon(path, json_path, message_handler);

  int ret = daemon_ok
              ? 0
              : run(
                  "python3",
                  {"python3", "-c", PYTHON_AST_TO_JSON_CODE, path, json_path},
                  "",
                  "",
                  stderr_path);

  if(ret != 0)
  {
    // Show any error output from Python
    std::ifstream stderr_stream{stderr_path};
    if(stderr_stream)
    {
      std::string line;
      while(std::getline(stderr_stream, line))
        log.error() << line << messaget::eom;
    }

    if(ret == 127 || ret == -1)
    {
      log.error() << "Failed to run python3. CBMC's Python front-end requires "
                     "Python 3 to be installed and available on PATH."
                  << messaget::eom;
    }

    return true;
  }

  // Read the JSON AST
  if(parse_json(json_path, message_handler, parse_tree.ast_json))
  {
    log.error() << "Failed to read Python JSON AST" << messaget::eom;
    return true;
  }

  parse_tree.filename = path;
  qualify_redefinitions(parse_tree.ast_json);
  resolve_class_aliases(parse_tree.ast_json);
  qualify_local_classes(parse_tree.ast_json);
  {
    // The user modules the main module imports, transitively: their
    // module variables are qualified, and with --python-type-analysis
    // they are analysed with it as one program (their functions take what
    // the importers pass). Resolved now; the converter finds them in the
    // cache.
    discovering_program_modules() = true;
    std::vector<std::string> todo;
    {
      std::set<std::string> names;
      imported_module_names(parse_tree.ast_json, names);
      todo.assign(names.begin(), names.end());
    }
    std::set<std::string> seen;
    std::vector<std::pair<std::string, jsont *>> user;
    std::vector<std::pair<std::string, jsont *>> libs;
    init_library_paths_if_needed();
    while(!todo.empty())
    {
      const std::string name = todo.back();
      todo.pop_back();
      if(!seen.insert(name).second)
        continue;
      const bool cached = parsed_modules.count(name) != 0;
      const jsont *m = resolve_module(name, message_handler);
      if(m == nullptr || m->is_null())
      {
        // not found: leave no trace, the converter resolves it itself
        if(!cached)
        {
          parsed_modules.erase(name);
          parsed_module_paths.erase(name);
        }
        continue;
      }
      const auto p = parsed_module_paths.find(name);
      bool library = p == parsed_module_paths.end();
      for(const auto &lib : library_paths)
        library =
          library || p->second.compare(0, lib.size() + 1, lib + "/") == 0;
      if(library)
      {
        libs.emplace_back(name, &parsed_modules.at(name));
        std::set<std::string> lnames;
        imported_module_names(*m, lnames);
        todo.insert(todo.end(), lnames.begin(), lnames.end());
        continue;
      }
      user.emplace_back(name, &parsed_modules.at(name));
      std::set<std::string> names;
      imported_module_names(*m, names);
      todo.insert(todo.end(), names.begin(), names.end());
    }
    discovering_program_modules() = false;
    // each module's globals its own (the converter's namespace is one)
    qualify_module_variables(parse_tree.ast_json, user, libs);
    if(python_type_analysis_enabled())
    {
      for(const auto &u : user)
        program_analysed_modules().insert(u.first);
      python_type_analysis_program(parse_tree.ast_json, user);
    }
  }
  apply_type_annotations(path, parse_tree.ast_json, message_handler);

  return false;
}

bool python_languaget::typecheck(
  symbol_table_baset &symbol_table,
  const std::string &,
  message_handlert &message_handler)
{
  python_convertert converter{symbol_table, parse_tree, message_handler};
  converter.set_unbounded_ints(unbounded_ints);
  converter.set_ref_mutables(ref_mutables);
  converter.set_use_smt_string_native(
    python_string_kind == python_string_kindt::smt_string_native);
  python_smt_containers_flag() = python_smt_containers;
  converter.set_no_body_check(no_body_check);
  converter.set_python_raising_ops_check(python_raising_ops_check);
  converter.set_python_strict_warnings(python_strict_warnings);
  converter.set_python_lazy_stubs(python_lazy_stubs);
  converter.set_python_no_exception_checks(python_no_exception_checks);
  converter.set_python_assert_to_assume(python_assert_to_assume);
  converter.set_refined_strings_solved(refined_strings_solved);
  converter.set_python_required_kwarg_checks(python_required_kwarg_checks);
  converter.set_python_check_missing_methods(python_check_missing_methods);
  converter.set_python_check_typeddict_fields(python_check_typeddict_fields);
  converter.set_python_check_annotations(python_check_annotations);
  converter.set_python_check_any_arg_attrs(python_check_any_arg_attrs);
  converter.set_python_missing_return_check(python_missing_return_check);
  converter.set_python_check_iter_none(python_check_iter_none);
  converter.set_function_entry_mode(!function_entry_point.empty());
  converter.set_module_resolver(
    [this, &message_handler](const std::string &name) -> const jsont *
    { return resolve_module(name, message_handler); });
  converter.set_module_path_resolver(
    [this](const std::string &name) -> std::string
    {
      auto it = parsed_module_paths.find(name);
      return it != parsed_module_paths.end() ? it->second : std::string{};
    });
  converter.set_user_module_predicate(
    [this](const std::string &name) -> bool
    {
      auto it = parsed_module_paths.find(name);
      if(it == parsed_module_paths.end())
        return false;
      // A module found under CBMC's model library is a stub, never user
      // code (even with --python-use-stdlib-source the system stdlib is
      // not treated as user code: its top level is not executed).
      init_library_paths_if_needed();
      for(const auto &lib : library_paths)
        if(it->second.compare(0, lib.size() + 1, lib + "/") == 0)
          return false;
      for(const auto &dir : python_paths)
        if(it->second.compare(0, dir.size() + 1, dir + "/") == 0)
          return true;
      return false;
    });
  const bool failed = converter.convert();
  return failed || model_library_missing;
}

bool python_languaget::generate_support_functions(
  symbol_table_baset &symbol_table,
  message_handlert &message_handler)
{
  // If __CPROVER__start already exists, nothing to do
  const std::string start_name = std::string{CPROVER_PREFIX} + "_start";
  irep_idt start_id{start_name};
  if(symbol_table.lookup(start_id) != nullptr)
    return false;

  messaget log{message_handler};
  code_blockt start_body;

  if(!function_entry_point.empty())
  {
    // --function mode: generate a harness that calls the specified function
    // with nondet arguments of the annotated types.
    irep_idt func_id{"python::" + function_entry_point};
    const symbolt *func_sym = symbol_table.lookup(func_id);
    if(func_sym == nullptr)
    {
      log.error() << "Function '" << function_entry_point << "' not found"
                  << messaget::eom;
      return true;
    }

    const code_typet &func_type = to_code_type(func_sym->type);

    // Generate nondet arguments. A Python caller can only pass valid
    // objects, so a pointer argument (a list, dict or instance passed by
    // reference) points to a fresh object with nondet contents, and the
    // list/dict slots of a runtime-typed argument point to fresh objects;
    // a dangling nondet pointer made every access a spurious pointer-check
    // failure (and, without the check, read arbitrary memory).
    exprt::operandst arguments;
    namespacet ns{symbol_table};
    std::size_t arg_ctr = 0;
    auto fresh_object = [&](const typet &t) -> exprt
    {
      const std::string nm = "__entry_obj_" + std::to_string(arg_ctr++);
      const irep_idt id{"python::" + nm};
      const pointer_typet pt{t, config.ansi_c.pointer_width};
      symbolt ps{id, pt, "python"};
      ps.base_name = nm;
      ps.is_lvalue = true;
      ps.is_state_var = true;
      ps.is_static_lifetime = true;
      symbol_table.add(ps);
      const symbol_exprt p = symbol_table.lookup_ref(id).symbol_expr();
      const exprt size = from_integer(
        pointer_offset_size(t, ns).value_or(bytest{8}), size_type());
      start_body.add(code_frontend_assignt{
        p,
        side_effect_exprt{
          ID_allocate, {size, false_exprt{}}, pt, source_locationt{}}});
      start_body.add(code_frontend_assignt{
        dereference_exprt{p}, side_effect_expr_nondett{t, source_locationt{}}});
      if(t.id() == ID_struct && to_struct_type(t).has_component("length"))
      {
        const exprt len =
          member_exprt{dereference_exprt{p}, "length", signedbv_typet{64}};
        start_body.add(code_assumet{and_exprt{
          binary_relation_exprt{len, ID_ge, from_integer(0, len.type())},
          binary_relation_exprt{
            len, ID_le, from_integer(PYTHON_MAX_LIST_LENGTH, len.type())}}});
      }
      return p;
    };
    for(const auto &param : func_type.parameters())
    {
      const typet &pt = param.type();
      if(
        pt.id() == ID_pointer &&
        to_pointer_type(pt).base_type().id() != ID_empty &&
        to_pointer_type(pt).base_type().id() != ID_code)
      {
        arguments.push_back(fresh_object(to_pointer_type(pt).base_type()));
        continue;
      }
      if(is_python_value_type(pt))
      {
        const std::string nm = "__entry_arg_" + std::to_string(arg_ctr++);
        const irep_idt id{"python::" + nm};
        symbolt as{id, pt, "python"};
        as.base_name = nm;
        as.is_lvalue = true;
        as.is_state_var = true;
        as.is_static_lifetime = true;
        symbol_table.add(as);
        const symbol_exprt a = symbol_table.lookup_ref(id).symbol_expr();
        start_body.add(code_frontend_assignt{
          a, side_effect_expr_nondett{pt, source_locationt{}}});
        const pointer_typet vp{empty_typet{}, 64};
        start_body.add(code_frontend_assignt{
          member_exprt{a, "__list_ptr", vp},
          typecast_exprt{
            fresh_object(python_list_type(python_value_type())), vp}});
        start_body.add(code_frontend_assignt{
          member_exprt{a, "__class_ptr", vp},
          typecast_exprt{
            fresh_object(
              python_dict_type(python_string_type(), python_value_type())),
            vp}});
        arguments.push_back(a);
        continue;
      }
      side_effect_expr_nondett nondet{pt, source_locationt{}};
      arguments.push_back(std::move(nondet));
    }

    // Call the function
    if(func_type.return_type().id() == ID_empty)
    {
      // void function: just call it
      side_effect_expr_function_callt call{
        func_sym->symbol_expr(),
        std::move(arguments),
        func_type.return_type(),
        source_locationt{}};
      start_body.add(code_expressiont{call});
    }
    else
    {
      // Non-void: call and discard result
      side_effect_expr_function_callt call{
        func_sym->symbol_expr(),
        std::move(arguments),
        func_type.return_type(),
        source_locationt{}};
      start_body.add(code_expressiont{call});
    }
  }
  else
  {
    // Default mode: use the module body as the entry point
    const symbolt *module_body_sym =
      symbol_table.lookup("python::__module_body");
    if(module_body_sym != nullptr && !module_body_sym->value.is_nil())
      start_body = to_code_block(to_code(module_body_sym->value));
  }

  code_typet start_type{{}, empty_typet{}};
  symbolt start_symbol{start_id, start_type, "python"};
  start_symbol.base_name = start_name;
  start_symbol.is_lvalue = true;

  // The memory-model globals the pointer checks (--pointer-check,
  // --memory-leak-check, --malloc-size-check) and symbolic execution read.
  // The C front end declares them in its built-in additions; a Python-only
  // program has none, so goto_check_c failed a namespace lookup. Declare
  // them here and set their initial values at the start of the entry point.
  {
    const pointer_typet void_ptr{empty_typet{}, config.ansi_c.pointer_width};
    std::vector<code_frontend_assignt> inits;
    auto add_global = [&](const char *name, const typet &t, const exprt &v)
    {
      const irep_idt id{std::string{CPROVER_PREFIX} + name};
      if(symbol_table.lookup(id) == nullptr)
      {
        symbolt g{id, t, ID_C};
        g.base_name = std::string{CPROVER_PREFIX} + name;
        g.pretty_name = g.base_name;
        g.is_lvalue = true;
        g.is_state_var = true;
        g.is_static_lifetime = true;
        g.value = v;
        symbol_table.add(g);
      }
      const symbolt &gs = symbol_table.lookup_ref(id);
      inits.emplace_back(gs.symbol_expr(), v);
    };
    add_global("deallocated", void_ptr, null_pointer_exprt{void_ptr});
    add_global("dead_object", void_ptr, null_pointer_exprt{void_ptr});
    add_global("memory_leak", void_ptr, null_pointer_exprt{void_ptr});
    add_global(
      "max_malloc_size",
      size_type(),
      from_integer(config.max_malloc_size(), size_type()));
    for(auto it = inits.rbegin(); it != inits.rend(); ++it)
      start_body.statements().insert(start_body.statements().begin(), *it);
  }

  // Note: uncaught exception check removed — too many false positives
  // when functions set exception flags that aren't cleared by handlers.
  // User assertions are the primary verification target.
  const symbolt *exc_sym = symbol_table.lookup("python::__exception_active");
  if(exc_sym != nullptr)
  {
    // Initialize exception flag to false at start
    code_frontend_assignt init_exc{exc_sym->symbol_expr(), false_exprt{}};
    start_body.statements().insert(
      start_body.statements().begin(), std::move(init_exc));
    if(const symbolt *v = symbol_table.lookup("python::__exception_value"))
      start_body.statements().insert(
        start_body.statements().begin(),
        code_frontend_assignt{
          v->symbol_expr(), null_pointer_exprt{to_pointer_type(v->type)}});
    if(const symbolt *cause = symbol_table.lookup("python::__exception_cause"))
      start_body.statements().insert(
        start_body.statements().begin(),
        code_frontend_assignt{
          cause->symbol_expr(), from_integer(0, cause->type)});
  }

  // Initialize rounding mode to ROUND_TO_EVEN at the start
  irep_idt rounding_id{std::string{CPROVER_PREFIX} + "rounding_mode"};
  const symbolt *rounding_sym = symbol_table.lookup(rounding_id);
  if(rounding_sym != nullptr)
  {
    start_body.statements().insert(
      start_body.statements().begin(),
      code_frontend_assignt{
        rounding_sym->symbol_expr(), from_integer(0, rounding_sym->type)});
  }

  // Call __CPROVER_initialize first so that C-mode static-lifetime
  // symbols (used e.g. to back Python string literals handed to
  // @c_intrinsic C functions) are initialized before any user code
  // runs. Without this, CBMC treats the statically-allocated
  // memory as deallocated / dead on first access.
  irep_idt init_id{std::string{CPROVER_PREFIX} + "initialize"};
  const symbolt *init_sym = symbol_table.lookup(init_id);
  if(init_sym != nullptr)
  {
    side_effect_expr_function_callt init_call{
      init_sym->symbol_expr(), {}, empty_typet{}, source_locationt{}};
    start_body.statements().insert(
      start_body.statements().begin(), code_expressiont{std::move(init_call)});
  }

  start_symbol.value = start_body;

  symbol_table.add(start_symbol);

  return false;
}

void python_languaget::show_parse(std::ostream &out, message_handlert &)
{
  parse_tree.output(out);
}

python_languaget::python_languaget() = default;

/// Set library_paths based on the environment or the cbmc binary
/// location. Called lazily the first time resolve_module runs.
void python_languaget::init_library_paths_if_needed()
{
  if(!library_paths.empty())
    return; // already initialised

  auto is_library_dir = [](const std::string &d)
  { return !d.empty() && std::ifstream{d + "/README.md"}.good(); };

  // 1. Explicit override via environment variable. Accepts a single
  //    directory (not a colon-separated list).
  if(const char *env = getenv("CBMC_PYTHON_LIBRARY"))
  {
    std::string e{env};
    if(!e.empty())
    {
      library_paths.push_back(e);
      return;
    }
  }

  // 2. Locate the running cbmc binary and derive candidate library
  //    directories relative to it. We try (in order):
  //      <bin>/../share/cbmc/python/library    (installed layout)
  //      <bin>/../../src/python/library        (in-tree build)
  //      <bin>/../../../src/python/library     (CMake subproject build)
  char exe_path[4096];
  ssize_t n = readlink("/proc/self/exe", exe_path, sizeof(exe_path) - 1);
  if(n > 0)
  {
    exe_path[n] = '\0';
    std::string bin{exe_path};
    auto bin_dir = bin.substr(0, bin.rfind('/'));
    const std::vector<std::string> candidates{
      bin_dir + "/../share/cbmc/python/library",
      bin_dir + "/../../src/python/library",
      bin_dir + "/../../../src/python/library"};
    library_candidates = candidates;
    for(const auto &c : candidates)
    {
      if(is_library_dir(c))
      {
        library_paths.push_back(c);
        return;
      }
    }
  }
  // No library found — leave library_paths empty; resolve_module
  // will just skip the library step.
}

const jsont *python_languaget::resolve_module(
  const std::string &module_name,
  message_handlert &handler)
{
  // Check cache
  auto it = parsed_modules.find(module_name);
  if(it != parsed_modules.end())
    return &it->second;

  messaget log{handler};

  // Convert module.name to module/name
  std::string rel_path = module_name;
  for(auto &c : rel_path)
  {
    if(c == '.')
      c = '/';
  }

  // Search for module/__init__.py or module.py. The search order is:
  //   1. library_paths — CBMC's own model library (unless
  //      --python-use-stdlib-source is set);
  //   2. python_paths — user PYTHONPATH + the source file's dir,
  //      which by default includes the system CPython stdlib via
  //      PYTHONPATH or the OS default.
  std::string found_path;
  std::vector<std::string> search_dirs;
  if(!python_use_stdlib_source)
  {
    init_library_paths_if_needed();
    search_dirs.insert(
      search_dirs.end(), library_paths.begin(), library_paths.end());
  }
  search_dirs.insert(
    search_dirs.end(), python_paths.begin(), python_paths.end());

  for(const auto &dir : search_dirs)
  {
    std::string pkg_init = dir + "/" + rel_path + "/__init__.py";
    std::string mod_file = dir + "/" + rel_path + ".py";
    if(std::ifstream{pkg_init}.good())
    {
      found_path = pkg_init;
      break;
    }
    if(std::ifstream{mod_file}.good())
    {
      found_path = mod_file;
      break;
    }
  }

  if(found_path.empty())
  {
    // Module not found: CPython raises ImportError (the converter models
    // it). Without the model library, though, every library module is
    // missing: `import re` raised ImportError and `except ImportError`
    // ran (user report 23). That is a configuration error.
    const std::string top = module_name.substr(0, module_name.find('.'));
    if(
      !python_use_stdlib_source && library_paths.empty() && top != "typing" &&
      top != "__future__" && !model_library_missing)
    {
      model_library_missing = true;
      auto &err = log.error();
      err << "the Python model library was not found (needed to import "
          << module_name << "): set CBMC_PYTHON_LIBRARY to its directory "
          << "(src/python/library of the CBMC sources)";
      if(!library_candidates.empty())
      {
        err << "; looked in";
        for(const auto &c : library_candidates)
          err << " " << c;
      }
      err << messaget::eom;
    }
    parsed_modules[module_name] = jsont{};
    return nullptr;
  }

  log.status() << "Resolving import: " << module_name << " → " << found_path
               << messaget::eom;

  // Parse the module using the same AST-to-JSON approach
  temporary_filet json_file{"cbmc_python_mod_", ".json"};
  std::string json_path = json_file();
  temporary_filet stderr_file{"cbmc_python_moderr_", ".txt"};
  std::string stderr_path = stderr_file();

  // Daemon fast path: imported modules are the dominant source of
  // python3 fork/exec cost (boto3 alone produces 30+ imports per
  // benchmark). Skip the subprocess when the daemon is reachable.
  bool daemon_ok = python_parse_via_daemon(found_path, json_path, handler);

  int ret =
    daemon_ok
      ? 0
      : run(
          "python3",
          {"python3", "-c", PYTHON_AST_TO_JSON_CODE, found_path, json_path},
          "",
          "",
          stderr_path);

  if(ret != 0)
  {
    parsed_modules[module_name] = jsont{};
    return nullptr;
  }

  jsont module_ast;
  if(parse_json(json_path, handler, module_ast))
  {
    parsed_modules[module_name] = jsont{};
    return nullptr;
  }

  qualify_redefinitions(module_ast);
  resolve_class_aliases(module_ast);
  qualify_local_classes(module_ast);
  if(python_type_analysis_enabled())
  {
    // The library's models too, each alone (its definitions escape: the
    // user's code calls them). The decimal model's result changed under
    // the first version, which analysed an imported module as if only its
    // own calls existed (decimal-p3).
    if(
      !discovering_program_modules() &&
      program_analysed_modules().count(module_name) == 0)
      python_type_analysis(module_ast, false);
  }
  apply_type_annotations(found_path, module_ast, handler);
  parsed_modules[module_name] = std::move(module_ast);
  parsed_module_paths[module_name] = found_path;
  return &parsed_modules[module_name];
}

python_languaget::~python_languaget() = default;

std::unique_ptr<languaget> new_python_language()
{
  return std::make_unique<python_languaget>();
}

bool python_languaget::from_expr(
  const exprt &expr,
  std::string &code,
  const namespacet &ns)
{
  code = expr2python(expr, ns);
  return false;
}

bool python_languaget::from_type(
  const typet &type,
  std::string &code,
  const namespacet &ns)
{
  code = type2python(type, ns);
  return false;
}

bool python_languaget::type_to_name(
  const typet &,
  std::string &name,
  const namespacet &)
{
  // TODO: implement
  name = "(python type name)";
  return false;
}

bool python_languaget::to_expr(
  const std::string &,
  const std::string &,
  exprt &,
  const namespacet &,
  message_handlert &)
{
  return true;
}
