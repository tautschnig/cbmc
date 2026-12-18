/*******************************************************************\

Module: Python front end: type objects

Author: Kiro <kiro-agent@users.noreply.github.com>

\*******************************************************************/

/// \file
/// Python front end: the identity of type objects (PLR 3.1, 3.2: every
/// object has a type, itself an object). `type(x)` is the exact class of
/// x, read at run time; a class name denotes its class. Both are a class
/// id (an int), so `type(x) is C`, `type(x) == int` and
/// `type(a) is type(b)` compare identities.

#include <util/arith_tools.h>
#include <util/c_types.h>
#include <util/pointer_expr.h>
#include <util/std_expr.h>

#include "python_converter.h"
#include "python_value_type.h"

#include <map>
#include <set>

std::optional<int> python_convertert::builtin_type_id(const std::string &name)
{
  // the numbering type() and the built-in type names as values share
  static const std::map<std::string, int> ids = {
    {"int", 1},
    {"float", 2},
    {"bool", 3},
    {"str", 4},
    {"list", 5},
    {"tuple", 6},
    {"dict", 7},
    {"set", 8},
    {"frozenset", 9},
    {"bytes", 10},
    {"bytearray", 11},
    {"object", 12},
    {"type", 13},
    {"Exception", 14},
    {"BaseException", 15},
    {"ValueError", 16},
    {"TypeError", 17},
    {"KeyError", 18},
    {"IndexError", 19},
    {"StopIteration", 20},
    {"AttributeError", 21},
    {"ArithmeticError", 22},
    {"ZeroDivisionError", 23},
    {"NotImplementedError", 24},
    {"RuntimeError", 25},
    {"OSError", 26},
    {"FileNotFoundError", 27},
    {"GeneratorExit", 28},
    {"LookupError", 29},
    {"ImportError", 30},
    {"NameError", 31},
    {"UnicodeError", 32},
    {"MemoryError", 33},
    {"IOError", 34},
    {"EOFError", 35},
    {"complex", type_id_complex}};
  const auto it = ids.find(name);
  if(it == ids.end())
    return {};
  return it->second;
}

exprt python_convertert::runtime_class_id(const exprt &x_in)
{
  const typet t = python_int_type();
  auto id = [&](int n) -> exprt { return from_integer(class_id_of(n), t); };
  auto user = [&](const exprt &tag) -> exprt
  {
    return plus_exprt{
      id(type_id_user_base), typecast_exprt::conditional_cast(tag, t)};
  };
  auto unknown = [&]() -> exprt
  { return side_effect_expr_nondett{t, source_locationt{}}; };
  exprt x = x_in;
  if(is_instance_pointer(x.type()))
    x = dereference_exprt{x};
  const typet &xt = x.type();
  if(is_python_value_type(xt))
  {
    const exprt v = evaluate_once(x);
    using T = python_type_tagt;
    // an instance: its class tag (offset 0 of every class struct)
    const pointer_typet i32_ptr{signedbv_typet{32}, 64};
    const exprt cls = user(dereference_exprt{
      typecast_exprt{python_value_class_ptr(v), i32_ptr}, signedbv_typet{32}});
    static const std::vector<std::pair<T, int>> by_tag = {
      {T::NONE, type_id_none},
      {T::INT, 1},
      {T::FLOAT, 2},
      {T::BOOL, 3},
      {T::STR, 4},
      {T::LIST, 5},
      {T::TUPLE, 6},
      {T::DICT, 7},
      {T::SET, 8},
      {T::COMPLEX, type_id_complex},
      {T::CLOSURE, type_id_function},
      {T::MODULE, type_id_module},
      {T::NOT_IMPLEMENTED, type_id_not_implemented}};
    exprt r = if_exprt{python_value_is(v, T::CLASS), cls, unknown()};
    for(const auto &[tag, n] : by_tag)
      r = if_exprt{python_value_is(v, tag), id(n), r};
    return r;
  }
  if(xt.id() == ID_signedbv || xt.id() == ID_integer)
    return id(1);
  if(xt.id() == ID_floatbv)
    return id(2);
  if(xt.id() == ID_bool)
    return id(3);
  if(xt.id() == ID_code)
    return id(type_id_function);
  if(is_python_string_type(xt))
  {
    // a typed str slot holds None as its {0, NULL} marker
    // (coerce_to_typed_slot)
    if(xt.id() == ID_struct || xt.id() == ID_struct_tag)
      return if_exprt{
        equal_exprt{
          member_exprt{x, "data", pointer_typet{unsignedbv_typet{8}, 64}},
          null_pointer_exprt{pointer_typet{unsignedbv_typet{8}, 64}}},
        id(type_id_none),
        id(4)};
    return id(4);
  }
  if(is_python_tuple_type(xt))
    return id(6);
  if(is_python_dict_type(xt))
    return id(7);
  // (a frozenset is held as a set: the representation item of the plan)
  if(is_python_set_type(xt))
    return id(8);
  if(is_python_list_type(xt))
  {
    const typet &st =
      xt.id() == ID_struct_tag
        ? symbol_table.lookup_ref(to_struct_tag_type(xt).get_identifier()).type
        : xt;
    if(st.id() == ID_struct && to_struct_type(st).has_component("data"))
    {
      const typet &et =
        to_array_type(to_struct_type(st).get_component("data").type())
          .element_type();
      // bytes and bytearray share one representation
      if(et.id() == ID_unsignedbv && to_unsignedbv_type(et).get_width() == 8)
        return if_exprt{
          side_effect_expr_nondett{bool_typet{}, source_locationt{}},
          id(10),
          id(11)};
    }
    return id(5);
  }
  typet st = xt;
  if(st.id() == ID_struct_tag)
  {
    const symbolt *s =
      symbol_table.lookup(to_struct_tag_type(st).get_identifier());
    if(s != nullptr)
      st = s->type;
  }
  if(st.id() == ID_struct)
  {
    const auto &s = to_struct_type(st);
    if(s.get_tag() == "python_complex")
      return id(type_id_complex);
    const std::string tag = id2string(s.get_tag());
    if(tag.rfind("python_class_", 0) == 0)
    {
      // the instance's own class, read at run time
      if(s.has_component("__class_tag"))
        return user(member_exprt{
          x, "__class_tag", s.get_component("__class_tag").type()});
      const auto ti = class_tag_ids.find(tag.substr(13));
      if(ti != class_tag_ids.end())
        return id(type_id_user_base + ti->second);
    }
  }
  return unknown();
}

