/*******************************************************************\

Module: Python front-end: element types of lists and dicts over aliases

\*******************************************************************/

/// \file
/// PLR 3.1: a list or dict is one object, whatever names, parameters,
/// fields or return values refer to it, and PLR 3.2: its elements are
/// objects of any type. The converter gives a list a typed element array
/// (`list[int]`) decided where the list is made, which cannot hold an
/// element of another category stored later, possibly through an alias
/// (`f(xs)` with `def f(ys): ys.append(None)`). This pass computes, before
/// conversion, which lists and dicts may hold elements of more than one
/// category: slots that can refer to the same object are joined into one
/// class (union-find over assignments `b = a`, call arguments and the
/// callee's parameters, `return a` and the call's result, `self.f = a`
/// and `a = self.f`), and each class collects the categories of the
/// elements stored into it (displays, append, insert, extend, `x[k] = v`,
/// setdefault). A class with two categories outside the numeric family
/// (int, float, bool) has python_value elements at every member: the
/// names and parameters are recorded in container_pv_slots, the fields in
/// container_pv_fields (a returned list is reached through the local it
/// is returned from). A call of a function of the module has the
/// categories of the function's returns (with None when its body can
/// complete normally). Names bound to None and another category (from
/// such calls) are added to none_rebound_names. Only a class with a store into an existing object
/// (not just displays bound to names) widens. Stores of an unknown
/// category do not widen (the converter's own handling of them is
/// unchanged).

#include "python_converter.h"
#include "python_converter_helpers.h"

#include <functional>

namespace
{
class union_findt
{
public:
  std::string find(const std::string &x)
  {
    auto it = parent.emplace(x, x).first;
    if(it->second == x)
      return x;
    const std::string r = find(it->second);
    parent[x] = r;
    return r;
  }
  void join(const std::string &a, const std::string &b)
  {
    const std::string ra = find(a), rb = find(b);
    if(ra != rb)
      parent[ra] = rb;
  }
  std::map<std::string, std::string> parent;
};
} // namespace

