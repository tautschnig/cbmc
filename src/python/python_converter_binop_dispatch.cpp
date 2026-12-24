/*******************************************************************\

Module: Python front end: binary operators of class instances

Author: Kiro

\*******************************************************************/

/// \file
/// Python front end: the binary operators of operands that may be class
/// instances (PLR 3.3.8, emulating numeric types): the special methods in
/// CPython's order, NotImplemented, TypeError.

#include <util/arith_tools.h>
#include <util/c_types.h>
#include <util/pointer_expr.h>
#include <util/pointer_offset_size.h>
#include <util/std_code.h>
#include <util/std_expr.h>

#include "python_converter.h"
#include "python_types.h"
#include "python_value_type.h"

#include <algorithm>
#include <functional>

std::optional<exprt> python_convertert::instance_binary_operation(
  const std::string &op,
  const exprt &left_in,
  const exprt &right_in,
  const jsont &expr)
{
  static const std::map<std::string, std::pair<std::string, std::string>>
    dunders = {
      {"Add", {"__add__", "__radd__"}},
      {"Sub", {"__sub__", "__rsub__"}},
      {"Mult", {"__mul__", "__rmul__"}},
      {"MatMult", {"__matmul__", "__rmatmul__"}},
      {"Div", {"__truediv__", "__rtruediv__"}},
      {"FloorDiv", {"__floordiv__", "__rfloordiv__"}},
      {"Mod", {"__mod__", "__rmod__"}},
      {"Pow", {"__pow__", "__rpow__"}},
      {"LShift", {"__lshift__", "__rlshift__"}},
      {"RShift", {"__rshift__", "__rrshift__"}},
      {"BitOr", {"__or__", "__ror__"}},
      {"BitXor", {"__xor__", "__rxor__"}},
      {"BitAnd", {"__and__", "__rand__"}}};
  const auto du = dunders.find(op);
  if(du == dunders.end() || binop_protocol_call == &expr)
    return std::nullopt;
  special_protocolt spec;
  spec.op_name = du->second.first;
  spec.rop_name = du->second.second;
  if(inplace_binops.count(&expr) != 0)
    spec.iop_name = "__i" + spec.op_name.substr(2);
  spec.str_mod_formats = op == "Mod";
  spec.index_rule = op == "Mult";
  return special_method_protocol(
    spec,
    left_in,
    right_in,
    expr,
    [&](const exprt &l, const exprt &r)
    {
      const jsont *saved = binop_protocol_call;
      binop_protocol_call = &expr;
      exprt v = convert_bin_op_values(op, l, r, expr);
      binop_protocol_call = saved;
      return v;
    });
}

