/*******************************************************************\

Module: Python front end: attribute presence

Author: Kiro

\*******************************************************************/

/// \file
/// Python front end: whether an object has an attribute (PLR 3.3.2,
/// 6.3.1; library "Built-in Functions", hasattr and getattr), one query
/// for hasattr, getattr with a default, callable and the AttributeError of
/// an attribute read.

#include <util/arith_tools.h>
#include <util/c_types.h>
#include <util/pointer_expr.h>
#include <util/std_expr.h>

#include "python_converter.h"
#include "python_converter_helpers.h"
#include "python_types.h"
#include "python_value_type.h"

std::optional<bool> python_convertert::builtin_type_has_attribute(
  const std::string &kind,
  const std::string &attr) const
{
  // dir() of the built-in types of the parsing interpreter (the AST
  // payload's `_builtin_attrs`), else of CPython 3.12 for the kinds
  // builtin_has_attribute knows
  const jsont &all = json_member(parse_tree.ast_json, "_builtin_attrs");
  if(all.is_object())
  {
    const jsont &names = json_member(all, kind);
    if(names.is_array())
    {
      for(const auto &n : as_array(names))
        if(n.is_string() && n.value == attr)
          return true;
      return false;
    }
    return std::nullopt;
  }
  static const std::set<std::string> known = {
    "str", "set", "float", "complex", "list", "tuple", "dict", "bytes"};
  if(known.count(kind) > 0)
    return builtin_has_attribute(kind, attr);
  return std::nullopt;
}

namespace
{
const exprt &bool_true()
{
  static const exprt t = true_exprt{};
  return t;
}
const exprt &bool_false()
{
  static const exprt f = false_exprt{};
  return f;
}
exprt disjoin(exprt a, exprt b)
{
  if(a.is_false() || b.is_true())
    return b;
  if(b.is_false() || a.is_true())
    return a;
  return or_exprt{std::move(a), std::move(b)};
}
} // namespace

exprt python_convertert::presence_value(const attribute_presencet &p)
{
  if(p.present.is_true())
    return true_exprt{};
  if(p.absent.is_true())
    return false_exprt{};
  if(p.present.is_false() && p.absent.is_false())
    return evaluate_once(
      side_effect_expr_nondett{bool_typet{}, source_locationt{}});
  const exprt unknown =
    evaluate_once(side_effect_expr_nondett{bool_typet{}, source_locationt{}});
  return or_exprt{p.present, and_exprt{not_exprt{p.absent}, unknown}};
}

