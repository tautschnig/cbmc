/*******************************************************************\

Module: Python front end: decorators

Author: Kiro <kiro-agent@users.noreply.github.com>

\*******************************************************************/

/// \file
/// Python front end: function decorators (PLR 8.7). `@d def f` binds f to
/// `d(f)`, d evaluated and called when the definition runs. The model has
/// exact lowerings for the built-in and library decorators it knows and
/// for two shapes of a decorator defined in the program: one that returns
/// its argument (called for its effects, f stays bound to the function)
/// and one that returns a nested wrapper of its argument (calls of f go to
/// the wrapper). Any other decorator of the program is reported as not
/// encoded at the definition.

#include <util/std_code.h>
#include <util/std_expr.h>

#include "python_converter.h"

namespace
{
const jsont *find_function_def(const jsont &n, const std::string &name)
{
  if(n.is_array())
  {
    for(const auto &e : to_json_array(n))
      if(const jsont *r = find_function_def(e, name))
        return r;
    return nullptr;
  }
  if(!n.is_object())
    return nullptr;
  const jsont &type = to_json_object(n).find("_type") != to_json_object(n).end()
                        ? to_json_object(n).find("_type")->second
                        : n;
  if(
    type.is_string() &&
    (type.value == "FunctionDef" || type.value == "AsyncFunctionDef"))
  {
    const auto nm = to_json_object(n).find("name");
    if(nm != to_json_object(n).end() && nm->second.value == name)
      return &n;
  }
  for(const auto &[k, v] : to_json_object(n))
    if(v.is_object() || v.is_array())
      if(const jsont *r = find_function_def(v, name))
        return r;
  return nullptr;
}
} // namespace

bool python_convertert::calls_program_function(const jsont &n) const
{
  if(n.is_array())
  {
    for(const auto &e : as_array(n))
      if(calls_program_function(e))
        return true;
    return false;
  }
  if(!n.is_object())
    return false;
  if(is_node_type(n, "Call"))
  {
    const jsont &f = json_member(n, "func");
    if(
      is_node_type(f, "Name") &&
      find_function_def(
        json_member(parse_tree.ast_json, "body"),
        json_string(json_member(f, "id"))) != nullptr)
      return true;
  }
  if(is_node_type(n, "Lambda"))
    return false;
  for(const auto &[k, v] : to_json_object(n))
    if((v.is_object() || v.is_array()) && calls_program_function(v))
      return true;
  return false;
}

python_convertert::decorator_kindt
python_convertert::decorator_kind(const jsont &dec) const
{
  const jsont &module = json_member(parse_tree.ast_json, "body");
  // the decorators of the model's own library interface, whatever defines
  // them
  {
    const jsont &f = is_node_type(dec, "Call") ? json_member(dec, "func") : dec;
    if(is_node_type(f, "Name"))
    {
      const std::string n = json_string(json_member(f, "id"));
      if(n == "c_intrinsic" || n == "may_raise")
        return decorator_kindt::LIBRARY;
    }
  }
  // a factory call of a function of the program: its result is a
  // decorator the model does not follow
  if(is_node_type(dec, "Call"))
  {
    const jsont &f = json_member(dec, "func");
    if(
      is_node_type(f, "Name") &&
      find_function_def(module, json_string(json_member(f, "id"))) != nullptr)
      return decorator_kindt::OTHER;
    return decorator_kindt::LIBRARY;
  }
  if(!is_node_type(dec, "Name"))
    return decorator_kindt::LIBRARY;
  const jsont *def =
    find_function_def(module, json_string(json_member(dec, "id")));
  if(def == nullptr)
    return decorator_kindt::LIBRARY;
  const jsont &params = json_member(json_member(*def, "args"), "args");
  if(!params.is_array() || as_array(params).size() != 1)
    return decorator_kindt::OTHER;
  const std::string p =
    json_string(json_member(*as_array(params).begin(), "arg"));
  const jsont &body = json_member(*def, "body");
  if(!body.is_array() || as_array(body).empty())
    return decorator_kindt::OTHER;
  // the wrapper shape: [docstring] def w(...): ...; return w
  {
    std::vector<const jsont *> stmts;
    for(const auto &s : as_array(body))
      if(!(is_node_type(s, "Expr") &&
           is_node_type(json_member(s, "value"), "Constant")))
        stmts.push_back(&s);
    if(
      stmts.size() == 2 && is_node_type(*stmts[0], "FunctionDef") &&
      is_node_type(*stmts[1], "Return") &&
      is_node_type(json_member(*stmts[1], "value"), "Name") &&
      json_string(json_member(json_member(*stmts[1], "value"), "id")) ==
        json_string(json_member(*stmts[0], "name")))
    {
      // (only functools.wraps on the wrapper)
      bool plain = true;
      const jsont &wd = json_member(*stmts[0], "decorator_list");
      if(wd.is_array())
        for(const auto &d : as_array(wd))
        {
          const jsont &df =
            is_node_type(d, "Call") ? json_member(d, "func") : d;
          const std::string dn = is_node_type(df, "Name")
                                   ? json_string(json_member(df, "id"))
                                 : is_node_type(df, "Attribute")
                                   ? json_string(json_member(df, "attr"))
                                   : std::string{};
          plain = plain && dn == "wraps";
        }
      if(plain)
        return decorator_kindt::WRAPPER;
    }
  }
  // the identity shape: every return returns the parameter, which the body
  // does not rebind, and the body ends with such a return
  bool all_return_p = true;
  std::function<void(const jsont &)> walk = [&](const jsont &n)
  {
    if(n.is_array())
    {
      for(const auto &e : as_array(n))
        walk(e);
      return;
    }
    if(!n.is_object())
      return;
    if(
      is_node_type(n, "FunctionDef") || is_node_type(n, "AsyncFunctionDef") ||
      is_node_type(n, "Lambda") || is_node_type(n, "ClassDef"))
      return;
    if(is_node_type(n, "Return"))
    {
      const jsont &v = json_member(n, "value");
      all_return_p = all_return_p && is_node_type(v, "Name") &&
                     json_string(json_member(v, "id")) == p;
    }
    if(is_node_type(n, "Yield") || is_node_type(n, "YieldFrom"))
      all_return_p = false;
    for(const auto &[k, v] : to_json_object(n))
      if(v.is_object() || v.is_array())
        walk(v);
  };
  walk(body);
  const jsont &last = *std::prev(as_array(body).end());
  const bool ends_with_return = is_node_type(last, "Return");
  if(all_return_p && ends_with_return && block_writes(body).names.count(p) == 0)
    return decorator_kindt::IDENTITY;
  return decorator_kindt::OTHER;
}

