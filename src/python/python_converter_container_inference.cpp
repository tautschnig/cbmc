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
/// setdefault). A class with two categories (int, float and bool count as
/// distinct) has python_value elements at every member: the
/// names and parameters are recorded in container_pv_slots, the fields in
/// container_pv_fields (a returned list is reached through the local it
/// is returned from). A call of a function of the module has the
/// categories of the function's returns (with None when its body can
/// complete normally). Names bound to None and another category (from
/// such calls) are added to tagged_rebound_names. Only a class with a store into an existing object
/// (not just displays bound to names) widens. Stores of an unknown
/// category do not widen (the converter's own handling of them is
/// unchanged).

#include "python_converter.h"
#include "python_converter_helpers.h"
#include "python_value_type.h"

#include <algorithm>
#include <functional>
#include <tuple>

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

namespace
{
/// A scope of the module: the module body (scope ""), a function or
/// method body (scope "f", "C::m"), or a function nested in one
/// ("f::g", the converter's qualification of its locals).
struct inference_scopet
{
  std::string scope;
  std::string cls;
  const jsont *stmts = nullptr;
  const jsont *def = nullptr;
  const inference_scopet *parent = nullptr;
  std::vector<std::string> params;
  std::set<std::string> locals, globals, nonlocals;
};
} // namespace