std::optional<exprt> python_convertert::special_method_protocol(
  const special_protocolt &spec,
  const exprt &left_in,
  const exprt &right_in,
  const jsont &expr,
  const std::function<exprt(const exprt &, const exprt &)> &builtin)
{
  const std::string &op_name = spec.op_name, &rop_name = spec.rop_name;
  using T = python_type_tagt;
  const source_locationt loc = get_location(expr);

  // the class of a typed instance operand (a class struct or a pointer to
  // one)
  auto class_of = [&](const exprt &e) -> std::string
  {
    typet t = e.type();
    if(t.id() == ID_pointer)
      t = to_pointer_type(t).base_type();
    if(t.id() == ID_struct_tag)
    {
      const symbolt *s =
        symbol_table.lookup(to_struct_tag_type(t).get_identifier());
      if(s != nullptr)
        t = s->type;
    }
    if(t.id() != ID_struct)
      return {};
    const std::string tag = id2string(to_struct_type(t).get_tag());
    if(tag.rfind("python_class_", 0) != 0)
      return {};
    const std::string c = tag.substr(13);
    return class_types.count(c) > 0 ? c : std::string{};
  };
  const std::string lcls = class_of(left_in), rcls = class_of(right_in);
  const bool ltag = is_python_value_type(left_in.type());
  const bool rtag = is_python_value_type(right_in.type());
  if(lcls.empty() && rcls.empty() && !ltag && !rtag)
    return std::nullopt;
  // a tagged operand with a built-in typed one: an instance only when a
  // class has one of the two special methods (else the built-in path)
  auto mro_of = [&](const std::string &c)
  {
    const auto mi = class_mro.find(c);
    return mi != class_mro.end() && !mi->second.empty()
             ? mi->second
             : std::vector<std::string>{c};
  };
  auto owner = [&](const std::string &c, const std::string &m) -> std::string
  {
    for(const auto &x : mro_of(c))
    {
      if(class_types.count(x) == 0)
        continue;
      const symbolt *s =
        symbol_table.lookup(irep_idt{"python::" + x + "::" + m});
      if(s != nullptr && s->type.id() == ID_code)
        return x;
    }
    return {};
  };
  // a class with a base the model does not know (a built-in type that
  // implements the operator, `class M(int)`)
  auto unknown_base = [&](const std::string &c)
  {
    for(const auto &x : mro_of(c))
      if(
        x != "object" && class_types.count(x) == 0 &&
        builtin_exception_classes.count(x) == 0)
        return true;
    return false;
  };
  // (!=: a class's __eq__ answers when it has no __ne__)
  auto defines_op = [&](const std::string &c)
  {
    return !owner(c, op_name).empty() || !owner(c, rop_name).empty() ||
           (!spec.iop_name.empty() && !owner(c, spec.iop_name).empty()) ||
           (spec.ne_from_eq && !owner(c, "__eq__").empty());
  };
  auto relevant = [&](const std::string &c)
  {
    return defines_op(c) || unknown_base(c) ||
           (spec.index_rule && !owner(c, "__index__").empty());
  };
  // tagged operands, and no class has the operator's special methods: the
  // built-in path (tagged_arithmetic, where an instance is not encoded)
  bool any_defines = false;
  for(const auto &[c, tid] : class_tag_ids)
    any_defines = any_defines || (class_types.count(c) > 0 && defines_op(c));
  if(lcls.empty() && rcls.empty() && !any_defines)
    return std::nullopt;

  // the operands, read once
  auto bind = [&](const exprt &e) -> exprt
  {
    if(e.id() == ID_symbol || e.is_constant())
      return e;
    if(
      e.id() == ID_dereference &&
      to_dereference_expr(e).pointer().id() == ID_symbol)
      return e;
    return evaluate_once(e);
  };
  const exprt left = bind(left_in), right = bind(right_in);

  // the runtime kinds of an operand: built-in (empty class), a class, or
  // the classes that have neither special method ("" with inert)
  struct kindt
  {
    exprt cond;
    std::string cls; // empty: a built-in type
    bool inert = false;
  };
  auto class_tag_of = [&](const exprt &e) -> exprt
  {
    if(is_python_value_type(e.type()))
      return dereference_exprt{
        typecast_exprt{
          python_value_class_ptr(e), pointer_typet{signedbv_typet{32}, 64}},
        signedbv_typet{32}};
    const exprt s =
      e.type().id() == ID_pointer ? exprt{dereference_exprt{e}} : e;
    return member_exprt{s, "__class_tag", signedbv_typet{32}};
  };
  auto kinds_of = [&](const exprt &e, const std::string &cls)
  {
    std::vector<kindt> ks;
    const bool tagged = is_python_value_type(e.type());
    if(!tagged && cls.empty())
    {
      ks.push_back({true_exprt{}, {}, false});
      return ks;
    }
    const exprt is_inst =
      tagged ? python_value_is(e, T::CLASS) : exprt{true_exprt{}};
    if(tagged)
      ks.push_back({not_exprt{is_inst}, {}, false});
    const exprt tag = class_tag_of(e);
    exprt::operandst inert;
    for(const auto &[c, tid] : class_tag_ids)
    {
      if(class_types.count(c) == 0)
        continue;
      if(!cls.empty())
      {
        const auto mro = mro_of(c);
        if(std::find(mro.begin(), mro.end(), cls) == mro.end())
          continue;
      }
      const exprt is_c =
        equal_exprt{tag, from_integer(tid, signedbv_typet{32})};
      if(relevant(c))
        ks.push_back({and_exprt{is_inst, is_c}, c, false});
      else
        inert.push_back(is_c);
    }
    if(!inert.empty())
      ks.push_back({and_exprt{is_inst, disjunction(inert)}, {}, true});
    return ks;
  };
  const auto lks = kinds_of(left, lcls), rks = kinds_of(right, rcls);

  // a class that is a subclass of another (along its MRO)
  auto subclass_of = [&](const std::string &a, const std::string &b)
  {
    const auto mro = mro_of(a);
    return std::find(mro.begin(), mro.end(), b) != mro.end();
  };
  // the self argument of a method of class \p own for the operand \p e
  auto self_of = [&](const exprt &e, const symbolt &m) -> exprt
  {
    const typet &pt = to_code_type(m.type).parameters().front().type();
    if(is_python_value_type(e.type()))
      return typecast_exprt{python_value_class_ptr(e), pt};
    if(e.type().id() == ID_pointer)
      return typecast_exprt::conditional_cast(e, pt);
    return typecast_exprt::conditional_cast(
      address_of_exprt{evaluate_once(e)}, pt);
  };
  auto other_of = [&](const exprt &e, const typet &pt) -> exprt
  {
    exprt v = e;
    if(
      !is_python_value_type(v.type()) && !class_of(v).empty() &&
      v.type().id() != ID_pointer)
      v = address_of_exprt{evaluate_once(v)};
    return coerce_call_argument(v, pt);
  };

  // the outcomes: per pair, a chain of attempts; each chosen value is a
  // temporary with a flag
  struct chosent
  {
    symbol_exprt flag;
    exprt value;
  };
  std::vector<chosent> chosen;
  std::vector<codet> inits;
  unsigned ctr = 0;
  auto new_symbol = [&](const std::string &stem, const typet &t)
  {
    static unsigned uniq = 0;
    const std::string nm = "__binop_" + stem + "_" + std::to_string(uniq++);
    const irep_idt id{qualify_name(nm)};
    symbolt s{id, t, "python"};
    s.base_name = nm;
    s.is_lvalue = true;
    s.is_state_var = true;
    s.is_static_lifetime = current_function.empty();
    symbol_table.add(s);
    return symbol_table.lookup_ref(id).symbol_expr();
  };
  auto new_choice = [&](const exprt &value) -> code_frontend_assignt
  {
    const symbol_exprt flag = new_symbol("chosen", bool_typet{});
    inits.push_back(code_frontend_assignt{flag, false_exprt{}});
    chosen.push_back({flag, value});
    return code_frontend_assignt{flag, true_exprt{}};
  };
  (void)ctr;
  std::vector<codet> blocks;
  // the attempts of one pair: (method owner, self operand, other operand)
  struct attemptt
  {
    std::string owner;
    std::string method;
    bool self_is_left;
    bool negate = false; // != by a class's __eq__
  };
  // the address of an instance operand (its identity)
  auto address_of_operand = [&](const exprt &e) -> exprt
  {
    const pointer_typet vp{empty_typet{}, 64};
    if(is_python_value_type(e.type()))
      return python_value_class_ptr(e);
    if(e.type().id() == ID_pointer)
      return typecast_exprt{e, vp};
    return typecast_exprt{address_of_exprt{e}, vp};
  };
  for(const auto &lk : lks)
    for(const auto &rk : rks)
    {
      const exprt cond = and_exprt{lk.cond, rk.cond};
      const bool lb = lk.cls.empty() && !lk.inert;
      const bool rb = rk.cls.empty() && !rk.inert;
      code_blockt pair;
      if(lb && rb)
      {
        // two built-in types: the built-in operator
        const std::size_t before = pending_checks.size();
        exprt v = builtin(left, right);
        for(std::size_t i = before; i < pending_checks.size(); ++i)
          pair.add(std::move(pending_checks[i]));
        pending_checks.erase(
          pending_checks.begin() + static_cast<std::ptrdiff_t>(before),
          pending_checks.end());
        if(v.is_nil())
          continue;
        const symbol_exprt t = new_symbol("builtin", v.type());
        pair.add(code_frontend_assignt{t, std::move(v)});
        pair.add(new_choice(t));
        blocks.push_back(code_ifthenelset{cond, std::move(pair)});
        continue;
      }
      if(
        (!lk.cls.empty() && unknown_base(lk.cls)) ||
        (!rk.cls.empty() && unknown_base(rk.cls)) ||
        (spec.index_rule &&
         ((!lk.cls.empty() && !owner(lk.cls, "__index__").empty() && rb) ||
          (!rk.cls.empty() && !owner(rk.cls, "__index__").empty() && lb))))
      {
        source_locationt nloc = loc;
        nloc.set_property_class("python-not-encoded");
        nloc.set_comment(
          "a binary operator of an instance of a class with a built-in base "
          "or __index__");
        code_assertt na{not_exprt{cond}};
        na.add_source_location() = nloc;
        pending_checks.push_back(std::move(na));
        continue;
      }
      // `str % x` formats for any x (str.__mod__ is tried first)
      if(spec.str_mod_formats && lb)
      {
        // (the built-in path, for a str left operand; other types' __mod__
        // return NotImplemented for an instance)
        if(
          is_python_string_type(left.type()) ||
          (is_python_value_type(left.type())))
        {
          const exprt is_str = is_python_value_type(left.type())
                                 ? python_value_is(left, T::STR)
                                 : exprt{true_exprt{}};
          const std::size_t before = pending_checks.size();
          exprt v = builtin(left, right);
          code_blockt sb;
          for(std::size_t i = before; i < pending_checks.size(); ++i)
            sb.add(std::move(pending_checks[i]));
          pending_checks.erase(
            pending_checks.begin() + static_cast<std::ptrdiff_t>(before),
            pending_checks.end());
          if(v.is_not_nil())
          {
            const symbol_exprt t = new_symbol("format", v.type());
            sb.add(code_frontend_assignt{t, std::move(v)});
            sb.add(new_choice(t));
            blocks.push_back(
              code_ifthenelset{and_exprt{cond, is_str}, std::move(sb)});
          }
          if(!is_python_value_type(left.type()))
            continue;
        }
      }
      // PLR 3.3.8: the order of the attempts
      const std::string L = lk.cls, R = rk.cls;
      const std::string op_l = L.empty() ? std::string{} : owner(L, op_name);
      const std::string rop_r = R.empty() ? std::string{} : owner(R, rop_name);
      const std::string rop_l = L.empty() ? std::string{} : owner(L, rop_name);
      const bool same = !L.empty() && L == R;
      std::vector<attemptt> attempts;
      // (rich comparisons: the reflected method of any proper subclass,
      // PLR 3.3.1; the numeric operators: of one that overrides it)
      bool reflected_first = !L.empty() && !R.empty() && !same &&
                             subclass_of(R, L) && !rop_r.empty() &&
                             (spec.comparison || rop_r != rop_l);
      // a class without __ne__ answers != by its __eq__, negated
      auto attempt_of = [&](
                          const std::string &cls,
                          const std::string &own,
                          const std::string &method,
                          bool self_is_left) -> std::optional<attemptt>
      {
        if(!own.empty())
          return attemptt{own, method, self_is_left, false};
        if(spec.ne_from_eq && !cls.empty())
        {
          const std::string eq = owner(cls, "__eq__");
          if(!eq.empty())
            return attemptt{eq, "__eq__", self_is_left, true};
        }
        return std::nullopt;
      };
      const auto refl = attempt_of(R, rop_r, rop_name, false);
      if(spec.ne_from_eq)
        reflected_first = !L.empty() && !R.empty() && !same &&
                          subclass_of(R, L) && refl.has_value();
      // PLR 3.3.8: `x op= y` calls x's in-place method first; it returning
      // NotImplemented falls back to the binary operator
      if(!spec.iop_name.empty() && !L.empty())
      {
        const std::string iop_l = owner(L, spec.iop_name);
        if(!iop_l.empty())
          attempts.push_back(attemptt{iop_l, spec.iop_name, true, false});
      }
      if(reflected_first && refl.has_value())
        attempts.push_back(*refl);
      if(const auto direct = attempt_of(L, op_l, op_name, true))
        attempts.push_back(*direct);
      // (a rich comparison tries the reflected method for the same type
      // too: `a > b` is b.__lt__(a) when a has no __gt__)
      if((!same || spec.comparison) && !reflected_first && refl.has_value())
        attempts.push_back(*refl);
      // the chain, innermost the fallback: TypeError, or identity
      code_blockt chain;
      if(spec.fallback == special_protocolt::fallbackt::TYPE_ERROR)
        chain.add(raise_if(true_exprt{}, "TypeError"));
      else
      {
        exprt same_object = false_exprt{};
        if(!lb && !rb)
          same_object =
            equal_exprt{address_of_operand(left), address_of_operand(right)};
        if(spec.fallback == special_protocolt::fallbackt::NOT_IDENTITY)
          same_object = not_exprt{same_object};
        const symbol_exprt t = new_symbol("identity", bool_typet{});
        chain.add(code_frontend_assignt{t, std::move(same_object)});
        chain.add(new_choice(t));
      }
      for(auto it = attempts.rbegin(); it != attempts.rend(); ++it)
      {
        const symbolt &m = symbol_table.lookup_ref(
          irep_idt{"python::" + it->owner + "::" + it->method});
        const code_typet &mt = to_code_type(m.type);
        const exprt &self_e = it->self_is_left ? left : right;
        const exprt &other_e = it->self_is_left ? right : left;
        code_blockt step;
        if(mt.parameters().size() != 2)
        {
          // another signature: not encoded
          source_locationt nloc = loc;
          nloc.set_property_class("python-not-encoded");
          nloc.set_comment(
            "a binary special method " + it->owner + "." + it->method +
            " with other than two parameters");
          code_assertt na{false_exprt{}};
          na.add_source_location() = nloc;
          step.add(std::move(na));
          step.add(code_assumet{false_exprt{}});
          chain = std::move(step);
          continue;
        }
        std::vector<codet> saved;
        saved.swap(pending_checks);
        exprt::operandst args{
          self_of(self_e, m), other_of(other_e, mt.parameters()[1].type())};
        symbol_exprt f = m.symbol_expr();
        f.set("#python_nonvirtual", true);
        side_effect_expr_function_callt call{
          std::move(f), std::move(args), mt.return_type(), loc};
        for(auto &c : pending_checks)
          step.add(std::move(c));
        pending_checks.swap(saved);
        const symbol_exprt r = new_symbol("result", mt.return_type());
        step.add(code_frontend_assignt{r, std::move(call)});
        // an instance returned by value: a new object, held by reference
        // (as a constructor's; a slot holding an instance is a pointer)
        if(!class_of(r).empty() && r.type().id() != ID_pointer)
        {
          const pointer_typet pt{r.type(), 64};
          const symbol_exprt h = new_symbol("object", pt);
          const auto size =
            pointer_offset_size(r.type(), namespacet{symbol_table});
          step.add(code_frontend_assignt{
            h,
            side_effect_exprt{
              ID_allocate,
              {from_integer(size.value_or(bytest{8}), size_type()),
               false_exprt{}},
              pt,
              loc}});
          step.add(code_frontend_assignt{dereference_exprt{h}, r});
          step.add(new_choice(h));
          chain = std::move(step);
          continue;
        }
        if(it->negate)
        {
          // object.__ne__: the negation of __eq__'s result
          const symbol_exprt nv = new_symbol("negated", bool_typet{});
          code_blockt neg;
          neg.add(code_frontend_assignt{nv, not_exprt{python_truthiness(r)}});
          neg.add(new_choice(nv));
          if(is_python_value_type(r.type()))
            step.add(code_ifthenelset{
              python_value_is(r, T::NOT_IMPLEMENTED),
              std::move(chain),
              std::move(neg)});
          else
            step.add(std::move(neg));
          chain = std::move(step);
          continue;
        }
        if(is_python_value_type(r.type()))
          step.add(code_ifthenelset{
            python_value_is(r, T::NOT_IMPLEMENTED),
            std::move(chain),
            new_choice(r)});
        else
          step.add(new_choice(r));
        chain = std::move(step);
      }
      blocks.push_back(code_ifthenelset{cond, std::move(chain)});
    }

  // the result: the chosen value, of one type or tagged
  std::optional<typet> first_type;
  bool same_type = true;
  for(const auto &c : chosen)
  {
    if(!first_type.has_value())
      first_type = c.value.type();
    else if(c.value.type() != *first_type)
      same_type = false;
  }
  const typet rtype = first_type.has_value() && same_type
                        ? *first_type
                        : typet{python_value_type()};
  for(auto &c : inits)
    pending_checks.push_back(std::move(c));
  for(auto &b : blocks)
  {
    b.add_source_location() = loc;
    pending_checks.push_back(std::move(b));
  }
  const symbol_exprt res = new_symbol("value", rtype);
  pending_checks.push_back(
    code_frontend_assignt{res, side_effect_expr_nondett{rtype, loc}});
  for(const auto &c : chosen)
  {
    exprt v = c.value;
    if(v.type() != rtype)
    {
      if(!can_wrap_method_result(v.type()))
      {
        source_locationt nloc = loc;
        nloc.set_property_class("python-not-encoded");
        nloc.set_comment(
          "a binary operator whose results for the operands' types have no "
          "common representation");
        code_assertt na{not_exprt{c.flag}};
        na.add_source_location() = nloc;
        pending_checks.push_back(std::move(na));
        continue;
      }
      v = wrap_value(v);
    }
    pending_checks.push_back(
      code_ifthenelset{c.flag, code_frontend_assignt{res, std::move(v)}});
  }
  return exprt{res};
}