code_blockt python_convertert::decorator_effects(
  const jsont &def,
  const exprt &function,
  bool is_method)
{
  code_blockt out;
  const jsont &decs = json_member(def, "decorator_list");
  if(!decs.is_array() || as_array(decs).empty())
    return out;
  auto not_encoded = [&](const jsont &d)
  {
    source_locationt nloc = get_location(d);
    nloc.set_property_class("python-not-encoded");
    nloc.set_comment(
      "a decorator of the program that neither returns its argument nor "
      "returns a nested wrapper of it");
    code_assertt a{false_exprt{}};
    a.add_source_location() = nloc;
    out.add(std::move(a));
  };
  // applied from the innermost (the last) to the outermost
  std::vector<const jsont *> ds;
  for(const auto &d : as_array(decs))
    ds.push_back(&d);
  for(auto it = ds.rbegin(); it != ds.rend(); ++it)
  {
    const decorator_kindt k = decorator_kind(**it);
    if(k == decorator_kindt::LIBRARY)
      continue;
    if(k == decorator_kindt::WRAPPER && !is_method)
      continue; // (the wrapper path of convert_function_def)
    if(k != decorator_kindt::IDENTITY || function.is_nil())
    {
      not_encoded(**it);
      continue;
    }
    // called with the function for its effects; the name stays bound to it
    std::vector<codet> saved;
    saved.swap(pending_checks);
    const exprt r = apply_callable(**it, function, **it);
    for(auto &c : pending_checks)
      out.add(std::move(c));
    pending_checks.swap(saved);
    if(r.is_not_nil() && r.id() == ID_side_effect)
      out.add(code_expressiont{r});
  }
  return out;
}