python_convertert::attribute_presencet
python_convertert::instance_attribute_presence(
  const std::string &cls,
  const std::string &attr,
  const exprt &instance,
  bool class_object)
{
  const attribute_presencet yes{bool_true(), bool_false()};
  const attribute_presencet no{bool_false(), bool_true()};
  const attribute_presencet unknown{bool_false(), bool_false()};
  // a lookup hook decides at run time
  if(
    class_mro_defines(cls, "__getattr__") ||
    class_mro_defines(cls, "__getattribute__"))
    return unknown;
  // every object has object's attributes; a class object also type's
  if(builtin_type_has_attribute("object", attr).value_or(false))
    return yes;
  if(class_object && builtin_type_has_attribute("type", attr).value_or(false))
    return yes;
  std::vector<std::string> mro{cls};
  {
    auto mi = class_mro.find(cls);
    if(mi != class_mro.end() && !mi->second.empty())
      mro = mi->second;
  }
  bool maybe = false;
  bool fully_slotted = true;
  for(const auto &c : mro)
  {
    if(c == "object")
      continue;
    if(class_slots.count(c) == 0)
      fully_slotted = false;
    // a built-in base (class C(dict), an exception)
    if(class_types.count(c) == 0 || builtin_exception_classes.count(c) > 0)
    {
      if(builtin_type_has_attribute(c, attr).value_or(false))
        return yes;
      if(
        builtin_exception_classes.count(c) > 0 &&
        (builtin_type_has_attribute("BaseException", attr).value_or(false) ||
         builtin_type_has_attribute("exc:" + c, attr).value_or(false)))
        return yes;
      if(builtin_exception_classes.count(c) > 0)
        continue;
      if(!builtin_type_has_attribute(c, "__class__").has_value())
        maybe = true; // a base the model does not know
      continue;
    }
    // the class body's names (methods, class attributes, nested classes),
    // and its slots (attributes of the class itself)
    const auto bn = class_body_names.find(c);
    if(bn != class_body_names.end())
    {
      const auto n = bn->second.find(attr);
      if(n != bn->second.end())
      {
        if(n->second && deleted_attr_targets.count(attr) == 0)
          return yes;
        maybe = true;
      }
    }
    if(class_mro_defines(c, attr))
    {
      if(deleted_attr_targets.count(attr) == 0)
        return yes;
      maybe = true;
    }
    const auto cl = class_level_attrs.find(c);
    if(cl != class_level_attrs.end() && cl->second.count(attr) > 0)
      maybe = true; // (a bare annotation is recorded there too)
    const auto sl = class_slots.find(c);
    if(sl != class_slots.end() && sl->second.count(attr) > 0)
    {
      if(class_object)
        return yes;
      maybe = true; // a slot is an attribute once assigned
    }
  }
  // an instance's __dict__ and __weakref__ (none for a fully slotted class)
  if(!class_object)
  {
    const char *kind = fully_slotted ? "slots_instance" : "instance";
    if(builtin_type_has_attribute(kind, attr).value_or(false))
      return yes;
  }
  // the instance's own attributes
  const auto ct = class_types.find(cls);
  if(!class_object && ct != class_types.end() && ct->second.has_component(attr))
  {
    const std::string present = "__present_" + attr;
    if(ct->second.has_component(present) && instance.is_not_nil())
    {
      const exprt flag = typecast_exprt{
        member_exprt{instance, present, c_bool_typet{8}}, bool_typet{}};
      return {flag, not_exprt{flag}};
    }
    const auto ca = class_ctor_assigned.find(cls);
    if(
      ca != class_ctor_assigned.end() && ca->second.count(attr) > 0 &&
      deleted_attr_targets.count(attr) == 0 &&
      !class_mro_defines(cls, "__new__"))
      return yes;
    maybe = true;
  }
  if(maybe)
    return unknown;
  // nothing defines it: absent when the class's attributes are closed
  // (no dynamic injection, no decorator or metaclass, known bases) and no
  // `X.attr = v` store anywhere could add it
  if(
    class_attr_set_closed(cls) && classes_with_known_bases.count(cls) > 0 &&
    assigned_attr_names.count(attr) == 0)
  {
    for(const auto &c : mro)
      if(
        c != "object" && class_types.count(c) > 0 &&
        classes_with_known_bases.count(c) == 0)
        return unknown;
    return no;
  }
  return unknown;
}