void python_convertert::infer_container_element_classes(const jsont &body)
{
  if(!body.is_array())
    return;
  union_findt uf;
  std::map<std::string, std::set<std::string>> categories;
  // Slots with a store into an existing object (not a display bound to a
  // name, which makes a new object: `zs = [1]; zs = [(1, 2)]` binds two
  // lists of one category each).
  std::set<std::string> mutated;
  // The categories of the values bound to each name (`x = <value>`).
  std::map<std::string, std::set<std::string>> bound_categories;
  // Functions of the module and methods of its classes: qualified name ->
  // (FunctionDef, class name or "").
  std::map<std::string, std::pair<const jsont *, std::string>> functions;
  std::set<std::string> classes;
  for(const auto &st : as_array(body))
  {
    if(is_node_type(st, "FunctionDef"))
      functions[json_string(json_member(st, "name"))] = {&st, ""};
    else if(is_node_type(st, "ClassDef"))
    {
      const std::string c = json_string(json_member(st, "name"));
      classes.insert(c);
      for(const auto &m : as_array(json_member(st, "body")))
        if(is_node_type(m, "FunctionDef"))
          functions[c + "::" + json_string(json_member(m, "name"))] = {&m, c};
    }
  }
  auto params_of = [&](const jsont &def)
  {
    std::vector<std::string> ps;
    const jsont &args = json_member(json_member(def, "args"), "args");
    if(args.is_array())
      for(const auto &a : as_array(args))
        ps.push_back(json_string(json_member(a, "arg")));
    return ps;
  };
  // The categories of the values a function of the module returns
  // (PLR 8.7: also None for a bare return or a body that can complete).
  std::map<std::string, std::set<std::string>> return_categories;
  std::function<std::set<std::string>(const std::string &)> returns_of;
  std::function<std::string(const jsont &)> category;
  // The categories of the value of \p e: one category, or those of a
  // called function's returns.
  auto categories_of = [&](const jsont &e) -> std::set<std::string>
  {
    if(is_node_type(e, "Call") && is_node_type(json_member(e, "func"), "Name"))
    {
      const std::string f =
        json_string(json_member(json_member(e, "func"), "id"));
      if(functions.count(f) != 0 && functions.at(f).second.empty())
        return returns_of(f);
    }
    const std::string c = category(e);
    if(c.empty())
      return {};
    return {c};
  };
  returns_of = [&](const std::string &f) -> std::set<std::string>
  {
    auto it = return_categories.find(f);
    if(it != return_categories.end())
      return it->second;
    auto &out = return_categories[f]; // empty while computing (recursion)
    std::set<std::string> cs;
    bool unknown = false;
    const jsont &fbody = json_member(*functions.at(f).first, "body");
    std::function<void(const jsont &)> rets = [&](const jsont &n)
    {
      if(n.is_array())
      {
        for(const auto &c : as_array(n))
          rets(c);
        return;
      }
      if(!n.is_object())
        return;
      if(
        is_node_type(n, "FunctionDef") || is_node_type(n, "AsyncFunctionDef") ||
        is_node_type(n, "ClassDef") || is_node_type(n, "Lambda"))
        return;
      if(is_node_type(n, "Yield") || is_node_type(n, "YieldFrom"))
        unknown = true;
      if(is_node_type(n, "Return"))
      {
        const jsont &v = json_member(n, "value");
        std::vector<const jsont *> leaves;
        std::function<void(const jsont &)> leaf = [&](const jsont &x)
        {
          if(is_node_type(x, "IfExp"))
          {
            leaf(json_member(x, "body"));
            leaf(json_member(x, "orelse"));
          }
          else
            leaves.push_back(&x);
        };
        if(v.is_null())
          cs.insert("None");
        else
          leaf(v);
        for(const jsont *l : leaves)
        {
          const auto lc = categories_of(*l);
          if(lc.empty())
            unknown = true;
          cs.insert(lc.begin(), lc.end());
        }
      }
      for(const auto &kv : to_json_object(n))
        if(kv.first != "_type")
          rets(kv.second);
    };
    rets(fbody);
    if(!is_stub_body(fbody) && !statements_cannot_complete(fbody))
      cs.insert("None");
    // Unknown returns: no categories (no widening from this call).
    if(!unknown)
      out = cs;
    return return_categories[f];
  };
  category = [&](const jsont &e) -> std::string
  {
    if(is_node_type(e, "Constant"))
    {
      const jsont &v = json_member(e, "value");
      if(v.is_null())
        return "None";
      if(v.is_true() || v.is_false())
        return "bool";
      if(v.is_string())
        return "str";
      if(v.is_number())
        return v.value.find_first_of(".eE") == std::string::npos ? "int"
                                                                 : "float";
      return "";
    }
    if(is_node_type(e, "JoinedStr"))
      return "str";
    if(is_node_type(e, "List") || is_node_type(e, "ListComp"))
      return "list";
    if(is_node_type(e, "Dict") || is_node_type(e, "DictComp"))
      return "dict";
    if(is_node_type(e, "Tuple"))
      return "tuple";
    if(is_node_type(e, "Set") || is_node_type(e, "SetComp"))
      return "set";
    if(is_node_type(e, "UnaryOp") && is_node_type(json_member(e, "op"), "USub"))
    {
      const jsont &o = json_member(e, "operand");
      if(is_node_type(o, "Constant") && json_member(o, "value").is_number())
        return json_member(o, "value").value.find_first_of(".eE") ==
                   std::string::npos
                 ? "int"
                 : "float";
    }
    return "";
  };

  // One scope: a function or method body (scope "f" or "C::m") or the
  // module body (scope ""). Nested functions, classes and lambdas are
  // other scopes, not followed.
  std::function<void(const jsont &, const std::string &, const std::string &)>
    walk_scope =
      [&](const jsont &stmts, const std::string &scope, const std::string &cls)
  {
    std::set<std::string> globals;
    std::function<void(const jsont &)> find_globals = [&](const jsont &n)
    {
      if(n.is_array())
      {
        for(const auto &c : as_array(n))
          find_globals(c);
        return;
      }
      if(!n.is_object())
        return;
      if(
        is_node_type(n, "FunctionDef") || is_node_type(n, "ClassDef") ||
        is_node_type(n, "Lambda"))
        return;
      if(is_node_type(n, "Global"))
        for(const auto &g : as_array(json_member(n, "names")))
          globals.insert(json_string(g));
      for(const auto &kv : to_json_object(n))
        if(kv.first != "_type")
          find_globals(kv.second);
    };
    if(!scope.empty())
      find_globals(stmts);
    const std::string self_name = [&]() -> std::string
    {
      if(cls.empty())
        return "";
      const auto ps = params_of(*functions.at(scope).first);
      return ps.empty() ? "" : ps.front();
    }();
    // The slot a container-valued expression denotes, if any.
    auto slot = [&](const jsont &e) -> std::string
    {
      if(is_node_type(e, "Name"))
      {
        const std::string n = json_string(json_member(e, "id"));
        if(scope.empty() || globals.count(n) != 0)
          return "python::" + n;
        return "python::" + scope + "::" + n;
      }
      if(
        is_node_type(e, "Attribute") && !self_name.empty() &&
        is_node_type(json_member(e, "value"), "Name") &&
        json_string(json_member(json_member(e, "value"), "id")) == self_name)
        return "field:" + cls + "." + json_string(json_member(e, "attr"));
      if(
        is_node_type(e, "Call") && is_node_type(json_member(e, "func"), "Name"))
      {
        const std::string f =
          json_string(json_member(json_member(e, "func"), "id"));
        if(functions.count(f) != 0)
          return "ret:" + f;
      }
      return "";
    };
    auto store = [&](const jsont &container, const jsont &value)
    {
      const std::string s = slot(container);
      const auto cs = categories_of(value);
      if(!s.empty() && !cs.empty())
      {
        categories[s].insert(cs.begin(), cs.end());
        mutated.insert(s);
      }
    };
    // The elements of the display \p v, stored into slot \p s (by a
    // binding when not \p mutation).
    auto store_display =
      [&](const std::string &s, const jsont &v, bool mutation)
    {
      if(s.empty())
        return;
      if(mutation)
        mutated.insert(s);
      if(
        is_node_type(v, "List") || is_node_type(v, "Set") ||
        is_node_type(v, "Tuple"))
      {
        for(const auto &e : as_array(json_member(v, "elts")))
        {
          const auto cs = categories_of(e);
          categories[s].insert(cs.begin(), cs.end());
        }
      }
      else if(is_node_type(v, "Dict"))
      {
        for(const auto &e : as_array(json_member(v, "values")))
        {
          const auto cs = categories_of(e);
          categories[s].insert(cs.begin(), cs.end());
        }
      }
    };
    std::function<void(const jsont &)> visit = [&](const jsont &n)
    {
      if(n.is_array())
      {
        for(const auto &c : as_array(n))
          visit(c);
        return;
      }
      if(!n.is_object())
        return;
      if(
        is_node_type(n, "FunctionDef") || is_node_type(n, "AsyncFunctionDef") ||
        is_node_type(n, "ClassDef") || is_node_type(n, "Lambda"))
        return;
      if(is_node_type(n, "Assign"))
      {
        const jsont &v = json_member(n, "value");
        for(const auto &t : as_array(json_member(n, "targets")))
        {
          if(is_node_type(t, "Name"))
          {
            const auto cs = categories_of(v);
            bound_categories[slot(t)].insert(cs.begin(), cs.end());
          }
          const std::string a = slot(t), b = slot(v);
          if(!a.empty() && !b.empty())
            uf.join(a, b);
          store_display(a, v, false);
          // x[k] = v stores v; x[i:j] = <display> stores its elements.
          if(is_node_type(t, "Subscript"))
          {
            if(is_node_type(json_member(t, "slice"), "Slice"))
              store_display(slot(json_member(t, "value")), v, true);
            else
              store(json_member(t, "value"), v);
          }
        }
      }
      else if(
        is_node_type(n, "AnnAssign") && !json_member(n, "value").is_null())
      {
        const jsont &t = json_member(n, "target");
        const jsont &v = json_member(n, "value");
        const std::string a = slot(t), b = slot(v);
        if(!a.empty() && !b.empty())
          uf.join(a, b);
        store_display(a, v, false);
      }
      else if(is_node_type(n, "AugAssign"))
        store_display(
          slot(json_member(n, "target")), json_member(n, "value"), true);
      else if(is_node_type(n, "Return") && !scope.empty())
      {
        const std::string b = slot(json_member(n, "value"));
        if(!b.empty())
          uf.join("ret:" + scope, b);
        store_display("ret:" + scope, json_member(n, "value"), false);
      }
      else if(is_node_type(n, "Call"))
      {
        const jsont &f = json_member(n, "func");
        const jsont &args = json_member(n, "args");
        const std::size_t n_args = args.is_array() ? as_array(args).size() : 0;
        auto nth = [&](std::size_t i) -> const jsont &
        {
          auto it = as_array(args).begin();
          std::advance(it, i);
          return *it;
        };
        if(is_node_type(f, "Attribute"))
        {
          const std::string m = json_string(json_member(f, "attr"));
          const jsont &recv = json_member(f, "value");
          if(m == "append" && n_args == 1)
            store(recv, nth(0));
          else if(m == "insert" && n_args == 2)
            store(recv, nth(1));
          else if(m == "extend" && n_args == 1)
            store_display(slot(recv), nth(0), true);
          else if(m == "setdefault" && n_args == 1)
          {
            const std::string s = slot(recv);
            if(!s.empty())
            {
              categories[s].insert("None");
              mutated.insert(s);
            }
          }
          else if(m == "setdefault" && n_args >= 2)
            store(recv, nth(1));
          // self.m(args): a method of this class.
          else if(
            !self_name.empty() && is_node_type(recv, "Name") &&
            json_string(json_member(recv, "id")) == self_name &&
            functions.count(cls + "::" + m) != 0)
          {
            const auto ps = params_of(*functions.at(cls + "::" + m).first);
            for(std::size_t i = 0; i < n_args && i + 1 < ps.size(); ++i)
            {
              const std::string a = slot(nth(i));
              if(!a.empty())
                uf.join(a, "python::" + cls + "::" + m + "::" + ps[i + 1]);
            }
          }
        }
        else if(is_node_type(f, "Name"))
        {
          const std::string fn = json_string(json_member(f, "id"));
          // f(args) binds f's parameters; C(args) binds C.__init__'s.
          std::string callee;
          std::size_t skip = 0;
          if(functions.count(fn) != 0 && functions.at(fn).second.empty())
            callee = fn;
          else if(classes.count(fn) != 0 && functions.count(fn + "::__init__"))
          {
            callee = fn + "::__init__";
            skip = 1;
          }
          if(!callee.empty())
          {
            const auto ps = params_of(*functions.at(callee).first);
            for(std::size_t i = 0; i < n_args && i + skip < ps.size(); ++i)
            {
              const std::string a = slot(nth(i));
              if(!a.empty())
                uf.join(a, "python::" + callee + "::" + ps[i + skip]);
            }
          }
        }
      }
      for(const auto &kv : to_json_object(n))
        if(kv.first != "_type")
          visit(kv.second);
    };
    visit(stmts);
  };
  walk_scope(body, "", "");
  for(const auto &[q, def] : functions)
    walk_scope(json_member(*def.first, "body"), q, def.second);

  std::map<std::string, std::set<std::string>> joined;
  for(const auto &[s, cs] : categories)
    joined[uf.find(s)].insert(cs.begin(), cs.end());
  std::set<std::string> mutated_roots;
  for(const auto &s : mutated)
    mutated_roots.insert(uf.find(s));
  std::set<std::string> widened_roots;
  for(const auto &[r, cs] : joined)
  {
    bool numeric_only = true;
    for(const auto &c : cs)
      numeric_only =
        numeric_only && (c == "int" || c == "float" || c == "bool");
    if(cs.size() >= 2 && !numeric_only && mutated_roots.count(r) != 0)
      widened_roots.insert(r);
  }
  // PLR 3.2: a name bound to None and to another value (here: a call of
  // a function that may return None, `x = 1; x = f()`) holds a tagged
  // value whichever binding comes first (as collect_none_rebound_names
  // does for the None literal).
  for(const auto &[s, cs] : bound_categories)
    if(cs.count("None") != 0 && cs.size() >= 2)
      none_rebound_names.insert(irep_idt{s});
  std::set<std::string> members;
  for(const auto &kv : uf.parent)
    members.insert(kv.first);
  for(const auto &kv : categories)
    members.insert(kv.first);
  for(const auto &m : members)
  {
    if(widened_roots.count(uf.find(m)) == 0)
      continue;
    if(m.rfind("python::", 0) == 0)
      container_pv_slots.insert(irep_idt{m});
    else if(m.rfind("field:", 0) == 0)
      container_pv_fields.insert(m.substr(6));
  }
}
