/*******************************************************************\

Module: Python front end: a sound type analysis of a module

Author: CBMC contributors

\*******************************************************************/

/// \file
/// A sound type analysis of a Python module. A port of
/// scripts/python_type_analysis/tyan.py; the comments there explain the
/// abstraction. Values are sets of type atoms, strings: "int", "float",
/// "bool", "str", "None", "bytes", "complex", "any"; "list:S", "tuple:S",
/// "dict:S", "set:S", "iter:S" for the containers made at site S;
/// "gen:Q" (generator objects of function Q), "inst:C", "class:C",
/// "func:Q", "bmeth:Q|C" (a method bound to an instance of C),
/// "cmeth:Q|C", "module:M", "super:C|Q", "builtin:N", and
/// "bimeth:K|N|A" (method N of a builtin value A of kind K).

#include "python_type_analysis.h"

#include <algorithm>
#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace
{
using atomt = std::string;
using vsett = std::set<atomt>;

const atomt ANY = "any";
const atomt INT = "int";
const atomt FLOAT = "float";
const atomt BOOL = "bool";
const atomt STR = "str";
const atomt NONE = "None";
const atomt BYTES = "bytes";
const atomt COMPLEX = "complex";

bool is_scalar(const atomt &a)
{
  return a == INT || a == FLOAT || a == BOOL || a == STR || a == NONE ||
         a == BYTES || a == COMPLEX;
}

/// The kind of an atom (the part before the first ':').
std::string kind_of(const atomt &a)
{
  const auto p = a.find(':');
  return p == std::string::npos ? a : a.substr(0, p);
}

/// The payload of an atom (after the first ':').
std::string payload(const atomt &a)
{
  const auto p = a.find(':');
  return p == std::string::npos ? std::string{} : a.substr(p + 1);
}

std::vector<std::string> split_bar(const std::string &s)
{
  std::vector<std::string> out;
  std::size_t b = 0;
  for(;;)
  {
    const auto p = s.find('|', b);
    out.push_back(s.substr(b, p == std::string::npos ? p : p - b));
    if(p == std::string::npos)
      return out;
    b = p + 1;
  }
}

bool is_heap_kind(const std::string &k)
{
  return k == "list" || k == "tuple" || k == "dict" || k == "set" ||
         k == "iter";
}

// ---- JSON helpers ------------------------------------------------------

const jsont &null_json()
{
  static const jsont n;
  return n;
}

const jsont &mem(const jsont &n, const char *f)
{
  if(!n.is_object())
    return null_json();
  const auto &o = to_json_object(n);
  const auto it = o.find(f);
  return it == o.end() ? null_json() : it->second;
}

std::string type_of(const jsont &n)
{
  const jsont &t = mem(n, "_type");
  return t.is_string() ? t.value : std::string{};
}

bool is(const jsont &n, const char *t)
{
  return type_of(n) == t;
}

std::string sval(const jsont &n)
{
  return n.is_string() ? n.value : std::string{};
}

long ival(const jsont &n)
{
  return n.is_number() ? std::stol(n.value) : 0;
}

std::vector<const jsont *> items(const jsont &n)
{
  std::vector<const jsont *> out;
  if(n.is_array())
    for(const auto &e : to_json_array(n))
      out.push_back(&e);
  return out;
}

bool is_scope_node(const jsont &n)
{
  const std::string t = type_of(n);
  return t == "FunctionDef" || t == "AsyncFunctionDef" || t == "Lambda" ||
         t == "ClassDef" || t == "ListComp" || t == "SetComp" ||
         t == "DictComp" || t == "GeneratorExp";
}

/// The nodes of node's body, not entering nested scopes.
void walk_no_scopes(const jsont &n, std::vector<const jsont *> &out)
{
  if(n.is_array())
  {
    for(const auto &e : to_json_array(n))
      walk_no_scopes(e, out);
    return;
  }
  if(!n.is_object())
    return;
  for(const auto &kv : to_json_object(n))
  {
    const jsont &c = kv.second;
    if(c.is_array())
    {
      for(const auto &e : to_json_array(c))
      {
        if(!e.is_object())
          continue;
        out.push_back(&e);
        if(!is_scope_node(e))
          walk_no_scopes(e, out);
      }
    }
    else if(c.is_object() && !type_of(c).empty())
    {
      out.push_back(&c);
      if(!is_scope_node(c))
        walk_no_scopes(c, out);
    }
  }
}

void bound_names(const jsont &t, std::set<std::string> &out)
{
  if(is(t, "Name"))
    out.insert(sval(mem(t, "id")));
  else if(is(t, "Tuple") || is(t, "List"))
    for(const jsont *e : items(mem(t, "elts")))
      bound_names(*e, out);
  else if(is(t, "Starred"))
    bound_names(mem(t, "value"), out);
}

std::string const_str(const jsont &n, bool &ok)
{
  ok = false;
  if(!is(n, "Constant"))
    return {};
  const jsont &v = mem(n, "value");
  if(!v.is_string())
    return {};
  // a bytes constant is serialised as a string too; its kind is not
  // recorded, so a str key is assumed only for "kind" absent or "u"
  ok = true;
  return v.value;
}

// ---- the abstract state --------------------------------------------------

struct objt
{
  std::string kind;
  vsett elems;
  bool has_comps = false;
  std::vector<vsett> comps;
  vsett keys;
  vsett vals;
  std::map<std::string, vsett> rec;
  bool recok = true;
  bool escaped = false;
};

struct scopet
{
  std::string qual;
  const jsont *node = nullptr;
  scopet *parent = nullptr;
  std::string kind; // module, func, class, comp, lambda
  std::set<std::string> locals, globals, nonlocals;
  std::vector<std::string> params, kwonly;
  std::string vararg, kwarg;
  bool is_gen = false;
  bool is_async = false;
  std::string cls;
  bool opaque = false;
  bool decorated = false;
  std::string mkind; // static, class, property, setter or empty
};

struct classt
{
  std::string name;
  const jsont *node = nullptr;
  std::vector<std::string> bases;
  bool opaque_base = false;
  std::map<std::string, std::string> methods;
  std::map<std::string, vsett> attrs, fields;
  bool escaped = false;
  /// @dataclass: the generated __init__ binds the annotated fields
  bool dataclass = false;
  std::vector<std::pair<std::string, const jsont *>> dc_fields;
};

struct ctxt
{
  scopet *scope;
  // a narrowing fact per name: ("none", true/false) or ("isinst", classes,
  // true/false), composed by "and"
  struct factt
  {
    std::string what; // none, isinst, and
    bool flag = false;
    std::vector<std::string> classes;
    std::vector<factt> parts;
  };
  std::map<std::string, factt> narrow;
};

const std::set<std::string> &builtin_names()
{
  static const std::set<std::string> n = {
    "abs",
    "all",
    "any",
    "ascii",
    "bin",
    "bool",
    "breakpoint",
    "bytearray",
    "bytes",
    "callable",
    "chr",
    "classmethod",
    "compile",
    "complex",
    "delattr",
    "dict",
    "dir",
    "divmod",
    "enumerate",
    "eval",
    "exec",
    "filter",
    "float",
    "format",
    "frozenset",
    "getattr",
    "globals",
    "hasattr",
    "hash",
    "help",
    "hex",
    "id",
    "input",
    "int",
    "isinstance",
    "issubclass",
    "iter",
    "len",
    "list",
    "locals",
    "map",
    "max",
    "memoryview",
    "min",
    "next",
    "object",
    "oct",
    "open",
    "ord",
    "pow",
    "print",
    "property",
    "range",
    "repr",
    "reversed",
    "round",
    "set",
    "setattr",
    "slice",
    "sorted",
    "staticmethod",
    "str",
    "sum",
    "super",
    "tuple",
    "type",
    "vars",
    "zip",
    "__import__",
    // exceptions (callable classes: their result is anything)
    "BaseException",
    "Exception",
    "ArithmeticError",
    "AssertionError",
    "AttributeError",
    "EOFError",
    "IndexError",
    "KeyError",
    "LookupError",
    "NameError",
    "NotImplementedError",
    "OSError",
    "OverflowError",
    "RecursionError",
    "RuntimeError",
    "StopIteration",
    "TypeError",
    "ValueError",
    "ZeroDivisionError",
    "FileNotFoundError",
    "UnboundLocalError",
    "UnicodeError",
    "KeyboardInterrupt",
    "SystemExit",
    "GeneratorExit",
    "IOError",
    "ImportError",
    "ModuleNotFoundError",
    "PermissionError",
    "TimeoutError"};
  return n;
}

const std::map<std::string, vsett> &nondet_builtins()
{
  static const std::map<std::string, vsett> m = {
    {"nondet_int", {INT}},
    {"nondet_float", {FLOAT}},
    {"nondet_bool", {BOOL}},
    {"nondet_str", {STR}},
    {"nondet_string", {STR}},
    {"nondet_bytes", {BYTES}},
    {"nondet_complex", {COMPLEX}},
    {"nondet_list", {ANY}},
    {"nondet_dict", {ANY}},
    {"__CPROVER_assume", {NONE}},
    {"__VERIFIER_assume", {NONE}}};
  return m;
}

/// The class names isinstance accepts for builtin kinds.
const std::map<std::string, std::string> &builtin_class_kind()
{
  static const std::map<std::string, std::string> m = {
    {"int", INT},
    {"float", FLOAT},
    {"bool", BOOL},
    {"str", STR},
    {"bytes", BYTES},
    {"complex", COMPLEX},
    {"list", "list"},
    {"tuple", "tuple"},
    {"dict", "dict"},
    {"set", "set"},
    {"frozenset", "set"}};
  return m;
}

// generated from CPython 3.12: the public methods of each builtin kind
const std::map<std::string, std::set<std::string>> &builtin_methods()
{
  static const std::map<std::string, std::set<std::string>> m = {
    {"int",
     {"as_integer_ratio",
      "bit_count",
      "bit_length",
      "conjugate",
      "from_bytes",
      "is_integer",
      "to_bytes"}},
    {"bool",
     {"as_integer_ratio",
      "bit_count",
      "bit_length",
      "conjugate",
      "from_bytes",
      "is_integer",
      "to_bytes"}},
    {"float",
     {"as_integer_ratio", "conjugate", "fromhex", "hex", "is_integer"}},
    {"str",
     {"capitalize",   "casefold",     "center",    "count",     "encode",
      "endswith",     "expandtabs",   "find",      "format",    "format_map",
      "index",        "isalnum",      "isalpha",   "isascii",   "isdecimal",
      "isdigit",      "isidentifier", "islower",   "isnumeric", "isprintable",
      "isspace",      "istitle",      "isupper",   "join",      "ljust",
      "lower",        "lstrip",       "maketrans", "partition", "removeprefix",
      "removesuffix", "replace",      "rfind",     "rindex",    "rjust",
      "rpartition",   "rsplit",       "rstrip",    "split",     "splitlines",
      "startswith",   "strip",        "swapcase",  "title",     "translate",
      "upper",        "zfill"}},
    {"bytes",
     {"capitalize",   "center",  "count",     "decode",    "endswith",
      "expandtabs",   "find",    "fromhex",   "hex",       "index",
      "isalnum",      "isalpha", "isascii",   "isdigit",   "islower",
      "isspace",      "istitle", "isupper",   "join",      "ljust",
      "lower",        "lstrip",  "maketrans", "partition", "removeprefix",
      "removesuffix", "replace", "rfind",     "rindex",    "rjust",
      "rpartition",   "rsplit",  "rstrip",    "split",     "splitlines",
      "startswith",   "strip",   "swapcase",  "title",     "translate",
      "upper",        "zfill"}},
    {"complex", {"conjugate"}},
    {"None", {}},
    {"list",
     {"append",
      "clear",
      "copy",
      "count",
      "extend",
      "index",
      "insert",
      "pop",
      "remove",
      "reverse",
      "sort"}},
    {"tuple", {"count", "index"}},
    {"dict",
     {"clear",
      "copy",
      "fromkeys",
      "get",
      "items",
      "keys",
      "pop",
      "popitem",
      "setdefault",
      "update",
      "values"}},
    {"set",
     {"add",
      "clear",
      "copy",
      "difference",
      "difference_update",
      "discard",
      "intersection",
      "intersection_update",
      "isdisjoint",
      "issubset",
      "issuperset",
      "pop",
      "remove",
      "symmetric_difference",
      "symmetric_difference_update",
      "union",
      "update"}},
  };
  return m;
}

/// The data attributes of the builtin kinds whose type is known.
const std::map<std::pair<std::string, std::string>, vsett> &builtin_data_attrs()
{
  static const std::map<std::pair<std::string, std::string>, vsett> m = {
    {{"int", "real"}, {INT}},
    {{"int", "imag"}, {INT}},
    {{"int", "numerator"}, {INT}},
    {{"int", "denominator"}, {INT}},
    {{"bool", "real"}, {INT}},
    {{"bool", "imag"}, {INT}},
    {{"bool", "numerator"}, {INT}},
    {{"bool", "denominator"}, {INT}},
    {{"float", "real"}, {FLOAT}},
    {{"float", "imag"}, {FLOAT}},
    {{"complex", "real"}, {FLOAT}},
    {{"complex", "imag"}, {FLOAT}}};
  return m;
}

class analysist
{
public:
  /// \p modules: the program's modules, by name, the main module first
  /// (its name empty). \p closed: the program is all of them; otherwise
  /// (one module analysed alone) code outside may use what it defines.
  analysist(
    const std::vector<std::pair<std::string, const jsont *>> &modules,
    bool closed)
    : modules(modules), closed(closed)
  {
    for(const auto &m : modules)
      prepass(m.first, *m.second);
    // `from m import *` of a module of the program binds its public names
    // (or __all__'s) in the importing scope; chains of them to a fixpoint
    for(bool grew = true; grew;)
    {
      grew = false;
      for(const auto &si : star_imports)
      {
        if(!in_program(si.second))
          continue;
        const scopet &ms = scopes.at(module_root(si.second));
        const bool has_all = ms.locals.count("__all__") != 0;
        for(const auto &x : ms.locals)
          if(has_all || x.empty() || x[0] != '_')
            grew = si.first->locals.insert(x).second || grew;
      }
    }
  }

  std::vector<std::pair<scopet *, std::string>> star_imports;

  /// The root scope qualifier of a module.
  static std::string module_root(const std::string &name)
  {
    return name.empty() ? std::string{"M"} : "M:" + name;
  }

  bool in_program(const std::string &name) const
  {
    for(const auto &m : modules)
      if(!m.first.empty() && m.first == name)
        return true;
    return false;
  }

  /// A module analysed alone may be imported: another module may call its
  /// functions and methods with anything and rebind its globals.
  void exports_escape()
  {
    if(closed)
      return;
    for(const auto &m : modules)
    {
      if(m.first.empty())
        continue;
      const std::string root = module_root(m.first);
      for(const auto &nm : scopes.at(root).locals)
      {
        vsett &v = getvar(root, nm);
        vsett esc = v;
        escape(esc);
        join_into(v, {ANY});
      }
    }
  }

  void run(unsigned max_iter = 60)
  {
    for(unsigned it = 0; it < max_iter; ++it)
    {
      changed = false;
      for(const auto &m : modules)
      {
        ctxt c{&scopes.at(module_root(m.first)), {}};
        exec_body(mem(*m.second, "body"), c);
      }
      exports_escape();
      for(auto &kv : scopes)
        if(kv.second.kind == "func")
          exec_function(kv.second);
      if(!changed)
        return;
    }
    // no fixpoint: nothing is known
    failed = true;
  }

  const std::vector<std::pair<std::string, const jsont *>> modules;
  const bool closed;
  std::map<std::string, scopet> scopes;
  std::map<const jsont *, scopet *> scope_of_node;
  std::map<std::string, classt> classes;
  std::map<std::pair<std::string, std::string>, vsett> vars;
  std::map<std::string, objt> heap;
  std::map<std::string, vsett> returns, yields;
  std::set<std::string> fescaped;
  std::map<const jsont *, vsett> exprs;
  std::map<std::string, const jsont *> display_of_site;
  bool changed = false;
  bool dynamic_attrs = false;
  bool failed = false;

  // ---- scopes ----------------------------------------------------------

  scopet &new_scope(
    const jsont &node,
    scopet &parent,
    const std::string &k,
    const std::string &name)
  {
    const std::string q = parent.qual + "." + name + "@" +
                          std::to_string(ival(mem(node, "lineno"))) + ":" +
                          std::to_string(ival(mem(node, "col_offset")));
    scopet &s = scopes[q];
    s.qual = q;
    s.node = &node;
    s.parent = &parent;
    s.kind = k;
    scope_of_node[&node] = &s;
    return s;
  }

  void prepass(const std::string &name, const jsont &tree)
  {
    const std::string root = module_root(name);
    scopet &mod = scopes[root];
    mod.qual = root;
    mod.node = &tree;
    mod.kind = "module";
    scope_of_node[&tree] = &mod;
    collect(tree, mod);
    std::vector<const jsont *> all;
    walk_all(tree, all);
    for(const jsont *n : all)
    {
      if(is(*n, "Call") && is(mem(*n, "func"), "Name"))
      {
        const std::string f = sval(mem(mem(*n, "func"), "id"));
        if(
          f == "setattr" || f == "delattr" || f == "vars" || f == "globals" ||
          f == "locals" || f == "eval" || f == "exec" || f == "__import__")
          dynamic_attrs = true;
      }
      if(is(*n, "Attribute"))
      {
        const std::string a = sval(mem(*n, "attr"));
        if(a == "__dict__" || a == "__class__" || a == "__setattr__")
          dynamic_attrs = true;
      }
    }
  }

  static void walk_all(const jsont &n, std::vector<const jsont *> &out)
  {
    if(n.is_array())
    {
      for(const auto &e : to_json_array(n))
        walk_all(e, out);
      return;
    }
    if(!n.is_object())
      return;
    if(!type_of(n).empty())
      out.push_back(&n);
    for(const auto &kv : to_json_object(n))
      walk_all(kv.second, out);
  }

  void set_params(scopet &s, const jsont &args)
  {
    for(const char *g : {"posonlyargs", "args"})
      for(const jsont *p : items(mem(args, g)))
        s.params.push_back(sval(mem(*p, "arg")));
    for(const jsont *p : items(mem(args, "kwonlyargs")))
      s.kwonly.push_back(sval(mem(*p, "arg")));
    if(mem(args, "vararg").is_object())
      s.vararg = sval(mem(mem(args, "vararg"), "arg"));
    if(mem(args, "kwarg").is_object())
      s.kwarg = sval(mem(mem(args, "kwarg"), "arg"));
    s.locals.insert(s.params.begin(), s.params.end());
    s.locals.insert(s.kwonly.begin(), s.kwonly.end());
    if(!s.vararg.empty())
      s.locals.insert(s.vararg);
    if(!s.kwarg.empty())
      s.locals.insert(s.kwarg);
  }

  static std::string decorator_name(const jsont &d)
  {
    if(is(d, "Name"))
      return sval(mem(d, "id"));
    if(is(d, "Attribute"))
      return sval(mem(d, "attr"));
    if(is(d, "Call"))
      return decorator_name(mem(d, "func"));
    return {};
  }

  void collect(const jsont &node, scopet &scope)
  {
    std::vector<const jsont *> body;
    walk_no_scopes(node, body);
    for(const jsont *n : body)
    {
      if(is(*n, "Global"))
        for(const jsont *x : items(mem(*n, "names")))
          scope.globals.insert(sval(*x));
      else if(is(*n, "Nonlocal"))
        for(const jsont *x : items(mem(*n, "names")))
          scope.nonlocals.insert(sval(*x));
    }
    for(const jsont *n : body)
    {
      const std::string t = type_of(*n);
      if(t == "Name")
      {
        const std::string ctx = type_of(mem(*n, "ctx"));
        if(ctx == "Store" || ctx == "Del")
          scope.locals.insert(sval(mem(*n, "id")));
      }
      else if(t == "ExceptHandler" && mem(*n, "name").is_string())
        scope.locals.insert(sval(mem(*n, "name")));
      else if(t == "Import" || t == "ImportFrom")
      {
        if(t == "ImportFrom" && ival(mem(*n, "level")) == 0)
          for(const jsont *a : items(mem(*n, "names")))
            if(sval(mem(*a, "name")) == "*")
              star_imports.emplace_back(&scope, sval(mem(*n, "module")));
        for(const jsont *a : items(mem(*n, "names")))
        {
          std::string nm = mem(*a, "asname").is_string()
                             ? sval(mem(*a, "asname"))
                             : sval(mem(*a, "name"));
          nm = nm.substr(0, nm.find('.'));
          if(nm != "*")
            scope.locals.insert(nm);
        }
      }
      else if(t == "FunctionDef" || t == "AsyncFunctionDef" || t == "ClassDef")
        scope.locals.insert(sval(mem(*n, "name")));
      else if(t == "Yield" || t == "YieldFrom")
        scope.is_gen = true;
      else if(t == "NamedExpr" && scope.kind != "comp")
        scope.locals.insert(sval(mem(mem(*n, "target"), "id")));
    }
    for(const auto &g : scope.globals)
      scope.locals.erase(g);
    for(const auto &g : scope.nonlocals)
      scope.locals.erase(g);
    for(const jsont *n : body)
    {
      const std::string t = type_of(*n);
      if(t == "FunctionDef" || t == "AsyncFunctionDef")
      {
        scopet &s = new_scope(*n, scope, "func", sval(mem(*n, "name")));
        s.is_async = t == "AsyncFunctionDef";
        set_params(s, mem(*n, "args"));
        if(scope.kind == "class")
          s.cls = scope.cls;
        for(const jsont *d : items(mem(*n, "decorator_list")))
        {
          const std::string dn = decorator_name(*d);
          if(dn == "staticmethod")
            s.mkind = "static";
          else if(dn == "classmethod")
            s.mkind = "class";
          else if(dn == "property")
            s.mkind = "property";
          else if(
            is(*d, "Attribute") && (sval(mem(*d, "attr")) == "setter" ||
                                    sval(mem(*d, "attr")) == "deleter"))
            s.mkind = "setter";
          else if(scope.kind == "class")
            s.opaque = true;
          else
            s.decorated = true;
        }
        collect(*n, s);
      }
      else if(t == "Lambda")
      {
        scopet &s = new_scope(*n, scope, "lambda", "lambda");
        set_params(s, mem(*n, "args"));
        collect(*n, s);
      }
      else if(t == "ClassDef")
      {
        const std::string cn = sval(mem(*n, "name"));
        scopet &s = new_scope(*n, scope, "class", cn);
        s.cls = cn;
        auto ins = classes.emplace(cn, classt{});
        classt &ci = ins.first->second;
        if(!ins.second)
          ci.escaped = true; // redefined: keep it simple
        ci.name = cn;
        ci.node = n;
        for(const jsont *b : items(mem(*n, "bases")))
        {
          if(is(*b, "Name") && sval(mem(*b, "id")) == "object")
            continue;
          if(is(*b, "Name"))
            ci.bases.push_back(sval(mem(*b, "id")));
          else
            ci.opaque_base = true;
        }
        if(!items(mem(*n, "keywords")).empty())
          ci.opaque_base = true;
        // a class decorator: what it makes is not followed, but for
        // @dataclass, whose __init__ binds the annotated fields
        for(const jsont *d : items(mem(*n, "decorator_list")))
        {
          if(decorator_name(*d) == "dataclass")
            ci.dataclass = true;
          else
            ci.opaque_base = true;
        }
        for(const jsont *st : items(mem(*n, "body")))
          if(is(*st, "AnnAssign") && is(mem(*st, "target"), "Name"))
            ci.dc_fields.emplace_back(
              sval(mem(mem(*st, "target"), "id")),
              mem(*st, "value").is_object() ? &mem(*st, "value") : nullptr);
        collect(*n, s);
        for(const jsont *st : items(mem(*n, "body")))
          if(is(*st, "FunctionDef") || is(*st, "AsyncFunctionDef"))
            ci.methods[sval(mem(*st, "name"))] = scope_of_node.at(st)->qual;
      }
      else if(
        t == "ListComp" || t == "SetComp" || t == "DictComp" ||
        t == "GeneratorExp")
      {
        scopet &s = new_scope(*n, scope, "comp", "comp");
        for(const jsont *g : items(mem(*n, "generators")))
          bound_names(mem(*g, "target"), s.locals);
        collect(*n, s);
      }
    }
  }

  // ---- names -----------------------------------------------------------

  /// The variable a name refers to: {scope qual, name}, or {"builtin", ""}.
  std::pair<std::string, std::string>
  resolve(scopet *scope, const std::string &name, bool store)
  {
    scopet *s = scope;
    scopet *root = scope;
    while(root->parent != nullptr)
      root = root->parent;
    if(store)
    {
      if(s->globals.count(name))
        return {root->qual, name};
      if(s->nonlocals.count(name))
      {
        for(scopet *p = s->parent; p != nullptr; p = p->parent)
          if(
            (p->kind == "func" || p->kind == "lambda") && p->locals.count(name))
            return {p->qual, name};
        return {root->qual, name};
      }
      if(s->kind == "comp" && !s->locals.count(name))
      {
        scopet *p = s;
        while(p->kind == "comp")
          p = p->parent;
        return resolve(p, name, true);
      }
      return {s->qual, name};
    }
    while(s != nullptr)
    {
      if(s->globals.count(name))
        return root->locals.count(name)
                 ? std::pair<std::string, std::string>{root->qual, name}
                 : std::pair<std::string, std::string>{"builtin", ""};
      if(!s->nonlocals.count(name) && s->locals.count(name))
        return {s->qual, name};
      s = s->parent;
      while(s != nullptr && s->kind == "class")
        s = s->parent;
    }
    return {"builtin", ""};
  }

  // ---- lattice ---------------------------------------------------------

  vsett &getvar(const std::string &q, const std::string &n)
  {
    return vars[{q, n}];
  }

  void join_into(vsett &target, const vsett &values)
  {
    const std::size_t before = target.size();
    target.insert(values.begin(), values.end());
    if(target.size() != before)
      changed = true;
  }

  objt &obj(const std::string &site, const std::string &k)
  {
    auto it = heap.find(site);
    if(it == heap.end())
    {
      changed = true;
      objt o;
      o.kind = k;
      it = heap.emplace(site, std::move(o)).first;
    }
    return it->second;
  }

  std::string site_of(const jsont &n, const std::string &tag)
  {
    // the node's identity: unique across the modules of the program
    return type_of(n).substr(0, 1) +
           std::to_string(reinterpret_cast<std::uintptr_t>(&n)) + ":" + tag;
  }

  void add_elems(objt &o, vsett values)
  {
    if(o.escaped)
    {
      escape(values);
      values.insert(ANY);
    }
    join_into(o.elems, values);
  }

  void escape(const vsett &values)
  {
    std::set<atomt> seen;
    escape_rec(values, seen);
  }

  void escape_rec(const vsett &values, std::set<atomt> &seen)
  {
    for(const atomt &d : vsett{values})
    {
      if(!seen.insert(d).second)
        continue;
      const std::string k = kind_of(d);
      if(is_heap_kind(k))
      {
        auto it = heap.find(payload(d));
        if(it == heap.end())
          continue;
        objt &o = it->second;
        if(!o.escaped)
        {
          o.escaped = true;
          changed = true;
        }
        vsett inner = o.elems;
        inner.insert(o.keys.begin(), o.keys.end());
        inner.insert(o.vals.begin(), o.vals.end());
        for(const auto &r : o.rec)
          inner.insert(r.second.begin(), r.second.end());
        for(const auto &c : o.comps)
          inner.insert(c.begin(), c.end());
        join_into(o.elems, {ANY});
        join_into(o.keys, {ANY});
        join_into(o.vals, {ANY});
        for(auto &r : o.rec)
          join_into(r.second, {ANY});
        for(auto &c : o.comps)
          join_into(c, {ANY});
        escape_rec(inner, seen);
      }
      else if(k == "inst")
      {
        auto it = classes.find(payload(d));
        if(it != classes.end() && !it->second.escaped)
        {
          it->second.escaped = true;
          changed = true;
          vsett inner;
          for(const auto &f : it->second.fields)
            inner.insert(f.second.begin(), f.second.end());
          escape_rec(inner, seen);
          for(const auto &m : it->second.methods)
            escape_func(m.second);
        }
      }
      else if(k == "class")
        escape_rec({"inst:" + payload(d)}, seen);
      else if(k == "func")
        escape_func(payload(d));
      else if(k == "bmeth" || k == "cmeth")
        escape_func(split_bar(payload(d))[0]);
      else if(k == "gen")
        escape_rec(yields[payload(d)], seen);
      else if(k == "bimeth")
      {
        const auto parts = split_bar(payload(d));
        if(parts.size() >= 3)
        {
          // the base atom is everything after the second bar
          const std::string p = payload(d);
          const auto b1 = p.find('|');
          const auto b2 = p.find('|', b1 + 1);
          escape_rec({p.substr(b2 + 1)}, seen);
        }
      }
    }
  }

  void escape_func(const std::string &q)
  {
    if(fescaped.insert(q).second)
    {
      changed = true;
      escape(returns[q]);
    }
  }

  // ---- classes ---------------------------------------------------------

  std::vector<std::string> mro(const std::string &c)
  {
    std::vector<std::string> out, todo{c};
    while(!todo.empty())
    {
      const std::string x = todo.front();
      todo.erase(todo.begin());
      if(std::find(out.begin(), out.end(), x) != out.end())
        continue;
      out.push_back(x);
      auto it = classes.find(x);
      if(it != classes.end())
        todo.insert(
          todo.end(), it->second.bases.begin(), it->second.bases.end());
    }
    return out;
  }

  bool class_opaque(const std::string &c)
  {
    for(const auto &x : mro(c))
    {
      auto it = classes.find(x);
      if(it == classes.end() || it->second.opaque_base || it->second.escaped)
        return true;
      for(const char *h :
          {"__getattr__",
           "__getattribute__",
           "__setattr__",
           "__delattr__",
           "__new__"})
        if(it->second.methods.count(h))
          return true;
    }
    return dynamic_attrs;
  }

  bool unknown_base(const std::string &c)
  {
    for(const auto &x : mro(c))
    {
      auto it = classes.find(x);
      if(
        it == classes.end() || it->second.opaque_base ||
        it->second.methods.count("__new__"))
        return true;
    }
    return false;
  }

  std::vector<std::string> subclasses(const std::string &c)
  {
    std::vector<std::string> out;
    for(const auto &kv : classes)
    {
      const auto m = mro(kv.first);
      if(std::find(m.begin(), m.end(), c) != m.end())
        out.push_back(kv.first);
    }
    return out;
  }

  std::string lookup_method(
    const std::string &c,
    const std::string &name,
    const std::string &after = {})
  {
    auto m = mro(c);
    if(!after.empty())
    {
      auto it = std::find(m.begin(), m.end(), after);
      if(it != m.end())
        m.erase(m.begin(), it + 1);
    }
    for(const auto &x : m)
    {
      auto it = classes.find(x);
      if(it == classes.end())
        return {};
      auto mt = it->second.methods.find(name);
      if(mt != it->second.methods.end())
        return mt->second;
    }
    return {};
  }

  bool defines(const std::string &c, const std::string &name)
  {
    for(const auto &x : mro(c))
    {
      auto it = classes.find(x);
      if(it == classes.end())
        return true;
      if(it->second.methods.count(name) || it->second.attrs.count(name))
        return true;
    }
    return false;
  }

  // the remaining members are defined below
  void exec_function(scopet &s);
  void exec_body(const jsont &stmts, ctxt &c);
  void exec_stmt(const jsont &st, ctxt &c);
  std::string func_qual(const ctxt &c);
  void store_name(const std::string &name, const vsett &v, ctxt &c);
  void assign(const jsont &t, const vsett &v, ctxt &c);
  vsett item_at(const vsett &v, std::size_t i, std::size_t n, bool starred);
  void store_attr(const vsett &base, const std::string &a, const vsett &v);
  void store_item(
    const vsett &base,
    const jsont &key_node,
    const vsett &key,
    const vsett &v);
  ctxt narrowed(
    const ctxt &c,
    const std::map<std::string, ctxt::factt> &facts,
    const jsont &stmts);
  bool narrowable(scopet *scope, const std::string &name);
  void narrow_facts(
    const jsont &test,
    std::map<std::string, ctxt::factt> &pos,
    std::map<std::string, ctxt::factt> &neg);
  vsett apply_fact(const vsett &v, const ctxt::factt &f);
  vsett ev(const jsont &e, ctxt &c);
  vsett ev_inner(const jsont &e, ctxt &c);
  vsett ev_name_load(const jsont &e, ctxt &c);
  vsett binop(
    const std::string &op,
    const vsett &a,
    const vsett &b,
    const jsont &node);
  vsett binop1(
    const std::string &op,
    const atomt &x,
    const atomt &y,
    const jsont &node);
  vsett binop2(
    const std::string &op,
    const atomt &x,
    const atomt &y,
    const jsont &node);
  vsett
  attr(const vsett &base, const std::string &a, ctxt &c, const jsont &node);
  vsett inst_attr(
    const std::string &cls,
    const std::string &a,
    ctxt &c,
    const jsont &node);
  vsett subscript(const vsett &base, const jsont &key_node, const jsont &node);
  vsett iter_elems(const vsett &v);
  vsett ev_call(const jsont &e, ctxt &c);
  struct argt
  {
    bool starred;
    vsett v;
  };
  vsett call_desc(
    const atomt &d,
    const std::vector<argt> &args,
    const std::map<std::string, vsett> &kw,
    ctxt &c,
    const jsont &node);
  vsett call_user(
    const std::string &q,
    const std::vector<argt> &args,
    const std::map<std::string, vsett> &kw,
    ctxt &c,
    const jsont &node,
    const vsett *selfv);
  vsett call_builtin(
    const std::string &name,
    const std::vector<argt> &args,
    const std::map<std::string, vsett> &kw,
    ctxt &c,
    const jsont &node);
  vsett call_bimeth(
    const atomt &d,
    const std::vector<argt> &args,
    const std::map<std::string, vsett> &kw,
    ctxt &c,
    const jsont &node);
  void dataclass_init(
    const std::string &cn,
    const std::vector<argt> &args,
    const std::map<std::string, vsett> &kw);
  vsett all_args(
    const std::vector<argt> &args,
    const std::map<std::string, vsett> &kw);
  vsett new_seq(
    const jsont &node,
    const std::string &k,
    const vsett &el,
    const std::string &tag);
  vsett dict_vals(const vsett &v);
  void dunder_escape(const vsett &v, const std::string &m);
  bool matches_class_known(
    const atomt &d,
    const std::vector<std::string> &classes,
    bool &result);
};

bool may_fall_through(const jsont &stmts)
{
  for(const jsont *st : items(stmts))
  {
    const std::string t = type_of(*st);
    if(t == "Return" || t == "Raise")
      return false;
    if(
      t == "If" && !items(mem(*st, "orelse")).empty() &&
      !may_fall_through(mem(*st, "body")) &&
      !may_fall_through(mem(*st, "orelse")))
      return false;
    if(
      t == "While" && is(mem(*st, "test"), "Constant") &&
      mem(mem(*st, "test"), "value").is_true())
    {
      std::vector<const jsont *> sub;
      analysist::walk_all(*st, sub);
      bool brk = false;
      for(const jsont *x : sub)
        brk = brk || is(*x, "Break");
      if(!brk)
        return false;
    }
  }
  return true;
}

void analysist::exec_function(scopet &s)
{
  const jsont &node = *s.node;
  ctxt c{&s, {}};
  const std::string name = sval(mem(node, "name"));
  const bool dunder = name.size() > 4 && name.rfind("__", 0) == 0 &&
                      name.compare(name.size() - 2, 2, "__") == 0;
  bool anyp = fescaped.count(s.qual) || s.opaque || s.is_async ||
              (dunder && name != "__init__") || s.mkind == "setter";
  std::vector<std::string> allp = s.params;
  allp.insert(allp.end(), s.kwonly.begin(), s.kwonly.end());
  if(!s.cls.empty() && !s.params.empty() && s.mkind != "static")
  {
    vsett selfv;
    for(const auto &sub : subclasses(s.cls))
      selfv.insert((s.mkind == "class" ? "class:" : "inst:") + sub);
    join_into(getvar(s.qual, s.params[0]), selfv);
    allp.erase(allp.begin());
    if(class_opaque(s.cls))
      anyp = true;
  }
  if(anyp)
    for(const auto &p : allp)
      join_into(getvar(s.qual, p), {ANY});
  if(!s.vararg.empty())
  {
    const std::string site = "va:" + s.qual;
    objt &o = obj(site, "tuple");
    if(anyp)
      add_elems(o, {ANY});
    join_into(getvar(s.qual, s.vararg), {"tuple:" + site});
  }
  if(!s.kwarg.empty())
  {
    const std::string site = "kw:" + s.qual;
    objt &o = obj(site, "dict");
    o.recok = false;
    join_into(o.keys, {STR});
    if(anyp)
      join_into(o.vals, {ANY});
    join_into(getvar(s.qual, s.kwarg), {"dict:" + site});
  }
  exec_body(mem(node, "body"), c);
  vsett &ret = returns[s.qual];
  if(may_fall_through(mem(node, "body")))
    join_into(ret, {NONE});
  if(fescaped.count(s.qual))
    escape(ret);
}

void analysist::exec_body(const jsont &stmts, ctxt &c)
{
  for(const jsont *st : items(stmts))
    exec_stmt(*st, c);
}

std::string analysist::func_qual(const ctxt &c)
{
  for(scopet *s = c.scope; s != nullptr; s = s->parent)
    if(s->kind == "func" || s->kind == "lambda")
      return s->qual;
  return {};
}

void analysist::store_name(const std::string &name, const vsett &v, ctxt &c)
{
  const auto key = resolve(c.scope, name, true);
  join_into(getvar(key.first, key.second), v);
}

void analysist::exec_stmt(const jsont &st, ctxt &c)
{
  const std::string t = type_of(st);
  if(t == "FunctionDef" || t == "AsyncFunctionDef")
  {
    scopet &s = *scope_of_node.at(&st);
    const jsont &a = mem(st, "args");
    for(const jsont *d : items(mem(a, "defaults")))
      ev(*d, c);
    for(const jsont *d : items(mem(a, "kw_defaults")))
      if(d->is_object())
        ev(*d, c);
    std::vector<const jsont *> pos = items(mem(a, "posonlyargs"));
    for(const jsont *p : items(mem(a, "args")))
      pos.push_back(p);
    const auto defs = items(mem(a, "defaults"));
    for(std::size_t i = 0; i < defs.size() && i < pos.size(); ++i)
      join_into(
        getvar(s.qual, sval(mem(*pos[pos.size() - defs.size() + i], "arg"))),
        exprs[defs[i]]);
    const auto kwo = items(mem(a, "kwonlyargs"));
    const auto kwd = items(mem(a, "kw_defaults"));
    for(std::size_t i = 0; i < kwo.size() && i < kwd.size(); ++i)
      if(kwd[i]->is_object())
        join_into(getvar(s.qual, sval(mem(*kwo[i], "arg"))), exprs[kwd[i]]);
    std::vector<vsett> decs;
    for(const jsont *d : items(mem(st, "decorator_list")))
      decs.push_back(ev(*d, c));
    vsett val{"func:" + s.qual};
    if(s.opaque || !s.mkind.empty())
      val = {ANY};
    if(s.opaque)
      escape_func(s.qual);
    else if(s.decorated)
    {
      // PLR 8.7: the name is bound to the decorators' result
      for(auto it = decs.rbegin(); it != decs.rend(); ++it)
      {
        vsett nv;
        for(const atomt &d : *it)
        {
          const vsett r = call_desc(d, {argt{false, val}}, {}, c, st);
          nv.insert(r.begin(), r.end());
        }
        val = nv;
      }
    }
    store_name(sval(mem(st, "name")), val, c);
  }
  else if(t == "ClassDef")
  {
    scopet &s = *scope_of_node.at(&st);
    for(const jsont *b : items(mem(st, "bases")))
      ev(*b, c);
    for(const jsont *d : items(mem(st, "decorator_list")))
      ev(*d, c);
    ctxt cc{&s, {}};
    classt &ci = classes.at(sval(mem(st, "name")));
    for(const jsont *sub : items(mem(st, "body")))
      exec_stmt(*sub, cc);
    for(const auto &nm : s.locals)
    {
      if(ci.methods.count(nm))
        continue;
      auto v = vars.find({s.qual, nm});
      if(v != vars.end() && !v->second.empty())
        join_into(ci.attrs[nm], v->second);
    }
    store_name(sval(mem(st, "name")), {"class:" + ci.name}, c);
  }
  else if(t == "Return")
  {
    const vsett v =
      mem(st, "value").is_object() ? ev(mem(st, "value"), c) : vsett{NONE};
    const std::string q = func_qual(c);
    if(!q.empty())
      join_into(returns[q], v);
  }
  else if(t == "Assign")
  {
    const vsett v = ev(mem(st, "value"), c);
    for(const jsont *tg : items(mem(st, "targets")))
      assign(*tg, v, c);
  }
  else if(t == "AnnAssign")
  {
    if(mem(st, "value").is_object())
      assign(mem(st, "target"), ev(mem(st, "value"), c), c);
  }
  else if(t == "AugAssign")
  {
    const jsont &tg = mem(st, "target");
    vsett cur = is(tg, "Name") ? ev_name_load(tg, c) : ev(tg, c);
    const vsett v = ev(mem(st, "value"), c);
    const std::string op = type_of(mem(st, "op"));
    if(op == "Add")
      for(const atomt &d : cur)
        if(kind_of(d) == "list")
          add_elems(heap.at(payload(d)), iter_elems(v));
    assign(tg, binop(op, cur, v, st), c);
  }
  else if(t == "For" || t == "AsyncFor")
  {
    const vsett it = ev(mem(st, "iter"), c);
    assign(mem(st, "target"), t == "For" ? iter_elems(it) : vsett{ANY}, c);
    exec_body(mem(st, "body"), c);
    exec_body(mem(st, "orelse"), c);
  }
  else if(t == "While" || t == "If")
  {
    ev(mem(st, "test"), c);
    std::map<std::string, ctxt::factt> pos, neg;
    narrow_facts(mem(st, "test"), pos, neg);
    ctxt bc = narrowed(c, pos, mem(st, "body"));
    ctxt ec = narrowed(c, neg, mem(st, "orelse"));
    exec_body(mem(st, "body"), bc);
    exec_body(mem(st, "orelse"), ec);
  }
  else if(t == "With" || t == "AsyncWith")
  {
    for(const jsont *item : items(mem(st, "items")))
    {
      const vsett v = ev(mem(*item, "context_expr"), c);
      if(!mem(*item, "optional_vars").is_object())
        continue;
      vsett ent;
      vsett others;
      for(const atomt &d : v)
      {
        if(kind_of(d) == "inst" && !class_opaque(payload(d)))
        {
          const std::string q = lookup_method(payload(d), "__enter__");
          if(!q.empty())
          {
            const vsett selfv{d};
            call_user(q, {}, {}, c, st, &selfv);
            const vsett &r = returns[q];
            ent.insert(r.begin(), r.end());
            continue;
          }
        }
        ent.insert(ANY);
        others.insert(d);
      }
      escape(others);
      assign(mem(*item, "optional_vars"), ent, c);
    }
    exec_body(mem(st, "body"), c);
  }
  else if(t == "Try" || t == "TryStar")
  {
    exec_body(mem(st, "body"), c);
    for(const jsont *h : items(mem(st, "handlers")))
    {
      if(mem(*h, "type").is_object())
        ev(mem(*h, "type"), c);
      if(mem(*h, "name").is_string())
        store_name(sval(mem(*h, "name")), {ANY}, c);
      exec_body(mem(*h, "body"), c);
    }
    exec_body(mem(st, "orelse"), c);
    exec_body(mem(st, "finalbody"), c);
  }
  else if(t == "Expr")
    ev(mem(st, "value"), c);
  else if(t == "Assert")
  {
    ev(mem(st, "test"), c);
    if(mem(st, "msg").is_object())
      ev(mem(st, "msg"), c);
  }
  else if(t == "Raise")
  {
    if(mem(st, "exc").is_object())
      escape(ev(mem(st, "exc"), c));
    if(mem(st, "cause").is_object())
      ev(mem(st, "cause"), c);
  }
  else if(t == "Delete")
  {
    for(const jsont *tg : items(mem(st, "targets")))
      if(!is(*tg, "Name"))
        ev(*tg, c);
  }
  else if(t == "Import")
  {
    for(const jsont *a : items(mem(st, "names")))
    {
      const std::string full = sval(mem(*a, "name"));
      // `import a.b` binds a (the package), `import a.b as k` binds k to
      // a.b (PLR 7.11)
      if(mem(*a, "asname").is_string())
        store_name(sval(mem(*a, "asname")), {"module:" + full}, c);
      else
        store_name(
          full.substr(0, full.find('.')),
          {"module:" + full.substr(0, full.find('.'))},
          c);
    }
  }
  else if(t == "ImportFrom")
  {
    const std::string mod = sval(mem(st, "module"));
    const bool here = ival(mem(st, "level")) == 0 && in_program(mod);
    for(const jsont *a : items(mem(st, "names")))
    {
      const std::string nm = sval(mem(*a, "name"));
      const std::string as =
        mem(*a, "asname").is_string() ? sval(mem(*a, "asname")) : nm;
      if(!here)
      {
        if(nm == "*")
          dynamic_attrs = true;
        else
          store_name(as, {ANY}, c);
        continue;
      }
      // a module of the program: its bindings (PLR 7.11 copies them; the
      // analysis joins them, flow-insensitively)
      const std::string root = module_root(mod);
      const scopet &ms = scopes.at(root);
      if(nm == "*")
      {
        // the public names, or all of them when __all__ selects
        const bool has_all = ms.locals.count("__all__") != 0;
        for(const auto &x : ms.locals)
          if(has_all || x.empty() || x[0] != '_')
            store_name(x, vsett{getvar(root, x)}, c);
        continue;
      }
      if(ms.locals.count(nm))
        store_name(as, vsett{getvar(root, nm)}, c);
      else if(in_program(mod + "." + nm))
        store_name(as, {"module:" + mod + "." + nm}, c);
      else
        store_name(as, {ANY}, c);
    }
  }
  else if(t == "Match")
  {
    ev(mem(st, "subject"), c);
    for(const jsont *cs : items(mem(st, "cases")))
    {
      std::vector<const jsont *> sub;
      walk_all(mem(*cs, "pattern"), sub);
      for(const jsont *n : sub)
      {
        if(
          (is(*n, "MatchAs") || is(*n, "MatchStar")) &&
          mem(*n, "name").is_string())
          store_name(sval(mem(*n, "name")), {ANY}, c);
        if(is(*n, "MatchMapping") && mem(*n, "rest").is_string())
          store_name(sval(mem(*n, "rest")), {ANY}, c);
      }
      if(mem(*cs, "guard").is_object())
        ev(mem(*cs, "guard"), c);
      exec_body(mem(*cs, "body"), c);
    }
  }
  else if(
    t == "Pass" || t == "Break" || t == "Continue" || t == "Global" ||
    t == "Nonlocal")
  {
  }
  else
  {
    // an unknown statement: what it binds is anything
    std::vector<const jsont *> sub;
    walk_all(st, sub);
    for(const jsont *n : sub)
      if(is(*n, "Name") && is(mem(*n, "ctx"), "Store"))
        store_name(sval(mem(*n, "id")), {ANY}, c);
  }
}

void analysist::assign(const jsont &t, const vsett &v, ctxt &c)
{
  const std::string k = type_of(t);
  if(k == "Name")
    store_name(sval(mem(t, "id")), v, c);
  else if(k == "Tuple" || k == "List")
  {
    const auto elts = items(mem(t, "elts"));
    bool star = false;
    for(const jsont *e : elts)
      star = star || is(*e, "Starred");
    for(std::size_t i = 0; i < elts.size(); ++i)
    {
      if(is(*elts[i], "Starred"))
      {
        const std::string site = site_of(*elts[i], "star");
        add_elems(obj(site, "list"), iter_elems(v));
        assign(mem(*elts[i], "value"), {"list:" + site}, c);
      }
      else
        assign(*elts[i], item_at(v, i, elts.size(), star), c);
    }
  }
  else if(k == "Attribute")
    store_attr(ev(mem(t, "value"), c), sval(mem(t, "attr")), v);
  else if(k == "Subscript")
  {
    const vsett base = ev(mem(t, "value"), c);
    const vsett key = ev(mem(t, "slice"), c);
    store_item(base, mem(t, "slice"), key, v);
  }
  else if(k == "Starred")
    assign(mem(t, "value"), v, c);
}

vsett analysist::item_at(
  const vsett &v,
  std::size_t i,
  std::size_t n,
  bool starred)
{
  vsett out;
  for(const atomt &d : v)
  {
    if(kind_of(d) == "tuple")
    {
      const objt &o = heap.at(payload(d));
      if(o.has_comps && o.comps.size() == n && !starred)
      {
        out.insert(o.comps[i].begin(), o.comps[i].end());
        continue;
      }
    }
    const vsett e = iter_elems({d});
    out.insert(e.begin(), e.end());
  }
  return out;
}

void analysist::store_attr(
  const vsett &base,
  const std::string &a,
  const vsett &v)
{
  for(const atomt &d : base)
  {
    const std::string k = kind_of(d);
    if(k == "inst")
    {
      auto it = classes.find(payload(d));
      if(it == classes.end())
        continue;
      if(class_opaque(payload(d)))
        escape(v);
      join_into(it->second.fields[a], v);
    }
    else if(k == "class")
    {
      auto it = classes.find(payload(d));
      if(it != classes.end())
        join_into(it->second.attrs[a], v);
    }
    else if(k == "module" && in_program(payload(d)))
      join_into(getvar(module_root(payload(d)), a), v);
    else
      escape(v);
  }
}

void analysist::store_item(
  const vsett &base,
  const jsont &key_node,
  const vsett &key,
  const vsett &v)
{
  for(const atomt &d : base)
  {
    const std::string k = kind_of(d);
    if(k == "list")
    {
      objt &o = heap.at(payload(d));
      add_elems(o, is(key_node, "Slice") ? iter_elems(v) : v);
    }
    else if(k == "dict")
    {
      objt &o = heap.at(payload(d));
      if(o.escaped)
      {
        vsett both = v;
        both.insert(key.begin(), key.end());
        escape(both);
      }
      join_into(o.keys, key);
      join_into(o.vals, v);
      bool ok;
      const std::string cs = const_str(key_node, ok);
      if(ok && o.recok)
        join_into(o.rec[cs], v);
      else if(o.recok)
      {
        o.recok = false;
        changed = true;
      }
    }
    else if(k == "inst")
    {
      const std::string q = class_opaque(payload(d))
                              ? std::string{}
                              : lookup_method(payload(d), "__setitem__");
      if(q.empty())
      {
        vsett both = v;
        both.insert(key.begin(), key.end());
        escape(both);
      }
    }
    else
    {
      vsett both = v;
      both.insert(key.begin(), key.end());
      escape(both);
    }
  }
}

// ---- narrowing ---------------------------------------------------------

bool analysist::narrowable(scopet *scope, const std::string &name)
{
  if(scope->kind != "func" && scope->kind != "lambda" && scope->kind != "comp")
    return false;
  if(!scope->locals.count(name))
    return false;
  for(auto &kv : scopes)
    for(scopet *p = kv.second.parent; p != nullptr; p = p->parent)
      if(p == scope && kv.second.nonlocals.count(name))
        return false;
  return true;
}

ctxt analysist::narrowed(
  const ctxt &c,
  const std::map<std::string, ctxt::factt> &facts,
  const jsont &stmts)
{
  if(facts.empty())
    return c;
  std::set<std::string> assigned;
  std::vector<const jsont *> sub;
  walk_all(stmts, sub);
  for(const jsont *n : sub)
  {
    if(is(*n, "Name"))
    {
      const std::string ctx = type_of(mem(*n, "ctx"));
      if(ctx == "Store" || ctx == "Del")
        assigned.insert(sval(mem(*n, "id")));
    }
    else if(is(*n, "NamedExpr"))
      assigned.insert(sval(mem(mem(*n, "target"), "id")));
  }
  ctxt out = c;
  for(const auto &kv : facts)
  {
    if(assigned.count(kv.first) || !narrowable(c.scope, kv.first))
      continue;
    auto it = out.narrow.find(kv.first);
    if(it == out.narrow.end())
      out.narrow[kv.first] = kv.second;
    else
    {
      ctxt::factt both;
      both.what = "and";
      both.parts = {it->second, kv.second};
      it->second = both;
    }
  }
  return out;
}

void analysist::narrow_facts(
  const jsont &test,
  std::map<std::string, ctxt::factt> &pos,
  std::map<std::string, ctxt::factt> &neg)
{
  if(is(test, "UnaryOp") && is(mem(test, "op"), "Not"))
  {
    narrow_facts(mem(test, "operand"), neg, pos);
    return;
  }
  if(is(test, "BoolOp") && is(mem(test, "op"), "And"))
  {
    for(const jsont *v : items(mem(test, "values")))
    {
      std::map<std::string, ctxt::factt> p, n;
      narrow_facts(*v, p, n);
      for(const auto &kv : p)
      {
        auto it = pos.find(kv.first);
        if(it == pos.end())
          pos[kv.first] = kv.second;
        else
        {
          ctxt::factt both;
          both.what = "and";
          both.parts = {it->second, kv.second};
          it->second = both;
        }
      }
    }
    return;
  }
  if(
    is(test, "Call") && is(mem(test, "func"), "Name") &&
    sval(mem(mem(test, "func"), "id")) == "isinstance")
  {
    const auto args = items(mem(test, "args"));
    if(args.size() != 2 || !is(*args[0], "Name"))
      return;
    std::vector<std::string> cls;
    if(is(*args[1], "Name"))
      cls.push_back(sval(mem(*args[1], "id")));
    else if(is(*args[1], "Tuple"))
    {
      for(const jsont *e : items(mem(*args[1], "elts")))
      {
        if(!is(*e, "Name"))
          return;
        cls.push_back(sval(mem(*e, "id")));
      }
    }
    else
      return;
    const std::string nm = sval(mem(*args[0], "id"));
    ctxt::factt f;
    f.what = "isinst";
    f.classes = cls;
    f.flag = true;
    pos[nm] = f;
    f.flag = false;
    neg[nm] = f;
    return;
  }
  if(is(test, "Compare") && is(mem(test, "left"), "Name"))
  {
    const auto ops = items(mem(test, "ops"));
    const auto cmp = items(mem(test, "comparators"));
    if(
      ops.size() == 1 && cmp.size() == 1 && is(*cmp[0], "Constant") &&
      mem(*cmp[0], "value").is_null())
    {
      const std::string nm = sval(mem(mem(test, "left"), "id"));
      ctxt::factt f;
      f.what = "none";
      if(is(*ops[0], "Is"))
      {
        f.flag = true;
        pos[nm] = f;
        f.flag = false;
        neg[nm] = f;
      }
      else if(is(*ops[0], "IsNot"))
      {
        f.flag = false;
        pos[nm] = f;
        f.flag = true;
        neg[nm] = f;
      }
    }
    return;
  }
  if(is(test, "Name"))
  {
    ctxt::factt f;
    f.what = "none";
    f.flag = false;
    pos[sval(mem(test, "id"))] = f;
  }
}

bool analysist::matches_class_known(
  const atomt &d,
  const std::vector<std::string> &cls,
  bool &result)
{
  // true when isinstance(value of d, cls) is known: result holds it
  bool res = false;
  bool unknown = false;
  for(const auto &c : cls)
  {
    if(classes.count(c))
    {
      if(kind_of(d) == "inst")
      {
        const auto m = mro(payload(d));
        if(std::find(m.begin(), m.end(), c) != m.end())
        {
          result = true;
          return true;
        }
        if(class_opaque(payload(d)))
          unknown = true;
      }
      continue;
    }
    const auto bk = builtin_class_kind().find(c);
    if(bk == builtin_class_kind().end())
    {
      if(c == "object")
      {
        result = true;
        return true;
      }
      return false;
    }
    if(kind_of(d) == "inst")
    {
      if(class_opaque(payload(d)))
        unknown = true;
      continue;
    }
    if(c == "int" && (d == INT || d == BOOL))
    {
      result = true;
      return true;
    }
    if(is_scalar(bk->second))
    {
      if(d == bk->second)
      {
        result = true;
        return true;
      }
    }
    else if(kind_of(d) == bk->second)
    {
      // a set atom also stands for a frozenset
      if(bk->second == "set")
        unknown = true;
      else
      {
        result = true;
        return true;
      }
    }
    const std::string k = kind_of(d);
    if(
      k == "iter" || k == "func" || k == "bmeth" || k == "cmeth" ||
      k == "gen" || k == "class" || k == "module" || k == "builtin" ||
      k == "bimeth" || k == "super")
      unknown = true;
  }
  if(unknown)
    return false;
  result = res;
  return true;
}

vsett analysist::apply_fact(const vsett &v, const ctxt::factt &f)
{
  if(f.what == "and")
  {
    vsett r = v;
    for(const auto &p : f.parts)
      r = apply_fact(r, p);
    return r;
  }
  if(f.what == "none")
  {
    if(f.flag)
      return (v.count(NONE) || v.count(ANY)) ? vsett{NONE} : vsett{};
    vsett r = v;
    r.erase(NONE);
    return r;
  }
  // isinstance
  vsett out;
  for(const atomt &d : v)
  {
    if(d == ANY)
    {
      bool all_scalar = f.flag;
      for(const auto &c : f.classes)
      {
        const auto bk = builtin_class_kind().find(c);
        all_scalar = all_scalar && bk != builtin_class_kind().end() &&
                     is_scalar(bk->second);
      }
      if(all_scalar)
        for(const auto &c : f.classes)
        {
          out.insert(builtin_class_kind().at(c));
          if(c == "int")
            out.insert(BOOL);
        }
      else
        out.insert(ANY);
      continue;
    }
    bool result;
    if(!matches_class_known(d, f.classes, result) || result == f.flag)
      out.insert(d);
  }
  return out;
}

// ---- expressions -------------------------------------------------------

vsett analysist::ev(const jsont &e, ctxt &c)
{
  vsett r = ev_inner(e, c);
  vsett &rec = exprs[&e];
  rec.insert(r.begin(), r.end());
  return r;
}

vsett analysist::ev_name_load(const jsont &e, ctxt &c)
{
  const std::string id = sval(mem(e, "id"));
  const auto key = resolve(c.scope, id, false);
  if(key.first == "builtin")
  {
    if(classes.count(id))
      return {"class:" + id};
    if(id == "__name__" || id == "__qualname__")
      return {STR};
    if(nondet_builtins().count(id) || builtin_names().count(id))
      return {"builtin:" + id};
    return {ANY};
  }
  vsett v = getvar(key.first, key.second);
  if(scopes.at(key.first).kind == "module" && dynamic_attrs)
    v.insert(ANY);
  auto f = c.narrow.find(id);
  if(f != c.narrow.end() && key.first == c.scope->qual)
    v = apply_fact(v, f->second);
  return v;
}

vsett analysist::ev_inner(const jsont &e, ctxt &c)
{
  const std::string t = type_of(e);
  if(t == "Constant")
  {
    const jsont &v = mem(e, "value");
    if(v.is_null())
      return {NONE};
    if(v.is_true() || v.is_false())
      return {BOOL};
    if(v.is_number())
      return v.value.find_first_of(".eEIN") == std::string::npos ? vsett{INT}
                                                                 : vsett{FLOAT};
    if(v.is_string())
    {
      // bytes are serialised as their repr, which a str can equal
      const std::string &s = v.value;
      if(s.size() >= 3 && s[0] == 'b' && (s[1] == '\'' || s[1] == '"'))
        return {STR, BYTES};
      return {STR};
    }
    if(v.is_object() && mem(v, "__complex__").is_true())
      return {COMPLEX};
    return {ANY};
  }
  if(t == "Name")
    return ev_name_load(e, c);
  if(t == "JoinedStr")
  {
    for(const jsont *x : items(mem(e, "values")))
      ev(*x, c);
    return {STR};
  }
  if(t == "FormattedValue")
  {
    ev(mem(e, "value"), c);
    if(mem(e, "format_spec").is_object())
      ev(mem(e, "format_spec"), c);
    return {STR};
  }
  if(t == "List" || t == "Tuple" || t == "Set")
  {
    const std::string k = t == "List" ? "list" : t == "Tuple" ? "tuple" : "set";
    const std::string site = site_of(e, "");
    obj(site, k);
    std::vector<vsett> comps;
    bool starred = false;
    for(const jsont *x : items(mem(e, "elts")))
    {
      vsett v =
        is(*x, "Starred") ? iter_elems(ev(mem(*x, "value"), c)) : ev(*x, c);
      starred = starred || is(*x, "Starred");
      comps.push_back(v);
      add_elems(heap.at(site), v);
    }
    objt &o = heap.at(site);
    if(k == "tuple" && !starred)
    {
      if(!o.has_comps)
      {
        o.has_comps = true;
        o.comps.assign(comps.size(), vsett{});
        changed = true;
      }
      for(std::size_t i = 0; i < comps.size() && i < o.comps.size(); ++i)
        join_into(o.comps[i], comps[i]);
    }
    return {k + ":" + site};
  }
  if(t == "Dict")
  {
    const std::string site = site_of(e, "");
    obj(site, "dict");
    display_of_site[site] = &e;
    const auto ks = items(mem(e, "keys"));
    const auto vs = items(mem(e, "values"));
    for(std::size_t i = 0; i < ks.size() && i < vs.size(); ++i)
    {
      if(!ks[i]->is_object())
      {
        const vsett src = ev(*vs[i], c);
        objt &o = heap.at(site);
        o.recok = false;
        for(const atomt &d : src)
        {
          if(kind_of(d) == "dict")
          {
            const objt so = heap.at(payload(d));
            join_into(heap.at(site).keys, so.keys);
            join_into(heap.at(site).vals, so.vals);
          }
          else
          {
            join_into(heap.at(site).keys, {ANY});
            join_into(heap.at(site).vals, {ANY});
          }
        }
        continue;
      }
      const vsett kv = ev(*ks[i], c);
      const vsett vv = ev(*vs[i], c);
      objt &o = heap.at(site);
      join_into(o.keys, kv);
      join_into(o.vals, vv);
      bool ok;
      const std::string cs = const_str(*ks[i], ok);
      if(ok && kv.size() == 1 && *kv.begin() == STR)
        join_into(o.rec[cs], vv);
      else
        o.recok = false;
    }
    return {"dict:" + site};
  }
  if(
    t == "ListComp" || t == "SetComp" || t == "GeneratorExp" || t == "DictComp")
  {
    scopet *s = scope_of_node.at(&e);
    ctxt cc{s, {}};
    bool first = true;
    for(const jsont *g : items(mem(e, "generators")))
    {
      const vsett it = ev(mem(*g, "iter"), first ? c : cc);
      first = false;
      assign(mem(*g, "target"), iter_elems(it), cc);
      for(const jsont *cond : items(mem(*g, "ifs")))
      {
        ev(*cond, cc);
        std::map<std::string, ctxt::factt> p, n;
        narrow_facts(*cond, p, n);
        for(const auto &kv : p)
          if(narrowable(s, kv.first))
            cc.narrow[kv.first] = kv.second;
      }
    }
    const std::string site = site_of(e, "");
    if(t == "DictComp")
    {
      obj(site, "dict").recok = false;
      const vsett k = ev(mem(e, "key"), cc);
      const vsett v = ev(mem(e, "value"), cc);
      join_into(heap.at(site).keys, k);
      join_into(heap.at(site).vals, v);
      return {"dict:" + site};
    }
    const std::string k = t == "ListComp"  ? "list"
                          : t == "SetComp" ? "set"
                                           : "iter";
    obj(site, k);
    const vsett el = ev(mem(e, "elt"), cc);
    add_elems(heap.at(site), el);
    return {k + ":" + site};
  }
  if(t == "BoolOp")
  {
    vsett out;
    for(const jsont *v : items(mem(e, "values")))
    {
      const vsett r = ev(*v, c);
      out.insert(r.begin(), r.end());
    }
    return out;
  }
  if(t == "UnaryOp")
  {
    const vsett v = ev(mem(e, "operand"), c);
    const std::string op = type_of(mem(e, "op"));
    if(op == "Not")
      return {BOOL};
    vsett out;
    for(const atomt &d : v)
    {
      if(d == INT || d == BOOL)
        out.insert(INT);
      else if((d == FLOAT || d == COMPLEX) && op != "Invert")
        out.insert(d);
      else if(is_scalar(d))
      {
        // TypeError: no value
      }
      else
        out.insert(ANY);
    }
    return out;
  }
  if(t == "BinOp")
  {
    const vsett l = ev(mem(e, "left"), c);
    const vsett r = ev(mem(e, "right"), c);
    return binop(type_of(mem(e, "op")), l, r, e);
  }
  if(t == "Compare")
  {
    std::vector<vsett> vs{ev(mem(e, "left"), c)};
    for(const jsont *x : items(mem(e, "comparators")))
      vs.push_back(ev(*x, c));
    const auto ops = items(mem(e, "ops"));
    for(std::size_t i = 0; i < ops.size() && i + 1 < vs.size(); ++i)
    {
      if(is(*ops[i], "Is") || is(*ops[i], "IsNot"))
        continue;
      bool inst = false, any = false;
      for(const auto &s : {vs[i], vs[i + 1]})
        for(const atomt &d : s)
        {
          any = any || d == ANY;
          inst = inst || kind_of(d) == "inst";
        }
      if(inst && !any)
        return {ANY};
    }
    return {BOOL};
  }
  if(t == "IfExp")
  {
    ev(mem(e, "test"), c);
    std::map<std::string, ctxt::factt> pos, neg;
    narrow_facts(mem(e, "test"), pos, neg);
    ctxt bc = c, ec = c;
    for(const auto &kv : pos)
      if(narrowable(c.scope, kv.first))
        bc.narrow[kv.first] = kv.second;
    for(const auto &kv : neg)
      if(narrowable(c.scope, kv.first))
        ec.narrow[kv.first] = kv.second;
    vsett out = ev(mem(e, "body"), bc);
    const vsett r = ev(mem(e, "orelse"), ec);
    out.insert(r.begin(), r.end());
    return out;
  }
  if(t == "NamedExpr")
  {
    const vsett v = ev(mem(e, "value"), c);
    store_name(sval(mem(mem(e, "target"), "id")), v, c);
    return v;
  }
  if(t == "Lambda")
  {
    scopet &s = *scope_of_node.at(&e);
    const jsont &a = mem(e, "args");
    for(const jsont *d : items(mem(a, "defaults")))
      ev(*d, c);
    std::vector<const jsont *> pos = items(mem(a, "posonlyargs"));
    for(const jsont *p : items(mem(a, "args")))
      pos.push_back(p);
    const auto defs = items(mem(a, "defaults"));
    for(std::size_t i = 0; i < defs.size() && i < pos.size(); ++i)
      join_into(
        getvar(s.qual, sval(mem(*pos[pos.size() - defs.size() + i], "arg"))),
        exprs[defs[i]]);
    ctxt lc{&s, {}};
    const vsett r = ev(mem(e, "body"), lc);
    join_into(returns[s.qual], r);
    if(fescaped.count(s.qual))
    {
      for(const auto &p : s.params)
        join_into(getvar(s.qual, p), {ANY});
      for(const auto &p : s.kwonly)
        join_into(getvar(s.qual, p), {ANY});
      escape(r);
    }
    return {"func:" + s.qual};
  }
  if(t == "Attribute")
    return attr(ev(mem(e, "value"), c), sval(mem(e, "attr")), c, e);
  if(t == "Subscript")
  {
    const vsett base = ev(mem(e, "value"), c);
    ev(mem(e, "slice"), c);
    return subscript(base, mem(e, "slice"), e);
  }
  if(t == "Slice")
  {
    for(const char *f : {"lower", "upper", "step"})
      if(mem(e, f).is_object())
        ev(mem(e, f), c);
    return {ANY};
  }
  if(t == "Call")
    return ev_call(e, c);
  if(t == "Starred")
    return ev(mem(e, "value"), c);
  if(t == "Yield" || t == "YieldFrom" || t == "Await")
  {
    const std::string q = func_qual(c);
    if(t == "Yield")
    {
      const vsett v =
        mem(e, "value").is_object() ? ev(mem(e, "value"), c) : vsett{NONE};
      if(!q.empty())
        join_into(yields[q], v);
    }
    else if(t == "YieldFrom")
    {
      const vsett v = ev(mem(e, "value"), c);
      if(!q.empty())
        join_into(yields[q], iter_elems(v));
    }
    else
      escape(ev(mem(e, "value"), c));
    return {ANY};
  }
  // anything else: its parts may be in its value
  if(e.is_object())
    for(const auto &kv : to_json_object(e))
      if(kv.second.is_object() && !type_of(kv.second).empty())
        escape(ev(kv.second, c));
  return {ANY};
}

vsett analysist::binop(
  const std::string &op,
  const vsett &a,
  const vsett &b,
  const jsont &node)
{
  if(a.count(ANY) || b.count(ANY))
    return {ANY};
  vsett out;
  for(const atomt &x : a)
    for(const atomt &y : b)
    {
      const vsett r = binop1(op, x, y, node);
      out.insert(r.begin(), r.end());
    }
  return out;
}

vsett analysist::binop1(
  const std::string &op,
  const atomt &x,
  const atomt &y,
  const jsont &node)
{
  const vsett r = binop2(op, x, y, node);
  // PLR 6.7: an operator on builtin scalars it is not defined for raises
  // TypeError: no value
  if(r == vsett{ANY} && is_scalar(x) && is_scalar(y))
    return {};
  return r;
}

vsett analysist::binop2(
  const std::string &op,
  const atomt &x,
  const atomt &y,
  const jsont &node)
{
  auto num = [](const atomt &a) { return a == INT || a == BOOL; };
  auto real = [](const atomt &a)
  { return a == INT || a == BOOL || a == FLOAT; };
  auto cplx = [&](const atomt &a) { return real(a) || a == COMPLEX; };
  const std::string kx = kind_of(x), ky = kind_of(y);
  if(kx == "inst" || ky == "inst")
    return {ANY};
  if(op == "BitAnd" || op == "BitOr" || op == "BitXor")
  {
    if(x == BOOL && y == BOOL)
      return {BOOL};
    if(num(x) && num(y))
      return {INT};
    if((kx == "set" || kx == "dict") && ky == kx)
    {
      const std::string site = site_of(node, "op");
      obj(site, kx);
      if(kx == "set")
      {
        vsett el = heap.at(payload(x)).elems;
        const vsett &e2 = heap.at(payload(y)).elems;
        el.insert(e2.begin(), e2.end());
        add_elems(heap.at(site), el);
      }
      else
      {
        heap.at(site).recok = false;
        for(const std::string &s : {payload(x), payload(y)})
        {
          const objt so = heap.at(s);
          join_into(heap.at(site).keys, so.keys);
          join_into(heap.at(site).vals, so.vals);
        }
      }
      return {kx + ":" + site};
    }
    return {ANY};
  }
  if(op == "LShift" || op == "RShift")
    return num(x) && num(y) ? vsett{INT} : vsett{ANY};
  auto seq_concat = [&](const std::string &tag) -> vsett
  {
    const std::string site = site_of(node, tag);
    obj(site, kx);
    vsett el = iter_elems({x});
    const vsett e2 = iter_elems({y});
    el.insert(e2.begin(), e2.end());
    add_elems(heap.at(site), el);
    return {kx + ":" + site};
  };
  if(op == "Add")
  {
    if(num(x) && num(y))
      return {INT};
    if(real(x) && real(y))
      return {FLOAT};
    if(x == STR && y == STR)
      return {STR};
    if(x == BYTES && y == BYTES)
      return {BYTES};
    if((kx == "list" || kx == "tuple") && ky == kx)
      return seq_concat("add");
    if((x == COMPLEX || y == COMPLEX) && cplx(x) && cplx(y))
      return {COMPLEX};
    return {ANY};
  }
  if(op == "Sub")
  {
    if(num(x) && num(y))
      return {INT};
    if(real(x) && real(y))
      return {FLOAT};
    if(kx == "set" && ky == "set")
    {
      const std::string site = site_of(node, "sub");
      obj(site, "set");
      add_elems(heap.at(site), heap.at(payload(x)).elems);
      return {"set:" + site};
    }
    if(cplx(x) && cplx(y))
      return {COMPLEX};
    return {ANY};
  }
  if(op == "Mult")
  {
    if(num(x) && num(y))
      return {INT};
    if(real(x) && real(y))
      return {FLOAT};
    if((x == STR && num(y)) || (y == STR && num(x)))
      return {STR};
    if((x == BYTES && num(y)) || (y == BYTES && num(x)))
      return {BYTES};
    for(const auto &pr : {std::make_pair(x, y), std::make_pair(y, x)})
    {
      const std::string ks = kind_of(pr.first);
      if((ks == "list" || ks == "tuple") && num(pr.second))
      {
        const std::string site = site_of(node, "mul");
        obj(site, ks);
        add_elems(heap.at(site), iter_elems({pr.first}));
        return {ks + ":" + site};
      }
    }
    if(cplx(x) && cplx(y))
      return {COMPLEX};
    return {ANY};
  }
  if(op == "Div")
  {
    if(real(x) && real(y))
      return {FLOAT};
    if(cplx(x) && cplx(y))
      return {COMPLEX};
    return {ANY};
  }
  if(op == "FloorDiv")
  {
    if(num(x) && num(y))
      return {INT};
    if(real(x) && real(y))
      return {FLOAT};
    return {ANY};
  }
  if(op == "Mod")
  {
    if(num(x) && num(y))
      return {INT};
    if(real(x) && real(y))
      return {FLOAT};
    if(x == STR)
      return {STR};
    if(x == BYTES)
      return {BYTES};
    return {ANY};
  }
  if(op == "Pow")
  {
    if(num(x) && num(y))
      return {INT, FLOAT};
    if(real(x) && real(y))
      return {FLOAT, COMPLEX};
    if(cplx(x) && cplx(y))
      return {COMPLEX};
    return {ANY};
  }
  return {ANY};
}

vsett analysist::attr(
  const vsett &base,
  const std::string &a,
  ctxt &c,
  const jsont &node)
{
  vsett out;
  for(const atomt &d : base)
  {
    const std::string k = kind_of(d);
    if(d == ANY)
      out.insert(ANY);
    else if(k == "inst")
    {
      const vsett r = inst_attr(payload(d), a, c, node);
      out.insert(r.begin(), r.end());
    }
    else if(k == "class")
    {
      const std::string cn = payload(d);
      const std::string q = lookup_method(cn, a);
      if(!q.empty())
      {
        const scopet &s = scopes.at(q);
        if(s.mkind == "class")
          out.insert("cmeth:" + q + "|" + cn);
        else if(s.mkind == "property" || s.mkind == "setter" || s.opaque)
          out.insert(ANY);
        else
          out.insert("func:" + q);
        continue;
      }
      bool found = false;
      for(const auto &x : mro(cn))
      {
        auto it = classes.find(x);
        if(it == classes.end())
          break;
        auto at = it->second.attrs.find(a);
        if(at != it->second.attrs.end())
        {
          out.insert(at->second.begin(), at->second.end());
          found = true;
          break;
        }
      }
      if(!found || class_opaque(cn))
        out.insert(ANY);
    }
    else if(k == "module" && in_program(payload(d)))
    {
      const std::string root = module_root(payload(d));
      if(scopes.at(root).locals.count(a))
      {
        const vsett &v = getvar(root, a);
        out.insert(v.begin(), v.end());
        if(dynamic_attrs)
          out.insert(ANY);
      }
      else if(in_program(payload(d) + "." + a))
        out.insert("module:" + payload(d) + "." + a);
      else
        out.insert(ANY);
    }
    else if(k == "super")
    {
      const auto parts = split_bar(payload(d));
      const std::string &cn = parts[0];
      const scopet &ms = scopes.at(parts[1]);
      bool found = false;
      if(!ms.params.empty())
        for(const atomt &sd : getvar(ms.qual, ms.params[0]))
        {
          if(kind_of(sd) != "inst")
          {
            out.insert(ANY);
            continue;
          }
          const std::string q = lookup_method(payload(sd), a, cn);
          if(!q.empty())
          {
            out.insert("bmeth:" + q + "|" + payload(sd));
            found = true;
          }
          else
            out.insert(ANY);
        }
      if(!found)
        out.insert(ANY);
    }
    else if(is_heap_kind(k) || is_scalar(d))
    {
      const auto da = builtin_data_attrs().find({k, a});
      if(da != builtin_data_attrs().end())
      {
        out.insert(da->second.begin(), da->second.end());
        continue;
      }
      const auto bm = builtin_methods().find(k);
      if(bm != builtin_methods().end() && bm->second.count(a))
        out.insert("bimeth:" + k + "|" + a + "|" + d);
      else
        out.insert(ANY);
    }
    else
      out.insert(ANY);
  }
  return out;
}

vsett analysist::inst_attr(
  const std::string &cn,
  const std::string &a,
  ctxt &c,
  const jsont &node)
{
  vsett out;
  if(class_opaque(cn))
    out.insert(ANY);
  const std::string q = lookup_method(cn, a);
  if(!q.empty())
  {
    const scopet &s = scopes.at(q);
    if(s.mkind == "property")
    {
      const vsett selfv{"inst:" + cn};
      call_user(q, {}, {}, c, node, &selfv);
      const vsett &r = returns[q];
      out.insert(r.begin(), r.end());
    }
    else if(s.mkind == "static")
      out.insert("func:" + q);
    else if(s.mkind == "class")
      out.insert("cmeth:" + q + "|" + cn);
    else if(s.opaque)
      out.insert(ANY);
    else
      out.insert("bmeth:" + q + "|" + cn);
  }
  for(const auto &x : mro(cn))
  {
    auto it = classes.find(x);
    if(it == classes.end())
    {
      out.insert(ANY);
      break;
    }
    auto f = it->second.fields.find(a);
    if(f != it->second.fields.end())
      out.insert(f->second.begin(), f->second.end());
    auto at = it->second.attrs.find(a);
    if(at != it->second.attrs.end())
    {
      out.insert(at->second.begin(), at->second.end());
      for(const atomt &v : at->second)
        if(kind_of(v) == "inst" && defines(payload(v), "__get__"))
          out.insert(ANY);
    }
  }
  return out;
}

vsett analysist::subscript(
  const vsett &base,
  const jsont &key_node,
  const jsont &node)
{
  vsett out;
  const bool is_slice = is(key_node, "Slice");
  for(const atomt &d : base)
  {
    const std::string k = kind_of(d);
    if(d == ANY)
      out.insert(ANY);
    else if(d == STR)
      out.insert(STR);
    else if(d == BYTES)
      out.insert(is_slice ? BYTES : INT);
    else if(is_scalar(d))
    {
      // not subscriptable: TypeError, no value
    }
    else if(k == "list")
    {
      if(is_slice)
      {
        const std::string site = site_of(node, "slice");
        obj(site, "list");
        add_elems(heap.at(site), heap.at(payload(d)).elems);
        out.insert("list:" + site);
      }
      else
      {
        const vsett &e = heap.at(payload(d)).elems;
        out.insert(e.begin(), e.end());
      }
    }
    else if(k == "tuple")
    {
      if(is_slice)
      {
        const std::string site = site_of(node, "slice");
        obj(site, "tuple");
        add_elems(heap.at(site), heap.at(payload(d)).elems);
        out.insert("tuple:" + site);
        continue;
      }
      const objt &o = heap.at(payload(d));
      long i = 0;
      bool const_index = false;
      if(
        is(key_node, "Constant") && mem(key_node, "value").is_number() &&
        mem(key_node, "value").value.find_first_of(".eEIN") ==
          std::string::npos)
      {
        i = std::stol(mem(key_node, "value").value);
        const_index = true;
      }
      else if(
        is(key_node, "UnaryOp") && is(mem(key_node, "op"), "USub") &&
        is(mem(key_node, "operand"), "Constant") &&
        mem(mem(key_node, "operand"), "value").is_number())
      {
        i = -std::stol(mem(mem(key_node, "operand"), "value").value);
        const_index = true;
      }
      const long n = static_cast<long>(o.comps.size());
      if(o.has_comps && const_index && -n <= i && i < n)
      {
        const vsett &cs = o.comps[static_cast<std::size_t>(i < 0 ? n + i : i)];
        out.insert(cs.begin(), cs.end());
      }
      else
        out.insert(o.elems.begin(), o.elems.end());
    }
    else if(k == "dict")
    {
      const objt &o = heap.at(payload(d));
      bool ok;
      const std::string cs = const_str(key_node, ok);
      if(o.recok && ok && !o.escaped)
      {
        auto r = o.rec.find(cs);
        if(r != o.rec.end())
          out.insert(r->second.begin(), r->second.end());
      }
      else
        out.insert(o.vals.begin(), o.vals.end());
    }
    else if(k == "inst")
    {
      const std::string q = class_opaque(payload(d))
                              ? std::string{}
                              : lookup_method(payload(d), "__getitem__");
      if(!q.empty())
      {
        const vsett &r = returns[q];
        out.insert(r.begin(), r.end());
        escape_func(q);
      }
      else
        out.insert(ANY);
    }
    else
      out.insert(ANY);
  }
  return out;
}

vsett analysist::iter_elems(const vsett &v)
{
  vsett out;
  for(const atomt &d : v)
  {
    const std::string k = kind_of(d);
    if(d == ANY)
      out.insert(ANY);
    else if(d == STR)
      out.insert(STR);
    else if(d == BYTES)
      out.insert(INT);
    else if(is_scalar(d))
    {
      // not iterable: TypeError, no value
    }
    else if(k == "list" || k == "tuple" || k == "set" || k == "iter")
    {
      const vsett &e = heap.at(payload(d)).elems;
      out.insert(e.begin(), e.end());
    }
    else if(k == "dict")
    {
      const vsett &e = heap.at(payload(d)).keys;
      out.insert(e.begin(), e.end());
    }
    else if(k == "gen")
    {
      const vsett &e = yields[payload(d)];
      out.insert(e.begin(), e.end());
    }
    else if(k == "inst")
    {
      const std::string q = class_opaque(payload(d))
                              ? std::string{}
                              : lookup_method(payload(d), "__iter__");
      if(!q.empty())
      {
        for(const atomt &r : vsett{returns[q]})
        {
          if(kind_of(r) == "gen")
          {
            const vsett &e = yields[payload(r)];
            out.insert(e.begin(), e.end());
          }
          else
            out.insert(ANY);
        }
        escape_func(q);
      }
      else
        out.insert(ANY);
    }
    else
      out.insert(ANY);
  }
  return out;
}

// ---- calls -------------------------------------------------------------

/// The __init__ @dataclass generates: positional arguments bind the
/// fields in order (a base's first), keywords by name, the rest their
/// defaults (a call, field(default_factory=...), gives anything).
void analysist::dataclass_init(
  const std::string &cn,
  const std::vector<argt> &args,
  const std::map<std::string, vsett> &kw)
{
  classt &ci = classes.at(cn);
  std::vector<std::string> names;
  const auto m = mro(cn);
  for(auto it = m.rbegin(); it != m.rend(); ++it)
  {
    auto c = classes.find(*it);
    if(c == classes.end() || !c->second.dataclass)
      continue;
    for(const auto &f : c->second.dc_fields)
      if(std::find(names.begin(), names.end(), f.first) == names.end())
        names.push_back(f.first);
  }
  std::size_t pos = 0;
  for(const auto &a : args)
  {
    if(a.starred)
    {
      const vsett el = iter_elems(a.v);
      for(std::size_t j = pos; j < names.size(); ++j)
        join_into(ci.fields[names[j]], el);
      pos = names.size();
      continue;
    }
    if(pos < names.size())
      join_into(ci.fields[names[pos]], a.v);
    ++pos;
  }
  for(const auto &k : kw)
  {
    if(k.first == "**")
      for(const auto &n : names)
        join_into(ci.fields[n], {ANY});
    else
      join_into(ci.fields[k.first], k.second);
  }
  for(const auto &x : m)
  {
    auto c = classes.find(x);
    if(c == classes.end())
      continue;
    for(const auto &f : c->second.dc_fields)
      if(f.second != nullptr)
        join_into(
          ci.fields[f.first],
          is(*f.second, "Call") ? vsett{ANY} : exprs[f.second]);
  }
}

vsett analysist::all_args(
  const std::vector<argt> &args,
  const std::map<std::string, vsett> &kw)
{
  vsett out;
  for(const auto &a : args)
    out.insert(a.v.begin(), a.v.end());
  for(const auto &k : kw)
    out.insert(k.second.begin(), k.second.end());
  return out;
}

vsett analysist::dict_vals(const vsett &v)
{
  vsett out;
  for(const atomt &d : v)
  {
    if(kind_of(d) == "dict")
    {
      const vsett &e = heap.at(payload(d)).vals;
      out.insert(e.begin(), e.end());
    }
    else
      out.insert(ANY);
  }
  return out;
}

vsett analysist::new_seq(
  const jsont &node,
  const std::string &k,
  const vsett &el,
  const std::string &tag)
{
  const std::string site = site_of(node, k + tag);
  obj(site, k);
  add_elems(heap.at(site), el);
  return {k + ":" + site};
}

void analysist::dunder_escape(const vsett &v, const std::string &m)
{
  for(const atomt &d : v)
    if(kind_of(d) == "inst" && !class_opaque(payload(d)))
    {
      const std::string q = lookup_method(payload(d), m);
      if(!q.empty())
        escape_func(q);
    }
}

vsett analysist::ev_call(const jsont &e, ctxt &c)
{
  const vsett f = ev(mem(e, "func"), c);
  std::vector<argt> args;
  for(const jsont *a : items(mem(e, "args")))
  {
    if(is(*a, "Starred"))
      args.push_back(argt{true, ev(mem(*a, "value"), c)});
    else
      args.push_back(argt{false, ev(*a, c)});
  }
  std::map<std::string, vsett> kw;
  for(const jsont *k : items(mem(e, "keywords")))
  {
    const vsett v = ev(mem(*k, "value"), c);
    const std::string n =
      mem(*k, "arg").is_string() ? sval(mem(*k, "arg")) : std::string{"**"};
    kw[n].insert(v.begin(), v.end());
  }
  if(
    is(mem(e, "func"), "Name") && sval(mem(mem(e, "func"), "id")) == "super" &&
    args.empty())
  {
    scopet *s = c.scope;
    while(s != nullptr && s->kind != "func")
      s = s->parent;
    if(s != nullptr && !s->cls.empty())
      return {"super:" + s->cls + "|" + s->qual};
    return {ANY};
  }
  vsett out;
  for(const atomt &d : f)
  {
    const vsett r = call_desc(d, args, kw, c, e);
    out.insert(r.begin(), r.end());
  }
  return out;
}

vsett analysist::call_desc(
  const atomt &d,
  const std::vector<argt> &args,
  const std::map<std::string, vsett> &kw,
  ctxt &c,
  const jsont &node)
{
  const std::string k = kind_of(d);
  if(k == "func")
    return call_user(payload(d), args, kw, c, node, nullptr);
  if(k == "bmeth" || k == "cmeth")
  {
    const auto p = split_bar(payload(d));
    const vsett selfv{(k == "bmeth" ? "inst:" : "class:") + p[1]};
    return call_user(p[0], args, kw, c, node, &selfv);
  }
  if(k == "class")
  {
    const std::string cn = payload(d);
    vsett inst{"inst:" + cn};
    if(unknown_base(cn))
      inst.insert(ANY);
    const std::string q = lookup_method(cn, "__init__");
    if(class_opaque(cn))
    {
      escape(all_args(args, kw));
      if(!q.empty())
        escape_func(q);
      return inst;
    }
    const vsett selfv{"inst:" + cn};
    if(!q.empty())
      call_user(q, args, kw, c, node, &selfv);
    else if(classes.at(cn).dataclass)
      dataclass_init(cn, args, kw);
    else if(!args.empty() || !kw.empty())
      escape(all_args(args, kw));
    return inst;
  }
  if(k == "builtin")
    return call_builtin(payload(d), args, kw, c, node);
  if(k == "bimeth")
    return call_bimeth(d, args, kw, c, node);
  if(k == "inst")
  {
    const std::string q = class_opaque(payload(d))
                            ? std::string{}
                            : lookup_method(payload(d), "__call__");
    if(!q.empty())
    {
      const vsett selfv{d};
      return call_user(q, args, kw, c, node, &selfv);
    }
  }
  escape(all_args(args, kw));
  return {ANY};
}

vsett analysist::call_user(
  const std::string &q,
  const std::vector<argt> &args,
  const std::map<std::string, vsett> &kw,
  ctxt &c,
  const jsont &node,
  const vsett *selfv)
{
  (void)c;
  (void)node;
  auto si = scopes.find(q);
  if(si == scopes.end() || si->second.opaque || si->second.is_async)
  {
    vsett all = all_args(args, kw);
    if(selfv != nullptr)
      all.insert(selfv->begin(), selfv->end());
    escape(all);
    if(si != scopes.end())
      escape_func(q);
    return {ANY};
  }
  scopet &s = si->second;
  std::vector<std::string> params = s.params;
  if(selfv != nullptr && !params.empty())
  {
    join_into(getvar(q, params[0]), *selfv);
    params.erase(params.begin());
  }
  std::size_t i = 0;
  std::vector<vsett> rest;
  for(const auto &a : args)
  {
    if(a.starred)
    {
      const vsett el = iter_elems(a.v);
      for(std::size_t j = i; j < params.size(); ++j)
        join_into(getvar(q, params[j]), el);
      if(!s.vararg.empty())
        rest.push_back(el);
      i = params.size();
      continue;
    }
    if(i < params.size())
      join_into(getvar(q, params[i]), a.v);
    else
      rest.push_back(a.v);
    ++i;
  }
  if(!rest.empty() && !s.vararg.empty())
  {
    objt &o = obj("va:" + q, "tuple");
    for(const auto &r : rest)
      add_elems(o, r);
  }
  for(const auto &kv : kw)
  {
    if(kv.first == "**")
    {
      const vsett dv = dict_vals(kv.second);
      for(const auto &p : params)
        join_into(getvar(q, p), dv);
      for(const auto &p : s.kwonly)
        join_into(getvar(q, p), dv);
      if(!s.kwarg.empty())
        join_into(obj("kw:" + q, "dict").vals, dv);
      continue;
    }
    const bool named =
      std::find(params.begin(), params.end(), kv.first) != params.end() ||
      std::find(s.kwonly.begin(), s.kwonly.end(), kv.first) != s.kwonly.end();
    if(named)
      join_into(getvar(q, kv.first), kv.second);
    else if(!s.kwarg.empty())
    {
      objt &o = obj("kw:" + q, "dict");
      o.recok = false;
      join_into(o.vals, kv.second);
    }
  }
  if(s.is_gen)
    return {"gen:" + q};
  return returns[q];
}

vsett analysist::call_builtin(
  const std::string &name,
  const std::vector<argt> &args,
  const std::map<std::string, vsett> &kw,
  ctxt &c,
  const jsont &node)
{
  bool starred = false;
  std::vector<vsett> A;
  for(const auto &a : args)
  {
    A.push_back(a.starred ? iter_elems(a.v) : a.v);
    starred = starred || a.starred;
  }
  const vsett a0 = A.empty() ? vsett{} : A[0];
  auto has_kw = [&](const char *k) { return kw.count(k) != 0; };
  auto call_callable = [&](const vsett &f, const std::vector<vsett> &cargs)
  {
    std::vector<argt> as;
    for(const auto &x : cargs)
      as.push_back(argt{false, x});
    vsett out;
    for(const atomt &d : f)
    {
      const vsett r = call_desc(d, as, {}, c, node);
      out.insert(r.begin(), r.end());
    }
    return out;
  };
  const auto nd = nondet_builtins().find(name);
  if(nd != nondet_builtins().end())
    return nd->second;
  if(name == "len")
  {
    dunder_escape(a0, "__len__");
    return {INT};
  }
  if(name == "int")
  {
    dunder_escape(a0, "__int__");
    return {INT};
  }
  if(name == "float")
    return {FLOAT};
  if(name == "complex")
    return {COMPLEX};
  if(
    name == "str" || name == "repr" || name == "ascii" || name == "chr" ||
    name == "hex" || name == "bin" || name == "oct" || name == "format" ||
    name == "input")
  {
    for(const char *m : {"__str__", "__repr__", "__format__"})
      dunder_escape(a0, m);
    return {STR};
  }
  if(
    name == "bool" || name == "isinstance" || name == "issubclass" ||
    name == "callable" || name == "hasattr" || name == "any" || name == "all")
  {
    if(name == "bool")
      dunder_escape(a0, "__bool__");
    return {BOOL};
  }
  if(name == "ord" || name == "hash" || name == "id")
  {
    dunder_escape(a0, "__hash__");
    return {INT};
  }
  if(name == "abs")
  {
    vsett out;
    for(const atomt &d : a0)
      out.insert(
        d == INT || d == BOOL        ? INT
        : d == FLOAT || d == COMPLEX ? FLOAT
                                     : ANY);
    return out;
  }
  if(name == "round")
    return A.size() <= 1 && !has_kw("ndigits") ? vsett{INT} : vsett{INT, FLOAT};
  if(name == "divmod")
  {
    const std::string site = site_of(node, "divmod");
    objt &o = obj(site, "tuple");
    const bool ints = A.size() > 1 &&
                      std::all_of(
                        a0.begin(),
                        a0.end(),
                        [](const atomt &x) { return x == INT || x == BOOL; }) &&
                      std::all_of(
                        A[1].begin(),
                        A[1].end(),
                        [](const atomt &x) { return x == INT || x == BOOL; });
    const vsett r = ints ? vsett{INT} : vsett{INT, FLOAT, ANY};
    if(!o.has_comps)
    {
      o.has_comps = true;
      o.comps.assign(2, vsett{});
    }
    for(auto &cs : o.comps)
      join_into(cs, r);
    add_elems(o, r);
    return {"tuple:" + site};
  }
  if(name == "print")
    return {NONE};
  if(name == "range")
    return new_seq(node, "iter", {INT}, "range");
  if(
    name == "list" || name == "tuple" || name == "set" || name == "frozenset" ||
    name == "sorted" || name == "reversed")
  {
    const std::string k = name == "list" || name == "sorted" ? "list"
                          : name == "tuple"                  ? "tuple"
                          : name == "reversed"               ? "iter"
                                                             : "set";
    vsett el = A.empty() ? vsett{} : iter_elems(a0);
    if(starred)
      el = {ANY};
    if(name == "sorted" && has_kw("key"))
      call_callable(kw.at("key"), {el});
    return new_seq(node, k, el, "");
  }
  if(name == "enumerate")
  {
    const std::string site = site_of(node, "enum_t");
    objt &t = obj(site, "tuple");
    const vsett el = iter_elems(a0);
    if(!t.has_comps)
    {
      t.has_comps = true;
      t.comps.assign(2, vsett{});
    }
    join_into(t.comps[0], {INT});
    join_into(t.comps[1], el);
    vsett all = el;
    all.insert(INT);
    add_elems(t, all);
    return new_seq(node, "iter", {"tuple:" + site}, "");
  }
  if(name == "zip")
  {
    const std::string site = site_of(node, "zip_t");
    objt &t = obj(site, "tuple");
    if(starred)
    {
      add_elems(t, {ANY});
      if(t.has_comps)
        for(auto &cs : t.comps)
          join_into(cs, {ANY});
    }
    else
    {
      if(!t.has_comps)
      {
        t.has_comps = true;
        t.comps.assign(A.size(), vsett{});
      }
      for(std::size_t i = 0; i < A.size() && i < t.comps.size(); ++i)
      {
        const vsett el = iter_elems(A[i]);
        join_into(heap.at(site).comps[i], el);
        add_elems(heap.at(site), el);
      }
    }
    return new_seq(node, "iter", {"tuple:" + site}, "");
  }
  if(name == "min" || name == "max")
  {
    vsett el;
    if(A.size() == 1)
      el = iter_elems(a0);
    else
      for(const auto &x : A)
        el.insert(x.begin(), x.end());
    if(has_kw("default"))
      el.insert(kw.at("default").begin(), kw.at("default").end());
    if(has_kw("key"))
      call_callable(kw.at("key"), {el});
    return el;
  }
  if(name == "sum")
  {
    vsett el = iter_elems(a0);
    if(A.size() > 1)
      el.insert(A[1].begin(), A[1].end());
    else
      el.insert(INT);
    vsett out;
    for(const atomt &d : el)
      out.insert(d == INT || d == BOOL ? INT : d == FLOAT ? FLOAT : ANY);
    return out;
  }
  if(name == "map" && A.size() >= 2)
  {
    std::vector<vsett> cargs;
    for(std::size_t i = 1; i < A.size(); ++i)
      cargs.push_back(iter_elems(A[i]));
    return new_seq(node, "iter", call_callable(a0, cargs), "");
  }
  if(name == "filter" && A.size() == 2)
  {
    const vsett el = iter_elems(A[1]);
    vsett f = a0;
    f.erase(NONE);
    call_callable(f, {el});
    return new_seq(node, "iter", el, "");
  }
  if(name == "iter" && A.size() == 1)
    return new_seq(node, "iter", iter_elems(a0), "");
  if(name == "next")
  {
    vsett out = iter_elems(a0);
    if(A.size() > 1)
      out.insert(A[1].begin(), A[1].end());
    return out;
  }
  if(name == "dict")
  {
    const std::string site = site_of(node, "dict");
    obj(site, "dict");
    if(!A.empty())
    {
      heap.at(site).recok = false;
      for(const atomt &d : a0)
      {
        if(kind_of(d) == "dict")
        {
          const objt so = heap.at(payload(d));
          join_into(heap.at(site).keys, so.keys);
          join_into(heap.at(site).vals, so.vals);
        }
        else
          for(const atomt &p : iter_elems({d}))
          {
            join_into(heap.at(site).keys, item_at({p}, 0, 2, false));
            join_into(heap.at(site).vals, item_at({p}, 1, 2, false));
          }
      }
    }
    for(const auto &kv : kw)
    {
      objt &o = heap.at(site);
      join_into(o.keys, {STR});
      if(kv.first == "**")
      {
        o.recok = false;
        join_into(o.vals, dict_vals(kv.second));
      }
      else
      {
        join_into(o.vals, kv.second);
        join_into(o.rec[kv.first], kv.second);
      }
    }
    return {"dict:" + site};
  }
  if(name == "bytes")
    return {BYTES};
  if(name == "pow")
  {
    auto intlike = [](const vsett &x)
    {
      return std::all_of(
        x.begin(),
        x.end(),
        [](const atomt &a) { return a == INT || a == BOOL; });
    };
    if(A.size() == 3 && intlike(A[0]) && intlike(A[1]))
      return {INT};
    return binop("Pow", a0, A.size() > 1 ? A[1] : vsett{}, node);
  }
  // getattr, setattr, type, open, exceptions, ...: anything
  escape(all_args(args, kw));
  return {ANY};
}

vsett analysist::call_bimeth(
  const atomt &d,
  const std::vector<argt> &args,
  const std::map<std::string, vsett> &kw,
  ctxt &c,
  const jsont &node)
{
  const std::string p = payload(d);
  const auto b1 = p.find('|');
  const auto b2 = p.find('|', b1 + 1);
  const std::string k = p.substr(0, b1);
  const std::string m = p.substr(b1 + 1, b2 - b1 - 1);
  const atomt base = p.substr(b2 + 1);
  std::vector<vsett> A;
  for(const auto &a : args)
    A.push_back(a.starred ? iter_elems(a.v) : a.v);
  const vsett a0 = A.empty() ? vsett{} : A[0];
  auto in = [&](std::initializer_list<const char *> l)
  {
    for(const char *x : l)
      if(m == x)
        return true;
    return false;
  };
  if(k == "str")
  {
    if(in({"lower",      "upper",        "strip",        "lstrip",
           "rstrip",     "replace",      "format",       "join",
           "capitalize", "title",        "swapcase",     "center",
           "ljust",      "rjust",        "zfill",        "casefold",
           "expandtabs", "removeprefix", "removesuffix", "translate",
           "format_map"}))
      return {STR};
    if(in({"find", "rfind", "index", "rindex", "count"}))
      return {INT};
    if(in(
         {"startswith",
          "endswith",
          "isdigit",
          "isalpha",
          "isalnum",
          "isspace",
          "islower",
          "isupper",
          "isnumeric",
          "isdecimal",
          "isidentifier",
          "istitle",
          "isprintable",
          "isascii"}))
      return {BOOL};
    if(in({"split", "rsplit", "splitlines"}))
      return new_seq(node, "list", {STR}, "");
    if(in({"partition", "rpartition"}))
    {
      const std::string site = site_of(node, "part");
      objt &o = obj(site, "tuple");
      if(!o.has_comps)
      {
        o.has_comps = true;
        o.comps.assign(3, vsett{});
      }
      for(auto &cs : o.comps)
        join_into(cs, {STR});
      add_elems(o, {STR});
      return {"tuple:" + site};
    }
    if(m == "encode")
      return {BYTES};
    return {ANY};
  }
  if(k == "bytes")
  {
    if(m == "decode" || m == "hex")
      return {STR};
    if(in({"find", "count", "index", "rfind"}))
      return {INT};
    return {ANY};
  }
  if(k == "int" || k == "bool")
  {
    if(in({"bit_length", "bit_count", "conjugate"}))
      return {INT};
    if(m == "to_bytes")
      return {BYTES};
    return {ANY};
  }
  if(k == "float")
    return m == "is_integer" ? vsett{BOOL} : vsett{ANY};
  if(k == "list")
  {
    objt &o = heap.at(payload(base));
    if(m == "append")
    {
      add_elems(o, a0);
      return {NONE};
    }
    if(m == "insert")
    {
      add_elems(o, A.size() > 1 ? A[1] : vsett{});
      return {NONE};
    }
    if(m == "extend")
    {
      add_elems(heap.at(payload(base)), iter_elems(a0));
      return {NONE};
    }
    if(m == "pop")
      return o.elems;
    if(m == "index" || m == "count")
      return {INT};
    if(m == "remove" || m == "clear" || m == "reverse")
      return {NONE};
    if(m == "sort")
    {
      if(kw.count("key"))
        for(const atomt &f : kw.at("key"))
          call_desc(
            f, {argt{false, heap.at(payload(base)).elems}}, {}, c, node);
      return {NONE};
    }
    if(m == "copy")
      return new_seq(node, "list", vsett{o.elems}, "");
    escape({base});
    return {ANY};
  }
  if(k == "tuple")
    return (m == "index" || m == "count") ? vsett{INT} : vsett{ANY};
  if(k == "set")
  {
    objt &o = heap.at(payload(base));
    if(m == "add")
    {
      add_elems(o, a0);
      return {NONE};
    }
    if(m == "update")
    {
      for(const auto &a : A)
        add_elems(heap.at(payload(base)), iter_elems(a));
      return {NONE};
    }
    if(m == "remove" || m == "discard" || m == "clear")
      return {NONE};
    if(m == "pop")
      return o.elems;
    if(m == "issubset" || m == "issuperset" || m == "isdisjoint")
      return {BOOL};
    if(in(
         {"union",
          "intersection",
          "difference",
          "symmetric_difference",
          "copy"}))
    {
      vsett el = o.elems;
      if(m == "union" || m == "symmetric_difference")
        for(const auto &a : A)
        {
          const vsett e2 = iter_elems(a);
          el.insert(e2.begin(), e2.end());
        }
      return new_seq(node, "set", el, "");
    }
    escape({base});
    return {ANY};
  }
  if(k == "dict")
  {
    const auto argnodes = items(mem(node, "args"));
    bool ok = false;
    std::string cs;
    if(!argnodes.empty())
      cs = const_str(*argnodes[0], ok);
    objt *o = &heap.at(payload(base));
    if(m == "get")
    {
      vsett r;
      if(o->recok && ok && !o->escaped)
      {
        auto it = o->rec.find(cs);
        if(it != o->rec.end())
          r = it->second;
      }
      else
        r = o->vals;
      if(A.size() > 1)
        r.insert(A[1].begin(), A[1].end());
      else
        r.insert(NONE);
      return r;
    }
    if(m == "setdefault")
    {
      const vsett v = A.size() > 1 ? A[1] : vsett{NONE};
      join_into(o->keys, a0);
      join_into(o->vals, v);
      if(ok && o->recok)
        join_into(o->rec[cs], v);
      else if(o->recok)
      {
        o->recok = false;
        changed = true;
      }
      if(o->recok && ok)
        return o->rec[cs];
      return o->vals;
    }
    if(m == "pop")
    {
      vsett r;
      if(o->recok && ok)
      {
        auto it = o->rec.find(cs);
        if(it != o->rec.end())
          r = it->second;
      }
      else
        r = o->vals;
      if(A.size() > 1)
        r.insert(A[1].begin(), A[1].end());
      return r;
    }
    if(m == "popitem" || m == "items")
    {
      const std::string site = site_of(node, "item");
      objt &t = obj(site, "tuple");
      o = &heap.at(payload(base));
      if(!t.has_comps)
      {
        t.has_comps = true;
        t.comps.assign(2, vsett{});
      }
      join_into(t.comps[0], o->keys);
      join_into(t.comps[1], o->vals);
      vsett all = o->keys;
      all.insert(o->vals.begin(), o->vals.end());
      add_elems(t, all);
      if(m == "popitem")
        return {"tuple:" + site};
      return new_seq(node, "iter", {"tuple:" + site}, "");
    }
    if(m == "keys")
      return new_seq(node, "iter", vsett{o->keys}, "keys");
    if(m == "values")
      return new_seq(node, "iter", vsett{o->vals}, "values");
    if(m == "update")
    {
      if(o->recok)
      {
        o->recok = false;
        changed = true;
      }
      for(const auto &a : A)
        for(const atomt &dd : a)
        {
          if(kind_of(dd) == "dict")
          {
            const objt so = heap.at(payload(dd));
            join_into(heap.at(payload(base)).keys, so.keys);
            join_into(heap.at(payload(base)).vals, so.vals);
          }
          else
          {
            join_into(heap.at(payload(base)).keys, {ANY});
            join_into(heap.at(payload(base)).vals, {ANY});
          }
        }
      for(const auto &kv : kw)
      {
        join_into(heap.at(payload(base)).keys, {STR});
        join_into(
          heap.at(payload(base)).vals,
          kv.first != "**" ? kv.second : vsett{ANY});
      }
      return {NONE};
    }
    if(m == "copy")
    {
      const std::string site = site_of(node, "copy");
      obj(site, "dict");
      const objt so = heap.at(payload(base));
      objt &n = heap.at(site);
      join_into(n.keys, so.keys);
      join_into(n.vals, so.vals);
      if(so.recok)
        for(const auto &kv : so.rec)
          join_into(n.rec[kv.first], kv.second);
      else
        n.recok = false;
      return {"dict:" + site};
    }
    if(m == "clear")
      return {NONE};
    escape({base});
    return {ANY};
  }
  if(k == "iter")
    escape({base});
  return {ANY};
}

/// Whether the variable \p v is an annotated parameter of its function.
bool annotated_param(
  const analysist &an,
  const std::pair<std::string, std::string> &v)
{
  const auto sc = an.scopes.find(v.first);
  if(
    sc == an.scopes.end() || sc->second.node == nullptr ||
    sc->second.kind != "func")
    return false;
  const jsont &args = mem(*sc->second.node, "args");
  for(const char *g : {"posonlyargs", "args", "kwonlyargs"})
    for(const jsont *a : items(mem(args, g)))
      if(sval(mem(*a, "arg")) == v.second && !mem(*a, "annotation").is_null())
        return true;
  for(const char *g : {"vararg", "kwarg"})
    if(mem(args, g).is_object() && sval(mem(mem(args, g), "arg")) == v.second)
      return true;
  return false;
}

/// A dict display whose keys are constant strs and whose every use is a
/// constant-key read of one of its keys, a binding to a name, or an
/// argument to a user function (whose parameter is used the same way):
/// its shape, a kind per key (int, float, bool, str, or list[K] of one
/// scalar element kind K). Others (any other use, an escape, a store, a
/// value of several kinds) are not records.
std::map<std::string, std::vector<std::pair<std::string, std::string>>>
record_shapes(analysist &an)
{
  std::map<std::string, std::vector<std::pair<std::string, std::string>>>
    shapes;
  std::set<std::string> bad;
  auto scalar_kind = [](const vsett &v) -> std::string
  {
    if(v.size() != 1)
      return {};
    const atomt &d = *v.begin();
    return (d == INT || d == FLOAT || d == BOOL || d == STR) ? d
                                                             : std::string{};
  };
  for(const auto &kv : an.display_of_site)
  {
    const objt &o = an.heap.at(kv.first);
    if(!o.recok || o.escaped || o.rec.empty())
    {
      bad.insert(kv.first);
      continue;
    }
    // the display's values: a list value is a name's (the record refers
    // to the list that name is bound to, held by pointer)
    std::map<std::string, const jsont *> value_of_key;
    {
      const auto ks = items(mem(*kv.second, "keys"));
      const auto vs = items(mem(*kv.second, "values"));
      for(std::size_t i = 0; i < ks.size() && i < vs.size(); ++i)
      {
        bool cs_ok = false;
        const std::string k =
          ks[i] == nullptr ? std::string{} : const_str(*ks[i], cs_ok);
        if(!cs_ok || value_of_key.count(k))
        {
          value_of_key.clear();
          break;
        }
        value_of_key[k] = vs[i];
      }
    }
    if(value_of_key.size() != o.rec.size())
    {
      bad.insert(kv.first);
      continue;
    }
    std::vector<std::pair<std::string, std::string>> shape;
    for(const auto &r : o.rec)
    {
      std::string k = scalar_kind(r.second);
      if(
        k.empty() && r.second.size() == 1 &&
        kind_of(*r.second.begin()) == "list")
      {
        const objt &l = an.heap.at(payload(*r.second.begin()));
        const std::string e = scalar_kind(l.elems);
        const auto vk = value_of_key.find(r.first);
        if(
          !e.empty() && !l.escaped && vk != value_of_key.end() &&
          is(*vk->second, "Name"))
          k = "list[" + e + "]";
      }
      if(k.empty())
      {
        bad.insert(kv.first);
        break;
      }
      shape.emplace_back(r.first, k);
    }
    if(!bad.count(kv.first))
      shapes[kv.first] = shape;
  }
  // the uses: every node holding a record site, by its parent
  std::function<void(const jsont &, const jsont *, const std::string &)> walk =
    [&](const jsont &n, const jsont *parent, const std::string &field)
  {
    if(n.is_array())
    {
      for(const auto &e : to_json_array(n))
        walk(e, parent, field);
      return;
    }
    if(!n.is_object())
      return;
    // the values the node holds: its own record when it is a display
    vsett held;
    const auto it = an.exprs.find(&n);
    if(it != an.exprs.end())
      held = it->second;
    if(type_of(n) == "Dict")
      for(const auto &kv : an.display_of_site)
        if(kv.second == &n)
          held.insert("dict:" + kv.first);
    if(!held.empty())
    {
      for(const atomt &d : held)
      {
        if(kind_of(d) != "dict" || !shapes.count(payload(d)))
          continue;
        const std::string site = payload(d);
        bool ok = held.size() == 1;
        const std::string pt = parent != nullptr ? type_of(*parent) : "";
        if(ok && pt == "Subscript" && field == "value")
        {
          bool cs_ok;
          const std::string key = const_str(mem(*parent, "slice"), cs_ok);
          bool known = false;
          for(const auto &f : shapes[site])
            known = known || f.first == key;
          ok = cs_ok && known && is(mem(*parent, "ctx"), "Load");
        }
        else if(ok && pt == "Assign" && field == "value")
        {
          for(const jsont *t : items(mem(*parent, "targets")))
            ok = ok && is(*t, "Name");
        }
        else if(ok && pt == "Call" && field == "args")
        {
          // len(d): the number of its keys
          const jsont &fn = mem(*parent, "func");
          const bool is_len = is(fn, "Name") && sval(mem(fn, "id")) == "len" &&
                              items(mem(*parent, "args")).size() == 1 &&
                              items(mem(*parent, "keywords")).empty();
          // the argument's position, a positional parameter of each callee
          std::size_t idx = 0;
          bool starred = false;
          for(const jsont *a : items(mem(*parent, "args")))
          {
            if(a == &n)
              break;
            starred = starred || is(*a, "Starred");
            ++idx;
          }
          const auto f = an.exprs.find(&fn);
          ok = f != an.exprs.end() && !f->second.empty() && !starred;
          if(ok)
            for(const atomt &fd : f->second)
            {
              if(is_len && kind_of(fd) == "builtin")
                continue;
              const auto sc = an.scopes.find(payload(fd));
              ok = ok && kind_of(fd) == "func" && sc != an.scopes.end() &&
                   idx < sc->second.params.size();
            }
        }
        else if(!(ok && pt == "Expr"))
          ok = false;
        if(!ok)
          bad.insert(site);
      }
    }
    for(const auto &kv : to_json_object(n))
      walk(kv.second, &n, kv.first);
  };
  for(const auto &m : an.modules)
    walk(*m.second, nullptr, "");
  // a parameter of a function that escapes, or that holds several
  // values, makes its records not records
  for(const auto &v : an.vars)
  {
    bool has_rec = false;
    for(const atomt &d : v.second)
      has_rec = has_rec || (kind_of(d) == "dict" && shapes.count(payload(d)));
    if(!has_rec)
      continue;
    const auto sc = an.scopes.find(v.first.first);
    const bool escaped_fn =
      sc != an.scopes.end() && an.fescaped.count(sc->first) != 0;
    if(v.second.size() != 1 || escaped_fn || annotated_param(an, v.first))
      for(const atomt &d : v.second)
        if(kind_of(d) == "dict")
          bad.insert(payload(d));
  }
  for(const auto &b : bad)
    shapes.erase(b);
  return shapes;
}

std::string annotation_kind(const atomt &d)
{
  if(is_scalar(d))
    return d;
  const std::string k = kind_of(d);
  if(
    is_heap_kind(k) || k == "gen" || k == "inst" || k == "class" ||
    k == "module")
    return k;
  return "callable";
}

/// The record shapes of the program (record_shapes), while annotating.
std::map<std::string, std::vector<std::pair<std::string, std::string>>>
  *current_shapes = nullptr;

/// A node holding the record of site \p d: "_rec", its shape (pairs of
/// key and kind, the keys sorted).
void attach_record(jsont &node, const atomt &d)
{
  if(current_shapes == nullptr || kind_of(d) != "dict")
    return;
  const auto s = current_shapes->find(payload(d));
  if(s == current_shapes->end())
    return;
  json_arrayt rec;
  for(const auto &f : s->second)
  {
    json_arrayt pair;
    pair.push_back(json_stringt{f.first});
    pair.push_back(json_stringt{f.second});
    rec.push_back(std::move(pair));
  }
  to_json_object(node)["_rec"] = std::move(rec);
}

/// The record displays (record_shapes): "_rec" on the Dict node.
void annotate_record_displays(analysist &an)
{
  for(const auto &kv : an.display_of_site)
    attach_record(const_cast<jsont &>(*kv.second), "dict:" + kv.first);
}

std::size_t annotate(analysist &an, jsont &node)
{
  std::size_t n = 0;
  if(node.is_array())
  {
    for(auto &e : to_json_array(node))
      n += annotate(an, e);
    return n;
  }
  if(!node.is_object())
    return 0;
  for(auto &kv : to_json_object(node))
    n += annotate(an, kv.second);
  const std::string t = type_of(node);
  // a function's parameters: the kinds of value they hold (every value
  // the function body binds them to included, the analysis being
  // flow-insensitive)
  if(t == "FunctionDef" || t == "AsyncFunctionDef")
  {
    const auto sc = an.scope_of_node.find(&node);
    if(sc == an.scope_of_node.end())
      return n;
    auto &args = to_json_object(node)["args"];
    if(!args.is_object())
      return n;
    for(const char *g : {"posonlyargs", "args", "kwonlyargs"})
    {
      auto &lst = to_json_object(args)[g];
      if(!lst.is_array())
        continue;
      for(auto &a : to_json_array(lst))
      {
        if(!a.is_object())
          continue;
        const auto v = an.vars.find({sc->second->qual, sval(mem(a, "arg"))});
        if(v == an.vars.end() || v->second.empty() || v->second.count(ANY))
          continue;
        if(v->second.size() == 1)
          attach_record(a, *v->second.begin());
        std::set<std::string> kinds;
        for(const atomt &d : v->second)
          kinds.insert(annotation_kind(d));
        json_arrayt ty;
        for(const auto &k : kinds)
          ty.push_back(json_stringt{k});
        to_json_object(a)["_ty"] = std::move(ty);
        ++n;
      }
    }
    return n;
  }
  if(t != "Name" && t != "Attribute" && t != "Subscript" && t != "Call")
    return n;
  auto it = an.exprs.find(&node);
  if(it != an.exprs.end() && it->second.size() == 1)
    attach_record(node, *it->second.begin());
  if(it == an.exprs.end() || it->second.empty() || it->second.count(ANY))
    return n;
  std::set<std::string> kinds;
  for(const atomt &d : it->second)
    kinds.insert(annotation_kind(d));
  json_arrayt ty;
  for(const auto &k : kinds)
    ty.push_back(json_stringt{k});
  to_json_object(node)["_ty"] = std::move(ty);
  return n + 1;
}
} // namespace