python_convertert::attribute_presencet python_convertert::attribute_presence(
  const exprt &obj,
  const std::string &attr,
  bool by_class)
{
  const attribute_presencet unknown{bool_false(), bool_false()};
  auto of_kind = [&](const std::string &kind) -> attribute_presencet
  {
    const auto b = builtin_type_has_attribute(kind, attr);
    if(!b.has_value())
      return unknown;
    return *b ? attribute_presencet{bool_true(), bool_false()}
              : attribute_presencet{bool_false(), bool_true()};
  };
  // a value whose representation may stand for an object the model does
  // not know (an int, the result of an unmodelled call): only object's
  // attributes are certain
  auto opaque = [&]() -> attribute_presencet
  {
    if(builtin_type_has_attribute("object", attr).value_or(false))
      return {bool_true(), bool_false()};
    return unknown;
  };
  // bytes and bytearray share the representation of a list of bytes; a
  // list in a runtime-typed value may also be bytes
  auto both = [&](const std::vector<std::string> &kinds) -> attribute_presencet
  {
    std::optional<bool> all;
    for(const auto &k : kinds)
    {
      const auto b = builtin_type_has_attribute(k, attr);
      if(!b.has_value() || (all.has_value() && *all != *b))
        return unknown;
      all = b;
    }
    return *all ? attribute_presencet{bool_true(), bool_false()}
                : attribute_presencet{bool_false(), bool_true()};
  };

  if(is_python_none(obj, symbol_table))
    return of_kind("NoneType");

  if(is_python_value_type(obj.type()))
  {
    using T = python_type_tagt;
    const std::vector<std::pair<T, attribute_presencet>> kinds = {
      {T::NONE, of_kind("NoneType")},
      {T::BOOL, of_kind("bool")},
      {T::INT, opaque()},
      {T::FLOAT, of_kind("float")},
      {T::COMPLEX, of_kind("complex")},
      {T::STR, of_kind("str")},
      {T::LIST, both({"list", "bytes", "bytearray"})},
      {T::TUPLE, of_kind("tuple")},
      {T::DICT, of_kind("dict")},
      {T::SET, of_kind("set")},
      {T::CLOSURE, of_kind("function")}};
    attribute_presencet r{bool_false(), bool_false()};
    for(const auto &[tag, p] : kinds)
    {
      const exprt is = python_value_is(obj, tag);
      if(!p.present.is_false())
        r.present = disjoin(r.present, and_exprt{is, p.present});
      if(!p.absent.is_false())
        r.absent = disjoin(r.absent, and_exprt{is, p.absent});
    }
    // a class instance, or a class object (its class pointer is the class
    // object's symbol), by its __class_tag (offset 0 of every class struct)
    const exprt class_ptr = python_value_class_ptr(obj);
    const pointer_typet i32_ptr{signedbv_typet{32}, 64};
    const dereference_exprt class_tag{
      typecast_exprt{class_ptr, i32_ptr}, signedbv_typet{32}};
    for(const auto &[cname, tid] : class_tag_ids)
    {
      if(!by_class)
        break;
      const auto ct = class_types.find(cname);
      if(ct == class_types.end())
        continue;
      const exprt is_c = and_exprt{
        python_value_is(obj, T::CLASS),
        equal_exprt{class_tag, from_integer(tid, signedbv_typet{32})}};
      const dereference_exprt inst{
        typecast_exprt{class_ptr, pointer_typet{ct->second, 64}}};
      attribute_presencet pi =
        instance_attribute_presence(cname, attr, inst, false);
      const symbolt *cobj = symbol_table.lookup("python::" + cname);
      if(cobj != nullptr && cobj->type == ct->second)
      {
        const exprt is_cls_obj = equal_exprt{
          class_ptr,
          typecast_exprt{
            address_of_exprt{cobj->symbol_expr()}, class_ptr.type()}};
        const attribute_presencet pc =
          instance_attribute_presence(cname, attr, nil_exprt{}, true);
        pi.present = if_exprt{is_cls_obj, pc.present, pi.present};
        pi.absent = if_exprt{is_cls_obj, pc.absent, pi.absent};
      }
      if(!pi.present.is_false())
        r.present = disjoin(r.present, and_exprt{is_c, pi.present});
      if(!pi.absent.is_false())
        r.absent = disjoin(r.absent, and_exprt{is_c, pi.absent});
    }
    return r;
  }

  // a statically typed value
  typet t = obj.type();
  exprt inst = obj;
  if(t.id() == ID_pointer)
  {
    t = to_pointer_type(t).base_type();
    inst = dereference_exprt{obj};
  }
  if(t.id() == ID_struct_tag)
  {
    const symbolt *ts =
      symbol_table.lookup(to_struct_tag_type(t).get_identifier());
    if(ts != nullptr)
      t = ts->type;
  }
  if(t.id() == ID_struct)
  {
    const std::string tag = id2string(to_struct_type(t).get_tag());
    if(tag.rfind("python_class_", 0) == 0)
    {
      const std::string cls = tag.substr(13);
      const bool class_object =
        obj.id() == ID_symbol &&
        id2string(to_symbol_expr(obj).get_identifier()) == "python::" + cls;
      return instance_attribute_presence(
        cls, attr, class_object ? nil_exprt{} : inst, class_object);
    }
    if(tag == "python_complex")
      return of_kind("complex");
  }
  if(is_python_string_handle_type(obj.type()) || is_python_string_type(t))
    return of_kind("str");
  if(t.id() == ID_bool || t.id() == ID_c_bool)
    return of_kind("bool");
  if(t.id() == ID_floatbv)
    return of_kind("float");
  if(t.id() == ID_signedbv || t.id() == ID_integer || t.id() == ID_unsignedbv)
  {
    // an int the converter computed or folded is an int; an int-typed
    // value may also stand for an object the model does not know
    bool provable = obj.is_constant();
    if(!provable && obj.id() == ID_symbol)
      provable =
        float_constants.count(to_symbol_expr(obj).get_identifier()) > 0;
    return provable ? of_kind("int") : opaque();
  }
  if(t.id() == ID_code)
    return of_kind("function");
  if(is_python_list_type(obj.type()) || is_python_list_type(t))
  {
    const typet &et =
      to_array_type(to_struct_type(t).get_component("data").type())
        .element_type();
    if(et.id() == ID_unsignedbv && to_unsignedbv_type(et).get_width() == 8)
      return both({"bytes", "bytearray"});
    // a set of elements that are not small ints is held in a list
    const std::string kind = known_container_kind(obj);
    if(kind == "set")
      return of_kind("set");
    if(kind.empty() && may_be_list_backed_set(obj))
      return both({"list", "set"});
    return of_kind("list");
  }
  if(is_python_tuple_type(obj.type()))
    return of_kind("tuple");
  if(is_python_dict_type(obj.type()))
    return may_hold_set(obj) ? both({"dict", "set"}) : of_kind("dict");
  if(is_python_set_type(obj.type()))
    return of_kind("set");
  return unknown;
}