void python_convertert::collect_rebound_function_names(const jsont &body)
{
  rebound_function_names.clear();
  rebound_by_functions.clear();
  patched_module_attributes.clear();
  // the names imports bind to modules, and the stores into their
  // attributes (anywhere in the program)
  {
    std::set<std::string> modules;
    std::function<void(const jsont &)> imports = [&](const jsont &n)
    {
      if(n.is_array())
      {
        for(const auto &e : as_array(n))
          imports(e);
        return;
      }
      if(!n.is_object())
        return;
      if(is_node_type(n, "Import") && json_member(n, "names").is_array())
        for(const auto &a : as_array(json_member(n, "names")))
        {
          const jsont &as = json_member(a, "asname");
          const std::string nm = json_string(json_member(a, "name"));
          modules.insert(
            as.is_string() ? json_string(as) : nm.substr(0, nm.find('.')));
        }
      for(const auto &[k, v] : to_json_object(n))
        if(v.is_object() || v.is_array())
          imports(v);
    };
    imports(body);
    std::function<void(const jsont &)> stores = [&](const jsont &n)
    {
      if(n.is_array())
      {
        for(const auto &e : as_array(n))
          stores(e);
        return;
      }
      if(!n.is_object())
        return;
      auto note = [&](const jsont &t)
      {
        if(
          is_node_type(t, "Attribute") &&
          is_node_type(json_member(t, "value"), "Name") &&
          modules.count(
            json_string(json_member(json_member(t, "value"), "id"))) != 0)
          patched_module_attributes.insert(
            json_string(json_member(json_member(t, "value"), "id")) + "." +
            json_string(json_member(t, "attr")));
      };
      if(is_node_type(n, "Assign") || is_node_type(n, "Delete"))
      {
        const jsont &ts = json_member(n, "targets");
        if(ts.is_array())
          for(const auto &t : as_array(ts))
            note(t);
      }
      if(is_node_type(n, "AugAssign") || is_node_type(n, "AnnAssign"))
        note(json_member(n, "target"));
      if(
        is_node_type(n, "Call") &&
        is_node_type(json_member(n, "func"), "Name") &&
        (json_string(json_member(json_member(n, "func"), "id")) == "setattr" ||
         json_string(json_member(json_member(n, "func"), "id")) == "delattr") &&
        json_member(n, "args").is_array() &&
        as_array(json_member(n, "args")).size() >= 2)
      {
        auto it = as_array(json_member(n, "args")).begin();
        const jsont &obj = *it;
        const jsont &name = *std::next(it);
        if(
          is_node_type(obj, "Name") &&
          modules.count(json_string(json_member(obj, "id"))) != 0)
        {
          if(
            is_node_type(name, "Constant") &&
            json_member(name, "value").is_string())
            patched_module_attributes.insert(
              json_string(json_member(obj, "id")) + "." +
              json_string(json_member(name, "value")));
          else
            patched_module_attributes.insert(
              json_string(json_member(obj, "id")) + ".*");
        }
      }
      for(const auto &[k, v] : to_json_object(n))
        if(v.is_object() || v.is_array())
          stores(v);
    };
    stores(body);
  }
  if(!body.is_array())
    return;
  std::set<std::string> defs;
  for(const auto &s : as_array(body))
    if(is_node_type(s, "FunctionDef") || is_node_type(s, "AsyncFunctionDef"))
    {
      bool overload = false;
      const jsont &ds = json_member(s, "decorator_list");
      if(ds.is_array())
        for(const auto &d : as_array(ds))
          overload =
            overload || (is_node_type(d, "Name") &&
                         json_string(json_member(d, "id")) == "overload");
      if(!overload)
        defs.insert(json_string(json_member(s, "name")));
    }
  // the module's other bindings
  for(const auto &s : as_array(body))
  {
    if(
      is_node_type(s, "FunctionDef") || is_node_type(s, "AsyncFunctionDef") ||
      is_node_type(s, "ClassDef"))
      continue;
    for(const auto &n : block_writes(s).names)
      if(defs.count(n) != 0)
        rebound_function_names.insert(n);
  }
  // a function's: `global f` and a binding of f in it
  std::function<void(const jsont &)> functions = [&](const jsont &n)
  {
    if(n.is_array())
    {
      for(const auto &e : as_array(n))
        functions(e);
      return;
    }
    if(!n.is_object())
      return;
    if(is_node_type(n, "FunctionDef") || is_node_type(n, "AsyncFunctionDef"))
    {
      std::set<std::string> globals;
      std::function<void(const jsont &)> decl = [&](const jsont &x)
      {
        if(x.is_array())
        {
          for(const auto &e : as_array(x))
            decl(e);
          return;
        }
        if(!x.is_object())
          return;
        if(is_node_type(x, "Global") && json_member(x, "names").is_array())
          for(const auto &g : as_array(json_member(x, "names")))
            globals.insert(g.value);
        if(
          is_node_type(x, "FunctionDef") ||
          is_node_type(x, "AsyncFunctionDef") || is_node_type(x, "Lambda") ||
          is_node_type(x, "ClassDef"))
          return;
        for(const auto &[k, v] : to_json_object(x))
          if(v.is_object() || v.is_array())
            decl(v);
      };
      decl(json_member(n, "body"));
      for(const auto &b : block_writes(json_member(n, "body")).names)
        if(globals.count(b) != 0 && defs.count(b) != 0)
        {
          rebound_function_names.insert(b);
          rebound_by_functions.insert(b);
        }
    }
    for(const auto &[k, v] : to_json_object(n))
      if(v.is_object() || v.is_array())
        functions(v);
  };
  functions(body);
}