std::size_t python_type_analysis(jsont &module_ast, bool main_module)
{
  if(!module_ast.is_object())
    return 0;
  // a module other than the main one, alone: named so its exports escape
  analysist an{{{main_module ? "" : "<imported>", &module_ast}}, main_module};
  an.run();
  if(an.failed)
    return 0;
  auto shapes = record_shapes(an);
  current_shapes = &shapes;
  annotate_record_displays(an);
  const std::size_t n = annotate(an, module_ast);
  current_shapes = nullptr;
  return n;
}

std::size_t python_type_analysis_program(
  jsont &main_ast,
  const std::vector<std::pair<std::string, jsont *>> &modules)
{
  if(!main_ast.is_object())
    return 0;
  std::vector<std::pair<std::string, const jsont *>> all{{"", &main_ast}};
  for(const auto &m : modules)
    if(m.second != nullptr && m.second->is_object())
      all.emplace_back(m.first, m.second);
  analysist an{all, true};
  an.run();
  if(an.failed)
    return 0;
  auto shapes = record_shapes(an);
  current_shapes = &shapes;
  annotate_record_displays(an);
  std::size_t n = annotate(an, main_ast);
  for(const auto &m : modules)
    if(m.second != nullptr)
      n += annotate(an, *m.second);
  current_shapes = nullptr;
  return n;
}