void python_convertert::collect_presence_tracked_attrs(const jsont &body)
{
  // the attributes a statement list stores on the name \p recv, and those
  // its top-level statements store before any return (certainly, once the
  // list runs to its end)
  auto stores_of = [&](
                     const jsont &stmts,
                     const std::string &recv,
                     std::set<std::string> &all,
                     std::set<std::string> *certain,
                     bool &calls_base)
  {
    std::function<void(const jsont &, std::set<std::string> &)> targets =
      [&](const jsont &t, std::set<std::string> &out)
    {
      if(
        is_node_type(t, "Attribute") &&
        is_node_type(json_member(t, "value"), "Name") &&
        json_string(json_member(json_member(t, "value"), "id")) == recv)
        out.insert(json_string(json_member(t, "attr")));
      else if(is_node_type(t, "Tuple") || is_node_type(t, "List"))
      {
        for(const auto &e : as_array(json_member(t, "elts")))
          targets(e, out);
      }
      else if(is_node_type(t, "Starred"))
        targets(json_member(t, "value"), out);
    };
    // every store anywhere in the method (nested blocks too, not nested
    // scopes), and a setattr with a constant name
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
        is_node_type(n, "ClassDef") || is_node_type(n, "Lambda"))
        return;
      if(is_node_type(n, "Attribute"))
      {
        const jsont &ctx = json_member(n, "ctx");
        if(ctx.is_object() && json_string(json_member(ctx, "_type")) == "Store")
          targets(n, all);
      }
      if(
        is_node_type(n, "Call") &&
        is_node_type(json_member(n, "func"), "Name") &&
        json_string(json_member(json_member(n, "func"), "id")) == "setattr")
      {
        const jsont &a = json_member(n, "args");
        if(a.is_array() && as_array(a).size() == 3)
        {
          auto it = as_array(a).begin();
          const jsont &o = *it;
          const jsont &nm = *++it;
          if(
            is_node_type(o, "Name") &&
            json_string(json_member(o, "id")) == recv &&
            is_node_type(nm, "Constant") &&
            json_member(nm, "value").is_string())
            all.insert(json_string(json_member(nm, "value")));
        }
      }
      for(const auto &kv : to_json_object(n))
        walk(kv.second);
    };
    walk(stmts);
    if(certain == nullptr || !stmts.is_array())
      return;
    std::function<bool(const jsont &)> has_return = [&](const jsont &n)
    {
      if(n.is_array())
      {
        for(const auto &e : as_array(n))
          if(has_return(e))
            return true;
        return false;
      }
      if(!n.is_object())
        return false;
      if(
        is_node_type(n, "FunctionDef") || is_node_type(n, "AsyncFunctionDef") ||
        is_node_type(n, "ClassDef") || is_node_type(n, "Lambda"))
        return false;
      if(is_node_type(n, "Return"))
        return true;
      for(const auto &kv : to_json_object(n))
        if(has_return(kv.second))
          return true;
      return false;
    };
    for(const auto &st : as_array(stmts))
    {
      if(is_node_type(st, "Assign"))
      {
        for(const auto &t : as_array(json_member(st, "targets")))
          targets(t, *certain);
      }
      else if(
        is_node_type(st, "AnnAssign") && !json_member(st, "value").is_null())
        targets(json_member(st, "target"), *certain);
      else if(is_node_type(st, "Expr"))
      {
        // super().__init__(...) or Base.__init__(self, ...)
        const jsont &c = json_member(st, "value");
        if(
          is_node_type(c, "Call") &&
          is_node_type(json_member(c, "func"), "Attribute") &&
          json_string(json_member(json_member(c, "func"), "attr")) ==
            "__init__")
          calls_base = true;
      }
      if(has_return(st))
        break;
    }
  };
  std::function<void(const jsont &)> classes = [&](const jsont &n)
  {
    if(n.is_array())
    {
      for(const auto &e : as_array(n))
        classes(e);
      return;
    }
    if(!n.is_object())
      return;
    if(is_node_type(n, "ClassDef"))
    {
      const std::string cname = json_string(json_member(n, "name"));
      class_store_summaryt sum;
      const jsont &bs = json_member(n, "bases");
      if(bs.is_array())
        for(const auto &b : as_array(bs))
          if(is_node_type(b, "Name"))
            sum.bases.push_back(json_string(json_member(b, "id")));
      bool dataclass = false;
      const jsont &dl = json_member(n, "decorator_list");
      if(dl.is_array())
        for(const auto &d : as_array(dl))
        {
          const jsont &f = is_node_type(d, "Call") ? json_member(d, "func") : d;
          const std::string dn =
            is_node_type(f, "Name")        ? json_string(json_member(f, "id"))
            : is_node_type(f, "Attribute") ? json_string(json_member(f, "attr"))
                                           : std::string{};
          dataclass = dataclass || dn == "dataclass";
        }
      for(const auto &item : as_array(json_member(n, "body")))
      {
        if(
          !is_node_type(item, "FunctionDef") &&
          !is_node_type(item, "AsyncFunctionDef"))
          continue;
        const std::string mname = json_string(json_member(item, "name"));
        const std::string recv = receiver_name_of_def(item);
        if(mname == "__new__")
          sum.defines_new = true;
        if(recv.empty())
          continue;
        const bool init = mname == "__init__";
        if(init)
          sum.own_init = true;
        stores_of(
          json_member(item, "body"),
          recv,
          sum.stored,
          init ? &sum.constructed : nullptr,
          sum.init_calls_base);
      }
      // a dataclass's generated __init__ assigns its annotated fields
      if(dataclass && !sum.own_init)
        for(const auto &item : as_array(json_member(n, "body")))
          if(
            is_node_type(item, "AnnAssign") &&
            is_node_type(json_member(item, "target"), "Name"))
            sum.constructed.insert(
              json_string(json_member(json_member(item, "target"), "id")));
      class_store_summaries[cname] = std::move(sum);
    }
    for(const auto &kv : to_json_object(n))
      classes(kv.second);
  };
  classes(body);
  // per class: its fields (own and inherited stores) minus the ones its
  // construction certainly assigns (own, and the bases' when its __init__
  // is inherited or runs the bases')
  std::function<std::pair<std::set<std::string>, std::set<std::string>>(
    const std::string &, int)>
    resolve = [&](const std::string &c, int depth)
    -> std::pair<std::set<std::string>, std::set<std::string>>
  {
    const auto it = class_store_summaries.find(c);
    if(it == class_store_summaries.end() || depth > 32)
      return {};
    const auto &sum = it->second;
    std::set<std::string> fields = sum.stored, constructed = sum.constructed;
    for(const auto &b : sum.bases)
    {
      const auto [bf, bc] = resolve(b, depth + 1);
      fields.insert(bf.begin(), bf.end());
      if(!sum.own_init || sum.init_calls_base)
        constructed.insert(bc.begin(), bc.end());
    }
    if(sum.defines_new)
      constructed.clear();
    return {fields, constructed};
  };
  for(const auto &entry : class_store_summaries)
  {
    const auto [fields, constructed] = resolve(entry.first, 0);
    for(const auto &f : fields)
      if(constructed.count(f) == 0)
        presence_tracked_attrs.insert(f);
  }
}