void python_convertert::infer_container_element_classes(const jsont &body)
{
  if(!body.is_array())
    return;
  union_findt uf;
  // Element categories stored into or bound to each slot.
  std::map<std::string, std::set<std::string>> categories;
  // Slots with a store into an existing object (not just displays bound to
  // a name, which make new objects: `zs = [1]; zs = [(1, 2)]` binds two
  // lists of one category each).
  std::set<std::string> mutated;
  // Slots with a binding, a store or a use the pass does not follow (a
  // value of unknown category, an object passed to an unknown function or
  // stored as an element, a binding through a for target or a tuple
  // target, a parameter bound by a call the pass does not see): their
  // elements may have any category.
  std::set<std::string> unknown;
  // (container slot, element slot): an object of another slot stored as
  // an element of a container. When the element's class is held by
  // pointer (escaped heap class, below), the container's elements are
  // tagged (the object's pointer, boxed).
  std::set<std::pair<std::string, std::string>> holders;
  // (slot, node): a change of the object the slot refers to, in place (a
  // method that changes it, a subscript store or deletion, an augmented
  // assignment); an "elem:" slot is an element of the container slot after
  // the prefix. (name, container slot): the name bound to an element.
  std::vector<std::pair<std::string, const jsont *>> change_sites;
  // Library reference (dict views): `d.keys()`, `d.values()` and
  // `d.items()` are dynamic views of d, which the model copies where the
  // view is made. A view used up within its expression (iterated, a
  // membership test's operand, an argument of a built-in that builds a new
  // object, a method's receiver) sees d as it is; the others (bound,
  // stored, returned, passed on, wrapped in an iterator) are kept_views,
  // and view_sources holds their dicts' slots: changes of those are
  // reported (the floor below).
  std::set<const jsont *> kept_views;
  std::vector<std::string> view_sources;
  {
    static const std::set<std::string> consuming = {
      "len",
      "list",
      "sorted",
      "set",
      "frozenset",
      "tuple",
      "sum",
      "min",
      "max",
      "any",
      "all",
      "dict",
      "str",
      "repr",
      "bool"};
    auto is_view_call = [this](const jsont &x)
    {
      if(!is_node_type(x, "Call"))
        return false;
      const jsont &f = json_member(x, "func");
      if(!is_node_type(f, "Attribute"))
        return false;
      const std::string a = json_string(json_member(f, "attr"));
      const jsont &as = json_member(x, "args");
      const jsont &ks = json_member(x, "keywords");
      return (a == "keys" || a == "values" || a == "items") &&
             (!as.is_array() || as_array(as).empty()) &&
             (!ks.is_array() || as_array(ks).empty());
    };
    std::function<void(const jsont &, const jsont *, const std::string &)>
      walk = [&](const jsont &x, const jsont *parent, const std::string &key)
    {
      if(x.is_array())
      {
        for(const auto &e : as_array(x))
          walk(e, parent, key);
        return;
      }
      if(!x.is_object())
        return;
      if(is_view_call(x))
      {
        bool used_up = false;
        if(parent != nullptr)
        {
          const std::string pt = json_string(json_member(*parent, "_type"));
          if(
            (pt == "For" || pt == "AsyncFor" || pt == "comprehension") &&
            key == "iter")
            used_up = true;
          else if(
            pt == "Compare" || pt == "BinOp" || pt == "UnaryOp" ||
            pt == "Starred" || pt == "Expr" ||
            (pt == "Attribute" && key == "value"))
            used_up = true;
          else if(
            pt == "Call" && key == "args" &&
            is_node_type(json_member(*parent, "func"), "Name") &&
            consuming.count(json_string(
              json_member(json_member(*parent, "func"), "id"))) != 0)
            used_up = true;
        }
        if(!used_up)
          kept_views.insert(&x);
      }
      for(const auto &[k, v] : to_json_object(x))
        if(v.is_object() || v.is_array())
          walk(v, &x, k);
    };
    walk(body, nullptr, "");
  }
  std::vector<std::pair<std::string, std::string>> element_reads;
  // (name, element slot): `for name in [a, b]` binds the name to a and b
  std::vector<std::pair<std::string, std::string>> display_bindings;
  // (function, slot): a function returning the object of a slot
  std::set<std::pair<std::string, std::string>> return_sources;
  // (element slot, node): where an object is stored as an element; (slot,
  // node): where a slot is bound to a new object (a display)
  std::vector<std::pair<std::string, const jsont *>> store_events;
  std::vector<std::pair<std::string, const jsont *>> fresh_bindings;
  // Dicts whose values a method returns or a view yields (get, setdefault,
  // values, items, pop, popitem): the caller may change such a value in
  // place, so a list or dict value is held by reference (widened below).
  std::set<std::string> value_reads;
  // The kinds of object (list, dict, set, tuple) bound to each slot.
  std::map<std::string, std::set<std::string>> kinds;
  // The categories of the keys stored into each slot's dicts (displays,
  // `d[k] = v`, setdefault): with the values' (categories), a dict
  // parameter's key and value types.
  std::map<std::string, std::set<std::string>> key_categories;
  std::set<std::string> key_unknown;
  // (a, b, k): the elements of the object a slot a refers to are elements
  // of the object b refers to (`b = a + c`, `b.extend(a)`, `b = list(a)`);
  // with k, b is also of a's kind (`b = a[:]`).
  std::vector<std::tuple<std::string, std::string, bool>> flows;
  // The categories of the values bound to each name (`x = <value>`).
  std::map<std::string, std::set<std::string>> bound_categories;
  // The scalar annotations of names (AnnAssign).
  std::map<std::string, std::set<std::string>> annotated_categories;
  // Functions of the module, methods of its classes and functions nested
  // in them: qualified name -> scope.
  std::map<std::string, inference_scopet> scopes;
  std::set<std::string> classes, decorated;
  // The elements of comprehensions a binding records as held by its slot
  // (a name repeated at every position): not escapes.
  std::set<const jsont *> held_comprehension_elements;
  // Slots holding a record of the type analysis ("_rec": a name bound to
  // one, a parameter): their classes are records, not dicts (plan section
  // 16.3), which none of the decisions below apply to.
  std::set<std::string> record_slots;
  // Names bound to a conditional expression with an arm that is a slot.
  std::set<std::string> conditional_aliases;
  std::map<std::string, std::set<std::string>> class_bases_of;
  std::set<std::string> class_level_fields;
  // Fields of each attribute name: attr -> classes storing self.attr.
  std::map<std::string, std::set<std::string>> field_classes;

  auto params_of = [&](const jsont &def)
  {
    std::vector<std::string> ps;
    for(const char *g : {"posonlyargs", "args"})
    {
      const jsont &a = json_member(json_member(def, "args"), g);
      if(a.is_array())
        for(const auto &x : as_array(a))
          ps.push_back(json_string(json_member(x, "arg")));
    }
    return ps;
  };
  auto is_scope_node = [&](const jsont &n)
  {
    return is_node_type(n, "FunctionDef") ||
           is_node_type(n, "AsyncFunctionDef") || is_node_type(n, "ClassDef") ||
           is_node_type(n, "Lambda");
  };
  // Names bound in one scope (not in nested scopes; comprehension
  // variables are their own scope).
  auto collect_bound = [&](inference_scopet &si)
  {
    std::function<void(const jsont &)> target = [&](const jsont &t)
    {
      if(is_node_type(t, "Name"))
        si.locals.insert(json_string(json_member(t, "id")));
      else if(is_node_type(t, "Tuple") || is_node_type(t, "List"))
      {
        for(const auto &e : as_array(json_member(t, "elts")))
          target(e);
      }
      else if(is_node_type(t, "Starred"))
        target(json_member(t, "value"));
    };
    std::function<void(const jsont &)> walk = [&](const jsont &n)
    {
      if(n.is_array())
      {
        for(const auto &c : as_array(n))
          walk(c);
        return;
      }
      if(!n.is_object())
        return;
      if(
        is_node_type(n, "FunctionDef") || is_node_type(n, "AsyncFunctionDef") ||
        is_node_type(n, "ClassDef"))
      {
        si.locals.insert(json_string(json_member(n, "name")));
        return;
      }
      if(
        is_node_type(n, "Lambda") || is_node_type(n, "ListComp") ||
        is_node_type(n, "SetComp") || is_node_type(n, "DictComp") ||
        is_node_type(n, "GeneratorExp"))
        return;
      if(is_node_type(n, "Global"))
        for(const auto &g : as_array(json_member(n, "names")))
          si.globals.insert(json_string(g));
      if(is_node_type(n, "Nonlocal"))
        for(const auto &g : as_array(json_member(n, "names")))
          si.nonlocals.insert(json_string(g));
      if(is_node_type(n, "Assign"))
        for(const auto &t : as_array(json_member(n, "targets")))
          target(t);
      else if(
        is_node_type(n, "AnnAssign") || is_node_type(n, "AugAssign") ||
        is_node_type(n, "For") || is_node_type(n, "AsyncFor") ||
        is_node_type(n, "NamedExpr"))
        target(json_member(n, "target"));
      else if(is_node_type(n, "withitem"))
        target(json_member(n, "optional_vars"));
      else if(is_node_type(n, "ExceptHandler"))
      {
        const jsont &nm = json_member(n, "name");
        if(nm.is_string())
          si.locals.insert(json_string(nm));
      }
      else if(is_node_type(n, "Import") || is_node_type(n, "ImportFrom"))
        for(const auto &a : as_array(json_member(n, "names")))
        {
          const jsont &as = json_member(a, "asname");
          std::string nm = as.is_string() ? json_string(as)
                                          : json_string(json_member(a, "name"));
          si.locals.insert(nm.substr(0, nm.find('.')));
        }
      for(const auto &kv : to_json_object(n))
        if(kv.first != "_type")
          walk(kv.second);
    };
    walk(*si.stmts);
    for(const auto &p : si.params)
      si.locals.insert(p);
    for(const auto &g : si.globals)
      si.locals.erase(g);
    for(const auto &g : si.nonlocals)
      si.locals.erase(g);
  };
  // Register the functions nested in the statements of scope \p parent.
  std::function<void(const inference_scopet &)> register_nested =
    [&](const inference_scopet &parent)
  {
    std::function<void(const jsont &)> walk = [&](const jsont &n)
    {
      if(n.is_array())
      {
        for(const auto &c : as_array(n))
          walk(c);
        return;
      }
      if(!n.is_object())
        return;
      if(is_node_type(n, "FunctionDef") || is_node_type(n, "AsyncFunctionDef"))
      {
        const std::string q =
          parent.scope + "::" + json_string(json_member(n, "name"));
        if(scopes.count(q) != 0)
          return;
        inference_scopet &si = scopes[q];
        si.scope = q;
        si.stmts = &json_member(n, "body");
        si.def = &n;
        si.parent = &parent;
        si.params = params_of(n);
        const jsont &decs = json_member(n, "decorator_list");
        if(decs.is_array() && !as_array(decs).empty())
          decorated.insert(q);
        collect_bound(si);
        register_nested(si);
        return;
      }
      if(is_node_type(n, "ClassDef") || is_node_type(n, "Lambda"))
        return;
      for(const auto &kv : to_json_object(n))
        if(kv.first != "_type")
          walk(kv.second);
    };
    walk(*parent.stmts);
  };

  inference_scopet module_scope;
  module_scope.stmts = &body;
  collect_bound(module_scope);
  for(const auto &st : as_array(body))
  {
    auto add_def =
      [&](const jsont &d, const std::string &q, const std::string &c)
    {
      inference_scopet &si = scopes[q];
      si.scope = q;
      si.cls = c;
      si.stmts = &json_member(d, "body");
      si.def = &d;
      si.parent = &module_scope;
      si.params = params_of(d);
      const jsont &decs = json_member(d, "decorator_list");
      if(decs.is_array() && !as_array(decs).empty())
        decorated.insert(q);
      collect_bound(si);
    };
    if(is_node_type(st, "FunctionDef"))
      add_def(st, json_string(json_member(st, "name")), "");
    else if(is_node_type(st, "ClassDef"))
    {
      const std::string c = json_string(json_member(st, "name"));
      classes.insert(c);
      for(const auto &b : as_array(json_member(st, "bases")))
        if(is_node_type(b, "Name"))
          class_bases_of[c].insert(json_string(json_member(b, "id")));
      // A class attribute (`items = []` in the class body, or a field a
      // decorator's __init__ binds) is reached through self too.
      for(const auto &m : as_array(json_member(st, "body")))
      {
        std::vector<const jsont *> ts;
        if(is_node_type(m, "Assign"))
          for(const auto &t : as_array(json_member(m, "targets")))
            ts.push_back(&t);
        else if(is_node_type(m, "AnnAssign"))
          ts.push_back(&json_member(m, "target"));
        for(const jsont *t : ts)
          if(is_node_type(*t, "Name"))
            class_level_fields.insert(
              "field:" + c + "." + json_string(json_member(*t, "id")));
      }
      const jsont &cdecs = json_member(st, "decorator_list");
      const bool cdec = cdecs.is_array() && !as_array(cdecs).empty();
      for(const auto &m : as_array(json_member(st, "body")))
        if(is_node_type(m, "FunctionDef"))
        {
          const std::string q = c + "::" + json_string(json_member(m, "name"));
          add_def(m, q, c);
          if(cdec)
            decorated.insert(q);
        }
    }
  }
  {
    std::vector<std::string> top;
    for(const auto &kv : scopes)
      top.push_back(kv.first);
    for(const auto &q : top)
      register_nested(scopes.at(q));
  }

  // The slot of name \p n in scope \p si (PLR 4.2.2: a name bound in a
  // function is local to it unless declared global or nonlocal; a free
  // name refers to the nearest enclosing function that binds it, else to
  // the module).
  auto resolve = [&](const std::string &n, const inference_scopet &si)
  {
    if(si.scope.empty() || si.globals.count(n) != 0)
      return "python::" + n;
    if(si.locals.count(n) != 0)
      return "python::" + si.scope + "::" + n;
    for(const inference_scopet *p = si.parent;
        p != nullptr && !p->scope.empty();
        p = p->parent)
      if(p->locals.count(n) != 0 && p->globals.count(n) == 0)
        return "python::" + p->scope + "::" + n;
    return "python::" + n;
  };
  // The function a call of name \p n in \p si calls, and the number of
  // leading parameters the call does not bind (1 for a constructor).
  auto callee_of = [&](const std::string &n, const inference_scopet &si)
    -> std::pair<std::string, std::size_t>
  {
    const std::string r = resolve(n, si);
    const std::string q = r.substr(8);
    auto it = scopes.find(q);
    if(it != scopes.end() && it->second.cls.empty())
      return {q, 0};
    // A class without __init__ is initialised by its first base's (the
    // MRO for single inheritance).
    std::string c = q == n ? n : "";
    for(std::size_t depth = 0;
        !c.empty() && classes.count(c) != 0 && depth < 16;
        ++depth)
    {
      if(scopes.count(c + "::__init__") != 0)
        return {c + "::__init__", 1};
      auto b = class_bases_of.find(c);
      c = b != class_bases_of.end() && b->second.size() == 1
            ? *b->second.begin()
            : "";
    }
    return {"", 0};
  };

  // Scalar categories of names: "?" for a binding of unknown category.
  std::map<std::string, std::set<std::string>> env;
  auto annotation_category = [&](const jsont &a) -> std::string
  {
    if(!is_node_type(a, "Name"))
      return "";
    const std::string id = json_string(json_member(a, "id"));
    return id == "int" || id == "float" || id == "bool" || id == "str" ? id
                                                                       : "";
  };
  auto annotation_kind = [&](const jsont &a) -> std::string
  {
    const jsont &b = is_node_type(a, "Subscript") ? json_member(a, "value") : a;
    if(!is_node_type(b, "Name"))
      return "";
    const std::string id = json_string(json_member(b, "id"));
    if(id == "list" || id == "List")
      return "list";
    if(id == "dict" || id == "Dict")
      return "dict";
    return "";
  };
  std::map<std::string, std::set<std::string>> return_categories;
  std::function<std::set<std::string>(const std::string &)> returns_of;
  std::function<std::set<std::string>(
    const jsont &, const inference_scopet &, const std::set<std::string> &)>
    cats;
  cats = [&](
           const jsont &e,
           const inference_scopet &si,
           const std::set<std::string> &shadow) -> std::set<std::string>
  {
    auto num = [](const std::string &c)
    { return c == "int" || c == "float" || c == "bool"; };
    if(is_node_type(e, "Constant"))
    {
      const jsont &v = json_member(e, "value");
      if(v.is_null())
        return {"None"};
      if(v.is_true() || v.is_false())
        return {"bool"};
      if(v.is_string())
        return {"str"};
      if(v.is_number())
        return {
          v.value.find_first_of(".eE") == std::string::npos ? "int" : "float"};
      return {};
    }
    if(is_node_type(e, "JoinedStr"))
      return {"str"};
    if(is_node_type(e, "List") || is_node_type(e, "ListComp"))
      return {"list"};
    if(is_node_type(e, "Dict") || is_node_type(e, "DictComp"))
      return {"dict"};
    if(is_node_type(e, "Tuple"))
      return {"tuple"};
    if(is_node_type(e, "Set") || is_node_type(e, "SetComp"))
      return {"set"};
    if(is_node_type(e, "Compare"))
      return {"bool"};
    if(is_node_type(e, "Name"))
    {
      const std::string n = json_string(json_member(e, "id"));
      if(shadow.count(n) != 0)
        return {};
      auto it = env.find(resolve(n, si));
      if(it == env.end() || it->second.empty() || it->second.count("?") != 0)
        return {};
      return it->second;
    }
    if(is_node_type(e, "UnaryOp"))
    {
      const std::string op =
        json_string(json_member(json_member(e, "op"), "_type"));
      if(op == "Not")
        return {"bool"};
      const auto o = cats(json_member(e, "operand"), si, shadow);
      std::set<std::string> r;
      for(const auto &c : o)
      {
        if(!num(c) || (op == "Invert" && c == "float"))
          return {};
        r.insert(c == "bool" ? "int" : c); // -True is the int -1
      }
      return r;
    }
    if(is_node_type(e, "BinOp"))
    {
      const auto l = cats(json_member(e, "left"), si, shadow);
      const auto r = cats(json_member(e, "right"), si, shadow);
      if(l.empty() || r.empty())
        return {};
      const std::string op =
        json_string(json_member(json_member(e, "op"), "_type"));
      std::set<std::string> out;
      for(const auto &a : l)
        for(const auto &b : r)
        {
          if(num(a) && num(b))
          {
            // int ** int is an int for a non-negative exponent (a
            // constant here), a float for a negative one.
            const jsont &ex = json_member(e, "right");
            const bool nonneg_const =
              is_node_type(ex, "Constant") &&
              json_member(ex, "value").is_number() &&
              json_member(ex, "value").value.find_first_of("-.eE") ==
                std::string::npos;
            if(op == "Pow" && a != "float" && b != "float" && !nonneg_const)
              return {}; // int ** negative int is a float
            if(op == "Div" || a == "float" || b == "float")
              out.insert("float");
            else if(
              (op == "BitAnd" || op == "BitOr" || op == "BitXor") &&
              a == "bool" && b == "bool")
              out.insert("bool");
            else
              out.insert("int");
          }
          else if(a == "str" && b == "str" && op == "Add")
            out.insert("str");
          else if(a == "str" && op == "Mod")
            out.insert("str");
          else if(
            op == "Mult" && ((a == "str" && (b == "int" || b == "bool")) ||
                             (b == "str" && (a == "int" || a == "bool"))))
            out.insert("str");
          else
            return {};
        }
      return out;
    }
    if(is_node_type(e, "BoolOp") || is_node_type(e, "IfExp"))
    {
      std::vector<const jsont *> ops;
      if(is_node_type(e, "IfExp"))
        ops = {&json_member(e, "body"), &json_member(e, "orelse")};
      else
        for(const auto &v : as_array(json_member(e, "values")))
          ops.push_back(&v);
      std::set<std::string> out;
      for(const jsont *o : ops)
      {
        const auto c = cats(*o, si, shadow);
        if(c.empty())
          return {};
        out.insert(c.begin(), c.end());
      }
      return out;
    }
    if(is_node_type(e, "Call") && is_node_type(json_member(e, "func"), "Name"))
    {
      const std::string f =
        json_string(json_member(json_member(e, "func"), "id"));
      if(shadow.count(f) == 0 && resolve(f, si) == "python::" + f)
      {
        if(f == "int" || f == "len" || f == "ord")
          return {"int"};
        if(f == "float")
          return {"float"};
        if(f == "bool")
          return {"bool"};
        if(f == "str" || f == "repr" || f == "chr")
          return {"str"};
      }
      const auto ce = callee_of(f, si);
      if(!ce.first.empty() && ce.second == 0 && shadow.count(f) == 0)
        return returns_of(ce.first);
    }
    return {};
  };
  returns_of = [&](const std::string &f) -> std::set<std::string>
  {
    auto it = return_categories.find(f);
    if(it != return_categories.end())
      return it->second;
    return_categories[f]; // empty while computing (recursion)
    const inference_scopet &fs = scopes.at(f);
    std::set<std::string> cs;
    bool unk = false;
    std::function<void(const jsont &)> rets = [&](const jsont &n)
    {
      if(n.is_array())
      {
        for(const auto &c : as_array(n))
          rets(c);
        return;
      }
      if(!n.is_object() || is_scope_node(n))
        return;
      if(is_node_type(n, "Yield") || is_node_type(n, "YieldFrom"))
        unk = true;
      if(is_node_type(n, "Return"))
      {
        const jsont &v = json_member(n, "value");
        if(v.is_null())
          cs.insert("None");
        else
        {
          const auto lc = cats(v, fs, {});
          if(lc.empty())
            unk = true;
          cs.insert(lc.begin(), lc.end());
        }
      }
      for(const auto &kv : to_json_object(n))
        if(kv.first != "_type")
          rets(kv.second);
    };
    rets(*fs.stmts);
    if(!is_stub_body(*fs.stmts) && !statements_cannot_complete(*fs.stmts))
      cs.insert("None");
    std::set<std::string> result;
    if(!unk)
      result = cs;
    return_categories[f] = result;
    return result;
  };
  // Categories of the parameters: annotations (int, float, bool, str) and
  // the call-site inference of unannotated ones (pass 0.28); a violated
  // annotation is widened and unknown here.
  auto seed_params = [&](const inference_scopet &si)
  {
    if(si.def == nullptr)
      return;
    std::vector<const jsont *> pnodes;
    for(const char *g : {"posonlyargs", "args"})
    {
      const jsont &a = json_member(json_member(*si.def, "args"), g);
      if(a.is_array())
        for(const auto &x : as_array(a))
          pnodes.push_back(&x);
    }
    const bool ctor = si.scope.size() > 10 &&
                      si.scope.rfind("::__init__") == si.scope.size() - 10;
    auto v_it = violated_annotation_params.find(si.scope);
    for(std::size_t i = 0; i < pnodes.size(); ++i)
    {
      const std::string pn = json_string(json_member(*pnodes[i], "arg"));
      const std::string ps = "python::" + si.scope + "::" + pn;
      const jsont &ann = json_member(*pnodes[i], "annotation");
      std::string c = annotation_category(ann);
      const std::size_t adj = ctor ? 1 : 0;
      if(
        v_it != violated_annotation_params.end() && i >= adj &&
        v_it->second.count(i - adj) != 0)
        c.clear();
      if(ann.is_null() && si.cls.empty())
      {
        auto f_it = inferred_param_types.find(si.scope);
        if(f_it != inferred_param_types.end())
        {
          auto p_it = f_it->second.find(i);
          if(p_it != f_it->second.end())
          {
            const typet &t = p_it->second;
            c = t == python_int_type()      ? "int"
                : t == double_type()        ? "float"
                : t == bool_typet{}         ? "bool"
                : t == python_string_type() ? "str"
                                            : "";
          }
        }
      }
      env[ps] = {c.empty() ? std::string{"?"} : c};
      const std::string k = annotation_kind(ann);
      if(!k.empty())
        kinds[ps].insert(k);
    }
  };
  // Scalar bindings of names in one scope.
  auto env_pass = [&](const inference_scopet &si)
  {
    std::function<void(const jsont &, const std::set<std::string> &)> bind =
      [&](const jsont &t, const std::set<std::string> &c)
    {
      if(is_node_type(t, "Name"))
      {
        auto &e = env[resolve(json_string(json_member(t, "id")), si)];
        if(c.empty())
          e.insert("?");
        else
          e.insert(c.begin(), c.end());
      }
      else if(is_node_type(t, "Tuple") || is_node_type(t, "List"))
      {
        for(const auto &x : as_array(json_member(t, "elts")))
          bind(x, {});
      }
      else if(is_node_type(t, "Starred"))
        bind(json_member(t, "value"), {});
    };
    std::function<void(const jsont &)> walk = [&](const jsont &n)
    {
      if(n.is_array())
      {
        for(const auto &c : as_array(n))
          walk(c);
        return;
      }
      if(!n.is_object())
        return;
      if(
        is_node_type(n, "FunctionDef") || is_node_type(n, "AsyncFunctionDef") ||
        is_node_type(n, "ClassDef"))
      {
        env[resolve(json_string(json_member(n, "name")), si)].insert("?");
        return;
      }
      if(
        is_node_type(n, "Lambda") || is_node_type(n, "ListComp") ||
        is_node_type(n, "SetComp") || is_node_type(n, "DictComp") ||
        is_node_type(n, "GeneratorExp"))
        return;
      if(is_node_type(n, "Assign"))
      {
        const auto c = cats(json_member(n, "value"), si, {});
        for(const auto &t : as_array(json_member(n, "targets")))
          bind(t, c);
      }
      else if(
        is_node_type(n, "AnnAssign") && !json_member(n, "value").is_null())
      {
        auto c = cats(json_member(n, "value"), si, {});
        const std::string a = annotation_category(json_member(n, "annotation"));
        if(c.empty() && !a.empty())
          c = {a}; // the slot's type; another value is coerced into it
        bind(json_member(n, "target"), c);
      }
      else if(is_node_type(n, "AugAssign"))
      {
        json_objectt bin;
        bin["_type"] = json_stringt{"BinOp"};
        bin["left"] = json_member(n, "target");
        bin["op"] = json_member(n, "op");
        bin["right"] = json_member(n, "value");
        bind(json_member(n, "target"), cats(bin, si, {}));
      }
      else if(is_node_type(n, "For") || is_node_type(n, "AsyncFor"))
      {
        const jsont &it = json_member(n, "iter");
        const bool range =
          is_node_type(it, "Call") &&
          is_node_type(json_member(it, "func"), "Name") &&
          json_string(json_member(json_member(it, "func"), "id")) == "range";
        bind(
          json_member(n, "target"),
          range ? std::set<std::string>{"int"} : std::set<std::string>{});
      }
      else if(is_node_type(n, "NamedExpr"))
        bind(json_member(n, "target"), cats(json_member(n, "value"), si, {}));
      else if(is_node_type(n, "withitem"))
      {
        if(!json_member(n, "optional_vars").is_null())
          bind(json_member(n, "optional_vars"), {});
      }
      else if(is_node_type(n, "ExceptHandler"))
      {
        const jsont &nm = json_member(n, "name");
        if(nm.is_string())
          env[resolve(json_string(nm), si)].insert("?");
      }
      else if(is_node_type(n, "Import") || is_node_type(n, "ImportFrom"))
        for(const auto &a : as_array(json_member(n, "names")))
        {
          const jsont &as = json_member(a, "asname");
          std::string nm = as.is_string() ? json_string(as)
                                          : json_string(json_member(a, "name"));
          env[resolve(nm.substr(0, nm.find('.')), si)].insert("?");
        }
      for(const auto &kv : to_json_object(n))
        if(kv.first != "_type")
          walk(kv.second);
    };
    walk(*si.stmts);
  };
  for(auto &kv : scopes)
    seed_params(kv.second);
  // Two passes: a name's category is known from its bindings, which may
  // follow textually (a loop, a function defined before its caller).
  for(int pass = 0; pass < 2; ++pass)
  {
    return_categories.clear();
    env_pass(module_scope);
    for(const auto &kv : scopes)
      env_pass(kv.second);
  }
  return_categories.clear();

  // Loads of each name and attribute (annotations excluded) and the calls
  // of each the walk below binds: a function whose name is loaded other
  // than as the callee of a call the walk sees (passed as a value,
  // decorated, called from a class body) may be called with any argument.
  // Loads of names that refer to a module-level definition (PLR 4.2.2:
  // a local or parameter of the same name does not) are counted by the
  // scope walk below (module_loads); attribute loads by name.
  std::map<std::string, std::size_t> name_loads, attr_loads;
  std::map<std::string, std::size_t> seen_name_calls, seen_attr_calls;
  {
    std::function<void(const jsont &)> count = [&](const jsont &n)
    {
      if(n.is_array())
      {
        for(const auto &c : as_array(n))
          count(c);
        return;
      }
      if(!n.is_object())
        return;
      if(is_node_type(n, "Attribute"))
        attr_loads[json_string(json_member(n, "attr"))]++;
      for(const auto &kv : to_json_object(n))
        if(
          kv.first != "_type" && kv.first != "annotation" &&
          kv.first != "returns")
          count(kv.second);
    };
    count(body);
  }
  // A Name node in scope si (not shadowed) that refers to a module name.
  auto count_module_load = [&](
                             const jsont &n,
                             const inference_scopet &si,
                             const std::set<std::string> &shadow)
  {
    const std::string id = json_string(json_member(n, "id"));
    if(shadow.count(id) == 0 && resolve(id, si) == "python::" + id)
      name_loads[id]++;
  };

  // Tuple displays not bound to a slot (an element of a display, an
  // argument, a loop's iterable): each one a holder of its elements.
  std::size_t anonymous_tuples = 0;
  // One scope's statements.
  auto walk_scope = [&](const inference_scopet &si)
  {
    const std::string self_name =
      si.cls.empty() || si.params.empty() ? "" : si.params.front();
    std::set<std::string> shadow;
    auto mark = [&](const std::string &s)
    {
      if(!s.empty())
        unknown.insert(s);
    };
    // The slot a container-valued expression denotes, if any.
    std::function<std::string(const jsont &)> slot =
      [&](const jsont &e) -> std::string
    {
      if(is_node_type(e, "Name"))
      {
        const std::string n = json_string(json_member(e, "id"));
        if(shadow.count(n) != 0)
          return "";
        return resolve(n, si);
      }
      if(is_node_type(e, "Attribute"))
      {
        const jsont &v = json_member(e, "value");
        const std::string a = json_string(json_member(e, "attr"));
        if(
          !self_name.empty() && is_node_type(v, "Name") &&
          json_string(json_member(v, "id")) == self_name &&
          shadow.count(self_name) == 0)
          return "field:" + si.cls + "." + a;
        return "attr:" + a;
      }
      if(
        is_node_type(e, "Call") && is_node_type(json_member(e, "func"), "Name"))
      {
        const std::string f =
          json_string(json_member(json_member(e, "func"), "id"));
        if(shadow.count(f) != 0)
          return "";
        const auto ce = callee_of(f, si);
        if(!ce.first.empty() && ce.second == 0)
          return "ret:" + ce.first;
      }
      // The result of a method of a class of the module (any class
      // defining it: the receiver's class is not known here).
      if(
        is_node_type(e, "Call") &&
        is_node_type(json_member(e, "func"), "Attribute"))
      {
        const std::string m =
          json_string(json_member(json_member(e, "func"), "attr"));
        for(const auto &c : classes)
          if(scopes.count(c + "::" + m) != 0)
            return "mret:" + m;
      }
      return "";
    };
    // The container the element goes into (set by store and store_display).
    std::string holder;
    std::function<void(const jsont &)> escape_into;
    // The elements of the tuple display \p e, held by it (PLR 3.1: a tuple
    // holds references to its elements): a tuple holder of its own.
    auto hold_in_tuple = [&](const jsont &e)
    {
      const std::string saved = holder;
      holder = "tuple#" + std::to_string(anonymous_tuples++);
      kinds[holder].insert("tuple");
      for(const auto &v : as_array(json_member(e, "elts")))
        escape_into(v);
      holder = saved;
    };
    std::function<void(const jsont &)> escape = [&](const jsont &e)
    {
      const std::string s = slot(e);
      if(!s.empty() && s.rfind("ret:", 0) != 0)
        mark(s);
      if(is_node_type(e, "IfExp"))
      {
        escape(json_member(e, "body"));
        escape(json_member(e, "orelse"));
      }
      else if(is_node_type(e, "BoolOp"))
      {
        for(const auto &v : as_array(json_member(e, "values")))
          escape(v);
      }
      else if(is_node_type(e, "NamedExpr"))
        escape(json_member(e, "value"));
      else if(is_node_type(e, "Tuple"))
        hold_in_tuple(e);
      else if(is_node_type(e, "List") || is_node_type(e, "Set"))
      {
        for(const auto &v : as_array(json_member(e, "elts")))
          escape(v);
      }
      else if(is_node_type(e, "Dict"))
      {
        for(const auto &v : as_array(json_member(e, "values")))
          escape(v);
      }
      else if(is_node_type(e, "Starred"))
        escape(json_member(e, "value"));
    };
    // An object stored as an element: reached through the container.
    escape_into = [&](const jsont &e)
    {
      const std::string s = slot(e);
      // Into a container slot: recorded (decided below by the holder's
      // kind). Into an unknown container: unknown, as escape does.
      if(
        !s.empty() && s.rfind("ret:", 0) != 0 && s.rfind("mret:", 0) != 0 &&
        !holder.empty())
      {
        holders.emplace(holder, s);
        store_events.emplace_back(s, &e);
      }
      else if(!s.empty() && s.rfind("ret:", 0) != 0)
        mark(s);
      if(is_node_type(e, "IfExp"))
      {
        escape_into(json_member(e, "body"));
        escape_into(json_member(e, "orelse"));
      }
      else if(is_node_type(e, "BoolOp"))
      {
        for(const auto &v : as_array(json_member(e, "values")))
          escape_into(v);
      }
      else if(is_node_type(e, "NamedExpr"))
        escape_into(json_member(e, "value"));
      else if(is_node_type(e, "Tuple"))
        hold_in_tuple(e);
      else if(is_node_type(e, "List") || is_node_type(e, "Set"))
      {
        for(const auto &v : as_array(json_member(e, "elts")))
          escape_into(v);
      }
      else if(is_node_type(e, "Dict"))
      {
        for(const auto &v : as_array(json_member(e, "values")))
          escape_into(v);
      }
      else if(is_node_type(e, "Starred"))
        escape(json_member(e, "value"));
    };
    // One element \p v stored into the object slot \p s refers to.
    auto store = [&](const std::string &s, const jsont &v)
    {
      holder = s;
      escape_into(v); // an object stored as an element is reached through it
      holder.clear();
      if(s.empty())
        return;
      const auto cs = cats(v, si, shadow);
      if(cs.empty())
        mark(s);
      categories[s].insert(cs.begin(), cs.end());
      mutated.insert(s);
    };
    // The key \p k stored into the dict slot \p s refers to (for a list,
    // an index: ignored there).
    auto store_key = [&](const std::string &s, const jsont &k)
    {
      if(s.empty())
        return;
      const auto kc = cats(k, si, shadow);
      if(kc.empty())
        key_unknown.insert(s);
      key_categories[s].insert(kc.begin(), kc.end());
    };
    // The elements of the display \p v, stored into slot \p s (by a
    // binding when not \p mutation).
    auto store_display =
      [&](const std::string &s, const jsont &v, bool mutation)
    {
      std::vector<const jsont *> elems;
      std::string k;
      if(
        is_node_type(v, "List") || is_node_type(v, "Set") ||
        is_node_type(v, "Tuple"))
      {
        k = is_node_type(v, "List")  ? "list"
            : is_node_type(v, "Set") ? "set"
                                     : "tuple";
        for(const auto &e : as_array(json_member(v, "elts")))
          elems.push_back(&e);
      }
      else if(is_node_type(v, "Dict"))
      {
        k = "dict";
        for(const auto &e : as_array(json_member(v, "values")))
          elems.push_back(&e);
      }
      holder = s;
      for(const jsont *e : elems)
        escape_into(*e);
      holder.clear();
      if(s.empty())
        return;
      if(is_node_type(v, "Dict"))
        for(const auto &key : as_array(json_member(v, "keys")))
        {
          // A `**d` entry has a null key.
          const auto kc =
            key.is_null() ? std::set<std::string>{} : cats(key, si, shadow);
          if(kc.empty())
            mark(s);
          key_categories[s].insert(kc.begin(), kc.end());
        }
      if(mutation)
        mutated.insert(s);
      if(!k.empty() && !mutation)
        kinds[s].insert(k);
      for(const jsont *e : elems)
      {
        const auto cs = cats(*e, si, shadow);
        if(cs.empty() || is_node_type(*e, "Starred"))
          mark(s);
        categories[s].insert(cs.begin(), cs.end());
      }
    };
    auto is_display = [&](const jsont &v)
    {
      return is_node_type(v, "List") || is_node_type(v, "Set") ||
             is_node_type(v, "Tuple") || is_node_type(v, "Dict");
    };
    // The elements of \p v, added to the object slot \p s refers to
    // (extend, +=, a slice store).
    auto store_elements = [&](const std::string &s, const jsont &v)
    {
      if(is_display(v))
      {
        store_display(s, v, true);
        return;
      }
      // (the elements of a str are strs)
      if(is_node_type(v, "Constant") && json_member(v, "value").is_string())
      {
        store(s, v);
        return;
      }
      if(s.empty())
        return;
      mutated.insert(s);
      const std::string vs = slot(v);
      if(!vs.empty())
        flows.emplace_back(vs, s, false);
      else
        mark(s);
    };
    // Slot \p s bound to the value \p v.
    std::function<void(const std::string &, const jsont &)> bind_slot =
      [&](const std::string &s, const jsont &v)
    {
      if(is_node_type(v, "IfExp"))
      {
        // A name bound to one of two objects (PLR 6.13): the converter
        // can only express that with a pointer.
        if(
          s.rfind("python::", 0) == 0 &&
          (!slot(json_member(v, "body")).empty() ||
           !slot(json_member(v, "orelse")).empty()))
          conditional_aliases.insert(s);
        bind_slot(s, json_member(v, "body"));
        bind_slot(s, json_member(v, "orelse"));
        return;
      }
      if(is_node_type(v, "BoolOp"))
      {
        for(const auto &x : as_array(json_member(v, "values")))
          bind_slot(s, x);
        return;
      }
      if(is_node_type(v, "NamedExpr"))
      {
        bind_slot(slot(json_member(v, "target")), json_member(v, "value"));
        bind_slot(s, json_member(v, "target"));
        return;
      }
      const std::string vs = slot(v);
      if(!vs.empty())
      {
        if(!s.empty())
          uf.join(s, vs);
        else if(vs.rfind("ret:", 0) != 0)
          mark(vs);
        return;
      }
      if(is_display(v))
      {
        store_display(s, v, false);
        if(!s.empty())
          fresh_bindings.emplace_back(s, &v);
        return;
      }
      if(s.empty())
        return;
      // `[d] * n`, a + b, list(a), sorted(a), a[i:j], a comprehension.
      if(is_node_type(v, "BinOp"))
      {
        const std::string op =
          json_string(json_member(json_member(v, "op"), "_type"));
        const jsont &l = json_member(v, "left");
        const jsont &r = json_member(v, "right");
        if(op == "Mult" && (is_node_type(l, "List") || is_node_type(r, "List")))
        {
          store_display(s, is_node_type(l, "List") ? l : r, false);
          return;
        }
        if(op == "Add")
        {
          bool any = false;
          for(const jsont *o : {&l, &r})
          {
            if(is_node_type(*o, "List"))
            {
              store_display(s, *o, false);
              any = true;
            }
            else if(!slot(*o).empty())
            {
              flows.emplace_back(slot(*o), s, true);
              any = true;
            }
            else
              mark(s);
          }
          if(any)
            return;
        }
        mark(s);
        return;
      }
      if(
        is_node_type(v, "Subscript") &&
        is_node_type(json_member(v, "slice"), "Slice") &&
        !slot(json_member(v, "value")).empty())
      {
        flows.emplace_back(slot(json_member(v, "value")), s, true);
        return;
      }
      if(
        is_node_type(v, "Call") && is_node_type(json_member(v, "func"), "Name"))
      {
        const std::string f =
          json_string(json_member(json_member(v, "func"), "id"));
        const jsont &args = json_member(v, "args");
        if(
          (f == "list" || f == "sorted") && shadow.count(f) == 0 &&
          resolve(f, si) == "python::" + f && args.is_array() &&
          as_array(args).size() == 1 && json_member(v, "keywords").is_array() &&
          (f == "sorted" || as_array(json_member(v, "keywords")).empty()))
        {
          const jsont &a = *as_array(args).begin();
          kinds[s].insert("list");
          if(!slot(a).empty())
            flows.emplace_back(slot(a), s, false);
          else if(
            is_node_type(a, "Call") &&
            is_node_type(json_member(a, "func"), "Name") &&
            json_string(json_member(json_member(a, "func"), "id")) == "range")
            categories[s].insert("int");
          else if(is_display(a))
          {
            for(const auto &e : as_array(json_member(a, "elts")))
            {
              const auto cs = cats(e, si, shadow);
              if(cs.empty())
                mark(s);
              categories[s].insert(cs.begin(), cs.end());
            }
          }
          else
            mark(s);
          return;
        }
      }
      if(is_node_type(v, "ListComp") || is_node_type(v, "SetComp"))
      {
        kinds[s].insert(is_node_type(v, "ListComp") ? "list" : "set");
        // Element categories with the comprehension's variables: an int
        // for a range, unknown otherwise.
        std::set<std::string> saved = shadow;
        bool ok = true;
        for(const auto &g : as_array(json_member(v, "generators")))
        {
          const jsont &t = json_member(g, "target");
          const jsont &it = json_member(g, "iter");
          if(
            is_node_type(t, "Name") && is_node_type(it, "Call") &&
            is_node_type(json_member(it, "func"), "Name") &&
            json_string(json_member(json_member(it, "func"), "id")) == "range")
            env["comp:" + json_string(json_member(t, "id"))] = {"int"};
          else
            ok = false;
        }
        std::set<std::string> cs;
        if(ok)
        {
          // Names of the comprehension's variables are ints here.
          std::function<bool(const jsont &)> only_range_vars =
            [&](const jsont &x) -> bool
          {
            if(is_node_type(x, "Name"))
              return env.count("comp:" + json_string(json_member(x, "id"))) !=
                     0;
            if(is_node_type(x, "Constant"))
              return json_member(x, "value").is_number();
            if(is_node_type(x, "BinOp"))
              return only_range_vars(json_member(x, "left")) &&
                     only_range_vars(json_member(x, "right")) &&
                     json_string(json_member(json_member(x, "op"), "_type")) !=
                       "Div" &&
                     json_string(json_member(json_member(x, "op"), "_type")) !=
                       "Pow";
            return false;
          };
          const jsont &elt = json_member(v, "elt");
          if(only_range_vars(elt))
          {
            std::function<bool(const jsont &)> has_float =
              [&](const jsont &x) -> bool
            {
              if(is_node_type(x, "Constant"))
                return json_member(x, "value").value.find_first_of(".eE") !=
                       std::string::npos;
              if(is_node_type(x, "BinOp"))
                return has_float(json_member(x, "left")) ||
                       has_float(json_member(x, "right"));
              return false;
            };
            cs.insert(has_float(elt) ? "float" : "int");
          }
        }
        // PLR 3.1, 6.2.4: an element that is a list or dict display is a
        // new object at each iteration, which the comprehension's list
        // holds (`for q in rows: q.append(x)` changes rows's lists).
        const jsont &elt = json_member(v, "elt");
        if(
          is_node_type(v, "ListComp") &&
          (is_node_type(elt, "List") || is_node_type(elt, "ListComp")))
          cs = {"list"};
        else if(
          is_node_type(v, "ListComp") &&
          (is_node_type(elt, "Dict") || is_node_type(elt, "DictComp")))
          cs = {"dict"};
        // An element that is a name of the enclosing scope (not a target of
        // the comprehension) is the same object at each iteration, which
        // the comprehension's list holds (`[a for i in r]` repeats a).
        else if(is_node_type(v, "ListComp") && is_node_type(elt, "Name"))
        {
          std::set<std::string> targets;
          std::function<void(const jsont &)> tnames = [&](const jsont &t)
          {
            if(is_node_type(t, "Name"))
              targets.insert(json_string(json_member(t, "id")));
            else if(is_node_type(t, "Tuple") || is_node_type(t, "List"))
              for(const auto &e : as_array(json_member(t, "elts")))
                tnames(e);
          };
          for(const auto &g : as_array(json_member(v, "generators")))
            tnames(json_member(g, "target"));
          const std::string en = json_string(json_member(elt, "id"));
          if(targets.count(en) == 0)
          {
            shadow = saved;
            const auto ec = cats(elt, si, shadow);
            if(
              ec == std::set<std::string>{"list"} ||
              ec == std::set<std::string>{"dict"})
            {
              cs = ec;
              holder = s;
              escape_into(elt);
              holder.clear();
              held_comprehension_elements.insert(&elt);
            }
          }
        }
        for(auto it = env.begin(); it != env.end();)
          it = it->first.rfind("comp:", 0) == 0 ? env.erase(it) : std::next(it);
        shadow = saved;
        if(cs.empty())
          mark(s);
        categories[s].insert(cs.begin(), cs.end());
        return;
      }
      // Any other value: an object the pass does not follow (or no
      // container at all).
      mark(s);
    };
    std::function<void(const jsont &, const jsont &)> bind_target =
      [&](const jsont &t, const jsont &v)
    {
      if(is_node_type(t, "Name"))
      {
        const std::string s = slot(t);
        if(json_member(v, "_rec").is_array() && !s.empty())
          record_slots.insert(s);
        const auto cs = cats(v, si, shadow);
        if(!s.empty())
          bound_categories[s].insert(cs.begin(), cs.end());
        bind_slot(s, v);
      }
      else if(is_node_type(t, "Attribute"))
      {
        const std::string a = slot(t);
        bind_slot(a, v);
        // PLR 3.1: an attribute of an object whose class is not known here
        // may be one the class does not declare (a tagged attribute): the
        // object stored is held there as a tagged value, by its pointer
        // only when its class is an escaped heap class (below)
        const std::string vs = slot(v);
        if(
          a.rfind("attr:", 0) == 0 && !vs.empty() && vs.rfind("ret:", 0) != 0 &&
          vs.rfind("mret:", 0) != 0)
          holders.emplace("attrhold:" + a.substr(5), vs);
      }
      else if(is_node_type(t, "Subscript"))
      {
        const std::string c = slot(json_member(t, "value"));
        if(is_node_type(json_member(t, "slice"), "Slice"))
          store_elements(c, v);
        else
        {
          store(c, v);
          store_key(c, json_member(t, "slice"));
        }
      }
      else
      {
        // A tuple or starred target: each element is bound to a value the
        // pass does not follow.
        std::function<void(const jsont &)> each = [&](const jsont &x)
        {
          if(is_node_type(x, "Tuple") || is_node_type(x, "List"))
          {
            for(const auto &e : as_array(json_member(x, "elts")))
              each(e);
          }
          else if(is_node_type(x, "Starred"))
            each(json_member(x, "value"));
          else if(is_node_type(x, "Subscript"))
            mark(slot(json_member(x, "value")));
          else
            mark(slot(x));
        };
        each(t);
        escape(v);
      }
    };
    // Parameters of \p callee bound by the arguments of \p call (the
    // first \p skip parameters are bound otherwise).
    auto bind_args =
      [&](const std::string &callee, std::size_t skip, const jsont &call)
    {
      const auto &ps = scopes.at(callee).params;
      const jsont &args = json_member(call, "args");
      const jsont &kws = json_member(call, "keywords");
      bool opaque = false;
      std::size_t i = 0;
      if(args.is_array())
        for(const auto &a : as_array(args))
        {
          if(is_node_type(a, "Starred"))
          {
            opaque = true;
            escape(a);
            continue;
          }
          if(i + skip < ps.size())
            bind_slot("python::" + callee + "::" + ps[i + skip], a);
          else
            escape(a);
          ++i;
        }
      if(kws.is_array())
        for(const auto &k : as_array(kws))
        {
          const jsont &kn = json_member(k, "arg");
          const jsont &kv = json_member(k, "value");
          if(!kn.is_string())
          {
            opaque = true;
            escape(kv);
            continue;
          }
          const std::string n = json_string(kn);
          if(
            std::find(ps.begin() + std::min(skip, ps.size()), ps.end(), n) !=
            ps.end())
            bind_slot("python::" + callee + "::" + n, kv);
          else
            escape(kv);
        }
      if(opaque)
        for(std::size_t j = skip; j < ps.size(); ++j)
          mark("python::" + callee + "::" + ps[j]);
    };
    static const std::set<std::string> readonly_builtins = {
      "len",    "sum",    "min",        "max",       "sorted", "list",
      "tuple",  "set",    "frozenset",  "enumerate", "zip",    "reversed",
      "any",    "all",    "print",      "str",       "repr",   "isinstance",
      "id",     "iter",   "hash",       "bool",      "int",    "float",
      "range",  "abs",    "round",      "type",      "ord",    "chr",
      "format", "divmod", "issubclass", "callable"};
    static const std::set<std::string> readonly_methods = {
      "pop",      "remove",     "clear",    "sort",   "reverse", "index",
      "count",    "copy",       "keys",     "values", "items",   "get",
      "join",     "startswith", "endswith", "split",  "strip",   "lower",
      "upper",    "find",       "replace",  "format", "popitem", "discard",
      "issubset", "issuperset"};
    std::function<void(const jsont &)> visit;
    auto visit_call = [&](const jsont &n)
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
      auto escape_all = [&]()
      {
        if(args.is_array())
          for(const auto &a : as_array(args))
            escape(a);
        const jsont &kws = json_member(n, "keywords");
        if(kws.is_array())
          for(const auto &k : as_array(kws))
            escape(json_member(k, "value"));
      };
      if(is_node_type(f, "Attribute"))
      {
        const std::string m = json_string(json_member(f, "attr"));
        const jsont &recv = json_member(f, "value");
        const std::string rs = slot(recv);
        seen_attr_calls[m]++;
        if(
          !rs.empty() && (m == "get" || m == "setdefault" || m == "values" ||
                          m == "items" || m == "pop" || m == "popitem"))
          value_reads.insert(rs);
        if(m == "append" && n_args == 1)
          store(rs, nth(0));
        else if(m == "insert" && n_args == 2)
          store(rs, nth(1));
        else if(m == "extend" && n_args == 1)
          store_elements(rs, nth(0));
        else if(m == "setdefault" && n_args == 1)
        {
          if(!rs.empty())
          {
            categories[rs].insert("None");
            mutated.insert(rs);
          }
          store_key(rs, nth(0));
        }
        else if(m == "setdefault" && n_args >= 2)
        {
          store(rs, nth(1));
          store_key(rs, nth(0));
        }
        else if(readonly_methods.count(m) != 0)
        {
          // No element stored; a key function is called on elements.
        }
        else
        {
          // A method of a class of the module (any class defining it: the
          // receiver's class is not known here), or an unknown method.
          bool user = false;
          for(const auto &c : classes)
          {
            const std::string q = c + "::" + m;
            if(scopes.count(q) == 0)
              continue;
            user = true;
            const bool unbound =
              is_node_type(recv, "Name") &&
              classes.count(json_string(json_member(recv, "id"))) != 0 &&
              resolve(json_string(json_member(recv, "id")), si) ==
                "python::" + json_string(json_member(recv, "id"));
            bind_args(q, unbound ? 0 : 1, n);
          }
          if(!user)
          {
            if(rs.rfind("ret:", 0) != 0)
              mark(rs);
            escape_all();
          }
        }
      }
      else if(is_node_type(f, "Name"))
      {
        const std::string fn = json_string(json_member(f, "id"));
        seen_name_calls[fn]++;
        const auto ce = shadow.count(fn) != 0
                          ? std::pair<std::string, std::size_t>{"", 0}
                          : callee_of(fn, si);
        if(!ce.first.empty())
          bind_args(ce.first, ce.second, n);
        else if(
          readonly_builtins.count(fn) == 0 || shadow.count(fn) != 0 ||
          resolve(fn, si) != "python::" + fn)
          escape_all();
      }
      else
        escape_all();
    };
    visit = [&](const jsont &n)
    {
      if(n.is_array())
      {
        for(const auto &c : as_array(n))
          visit(c);
        return;
      }
      if(!n.is_object())
        return;
      if(is_node_type(n, "Name"))
        count_module_load(n, si, shadow);
      if(is_node_type(n, "FunctionDef") || is_node_type(n, "AsyncFunctionDef"))
      {
        // Evaluated here: decorators and defaults (a default object is
        // shared by every call that omits the argument).
        visit(json_member(n, "decorator_list"));
        const jsont &a = json_member(n, "args");
        for(const char *d : {"defaults", "kw_defaults"})
        {
          const jsont &ds = json_member(a, d);
          if(ds.is_array())
            for(const auto &x : as_array(ds))
            {
              escape(x);
              visit(x);
            }
        }
        return; // the body is its own scope
      }
      if(is_node_type(n, "ClassDef"))
      {
        // Evaluated in this scope: the bases, keywords and decorators, and
        // the class body's statements (the methods' bodies are scopes of
        // their own, but their decorators and defaults are evaluated
        // here). Counted as loads of module names (more loads only make a
        // function's parameters unknown).
        std::function<void(const jsont &)> class_loads = [&](const jsont &x)
        {
          if(x.is_array())
          {
            for(const auto &c : as_array(x))
              class_loads(c);
            return;
          }
          if(!x.is_object())
            return;
          if(
            is_node_type(x, "FunctionDef") ||
            is_node_type(x, "AsyncFunctionDef"))
          {
            class_loads(json_member(x, "decorator_list"));
            const jsont &a = json_member(x, "args");
            class_loads(json_member(a, "defaults"));
            class_loads(json_member(a, "kw_defaults"));
            return;
          }
          if(is_node_type(x, "Name"))
            count_module_load(x, si, shadow);
          for(const auto &kv : to_json_object(x))
            if(
              kv.first != "_type" && kv.first != "annotation" &&
              kv.first != "returns")
              class_loads(kv.second);
        };
        class_loads(json_member(n, "bases"));
        class_loads(json_member(n, "keywords"));
        class_loads(json_member(n, "decorator_list"));
        class_loads(json_member(n, "body"));
        if(!si.scope.empty())
        {
          // A class defined in a function: its body is not followed; the
          // names it uses may refer to anything here.
          std::function<void(const jsont &)> names = [&](const jsont &x)
          {
            if(x.is_array())
            {
              for(const auto &c : as_array(x))
                names(c);
              return;
            }
            if(!x.is_object())
              return;
            if(is_node_type(x, "Name"))
              mark(slot(x));
            for(const auto &kv : to_json_object(x))
              if(kv.first != "_type")
                names(kv.second);
          };
          names(n);
        }
        return;
      }
      if(is_node_type(n, "Lambda"))
      {
        // The body runs in a scope of its own whose free names are this
        // scope's: followed here, with the parameters shadowing.
        const jsont &a = json_member(n, "args");
        const jsont &ds = json_member(a, "defaults");
        if(ds.is_array())
          for(const auto &x : as_array(ds))
          {
            escape(x);
            visit(x);
          }
        std::set<std::string> saved = shadow;
        for(const char *g : {"posonlyargs", "args", "kwonlyargs"})
          if(json_member(a, g).is_array())
            for(const auto &p : as_array(json_member(a, g)))
              shadow.insert(json_string(json_member(p, "arg")));
        for(const char *g : {"vararg", "kwarg"})
          if(json_member(a, g).is_object())
            shadow.insert(json_string(json_member(json_member(a, g), "arg")));
        visit(json_member(n, "body"));
        shadow = saved;
        return;
      }
      if(
        is_node_type(n, "ListComp") || is_node_type(n, "SetComp") ||
        is_node_type(n, "DictComp") || is_node_type(n, "GeneratorExp"))
      {
        std::set<std::string> saved = shadow;
        for(const auto &g : as_array(json_member(n, "generators")))
        {
          visit(json_member(g, "iter"));
          // The variables are bound to elements (or parts of elements).
          std::function<void(const jsont &)> tv = [&](const jsont &t)
          {
            if(is_node_type(t, "Name"))
              shadow.insert(json_string(json_member(t, "id")));
            else if(is_node_type(t, "Tuple") || is_node_type(t, "List"))
            {
              for(const auto &e : as_array(json_member(t, "elts")))
                tv(e);
            }
            else if(is_node_type(t, "Starred"))
              tv(json_member(t, "value"));
          };
          tv(json_member(g, "target"));
          visit(json_member(g, "ifs"));
        }
        for(const char *k : {"elt", "key", "value"})
          if(json_member(n, k).is_object())
          {
            if(held_comprehension_elements.count(&json_member(n, k)) == 0)
              escape(json_member(n, k));
            visit(json_member(n, k));
          }
        shadow = saved;
        return;
      }
      // The changes in place and the element reads (the fail-closed
      // floor below)
      {
        auto site_slot = [&](const jsont &e) -> std::string
        {
          if(is_node_type(e, "Subscript"))
          {
            const std::string c = slot(json_member(e, "value"));
            return c.empty() ? std::string{} : "elem:" + c;
          }
          return slot(e);
        };
        static const std::set<std::string> changing = {
          "append",
          "extend",
          "insert",
          "pop",
          "remove",
          "clear",
          "sort",
          "reverse",
          "add",
          "discard",
          "update",
          "setdefault",
          "popitem",
          "intersection_update",
          "difference_update",
          "symmetric_difference_update"};
        if(kept_views.count(&n) != 0)
        {
          const std::string s =
            slot(json_member(json_member(n, "func"), "value"));
          if(!s.empty())
            view_sources.push_back(s);
        }
        if(
          is_node_type(n, "Call") &&
          is_node_type(json_member(n, "func"), "Attribute") &&
          changing.count(
            json_string(json_member(json_member(n, "func"), "attr"))) != 0)
        {
          const std::string s =
            site_slot(json_member(json_member(n, "func"), "value"));
          if(!s.empty())
            change_sites.emplace_back(s, &n);
        }
        auto subscript_targets = [&](const jsont &ts)
        {
          if(ts.is_array())
            for(const auto &t : as_array(ts))
              if(is_node_type(t, "Subscript"))
              {
                const std::string s = site_slot(t);
                if(!s.empty())
                  change_sites.emplace_back(
                    s.substr(5), &n); // the container itself
              }
        };
        if(is_node_type(n, "Assign") || is_node_type(n, "Delete"))
          subscript_targets(json_member(n, "targets"));
        if(is_node_type(n, "AugAssign"))
        {
          const jsont &t = json_member(n, "target");
          const std::string s =
            is_node_type(t, "Subscript")
              ? site_slot(t).substr(site_slot(t).empty() ? 0 : 5)
              : slot(t);
          if(!s.empty())
            change_sites.emplace_back(s, &n);
        }
        // `y = c[i]`, `y = c.get(k)` / pop / setdefault, `for y in c`
        if(
          is_node_type(n, "Assign") &&
          as_array(json_member(n, "targets")).size() == 1 &&
          is_node_type(*as_array(json_member(n, "targets")).begin(), "Name"))
        {
          const std::string t =
            slot(*as_array(json_member(n, "targets")).begin());
          const jsont &v = json_member(n, "value");
          std::string c;
          if(is_node_type(v, "Subscript"))
            c = slot(json_member(v, "value"));
          else if(
            is_node_type(v, "Call") &&
            is_node_type(json_member(v, "func"), "Attribute"))
          {
            const std::string m =
              json_string(json_member(json_member(v, "func"), "attr"));
            if(m == "get" || m == "pop" || m == "setdefault" || m == "popitem")
              c = slot(json_member(json_member(v, "func"), "value"));
          }
          if(!t.empty() && !c.empty())
            element_reads.emplace_back(t, c);
        }
        if(
          (is_node_type(n, "For") || is_node_type(n, "AsyncFor")) &&
          is_node_type(json_member(n, "target"), "Name"))
        {
          const std::string t = slot(json_member(n, "target"));
          const jsont &it = json_member(n, "iter");
          const std::string c = slot(it);
          if(!t.empty() && !c.empty())
            element_reads.emplace_back(t, c);
          if(
            !t.empty() &&
            (is_node_type(it, "List") || is_node_type(it, "Tuple") ||
             is_node_type(it, "Set")))
            for(const auto &e : as_array(json_member(it, "elts")))
              if(!slot(e).empty())
                display_bindings.emplace_back(t, slot(e));
        }
      }
      if(is_node_type(n, "Assign"))
      {
        const jsont &v = json_member(n, "value");
        for(const auto &t : as_array(json_member(n, "targets")))
          bind_target(t, v);
      }
      else if(
        is_node_type(n, "AnnAssign") && !json_member(n, "value").is_null())
      {
        bind_target(json_member(n, "target"), json_member(n, "value"));
        // PLR 3.2: the annotation does not convert the value: `x: float =
        // 0` binds the int 0. The annotation's category joins the name's
        // categories (a second category makes the name tagged).
        const jsont &t = json_member(n, "target");
        const std::string a = annotation_category(json_member(n, "annotation"));
        if(is_node_type(t, "Name") && !a.empty() && !slot(t).empty())
          annotated_categories[slot(t)].insert(a);
      }
      else if(is_node_type(n, "AugAssign"))
      {
        const jsont &t = json_member(n, "target");
        const std::string op =
          json_string(json_member(json_member(n, "op"), "_type"));
        if(is_node_type(t, "Subscript"))
          mark(slot(json_member(t, "value")));
        else if(op == "Add")
          store_elements(slot(t), json_member(n, "value"));
        else if(!slot(t).empty())
          mutated.insert(slot(t));
        escape(json_member(n, "value"));
      }
      else if(is_node_type(n, "For") || is_node_type(n, "AsyncFor"))
      {
        std::function<void(const jsont &)> each = [&](const jsont &x)
        {
          if(is_node_type(x, "Tuple") || is_node_type(x, "List"))
          {
            for(const auto &e : as_array(json_member(x, "elts")))
              each(e);
          }
          else if(is_node_type(x, "Starred"))
            each(json_member(x, "value"));
          else if(is_node_type(x, "Subscript"))
            mark(slot(json_member(x, "value")));
          else
            mark(slot(x));
        };
        each(json_member(n, "target"));
        // A tuple display iterated (directly or as an element of a list
        // display): its elements are what the target is bound to.
        std::function<void(const jsont &)> tuples = [&](const jsont &x)
        {
          if(is_node_type(x, "Tuple"))
            hold_in_tuple(x);
          else if(is_node_type(x, "List") || is_node_type(x, "Set"))
            for(const auto &e : as_array(json_member(x, "elts")))
              tuples(e);
        };
        tuples(json_member(n, "iter"));
      }
      else if(is_node_type(n, "withitem"))
      {
        if(!json_member(n, "optional_vars").is_null())
          mark(slot(json_member(n, "optional_vars")));
      }
      else if(is_node_type(n, "ExceptHandler"))
      {
        const jsont &nm = json_member(n, "name");
        if(nm.is_string())
          mark(resolve(json_string(nm), si));
      }
      else if(is_node_type(n, "NamedExpr"))
        bind_target(json_member(n, "target"), json_member(n, "value"));
      else if(is_node_type(n, "Return"))
      {
        if(si.scope.empty())
        {
        }
        else if(json_member(n, "value").is_null())
          mark("ret:" + si.scope); // None (PLR 7.6)
        else
        {
          bind_slot("ret:" + si.scope, json_member(n, "value"));
          if(!slot(json_member(n, "value")).empty())
            return_sources.emplace(si.scope, slot(json_member(n, "value")));
        }
      }
      else if(
        is_node_type(n, "Yield") || is_node_type(n, "YieldFrom") ||
        is_node_type(n, "Await"))
      {
        if(!json_member(n, "value").is_null())
          escape(json_member(n, "value"));
        if(!si.scope.empty())
          mark("ret:" + si.scope); // a generator or coroutine
      }
      else if(is_node_type(n, "Call"))
        visit_call(n);
      // Annotations are not values the program works with.
      for(const auto &kv : to_json_object(n))
        if(
          kv.first != "_type" && kv.first != "annotation" &&
          kv.first != "returns")
          visit(kv.second);
    };
    visit(*si.stmts);
    // PLR 8.7: a body that can complete returns None; a stub body
    // (`...`, a docstring) returns some value of its annotation.
    if(
      !si.scope.empty() &&
      (is_stub_body(*si.stmts) || !statements_cannot_complete(*si.stmts)))
      mark("ret:" + si.scope);
  };
  walk_scope(module_scope);
  for(const auto &kv : scopes)
    walk_scope(kv.second);

  // A field read or written through another object than self (`c.l`)
  // may be the field of any class storing self.l.
  // Every slot the walk saw.
  auto all_slots = [&]()
  {
    std::set<std::string> r;
    for(const auto &kv : uf.parent)
      r.insert(kv.first);
    for(const auto &kv : categories)
      r.insert(kv.first);
    for(const auto &kv : kinds)
      r.insert(kv.first);
    r.insert(unknown.begin(), unknown.end());
    r.insert(mutated.begin(), mutated.end());
    for(const auto &[a, b, k] : flows)
    {
      r.insert(a);
      r.insert(b);
    }
    return r;
  };
  {
    std::set<std::string> fields;
    for(const auto &m : all_slots())
      if(m.rfind("field:", 0) == 0)
        fields.insert(m);
    for(const auto &f : fields)
    {
      const std::string a = f.substr(f.find('.') + 1);
      field_classes[a].insert(f);
    }
    std::set<std::string> attrs;
    for(const auto &m : all_slots())
      if(m.rfind("attr:", 0) == 0)
        attrs.insert(m);
    for(const auto &a : attrs)
      for(const auto &f : field_classes[a.substr(5)])
        uf.join(a, f);
  }
  {
    std::set<std::string> mrets;
    for(const auto &m : all_slots())
      if(m.rfind("mret:", 0) == 0)
        mrets.insert(m);
    for(const auto &m : mrets)
      for(const auto &c : classes)
        if(scopes.count(c + "::" + m.substr(5)) != 0)
          uf.join(m, "ret:" + c + "::" + m.substr(5));
  }
  // A field of an instance of a subclass is the field self.f of the base
  // class's methods too.
  for(const auto &[c, bs] : class_bases_of)
    for(const auto &b : bs)
      if(classes.count(b) != 0)
        for(const auto &[a, fs] : field_classes)
        {
          if(
            fs.count("field:" + c + "." + a) != 0 ||
            fs.count("field:" + b + "." + a) != 0)
            uf.join("field:" + c + "." + a, "field:" + b + "." + a);
        }
  for(const auto &f : class_level_fields)
    unknown.insert(f);
  // Parameters bound by calls the walk does not see, by defaults, or of a
  // decorated function (the decorator may call it with anything).
  for(const auto &[q, si] : scopes)
  {
    const std::string simple =
      q.substr(q.rfind(':') == std::string::npos ? 0 : q.rfind(':') + 1);
    bool complete;
    if(si.cls.empty())
      complete = name_loads[simple] == seen_name_calls[simple];
    else if(simple == "__init__")
    {
      // Constructions of the class and of subclasses that inherit this
      // __init__; a subclass name is also loaded by nothing else then.
      complete = attr_loads[simple] == seen_attr_calls[simple];
      std::set<std::string> users{si.cls};
      for(bool grew = true; grew;)
      {
        grew = false;
        for(const auto &[c, bs] : class_bases_of)
          if(
            users.count(c) == 0 && scopes.count(c + "::__init__") == 0 &&
            bs.size() == 1 && users.count(*bs.begin()) != 0)
            grew = users.insert(c).second || grew;
      }
      for(const auto &u : users)
      {
        // A base named in a subclass's bases is one load that is not a
        // construction.
        std::size_t base_refs = 0;
        for(const auto &[c, bs] : class_bases_of)
          if(bs.count(u) != 0)
            ++base_refs;
        complete = complete && name_loads[u] == seen_name_calls[u] + base_refs;
      }
    }
    else
      complete = attr_loads[simple] == seen_attr_calls[simple];
    const jsont &a = json_member(*si.def, "args");
    const std::size_t n_defaults =
      json_member(a, "defaults").is_array()
        ? as_array(json_member(a, "defaults")).size()
        : 0;
    for(std::size_t i = 0; i < si.params.size(); ++i)
      if(
        !complete || decorated.count(q) != 0 || function_entry_mode ||
        i + n_defaults >= si.params.size())
        unknown.insert("python::" + q + "::" + si.params[i]);
  }

  std::map<std::string, std::set<std::string>> joined, joined_kinds;
  for(const auto &[s, cs] : categories)
    joined[uf.find(s)].insert(cs.begin(), cs.end());
  for(const auto &[s, ks] : kinds)
    joined_kinds[uf.find(s)].insert(ks.begin(), ks.end());
  std::map<std::string, std::set<std::string>> joined_keys;
  for(const auto &[sl, ks] : key_categories)
    joined_keys[uf.find(sl)].insert(ks.begin(), ks.end());
  std::set<std::string> key_unknown_roots;
  for(const auto &sl : key_unknown)
    key_unknown_roots.insert(uf.find(sl));
  auto scalar_type_of = [&](const std::string &c) -> typet
  {
    if(c == "int")
      return python_int_type();
    if(c == "float")
      return double_type();
    if(c == "bool")
      return bool_typet{};
    if(c == "str")
      return python_string_type();
    return typet{ID_nil};
  };
  std::set<std::string> unknown_roots, mutated_roots;
  for(const auto &s : unknown)
    unknown_roots.insert(uf.find(s));
  // Objects stored as elements: held by pointer when every holder is a
  // list (a list holder's elements become tagged, the object's pointer).
  // An object stored into a dict (or another holder) is unknown, as
  // before: widening a dict holder to tagged values doubled two harnesses'
  // formulas (plan section 16.1).
  std::set<std::string> escaped_roots;
  for(const auto &[h, e] : holders)
  {
    if(h.rfind("attrhold:", 0) == 0)
      escaped_roots.insert(uf.find(e));
    else if(joined_kinds[uf.find(h)] == std::set<std::string>{"list"})
      escaped_roots.insert(uf.find(e));
    // PLR 3.1: a dict's values are references too. A list value is held
    // by pointer (the dict holds tagged values, container_pv_dicts).
    else if(
      joined_kinds[uf.find(h)] == std::set<std::string>{"dict"} &&
      joined_kinds[uf.find(e)] == std::set<std::string>{"list"})
      escaped_roots.insert(uf.find(e));
    // PLR 3.1: a tuple holds references too. A list element is held by
    // pointer (convert_tuple boxes it); any other stays unknown, as before.
    else if(
      joined_kinds[uf.find(h)] == std::set<std::string>{"tuple"} &&
      joined_kinds[uf.find(e)] == std::set<std::string>{"list"})
      escaped_roots.insert(uf.find(e));
    else
      unknown_roots.insert(uf.find(e));
  }
  for(const auto &s : mutated)
    mutated_roots.insert(uf.find(s));
  // Elements flow along `b = a + c`, `b.extend(a)`, ... to a fixpoint.
  for(bool changed = true; changed;)
  {
    changed = false;
    for(const auto &[a, b, k] : flows)
    {
      const std::string ra = uf.find(a), rb = uf.find(b);
      if(ra == rb)
        continue;
      auto &jb = joined[rb];
      const std::size_t before = jb.size();
      const auto ja = joined[ra];
      jb.insert(ja.begin(), ja.end());
      changed = changed || jb.size() != before;
      if(unknown_roots.count(ra) != 0 && unknown_roots.insert(rb).second)
        changed = true;
      if(k)
      {
        auto &kb = joined_kinds[rb];
        const std::size_t kbefore = kb.size();
        const auto ka = joined_kinds[ra];
        kb.insert(ka.begin(), ka.end());
        changed = changed || kb.size() != kbefore;
        if(ka.empty() && unknown_roots.insert(rb).second)
          changed = true;
      }
    }
  }
  std::set<std::string> widened_roots;
  // Two categories: int, float and bool are distinct types too (a float
  // stored into a list of ints was truncated).
  for(const auto &[r, cs] : joined)
    if(cs.size() >= 2 && mutated_roots.count(r) != 0)
      widened_roots.insert(r);
  // PLR 3.1: a list or dict element of a list is the stored object; held
  // by value, every read of it that is kept (an iteration variable, a
  // returned element, a bound name) is a copy (`for r in rows: r.append(x)`
  // changed nothing). Such a list holds tagged values, each the element's
  // reference (wrap_value allocates a list or dict stored into it).
  for(const auto &[r, cs] : joined)
    if(
      joined_kinds[r] == std::set<std::string>{"list"} &&
      (cs.count("list") != 0 || cs.count("dict") != 0))
      widened_roots.insert(r);
  // PLR 3.1: a dict value that a method or a view hands out is the stored
  // object; a list or dict held by value there was a copy
  // (`d.setdefault(k, []).append(x)` changed nothing).
  for(const auto &v : value_reads)
  {
    const std::string r = uf.find(v);
    if(
      joined_kinds[r] == std::set<std::string>{"dict"} &&
      (joined[r].count("list") != 0 || joined[r].count("dict") != 0))
      widened_roots.insert(r);
  }
  // The escaped classes that will be held by pointer (see the heap
  // classes below): lists, and dicts with str keys, of fully followed
  // classes. Their holders' elements are tagged.
  auto escaped_heap_root = [&](const std::string &r)
  {
    if(escaped_roots.count(r) == 0 || unknown_roots.count(r) != 0)
      return false;
    // PLR 3.1: a list or a dict stored as an element is that object (a
    // dict held by value was copied: `rows = [d, d]; rows[0]["k"] = 5`
    // left d unchanged). (Dicts had been left out for the formula size of
    // two harnesses; none of the current ones changes.)
    // (a dict is boxed by pointer in the layout dict[str, tagged] only:
    // its keys must be strs)
    return joined_kinds[r] == std::set<std::string>{"list"} ||
           (joined_kinds[r] == std::set<std::string>{"dict"} &&
            key_unknown_roots.count(r) == 0 &&
            joined_keys[r] == std::set<std::string>{"str"});
  };
  for(const auto &[h, e] : holders)
    if(
      escaped_heap_root(uf.find(e)) &&
      (joined_kinds[uf.find(h)] == std::set<std::string>{"list"} ||
       joined_kinds[uf.find(h)] == std::set<std::string>{"dict"}))
      widened_roots.insert(uf.find(h));
  // PLR 3.2: a name bound to None and to another value (here: a call of
  // a function that may return None, `x = 1; x = f()`) holds a tagged
  // value whichever binding comes first (as collect_tagged_rebound_names
  // does for the None literal).
  for(const auto &[s, cs] : bound_categories)
    if(cs.count("None") != 0 && cs.size() >= 2)
      tagged_rebound_names.insert(irep_idt{s});
  // A scalar-annotated name bound to a value of another scalar type.
  for(const auto &[sl, as] : annotated_categories)
  {
    auto b = bound_categories.find(sl);
    if(b == bound_categories.end())
      continue;
    for(const auto &c : b->second)
      if(
        as.count(c) == 0 &&
        (c == "int" || c == "float" || c == "bool" || c == "str"))
      {
        tagged_rebound_names.insert(irep_idt{sl});
        break;
      }
  }
  // PLR 3.2, 8.7: an unannotated function whose every returned value is
  // an int, float, bool or str (and whose body cannot complete) returns
  // that type, or a tagged value for several of them. (The return-type
  // inference of the converter guessed int, or float when a parameter is
  // a float, for values it did not recognise: `return n` with an int n
  // and a float parameter was a float.)
  for(const auto &[q, si] : scopes)
  {
    if(si.def == nullptr || !json_member(*si.def, "returns").is_null())
      continue;
    const auto cs = returns_of(q);
    if(cs.empty())
      continue;
    bool all_scalar = true;
    for(const auto &c : cs)
      all_scalar =
        all_scalar && (c == "int" || c == "float" || c == "bool" || c == "str");
    if(!all_scalar)
      continue;
    inferred_scalar_returns[q] =
      cs.size() == 1 ? scalar_type_of(*cs.begin()) : python_value_type();
  }
  // PLR 3.2, 8.7: a function annotated to return an int, float, bool or
  // str that returns a value of another of these types returns that value
  // (the annotation does not convert it): its result is tagged.
  if(!python_check_annotations)
    for(const auto &[q, si] : scopes)
    {
      if(si.def == nullptr)
        continue;
      const std::string a =
        annotation_category(json_member(*si.def, "returns"));
      if(a.empty())
        continue;
      for(const auto &c : returns_of(q))
        if(c != a && (c == "int" || c == "float" || c == "bool" || c == "str"))
        {
          tagged_return_functions.insert(q);
          break;
        }
    }
  // The parameters holding a record.
  for(const auto &[q, si] : scopes)
  {
    if(si.def == nullptr)
      continue;
    const jsont &a = json_member(*si.def, "args");
    for(const char *g : {"posonlyargs", "args", "kwonlyargs"})
      if(json_member(a, g).is_array())
        for(const auto &p : as_array(json_member(a, g)))
          if(json_member(p, "_rec").is_array())
            record_slots.insert(
              "python::" + q + "::" + json_string(json_member(p, "arg")));
  }
  std::set<std::string> record_roots;
  for(const auto &s : record_slots)
    record_roots.insert(uf.find(s));
  const std::set<std::string> members = all_slots();
  for(const auto &m : members)
  {
    if(widened_roots.count(uf.find(m)) == 0)
      continue;
    if(record_roots.count(uf.find(m)) != 0)
      continue;
    if(m.rfind("python::", 0) == 0)
    {
      container_pv_slots.insert(irep_idt{m});
      // A dict of such a class holds tagged values from its first binding
      // (an empty dict took the type of its first store).
      const std::string r = uf.find(m);
      if(joined_kinds[r] == std::set<std::string>{"dict"})
      {
        typet kt = python_value_type();
        if(key_unknown_roots.count(r) == 0 && joined_keys[r].size() == 1)
        {
          const typet k = scalar_type_of(*joined_keys[r].begin());
          if(!k.is_nil() && !k.id().empty())
            kt = k;
        }
        container_pv_dicts[irep_idt{m}] = kt;
      }
    }
    else if(m.rfind("field:", 0) == 0)
      container_pv_fields.insert(m.substr(6));
  }
  // PLR 3.1: an argument is the object itself. A parameter whose
  // annotation does not fix an element type (bare `list`, none, Any) gets
  // the element type of every list it can refer to when the pass follows
  // every binding of the parameter, every store into those lists and every
  // use that could store into them, and all elements have one category:
  // the caller's list is then passed as is, not copied in and out.
  if(python_check_annotations)
    return;
  for(const auto &[q, si] : scopes)
    for(const auto &p : si.params)
    {
      const std::string ps = "python::" + q + "::" + p;
      const std::string r = uf.find(ps);
      if(unknown_roots.count(r) != 0 || escaped_roots.count(r) != 0)
        continue;
      // Elements of one category, or of several (the class's lists hold
      // tagged values, container_pv_slots).
      typet ve;
      if(widened_roots.count(r) != 0)
        ve = python_value_type();
      else if(joined[r].size() == 1)
        ve = scalar_type_of(*joined[r].begin());
      if(ve.is_nil() || ve.id().empty())
        continue;
      if(joined_kinds[r] == std::set<std::string>{"list"})
        container_narrowed_params[irep_idt{ps}] = python_list_type(ve);
      else if(
        joined_kinds[r] == std::set<std::string>{"dict"} &&
        key_unknown_roots.count(r) == 0 && joined_keys[r].size() == 1)
      {
        // Keys of one category (keys of two, such as 1 and True, which are
        // one key, keep the tagged representation).
        const typet ke = scalar_type_of(*joined_keys[r].begin());
        if(!ke.is_nil())
          container_narrowed_params[irep_idt{ps}] = python_dict_type(ke, ve);
      }
    }
  // PLR 3.1: a list reached through a field (or an attribute of another
  // object) outlives the call that made it and is shared by every slot
  // referring to it. A class of slots with a field member and one element
  // type is held by pointer at every member: names and returns refer to a
  // list allocated where it is made (per execution), fields hold the
  // pointer, parameters already do.
  std::set<std::string> param_slots;
  for(const auto &[q, si] : scopes)
    for(const auto &pn : si.params)
      param_slots.insert("python::" + q + "::" + pn);
  std::map<std::string, std::set<std::string>> class_members;
  for(const auto &m : members)
    class_members[uf.find(m)].insert(m);
  for(const auto &[r, ms] : class_members)
  {
    if(record_roots.count(r) != 0)
      continue;
    const bool is_list = joined_kinds[r] == std::set<std::string>{"list"};
    const bool is_dict = joined_kinds[r] == std::set<std::string>{"dict"};
    if(unknown_roots.count(r) != 0 || !(is_list || is_dict))
      continue;
    // PLR 3.1: a list stored as an element of another container is that
    // container's element too: every slot of its class holds a pointer, so
    // the element can be the same pointer (a copy missed every later
    // mutation through either). Its elements may be stored through the
    // container (`rows[0].append(x)`), which the pass does not follow:
    // tagged elements.
    if(escaped_roots.count(r) != 0)
    {
      if(!escaped_heap_root(r))
        continue;
      const typet lt =
        is_dict
          ? typet{python_dict_type(python_string_type(), python_value_type())}
          : typet{python_list_type(python_value_type())};
      for(const auto &m : ms)
      {
        if(m.rfind("field:", 0) == 0)
        {
          heap_container_fields[m.substr(6)] = lt;
          escaped_heap_fields.insert(m.substr(6));
        }
        else if(m.rfind("python::", 0) == 0)
        {
          heap_container_slots[irep_idt{m}] = lt;
          escaped_heap_slots.insert(irep_idt{m});
        }
        else if(m.rfind("ret:", 0) == 0)
        {
          const std::string q = m.substr(4);
          const std::string simple = q.substr(q.rfind(':') + 1);
          if(simple.rfind("__", 0) != 0)
            heap_container_returns[q] = lt;
        }
      }
      represented_roots.insert(r);
      continue;
    }
    typet key;
    if(is_dict)
    {
      if(key_unknown_roots.count(r) != 0 || joined_keys[r].size() != 1)
        continue;
      key = scalar_type_of(*joined_keys[r].begin());
      if(key.is_nil())
        continue;
    }
    bool cond_alias = false;
    for(const auto &m : ms)
      cond_alias = cond_alias || conditional_aliases.count(m) != 0;
    // PLR 3.1: a list one slot holds cannot be observed through another,
    // so it may be held by value; a list two slots of the class may hold at
    // once (names, fields, returns) is held by pointer at every slot. A
    // parameter is the caller's object, passed by its address: it is a
    // second holder only together with a field or a return, which outlive
    // the call. (The patterns this replaces -- a field with a name,
    // parameter or return, a return with a parameter, a return with a
    // module name -- each closed a false proof when it was added; any
    // pattern missing from the list was another.) A special method's return
    // is not counted: its callers read it by value.
    std::size_t holders = 0, params = 0, lasting = 0;
    for(const auto &m : ms)
    {
      if(m.rfind("ret:", 0) == 0)
      {
        const std::string q = m.substr(4);
        if(q.substr(q.rfind(':') + 1).rfind("__", 0) == 0)
          continue;
        ++lasting;
      }
      else if(m.rfind("field:", 0) == 0 || m.rfind("attr:", 0) == 0)
        ++lasting;
      if(param_slots.count(m) != 0)
        ++params;
      else
        ++holders;
    }
    if(holders < 2 && !(params != 0 && lasting != 0) && !cond_alias)
      continue;
    typet elem;
    if(widened_roots.count(r) != 0)
      elem = python_value_type();
    else if(joined[r].size() == 1)
    {
      const std::string c = *joined[r].begin();
      if(c == "int")
        elem = python_int_type();
      else if(c == "float")
        elem = double_type();
      else if(c == "bool")
        elem = bool_typet{};
      else if(c == "str")
        elem = python_string_type();
    }
    if(elem.id().empty() || elem.is_nil())
      continue;
    const typet lt = is_dict ? typet{python_dict_type(key, elem)}
                             : typet{python_list_type(elem)};
    for(const auto &m : ms)
    {
      if(m.rfind("field:", 0) == 0)
        heap_container_fields[m.substr(6)] = lt;
      else if(m.rfind("python::", 0) == 0)
        heap_container_slots[irep_idt{m}] = lt;
      else if(m.rfind("ret:", 0) == 0)
      {
        // Special methods are called from the lowering of operators,
        // subscripts and builtins, which expect a list by value.
        const std::string q = m.substr(4);
        const std::string simple = q.substr(q.rfind(':') + 1);
        if(simple.rfind("__", 0) != 0)
          heap_container_returns[q] = lt;
      }
    }
    represented_roots.insert(r);
  }

  // PLR 3.1 (fail closed): an object of a class the loop above does not
  // hold by pointer is copied where it is stored. When it is reached
  // through a field, an attribute, a container (as an element) or a return
  // together with another place, a change of it through one place is not
  // seen through the others: such changes are reported as not encoded.
  // (Places that are names only are aliased by pointer at the assignment;
  // parameters are the caller's object.)
  std::set<std::string> element_roots;
  for(const auto &[h, e] : holders)
    element_roots.insert(uf.find(e));
  std::set<std::string> floor_roots;
  // (shared only as an element of another container: the order test
  // below applies)
  std::set<std::string> element_only_roots;
  auto container_root = [&](const std::string &r)
  {
    const auto &k = joined_kinds[r];
    return k.count("list") != 0 || k.count("dict") != 0 || k.count("set") != 0;
  };
  for(const auto &[r, ms] : class_members)
  {
    if(represented_roots.count(r) != 0 || !container_root(r))
      continue;
    std::size_t places = 0, lasting = 0, module_names = 0;
    for(const auto &m : ms)
    {
      if(m.rfind("ret:", 0) == 0)
      {
        const std::string q = m.substr(4);
        if(q.substr(q.rfind(':') + 1).rfind("__", 0) != 0)
          ++lasting;
        continue;
      }
      if(m.rfind("mret:", 0) == 0 || param_slots.count(m) != 0)
        continue;
      // (`o.a` of a class declaring the field a is that field's place)
      if(m.rfind("attr:", 0) == 0)
      {
        bool declared = false;
        for(const auto &f : ms)
          declared = declared || (f.rfind("field:", 0) == 0 &&
                                  f.substr(f.find('.') + 1) == m.substr(5));
        if(declared)
          continue;
      }
      ++places;
      if(m.rfind("field:", 0) == 0 || m.rfind("attr:", 0) == 0)
        ++lasting;
      else if(
        m.rfind("python::", 0) == 0 &&
        m.find("::", std::string{"python::"}.size()) == std::string::npos)
        ++module_names;
    }
    const bool element = element_roots.count(r) != 0;
    bool through_field = false, through_return = false;
    for(const auto &m : ms)
    {
      through_field =
        through_field || m.rfind("field:", 0) == 0 || m.rfind("attr:", 0) == 0;
      through_return = through_return || m.rfind("ret:", 0) == 0;
    }
    // (a function returning an object that outlives the call: a module
    // name's, a field's; a function returning one it makes gives a new
    // object per call, and a returned parameter is bound as an alias of
    // the argument, convert_assign_returned_param_alias)
    bool returns_lasting = false;
    for(const auto &[f, src] : return_sources)
      if(ms.count("ret:" + f) != 0)
        returns_lasting =
          returns_lasting || src.rfind("field:", 0) == 0 ||
          src.rfind("attr:", 0) == 0 ||
          (src.rfind("python::", 0) == 0 &&
           src.find("::", std::string{"python::"}.size()) == std::string::npos);
    const bool other =
      (through_field && places >= 2) || (through_return && returns_lasting);
    bool shared = element || other;
    if(element && !other)
      element_only_roots.insert(r);
    (void)module_names;
    (void)lasting;
    if(shared)
      floor_roots.insert(r);
  }
  // a for target bound to the objects of a display is a second place of
  // each (a binding there is a copy unless the object is held by pointer)
  for(const auto &[t, e] : display_bindings)
    if(represented_roots.count(uf.find(e)) == 0 && container_root(uf.find(e)))
    {
      floor_roots.insert(uf.find(t));
      floor_roots.insert(uf.find(e));
    }
  // a name bound to an element of a container whose elements are such
  // objects is one of their places
  for(int round = 0; round < 3; ++round)
    for(const auto &[t, c] : element_reads)
      for(const auto &[h, e] : holders)
        if(
          uf.find(h) == uf.find(c) && floor_roots.count(uf.find(e)) != 0 &&
          represented_roots.count(uf.find(t)) == 0)
          floor_roots.insert(uf.find(t));
  // The scope (the innermost function definition) and the innermost loop
  // of every node, and its line: an object built and then stored (`row =
  // []; row.append(x); rows.append(row)`) was changed before it was copied
  // there, which the copy then holds.
  struct contextt
  {
    const jsont *scope = nullptr;
    const jsont *loop = nullptr;
  };
  std::map<const jsont *, contextt> context;
  std::map<const jsont *, const jsont *> loop_parent;
  {
    std::function<void(const jsont &, contextt)> walk =
      [&](const jsont &x, contextt c)
    {
      if(x.is_array())
      {
        for(const auto &e : as_array(x))
          walk(e, c);
        return;
      }
      if(!x.is_object())
        return;
      context[&x] = c;
      const std::string t = json_string(json_member(x, "_type"));
      if(
        t == "FunctionDef" || t == "AsyncFunctionDef" || t == "Lambda" ||
        t == "ClassDef")
      {
        contextt inner{&x, nullptr};
        for(const auto &[k, v] : to_json_object(x))
          if(v.is_object() || v.is_array())
            walk(v, k == "body" ? inner : c);
        return;
      }
      if(
        t == "For" || t == "AsyncFor" || t == "While" || t == "ListComp" ||
        t == "SetComp" || t == "DictComp" || t == "GeneratorExp")
      {
        contextt inner{c.scope, &x};
        loop_parent[&x] = c.loop;
        for(const auto &[k, v] : to_json_object(x))
          if(v.is_object() || v.is_array())
            walk(v, k == "iter" ? c : inner);
        return;
      }
      for(const auto &[k, v] : to_json_object(x))
        if(v.is_object() || v.is_array())
          walk(v, c);
    };
    walk(body, contextt{});
  }
  auto line_of = [this](const jsont *n) -> long
  {
    const jsont &l = json_member(*n, "lineno");
    return l.is_number() ? std::stol(l.value) : -1;
  };
  // whether the loop \p inner is \p outer or nested in it
  auto within = [&](const jsont *inner, const jsont *outer)
  {
    if(outer == nullptr)
      return true;
    for(const jsont *l = inner; l != nullptr;)
    {
      if(l == outer)
        return true;
      const auto p = loop_parent.find(l);
      l = p == loop_parent.end() ? nullptr : p->second;
    }
    return false;
  };
  // whether the change \p node of the object of class \p r comes before
  // every store of it as an element: in the same scope, earlier, within
  // the store's loop (a loop the store is in repeats the change after the
  // store unless the object is bound anew in that loop before the change)
  auto changed_before_stored = [&](const std::string &r, const jsont *node)
  {
    const auto sc = context.find(node);
    if(sc == context.end() || line_of(node) < 0)
      return false;
    bool any = false;
    for(const auto &[e, ev] : store_events)
    {
      if(uf.find(e) != r)
        continue;
      any = true;
      const auto ec = context.find(ev);
      if(
        ec == context.end() || ec->second.scope != sc->second.scope ||
        line_of(ev) <= line_of(node) ||
        !within(sc->second.loop, ec->second.loop))
        return false;
      if(ec->second.loop == nullptr)
        continue;
      bool fresh = false;
      for(const auto &[f, fv] : fresh_bindings)
      {
        const auto fc = context.find(fv);
        fresh = fresh || (uf.find(f) == r && fc != context.end() &&
                          fc->second.loop == ec->second.loop &&
                          fc->second.scope == sc->second.scope &&
                          line_of(fv) >= 0 && line_of(fv) < line_of(node));
      }
      if(!fresh)
        return false;
    }
    return any;
  };
  // the dicts a kept view refers to: each change of one, or of one of its
  // elements, may be seen through the view
  std::set<std::string> viewed_roots;
  for(const auto &v : view_sources)
    viewed_roots.insert(uf.find(v));
  for(const auto &[s, node] : change_sites)
  {
    bool fire = false;
    if(s.rfind("elem:", 0) == 0)
    {
      const std::string c = uf.find(s.substr(5));
      fire = viewed_roots.count(c) != 0;
      for(const auto &[h, e] : holders)
        fire = fire || (uf.find(h) == c && floor_roots.count(uf.find(e)) != 0);
    }
    else
      fire = viewed_roots.count(uf.find(s)) != 0 ||
             (floor_roots.count(uf.find(s)) != 0 &&
              !(element_only_roots.count(uf.find(s)) != 0 &&
                changed_before_stored(uf.find(s), node)));
    if(fire)
      shared_by_value_changes.insert(node);
  }
  // A call is reported at its statement too: a lowering may convert a
  // copy of the call (a desugaring), never a copy of the statement before
  // convert_statement sees it.
  if(shared_by_value_changes.empty())
    return;
  static const std::set<std::string> statements = {
    "Expr",
    "Assign",
    "AugAssign",
    "AnnAssign",
    "Return",
    "Delete",
    "If",
    "While",
    "For",
    "AsyncFor",
    "With",
    "AsyncWith",
    "Raise",
    "Assert",
    "Try",
    "Match"};
  std::function<bool(const jsont &)> contains = [&](const jsont &x) -> bool
  {
    if(x.is_array())
    {
      for(const auto &e : as_array(x))
        if(contains(e))
          return true;
      return false;
    }
    if(!x.is_object())
      return false;
    if(shared_by_value_changes.count(&x) != 0)
      return true;
    if(statements.count(json_string(json_member(x, "_type"))) != 0)
      return false; // a nested statement: its own
    for(const auto &[k, v] : to_json_object(x))
      if((v.is_object() || v.is_array()) && contains(v))
        return true;
    return false;
  };
  std::vector<const jsont *> covering;
  std::function<void(const jsont &)> walk = [&](const jsont &x)
  {
    if(x.is_array())
    {
      for(const auto &e : as_array(x))
        walk(e);
      return;
    }
    if(!x.is_object())
      return;
    if(statements.count(json_string(json_member(x, "_type"))) != 0)
    {
      // the statement's own expressions (not its nested statements)
      bool own = false;
      for(const auto &[k, v] : to_json_object(x))
        if(
          k != "body" && k != "orelse" && k != "finalbody" && k != "handlers" &&
          k != "cases" && (v.is_object() || v.is_array()))
          own = own || contains(v);
      if(own)
        covering.push_back(&x);
    }
    for(const auto &[k, v] : to_json_object(x))
      if(v.is_object() || v.is_array())
        walk(v);
  };
  walk(body);
  for(const jsont *st : covering)
    shared_by_value_changes.insert(st);
}