std::optional<exprt> python_convertert::instance_rich_comparison(
  const std::string &op,
  const exprt &left,
  const exprt &right,
  const jsont &expr,
  const std::function<exprt(const exprt &, const exprt &)> &builtin)
{
  using F = special_protocolt::fallbackt;
  static const std::map<std::string, std::tuple<std::string, std::string, F>>
    dunders = {
      {"Eq", {"__eq__", "__eq__", F::IDENTITY}},
      {"NotEq", {"__ne__", "__ne__", F::NOT_IDENTITY}},
      {"Lt", {"__lt__", "__gt__", F::TYPE_ERROR}},
      {"LtE", {"__le__", "__ge__", F::TYPE_ERROR}},
      {"Gt", {"__gt__", "__lt__", F::TYPE_ERROR}},
      {"GtE", {"__ge__", "__le__", F::TYPE_ERROR}}};
  const auto du = dunders.find(op);
  if(du == dunders.end())
    return std::nullopt;
  special_protocolt spec;
  spec.op_name = std::get<0>(du->second);
  spec.rop_name = std::get<1>(du->second);
  spec.fallback = std::get<2>(du->second);
  spec.comparison = true;
  spec.ne_from_eq = op == "NotEq";
  return special_method_protocol(spec, left, right, expr, builtin);
}