std::optional<exprt>
python_convertert::type_object_id(const jsont &node, bool convert)
{
  // type(x) with the built-in type
  if(
    is_node_type(node, "Call") &&
    is_node_type(json_member(node, "func"), "Name") &&
    json_string(json_member(json_member(node, "func"), "id")) == "type" &&
    symbol_table.lookup(irep_idt{"python::type"}) == nullptr)
  {
    const jsont &args = json_member(node, "args");
    const jsont &kws = json_member(node, "keywords");
    if(
      args.is_array() && as_array(args).size() == 1 &&
      !is_node_type(*as_array(args).begin(), "Starred") &&
      (!kws.is_array() || as_array(kws).empty()))
    {
      if(!convert)
        return exprt{nil_exprt{}};
      const exprt x = convert_expression(*as_array(args).begin());
      // (a value the model does not represent: some class)
      if(x.is_nil())
        return exprt{
          side_effect_expr_nondett{python_int_type(), get_location(node)}};
      return runtime_class_id(x);
    }
    return {};
  }
  if(!is_node_type(node, "Name"))
    return {};
  const std::string name = json_string(json_member(node, "id"));
  // a class (its tag; the built-in exception classes have theirs)
  const auto ti = class_tag_ids.find(name);
  if(ti != class_tag_ids.end())
  {
    const symbolt *s = symbol_table.lookup(irep_idt{qualify_name(name)});
    if(s == nullptr || s->is_type || s->type.id() != ID_pointer)
      return convert ? exprt{from_integer(
                         class_id_of(type_id_user_base + ti->second),
                         python_int_type())}
                     : exprt{nil_exprt{}};
  }
  // a built-in type name not rebound
  if(const auto b = builtin_type_id(name))
    if(
      symbol_table.lookup(irep_idt{qualify_name(name)}) == nullptr &&
      symbol_table.lookup(irep_idt{"python::" + name}) == nullptr)
      return convert ? exprt{from_integer(class_id_of(*b), python_int_type())}
                     : exprt{nil_exprt{}};
  return {};
}

exprt python_convertert::type_object_name(
  const exprt &id,
  bool repr,
  const source_locationt &loc)
{
  // the built-in types (a function's type is `function` for the functions
  // the model holds: user functions and closures)
  std::vector<std::pair<mp_integer, std::string>> names;
  static const char *builtin[] = {
    "int",
    "float",
    "bool",
    "str",
    "list",
    "tuple",
    "dict",
    "set",
    "frozenset",
    "bytes",
    "bytearray",
    "object",
    "type",
    "complex"};
  for(const char *n : builtin)
    names.emplace_back(class_id_of(*builtin_type_id(n)), n);
  names.emplace_back(class_id_of(type_id_none), "NoneType");
  names.emplace_back(class_id_of(type_id_function), "function");
  names.emplace_back(class_id_of(type_id_module), "module");
  names.emplace_back(
    class_id_of(type_id_not_implemented), "NotImplementedType");
  // the classes: their own name; a class of the main module is
  // `__main__.C` in its repr, one of another module has an unknown repr
  std::vector<std::pair<mp_integer, std::string>> classes;
  std::set<int> seen;
  for(const auto &[name, tag] : class_tag_ids)
    if(seen.insert(tag).second)
    {
      const std::string bare = name.substr(name.rfind('.') + 1);
      const bool builtin_exc = builtin_exception_classes.count(name) > 0;
      if(!repr)
        classes.emplace_back(class_id_of(type_id_user_base + tag), bare);
      else if(builtin_exc)
        classes.emplace_back(
          class_id_of(type_id_user_base + tag), "<class '" + bare + "'>");
      else if(main_module_defs.count(name) > 0)
        classes.emplace_back(
          class_id_of(type_id_user_base + tag),
          "<class '__main__." + name + "'>");
    }
  const exprt v = evaluate_once(id);
  exprt r = bounded_nondet_string(loc);
  for(const auto &[n, text] : classes)
    r = if_exprt{
      equal_exprt{v, from_integer(n, v.type())},
      python_string_literal(text),
      r};
  for(const auto &[n, text] : names)
    r = if_exprt{
      equal_exprt{v, from_integer(n, v.type())},
      python_string_literal(repr ? "<class '" + text + "'>" : text),
      r};
  return r;
}