void python_convertert::attribute_stores_of(
  const jsont &stmt,
  const std::function<void(const jsont &, const std::string &)> &store) const
{
  std::function<void(const jsont &)> target = [&](const jsont &t)
  {
    if(is_node_type(t, "Attribute"))
      store(json_member(t, "value"), json_string(json_member(t, "attr")));
    else if(is_node_type(t, "Tuple") || is_node_type(t, "List"))
    {
      const jsont &elts = json_member(t, "elts");
      if(elts.is_array())
        for(const auto &e : as_array(elts))
          target(e);
    }
    else if(is_node_type(t, "Starred"))
      target(json_member(t, "value"));
  };
  if(is_node_type(stmt, "Assign"))
  {
    const jsont &targets = json_member(stmt, "targets");
    if(targets.is_array())
      for(const auto &t : as_array(targets))
        target(t);
  }
  else if(is_node_type(stmt, "AnnAssign") || is_node_type(stmt, "AugAssign"))
    target(json_member(stmt, "target"));
  else if(is_node_type(stmt, "For") || is_node_type(stmt, "AsyncFor"))
    target(json_member(stmt, "target"));
  else if(is_node_type(stmt, "With") || is_node_type(stmt, "AsyncWith"))
  {
    const jsont &items = json_member(stmt, "items");
    if(items.is_array())
      for(const auto &it : as_array(items))
        target(json_member(it, "optional_vars"));
  }
  // setattr(obj, "attr", v) anywhere in the statement's own expressions
  std::function<void(const jsont &)> calls = [&](const jsont &n)
  {
    if(n.is_array())
    {
      for(const auto &e : as_array(n))
        calls(e);
      return;
    }
    if(!n.is_object())
      return;
    if(
      is_node_type(n, "Lambda") || is_node_type(n, "FunctionDef") ||
      is_node_type(n, "AsyncFunctionDef") || is_node_type(n, "ClassDef"))
      return;
    const jsont &f = json_member(n, "func");
    const jsont &a = json_member(n, "args");
    if(
      is_node_type(n, "Call") && is_node_type(f, "Name") &&
      json_string(json_member(f, "id")) == "setattr" && a.is_array() &&
      as_array(a).size() == 3)
    {
      auto it = as_array(a).begin();
      const jsont &obj = *it;
      const jsont &name = *++it;
      if(
        is_node_type(name, "Constant") &&
        json_member(name, "value").is_string())
        store(obj, json_string(json_member(name, "value")));
    }
    for(const auto &kv : to_json_object(n))
      if(
        kv.first != "body" && kv.first != "orelse" && kv.first != "finalbody" &&
        kv.first != "handlers")
        calls(kv.second);
  };
  calls(stmt);
}
