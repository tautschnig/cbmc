/// Python to GOTO converter — Compare (PLR §6.10) implementation.
///
/// Extracted from python_converter.cpp to reduce the main file size.
/// All logic and class-member state remains unchanged — this file is
/// a pure source-split.

#include <util/arith_tools.h>
#include <util/bitvector_expr.h>
#include <util/bitvector_types.h>
#include <util/byte_operators.h>
#include <util/c_types.h>
#include <util/expr_util.h>
#include <util/floatbv_expr.h>
#include <util/ieee_float.h>
#include <util/json.h>
#include <util/pointer_expr.h>
#include <util/simplify_expr.h>
#include <util/std_code.h>
#include <util/std_expr.h>
#include <util/symbol.h>

#include "python_converter.h"
#include "python_converter_helpers.h"
#include "python_types.h"
#include "python_value_type.h"

#include <map>
#include <set>

exprt python_convertert::pv_numeric_equal(const exprt &l, const exprt &r)
{
  // PLR 6.10.1: int, bool and float compare by value (True == 1, 2.0 == 2).
  const typet it = python_int_type();
  auto intlike = [&](const exprt &v) -> exprt
  {
    return or_exprt{
      python_value_is(v, python_type_tagt::INT),
      python_value_is(v, python_type_tagt::BOOL)};
  };
  auto ival = [&](const exprt &v) -> exprt
  {
    return if_exprt{
      python_value_is(v, python_type_tagt::BOOL),
      if_exprt{
        typecast_exprt{python_value_bool(v), bool_typet{}},
        from_integer(1, it),
        from_integer(0, it)},
      typecast_exprt::conditional_cast(python_value_int(v), it)};
  };
  auto is_float = [&](const exprt &v) -> exprt
  { return python_value_is(v, python_type_tagt::FLOAT); };
  // A float equals an int only exactly (|n| <= 2^53 converts exactly).
  auto float_int_eq = [&](const exprt &f, const exprt &n) -> exprt
  {
    return and_exprt{
      and_exprt{
        binary_relation_exprt{n, ID_le, from_integer(mp_integer{1} << 53, it)},
        binary_relation_exprt{
          n, ID_ge, from_integer(-(mp_integer{1} << 53), it)}},
      ieee_float_equal_exprt{f, typecast_exprt{n, double_type()}}};
  };
  return if_exprt{
    and_exprt{intlike(l), intlike(r)},
    equal_exprt{ival(l), ival(r)},
    if_exprt{
      and_exprt{is_float(l), is_float(r)},
      ieee_float_equal_exprt{python_value_float(l), python_value_float(r)},
      if_exprt{
        is_float(l),
        float_int_eq(python_value_float(l), ival(r)),
        float_int_eq(python_value_float(r), ival(l))}}};
}

exprt python_convertert::typed_scalar_equal_tagged(
  const exprt &c,
  const exprt &v)
{
  const typet it = python_int_type();
  const typet &ct = c.type();
  auto intlike = [&]() -> exprt
  {
    return or_exprt{
      python_value_is(v, python_type_tagt::INT),
      python_value_is(v, python_type_tagt::BOOL)};
  };
  const exprt ival_v = if_exprt{
    python_value_is(v, python_type_tagt::BOOL),
    if_exprt{
      typecast_exprt{python_value_bool(v), bool_typet{}},
      from_integer(1, it),
      from_integer(0, it)},
    typecast_exprt::conditional_cast(python_value_int(v), it)};
  auto float_int_eq = [&](const exprt &f, const exprt &n) -> exprt
  {
    return and_exprt{
      and_exprt{
        binary_relation_exprt{n, ID_le, from_integer(mp_integer{1} << 53, it)},
        binary_relation_exprt{
          n, ID_ge, from_integer(-(mp_integer{1} << 53), it)}},
      ieee_float_equal_exprt{f, typecast_exprt{n, double_type()}}};
  };
  const exprt is_float = python_value_is(v, python_type_tagt::FLOAT);
  if(
    ct.id() == ID_signedbv || ct.id() == ID_integer || ct.id() == ID_bool ||
    ct.id() == ID_c_bool)
  {
    if(is_python_string_handle_type(ct))
      return nil_exprt{};
    const exprt ival_c =
      ct.id() == ID_bool
        ? exprt{if_exprt{c, from_integer(1, it), from_integer(0, it)}}
        : typecast_exprt::conditional_cast(
            ct.id() == ID_c_bool ? typecast_exprt{c, bool_typet{}} : c, it);
    // A float equals an int when it is integral (and |f| <= 2^53, as
    // pv_numeric_equal takes it): its int conversion, which depends on v
    // only, is then compared, so a scan over int keys converts the probe
    // once and not each key to a float.
    const exprt f = python_value_float(v);
    const exprt f_int = typecast_exprt{f, it};
    const exprt integral = and_exprt{
      and_exprt{
        binary_relation_exprt{
          f_int, ID_le, from_integer(mp_integer{1} << 53, it)},
        binary_relation_exprt{
          f_int, ID_ge, from_integer(-(mp_integer{1} << 53), it)}},
      ieee_float_equal_exprt{f, typecast_exprt{f_int, double_type()}}};
    const exprt probe_ok = or_exprt{intlike(), and_exprt{is_float, integral}};
    const exprt probe_int = if_exprt{is_float, f_int, ival_v};
    return and_exprt{probe_ok, equal_exprt{probe_int, ival_c}};
  }
  if(ct.id() == ID_floatbv)
  {
    const exprt f = typecast_exprt::conditional_cast(c, double_type());
    return or_exprt{
      and_exprt{is_float, ieee_float_equal_exprt{f, python_value_float(v)}},
      and_exprt{intlike(), float_int_eq(f, ival_v)}};
  }
  if(is_python_string_type(ct))
    return and_exprt{
      python_value_is(v, python_type_tagt::STR),
      string_equal(c, python_value_str(v))};
  return nil_exprt{};
}

exprt python_convertert::pv_both_numeric(const exprt &l, const exprt &r)
{
  auto num = [&](const exprt &v) -> exprt
  {
    return or_exprt{
      python_value_is(v, python_type_tagt::INT),
      python_value_is(v, python_type_tagt::BOOL),
      python_value_is(v, python_type_tagt::FLOAT)};
  };
  return and_exprt{num(l), num(r)};
}

exprt python_convertert::python_value_structural_eq(
  const exprt &l,
  const exprt &r,
  int depth)
{
  return if_exprt{
    pv_both_numeric(l, r),
    pv_numeric_equal(l, r),
    python_value_structural_eq_same_kind(l, r, depth)};
}

exprt python_convertert::python_value_structural_eq_same_kind(
  const exprt &l,
  const exprt &r,
  int depth)
{
  const namespacet ns{symbol_table};

  auto fresh_nondet_bool = [&]() -> exprt
  {
    static unsigned ctr = 0;
    const std::string nm = "__pv_eq_nd_" + std::to_string(ctr++);
    const irep_idt id{qualify_name(nm)};
    if(symbol_table.lookup(id) == nullptr)
    {
      symbolt s{id, bool_typet{}, "python"};
      s.base_name = nm;
      s.is_lvalue = true;
      s.is_state_var = true;
      symbol_table.add(s);
    }
    symbol_exprt se = symbol_table.lookup_ref(id).symbol_expr();
    pending_checks.push_back(code_frontend_assignt{
      se, side_effect_expr_nondett{bool_typet{}, source_locationt{}}});
    return std::move(se);
  };

  const exprt same_tag = equal_exprt{python_value_tag(l), python_value_tag(r)};

  // Build the value-equality for ONE specific tag. Only this branch's
  // (possibly expensive) operations are emitted.
  auto eq_for_tag = [&](python_type_tagt tag) -> exprt
  {
    switch(tag)
    {
    case python_type_tagt::NONE:
      return true_exprt{};
    case python_type_tagt::INT:
      return equal_exprt{python_value_int(l), python_value_int(r)};
    case python_type_tagt::BOOL:
      return equal_exprt{python_value_bool(l), python_value_bool(r)};
    case python_type_tagt::FLOAT:
      return ieee_float_equal_exprt{
        python_value_float(l), python_value_float(r)};
    case python_type_tagt::STR:
    {
      exprt s = emit_string_bool_function(
        ID_cprover_string_equal_func,
        python_value_str(l),
        python_value_str(r),
        symbol_table,
        pending_checks);
      if(s.type() != bool_typet{})
        s = typecast_exprt{std::move(s), bool_typet{}};
      return s;
    }
    case python_type_tagt::LIST:
    // A tuple has the layout of a list (box_tuple).
    case python_type_tagt::TUPLE:
    {
      if(depth <= 0)
        return fresh_nondet_bool();
      const dereference_exprt ll = python_value_list(l);
      const dereference_exprt rl = python_value_list(r);
      const auto &lst = to_struct_type(ll.type());
      const auto &ld = to_array_type(lst.components()[1].type());
      const member_exprt llen{ll, "length", signedbv_typet{64}};
      const member_exprt rlen{rl, "length", signedbv_typet{64}};
      emit_scan_bound_guard(llen, source_locationt{});
      const member_exprt lda{ll, "data", ld};
      const member_exprt rda{rl, "data", ld};
      exprt all = equal_exprt{llen, rlen};
      for(std::size_t i = 0; i < PYTHON_MAX_LIST_LENGTH; i++)
      {
        const exprt idx = from_integer(i, signedbv_typet{64});
        const exprt in_range = binary_relation_exprt{idx, ID_lt, llen};
        const exprt le = index_exprt{lda, idx};
        const exprt re = index_exprt{rda, idx};
        const exprt eeq = python_value_structural_eq(le, re, depth - 1);
        all = and_exprt{std::move(all), or_exprt{not_exprt{in_range}, eeq}};
      }
      return all;
    }
    case python_type_tagt::CLASS:
    case python_type_tagt::DICT:
    case python_type_tagt::COMPLEX:
    case python_type_tagt::SET:
      return fresh_nondet_bool(); // not yet structurally compared here (sound)
    case python_type_tagt::MODULE:
      // a module's equality is identity
      return equal_exprt{python_value_class_ptr(l), python_value_class_ptr(r)};
    case python_type_tagt::NOT_IMPLEMENTED:
      return true_exprt{}; // a singleton
    case python_type_tagt::CLOSURE:
      // PLR: closures have no __eq__; equality is identity. Two
      // fat-closures are equal iff same fn and same capture record.
      return and_exprt{
        equal_exprt{python_value_closure_fn(l), python_value_closure_fn(r)},
        equal_exprt{python_value_closure_rec(l), python_value_closure_rec(r)}};
    }
    UNREACHABLE;
    return fresh_nondet_bool();
  };
  // STATIC DISPATCH: if either operand has a compile-time-constant tag, only
  // build that branch (same_tag pins both to it). This prunes the expensive
  // string-solver / list-recursion fan-out for literal / known-structure
  // elements -- the dominant case.
  auto static_tag = [&](const exprt &e) -> std::optional<python_type_tagt>
  {
    const exprt s = simplify_expr(e, ns);
    if(
      s.id() == ID_struct && !s.operands().empty() &&
      s.operands()[0].is_constant())
    {
      mp_integer v;
      if(!to_integer(to_constant_expr(s.operands()[0]), v))
        return static_cast<python_type_tagt>(v.to_long());
    }
    return std::nullopt;
  };
  std::optional<python_type_tagt> st = static_tag(l);
  if(!st)
    st = static_tag(r);
  if(st)
    return and_exprt{same_tag, eq_for_tag(*st)};

  // Symbolic tag: bounded full dispatch. For STR/LIST elements whose tag is
  // only known at runtime, comparing CONTENT would need the string solver /
  // pointer dereference at every element and recursion level (O(width^depth)
  // blow-up). Instead compare IDENTITY (same pointer ⟹ structurally equal,
  // which is sound) OR a nondet (different pointers ⟹ unknown). This recovers
  // the common aliased case (`a=[x]; b=[x]; a==b`) cheaply and stays sound for
  // the distinct-but-equal case (nondet). Literal/known-structure elements are
  // still compared precisely via the static-dispatch path above.
  if(depth <= 0)
    return fresh_nondet_bool();
  auto list_ptr = [](const exprt &v) -> member_exprt {
    return member_exprt{v, "__list_ptr", pointer_typet{empty_typet{}, 64}};
  };
  const exprt str_identity = or_exprt{
    equal_exprt{python_value_str(l), python_value_str(r)}, fresh_nondet_bool()};
  const exprt list_identity =
    or_exprt{equal_exprt{list_ptr(l), list_ptr(r)}, fresh_nondet_bool()};
  exprt val_eq = if_exprt{
    python_value_is(l, python_type_tagt::INT),
    eq_for_tag(python_type_tagt::INT),
    if_exprt{
      python_value_is(l, python_type_tagt::BOOL),
      eq_for_tag(python_type_tagt::BOOL),
      if_exprt{
        python_value_is(l, python_type_tagt::FLOAT),
        eq_for_tag(python_type_tagt::FLOAT),
        if_exprt{
          python_value_is(l, python_type_tagt::STR),
          str_identity,
          if_exprt{
            python_value_is_sequence(l),
            list_identity,
            if_exprt{
              python_value_is(l, python_type_tagt::NONE),
              true_exprt{},
              fresh_nondet_bool()}}}}}};
  return and_exprt{same_tag, std::move(val_eq)};
}

/// Shared identity evaluation for `is` / `is not` on class
/// instances (PLR 6.10.3). Returns nil when either operand is not
/// an instance shape, or when both are by-value locals with
/// distinct canonicals (the caller's alias-chain constant applies).
bool python_convertert::default_instance_equality(
  const exprt &a,
  const exprt &b)
{
  auto cls = [this](const exprt &e) -> std::string
  {
    std::string c = class_name_of_type(e.type());
    if(c.empty() && e.type().id() == ID_pointer)
      c = class_name_of_type(to_pointer_type(e.type()).base_type());
    return c;
  };
  const std::string ca = cls(a), cb = cls(b);
  // Without __eq__ and __ne__ in either class (and its bases), == and !=
  // are object.__eq__ and object.__ne__: identity (PLR 3.3.1).
  return !ca.empty() && !cb.empty() && !class_mro_defines(ca, "__eq__") &&
         !class_mro_defines(cb, "__eq__") && !class_mro_defines(ca, "__ne__") &&
         !class_mro_defines(cb, "__ne__");
}

exprt python_convertert::instance_identity(
  const exprt &a,
  const exprt &b,
  const source_locationt &loc)
{
  exprt id = try_instance_identity(a, b, loc);
  if(id.is_nil())
    id = container_identity(a, b, loc);
  return id;
}

exprt python_convertert::try_instance_identity(
  const exprt &current_left,
  const exprt &right,
  const source_locationt &loc)
{
  // An instance operand is EITHER a (deref'd) class struct OR
  // a bare instance-POINTER symbol (a by-ref param / self,
  // which convert_name leaves underef'd in value positions).
  auto inst_ptr_of = [this](const exprt &e) -> exprt
  {
    if(
      e.id() == ID_dereference && e.operands().size() == 1 &&
      e.operands()[0].id() == ID_symbol)
      return e.operands()[0];
    if(
      e.id() == ID_symbol && e.type().id() == ID_pointer &&
      !class_name_of_type(to_pointer_type(e.type()).base_type()).empty())
      return e;
    return nil_exprt{};
  };
  const bool left_is_instance =
    !class_name_of_type(current_left.type()).empty() ||
    inst_ptr_of(current_left).is_not_nil();
  const bool right_is_instance = !class_name_of_type(right.type()).empty() ||
                                 inst_ptr_of(right).is_not_nil();
  if(left_is_instance && right_is_instance)
  {
    // Tier 1: the alias chain is DEFINITIONAL -- `b = a`
    // records b's canonical source, so equal canonicals are
    // the same object regardless of representation (a
    // promoted alias converts as a POINTER deref, which the
    // pointer tiers below would have judged nondet).
    auto is_canon = [this](irep_idt id) -> irep_idt
    {
      auto it = alias_targets.find(id);
      while(it != alias_targets.end())
      {
        id = it->second;
        it = alias_targets.find(id);
      }
      return id;
    };
    auto is_raw_id = [&](const exprt &e) -> irep_idt
    {
      if(e.id() == ID_symbol)
        return to_symbol_expr(e).get_identifier();
      if(
        e.id() == ID_dereference && e.operands().size() == 1 &&
        e.operands()[0].id() == ID_symbol)
        return to_symbol_expr(e.operands()[0]).get_identifier();
      return irep_idt{};
    };
    const irep_idt lid0 = is_raw_id(current_left);
    const irep_idt rid0 = is_raw_id(right);
    if(!lid0.empty() && !rid0.empty() && is_canon(lid0) == is_canon(rid0))
    {
      return true_exprt{};
    }
    exprt lptr = inst_ptr_of(current_left);
    exprt rptr = inst_ptr_of(right);
    const bool lp = lptr.is_not_nil();
    const bool rp = rptr.is_not_nil();
    // Tier 2: both by-reference (deref'd ref-locals/aliases OR
    // bare pointer params/self) -- POINTER equality is exact
    // identity (correct for f(a, a) receiver aliasing, and for
    // a ref-LOCAL compared against a by-ref PARAM).
    if(lp && rp)
    {
      if(lptr.type() != rptr.type())
        rptr = typecast_exprt{rptr, lptr.type()};
      return equal_exprt{std::move(lptr), std::move(rptr)};
    }
    // Tier 3: mixed pointer-vs-by-value with DISTINCT
    // canonicals -- statically unknowable, sound NONDET.
    if(lp != rp)
    {
      log_overapprox(
        "'is' between a by-reference and a by-value instance "
        "binding: nondeterministic");
      return side_effect_expr_nondett{bool_typet{}, loc};
    }
  }
  return nil_exprt{};
}

exprt python_convertert::container_identity(
  const exprt &left,
  const exprt &right,
  const source_locationt &loc)
{
  // PLR 6.10.3: `is` on lists and dicts. The alias chain is definitional:
  // `b = a` records b's source, so equal sources are the same object.
  auto canonical = [this](irep_idt id) -> irep_idt
  {
    auto it = alias_targets.find(id);
    while(it != alias_targets.end())
    {
      id = it->second;
      it = alias_targets.find(id);
    }
    return id;
  };
  auto raw_id = [&](const exprt &e) -> irep_idt
  {
    if(e.id() == ID_symbol)
      return to_symbol_expr(e).get_identifier();
    if(
      e.id() == ID_dereference && e.operands().size() == 1 &&
      e.operands()[0].id() == ID_symbol)
      return to_symbol_expr(e.operands()[0]).get_identifier();
    return irep_idt{};
  };
  const irep_idt lid = raw_id(left);
  const irep_idt rid = raw_id(right);
  if(!lid.empty() && !rid.empty() && canonical(lid) == canonical(rid))
    return true_exprt{};
  // Two containers reached through pointers (parameters, and names and
  // fields holding lists by pointer) are the same object iff the pointers
  // are equal. A pointer against a container held by value may or may not
  // be (the value may be a copy of the object the pointer refers to).
  const bool lref = left.id() == ID_dereference;
  const bool rref = right.id() == ID_dereference;
  if(lref && rref)
  {
    exprt lp = to_dereference_expr(left).pointer();
    exprt rp = to_dereference_expr(right).pointer();
    if(lp.type() != rp.type())
      rp = typecast_exprt{rp, lp.type()};
    return equal_exprt{std::move(lp), std::move(rp)};
  }
  if(lref != rref)
  {
    log_overapprox(
      "'is' between a list or dict held by pointer and one held by value: "
      "nondeterministic");
    return side_effect_expr_nondett{bool_typet{}, loc};
  }
  // Distinct names held by value, or a display: distinct objects.
  return false_exprt{};
}

exprt python_convertert::builtin_comparison_type_error(
  const std::string &op,
  const exprt &left,
  const exprt &right)
{
  using K = builtin_kindt;
  using T = python_type_tagt;
  // The runtime kinds of an operand: (condition, kind, unhashable).
  struct viewt
  {
    exprt cond;
    K kind;
    exprt unhashable;
  };
  auto views = [&](const exprt &e) -> std::vector<viewt>
  {
    if(is_python_value_type(e.type()))
    {
      const std::vector<std::pair<T, K>> tags = {
        {T::INT, K::INT},
        {T::FLOAT, K::FLOAT},
        {T::BOOL, K::BOOL},
        {T::COMPLEX, K::COMPLEX},
        {T::STR, K::STR},
        {T::LIST, K::LIST},
        {T::TUPLE, K::TUPLE},
        {T::DICT, K::DICT},
        {T::SET, K::SET},
        {T::NONE, K::NONE}};
      std::vector<viewt> vs;
      for(const auto &[t, k] : tags)
        vs.push_back(
          {python_value_is(e, t),
           k,
           t == T::TUPLE ? python_value_unhashable(e)
                         : exprt{
                             k == K::LIST || k == K::DICT || k == K::SET
                               ? exprt{true_exprt{}}
                               : exprt{false_exprt{}}}});
      return vs;
    }
    const K k = builtin_operand_kind(e);
    if(k == K::UNKNOWN)
      return {};
    exprt unhashable = false_exprt{};
    if(k == K::LIST || k == K::DICT || k == K::SET)
      unhashable = true_exprt{};
    else if(k == K::TUPLE && is_unhashable_type(e.type()))
      unhashable = true_exprt{};
    return {{true_exprt{}, k, unhashable}};
  };
  const auto real = [](K k)
  { return k == K::BOOL || k == K::INT || k == K::FLOAT; };
  const bool ordering = op == "Lt" || op == "LtE" || op == "Gt" || op == "GtE";
  const bool contains = op == "In" || op == "NotIn";
  if(!ordering && !contains)
    return false_exprt{};
  const auto lv = views(left), rv = views(right);
  exprt::operandst conds;
  for(const auto &l : lv)
    for(const auto &r : rv)
    {
      exprt error = false_exprt{};
      if(ordering)
      {
        const bool defined =
          (real(l.kind) && real(r.kind)) ||
          (l.kind == r.kind && (l.kind == K::STR || l.kind == K::LIST ||
                                l.kind == K::TUPLE || l.kind == K::SET));
        if(!defined)
          error = true_exprt{};
      }
      else
      {
        // r is the container, l the needle
        if(
          r.kind == K::BOOL || r.kind == K::INT || r.kind == K::FLOAT ||
          r.kind == K::COMPLEX || r.kind == K::NONE)
          error = true_exprt{};
        else if(r.kind == K::STR && l.kind != K::STR)
          error = true_exprt{};
        // (a set needle in a set is looked up as a frozenset, PLib
        // set.__contains__)
        else if(r.kind == K::SET && l.kind != K::SET)
          error = l.unhashable;
        else if(r.kind == K::DICT)
          error = l.unhashable;
      }
      if(!error.is_false())
        conds.push_back(and_exprt{and_exprt{l.cond, r.cond}, error});
    }
  return simplify_expr(disjunction(conds), namespacet{symbol_table});
}

exprt python_convertert::scalar_identity(
  const exprt &l,
  const exprt &r,
  const source_locationt &loc)
{
  enum class kindt
  {
    BOOL,
    INT,
    FLOAT,
    STR,
    OTHER
  };
  auto kind = [&](const typet &t)
  {
    if(t.id() == ID_bool || t.id() == ID_c_bool)
      return kindt::BOOL;
    if(t.id() == ID_signedbv || t.id() == ID_integer)
      return kindt::INT;
    if(t.id() == ID_floatbv)
      return kindt::FLOAT;
    if(is_python_string_type(t))
      return kindt::STR;
    return kindt::OTHER;
  };
  const kindt kl = kind(l.type());
  const kindt kr = kind(r.type());
  if(kl == kindt::OTHER || kr == kindt::OTHER)
    return nil_exprt{};
  if(is_python_none_constant(l) || is_python_none_constant(r))
    return nil_exprt{};
  // PLR 3.1: an object's type is that of the object, so objects of two
  // types are two objects (`1 is True` is False)
  if(kl != kr)
    return false_exprt{};
  // (the bools are two objects, False and True)
  if(kl == kindt::BOOL)
    return equal_exprt{
      typecast_exprt::conditional_cast(l, bool_typet{}),
      typecast_exprt::conditional_cast(r, bool_typet{})};
  // the same expression: the same object
  if(l == r && !has_subexpr(l, ID_side_effect))
    return true_exprt{};
  // PLR 3.1: for an immutable type, a computed value may be any existing
  // object of the same type and value: two equal ints, floats (the same
  // bits) or strs may or may not be one object. CPython keeps one object
  // for each int in [-5, 256]; object() sentinels are identity tokens of
  // the int type (python_object_identity_base).
  log.warning() << "`is` on equal int/float/str values is implementation-"
                   "defined (PLR 3.1): some value, except small ints and "
                   "object() sentinels"
                << messaget::eom;
  exprt same_value;
  exprt one_object = false_exprt{};
  // (a str's buffer is no identity: equal constants share one, as
  // 'ab'.upper().lower() and 'ab' do, which CPython makes two objects)
  if(kl == kindt::STR)
    same_value = string_equal(l, r);
  else if(kl == kindt::INT)
  {
    const exprt li = typecast_exprt::conditional_cast(l, integer_typet{});
    same_value =
      equal_exprt{li, typecast_exprt::conditional_cast(r, integer_typet{})};
    const integer_typet Z;
    const mp_integer base = python_object_identity_base();
    one_object = or_exprt{
      and_exprt{
        binary_relation_exprt{li, ID_ge, from_integer(-5, Z)},
        binary_relation_exprt{li, ID_le, from_integer(256, Z)}},
      and_exprt{
        binary_relation_exprt{li, ID_ge, from_integer(base, Z)},
        binary_relation_exprt{
          li, ID_lt, from_integer(base + (mp_integer{1} << 32), Z)}}};
  }
  else if(l.type() == r.type())
    same_value = equal_exprt{l, r};
  else
    return nil_exprt{};
  return and_exprt{
    std::move(same_value),
    or_exprt{one_object, side_effect_expr_nondett{bool_typet{}, loc}}};
}

exprt python_convertert::convert_compare(const jsont &expr)
{
  const jsont &ops = json_member(expr, "ops");
  const jsont &comparators = json_member(expr, "comparators");
  // PLR 7.8: `e.__cause__ is None` for a caught exception e.
  if(
    ops.is_array() && as_array(ops).size() == 1 && comparators.is_array() &&
    as_array(comparators).size() == 1 &&
    is_node_type(*as_array(comparators).begin(), "Constant") &&
    json_member(*as_array(comparators).begin(), "value").is_null())
  {
    const jsont &op = *as_array(ops).begin();
    const bool is = is_node_type(op, "Is");
    if(is || is_node_type(op, "IsNot"))
    {
      exprt r = caught_exception_cause_is_none(json_member(expr, "left"), !is);
      if(r.is_not_nil())
        return r;
    }
  }
  // PLR: e.args == (a, b) compares the tuple of the constructor's arguments
  // with a tuple display: element by element, as the lists they are held
  // in compare.
  if(
    exception_args_observable && ops.is_array() && as_array(ops).size() == 1 &&
    comparators.is_array() && as_array(comparators).size() == 1 &&
    (is_node_type(*as_array(ops).begin(), "Eq") ||
     is_node_type(*as_array(ops).begin(), "NotEq")))
  {
    const jsont &l = json_member(expr, "left");
    const jsont &r = *as_array(comparators).begin();
    const bool args_left = is_node_type(r, "Tuple");
    const jsont &a = args_left ? l : r;
    const jsont &t = args_left ? r : l;
    if(is_node_type(t, "Tuple"))
      if(auto ea = exception_args_node(a))
      {
        const jsont &elts = json_member(t, "elts");
        const signedbv_typet i64{64};
        const struct_typet &lt = to_struct_type(ea->type());
        const auto &data_t = to_array_type(lt.components()[1].type());
        const auto cap = numeric_cast<mp_integer>(data_t.size());
        const std::size_t n = elts.is_array() ? as_array(elts).size() : 0;
        bool starred = false;
        if(elts.is_array())
          for(const auto &e : as_array(elts))
            starred = starred || is_node_type(e, "Starred");
        exprt eq;
        if(starred || !cap.has_value() || n > *cap)
          eq = side_effect_expr_nondett{bool_typet{}, get_location(expr)};
        else
        {
          // Each element bound to a temporary, compared as Python compares
          // it (PLR 6.10.1).
          exprt::operandst conj{equal_exprt{
            member_exprt{*ea, "length", i64}, from_integer(n, i64)}};
          std::size_t i = 0;
          for(const auto &e : as_array(elts))
          {
            static unsigned ctr = 0;
            const std::string nm = "__exc_arg_" + std::to_string(ctr++);
            const irep_idt id{qualify_name(nm)};
            symbolt sy{id, python_value_type(), "python"};
            sy.base_name = nm;
            sy.is_lvalue = true;
            sy.is_state_var = true;
            sy.is_static_lifetime = current_function.empty();
            symbol_table.add(sy);
            pending_checks.push_back(code_frontend_assignt{
              symbol_table.lookup_ref(id).symbol_expr(),
              index_exprt{
                member_exprt{*ea, "data", data_t}, from_integer(i++, i64)}});
            json_objectt name;
            name["_type"] = json_stringt{"Name"};
            name["id"] = json_stringt{nm};
            json_objectt cmp = to_json_object(expr);
            cmp["left"] = name;
            json_arrayt cops;
            json_objectt eqop;
            eqop["_type"] = json_stringt{"Eq"};
            cops.push_back(eqop);
            cmp["ops"] = cops;
            json_arrayt comps;
            comps.push_back(e);
            cmp["comparators"] = comps;
            synthetic_nodes.push_back(std::move(cmp));
            conj.push_back(typecast_exprt::conditional_cast(
              convert_expression(synthetic_nodes.back()), bool_typet{}));
          }
          eq = conjunction(conj);
        }
        return is_node_type(*as_array(ops).begin(), "Eq")
                 ? eq
                 : exprt{not_exprt{eq}};
      }
  }
  // PLR 3.1, 6.10.3: type objects (`type(x)`, a class name) compare by
  // identity: `type(x) is C`, `type(x) == int`, `type(a) is type(b)`,
  // `type(x) in (int, float)` compare class ids
  if(
    ops.is_array() && as_array(ops).size() == 1 && comparators.is_array() &&
    as_array(comparators).size() == 1)
  {
    const std::string op =
      json_string(json_member(*as_array(ops).begin(), "_type"));
    const jsont &l = json_member(expr, "left");
    const jsont &r = *as_array(comparators).begin();
    const bool identity =
      op == "Is" || op == "IsNot" || op == "Eq" || op == "NotEq";
    const bool member = op == "In" || op == "NotIn";
    const bool r_seq = is_node_type(r, "Tuple") || is_node_type(r, "List");
    // a variable that holds a type object is an int (its class id); a
    // Name converts without effects
    const bool lt = type_object_id(l, false).has_value();
    const bool rt = identity && type_object_id(r, false).has_value();
    if(identity && lt != rt && is_node_type(lt ? r : l, "Name"))
    {
      const exprt other = convert_expression(lt ? r : l);
      if(other.type().id() == ID_signedbv || other.type().id() == ID_integer)
      {
        const exprt a = *type_object_id(lt ? l : r);
        const exprt eq =
          equal_exprt{a, typecast_exprt::conditional_cast(other, a.type())};
        return op == "IsNot" || op == "NotEq" ? exprt{not_exprt{eq}} : eq;
      }
    }
    bool all_types = lt;
    if(all_types && identity)
      all_types = rt;
    else if(all_types && member && r_seq)
    {
      for(const auto &e : as_array(json_member(r, "elts")))
        all_types = all_types && type_object_id(e, false).has_value();
    }
    else
      all_types = false;
    if(all_types)
    {
      const exprt lid = evaluate_once(*type_object_id(l));
      exprt result;
      if(identity)
      {
        result = equal_exprt{lid, *type_object_id(r)};
        if(op == "IsNot" || op == "NotEq")
          result = not_exprt{result};
      }
      else
      {
        exprt::operandst any;
        for(const auto &e : as_array(json_member(r, "elts")))
          any.push_back(equal_exprt{lid, *type_object_id(e)});
        result = disjunction(any);
        if(op == "NotIn")
          result = not_exprt{result};
      }
      return result;
    }
  }
  exprt left = convert_expression(json_member(expr, "left"));

  if(
    !ops.is_array() || !comparators.is_array() || as_array(ops).empty() ||
    as_array(comparators).empty())
  {
    log.error() << "Malformed Compare node" << messaget::eom;
    return nil_exprt{};
  }

  // Handle chained comparisons: a < b < c → (a < b) and (b < c)
  exprt result = nil_exprt{};
  exprt current_left = left;

  auto ops_it = as_array(ops).begin();
  auto comp_it = as_array(comparators).begin();
  for(; ops_it != as_array(ops).end(); ++ops_it, ++comp_it)
  {
    std::string op = json_string(json_member(*ops_it, "_type"));
    // `x in range(...)` with an int x is decided arithmetically below: the
    // range is not built as a list.
    std::optional<std::array<exprt, 3>> range_bounds_of_comparator;
    exprt right;
    if(
      (op == "In" || op == "NotIn") && as_array(ops).size() == 1 &&
      (current_left.type().id() == ID_signedbv ||
       current_left.type().id() == ID_integer ||
       current_left.type().id() == ID_bool))
      range_bounds_of_comparator = range_call_bounds(*comp_it);
    if(range_bounds_of_comparator.has_value())
    {
      const jsont &rargs = json_member(*comp_it, "args");
      if(as_array(rargs).size() == 3)
        emit_conditional_exception(
          equal_exprt{
            (*range_bounds_of_comparator)[2],
            from_integer(0, python_int_type())},
          "ValueError");
      right = (*range_bounds_of_comparator)[1];
    }
    else
    {
      const std::size_t before_right = pending_checks.size();
      right = convert_expression(*comp_it);
      // PLR 6.16: the left operand (and the comparisons of the chain so
      // far) are evaluated before the right
      keep_earlier_operands({&current_left, &result}, before_right);
    }

    if(current_left.is_nil() || right.is_nil())
      return nil_exprt{};

    // Instances held by reference (class-typed parameters, self, returned
    // objects) compare through the objects they point to: == / != / < ...
    // dispatch the class's dunders on the instance. Identity (is / is not)
    // and comparisons against None keep the pointers (None is NULL there).
    // On a path where such a pointer is NULL the dereference is
    // unconstrained, which over-approximates (never hides a failure).
    if(
      op != "Is" && op != "IsNot" && op != "In" && op != "NotIn" &&
      !is_python_none(current_left, symbol_table) &&
      !is_python_none(right, symbol_table))
    {
      if(is_instance_pointer(current_left.type()))
        current_left = dereference_exprt{current_left};
      if(is_instance_pointer(right.type()))
        right = dereference_exprt{right};
    }

    // PLR 3.3.1: a rich comparison of operands that may be instances: the
    // special methods by the operands' runtime classes, reflected, ==/!=
    // by identity when neither answers (instance_rich_comparison); a pair
    // of built-in values is this function's, on a one-comparison node of
    // the converted operands
    if(comparison_protocol_call != &expr)
    {
      const jsont &op_node = *ops_it;
      auto builtin = [&](const exprt &l, const exprt &r) -> exprt
      {
        json_objectt synth;
        synth["_type"] = json_stringt("Compare");
        for(const char *k :
            {"lineno", "col_offset", "end_lineno", "end_col_offset"})
          if(json_member(expr, k).is_number())
            synth[k] = json_member(expr, k);
        json_objectt lnode, rnode;
        lnode["_type"] = json_stringt("Name");
        lnode["id"] = json_stringt("__compare_operand");
        rnode = lnode;
        synth["left"] = lnode;
        json_arrayt ops_a, comps_a;
        ops_a.push_back(op_node);
        comps_a.push_back(rnode);
        synth["ops"] = ops_a;
        synth["comparators"] = comps_a;
        const jsont synth_node = synth;
        const jsont &ln = json_member(synth_node, "left");
        const jsont &rn =
          *as_array(json_member(synth_node, "comparators")).begin();
        preconverted_values[&ln] = l;
        preconverted_values[&rn] = r;
        const jsont *saved = comparison_protocol_call;
        comparison_protocol_call = &synth_node;
        exprt v = convert_compare(synth_node);
        comparison_protocol_call = saved;
        preconverted_values.erase(&ln);
        preconverted_values.erase(&rn);
        return v;
      };
      if(
        auto pc =
          instance_rich_comparison(op, current_left, right, expr, builtin))
      {
        exprt c = *pc;
        if(as_array(ops).size() > 1 && c.type().id() != ID_bool)
          c = python_truthiness(c);
        result = result.is_nil() ? c : exprt{and_exprt{result, c}};
        current_left = right;
        continue;
      }
    }

    // PLR 6.10.1, 6.10.2: the built-in types' rules (one table,
    // builtin_comparison_type_error): the TypeError of a pair the types do
    // not define, and `==` of values of different kinds (no number equals
    // a container, a str equals no tuple, ...)
    // (`x in range(...)` decided arithmetically: right is the range's stop)
    if(!range_bounds_of_comparator.has_value())
    {
      const exprt type_error =
        builtin_comparison_type_error(op, current_left, right);
      if(!type_error.is_false())
        emit_conditional_exception(type_error, "TypeError");
      if(type_error.is_true())
      {
        exprt c = side_effect_expr_nondett{bool_typet{}, get_location(expr)};
        result = result.is_nil() ? c : exprt(and_exprt{result, c});
        current_left = right;
        continue;
      }
      using K = builtin_kindt;
      // (a tuple held as a list, *args, compares with a tuple as the list
      // of the tuple's elements)
      if(op == "Eq" || op == "NotEq")
      {
        auto list_tuple = [&](const exprt &e)
        {
          return is_python_list_type(e.type()) &&
                 builtin_operand_kind(e) == K::TUPLE;
        };
        auto struct_tuple = [&](const exprt &e) {
          return is_python_tuple_type(e.type()) && e.type().id() == ID_struct;
        };
        if(list_tuple(current_left) && struct_tuple(right))
        {
          const exprt l = tuple_as_list(right);
          if(l.is_not_nil())
            right = l;
        }
        else if(list_tuple(right) && struct_tuple(current_left))
        {
          const exprt l = tuple_as_list(current_left);
          if(l.is_not_nil())
            current_left = l;
        }
      }
      const K lk = builtin_operand_kind(current_left),
              rk = builtin_operand_kind(right);
      auto family = [](K k)
      {
        return k == K::BOOL || k == K::INT || k == K::FLOAT || k == K::COMPLEX
                 ? 0
                 : static_cast<int>(k) + 1;
      };
      // (a typed str, list or dict slot may hold None as its marker, so
      // comparisons with None keep their own lowering)
      if(
        (op == "Eq" || op == "NotEq") && lk != K::UNKNOWN && rk != K::UNKNOWN &&
        lk != K::NONE && rk != K::NONE && family(lk) != family(rk))
      {
        exprt c = op == "Eq" ? exprt{false_exprt{}} : exprt{true_exprt{}};
        result = result.is_nil() ? c : exprt(and_exprt{result, c});
        current_left = right;
        continue;
      }
    }

    // PLR §6.10.1: ordering (< > <= >=) of two operands whose orderable
    // CATEGORIES differ (numeric / str / list / tuple / set / dict / None) is a
    // TypeError -- e.g. `1 < [1]`, `[1] < 1`, `1 < "a"`, `None < 1`. Placed here
    // (before the numeric/string/list comparison paths) so it fires regardless
    // of which downstream path would handle the operands. Same-category
    // comparisons proceed normally (num<num incl. int<float<bool, str<str,
    // list<list lexicographic, set<set subset); an Any/class operand is category
    // 0 and is never flagged (no false positive; a class's __lt__ is dispatched
    // below).
    // Subset order of sets held in lists (sets of strings).
    if(op == "Lt" || op == "LtE" || op == "Gt" || op == "GtE")
    {
      const exprt c = list_set_ordering(op, current_left, right);
      if(c.is_not_nil())
      {
        result = result.is_nil() ? c : exprt(and_exprt{result, c});
        current_left = right;
        continue;
      }
    }
    if(op == "Lt" || op == "LtE" || op == "Gt" || op == "GtE")
    {
      const int cl = orderable_category_of(current_left);
      const int cr = orderable_category_of(right);
      if(cl != 0 && cr != 0 && cl != cr)
      {
        emit_conditional_exception(true_exprt{}, "TypeError");
        exprt c = false_exprt{};
        result = result.is_nil() ? c : exprt(and_exprt{result, c});
        current_left = right;
        continue;
      }
    }

    // Native SMT-String back-end (Plan A): compare two SMT String values
    // directly. ==/!= lower to (= s t); ordering routes through compare_to
    // (lowered to str.< in smt2_conv). Bypasses the refined struct path.
    if(
      use_smt_string_native && (op == "Eq" || op == "NotEq" || op == "Lt" ||
                                op == "LtE" || op == "Gt" || op == "GtE"))
    {
      // Allow one side to be a python_value carrying a string (e.g. an
      // untyped class attribute): unwrap its __str slot and, for equality,
      // guard on the STR tag so a non-string value compares unequal.
      exprt L = current_left, R = right;
      exprt str_tag_pred = nil_exprt{};
      if(op == "Eq" || op == "NotEq")
      {
        if(is_python_value_type(L.type()) && R.type().id() == ID_string)
        {
          str_tag_pred = python_value_is(L, python_type_tagt::STR);
          L = python_value_str(L);
        }
        else if(is_python_value_type(R.type()) && L.type().id() == ID_string)
        {
          str_tag_pred = python_value_is(R, python_type_tagt::STR);
          R = python_value_str(R);
        }
      }
      if(L.type().id() == ID_string && R.type().id() == ID_string)
      {
        exprt c;
        if(op == "Eq")
          c = str_tag_pred.is_nil()
                ? exprt{equal_exprt{L, R}}
                : exprt{and_exprt{str_tag_pred, equal_exprt{L, R}}};
        else if(op == "NotEq")
          c = str_tag_pred.is_nil()
                ? exprt{not_exprt{equal_exprt{L, R}}}
                : exprt{or_exprt{
                    not_exprt{str_tag_pred}, not_exprt{equal_exprt{L, R}}}};
        else
        {
          const typet i32 = signedbv_typet{32};
          const irep_idt fn{ID_cprover_string_compare_to_func};
          if(symbol_table.lookup(fn) == nullptr)
          {
            std::vector<typet> ats{L.type(), R.type()};
            symbolt fs{
              fn, mathematical_function_typet(std::move(ats), i32), "python"};
            fs.base_name = id2string(fn);
            symbol_table.add(fs);
          }
          function_application_exprt app{
            symbol_table.lookup_ref(fn).symbol_expr(), {L, R}};
          app.type() = i32;
          static unsigned nscmp_ctr = 0;
          const irep_idt rid{
            "python::__smtn_cmp_" + std::to_string(nscmp_ctr++)};
          if(symbol_table.lookup(rid) == nullptr)
          {
            symbolt rs{rid, i32, "python"};
            rs.base_name = "__smtn_cmp_" + std::to_string(nscmp_ctr - 1);
            rs.is_lvalue = true;
            rs.is_state_var = true;
            symbol_table.add(rs);
          }
          const symbol_exprt cres = symbol_table.lookup_ref(rid).symbol_expr();
          pending_checks.push_back(code_frontend_assignt{cres, app});
          const exprt z = from_integer(0, i32);
          c = binary_relation_exprt{
            cres,
            op == "Lt" ? ID_lt
                       : (op == "LtE" ? ID_le : (op == "Gt" ? ID_gt : ID_ge)),
            z};
        }
        result = result.is_nil() ? c : exprt(and_exprt{result, c});
        current_left = right;
        continue;
      }
    }

    // PLR §6.10.1: chained-comparison single-evaluation.
    // If there is another comparator after this one, the
    // current right operand becomes the next left operand,
    // so materialise its side effects into a tmp before
    // using it for both this comparison and the next.
    auto peek_next = ops_it;
    ++peek_next;
    if(peek_next != as_array(ops).end())
    {
      static unsigned chain_snap_ctr = 0;
      std::string tmpn = "__chained_" + std::to_string(chain_snap_ctr++);
      std::string tmpq = qualify_name(tmpn);
      irep_idt tmpid{tmpq};
      if(symbol_table.lookup(tmpid) == nullptr)
      {
        symbolt ts{tmpid, right.type(), "python"};
        ts.base_name = tmpn;
        ts.is_lvalue = true;
        ts.is_state_var = true;
        ts.is_static_lifetime = current_function.empty();
        symbol_table.add(ts);
      }
      symbol_exprt snap = symbol_table.lookup_ref(tmpid).symbol_expr();
      pending_checks.push_back(code_frontend_assignt{snap, right});
      // Propagate string_constants tracking from the source
      // expression to the snap, so the next iteration's
      // constant-fold compare can still see the underlying
      // literal.
      if(is_python_string_type(right.type()))
      {
        std::optional<std::string> rv = extract_string_value(right);
        if(!rv.has_value() && right.id() == ID_symbol)
        {
          auto it =
            string_constants.find(to_symbol_expr(right).get_identifier());
          if(it != string_constants.end())
            rv = it->second;
        }
        if(rv.has_value())
          string_constants[snap.get_identifier()] = rv.value();
      }
      right = snap;
    }

    // Unwrap tagged-union values (skip for In/NotIn — container stays wrapped).
    // PLR §6.10.1: comparing a tagged-union value against a typed
    // value requires a tag check — the equality 'v == x' for v
    // python_value, x int, holds only when v's tag is INT AND
    // v.__int_val == x. Without the tag check the heterogeneous
    // dict iteration {"a": int_x, "b": float_y} reads
    // v.__int_val for both entries, and the int garbage in the
    // float entry's __int_val happens to equal int_x with
    // probability 2^-64.
    exprt left_tag_pred = nil_exprt{};
    exprt right_tag_pred = nil_exprt{};
    auto tag_of = [](const typet &t) -> python_type_tagt
    {
      if(
        t.id() == ID_signedbv || t.id() == ID_integer ||
        t.id() == ID_unsignedbv)
        return python_type_tagt::INT;
      if(t.id() == ID_floatbv)
        return python_type_tagt::FLOAT;
      if(t.id() == ID_bool)
        return python_type_tagt::BOOL;
      // python_string: STR
      // (caller checks via is_python_string_type)
      return python_type_tagt::INT; // fallback; caller decides
    };
    // PLR §6.10.1: ordered comparison (`<`, `<=`, `>`, `>=`)
    // of a tagged-union value against a numeric. The runtime
    // tag may be INT or FLOAT (e.g. the result of `a + b` where
    // one of a/b is a float — the binop produces a FLOAT-tagged
    // python_value). Blindly unwrapping to the other side's type
    // (`__int_val` when comparing against an int literal) reads
    // the wrong union field — for a FLOAT-tagged value the
    // `__int_val` slot is 0, so `(int_or_float_sum) <= 19`
    // collapsed to `0 <= 19` and always held. Extract numerically
    // with a tag dispatch to float (int values are cast up) and
    // compare both sides as float.
    bool ordered_op = (op == "Lt" || op == "LtE" || op == "Gt" || op == "GtE");
    // PLR §6.10.1: an ordered comparison (`<` `<=` `>` `>=`) between a
    // number and a string raises TypeError (unlike `==`, which is
    // just False). Fire only when both operands are statically
    // concrete and in different orderable categories; tagged values
    // and other types are left to the existing paths (sound).
    if(ordered_op)
    {
      auto ord_cat = [](const typet &t) -> int
      {
        if(
          t.id() == ID_signedbv || t.id() == ID_unsignedbv ||
          t.id() == ID_integer || t.id() == ID_floatbv || t.id() == ID_bool)
          return 1; // numeric
        if(is_python_string_type(t))
          return 2; // str
        return 0;   // unknown — skip
      };
      int lc = ord_cat(current_left.type());
      int rc = ord_cat(right.type());
      if(lc != 0 && rc != 0 && lc != rc)
      {
        emit_conditional_exception(true_exprt{}, "TypeError");
        return side_effect_expr_nondett{bool_typet{}, get_location(expr)};
      }
    }
    auto to_float_numeric = [&](const exprt &pv) -> exprt
    {
      // (pv.__tag == FLOAT ? pv.__float_val
      //                    : (double)pv.__int_val)
      return if_exprt{
        python_value_is(pv, python_type_tagt::FLOAT),
        python_value_float(pv),
        typecast_exprt{python_value_int(pv), double_type()}};
    };
    auto as_float = [&](const exprt &e) -> exprt
    {
      if(e.type().id() == ID_floatbv)
        return e;
      return typecast_exprt{e, double_type()};
    };
    // PLR §5.9: each operand of a comparison is evaluated ONCE. A
    // python_value operand is referenced twice below (a tag predicate plus
    // an unwrap of its payload); if the operand is a side-effecting call,
    // that re-evaluates the call, and a call that mutates shared state
    // (e.g. it `del`s/pops a by-reference list) DIVERGES between the two
    // evaluations -> a false proof. Materialise such an operand into a
    // fresh temp once, then reference the temp.
    auto materialise_side_effect = [&](exprt &e)
    {
      if(e.id() == ID_side_effect && is_python_value_type(e.type()))
      {
        static unsigned cmp_se_ctr = 0;
        const std::string nm = "__cmp_operand_" + std::to_string(cmp_se_ctr++);
        const irep_idt id{qualify_name(nm)};
        if(symbol_table.lookup(id) == nullptr)
        {
          symbolt s{id, e.type(), "python"};
          s.base_name = nm;
          s.is_lvalue = true;
          s.is_state_var = true;
          symbol_table.add(s);
        }
        const symbol_exprt sym = symbol_table.lookup_ref(id).symbol_expr();
        pending_checks.push_back(code_frontend_assignt{sym, e});
        e = sym;
      }
    };
    materialise_side_effect(current_left);
    materialise_side_effect(right);
    // PLR 6.10.1: ordering two runtime-typed values compares by their
    // runtime types (numbers by value, strs lexicographically; None, or a
    // number against a str, raises TypeError). Unwrapping both into one
    // representation below read their int payloads (2.25 < 2.5 was False).
    // A runtime-typed value against a number or a str: the same, with the
    // other operand boxed (the numeric path below read the payload as a
    // double: no TypeError for a str, ints above 2**53 rounded).
    auto number_or_str = [&](const exprt &e)
    {
      const typet &t = e.type();
      return t.id() == ID_signedbv || t.id() == ID_integer ||
             t.id() == ID_floatbv || t.id() == ID_bool ||
             is_python_string_type(t);
    };
    if(
      ordered_op && !is_python_none(current_left, symbol_table) &&
      !is_python_none(right, symbol_table) &&
      ((is_python_value_type(current_left.type()) && number_or_str(right)) ||
       (is_python_value_type(right.type()) && number_or_str(current_left))))
    {
      // Each operand is evaluated once (PLR 6.10): bound to a temporary
      // when it has a side effect, as the comparison reads it per type.
      auto box = [&](exprt &e)
      {
        if(!is_python_value_type(e.type()))
          e = wrap_value(e);
        if(!has_subexpr(e, ID_side_effect))
          return;
        static unsigned ord_ctr = 0;
        const std::string nm = "__ord_operand_" + std::to_string(ord_ctr++);
        const irep_idt id{qualify_name(nm)};
        symbolt ts{id, e.type(), "python"};
        ts.base_name = nm;
        ts.is_lvalue = true;
        ts.is_state_var = true;
        ts.is_static_lifetime = current_function.empty();
        symbol_table.add(ts);
        const symbol_exprt t = symbol_table.lookup_ref(id).symbol_expr();
        pending_checks.push_back(code_frontend_assignt{t, e});
        e = t;
      };
      box(current_left);
      box(right);
    }
    if(
      ordered_op && is_python_value_type(current_left.type()) &&
      is_python_value_type(right.type()) &&
      !is_python_none(current_left, symbol_table) &&
      !is_python_none(right, symbol_table))
    {
      emit_conditional_exception(
        or_exprt{
          python_value_is(current_left, python_type_tagt::NONE),
          python_value_is(right, python_type_tagt::NONE)},
        "TypeError");
      if(
        auto c =
          python_order_compare(op, current_left, right, get_location(expr)))
      {
        result = result.is_nil() ? *c : exprt(and_exprt{result, *c});
        current_left = right;
        continue;
      }
    }
    // PLR §6.10.1: `bool` is a subtype of `int` (`True == 1`, `False == 0`), so
    // an ordered comparison with a bool operand compares by integer value.
    // Promote a CONCRETE bool operand to int here; otherwise the relation is
    // built at bool width and the other side is cast DOWN to bool (`True < 2`
    // became `True < bool(2)==True` → False). A python_value (Any) bool is left
    // to the tag-dispatch path below. Ordered ops only (Eq/NotEq already work
    // via the tag path; `is`/`in` are identity/membership, not value order).
    if(ordered_op)
    {
      if(
        current_left.type().id() == ID_bool ||
        current_left.type().id() == ID_c_bool)
        current_left = typecast_exprt{current_left, python_int_type()};
      if(right.type().id() == ID_bool || right.type().id() == ID_c_bool)
        right = typecast_exprt{right, python_int_type()};
    }
    if(
      ordered_op && !is_python_none(current_left, symbol_table) &&
      !is_python_none(right, symbol_table) &&
      is_python_value_type(current_left.type()) !=
        is_python_value_type(right.type()))
    {
      bool left_is_pv = is_python_value_type(current_left.type());
      const exprt &other = left_is_pv ? right : current_left;
      const typet &ot = other.type();
      bool other_numeric = ot.id() == ID_signedbv || ot.id() == ID_integer ||
                           ot.id() == ID_floatbv || ot.id() == ID_bool;
      if(other_numeric)
      {
        // PLR §6.10.1: ordering a number against None raises TypeError.
        // A python_value operand may carry the NONE tag at runtime (e.g.
        // a value returned via a function fall-through / `return None`
        // into a widened int|None slot -- the missing-return_* cluster).
        // to_float_numeric would read its __int_val (the None SENTINEL)
        // and compare numerically -- a false proof. Emit a runtime
        // TypeError obligation guarded on the tag being NONE: sound (the
        // None path raises), catchable (PLR §8.4), and FALSE when the
        // value is not None, so no false positive on the numeric path.
        const exprt &pv = left_is_pv ? current_left : right;
        emit_conditional_exception(
          python_value_is(pv, python_type_tagt::NONE), "TypeError");
        if(left_is_pv)
        {
          current_left = to_float_numeric(current_left);
          right = as_float(right);
        }
        else
        {
          right = to_float_numeric(right);
          current_left = as_float(current_left);
        }
      }
    }

    // PLR 6.10.1: numbers compare by value across int, bool and float
    // (True == 1, 2.0 == 2). A runtime-typed value against a number: equal
    // iff it holds a number of the same value. (The tag-exact path below
    // made `pv(1) == True` false.)
    if(
      (op == "Eq" || op == "NotEq") &&
      (is_python_value_type(current_left.type()) !=
       is_python_value_type(right.type())))
    {
      const bool pv_left = is_python_value_type(current_left.type());
      const exprt &pv = pv_left ? current_left : right;
      const exprt &num = pv_left ? right : current_left;
      const irep_idt nid = num.type().id();
      if(
        !is_python_none(num, symbol_table) &&
        (nid == ID_signedbv || nid == ID_integer || nid == ID_bool ||
         nid == ID_floatbv))
      {
        const exprt is_int = python_value_is(pv, python_type_tagt::INT);
        const exprt is_bool = python_value_is(pv, python_type_tagt::BOOL);
        const exprt is_float = python_value_is(pv, python_type_tagt::FLOAT);
        const typet it = python_int_type();
        const exprt pv_bool_int = if_exprt{
          typecast_exprt{python_value_bool(pv), bool_typet{}},
          from_integer(1, it),
          from_integer(0, it)};
        const exprt pv_int =
          typecast_exprt::conditional_cast(python_value_int(pv), it);
        exprt eq;
        if(nid == ID_floatbv)
        {
          const exprt f = typecast_exprt::conditional_cast(num, double_type());
          eq = or_exprt{
            and_exprt{
              is_float, ieee_float_equal_exprt{python_value_float(pv), f}},
            or_exprt{
              and_exprt{
                is_int,
                ieee_float_equal_exprt{
                  typecast_exprt{pv_int, double_type()}, f}},
              and_exprt{
                is_bool,
                ieee_float_equal_exprt{
                  typecast_exprt{pv_bool_int, double_type()}, f}}}};
        }
        else
        {
          const exprt n =
            nid == ID_bool
              ? exprt{if_exprt{num, from_integer(1, it), from_integer(0, it)}}
              : typecast_exprt::conditional_cast(num, it);
          // A float equals an int only if it is exactly that integer; the
          // conversion back must round-trip (|n| < 2^53 is exact).
          const exprt nf = typecast_exprt{n, double_type()};
          const exprt exact = and_exprt{
            binary_relation_exprt{
              n, ID_le, from_integer(mp_integer{1} << 53, it)},
            binary_relation_exprt{
              n, ID_ge, from_integer(-(mp_integer{1} << 53), it)}};
          eq = or_exprt{
            and_exprt{is_int, equal_exprt{pv_int, n}},
            or_exprt{
              and_exprt{is_bool, equal_exprt{pv_bool_int, n}},
              and_exprt{
                is_float,
                and_exprt{
                  exact, ieee_float_equal_exprt{python_value_float(pv), nf}}}}};
        }
        exprt cmp_num = op == "Eq" ? eq : exprt{not_exprt{eq}};
        result = result.is_nil() ? cmp_num : exprt{and_exprt{result, cmp_num}};
        current_left = right;
        continue;
      }
    }

    if(
      op != "In" && op != "NotIn" && op != "Is" && op != "IsNot" &&
      !is_python_none(current_left, symbol_table) &&
      !is_python_none(right, symbol_table) &&
      !((op == "Eq" || op == "NotEq") &&
        is_python_value_type(current_left.type()) &&
        is_python_value_type(right.type())) &&
      // A tagged value and a tuple: compared below (container_slot_equal),
      // not read as a tuple of the other's length.
      !((op == "Eq" || op == "NotEq") &&
        ((is_python_value_type(current_left.type()) &&
          is_python_tuple_type(right.type())) ||
         (is_python_tuple_type(current_left.type()) &&
          is_python_value_type(right.type())))))
    {
      if(is_python_value_type(current_left.type()))
      {
        // Build tag predicate before unwrap mutates current_left.
        if(op == "Eq" || op == "NotEq")
        {
          if(is_python_string_type(right.type()))
            left_tag_pred =
              python_value_is(current_left, python_type_tagt::STR);
          else if(
            right.type().id() == ID_signedbv || right.type().id() == ID_integer)
            left_tag_pred =
              python_value_is(current_left, python_type_tagt::INT);
          else if(right.type().id() == ID_floatbv)
            left_tag_pred =
              python_value_is(current_left, python_type_tagt::FLOAT);
          else if(right.type().id() == ID_bool)
            left_tag_pred =
              python_value_is(current_left, python_type_tagt::BOOL);
          else if(is_python_list_type(right.type()))
            left_tag_pred =
              python_value_is(current_left, python_type_tagt::LIST);
          else if(is_python_dict_type(right.type()))
            left_tag_pred =
              python_value_is(current_left, python_type_tagt::DICT);
        }
        current_left =
          unwrap_value(current_left, boxed_layout_of(right.type()));
      }
      if(is_python_value_type(right.type()))
      {
        if(op == "Eq" || op == "NotEq")
        {
          if(is_python_string_type(current_left.type()))
            right_tag_pred = python_value_is(right, python_type_tagt::STR);
          else if(
            current_left.type().id() == ID_signedbv ||
            current_left.type().id() == ID_integer)
            right_tag_pred = python_value_is(right, python_type_tagt::INT);
          else if(current_left.type().id() == ID_floatbv)
            right_tag_pred = python_value_is(right, python_type_tagt::FLOAT);
          else if(current_left.type().id() == ID_bool)
            right_tag_pred = python_value_is(right, python_type_tagt::BOOL);
          else if(is_python_list_type(current_left.type()))
            right_tag_pred = python_value_is(right, python_type_tagt::LIST);
          else if(is_python_dict_type(current_left.type()))
            right_tag_pred = python_value_is(right, python_type_tagt::DICT);
        }
        right = unwrap_value(right, boxed_layout_of(current_left.type()));
      }
    }
    else if(
      is_python_value_type(current_left.type()) &&
      !is_python_value_type(right.type()))
    {
      // For "x in c": the needle must be unwrapped to c's ELEMENT
      // type, never to c's own type — unwrapping a STR-tagged value
      // "to a list" dereferences __list_ptr (garbage for a string)
      // and refuted membership of any string that flowed through an
      // untyped parameter. For string-element and value-element
      // containers keep the needle WRAPPED: the membership scans
      // dispatch on the runtime tag (value_equal /
      // python_value_structural_eq) and compare content correctly.
      if(op == "In" || op == "NotIn")
      {
        std::optional<typet> elem_target;
        if(is_python_tuple_type(right.type()))
        {
          // A tuple's elements are its components: a common type when they
          // all have one (`("x", "y")`), else no unwrap (each element is
          // compared with the tagged needle).
          const auto &comps = to_struct_type(right.type()).components();
          bool same = !comps.empty();
          for(const auto &c : comps)
            same = same && c.type() == comps.front().type();
          if(same)
          {
            const typet &et = comps.front().type();
            if(
              !is_python_string_type(et) && !is_python_value_type(et) &&
              et.id() != ID_struct && et.id() != ID_struct_tag)
              elem_target = et;
          }
        }
        // A set is a bitmap of ints (a struct tag, no data array): the
        // needle stays tagged; the bitmap test below reads it by its tag.
        else if(is_python_list_type(right.type()))
        {
          const auto &st = to_struct_type(right.type());
          if(
            st.components().size() >= 2 &&
            st.components()[1].type().id() == ID_array)
          {
            const typet &et =
              to_array_type(st.components()[1].type()).element_type();
            if(
              !is_python_string_type(et) && !is_python_value_type(et) &&
              et.id() != ID_struct && et.id() != ID_struct_tag)
              elem_target = et;
          }
        }
        else if(is_python_string_type(right.type()))
          elem_target = python_string_type();
        // A numeric element type: the needle stays tagged and each element
        // is compared by value (build_elem_match: value_equal), since
        // unwrapping read the int field of a float needle (`0.5 in [0, 1]`
        // was True, a false proof).
        const bool numeric_elem =
          elem_target.has_value() &&
          (elem_target->id() == ID_signedbv ||
           elem_target->id() == ID_integer || elem_target->id() == ID_floatbv ||
           elem_target->id() == ID_bool);
        if(
          elem_target.has_value() && !numeric_elem &&
          !is_python_none(current_left, symbol_table))
          current_left = unwrap_value(current_left, elem_target.value());
      }
      else if(!((op == "Eq" || op == "NotEq") &&
                is_python_tuple_type(right.type())))
        current_left = unwrap_value(current_left, right.type());
    }
    (void)tag_of; // unused for now; reserved for future cross-type compares

    // Reference-list equality (--python-ref-mutables): a list whose elements
    // are python_value REFERENCES must NOT be compared with the bitwise struct
    // equality the default path falls through to -- that compares element heap
    // POINTERS, so two distinct lists holding equal values compare unequal,
    // which (critically) lets `!=` be wrongly PROVED (a false proof). Compare
    // element-by-element soundly and cheaply (no deref, no recursion):
    //   element_eq = (bitwise-equal) OR (element is a ref-tag AND nondet)
    // i.e. equal bits => truly equal (same scalar, or same object); for a
    // distinct reference we don't know (deep structural compare is
    // intractable, §12) so we return nondet -- neither == nor != is proved.
    // Scalars stay precise (bitwise differs => unequal, not a ref => no nondet).
    if(
      ref_mutables && (op == "Eq" || op == "NotEq") &&
      is_python_list_type(current_left.type()) &&
      is_python_list_type(right.type()))
    {
      const auto &lst = to_struct_type(current_left.type());
      const auto &rst = to_struct_type(right.type());
      const auto &lda_t = to_array_type(lst.components()[1].type());
      const auto &rda_t = to_array_type(rst.components()[1].type());
      if(
        is_python_value_type(lda_t.element_type()) &&
        is_python_value_type(rda_t.element_type()))
      {
        auto fresh_nd = [&]() -> exprt
        {
          static unsigned ctr = 0;
          const std::string nm = "__reflist_eq_nd_" + std::to_string(ctr++);
          const irep_idt id{qualify_name(nm)};
          if(symbol_table.lookup(id) == nullptr)
          {
            symbolt s{id, bool_typet{}, "python"};
            s.base_name = nm;
            s.is_lvalue = true;
            s.is_state_var = true;
            symbol_table.add(s);
          }
          return symbol_table.lookup_ref(id).symbol_expr();
        };
        const member_exprt llen{current_left, "length", signedbv_typet{64}};
        const member_exprt rlen{right, "length", signedbv_typet{64}};
        const member_exprt lda{current_left, "data", lda_t};
        const member_exprt rda{right, "data", rda_t};
        exprt all = equal_exprt{llen, rlen};
        for(std::size_t i = 0; i < PYTHON_MAX_LIST_LENGTH; i++)
        {
          const exprt idx = from_integer(i, signedbv_typet{64});
          const exprt in_range = binary_relation_exprt{idx, ID_lt, llen};
          const exprt le = index_exprt{lda, idx};
          const exprt re = index_exprt{rda, idx};
          const exprt is_ref = or_exprt{
            python_value_is(le, python_type_tagt::LIST),
            or_exprt{
              python_value_is(le, python_type_tagt::DICT),
              python_value_is(le, python_type_tagt::SET)}};
          const exprt el_eq =
            or_exprt{equal_exprt{le, re}, and_exprt{is_ref, fresh_nd()}};
          all = and_exprt{std::move(all), or_exprt{not_exprt{in_range}, el_eq}};
        }
        if(op == "Eq")
          return all;
        return not_exprt{std::move(all)};
      }
    }

    // General same-type list equality (PLR §6.10.1): a plain equal_exprt on two
    // list structs compares the ENTIRE fixed-size `data` array (all
    // PYTHON_MAX_LIST_LENGTH slots), not just the first `length` elements. Two
    // lists that are equal in Python but differ BEYOND their logical length
    // (e.g. `list(enumerate(xs))` leaves OOB reads of xs beyond length, whereas
    // the literal `[(0,7),..]` pads with zeros) would then compare unequal --
    // letting `!=` be wrongly PROVED (a false proof found by the mutation-
    // oracle via list(zip)/list(enumerate)). Compare length-bounded instead:
    //   len(L) == len(R) ∧ ∀i<len. L.data[i] == R.data[i]
    // Only for the same-type case (different element types are handled by the
    // dedicated bridge below); the ref_mutables python_value-element case was
    // already handled above.
    // PLR 3.2: a set of small ints held as a bitmap and a set held in a
    // list are equal when they have the same elements. (They had no
    // comparison: `set(xs) != {1, 3}` verified for xs = [3, 1] of tagged
    // values, a false proof.)
    if(op == "Eq" || op == "NotEq")
    {
      const bool lb = is_python_set_type(current_left.type()) &&
                      may_be_list_backed_set(right);
      const bool rb = is_python_set_type(right.type()) &&
                      may_be_list_backed_set(current_left);
      if(lb || rb)
      {
        const exprt equal = bitmap_set_equals_list_set(
          lb ? current_left : right, lb ? right : current_left);
        return op == "Eq" ? equal : exprt{not_exprt{equal}};
      }
    }
    // Sets held in lists are equal when they have the same elements, in any
    // order (PLR §3.2).
    if(
      (op == "Eq" || op == "NotEq") &&
      is_python_list_type(current_left.type()) &&
      is_python_list_type(right.type()) &&
      (may_be_list_backed_set(current_left) || may_be_list_backed_set(right)))
    {
      // A set never equals a list: a display, or a variable holding one
      // (other values of the list type may be views, which compare as sets).
      auto list_display = [this](const exprt &e)
      { return known_container_kind(e) == "list"; };
      if(list_display(current_left) || list_display(right))
        return op == "Eq" ? exprt{false_exprt{}} : exprt{true_exprt{}};
      const exprt equal = list_set_equal(current_left, right);
      return op == "Eq" ? equal : exprt{not_exprt{equal}};
    }
    if(
      (op == "Eq" || op == "NotEq") &&
      is_python_list_type(current_left.type()) &&
      is_python_list_type(right.type()) && current_left.type() == right.type())
    {
      const auto &lst = to_struct_type(current_left.type());
      const auto &lda_t = to_array_type(lst.components()[1].type());
      const typet &el_t = lda_t.element_type();
      const member_exprt llen{current_left, "length", signedbv_typet{64}};
      const member_exprt rlen{right, "length", signedbv_typet{64}};
      const member_exprt lda{current_left, "data", lda_t};
      const member_exprt rda{right, "data", lda_t};
      exprt all = equal_exprt{llen, rlen};
      for(std::size_t i = 0; i < PYTHON_MAX_LIST_LENGTH; i++)
      {
        const exprt idx = from_integer(i, signedbv_typet{64});
        const exprt in_range = binary_relation_exprt{idx, ID_lt, llen};
        const exprt l_el = index_exprt{lda, idx};
        const exprt r_el = index_exprt{rda, idx};
        exprt el_eq;
        if(is_python_string_handle_type(el_t))
        {
          // HANDLE elements compare by their strtab DENOTATION (String
          // equality) -- comparing handle bits wrongly proved `!=` for
          // equal strings allocated separately.
          el_eq = equal_exprt{
            python_string_handle_denotation(l_el),
            python_string_handle_denotation(r_el)};
        }
        else if(is_python_string_type(el_t))
        {
          // String elements compare by CONTENT, not (length, data_ptr) --
          // a runtime-built "a" and a literal "a" have different pointers.
          exprt sm = emit_string_bool_function(
            ID_cprover_string_equal_func,
            l_el,
            r_el,
            symbol_table,
            pending_checks);
          if(sm.type() != bool_typet{})
            sm = typecast_exprt{std::move(sm), bool_typet{}};
          el_eq = std::move(sm);
        }
        else if(el_t.id() == ID_floatbv)
          el_eq = ieee_float_equal_exprt{l_el, r_el};
        else if(is_python_value_type(el_t))
          // Heterogeneous (python_value) elements: compare tag-aware and
          // structurally. A plain equal_exprt compares the union bits / heap
          // pointers -- so a python_value holding a tuple (currently boxed via
          // the CLASS fallback: no TUPLE tag) compares unequal to an equal
          // tuple built elsewhere, wrongly PROVING `!=`. structural_eq compares
          // scalars precisely, strings by content, and falls back to a sound
          // nondet for pointer-backed tags (CLASS/DICT/SET/tuple), so equal-
          // valued distinct references are never proved unequal.
          // (python-frontend-tuple-tag-plan.md, P1 sound floor.)
          el_eq = python_value_structural_eq(l_el, r_el, 3);
        else
          el_eq = equal_exprt{l_el, r_el};
        all = and_exprt{std::move(all), or_exprt{not_exprt{in_range}, el_eq}};
      }
      if(op == "Eq")
        return all;
      return not_exprt{std::move(all)};
    }

    // The operands before the promotion below (for the exact int/float
    // comparison after it).
    const exprt left_unpromoted = current_left;
    const exprt right_unpromoted = right;
    // PLR 6.10.1: two dicts are equal when they hold the same keys with
    // equal values, in any order; two tuples when their elements are
    // (container_slot_equal: a list inside compares up to its length, a
    // tagged value by value). Before the promotion, which converts one
    // operand to the other's type (a display of lists into tagged values).
    // A tagged value and a tuple likewise: the promotion read the tagged
    // value as a tuple of the other's length, some tuple when the lengths
    // differ (`t != (1, 2)` for a boxed (1,) was open).
    auto tuple_or_tagged = [](const typet &t)
    { return is_python_tuple_type(t) || is_python_value_type(t); };
    if(
      (op == "Eq" || op == "NotEq") &&
      ((is_python_dict_type(current_left.type()) &&
        is_python_dict_type(right.type())) ||
       (tuple_or_tagged(current_left.type()) && tuple_or_tagged(right.type()) &&
        (is_python_tuple_type(current_left.type()) ||
         is_python_tuple_type(right.type())))))
    {
      const exprt eq = container_slot_equal(current_left, right);
      return op == "Eq" ? eq : exprt{not_exprt{eq}};
    }
    // Type promotion for comparisons (skip for In/NotIn/Is/IsNot,
    // and for cross-type list ordering — handled in dedicated
    // list-lex-compare branch below).
    bool list_list_ordering =
      is_python_list_type(current_left.type()) &&
      is_python_list_type(right.type()) &&
      (op == "Lt" || op == "LtE" || op == "Gt" || op == "GtE");
    if(
      current_left.type() != right.type() && op != "In" && op != "NotIn" &&
      op != "Is" && op != "IsNot" && !list_list_ordering)
    {
      // Complex promotion: promote numeric to complex(val, 0.0)
      auto is_complex = [](const typet &t)
      {
        return t.id() == ID_struct &&
               to_struct_type(t).get_tag() == "python_complex";
      };
      if(
        is_complex(current_left.type()) && !is_complex(right.type()) &&
        !is_python_string_type(right.type()))
      {
        exprt r_float = right;
        if(right.type().id() != ID_floatbv)
          r_float = safe_typecast(right, double_type());
        struct_typet ct{
          {struct_typet::componentt{"real", double_type()},
           struct_typet::componentt{"imag", double_type()}}};
        ct.set_tag("python_complex");
        right = struct_exprt{{r_float, safe_zero(double_type())}, ct};
      }
      else if(
        is_complex(right.type()) && !is_complex(current_left.type()) &&
        !is_python_string_type(current_left.type()))
      {
        exprt l_float = current_left;
        if(current_left.type().id() != ID_floatbv)
          l_float = safe_typecast(current_left, double_type());
        struct_typet ct{
          {struct_typet::componentt{"real", double_type()},
           struct_typet::componentt{"imag", double_type()}}};
        ct.set_tag("python_complex");
        current_left = struct_exprt{{l_float, safe_zero(double_type())}, ct};
      }
      // PLR §6.10.1: string vs numeric → never equal
      else if(
        (is_python_string_type(current_left.type()) !=
         is_python_string_type(right.type())) &&
        !is_python_value_type(current_left.type()) &&
        !is_python_value_type(right.type()))
      {
        if(is_python_string_type(current_left.type()))
          right = python_string_literal("__NEVER_EQUAL__");
        else
          current_left = python_string_literal("__NEVER_EQUAL__");
      }
      // PLR §6.10.1: lists with different element types compare
      // structurally — equal iff same length and corresponding
      // elements compare equal. We can't fall through to a plain
      // equal_exprt because boolbv would crash on incompatible
      // widths (e.g. python_value vs int64). Build the comparison
      // explicitly:
      //   len(L) == len(R) ∧ ∀i<len. L.data[i] == R.data[i]
      // unwrapping python_value as needed.
      else if(
        is_python_list_type(current_left.type()) &&
        is_python_list_type(right.type()) &&
        current_left.type() != right.type() && (op == "Eq" || op == "NotEq"))
      {
        const auto &lt = to_struct_type(current_left.type());
        const auto &rt = to_struct_type(right.type());
        const auto &ldata = to_array_type(lt.components()[1].type());
        const auto &rdata = to_array_type(rt.components()[1].type());
        const typet &le = ldata.element_type();
        const typet &re = rdata.element_type();
        // Only handle the case where the two element types are
        // bridgeable: both numeric (int/int, int/float, value/int,
        // value/float). Truly incompatible (e.g. list[list] vs
        // list[int]) still gets the never-equal trick.
        bool can_bridge = false;
        // bool is int-compatible (bool subset of int in Python), so a
        // list[bool] element bridges numerically with int/float/python_value
        // -- e.g. `[0] == [False]` (list[int] vs list[bool]). Without ID_bool
        // here, can_bridge was false and the comparison fell to the never-equal
        // trick -> `[0] != [False]` false-proved (found by the mutation-oracle).
        bool le_num = le.id() == ID_signedbv || le.id() == ID_floatbv ||
                      le.id() == ID_bool || is_python_value_type(le);
        bool re_num = re.id() == ID_signedbv || re.id() == ID_floatbv ||
                      re.id() == ID_bool || is_python_value_type(re);
        if(le_num && re_num)
          can_bridge = true;
        // A list of tagged values and a list of any other element type
        // (tuples, lists): its elements compared as tagged values. The
        // never-equal fallback below proved `!=` for [(2, 1)] held as tagged
        // values against the display [(2, 1)] (a false proof).
        if(is_python_value_type(le) || is_python_value_type(re))
          can_bridge = true;
        // Both python_string is also handled here.
        if(is_python_string_type(le) && is_python_string_type(re))
          can_bridge = true;
        // python_value vs string and vice versa: bridge by
        // unwrapping the value to string.
        if(
          (is_python_value_type(le) && is_python_string_type(re)) ||
          (is_python_string_type(le) && is_python_value_type(re)))
          can_bridge = true;
        // PLR §6.10.1: empty list[X] == empty list[Y] regardless
        // of element types (CPython's list equality compares
        // element-by-element only for matching positions; if
        // both lengths are 0, neither side has elements to
        // compare, so they're equal). Detect via constant length
        // operand on either side.
        if(!can_bridge)
        {
          auto static_len_zero = [](const exprt &lst)
          {
            if(
              lst.id() != ID_struct || lst.operands().empty() ||
              !lst.operands()[0].is_constant())
              return false;
            mp_integer iv;
            if(to_integer(to_constant_expr(lst.operands()[0]), iv))
              return false;
            return iv == 0;
          };
          if(static_len_zero(current_left) || static_len_zero(right))
          {
            // Reduce to length-only comparison.
            exprt eq_expr = equal_exprt{
              member_exprt{current_left, "length", signedbv_typet{64}},
              member_exprt{right, "length", signedbv_typet{64}}};
            if(op == "Eq")
              return eq_expr;
            return not_exprt{eq_expr};
          }
        }
        if(can_bridge)
        {
          member_exprt llen{current_left, "length", signedbv_typet{64}};
          member_exprt rlen{right, "length", signedbv_typet{64}};
          member_exprt lda{current_left, "data", ldata};
          member_exprt rda{right, "data", rdata};
          // Pick a target element type: prefer the more specific
          // (non-python_value) one; else float over int.
          typet target = le;
          if(is_python_value_type(le) && !is_python_value_type(re))
            target = re;
          else if(is_python_value_type(re) && !is_python_value_type(le))
            target = le;
          else if(is_python_string_type(le))
            target = le;
          else if(is_python_string_type(re))
            target = re;
          else if(le.id() == ID_floatbv)
            target = le;
          else if(re.id() == ID_floatbv)
            target = re;
          // ONE spelling of the per-index element equality, shared
          // by the bounded fold and the quantified closed form.
          auto build_elem_eq = [&](const exprt &idx) -> exprt
          {
            exprt l_el = index_exprt{lda, idx, le};
            exprt r_el = index_exprt{rda, idx, re};
            // One side runtime-typed: compare by runtime value (the unwrap
            // below reads the target's payload field whatever the tag is,
            // so `["a", 0] == [0, 0]` held).
            if(is_python_value_type(le) != is_python_value_type(re))
            {
              if(!is_python_value_type(l_el.type()))
                l_el = wrap_value(l_el);
              if(!is_python_value_type(r_el.type()))
                r_el = wrap_value(r_el);
              return python_value_structural_eq(l_el, r_el, 2);
            }

            if(is_python_value_type(le) && !is_python_value_type(target))
              l_el = unwrap_value(l_el, target);
            else if(l_el.type() != target)
              l_el = safe_typecast(l_el, target);
            if(is_python_value_type(re) && !is_python_value_type(target))
              r_el = unwrap_value(r_el, target);
            else if(r_el.type() != target)
              r_el = safe_typecast(r_el, target);
            exprt el_eq;
            if(target.id() == ID_floatbv)
              el_eq = ieee_float_equal_exprt{l_el, r_el};
            else if(is_python_string_type(target))
            {
              // PLR §6.10.1: compare string CONTENTS via the
              // string solver, not pointer equality. Plain
              // equal_exprt on python_string structs would
              // compare (length, data_ptr) where data_ptrs
              // typically differ between literals and
              // runtime-built strings.
              exprt sm = emit_string_bool_function(
                ID_cprover_string_equal_func,
                l_el,
                r_el,
                symbol_table,
                pending_checks);
              if(sm.type() != bool_typet{})
                sm = typecast_exprt{std::move(sm), bool_typet{}};
              el_eq = std::move(sm);
            }
            else
              el_eq = equal_exprt{l_el, r_el};
            return el_eq;
          };

          exprt all_equal = equal_exprt{llen, rlen};

          // Closed-form list equality (comprehension-closedform
          // plan, Tier 3; --python-smt-containers):
          // xs == ys is len(xs) == len(ys) and forall j in
          // [0,len): xs[j] == ys[j] (PLR 6.10.1 sequence
          // comparison) -- EXACT at any symbolic length; the
          // bounded fold below covers 64 slots. Same empirical
          // purity gate as membership: the element equality must
          // build WITHOUT emitting auxiliary statements
          // (refined-strings content equality does; native-strings
          // and scalar equalities are pure terms).
          bool quantified_eq = false;
          if(python_smt_containers_flag())
          {
            const std::size_t pc_before = pending_checks.size();
            symbol_exprt qj = fresh_bound_index("__eq_j_");
            exprt q_el_eq = build_elem_eq(qj);
            if(
              pending_checks.size() == pc_before && !q_el_eq.is_nil() &&
              quantifier_safe_term(q_el_eq))
            {
              all_equal = and_exprt{
                std::move(all_equal),
                forall_in_range(qj, llen, std::move(q_el_eq))};
              quantified_eq = true;
            }
            else
              pending_checks.erase(
                pending_checks.begin() + pc_before, pending_checks.end());
          }
          if(!quantified_eq)
          {
            for(std::size_t i = 0; i < PYTHON_MAX_LIST_LENGTH; i++)
            {
              exprt idx = from_integer(i, signedbv_typet{64});
              exprt in_range = binary_relation_exprt{idx, ID_lt, llen};
              exprt el_eq = build_elem_eq(idx);
              // out-of-range index trivially holds
              all_equal =
                and_exprt{all_equal, or_exprt{not_exprt{in_range}, el_eq}};
            }
          }
          // Tunnel the bridged comparison through the rest of the
          // pipeline by replacing both operands with concrete
          // booleans of the same content.
          // Tunnel the bridged element-equality back through the pipeline so
          // the python_value tag-guard stage (done_cmp) still applies -- needed
          // when this branch is reached after unwrapping a python_value operand
          // (e.g. `None == []`, where the NONE tag must make it unequal).
          // Set current_left = all_equal for BOTH ops and let the pipeline's op
          // differentiate: Eq -> `all_equal == true` = all_equal; NotEq ->
          // `all_equal != true` = not(all_equal). (Setting not(all_equal) for
          // NotEq here DOUBLE-NEGATED via the second `!= true`, so `a != b`
          // returned `a == b` -- a false proof found by the mutation-oracle.)
          current_left = std::move(all_equal);
          right = true_exprt{};
        }
        else
        {
          // le/re are not scalar-bridgeable. Two sub-cases:
          //  (1) genuinely different Python categories (e.g. a list[int]
          //      element vs a list[list] element) -> Python compares the
          //      mismatched positions unequal, so the lists can never be equal:
          //      the NEVER_EQUAL trick is correct.
          //  (2) the SAME aggregate category (both tuple / both list / both
          //      dict / both set) that differ only in cbmc STRUCT type -- e.g.
          //      `list(enumerate(xs))`/`list(zip(a,b))` build
          //      list<tuple<python_int,elem>> whereas the literal `[(0,7),..]`
          //      has a different tuple/data cbmc type. These lists CAN be equal
          //      in Python, so NEVER_EQUAL would be a FALSE PROOF (found by the
          //      mutation-oracle). Fall back to a SOUND result: definitely
          //      unequal when the lengths differ, else nondet. (A precise
          //      structural recursion into the nested elements is future work.)
          const bool same_aggregate =
            (is_python_tuple_type(le) && is_python_tuple_type(re)) ||
            (is_python_list_type(le) && is_python_list_type(re)) ||
            (is_python_dict_type(le) && is_python_dict_type(re)) ||
            (is_python_set_type(le) && is_python_set_type(re));
          if(same_aggregate)
          {
            static unsigned nd_ctr = 0;
            const std::string nm =
              "__list_agg_eq_nd_" + std::to_string(nd_ctr++);
            const irep_idt id{qualify_name(nm)};
            if(symbol_table.lookup(id) == nullptr)
            {
              symbolt s{id, bool_typet{}, "python"};
              s.base_name = nm;
              s.is_lvalue = true;
              s.is_state_var = true;
              symbol_table.add(s);
            }
            symbol_exprt nd = symbol_table.lookup_ref(id).symbol_expr();
            pending_checks.push_back(code_frontend_assignt{
              nd, side_effect_expr_nondett{bool_typet{}, source_locationt{}}});
            member_exprt llen{current_left, "length", signedbv_typet{64}};
            member_exprt rlen{right, "length", signedbv_typet{64}};
            // length-mismatch => definitely unequal; else nondet (sound).
            current_left = and_exprt{equal_exprt{llen, rlen}, std::move(nd)};
            right = true_exprt{};
          }
          else
          {
            // Fallback: structurally incompatible → never equal
            current_left = python_string_literal("__NEVER_EQUAL__");
            right = python_string_literal("__NOT_EQUAL_TO_THIS__");
          }
        }
      }
      // PLR §6.10.1: list vs non-list (excluding python_value tagged
      // unions, where the comparison stays dynamic) → never equal.
      else if(
        (is_python_list_type(current_left.type()) !=
         is_python_list_type(right.type())) &&
        !is_python_value_type(current_left.type()) &&
        !is_python_value_type(right.type()))
      {
        current_left = python_string_literal("__NEVER_EQUAL__");
        right = python_string_literal("__NOT_EQUAL_TO_THIS__");
      }
      else if(current_left.type().id() == ID_floatbv)
      {
        // If right is an int constant, convert it exactly to float
        if(right.is_constant() && right.type().id() == ID_signedbv)
          right = safe_typecast(right, current_left.type());
        else
          right = safe_typecast(right, current_left.type());
      }
      else if(right.type().id() == ID_floatbv)
      {
        // If left is an int constant, convert it exactly to float
        if(
          current_left.is_constant() && current_left.type().id() == ID_signedbv)
          current_left = safe_typecast(current_left, right.type());
        // If left is numeric and right is a float constant representable
        // as int, cast to int for exact comparison
        else if(
          right.is_constant() && (current_left.type().id() == ID_signedbv ||
                                  current_left.type().id() == ID_integer))
        {
          ieee_floatt fv{
            ieee_float_spect::double_precision(),
            ieee_floatt::rounding_modet::ROUND_TO_EVEN};
          fv.from_expr(to_constant_expr(right));
          mp_integer iv = fv.to_integer();
          ieee_floatt check{
            ieee_float_spect::double_precision(),
            ieee_floatt::rounding_modet::ROUND_TO_EVEN};
          check.from_integer(iv);
          if(fv == check)
            right = from_integer(iv, current_left.type());
          else
            current_left = safe_typecast(current_left, right.type());
        }
        else
          current_left = safe_typecast(current_left, right.type());
      }
      else if(
        is_python_value_type(current_left.type()) &&
        !is_python_value_type(right.type()))
        // Unwrap tagged union to match concrete type
        current_left = unwrap_value(current_left, right.type());
      else if(
        is_python_value_type(right.type()) &&
        !is_python_value_type(current_left.type()))
        right = unwrap_value(right, current_left.type());
      else
        // General case: cast right to left's type
        right = safe_typecast(right, current_left.type());
    }

    exprt cmp;
    // An int (or bool) and a float, compared exactly (PLR 6.10.1: the
    // values, not a rounding of the int to a float; 2**53 + 1 > 2.0**53).
    {
      const auto is_int = [](const typet &t)
      {
        return t.id() == ID_signedbv || t.id() == ID_unsignedbv ||
               t.id() == ID_bool || t.id() == ID_integer;
      };
      const exprt &lu = left_unpromoted;
      const exprt &ru = right_unpromoted;
      const bool int_float =
        (is_int(lu.type()) && ru.type().id() == ID_floatbv) ||
        (lu.type().id() == ID_floatbv && is_int(ru.type()));
      // Tuples (lexicographic, PLR 6.10.1), also of different lengths and
      // element types, which the promotion above casts to each other.
      if(
        is_python_tuple_type(lu.type()) && is_python_tuple_type(ru.type()) &&
        (op == "Lt" || op == "LtE" || op == "Gt" || op == "GtE"))
        if(auto r = python_order_compare(op, lu, ru, get_location(expr)))
        {
          cmp = *r;
          goto done_cmp;
        }
      // Two tuples of different element types: element by element (the
      // promotion above casts one to the other's type, a list element
      // to a tagged one giving some value).
      if(
        is_python_tuple_type(lu.type()) && is_python_tuple_type(ru.type()) &&
        lu.type() != ru.type() && (op == "Eq" || op == "NotEq"))
        if(auto e = python_order_equal(lu, ru))
        {
          cmp = op == "Eq" ? *e : exprt{not_exprt{*e}};
          goto done_cmp;
        }
      if(int_float)
      {
        if(op == "Eq" || op == "NotEq")
        {
          if(auto e = python_order_equal(lu, ru))
          {
            // Not the NaN identity case: an int is never a NaN.
            cmp = op == "Eq" ? *e : exprt{not_exprt{*e}};
            goto done_cmp;
          }
        }
        else if(op == "Lt" || op == "LtE" || op == "Gt" || op == "GtE")
        {
          if(auto r = python_order_compare(op, lu, ru, get_location(expr)))
          {
            cmp = *r;
            goto done_cmp;
          }
        }
      }
    }

    // PLR §3.2 / §6.10.1: set ordering is the SUBSET partial order (not a total
    // order): `A <= B` iff A is a subset of B, `A < B` iff a PROPER subset (and
    // symmetrically for `>`/`>=`). For two bitmap sets, subset is a bit-mask
    // test on the bitmaps. The literal bitmap model uses offset 0 with a range
    // guard (elements in [0,64)), so the bitmaps are directly comparable.
    if(
      (op == "Lt" || op == "LtE" || op == "Gt" || op == "GtE") &&
      is_python_set_type(current_left.type()) &&
      is_python_set_type(right.type()))
    {
      const exprt la =
        member_exprt{current_left, "bitmap", unsignedbv_typet{64}};
      const exprt lb = member_exprt{right, "bitmap", unsignedbv_typet{64}};
      const exprt inter = bitand_exprt{la, lb};
      const exprt a_sub_b = equal_exprt{inter, la}; // A ⊆ B
      const exprt b_sub_a = equal_exprt{inter, lb}; // B ⊆ A
      const exprt neq = notequal_exprt{la, lb};
      if(op == "LtE")
        cmp = a_sub_b;
      else if(op == "Lt")
        cmp = and_exprt{a_sub_b, neq};
      else if(op == "GtE")
        cmp = b_sub_a;
      else // Gt
        cmp = and_exprt{b_sub_a, neq};
      goto done_cmp;
    }

    // PLR §6.10.1: lexicographic ordering of sequences.
    // Lists compare element by element from index 0. The first
    // pair where L[i] != R[i] determines the result. If one list
    // is a prefix of the other, the shorter one is less.
    //
    // We model this as a 3-valued comparator returning -1/0/+1
    // and then translate to the requested operator.
    if(
      is_python_list_type(current_left.type()) &&
      is_python_list_type(right.type()) &&
      (op == "Lt" || op == "LtE" || op == "Gt" || op == "GtE"))
    {
      // PLR §6.10.1: if BOTH operands are constant list literals, statically
      // walk the lexicographic comparison and flag a definite cross-category
      // (numeric vs str) element comparison -> TypeError. Sound + FP-free: the
      // mismatch at position i is flagged ONLY when positions 0..i-1 are
      // PROVABLY equal (so CPython actually reaches i); if an earlier position
      // differs or cannot be normalized, we stop without flagging. Recovers the
      // value/tag of a boxed python_value element (mixed literals box).
      {
        auto const_elems =
          [this](const exprt &lst) -> std::optional<std::vector<exprt>>
        {
          // Decodes both literal shapes (bounded array literal and the
          // --python-smt-containers store-chain).
          auto leading = list_literal_leading(lst);
          if(!leading.has_value())
            return std::nullopt;
          return std::vector<exprt>{leading->begin(), leading->end()};
        };
        // Normalized order-key for a constant element: "n:<int>" for an
        // integer/bool (boxed or not) or "s:<bytes>" for a str; nullopt when it
        // cannot be normalized (float, unbounded-int pointer, unreadable str).
        auto order_key = [this](const exprt &e) -> std::optional<std::string>
        {
          const int c = orderable_category_of(e);
          if(c == 1)
          {
            exprt v = e;
            if(
              is_python_value_type(e.type()) && e.id() == ID_struct &&
              e.operands().size() > 3 && e.operands()[0].is_constant())
            {
              mp_integer tg;
              if(to_integer(to_constant_expr(e.operands()[0]), tg))
                return std::nullopt;
              const int t = tg.to_long();
              if(t == static_cast<int>(python_type_tagt::INT))
                v = e.operands()[1];
              else if(t == static_cast<int>(python_type_tagt::BOOL))
                v = e.operands()[3];
              else
                return std::nullopt; // float etc.
            }
            if(
              v.is_constant() &&
              (v.type().id() == ID_signedbv || v.type().id() == ID_unsignedbv ||
               v.type().id() == ID_bool))
            {
              mp_integer iv;
              if(!to_integer(to_constant_expr(v), iv))
                return "n:" + integer2string(iv);
            }
            return std::nullopt;
          }
          if(c == 2)
          {
            if(auto sv = extract_string_value(e))
              return "s:" + *sv;
          }
          return std::nullopt;
        };
        auto le = const_elems(current_left), re = const_elems(right);
        if(le && re)
        {
          const std::size_t n = std::min(le->size(), re->size());
          for(std::size_t i = 0; i < n; ++i)
          {
            const int ca = orderable_category_of((*le)[i]);
            const int cb = orderable_category_of((*re)[i]);
            if(ca != 0 && cb != 0 && ca != cb)
            {
              emit_conditional_exception(true_exprt{}, "TypeError");
              return side_effect_expr_nondett{bool_typet{}, get_location(expr)};
            }
            auto ka = order_key((*le)[i]), kb = order_key((*re)[i]);
            if(ka && kb && *ka == *kb)
              continue; // provably equal -> position i+1 is reached
            break;      // differ / unknown -> result determined or unprovable
          }
        }
      }
      const auto &lt = to_struct_type(current_left.type());
      const auto &rt = to_struct_type(right.type());
      const auto &ldata = to_array_type(lt.components()[1].type());
      const auto &rdata = to_array_type(rt.components()[1].type());
      const typet &le_t = ldata.element_type();
      const typet &re_t = rdata.element_type();

      member_exprt llen{current_left, "length", signedbv_typet{64}};
      member_exprt rlen{right, "length", signedbv_typet{64}};
      member_exprt lda{current_left, "data", ldata};
      member_exprt rda{right, "data", rdata};

      // Build a per-element less-than comparator. For numeric
      // element types use the natural ordering; strings are
      // compared lexicographically by string_compare_to.
      auto element_lt = [&](const exprt &a, const exprt &b) -> exprt
      {
        // PLR §6.10.1: element-wise ordering of two provably-incompatible
        // concrete categories (numeric vs str) is unsupported -> TypeError
        // (e.g. `[1, 2] < [1, "a"]` compares 2 < "a"). Only fires when BOTH
        // element types are concrete and in different orderable categories;
        // Any/symbolic and numeric-numeric (int vs float) are left to the
        // existing promotion paths below (no false positive).
        {
          const int ca = orderable_category_of(a),
                    cb = orderable_category_of(b);
          if(ca != 0 && cb != 0 && ca != cb)
          {
            emit_conditional_exception(true_exprt{}, "TypeError");
            return false_exprt{};
          }
        }
        if(is_python_string_type(a.type()) && is_python_string_type(b.type()))
        {
          // Comparing only the first characters made ["ab"] < ["ac"] false.
          const exprt res = string_compare_to(a, b);
          return binary_relation_exprt{res, ID_lt, from_integer(0, res.type())};
        }
        if(is_python_tuple_type(a.type()) && is_python_tuple_type(b.type()))
          if(auto r = python_order_compare("Lt", a, b, get_location(expr)))
            return *r;
        // Heterogeneous tagged-union elements: promote each to
        // float and compare. (Bool & int both unwrap as float
        // via 1.0/0.0; PLR §3.2 numeric subtyping.)
        if(is_python_value_type(a.type()) || is_python_value_type(b.type()))
        {
          exprt af =
            is_python_value_type(a.type())
              ? unwrap_value(a, double_type())
              : (a.type().id() == ID_floatbv ? a
                                             : safe_typecast(a, double_type()));
          exprt bf =
            is_python_value_type(b.type())
              ? unwrap_value(b, double_type())
              : (b.type().id() == ID_floatbv ? b
                                             : safe_typecast(b, double_type()));
          return binary_relation_exprt{af, ID_lt, bf};
        }
        if(a.type().id() == ID_floatbv || b.type().id() == ID_floatbv)
        {
          // Promote both to float
          exprt af =
            a.type().id() == ID_floatbv ? a : safe_typecast(a, double_type());
          exprt bf =
            b.type().id() == ID_floatbv ? b : safe_typecast(b, double_type());
          return binary_relation_exprt{af, ID_lt, bf};
        }
        // Bool vs int: PLR §3.2.1 — bool is a subtype of int.
        // Promote bool to int for the comparison.
        if(a.type().id() == ID_bool || b.type().id() == ID_bool)
        {
          exprt ai = a.type().id() == ID_bool
                       ? safe_typecast(a, signedbv_typet{64})
                       : (a.type() == signedbv_typet{64}
                            ? a
                            : safe_typecast(a, signedbv_typet{64}));
          exprt bi = b.type().id() == ID_bool
                       ? safe_typecast(b, signedbv_typet{64})
                       : (b.type() == signedbv_typet{64}
                            ? b
                            : safe_typecast(b, signedbv_typet{64}));
          return binary_relation_exprt{ai, ID_lt, bi};
        }
        return binary_relation_exprt{a, ID_lt, b};
      };

      // Build the chained comparator. Result is -1 (L<R), 0 (L==R
      // up to common prefix), +1 (L>R). We unroll up to a bounded
      // length using a temp symbol with imperative updates so the
      // IR stays linear-sized (a single expression chain would
      // blow up exponentially because each step references its
      // predecessor multiple times).
      //
      // Fixed bound smaller than PYTHON_MAX_LIST_LENGTH (64) to
      // keep the formula tractable. Lex-compared lists in real
      // code are typically very short (a few elements); 16 covers
      // every test in the regression suite without making the
      // string-element nested loop blow up the SAT formula.
      const std::size_t max_n = 16;
      typet i32 = signedbv_typet{32};
      static unsigned listcmp_ctr = 0;
      std::string tmp_name = "__listcmp_" + std::to_string(listcmp_ctr++);
      std::string tmp_q = qualify_name(tmp_name);
      irep_idt tmp_id{tmp_q};
      if(symbol_table.lookup(tmp_id) == nullptr)
      {
        symbolt s{tmp_id, i32, "python"};
        s.base_name = tmp_name;
        s.is_lvalue = true;
        s.is_state_var = true;
        symbol_table.add(s);
      }
      symbol_exprt tmp_sym = symbol_table.lookup_ref(tmp_id).symbol_expr();

      // Default result based on lengths. Walk the indices first
      // (imperatively) and bake in the length comparison only
      // when no element has differed yet (encoded by tmp_sym ==
      // 0).
      pending_checks.push_back(
        code_frontend_assignt{tmp_sym, from_integer(0, i32)});
      // Track whether we've decided the result. We can't easily
      // 'break' here, so encode 'undecided' as tmp_sym == 0 and
      // keep updates conditional on tmp_sym == 0.
      exprt undecided = equal_exprt{tmp_sym, from_integer(0, i32)};
      for(std::size_t i = 0; i < max_n; i++)
      {
        exprt idx = from_integer(i, signedbv_typet{64});
        exprt in_l = binary_relation_exprt{idx, ID_lt, llen};
        exprt in_r = binary_relation_exprt{idx, ID_lt, rlen};
        exprt l_el = index_exprt{lda, idx, le_t};
        exprt r_el = index_exprt{rda, idx, re_t};
        // step value when both in range
        exprt lt_el = element_lt(l_el, r_el);
        exprt gt_el = element_lt(r_el, l_el);
        exprt step = if_exprt{
          lt_el,
          from_integer(-1, i32),
          if_exprt{gt_el, from_integer(1, i32), tmp_sym}};
        // Combine with range
        exprt branch = if_exprt{
          and_exprt{in_l, in_r},
          step,
          if_exprt{
            and_exprt{in_l, not_exprt{in_r}},
            from_integer(1, i32),
            if_exprt{
              and_exprt{not_exprt{in_l}, in_r},
              from_integer(-1, i32),
              tmp_sym}}};
        // Only update tmp_sym while undecided
        exprt new_val = if_exprt{undecided, branch, tmp_sym};
        pending_checks.push_back(code_frontend_assignt{tmp_sym, new_val});
      }
      // Final: if still undecided (all common prefix equal and
      // lengths equal), result stays 0; otherwise the loop has
      // already set it. Note the loop's range branches above
      // already cover the prefix-mismatch length case.

      // Translate the comparator result to the requested op.
      exprt zero = from_integer(0, i32);
      if(op == "Lt")
        return binary_relation_exprt{tmp_sym, ID_lt, zero};
      if(op == "LtE")
        return binary_relation_exprt{tmp_sym, ID_le, zero};
      if(op == "Gt")
        return binary_relation_exprt{tmp_sym, ID_gt, zero};
      // GtE
      return binary_relation_exprt{tmp_sym, ID_ge, zero};
    }

    // String ordering: compare first characters of data arrays
    if(
      is_python_string_type(current_left.type()) &&
      is_python_string_type(right.type()) &&
      (op == "Lt" || op == "LtE" || op == "Gt" || op == "GtE"))
    {
      // Constant-string optimization for ordering
      {
        auto lv = extract_string_value(current_left);
        if(!lv.has_value() && current_left.id() == ID_symbol)
        {
          auto it = string_constants.find(
            to_symbol_expr(current_left).get_identifier());
          if(it != string_constants.end())
            lv = it->second;
        }
        auto rv = extract_string_value(right);
        if(!rv.has_value() && right.id() == ID_symbol)
        {
          auto it =
            string_constants.find(to_symbol_expr(right).get_identifier());
          if(it != string_constants.end())
            rv = it->second;
        }
        if(lv.has_value() && rv.has_value())
        {
          bool result = false;
          if(op == "Lt")
            result = lv.value() < rv.value();
          else if(op == "LtE")
            result = lv.value() <= rv.value();
          else if(op == "Gt")
            result = lv.value() > rv.value();
          else if(op == "GtE")
            result = lv.value() >= rv.value();
          return result ? exprt(true_exprt()) : exprt(false_exprt());
        }
      }
      // PLR §6.10.1: lexicographic ordering on string data, by the string
      // solver's compare_to. Comparing only the first characters, as before,
      // made "ab" < "ac" false.
      {
        const exprt res = string_compare_to(current_left, right);
        cmp = binary_relation_exprt{
          res,
          op == "Lt" ? ID_lt
                     : (op == "LtE" ? ID_le : (op == "Gt" ? ID_gt : ID_ge)),
          from_integer(0, res.type())};
        goto done_cmp;
      }
    }
    else if(op == "Eq")
    {
      // PLR §3.2: set equality is order-independent. If either
      // operand carries set-semantic provenance (came from a
      // `set(...)` call → its symbol id is in
      // set_semantic_symbols, OR from a Set literal which
      // tagged its struct_exprt with `#python_set_semantic`),
      // compare as multisets: lengths must match AND each
      // element of L must appear at some index of R (and vice
      // versa via the length-match shortcut, since elements are
      // unique within either operand by construction).
      auto is_set_semantic = [&](const exprt &e) -> bool
      {
        if(e.id() == ID_symbol)
        {
          auto sid = to_symbol_expr(e).get_identifier();
          if(set_semantic_symbols.count(sid))
            return true;
        }
        if(e.get_bool("#python_set_semantic"))
          return true;
        return false;
      };
      if(
        is_python_list_type(current_left.type()) &&
        is_python_list_type(right.type()) &&
        (is_set_semantic(current_left) || is_set_semantic(right)))
      {
        const auto &lt = to_struct_type(current_left.type());
        const auto &rt = to_struct_type(right.type());
        const auto &ldata = to_array_type(lt.components()[1].type());
        const auto &rdata = to_array_type(rt.components()[1].type());
        member_exprt llen{current_left, "length", signedbv_typet{64}};
        member_exprt rlen{right, "length", signedbv_typet{64}};
        member_exprt lda{current_left, "data", ldata};
        member_exprt rda{right, "data", rdata};
        // Element-equality for set-element types we care about:
        // strings (use cprover_string_equal), tuples / structs
        // (structural equal), numbers (signedbv/floatbv eq).
        auto element_eq = [&](exprt a, exprt b) -> exprt
        {
          if(is_python_string_type(a.type()) && is_python_string_type(b.type()))
          {
            exprt s = emit_string_bool_function(
              ID_cprover_string_equal_func, a, b, symbol_table, pending_checks);
            if(s.type() != bool_typet{})
              s = typecast_exprt{std::move(s), bool_typet{}};
            return s;
          }
          if(a.type() != b.type())
            b = safe_typecast(b, a.type());
          return equal_exprt{std::move(a), std::move(b)};
        };
        // Performance: bound the loop by the smaller statically-
        // known length when either operand is a struct literal.
        // The default cap is PYTHON_MAX_LIST_LENGTH; literal sets
        // are typically very short.
        auto static_len = [](const exprt &e) -> int
        {
          if(
            e.id() == ID_struct && !e.operands().empty() &&
            e.operands()[0].is_constant())
          {
            mp_integer iv;
            if(!to_integer(to_constant_expr(e.operands()[0]), iv))
              return iv.to_long();
          }
          return -1;
        };
        int llen_static = static_len(current_left);
        int rlen_static = static_len(right);
        int i_max = llen_static >= 0 ? llen_static : PYTHON_MAX_LIST_LENGTH;
        int j_max = rlen_static >= 0 ? rlen_static : PYTHON_MAX_LIST_LENGTH;
        // Build: lengths match AND for each i<llen, exists j<rlen
        // such that L[i] == R[j].
        exprt all_match = equal_exprt{llen, rlen};
        for(int i = 0; i < i_max; i++)
        {
          exprt idx_i = from_integer(i, signedbv_typet{64});
          exprt i_in = binary_relation_exprt{idx_i, ID_lt, llen};
          exprt l_el = index_exprt{lda, idx_i, ldata.element_type()};
          exprt found = false_exprt{};
          for(int j = 0; j < j_max; j++)
          {
            exprt idx_j = from_integer(j, signedbv_typet{64});
            exprt j_in = binary_relation_exprt{idx_j, ID_lt, rlen};
            exprt r_el = index_exprt{rda, idx_j, rdata.element_type()};
            exprt e = element_eq(l_el, r_el);
            found = or_exprt{found, and_exprt{j_in, e}};
          }
          all_match = and_exprt{all_match, or_exprt{not_exprt{i_in}, found}};
        }
        cmp = all_match;
        goto done_cmp;
      }
      // PLR §6.10.1: list == list whose elements are tagged unions
      // (python_value). Compare element-wise via static-dispatch structural
      // equality instead of a field-wise equal_exprt (which would compare the
      // LIST/DICT pointer = identity, not value).
      if(
        is_python_list_type(current_left.type()) &&
        is_python_list_type(right.type()))
      {
        const auto &lt = to_struct_type(current_left.type());
        const auto &rt = to_struct_type(right.type());
        const auto &ldata = to_array_type(lt.components()[1].type());
        const auto &rdata = to_array_type(rt.components()[1].type());
        // One side runtime-typed, the other scalar-typed (int, float, bool,
        // str): box the scalar side's elements and compare by value. The
        // element-wise unwrap read the scalar payload field regardless of
        // the runtime tag (`["a", 0] == [0, 0]` was proved).
        auto boxable = [&](const typet &t)
        {
          return t.id() == ID_signedbv || t.id() == ID_integer ||
                 t.id() == ID_floatbv || t.id() == ID_bool ||
                 is_python_string_type(t);
        };
        const bool mixed = (is_python_value_type(ldata.element_type()) &&
                            boxable(rdata.element_type())) ||
                           (is_python_value_type(rdata.element_type()) &&
                            boxable(ldata.element_type()));
        if(
          (is_python_value_type(ldata.element_type()) &&
           is_python_value_type(rdata.element_type())) ||
          mixed)
        {
          member_exprt llen{current_left, "length", signedbv_typet{64}};
          member_exprt rlen{right, "length", signedbv_typet{64}};
          member_exprt lda{current_left, "data", ldata};
          member_exprt rda{right, "data", rdata};
          exprt all_equal = equal_exprt{llen, rlen};
          for(std::size_t i = 0; i < PYTHON_MAX_LIST_LENGTH; i++)
          {
            exprt idx = from_integer(i, signedbv_typet{64});
            exprt in_range = binary_relation_exprt{idx, ID_lt, llen};
            exprt l_el = index_exprt{lda, idx, ldata.element_type()};
            exprt r_el = index_exprt{rda, idx, rdata.element_type()};
            if(!is_python_value_type(l_el.type()))
              l_el = wrap_value(l_el);
            if(!is_python_value_type(r_el.type()))
              r_el = wrap_value(r_el);
            exprt el_eq = python_value_structural_eq(l_el, r_el, 2);
            all_equal =
              and_exprt{all_equal, or_exprt{not_exprt{in_range}, el_eq}};
          }
          cmp = all_equal;
          goto done_cmp;
        }
      }
      // PLR §6.10.1 + §3.2: x == None reduces to identity check
      // for None: equal to itself, never equal to any non-None
      // value of any type. Same dispatch as 'is None'.
      if(is_python_none(right, symbol_table))
      {
        if(is_python_value_type(current_left.type()))
        {
          cmp = python_value_is(current_left, python_type_tagt::NONE);
          goto done_cmp;
        }
        if(is_python_none(current_left, symbol_table))
        {
          cmp = true_exprt{};
          goto done_cmp;
        }
        // PLR §6.13: 'x is None' for a typed-string slot
        // recognises the canonical {0, NULL} marker that
        // coerce_to_typed_slot emits at boundaries — distinct
        // from `""` which has length=0 but a non-NULL data
        // pointer (an interned empty-buffer literal).
        if(is_python_string_type(current_left.type()))
        {
          cmp = equal_exprt{
            member_exprt{
              current_left, "data", pointer_typet{unsignedbv_typet{8}, 64}},
            null_pointer_exprt{pointer_typet{unsignedbv_typet{8}, 64}}};
          goto done_cmp;
        }
        // Reference-semantics instances: a nullable instance
        // pointer (`Class | None` slot) encodes None as NULL.
        if(
          current_left.type().id() == ID_pointer &&
          !class_name_of_type(to_pointer_type(current_left.type()).base_type())
             .empty())
        {
          cmp = equal_exprt{
            current_left,
            null_pointer_exprt{to_pointer_type(current_left.type())}};
          goto done_cmp;
        }
        // typed-list / typed-dict: no canonical None marker
        // distinct from empty list/dict — Python source uses
        // `not arg` / `len(arg) == 0` for those tests rather
        // than `arg is None`. See coerce_to_typed_slot for
        // why we don't emit a length-0 marker recogniser here.
        // Class instances and other unrecognised struct types:
        // never equal to None (no None-marker convention).
        cmp = false_exprt{};
        goto done_cmp;
      }
      if(is_python_none(current_left, symbol_table))
      {
        if(is_python_value_type(right.type()))
        {
          cmp = python_value_is(right, python_type_tagt::NONE);
          goto done_cmp;
        }
        if(is_python_string_type(right.type()))
        {
          cmp = equal_exprt{
            member_exprt{right, "data", pointer_typet{unsignedbv_typet{8}, 64}},
            null_pointer_exprt{pointer_typet{unsignedbv_typet{8}, 64}}};
          goto done_cmp;
        }
        if(
          right.type().id() == ID_pointer &&
          !class_name_of_type(to_pointer_type(right.type()).base_type())
             .empty())
        {
          cmp = equal_exprt{
            right, null_pointer_exprt{to_pointer_type(right.type())}};
          goto done_cmp;
        }
        cmp = false_exprt{};
        goto done_cmp;
      }

      // PLR §6.10.1: list[str] equality. Same-type list-of-strings
      // structural equality compares the data POINTERS in the
      // value arrays, which differ between a runtime-built str
      // and a literal even when contents match. Do an explicit
      // element-wise content compare via the string solver
      // (cprover_string_equal_func).
      auto resolve_struct_type = [&](const typet &t) -> typet
      {
        if(t.id() == ID_struct_tag)
        {
          const symbolt *s =
            symbol_table.lookup(to_struct_tag_type(t).get_identifier());
          if(s != nullptr)
            return s->type;
        }
        return t;
      };
      typet l_resolved = resolve_struct_type(current_left.type());
      typet r_resolved = resolve_struct_type(right.type());
      auto is_list_t = [](const typet &t) {
        return t.id() == ID_struct &&
               to_struct_type(t).get_tag() == "python_list";
      };
      if(
        is_list_t(l_resolved) && is_list_t(r_resolved) &&
        l_resolved == r_resolved)
      {
        const auto &lt = to_struct_type(l_resolved);
        const auto &dt = to_array_type(lt.components()[1].type());
        if(is_python_string_type(dt.element_type()))
        {
          member_exprt llen{current_left, "length", signedbv_typet{64}};
          member_exprt rlen{right, "length", signedbv_typet{64}};
          member_exprt lda{current_left, "data", dt};
          member_exprt rda{right, "data", dt};
          exprt all_equal = equal_exprt{llen, rlen};
          for(std::size_t i = 0; i < PYTHON_MAX_LIST_LENGTH; i++)
          {
            exprt idx = from_integer(i, signedbv_typet{64});
            exprt in_range = binary_relation_exprt{idx, ID_lt, llen};
            exprt l_el = index_exprt{lda, idx, dt.element_type()};
            exprt r_el = index_exprt{rda, idx, dt.element_type()};
            exprt sm = emit_string_bool_function(
              ID_cprover_string_equal_func,
              l_el,
              r_el,
              symbol_table,
              pending_checks);
            if(sm.type() != bool_typet{})
              sm = typecast_exprt{std::move(sm), bool_typet{}};
            all_equal = and_exprt{all_equal, or_exprt{not_exprt{in_range}, sm}};
          }
          return all_equal;
        }
      }
      // PLR §3.3.1 __eq__: if the class defines __eq__, use it
      // in preference to structural equality.
      if(
        current_left.type().id() == ID_struct && right.type().id() == ID_struct)
        // PLR §3.3.1 __eq__: if the class defines __eq__, use it
        // in preference to structural equality.
        if(
          current_left.type().id() == ID_struct &&
          right.type().id() == ID_struct)
        {
          const auto &eq_st = to_struct_type(current_left.type());
          std::string eq_tag = id2string(eq_st.get_tag());
          if(eq_tag.substr(0, 13) == "python_class_")
          {
            std::string cls = eq_tag.substr(13);
            irep_idt mid{"python::" + cls + "::__eq__"};
            const symbolt *msym = symbol_table.lookup(mid);
            if(msym != nullptr && msym->type.id() == ID_code)
            {
              const code_typet &mty = to_code_type(msym->type);
              exprt self_ptr = address_of_exprt{current_left};
              exprt other_arg = right;
              if(
                mty.parameters().size() >= 2 &&
                other_arg.type() != mty.parameters()[1].type())
                other_arg =
                  safe_typecast(other_arg, mty.parameters()[1].type());
              side_effect_expr_function_callt call{
                msym->symbol_expr(),
                {self_ptr, std::move(other_arg)},
                mty.return_type(),
                get_location(expr)};
              cmp = std::move(call);
              goto done_cmp;
            }
          }
        }
      if(
        is_python_set_type(current_left.type()) &&
        is_python_set_type(right.type()))
      {
        cmp = and_exprt{
          equal_exprt{
            member_exprt{current_left, "bitmap", unsignedbv_typet{64}},
            member_exprt{right, "bitmap", unsignedbv_typet{64}}},
          equal_exprt{
            member_exprt{current_left, "offset", signedbv_typet{64}},
            member_exprt{right, "offset", signedbv_typet{64}}}};
      }
      else
      {
        if(current_left.type() != right.type())
          right = safe_typecast(right, current_left.type());
        // Complex equality: compare components with ieee_float_equal
        if(
          current_left.type().id() == ID_struct &&
          to_struct_type(current_left.type()).get_tag() == "python_complex" &&
          right.type().id() == ID_struct &&
          to_struct_type(right.type()).get_tag() == "python_complex")
        {
          cmp = and_exprt{
            ieee_float_equal_exprt{
              member_exprt{current_left, "real", double_type()},
              member_exprt{right, "real", double_type()}},
            ieee_float_equal_exprt{
              member_exprt{current_left, "imag", double_type()},
              member_exprt{right, "imag", double_type()}}};
        }
        // Constant-string equality: resolve at conversion time
        else if(
          is_python_string_type(current_left.type()) &&
          is_python_string_type(right.type()))
        {
          auto lv = extract_string_value(current_left);
          if(!lv.has_value() && current_left.id() == ID_symbol)
          {
            auto it = string_constants.find(
              to_symbol_expr(current_left).get_identifier());
            if(it != string_constants.end())
              lv = it->second;
          }
          auto rv = extract_string_value(right);
          if(!rv.has_value() && right.id() == ID_symbol)
          {
            auto it =
              string_constants.find(to_symbol_expr(right).get_identifier());
            if(it != string_constants.end())
              rv = it->second;
          }
          if(lv.has_value() && rv.has_value())
          {
            cmp = lv.value() == rv.value() ? exprt{true_exprt{}}
                                           : exprt{false_exprt{}};
            goto done_cmp;
          }
          // PLR §6.10.1: 1-char-vs-1-char-constant fast-path
          // for Eq. When one side is a 1-char string view (from
          // s[i] / for-c-in-s iteration) and the other is a
          // 1-char constant, skip the refined-string solver and
          // generate a direct byte equality. This unlocks
          // assume(s == "abc") → assert(s[0] == "a") propagation
          // that the refined solver loses across pointer views,
          // and avoids long SAT loops on 'all(c in HEX for c in
          // s)' patterns.
          {
            auto try_view_byte = [&](const exprt &s) -> exprt
            {
              if(
                s.id() == ID_struct && s.operands().size() == 2 &&
                s.operands()[0].is_constant())
              {
                mp_integer slen;
                if(
                  !to_integer(to_constant_expr(s.operands()[0]), slen) &&
                  slen == 1)
                {
                  const exprt &sd = s.operands()[1];
                  // The s[i] path leaves s.operands()[1] as a
                  // pointer (s.data + i) or address_of(arr[0]).
                  if(
                    sd.id() == ID_address_of && sd.operands().size() == 1 &&
                    sd.operands()[0].id() == ID_index)
                    return sd.operands()[0];
                  if(sd.type().id() == ID_pointer)
                    return dereference_exprt{sd};
                }
              }
              return nil_exprt{};
            };
            exprt lvb = try_view_byte(current_left);
            exprt rvb = try_view_byte(right);
            if(lv.has_value() && lv.value().size() == 1 && !rvb.is_nil())
            {
              cmp = equal_exprt{
                rvb,
                from_integer(
                  static_cast<unsigned char>(lv.value()[0]),
                  unsignedbv_typet{8})};
              goto done_cmp;
            }
            if(rv.has_value() && rv.value().size() == 1 && !lvb.is_nil())
            {
              cmp = equal_exprt{
                lvb,
                from_integer(
                  static_cast<unsigned char>(rv.value()[0]),
                  unsignedbv_typet{8})};
              goto done_cmp;
            }
          }
          // Use string solver for content equality
          {
            // PLR §6.10.1: when 's' is a side-effect-bearing
            // expression (function call, comprehension, etc.),
            // materialise it to a temp first. Otherwise the two
            // member_exprt(s, "length") / member_exprt(s, "data")
            // copies each independently re-evaluate the call,
            // and the resulting struct mixes length-from-call-1
            // with data-from-call-2 — almost-always wrong.
            auto materialise_if_needed = [&](exprt &s) -> void
            {
              if(
                s.id() == ID_side_effect &&
                to_side_effect_expr(s).get_statement() == ID_function_call)
              {
                static unsigned se_temp_ctr = 0;
                std::string tn =
                  "__strcmp_tmp_" + std::to_string(se_temp_ctr++);
                std::string tq = qualify_name(tn);
                irep_idt tid{tq};
                if(symbol_table.lookup(tid) == nullptr)
                {
                  symbolt sym{tid, s.type(), "python"};
                  sym.base_name = tn;
                  sym.is_lvalue = true;
                  sym.is_state_var = true;
                  symbol_table.add(sym);
                }
                symbol_exprt te = symbol_table.lookup_ref(tid).symbol_expr();
                pending_checks.push_back(code_frontend_assignt{te, s});
                s = std::move(te);
              }
            };
            materialise_if_needed(current_left);
            materialise_if_needed(right);
            auto to_str = [](const exprt &s) -> exprt
            {
              // Native SMT String operands pass through unchanged: the
              // {length, data} struct view below is the refined-string
              // representation, and member_exprt over the ID_string
              // sort is ill-formed (an invariant abort found via
              // `<str field> == <int>` on the native backend).
              // emit_string_bool_function dispatches native operands
              // directly.
              if(s.type().id() == ID_string)
                return s;
              if(s.id() == ID_struct && s.operands().size() == 2)
                return s;
              return struct_exprt(
                {member_exprt(s, "length", signedbv_typet{64}),
                 member_exprt(
                   s, "data", pointer_typet(unsignedbv_typet{8}, 64))},
                s.type());
            };
            cmp = emit_string_bool_function(
              ID_cprover_string_equal_func,
              to_str(current_left),
              to_str(right),
              symbol_table,
              pending_checks);
            goto done_cmp;
          }
        }
        else if(current_left.type().id() == ID_floatbv)
          cmp = ieee_float_equal_exprt{current_left, right};
        // Two tagged values: equality of the values (PLR 6.10.1), not of
        // the representations (unbounded ints are handles, strings
        // pointers).
        else if(
          is_python_value_type(current_left.type()) &&
          is_python_value_type(right.type()))
          cmp = typecast_exprt::conditional_cast(
            value_equal(current_left, right), bool_typet{});
        else if(default_instance_equality(current_left, right))
          cmp = instance_identity(current_left, right, get_location(expr));
        else
          cmp = equal_exprt{current_left, right};
      }
    }
    else if(op == "NotEq")
    {
      // PLR §6.10.1 + §3.2: x != None — negation of x == None.
      if(is_python_none(right, symbol_table))
      {
        if(is_python_value_type(current_left.type()))
        {
          cmp =
            not_exprt{python_value_is(current_left, python_type_tagt::NONE)};
          goto done_cmp;
        }
        if(is_python_none(current_left, symbol_table))
        {
          cmp = false_exprt{};
          goto done_cmp;
        }
        if(is_python_string_type(current_left.type()))
        {
          cmp = notequal_exprt{
            member_exprt{
              current_left, "data", pointer_typet{unsignedbv_typet{8}, 64}},
            null_pointer_exprt{pointer_typet{unsignedbv_typet{8}, 64}}};
          goto done_cmp;
        }
        // Reference-semantics instances: nullable instance
        // pointer -- `is not None` = non-NULL.
        if(
          current_left.type().id() == ID_pointer &&
          !class_name_of_type(to_pointer_type(current_left.type()).base_type())
             .empty())
        {
          cmp = notequal_exprt{
            current_left,
            null_pointer_exprt{to_pointer_type(current_left.type())}};
          goto done_cmp;
        }
        // typed-list / typed-dict / class instances: see Eq
        // arm above for why we don't recognise length-0 as
        // None here. Default: structurally never None.
        cmp = true_exprt{};
        goto done_cmp;
      }
      if(is_python_none(current_left, symbol_table))
      {
        if(is_python_value_type(right.type()))
        {
          cmp = not_exprt{python_value_is(right, python_type_tagt::NONE)};
          goto done_cmp;
        }
        if(is_python_string_type(right.type()))
        {
          cmp = notequal_exprt{
            member_exprt{right, "data", pointer_typet{unsignedbv_typet{8}, 64}},
            null_pointer_exprt{pointer_typet{unsignedbv_typet{8}, 64}}};
          goto done_cmp;
        }
        cmp = true_exprt{};
        goto done_cmp;
      }

      // PLR §3.3.1: class instances with a custom __ne__ / __eq__ must
      // compare by value, not by struct layout. Without this, `!=` fell
      // through to structural inequality, so e.g.
      // `Decimal("1.0") != Decimal("1.00")` was wrongly True (their
      // (coeff, exp) structs differ though the values are equal). Mirrors
      // the __eq__ dispatch in the Eq arm; prefers __ne__, else negates
      // __eq__.
      if(
        current_left.type().id() == ID_struct && right.type().id() == ID_struct)
      {
        const auto &ne_st = to_struct_type(current_left.type());
        std::string ne_tag = id2string(ne_st.get_tag());
        if(ne_tag.substr(0, 13) == "python_class_")
        {
          std::string cls = ne_tag.substr(13);
          for(const char *meth : {"__ne__", "__eq__"})
          {
            irep_idt mid{std::string{"python::"} + cls + "::" + meth};
            const symbolt *msym = symbol_table.lookup(mid);
            if(msym == nullptr || msym->type.id() != ID_code)
              continue;
            const code_typet &mty = to_code_type(msym->type);
            exprt other_arg = right;
            if(
              mty.parameters().size() >= 2 &&
              other_arg.type() != mty.parameters()[1].type())
              other_arg = safe_typecast(other_arg, mty.parameters()[1].type());
            side_effect_expr_function_callt call{
              msym->symbol_expr(),
              {address_of_exprt{current_left}, std::move(other_arg)},
              mty.return_type(),
              get_location(expr)};
            if(std::string{meth} == "__ne__")
              cmp = std::move(call);
            else
              cmp =
                not_exprt{typecast_exprt{exprt{std::move(call)}, bool_typet{}}};
            goto done_cmp;
          }
        }
      }

      if(
        is_python_set_type(current_left.type()) &&
        is_python_set_type(right.type()))
      {
        cmp = or_exprt{
          notequal_exprt{
            member_exprt{current_left, "bitmap", unsignedbv_typet{64}},
            member_exprt{right, "bitmap", unsignedbv_typet{64}}},
          notequal_exprt{
            member_exprt{current_left, "offset", signedbv_typet{64}},
            member_exprt{right, "offset", signedbv_typet{64}}}};
      }
      else
      {
        if(current_left.type() != right.type())
          right = safe_typecast(right, current_left.type());
        if(
          is_python_string_type(current_left.type()) &&
          is_python_string_type(right.type()))
        {
          auto lv = extract_string_value(current_left);
          if(!lv.has_value() && current_left.id() == ID_symbol)
          {
            auto it = string_constants.find(
              to_symbol_expr(current_left).get_identifier());
            if(it != string_constants.end())
              lv = it->second;
          }
          auto rv = extract_string_value(right);
          if(!rv.has_value() && right.id() == ID_symbol)
          {
            auto it =
              string_constants.find(to_symbol_expr(right).get_identifier());
            if(it != string_constants.end())
              rv = it->second;
          }
          if(lv.has_value() && rv.has_value())
          {
            cmp = lv.value() != rv.value() ? exprt{true_exprt{}}
                                           : exprt{false_exprt{}};
            goto done_cmp;
          }
          // Use string solver for content inequality
          {
            auto to_str = [](const exprt &s) -> exprt
            {
              // Native SMT String operands pass through unchanged: the
              // {length, data} struct view below is the refined-string
              // representation, and member_exprt over the ID_string
              // sort is ill-formed (an invariant abort found via
              // `<str field> == <int>` on the native backend).
              // emit_string_bool_function dispatches native operands
              // directly.
              if(s.type().id() == ID_string)
                return s;
              if(s.id() == ID_struct && s.operands().size() == 2)
                return s;
              return struct_exprt(
                {member_exprt(s, "length", signedbv_typet{64}),
                 member_exprt(
                   s, "data", pointer_typet(unsignedbv_typet{8}, 64))},
                s.type());
            };
            cmp = not_exprt{emit_string_bool_function(
              ID_cprover_string_equal_func,
              to_str(current_left),
              to_str(right),
              symbol_table,
              pending_checks)};
            goto done_cmp;
          }
        }
        else if(
          current_left.type().id() == ID_struct &&
          to_struct_type(current_left.type()).get_tag() == "python_complex")
        {
          cmp = or_exprt{
            ieee_float_notequal_exprt{
              member_exprt{current_left, "real", double_type()},
              member_exprt{right, "real", double_type()}},
            ieee_float_notequal_exprt{
              member_exprt{current_left, "imag", double_type()},
              member_exprt{right, "imag", double_type()}}};
        }
        else if(current_left.type().id() == ID_floatbv)
          cmp = ieee_float_notequal_exprt{current_left, right};
        else if(
          is_python_value_type(current_left.type()) &&
          is_python_value_type(right.type()))
          cmp = not_exprt{typecast_exprt::conditional_cast(
            value_equal(current_left, right), bool_typet{})};
        else if(default_instance_equality(current_left, right))
          cmp = not_exprt{
            instance_identity(current_left, right, get_location(expr))};
        else
          cmp = notequal_exprt{current_left, right};
      }
    }
    else if(op == "Lt" || op == "LtE" || op == "Gt" || op == "GtE")
    {
      // PLR §6.10.1: ordering operators raise
      // 'TypeError: <not supported between instances of X and NoneType>'
      // when either operand is None. Mirrors the complex
      // ordering check below in shape: set
      // __exception_active=True with TypeError tag, then emit
      // a structural false_exprt result.
      auto is_none_operand = [this](const exprt &e)
      {
        if(is_python_none(e, symbol_table))
          return true;
        if(is_python_value_type(e.type()))
        {
          // Symbolic — could be NONE-tagged at runtime.
          // Conservatively don't raise here; we only raise
          // on syntactically-evident None operands. Symbolic
          // detection would require a guarded property
          // assertion under a flag (similar to
          // --python-check-iter-none).
          return false;
        }
        return false;
      };
      if(is_none_operand(current_left) || is_none_operand(right))
      {
        pending_checks.push_back(raise_if(true_exprt{}, "TypeError"));
        cmp = false_exprt{};
        goto done_cmp;
      }
      // PLR §6.10.1: ordering is undefined on complex.
      // 'a < b' on python_complex raises TypeError.
      auto is_complex = [](const exprt &e)
      {
        return e.type().id() == ID_struct &&
               to_struct_type(e.type()).get_tag() == "python_complex";
      };
      if(is_complex(current_left) || is_complex(right))
      {
        pending_checks.push_back(raise_if(true_exprt{}, "TypeError"));
        cmp = false_exprt{};
        goto done_cmp;
      }
      // PLR §3.3.8 Emulating numeric types / §3.3.1 ordering:
      // if the struct class defines __lt__ / __le__ / __gt__
      // / __ge__, route through it. PLR also requires a
      // 'reflected' fallback: when left's method is absent
      // but right's reflected method exists (e.g. left __lt__
      // missing, right __gt__ present), dispatch to the
      // right operand with arguments reversed.
      if(
        current_left.type().id() == ID_struct && right.type().id() == ID_struct)
      {
        const auto &lt_st = to_struct_type(current_left.type());
        std::string lt_tag = id2string(lt_st.get_tag());
        const auto &rt_st = to_struct_type(right.type());
        std::string rt_tag = id2string(rt_st.get_tag());
        if(lt_tag.substr(0, 13) == "python_class_")
        {
          std::string cls = lt_tag.substr(13);
          std::string mname = op == "Lt"    ? "__lt__"
                              : op == "LtE" ? "__le__"
                              : op == "Gt"  ? "__gt__"
                                            : "__ge__";
          irep_idt mid{"python::" + cls + "::" + mname};
          const symbolt *msym = symbol_table.lookup(mid);
          if(msym != nullptr && msym->type.id() == ID_code)
          {
            const code_typet &mty = to_code_type(msym->type);
            // Build the call: method(&left, right)
            exprt self_ptr = address_of_exprt{current_left};
            exprt other_arg = right;
            if(
              mty.parameters().size() >= 2 &&
              other_arg.type() != mty.parameters()[1].type())
              other_arg = safe_typecast(other_arg, mty.parameters()[1].type());
            side_effect_expr_function_callt call{
              msym->symbol_expr(),
              {self_ptr, std::move(other_arg)},
              mty.return_type(),
              get_location(expr)};
            cmp = std::move(call);
            goto done_cmp;
          }
        }
        // Left has no matching dunder — try right's reflected.
        //   left <  right  →  right >  left   (__gt__ on right)
        //   left <= right  →  right >= left   (__ge__ on right)
        //   left >  right  →  right <  left   (__lt__ on right)
        //   left >= right  →  right <= left   (__le__ on right)
        if(rt_tag.substr(0, 13) == "python_class_")
        {
          std::string rcls = rt_tag.substr(13);
          std::string rname = op == "Lt"    ? "__gt__"
                              : op == "LtE" ? "__ge__"
                              : op == "Gt"  ? "__lt__"
                                            : "__le__";
          irep_idt rmid{"python::" + rcls + "::" + rname};
          const symbolt *rmsym = symbol_table.lookup(rmid);
          if(rmsym != nullptr && rmsym->type.id() == ID_code)
          {
            const code_typet &rmty = to_code_type(rmsym->type);
            exprt self_ptr = address_of_exprt{right};
            exprt other_arg = current_left;
            if(
              rmty.parameters().size() >= 2 &&
              other_arg.type() != rmty.parameters()[1].type())
              other_arg = safe_typecast(other_arg, rmty.parameters()[1].type());
            side_effect_expr_function_callt call{
              rmsym->symbol_expr(),
              {self_ptr, std::move(other_arg)},
              rmty.return_type(),
              get_location(expr)};
            cmp = std::move(call);
            goto done_cmp;
          }
        }
        // PLR §3.3 / §6.10.1: neither operand provides the ordering dunder
        // (nor the reflected form) anywhere in its MRO, so `<`/`<=`/`>`/`>=`
        // is unsupported between these instances -> TypeError. (Eq/NotEq/Is
        // are not ordered_op and never reach this block, so identity-default
        // `==`/`!=` are left intact.)
        {
          const char *mname = op == "Lt"    ? "__lt__"
                              : op == "LtE" ? "__le__"
                              : op == "Gt"  ? "__gt__"
                                            : "__ge__";
          const char *rname = op == "Lt"    ? "__gt__"
                              : op == "LtE" ? "__ge__"
                              : op == "Gt"  ? "__lt__"
                                            : "__le__";
          if(
            concrete_class_lacks_dunder(current_left.type(), mname) &&
            concrete_class_lacks_dunder(right.type(), rname))
          {
            emit_conditional_exception(true_exprt{}, "TypeError");
            cmp = false_exprt{};
            goto done_cmp;
          }
        }
      }
      if(current_left.type() != right.type())
        right = safe_typecast(right, current_left.type());
      irep_idt rel_id = op == "Lt"    ? ID_lt
                        : op == "LtE" ? ID_le
                        : op == "Gt"  ? ID_gt
                                      : ID_ge;
      cmp = binary_relation_exprt{current_left, rel_id, right};
    }
    else if(
      (op == "In" || op == "NotIn") &&
      (current_left.type().id() == ID_signedbv ||
       current_left.type().id() == ID_integer ||
       current_left.type().id() == ID_bool) &&
      range_bounds_of_comparator.has_value())
    {
      // An int in range(start, stop, step): arithmetic, no list (library
      // "Built-in Types", ranges: range.__contains__ of an int).
      const auto &rb = *range_bounds_of_comparator;
      const exprt x = current_left.type().id() == ID_bool
                        ? exprt{if_exprt{
                            current_left,
                            from_integer(1, python_int_type()),
                            from_integer(0, python_int_type())}}
                        : current_left;
      const exprt in = range_contains(rb[0], rb[1], rb[2], x);
      cmp = op == "In" ? in : exprt{not_exprt{in}};
    }
    else if(op == "In" || op == "NotIn")
    {
      // Set membership: x in s → (s.bitmap >> x) & 1
      exprt container = right;
      exprt item = current_left;
      // PLR §5.9: a container that embeds a side-effecting expression (e.g.
      // the list literal `[f(h)]` where f mutates a by-reference list) is
      // referenced repeatedly below (the length check plus each
      // `container.data[idx]`); evaluating it inline would RE-EVALUATE the
      // embedded call, and a mutating call diverges between evaluations ->
      // a false proof. Materialise it into a temp once.
      {
        std::function<bool(const exprt &)> has_side_effect =
          [&](const exprt &e) -> bool
        {
          if(e.id() == ID_side_effect)
            return true;
          for(const auto &sub : e.operands())
            if(has_side_effect(sub))
              return true;
          return false;
        };
        if(has_side_effect(container))
        {
          static unsigned in_ctr = 0;
          const std::string nm = "__in_container_" + std::to_string(in_ctr++);
          const irep_idt id{qualify_name(nm)};
          if(symbol_table.lookup(id) == nullptr)
          {
            symbolt s{id, container.type(), "python"};
            s.base_name = nm;
            s.is_lvalue = true;
            s.is_state_var = true;
            symbol_table.add(s);
          }
          const symbol_exprt sym = symbol_table.lookup_ref(id).symbol_expr();
          pending_checks.push_back(code_frontend_assignt{sym, container});
          container = sym;
        }
      }
      // PLR §3.3.1: custom __contains__ dunder — if the
      // container is a user-defined class instance with a
      // __contains__ method, dispatch to it.
      if(is_instance_pointer(container.type()))
        container = dereference_exprt{container};
      {
        std::string tag;
        if(container.type().id() == ID_struct)
          tag = id2string(to_struct_type(container.type()).get_tag());
        else if(container.type().id() == ID_struct_tag)
          tag =
            id2string(to_struct_tag_type(container.type()).get_identifier());
        if(!tag.empty())
        {
          // Class tag is python_class_X for user classes; look up
          // under both python::python_class_X::__contains__ and
          // python::X::__contains__ for robustness.
          std::string bare =
            tag.substr(0, 13) == "python_class_" ? tag.substr(13) : tag;
          for(const std::string &prefix :
              keyed_dunder_candidates(tag, "__contains__", item.type()))
          {
            const symbolt *cs = symbol_table.lookup(irep_idt{prefix});
            if(cs != nullptr && cs->type.id() == ID_code)
            {
              // (the method may be a base class's: self as its parameter;
              // `in` is the truth of its result, PLR 6.10.2)
              const exprt cont = container.id() == ID_symbol ||
                                     container.id() == ID_member ||
                                     container.id() == ID_dereference ||
                                     container.id() == ID_index
                                   ? container
                                   : evaluate_once(container);
              const code_typet &ct = to_code_type(cs->type);
              exprt::operandst contains_args{address_of_exprt{cont}, item};
              if(!ct.parameters().empty())
                contains_args[0] = typecast_exprt::conditional_cast(
                  contains_args[0], ct.parameters().front().type());
              coerce_call_args(cs->type, contains_args);
              const exprt call = evaluate_once(side_effect_expr_function_callt{
                cs->symbol_expr(),
                std::move(contains_args),
                ct.return_type(),
                source_locationt{}});
              const exprt holds =
                call.type().id() == ID_bool ? call : python_truthiness(call);
              cmp = (op == "In") ? holds : exprt{not_exprt{holds}};
              goto done_cmp;
            }
          }
          // PLR §3.3.1: `x in obj` needs __contains__, or __iter__ / __getitem__
          // as a fallback (membership tries iteration). A concrete class whose
          // MRO defines NONE of the three is not a container -> TypeError.
          if(
            concrete_class_lacks_dunder(container.type(), "__contains__") &&
            concrete_class_lacks_dunder(container.type(), "__iter__") &&
            concrete_class_lacks_dunder(container.type(), "__getitem__"))
          {
            emit_conditional_exception(true_exprt{}, "TypeError");
            cmp = (op == "In") ? exprt{false_exprt{}} : exprt{true_exprt{}};
            goto done_cmp;
          }
        }
      }
      if(is_python_value_type(container.type()))
      {
        // Try to detect if it's a set by checking the tag
        // For now, only handle concrete set types
      }
      // (a set needle is looked up as a frozenset: a set of small ints has
      // none, PLib set.__contains__)
      if(
        is_python_set_type(container.type()) &&
        builtin_operand_kind(item) == builtin_kindt::SET)
        cmp = op == "In" ? exprt{false_exprt{}} : exprt{true_exprt{}};
      else if(is_python_set_type(container.type()))
      {
        member_exprt bm{container, "bitmap", unsignedbv_typet{64}};
        member_exprt off{container, "offset", signedbv_typet{64}};
        // The set is a 64-bit int BITMAP -- only int/bool elements have a
        // precise bit position. A non-int element (tuple/str/...) cast to a
        // bit position can COLLIDE with another element's bit, which would
        // false-prove membership (e.g. `s.add((1,2)); (3,4) in s`). Sound
        // over-approximation: membership of a non-int element is nondet.
        const typet &it = item.type();
        const bool int_elem = it.id() == ID_signedbv ||
                              it.id() == ID_unsignedbv || it.id() == ID_bool ||
                              it.id() == ID_integer;
        // A bit of the bitmap: is the int \p v an element?
        auto bit_of = [&](exprt v) -> exprt
        {
          if(v.type() != signedbv_typet{64})
            v = safe_typecast(v, signedbv_typet{64});
          exprt shifted =
            lshr_exprt{bm, typecast_exprt{v, unsignedbv_typet{64}}};
          return notequal_exprt{
            bitand_exprt{shifted, from_integer(1, unsignedbv_typet{64})},
            from_integer(0, unsignedbv_typet{64})};
        };
        if(is_python_value_type(it))
        {
          // PLR 6.10.2: a runtime-typed needle by its tag. An int or bool
          // (True == 1) by its bit; another type (a float equal to an int,
          // say) the non-int policy below: some bool.
          side_effect_expr_nondett other{bool_typet{}, source_locationt{}};
          static unsigned set_in_tag = 0;
          const irep_idt nd_id{
            qualify_name("__set_in_tag_" + std::to_string(set_in_tag++))};
          if(symbol_table.lookup(nd_id) == nullptr)
          {
            symbolt s{nd_id, bool_typet{}, "python"};
            s.base_name = id2string(nd_id);
            s.is_lvalue = true;
            s.is_state_var = true;
            symbol_table.add(s);
          }
          const symbol_exprt nd = symbol_table.lookup_ref(nd_id).symbol_expr();
          pending_checks.push_back(code_frontend_assignt{nd, other});
          exprt in_set = if_exprt{
            python_value_is(item, python_type_tagt::INT),
            bit_of(python_value_int(item)),
            if_exprt{
              python_value_is(item, python_type_tagt::BOOL),
              bit_of(
                typecast_exprt{python_value_bool(item), signedbv_typet{64}}),
              nd}};
          cmp = (op == "In") ? in_set : exprt{not_exprt{in_set}};
        }
        else if(!int_elem)
        {
          static unsigned set_in_nd = 0;
          const irep_idt nd_id{
            qualify_name("__set_in_nd_" + std::to_string(set_in_nd++))};
          if(symbol_table.lookup(nd_id) == nullptr)
          {
            symbolt s{nd_id, bool_typet{}, "python"};
            s.base_name = id2string(nd_id);
            s.is_lvalue = true;
            s.is_state_var = true;
            symbol_table.add(s);
          }
          exprt in_set = symbol_table.lookup_ref(nd_id).symbol_expr();
          cmp = (op == "In") ? in_set : exprt{not_exprt{in_set}};
        }
        else
        {
          exprt shifted_item = item;
          if(shifted_item.type() != signedbv_typet{64})
            shifted_item = safe_typecast(shifted_item, signedbv_typet{64});
          // Cast to unsigned for shift
          exprt shift_amount =
            typecast_exprt{shifted_item, unsignedbv_typet{64}};
          exprt shifted = lshr_exprt{bm, shift_amount};
          exprt bit =
            bitand_exprt{shifted, from_integer(1, unsignedbv_typet{64})};
          exprt in_set =
            notequal_exprt{bit, from_integer(0, unsignedbv_typet{64})};
          cmp = (op == "In") ? in_set : exprt{not_exprt{in_set}};
        }
      }
      // x in lst → disjunction: lst.data[0]==x or lst.data[1]==x or ...
      else if(is_python_list_type(container.type()))
      {
        // Python-equality soundness guard (the __eq__ audit): `x in
        // lst` applies == pairwise (PLR 6.10.2 with the identity
        // short-circuit). For CLASS-instance items/elements every
        // encoding here -- the constant fold below (which matched
        // constructor TREES: C(1) in [C(1)] falsely proved where
        // CPython's identity-eq says False), the runtime scans, the
        // quantified lifts -- compares structurally. Reject loudly.
        {
          const typet &lelem =
            to_array_type(
              to_struct_type(container.type()).components()[1].type())
              .element_type();
          // --python-ref-instances identity elements: pointer-typed
          // slots compare identities; strip the probe's deref first
          // (also keeps the eq-guard below from misfiring -- the
          // pointer IS structurally comparable).
          if(
            lelem.id() == ID_pointer && item.id() == ID_dereference &&
            item.operands()[0].type() == lelem)
          {
            item = item.operands()[0];
            // build_elem_match compares via current_left -- strip it
            // too, or the scan derefs both sides back to VALUE
            // equality (equal-fielded distinct objects matched).
            current_left = item;
          }
          // python_value items/elements are exempt (tag-aware
          // value_equal: sound-nondet for class tags; no
          // conversion-time fold can match per-instance wraps).
          // Neither are tagged values inside a tuple or a list, which
          // container_slot_equal compares by value_equal.
          if(
            !python_eq_is_structural(item.type(), true) ||
            !python_eq_is_structural(lelem, true))
          {
            emit_eq_semantics_guard(get_location(expr), "list membership");
          }
        }
        // Constant-string optimization: resolve at conversion time
        auto item_str = extract_string_value(item);
        if(
          item_str.has_value() &&
          is_python_string_type(
            to_array_type(
              to_struct_type(container.type()).components()[1].type())
              .element_type()))
        {
          const exprt *list_val = &container;
          if(container.id() == ID_symbol)
          {
            auto it =
              list_literals.find(to_symbol_expr(container).get_identifier());
            if(it != list_literals.end())
              list_val = &it->second;
          }
          if(
            list_val->id() == ID_struct && list_val->operands().size() >= 2 &&
            list_val->operands()[0].is_constant())
          {
            mp_integer len_val;
            if(!to_integer(to_constant_expr(list_val->operands()[0]), len_val))
            {
              const exprt &data_arr = list_val->operands()[1];
              bool found = false;
              for(mp_integer i = 0; i < len_val; ++i)
              {
                auto idx = i.to_ulong();
                if(idx < data_arr.operands().size())
                {
                  auto ev = extract_string_value(data_arr.operands()[idx]);
                  if(ev.has_value() && ev.value() == item_str.value())
                  {
                    found = true;
                    break;
                  }
                }
              }
              cmp = (op == "In")
                      ? (found ? exprt{true_exprt{}} : exprt{false_exprt{}})
                      : (found ? exprt{false_exprt{}} : exprt{true_exprt{}});
              goto done_cmp;
            }
          }
        }

        const auto &list_st = to_struct_type(container.type());
        const auto &data_type = to_array_type(list_st.components()[1].type());
        member_exprt data{container, "data", data_type};
        member_exprt length{container, "length", signedbv_typet{64}};

        // PLR §6.10.1: when the list element type is python_string,
        // struct equality compares the data POINTER, not the content.
        // Use the string solver's content-equality for membership so
        // 'str(1) in [str(0), str(1), str(2)]' resolves correctly even
        // when the elements were constructed at runtime.
        // Native string-id handles: a list[str] element is a bv64 handle
        // whose string denotation is strtab(h) -- read elements through
        // the denotation so membership compares string VALUES (the raw
        // handle bits would wrongly refute `"a" in ["a"]` when the
        // interned probe and a runtime-built element differ as handles).
        const bool handle_elems =
          is_python_string_handle_type(data_type.element_type());
        bool list_of_strings =
          (is_python_string_type(data_type.element_type()) || handle_elems) &&
          is_python_string_type(item.type());

        // Build disjunction for up to PYTHON_MAX_LIST_LENGTH elements
        // guarded by index < length
        // ONE spelling of the per-element membership match (the P0
        // choke-point discipline), shared by the bounded scan and the
        // quantified closed form below.
        auto build_elem_match = [&](exprt elem) -> exprt
        {
          if(handle_elems)
            elem = python_string_handle_denotation(elem);
          exprt match;

          // PLR §6.13: 'None in xs' for typed-element xs. None is only
          // ever tagged (PLR §3.2), so an element of a typed numeric list
          // never matches; a typed-string element matches the {0, NULL}
          // marker coerce_element emits.
          if(is_python_none(current_left, symbol_table))
          {
            if(
              elem.type().id() == ID_signedbv ||
              elem.type().id() == ID_integer || elem.type().id() == ID_floatbv)
            {
              match = false_exprt{};
            }
            else if(is_python_string_type(elem.type()))
            {
              match = equal_exprt{
                member_exprt{
                  elem, "data", pointer_typet{unsignedbv_typet{8}, 64}},
                null_pointer_exprt{pointer_typet{unsignedbv_typet{8}, 64}}};
            }
            else
            {
              // python_value or other: fall through to the
              // generic equal_exprt path so structural
              // equality with None_constant resolves via the
              // tag check.
              if(current_left.type() != elem.type())
                elem = safe_typecast(elem, current_left.type());
              match = equal_exprt{current_left, elem};
            }
          }
          else if(
            is_python_value_type(current_left.type()) &&
            !is_python_value_type(elem.type()))
          {
            // PLR §6.10.1: a tagged-union needle against a TYPED
            // element must compare by VALUE, not by representation.
            // safe_typecast would unwrap the needle to the element
            // type (e.g. read __int_val bits against a string
            // struct) or compare a fresh string handle against an
            // interned one — both wrongly refute membership of a
            // string that flowed through an untyped parameter.
            // Wrap the element and dispatch on the runtime tag.
            match = value_equal(current_left, wrap_value(elem));
          }
          else if(
            is_python_list_type(elem.type()) ||
            is_python_tuple_type(elem.type()) ||
            is_python_dict_type(elem.type()) ||
            is_python_list_type(current_left.type()) ||
            is_python_tuple_type(current_left.type()) ||
            is_python_dict_type(current_left.type()))
          {
            // Containers element by element (a list up to its length), of
            // any element types.
            match = container_slot_equal(current_left, elem);
          }
          else if(
            current_left.type() != elem.type() && !list_of_strings &&
            !is_python_string_handle_type(elem.type()))
          {
            // Values of different types (an int among floats: the cast
            // below truncated the float, so `1 in [1.5]` held).
            match = container_slot_equal(current_left, elem);
          }
          else
          {
            // Ensure types match for equality comparison
            if(current_left.type() != elem.type())
              elem = safe_typecast(elem, current_left.type());
            if(list_of_strings)
            {
              match = emit_string_bool_function(
                ID_cprover_string_equal_func,
                elem,
                current_left,
                symbol_table,
                pending_checks);
              if(match.type() != bool_typet{})
                match = typecast_exprt{std::move(match), bool_typet{}};
            }
            else
            {
              match = equal_exprt{current_left, elem};
            }
          }
          return match;
        };

        // Closed-form membership (comprehension-closedform plan,
        // Tier 3; --python-smt-containers): x in xs is
        // exists j in [0,len): match(data[j]) -- EXACT at any
        // symbolic length; the bounded scan below covers 64 slots
        // behind a fail-closed guard. Same empirical purity gate as
        // the genexp/map closed forms: build the match for the
        // QUANTIFIED element and require that no auxiliary
        // statements were emitted (a refined-strings content match
        // registers string-solver applications -- those cannot live
        // under a binder; native-strings matches are pure strtab/
        // scalar terms). Impure matches keep the bounded lowering.
        if(python_smt_containers_flag())
        {
          const std::size_t pc_before = pending_checks.size();
          symbol_exprt qj = fresh_bound_index("__in_j_");
          exprt qmatch = build_elem_match(index_exprt{data, qj});
          if(
            pending_checks.size() == pc_before && !qmatch.is_nil() &&
            quantifier_safe_term(qmatch))
          {
            exprt found = exists_in_range(qj, length, std::move(qmatch));
            cmp = (op == "In") ? found : exprt{not_exprt{found}};
            goto done_cmp;
          }
          pending_checks.erase(
            pending_checks.begin() + pc_before, pending_checks.end());
        }

        emit_scan_bound_guard(length, source_locationt{});
        exprt in_expr = false_exprt{};
        for(std::size_t i = 0; i < PYTHON_MAX_LIST_LENGTH; i++)
        {
          exprt idx = from_integer(i, signedbv_typet{64});
          exprt match = build_elem_match(index_exprt{data, idx});
          exprt in_range = binary_relation_exprt{idx, ID_lt, length};
          in_expr = or_exprt{in_expr, and_exprt{in_range, match}};
        }
        cmp = (op == "In") ? in_expr : not_exprt{in_expr};
      }
      else if(is_python_string_type(container.type()))
      {
        // PLR §6.10.2: "x in s" for strings — check character membership
        // Constant-string optimization
        {
          auto container_sv = extract_string_value(container);
          if(!container_sv.has_value() && container.id() == ID_symbol)
          {
            auto it =
              string_constants.find(to_symbol_expr(container).get_identifier());
            if(it != string_constants.end())
              container_sv = it->second;
          }
          auto item_sv = extract_string_value(item);
          if(!item_sv.has_value() && item.id() == ID_symbol)
          {
            auto it =
              string_constants.find(to_symbol_expr(item).get_identifier());
            if(it != string_constants.end())
              item_sv = it->second;
          }
          if(container_sv.has_value() && item_sv.has_value())
          {
            bool found =
              container_sv.value().find(item_sv.value()) != std::string::npos;
            cmp = (op == "In")
                    ? (found ? exprt{true_exprt{}} : exprt{false_exprt{}})
                    : (found ? exprt{false_exprt{}} : exprt{true_exprt{}});
            goto done_cmp;
          }
          // Symbolic-1-char-in-constant-string fast-path: when
          // the container is a constant string and the item is
          // a 1-char string struct (e.g. from s[i] / 'for c in
          // s' iteration), build the membership check as an OR
          // over the constant's ASCII bytes — cheaper and more
          // precise than routing through the refined-string
          // solver, and avoids SAT-loop crashes on long-tail
          // patterns like 'all(c in HEX for c in color)'.
          if(
            container_sv.has_value() && item.id() == ID_struct &&
            item.operands().size() >= 2 && item.operands()[0].is_constant())
          {
            mp_integer item_len;
            if(
              !to_integer(to_constant_expr(item.operands()[0]), item_len) &&
              item_len == 1)
            {
              const exprt &item_data = item.operands()[1];
              // item_data is address_of(arr[0]); peel to access
              // arr[0] as the byte.
              exprt item_byte;
              if(
                item_data.id() == ID_address_of &&
                item_data.operands().size() == 1 &&
                item_data.operands()[0].id() == ID_index)
              {
                item_byte = item_data.operands()[0];
              }
              else
              {
                pointer_typet bp_t{unsignedbv_typet{8}, 64};
                exprt addr = item_data;
                if(addr.type() != bp_t)
                  addr = typecast_exprt{addr, bp_t};
                item_byte = dereference_exprt{addr};
              }
              if(!item_byte.is_nil())
              {
                exprt match = false_exprt{};
                for(unsigned char b : container_sv.value())
                {
                  match = or_exprt{
                    match,
                    equal_exprt{
                      item_byte, from_integer(b, unsignedbv_typet{8})}};
                }
                cmp = (op == "In") ? match : exprt{not_exprt{match}};
                goto done_cmp;
              }
            }
          }
        }
        // A constant container C and a native str item that is one character
        // (a loop variable over a str, see single_char_strings): PLR 6.10.2,
        // it is in C iff it is one of C's characters, which is a test of its
        // code. The quantified str.contains, for each character of a
        // 16-character string, timed out on z3 and cvc5.
        {
          std::optional<std::string> csv = extract_string_value(container);
          if(!csv.has_value() && container.id() == ID_symbol)
          {
            auto it =
              string_constants.find(to_symbol_expr(container).get_identifier());
            if(it != string_constants.end())
              csv = it->second;
          }
          if(
            csv.has_value() && csv->size() <= 256 &&
            item.type().id() == ID_string && item.id() == ID_symbol &&
            single_char_strings.count(to_symbol_expr(item).get_identifier()) >
              0)
          {
            const integer_typet Z;
            const exprt code = native_string_app(
              ID_cprover_string_to_code_func, {string_typet{}}, {item}, Z);
            // The code points of C (UTF-8 decoded).
            std::set<long long> codes;
            for(std::size_t a = 0; a < csv->size();)
            {
              const unsigned char b0 = static_cast<unsigned char>((*csv)[a]);
              std::size_t n = b0 < 0x80 ? 1 : b0 < 0xE0 ? 2 : b0 < 0xF0 ? 3 : 4;
              long long cp = n == 1   ? b0
                             : n == 2 ? (b0 & 0x1F)
                             : n == 3 ? (b0 & 0x0F)
                                      : (b0 & 0x07);
              for(std::size_t k = 1; k < n && a + k < csv->size(); ++k)
                cp = (cp << 6) |
                     (static_cast<unsigned char>((*csv)[a + k]) & 0x3F);
              codes.insert(cp);
              a += n;
            }
            exprt::operandst eqs;
            for(const long long c : codes)
              eqs.push_back(equal_exprt{code, from_integer(c, Z)});
            const exprt in_expr = disjunction(eqs);
            cmp = (op == "In") ? in_expr : exprt{not_exprt{in_expr}};
            goto done_cmp;
          }
        }
        // A constant container C of modest size and a (refined) str item:
        // `item in C` holds iff item equals one of C's substrings (PLR
        // 6.10.2). Encoded as a disjunction over the distinct substrings,
        // each a length test plus byte compares through the item's content
        // pointer, instead of the solver's quantified contains.
        {
          std::optional<std::string> csv = extract_string_value(container);
          if(!csv.has_value() && container.id() == ID_symbol)
          {
            auto it =
              string_constants.find(to_symbol_expr(container).get_identifier());
            if(it != string_constants.end())
              csv = it->second;
          }
          if(
            csv.has_value() && csv->size() <= 32 &&
            is_python_string_type(item.type()) && item.type().id() != ID_string)
          {
            const signedbv_typet i64{64};
            // The length as the string solver sees it (as len() does): the
            // length member of a solver-produced str is not tied to it.
            const exprt len = emit_string_int_function(
              ID_cprover_string_length_func,
              item,
              symbol_table,
              pending_checks);
            // Bytes through the string solver's char_at, so they are the
            // item's content as the solver sees it.
            const irep_idt cat{ID_cprover_string_char_at_func};
            // Pass the str itself (not a {length, data} view of its members):
            // the string solver links a str symbol to the string it was
            // assigned, but not member reads of it.
            const exprt &item_view = item;
            if(symbol_table.lookup(cat) == nullptr)
            {
              symbolt fs{
                cat,
                mathematical_function_typet(
                  {item_view.type(), i64}, unsignedbv_typet{8}),
                "python"};
              fs.base_name = id2string(cat);
              symbol_table.add(fs);
            }
            std::vector<exprt> bytes;
            auto byte_at = [&](std::size_t j) -> exprt
            {
              while(bytes.size() <= j)
              {
                function_application_exprt app{
                  symbol_table.lookup_ref(cat).symbol_expr(),
                  {item_view, from_integer(bytes.size(), i64)}};
                app.type() = unsignedbv_typet{8};
                const std::string tn =
                  "__in_char_" + std::to_string(symbol_table.symbols.size());
                const irep_idt tid{"python::" + tn};
                symbolt ts{tid, unsignedbv_typet{8}, "python"};
                ts.base_name = tn;
                ts.is_lvalue = true;
                ts.is_state_var = true;
                symbol_table.add(ts);
                const symbol_exprt t =
                  symbol_table.lookup_ref(tid).symbol_expr();
                pending_checks.push_back(
                  code_frontend_assignt{t, std::move(app)});
                bytes.push_back(t);
              }
              return bytes[j];
            };
            // A single character is in C iff it is one of C's characters
            // (the substrings of one character); any other str is in C iff
            // it is one of C's substrings.
            const bool one_char = item.id() == ID_symbol &&
                                  single_char_strings.count(
                                    to_symbol_expr(item).get_identifier()) > 0;
            std::set<std::string> subs;
            if(one_char)
            {
              for(std::size_t a = 0; a < csv->size();)
              {
                std::size_t b = a + 1;
                while(b < csv->size() &&
                      (static_cast<unsigned char>((*csv)[b]) & 0xC0) == 0x80)
                  ++b;
                subs.insert(csv->substr(a, b - a));
                a = b;
              }
            }
            else
              for(std::size_t a = 0; a <= csv->size(); ++a)
                for(std::size_t b = a; b <= csv->size(); ++b)
                  subs.insert(csv->substr(a, b - a));
            // Group by length: len == k && OR(bytes match one of them).
            std::map<std::size_t, std::vector<std::string>> by_len;
            for(const auto &t : subs)
              by_len[t.size()].push_back(t);
            exprt::operandst arms;
            for(const auto &[k, ts] : by_len)
            {
              const exprt len_is_k =
                equal_exprt{len, from_integer(k, len.type())};
              if(k == 0)
              {
                arms.push_back(len_is_k);
                continue;
              }
              exprt::operandst alts;
              if(k == 1)
              {
                exprt::operandst eqs;
                for(const auto &t : ts)
                  eqs.push_back(equal_exprt{
                    byte_at(0),
                    from_integer(
                      static_cast<unsigned char>(t[0]), unsignedbv_typet{8})});
                alts.push_back(disjunction(eqs));
              }
              else
              {
                for(const auto &t : ts)
                {
                  exprt::operandst eqs;
                  for(std::size_t j = 0; j < k; ++j)
                    eqs.push_back(equal_exprt{
                      byte_at(j),
                      from_integer(
                        static_cast<unsigned char>(t[j]),
                        unsignedbv_typet{8})});
                  alts.push_back(conjunction(eqs));
                }
              }
              arms.push_back(and_exprt{len_is_k, disjunction(alts)});
            }
            const exprt in_expr = disjunction(arms);
            cmp = (op == "In") ? in_expr : exprt{not_exprt{in_expr}};
            goto done_cmp;
          }
        }
        // Use string solver for non-constant string 'in' operator
        {
          exprt contains = emit_string_bool_function(
            ID_cprover_string_contains_func,
            container,
            item,
            symbol_table,
            pending_checks);
          cmp = (op == "In") ? contains : exprt(not_exprt{contains});
        }
        goto done_cmp;
        const auto &data_type = array_typet(
          unsignedbv_typet{8},
          from_integer(PYTHON_MAX_STRING_LENGTH, signedbv_typet{64}));
        member_exprt data{container, "data", data_type};
        member_exprt length{container, "length", signedbv_typet{64}};

        exprt search_byte;
        if(is_python_string_type(item.type()))
          search_byte = index_exprt{
            member_exprt{item, "data", data_type},
            from_integer(0, signedbv_typet{64})};
        else
          search_byte = safe_typecast(item, unsignedbv_typet{8});

        exprt in_expr = false_exprt{};
        for(std::size_t i = 0; i < PYTHON_MAX_STRING_LENGTH; i++)
        {
          exprt idx = from_integer(i, signedbv_typet{64});
          exprt elem = index_exprt{data, idx};
          exprt match = equal_exprt{search_byte, elem};
          exprt in_range = binary_relation_exprt{idx, ID_lt, length};
          in_expr = or_exprt{in_expr, and_exprt{in_range, match}};
        }
        cmp = (op == "In") ? in_expr : not_exprt{in_expr};
      }
      else if(is_python_value_type(container.type()))
      {
        // PLR §3.3: 'x in container' for a tagged-union value
        // dispatches at runtime on the container's __tag.
        // We emit a chain:
        //   tag == DICT ? dict_key_membership :
        //   tag == STR  ? substring_check :
        //   tag == LIST ? list_scan :
        //                 false
        // The DICT branch casts __class_ptr to a string-keyed
        // dict pointer (string keys are by far the common
        // case from JSON / kwargs); int-keyed dicts misread
        // here, but the membership check returns false rather
        // than crashing.
        // The STR branch casts __str_ptr to a string and uses
        // the existing string-contains intrinsic.
        // The LIST branch is the existing list-scan.
        exprt list_val = python_value_list(container);
        exprt list_scan = false_exprt{};
        if(is_python_list_type(list_val.type()))
        {
          const auto &list_st = to_struct_type(list_val.type());
          const auto &data_type = to_array_type(list_st.components()[1].type());
          member_exprt list_len{list_val, "length", signedbv_typet{64}};
          member_exprt list_data{list_val, "data", data_type};
          emit_scan_bound_guard(list_len, source_locationt{});
          for(std::size_t i = 0; i < PYTHON_MAX_LIST_LENGTH; i++)
          {
            exprt idx = from_integer(i, signedbv_typet{64});
            exprt in_range = binary_relation_exprt{idx, ID_lt, list_len};
            exprt elem = index_exprt{list_data, idx};
            exprt match;
            if(is_python_value_type(elem.type()))
            {
              // PLR §6.10.1: tag-dispatched VALUE equality. The
              // previous unwrap-both-sides-to-int comparison
              // misjudged string elements in both directions
              // (raw handle bits / truncated struct reads).
              match = value_equal(wrap_value(current_left), elem);
            }
            else
            {
              exprt unwrapped = unwrap_value(elem, current_left.type());
              exprt cmp_left = current_left;
              if(is_python_value_type(cmp_left.type()))
                cmp_left = unwrap_value(cmp_left, python_int_type());
              if(is_python_value_type(unwrapped.type()))
                unwrapped = unwrap_value(unwrapped, cmp_left.type());
              if(cmp_left.type() != unwrapped.type())
                unwrapped = safe_typecast(unwrapped, cmp_left.type());
              match = equal_exprt{cmp_left, unwrapped};
            }
            list_scan = or_exprt{list_scan, and_exprt{in_range, match}};
          }
        }
        // DICT branch — only attempt when item is a string-typed
        // value (constant or python_string). For other items the
        // dict's key layout is not known here: some answer (false was
        // a false proof: `1 in d` of a tagged {1: 2}).
        auto some_answer = [&]() -> exprt
        {
          static unsigned tagged_in_nd = 0;
          const irep_idt nd_id{
            qualify_name("__tagged_in_nd_" + std::to_string(tagged_in_nd++))};
          symbolt nds{nd_id, bool_typet{}, "python"};
          nds.base_name = id2string(nd_id);
          nds.is_lvalue = true;
          nds.is_state_var = true;
          nds.is_static_lifetime = current_function.empty();
          symbol_table.add(nds);
          const symbol_exprt v = symbol_table.lookup_ref(nd_id).symbol_expr();
          pending_checks.push_back(code_frontend_assignt{
            v, side_effect_expr_nondett{bool_typet{}, source_locationt{}}});
          return v;
        };
        exprt dict_membership = is_python_string_type(item.type()) ||
                                    extract_string_value(item).has_value()
                                  ? exprt{false_exprt{}}
                                  : some_answer();
        if(
          is_python_string_type(item.type()) ||
          extract_string_value(item).has_value())
        {
          // Cast __class_ptr to dict[str, python_value]*. Read
          // the dict struct's length and keys. Build an OR of
          // (i < length && keys[i] == item) for i in 0..N.
          const typet dict_st_layout = canonical_str_dict_type();
          pointer_typet dict_ptr_type{dict_st_layout, 64};
          exprt class_ptr = python_value_class_ptr(container);
          dereference_exprt dict_val{typecast_exprt{class_ptr, dict_ptr_type}};
          member_exprt dict_len{dict_val, "length", signedbv_typet{64}};
          member_exprt dict_keys{
            dict_val,
            "keys",
            to_struct_type(dict_st_layout).components()[1].type()};
          // Item should be python_string.
          exprt key_item = item;
          if(!is_python_string_type(key_item.type()))
          {
            auto sv = extract_string_value(key_item);
            if(sv.has_value())
              key_item = build_string_struct(sv.value());
          }
          if(is_python_string_type(key_item.type()))
          {
            for(std::size_t i = 0; i < PYTHON_MAX_DICT_SIZE; i++)
            {
              exprt idx = from_integer(i, signedbv_typet{64});
              exprt in_range = binary_relation_exprt{idx, ID_lt, dict_len};
              exprt key_at = python_dict_unbox_key(index_exprt{dict_keys, idx});
              exprt match = equal_exprt{key_at, key_item};
              dict_membership =
                or_exprt{dict_membership, and_exprt{in_range, match}};
            }
          }
        }
        // STR branch — substring check via string solver.
        exprt str_contains = false_exprt{};
        // (a tagged needle: its str; another runtime type raises
        // TypeError, builtin_comparison_type_error)
        if(is_python_value_type(item.type()))
          item = python_value_str(evaluate_once(item));
        if(
          is_python_string_type(item.type()) ||
          extract_string_value(item).has_value())
        {
          // Reconstruct a python_string-typed expression for the
          // container (the strtab denotation of the __str handle on
          // native, the inline struct on refined).
          exprt str_val = python_value_str(container);
          exprt key_item = item;
          if(!is_python_string_type(key_item.type()))
          {
            auto sv = extract_string_value(key_item);
            if(sv.has_value())
              key_item = build_string_struct(sv.value());
          }
          if(is_python_string_type(key_item.type()))
          {
            str_contains = emit_string_bool_function(
              ID_cprover_string_contains_func,
              str_val,
              key_item,
              symbol_table,
              pending_checks);
          }
        }
        // Tag dispatch.
        exprt tag_dict = python_value_is(container, python_type_tagt::DICT);
        exprt tag_str = python_value_is(container, python_type_tagt::STR);
        // A list or a tuple (box_tuple): the scan.
        exprt tag_list = python_value_is_sequence(container);
        // SET branch -- sets are boxed by-reference via __class_ptr
        // with the SET tag (mirroring dicts); dereference the payload
        // and reuse the bitmap membership test. Only an int needle
        // has a precise bit position (same collision argument as the
        // concrete set arm); a non-int needle gets a sound nondet.
        // Previously there was NO set arm, so `x in s` through a
        // boxed set fell through to the tag chain's `false` --
        // underapproximating membership (the retry-loop counter
        // false-alarm family: `rid in remaining` never throttles).
        exprt tag_set = python_value_is(container, python_type_tagt::SET);
        exprt set_test;
        {
          const typet &nit = current_left.type();
          const bool int_needle = nit.id() == ID_signedbv ||
                                  nit.id() == ID_unsignedbv ||
                                  nit.id() == ID_bool || nit.id() == ID_integer;
          if(int_needle)
          {
            dereference_exprt set_val{typecast_exprt{
              python_value_class_ptr(container),
              pointer_typet{python_set_type(), 64}}};
            member_exprt bm{set_val, "bitmap", unsignedbv_typet{64}};
            exprt shifted_item = current_left;
            if(shifted_item.type() != signedbv_typet{64})
              shifted_item = safe_typecast(shifted_item, signedbv_typet{64});
            exprt bit = bitand_exprt{
              lshr_exprt{
                bm, typecast_exprt{shifted_item, unsignedbv_typet{64}}},
              from_integer(1, unsignedbv_typet{64})};
            set_test =
              notequal_exprt{bit, from_integer(0, unsignedbv_typet{64})};
          }
          else
          {
            static unsigned set_in_nd_pv = 0;
            const irep_idt nd_id{
              qualify_name("__set_in_nd_pv_" + std::to_string(set_in_nd_pv++))};
            if(symbol_table.lookup(nd_id) == nullptr)
            {
              symbolt nds{nd_id, bool_typet{}, "python"};
              nds.base_name = id2string(nd_id);
              nds.is_lvalue = true;
              nds.is_state_var = true;
              symbol_table.add(nds);
            }
            set_test = symbol_table.lookup_ref(nd_id).symbol_expr();
          }
        }
        exprt in_expr = if_exprt{
          tag_dict,
          dict_membership,
          if_exprt{
            tag_str,
            str_contains,
            if_exprt{
              tag_list,
              list_scan,
              if_exprt{tag_set, set_test, exprt{false_exprt{}}}}}};
        cmp = (op == "In") ? in_expr : not_exprt{in_expr};
      }
      else if(is_python_dict_type(container.type()))
      {
        // key in dict: constant-key optimization. Skipped for
        // value-typed keys (extract_string_value can't see through
        // the wrapped key structs) — those go symbolic via value_equal.
        bool keys_are_values = is_python_value_type(
          to_array_type(to_struct_type(container.type()).components()[1].type())
            .element_type());
        auto key_str = extract_string_value(item);
        const exprt *dict_val = &container;
        if(container.id() == ID_symbol)
        {
          auto it =
            dict_literals.find(to_symbol_expr(container).get_identifier());
          if(it != dict_literals.end())
            dict_val = &it->second;
        }
        std::optional<std::vector<std::pair<exprt, exprt>>> in_entries;
        if(
          !keys_are_values && key_str.has_value() &&
          !python_smt_string_native_flag() && dict_val->id() == ID_struct)
          in_entries = dict_literal_leading(*dict_val);
        if(in_entries.has_value())
        {
          // Shape-agnostic decode (array literal or the
          // --python-smt-containers store-chain); a non-decodable
          // shape falls to the symbolic scan below.
          bool found = false;
          bool all_const = true;
          for(const auto &kv_pair : *in_entries)
          {
            auto kv = extract_string_value(kv_pair.first);
            if(!kv.has_value())
            {
              all_const = false;
              break;
            }
            if(kv.value() == key_str.value())
            {
              found = true;
              break;
            }
          }
          if(found || all_const)
          {
            cmp = (op == "In")
                    ? (found ? exprt{true_exprt{}} : exprt{false_exprt{}})
                    : (found ? exprt{false_exprt{}} : exprt{true_exprt{}});
          }
          else
            goto dict_in_symbolic;
        }
        else
        {
        dict_in_symbolic:
          // Symbolic dict 'in': iterate keys and compare
          const auto &dict_st = to_struct_type(container.type());
          const auto &keys_type = to_array_type(dict_st.components()[1].type());
          // --python-ref-instances identity keys: strip the probe's
          // deref so POINTER-typed key slots compare identities.
          if(
            keys_type.element_type().id() == ID_pointer &&
            item.id() == ID_dereference &&
            item.operands()[0].type() == keys_type.element_type())
            item = item.operands()[0];
          member_exprt length{container, "length", signedbv_typet{64}};
          member_exprt keys{container, "keys", keys_type};
          // Wrap the query once (not per key) for value-domain compares.
          exprt wrapped_item = is_python_value_type(keys_type.element_type())
                                 ? wrap_value(item)
                                 : item;
          // Quantified witness lift (--python-smt-containers):
          // membership must share the subscript/get lookup's ONE
          // encoding (dict_lookup_witness_members) -- with membership
          // still a bounded scan, `'k' in d` could report ABSENT
          // while the complete lookup finds the key beyond the scan
          // bound, so a membership-guarded read false-alarmed. found
          // is a plain w < len comparison, usable directly here.
          {
            auto lifted = dict_lookup_witness_members(keys, length, item);
            if(lifted.found.is_not_nil())
            {
              cmp =
                (op == "In") ? lifted.found : exprt{not_exprt{lifted.found}};
              goto dict_in_done;
            }
          }
          {
            exprt in_expr = false_exprt{};
            for(std::size_t i = 0; i < PYTHON_MAX_DICT_SIZE; i++)
            {
              exprt idx = from_integer(i, signedbv_typet{64});
              exprt in_range = binary_relation_exprt{idx, ID_lt, length};
              exprt key_i = python_dict_unbox_key(index_exprt{keys, idx});
              exprt match;
              if(is_python_value_type(key_i.type()))
              {
                // Value-typed (heterogeneous) keys: compare in the
                // value domain (tag-aware), mirroring the subscript
                // read. PLR §6.10.1.
                match = value_equal(key_i, wrapped_item);
              }
              else if(
                is_python_string_type(item.type()) &&
                is_python_string_type(key_i.type()))
              {
                // Representation-neutral string content equality.
                match = string_equal(item, key_i);
              }
              else if(item.type() == key_i.type())
                match = equal_exprt{item, key_i};
              else
              {
                // PLR 6.10.1: a key of another type by value (a tagged
                // probe by its tag, 1.0 equals the key 1); "type mismatch
                // -> not equal" made `1.0 in {1: x}` false.
                match = container_slot_equal(key_i, item, nullptr);
              }
              in_expr = or_exprt{in_expr, and_exprt{in_range, match}};
            }
            cmp = (op == "In") ? in_expr : not_exprt{in_expr};
          }
        dict_in_done:;
        }
      }
      else if(is_python_tuple_type(container.type()))
      {
        // PLR 6.10.2: x in (a, b, c) is x == a or x == b or x == c, by
        // Python equality (container_slot_equal: by value across types and
        // tags, strings by content, containers element by element). The
        // items were cast to the needle's type and compared bitwise: a
        // runtime-typed needle matched no item (`a not in ("x",)` after
        // `a == "x"` was proven) and a list needle failed an invariant.
        const auto &st = to_struct_type(container.type());
        exprt in_expr = false_exprt{};
        for(const auto &comp : st.components())
        {
          const exprt elem =
            member_exprt{container, comp.get_name(), comp.type()};
          in_expr = or_exprt{in_expr, container_slot_equal(item, elem)};
        }
        cmp = (op == "In") ? in_expr : exprt{not_exprt{in_expr}};
      }
      else if(container.type().id() == ID_struct)
      {
        std::string tag = id2string(to_struct_type(container.type()).get_tag());
        std::string cls =
          tag.substr(0, 13) == "python_class_" ? tag.substr(13) : tag;
        irep_idt cid{"python::" + cls + "::__contains__"};
        const symbolt *csym = symbol_table.lookup(cid);
        if(csym != nullptr)
        {
          exprt call = side_effect_expr_function_callt{
            csym->symbol_expr(),
            {address_of_exprt{container}, item},
            bool_typet{},
            get_location(expr)};
          cmp = (op == "In") ? call : exprt{not_exprt{call}};
        }
        else
          cmp = (op == "In") ? exprt{false_exprt{}} : exprt{true_exprt{}};
      }
      else
      {
        log_overapprox(
          "'in' operator on unsupported container: returning constant");
        cmp = (op == "In") ? exprt{false_exprt{}} : exprt{true_exprt{}};
      }
    }
    else if(op == "Is")
    {
      // PLR §6.10.3: Identity comparison
      // For tagged unions, "x is None" checks tag == NONE
      if(
        is_python_value_type(current_left.type()) &&
        is_python_none(right, symbol_table))
      {
        cmp = python_value_is(current_left, python_type_tagt::NONE);
        goto done_cmp;
      }
      if(
        is_python_value_type(right.type()) &&
        is_python_none(current_left, symbol_table))
      {
        cmp = python_value_is(right, python_type_tagt::NONE);
        goto done_cmp;
      }
      // PLR §6.13: 'x is None' for typed-numeric / typed-string /
      // typed-list / typed-dict slots recognises the per-target-
      // type None marker that coerce_to_typed_slot emits at
      // call/assign/return boundaries. See coerce_to_typed_slot
      // for the marker conventions.
      if(is_python_none(right, symbol_table))
      {
        // PLR §3.2: None is only ever tagged; no value of a typed
        // numeric slot is None.
        if(
          current_left.type().id() == ID_signedbv ||
          current_left.type().id() == ID_integer ||
          current_left.type().id() == ID_floatbv)
        {
          cmp = false_exprt{};
          goto done_cmp;
        }
        if(is_python_string_type(current_left.type()))
        {
          cmp = equal_exprt{
            member_exprt{
              current_left, "data", pointer_typet{unsignedbv_typet{8}, 64}},
            null_pointer_exprt{pointer_typet{unsignedbv_typet{8}, 64}}};
          goto done_cmp;
        }
        if(
          is_python_list_type(current_left.type()) ||
          is_python_dict_type(current_left.type()) ||
          current_left.type().id() == ID_struct ||
          current_left.type().id() == ID_struct_tag)
        {
          // typed-list / typed-dict / class instances: see Eq
          // arm above for why we don't recognise length-0 as
          // None here.
          cmp = false_exprt{};
          goto done_cmp;
        }
      }
      if(is_python_none(current_left, symbol_table))
      {
        // PLR §3.2: None is only ever tagged; no value of a typed
        // numeric slot is None.
        if(
          right.type().id() == ID_signedbv || right.type().id() == ID_integer ||
          right.type().id() == ID_floatbv)
        {
          cmp = false_exprt{};
          goto done_cmp;
        }
        if(is_python_string_type(right.type()))
        {
          cmp = equal_exprt{
            member_exprt{right, "data", pointer_typet{unsignedbv_typet{8}, 64}},
            null_pointer_exprt{pointer_typet{unsignedbv_typet{8}, 64}}};
          goto done_cmp;
        }
        if(
          is_python_list_type(right.type()) ||
          is_python_dict_type(right.type()) || right.type().id() == ID_struct ||
          right.type().id() == ID_struct_tag)
        {
          cmp = false_exprt{};
          goto done_cmp;
        }
      }
      // PLR §6.10.3: lists, dicts, sets, and class instances are
      // distinct heap objects per construction. Two list/dict
      // values referenced through different *names* are different
      // objects unless one was assigned from the other. We don't
      // track aliasing, so this approximation breaks Python's
      // `z = y` aliasing idiom — but on net resolves more
      // soundness gaps (e.g. `[1,2,3] is [1,2,3]` correctly
      // False) than it introduces (`y = x; assert y is x`).
      // Same-symbol comparisons stay True, literal-vs-anything is
      // False, and different-symbol cases are False.
      //
      // PLR 6.10.3, class instances: `is` was falling through to
      // the scalar arm's VALUE equality -- `C(1) is C(1)` with equal
      // fields PROVED (a false proof in the identity cluster). Three
      // sound tiers: both operands dereferences of POINTER symbols
      // (params/self/promoted aliases) compare the pointers -- exact
      // identity, correct for f(a, a) receiver aliasing; both
      // by-value locals use the alias-chain constant below (the same
      // documented approximation as list/dict); mixed
      // pointer-vs-local is statically unknowable -- a sound NONDET
      // (both outcomes explored, never a definite wrong answer).
      {
        // Identity tiers shared with IsNot (try_instance_identity):
        // alias-chain definitional TRUE, pointer equality for
        // by-reference operands, sound nondet for mixed shapes.
        {
          exprt idcmp =
            try_instance_identity(current_left, right, get_location(expr));
          if(idcmp.is_not_nil())
          {
            cmp = std::move(idcmp);
            goto done_cmp;
          }
        }
        const bool left_is_instance =
          !class_name_of_type(current_left.type()).empty();
        const bool right_is_instance =
          !class_name_of_type(right.type()).empty();
        if(
          (left_is_instance && right_is_instance) ||
          ((is_python_list_type(current_left.type()) ||
            is_python_dict_type(current_left.type())) &&
           (is_python_list_type(right.type()) ||
            is_python_dict_type(right.type()))))
        {
          cmp = container_identity(current_left, right, get_location(expr));
          goto done_cmp;
        }
      }
      {
        exprt sid = scalar_identity(current_left, right, get_location(expr));
        if(sid.is_not_nil())
        {
          cmp = std::move(sid);
          goto done_cmp;
        }
      }
      if(current_left.type() != right.type())
        right = safe_typecast(right, current_left.type());
      // PLR §6.10.3: identity on non-None scalars is implementation-
      // defined (CPython caches small ints, interns some strings), so
      // equal int/float/str values may or may not be the same object.
      // We have no per-object model for scalars, so `is` degrades to
      // value equality here — warn so the result is not silently
      // trusted as true identity.
      {
        const typet &lt = current_left.type();
        if(
          lt.id() == ID_signedbv || lt.id() == ID_integer ||
          lt.id() == ID_floatbv || is_python_string_type(lt))
          log.warning() << "`is` on non-None scalar operands is modeled as "
                           "value equality; CPython object identity for equal "
                           "int/float/str values is implementation-defined and "
                           "not modeled"
                        << messaget::eom;
      }
      {
        // Guard the raw equality against mixed representations
        // (e.g. a pointer-typed call result vs a scalar) -- cast
        // the right operand rather than crash in equal_exprt.
        exprt r2 = right;
        if(current_left.type() != r2.type())
          r2 = safe_typecast(std::move(r2), current_left.type());
        cmp = equal_exprt{current_left, std::move(r2)};
      }
    }
    else if(op == "IsNot")
    {
      // PLR 6.10.3: `is not` on class instances = NOT the shared
      // identity tiers (try_instance_identity) -- previously this
      // arm fell through to VALUE inequality for instances (the
      // same false-proof family as the Is arm).
      {
        exprt idcmp =
          try_instance_identity(current_left, right, get_location(expr));
        if(idcmp.is_not_nil())
        {
          cmp = not_exprt{std::move(idcmp)};
          goto done_cmp;
        }
      }
      // PLR §6.10.3: "x is not None" checks tag != NONE
      if(
        is_python_value_type(current_left.type()) &&
        is_python_none(right, symbol_table))
      {
        cmp = not_exprt{python_value_is(current_left, python_type_tagt::NONE)};
        goto done_cmp;
      }
      if(
        is_python_value_type(right.type()) &&
        is_python_none(current_left, symbol_table))
      {
        cmp = not_exprt{python_value_is(right, python_type_tagt::NONE)};
        goto done_cmp;
      }
      // PLR §6.13: 'x is not None' for typed-numeric / typed-
      // string / typed-list / typed-dict slots — negation of
      // the typed-slot None-marker recognition. See
      // coerce_to_typed_slot for marker conventions.
      if(is_python_none(right, symbol_table))
      {
        // PLR §3.2: None is only ever tagged; no value of a typed
        // numeric slot is None.
        if(
          current_left.type().id() == ID_signedbv ||
          current_left.type().id() == ID_integer ||
          current_left.type().id() == ID_floatbv)
        {
          cmp = true_exprt{};
          goto done_cmp;
        }
        if(is_python_string_type(current_left.type()))
        {
          cmp = notequal_exprt{
            member_exprt{
              current_left, "data", pointer_typet{unsignedbv_typet{8}, 64}},
            null_pointer_exprt{pointer_typet{unsignedbv_typet{8}, 64}}};
          goto done_cmp;
        }
        if(
          is_python_list_type(current_left.type()) ||
          is_python_dict_type(current_left.type()) ||
          current_left.type().id() == ID_struct ||
          current_left.type().id() == ID_struct_tag)
        {
          // typed-list / typed-dict / class instances: see Eq
          // arm above for why we don't recognise length-0 as
          // None here.
          cmp = true_exprt{};
          goto done_cmp;
        }
      }
      if(is_python_none(current_left, symbol_table))
      {
        // PLR §3.2: None is only ever tagged; no value of a typed
        // numeric slot is None.
        if(
          right.type().id() == ID_signedbv || right.type().id() == ID_integer ||
          right.type().id() == ID_floatbv)
        {
          cmp = true_exprt{};
          goto done_cmp;
        }
        if(is_python_string_type(right.type()))
        {
          cmp = notequal_exprt{
            member_exprt{right, "data", pointer_typet{unsignedbv_typet{8}, 64}},
            null_pointer_exprt{pointer_typet{unsignedbv_typet{8}, 64}}};
          goto done_cmp;
        }
        if(
          is_python_list_type(right.type()) ||
          is_python_dict_type(right.type()) || right.type().id() == ID_struct ||
          right.type().id() == ID_struct_tag)
        {
          cmp = true_exprt{};
          goto done_cmp;
        }
      }
      // PLR §6.10.3: list/dict 'x is not y' — same logic as 'is'
      // but inverted. Different-symbol or literal-on-either-side
      // is True; same symbol (or alias chain) is False.
      if(
        (is_python_list_type(current_left.type()) ||
         is_python_dict_type(current_left.type())) &&
        (is_python_list_type(right.type()) ||
         is_python_dict_type(right.type())))
      {
        cmp = not_exprt{
          container_identity(current_left, right, get_location(expr))};
        goto done_cmp;
      }
      {
        exprt sid = scalar_identity(current_left, right, get_location(expr));
        if(sid.is_not_nil())
        {
          cmp = not_exprt{std::move(sid)};
          goto done_cmp;
        }
      }
      if(current_left.type() != right.type())
        right = safe_typecast(right, current_left.type());
      {
        const typet &lt = current_left.type();
        if(
          lt.id() == ID_signedbv || lt.id() == ID_integer ||
          lt.id() == ID_floatbv || is_python_string_type(lt))
          log.warning() << "`is not` on non-None scalar operands is modeled "
                           "as value inequality; CPython object identity for "
                           "equal int/float/str values is implementation-"
                           "defined and not modeled"
                        << messaget::eom;
      }
      cmp = notequal_exprt{current_left, right};
    }
    else
    {
      log.warning() << "Unsupported comparison operator: " << op
                    << messaget::eom;
      return side_effect_expr_nondett{bool_typet{}, source_locationt{}};
    }

  done_cmp:
    // PLR §6.10.1: when comparing python_value with a typed value
    // via Eq/NotEq, the tag must match. Otherwise the unwrap of
    // the wrong slot reads garbage that may coincidentally equal
    // the typed operand. AND in the tag predicate(s) recorded
    // before the unwrap step.
    if(op == "Eq" && (!left_tag_pred.is_nil() || !right_tag_pred.is_nil()))
    {
      exprt guard = true_exprt{};
      if(!left_tag_pred.is_nil())
        guard = and_exprt{guard, left_tag_pred};
      if(!right_tag_pred.is_nil())
        guard = and_exprt{guard, right_tag_pred};
      cmp = and_exprt{guard, cmp};
    }
    else if(
      op == "NotEq" && (!left_tag_pred.is_nil() || !right_tag_pred.is_nil()))
    {
      // NotEq: 'v != x' is True if (tag mismatch) OR (tag-match AND val !=).
      exprt guard = true_exprt{};
      if(!left_tag_pred.is_nil())
        guard = and_exprt{guard, left_tag_pred};
      if(!right_tag_pred.is_nil())
        guard = and_exprt{guard, right_tag_pred};
      cmp = or_exprt{not_exprt{guard}, cmp};
    }
    if(result.is_nil())
      result = cmp;
    else
      result = and_exprt{result, cmp};

    current_left = right;
  }

  return result;
}

exprt python_convertert::string_compare_to(const exprt &a, const exprt &b)
{
  // A query (an int result and no result string), so safe in loops.
  auto as_str_struct = [](const exprt &s) -> exprt
  {
    if(s.type().id() == ID_string)
      return s;
    if(s.id() == ID_struct && s.operands().size() == 2)
      return s;
    return struct_exprt(
      {member_exprt(s, "length", signedbv_typet{64}),
       member_exprt(s, "data", pointer_typet(unsignedbv_typet{8}, 64))},
      s.type());
  };
  const exprt l = as_str_struct(a);
  const exprt r = as_str_struct(b);
  // Refined: 64 bits, which the length difference fits in. Native: the
  // 32 bits of the existing native comparisons, which smt2_conv lowers to
  // str.< and str.<=.
  const signedbv_typet res_t{l.type().id() == ID_string ? 32u : 64u};
  const irep_idt fn{ID_cprover_string_compare_to_func};
  if(symbol_table.lookup(fn) == nullptr)
  {
    symbolt fs{
      fn, mathematical_function_typet({l.type(), r.type()}, res_t), "python"};
    fs.base_name = id2string(fn);
    symbol_table.add(fs);
  }
  function_application_exprt app{
    symbol_table.lookup_ref(fn).symbol_expr(), {l, r}};
  app.type() = res_t;
  static unsigned cmp_ctr = 0;
  const std::string nm = "__str_cmp_" + std::to_string(cmp_ctr++);
  const irep_idt rid{qualify_name(nm)};
  if(symbol_table.lookup(rid) == nullptr)
  {
    symbolt rs{rid, res_t, "python"};
    rs.base_name = nm;
    rs.is_lvalue = true;
    rs.is_state_var = true;
    symbol_table.add(rs);
  }
  const symbol_exprt res = symbol_table.lookup_ref(rid).symbol_expr();
  pending_checks.push_back(code_frontend_assignt{res, app});
  return res;
}

namespace
{
bool is_int_like_type(const typet &t)
{
  return t.id() == ID_signedbv || t.id() == ID_unsignedbv ||
         t.id() == ID_bool || t.id() == ID_integer;
}

irep_idt relation_of(const std::string &op)
{
  return op == "Lt" ? ID_lt : op == "LtE" ? ID_le : op == "Gt" ? ID_gt : ID_ge;
}

/// An int-like value as a wide int (128 bits, or the integers).
exprt widen_int(const exprt &e, const typet &wide)
{
  if(e.type().id() == ID_bool)
    return if_exprt{e, from_integer(1, wide), from_integer(0, wide)};
  return typecast_exprt::conditional_cast(e, wide);
}
} // namespace

std::optional<exprt> python_convertert::python_order_compare(
  const std::string &op,
  const exprt &a,
  const exprt &b,
  const source_locationt &loc,
  unsigned depth)
{
  if(depth > 4)
    return std::nullopt;
  // A native SMT string held in a container is a handle (an id of 64
  // bits): ordered by the string it denotes, not as an int (the ids'
  // order made sorted(["b", "a"]) keep its order).
  if(
    is_python_string_handle_type(a.type()) ||
    is_python_string_handle_type(b.type()))
    return python_order_compare(
      op,
      is_python_string_handle_type(a.type())
        ? python_string_handle_denotation(a)
        : a,
      is_python_string_handle_type(b.type())
        ? python_string_handle_denotation(b)
        : b,
      loc,
      depth + 1);
  const irep_idt rel = relation_of(op);
  const typet &ta = a.type();
  const typet &tb = b.type();
  // Numbers.
  if(
    (is_int_like_type(ta) || ta.id() == ID_floatbv) &&
    (is_int_like_type(tb) || tb.id() == ID_floatbv))
  {
    if(is_int_like_type(ta) && is_int_like_type(tb))
    {
      const typet wide = ta.id() == ID_integer || tb.id() == ID_integer
                           ? typet{integer_typet{}}
                           : typet{signedbv_typet{128}};
      return binary_relation_exprt{widen_int(a, wide), rel, widen_int(b, wide)};
    }
    if(ta.id() == ID_floatbv && tb.id() == ID_floatbv)
    {
      if(ta == tb)
        return binary_relation_exprt{a, rel, b};
      return binary_relation_exprt{
        typecast_exprt::conditional_cast(a, double_type()),
        rel,
        typecast_exprt::conditional_cast(b, double_type())};
    }
    // An int and a float, compared exactly (CPython compares the values,
    // not a rounding of the int): the int's nearest double decides unless
    // it equals the float, which is then an integer, compared as one.
    // (Rounding is monotonic, so a strict result on the doubles holds for
    // the values.)
    const bool int_left = is_int_like_type(ta);
    const exprt &i = int_left ? a : b;
    const exprt &f = int_left ? b : a;
    const exprt fd = typecast_exprt::conditional_cast(f, double_type());
    if(i.type().id() == ID_integer)
    {
      // Unbounded ints: by the int's roundings to doubles
      static const std::map<irep_idt, irep_idt> mirrored{
        {ID_lt, ID_gt}, {ID_le, ID_ge}, {ID_gt, ID_lt}, {ID_ge, ID_le}};
      return integer_float_relation(i, int_left ? rel : mirrored.at(rel), fd);
    }
    const signedbv_typet w{128};
    const exprt iw = widen_int(i, w);
    const exprt id = typecast_exprt{iw, double_type()};
    const exprt fw = typecast_exprt{fd, w};
    const exprt l_d = int_left ? id : fd, r_d = int_left ? fd : id;
    const exprt l_w = int_left ? iw : fw, r_w = int_left ? fw : iw;
    return if_exprt{
      ieee_float_equal_exprt{id, fd},
      binary_relation_exprt{l_w, rel, r_w},
      binary_relation_exprt{l_d, rel, r_d}};
  }
  // str.
  if(is_python_string_type(ta) && is_python_string_type(tb))
  {
    const exprt c = string_compare_to(a, b);
    return binary_relation_exprt{c, rel, from_integer(0, c.type())};
  }
  // Tuples.
  if(is_python_tuple_type(ta) && is_python_tuple_type(tb))
  {
    const auto &ca = to_struct_type(ta).components();
    const auto &cb = to_struct_type(tb).components();
    const std::size_t n = std::min(ca.size(), cb.size());
    // All shared elements equal: the lengths decide.
    exprt result = binary_relation_exprt{
      from_integer(ca.size(), signedbv_typet{64}),
      rel,
      from_integer(cb.size(), signedbv_typet{64})};
    for(std::size_t k = n; k-- > 0;)
    {
      const exprt ea = member_exprt{a, ca[k].get_name(), ca[k].type()};
      const exprt eb = member_exprt{b, cb[k].get_name(), cb[k].type()};
      const auto eq = python_order_equal(ea, eb, depth + 1);
      const auto r = python_order_compare(op, ea, eb, loc, depth + 1);
      if(!eq.has_value() || !r.has_value())
        return std::nullopt;
      result = if_exprt{*eq, result, *r};
    }
    return simplify_expr(result, namespacet{symbol_table});
  }
  // Runtime-typed values.
  if(is_python_value_type(ta) && is_python_value_type(tb))
  {
    auto is_intlike = [&](const exprt &v)
    {
      return or_exprt{
        python_value_is(v, python_type_tagt::INT),
        python_value_is(v, python_type_tagt::BOOL)};
    };
    auto is_num = [&](const exprt &v)
    {
      return or_exprt{
        is_intlike(v), python_value_is(v, python_type_tagt::FLOAT)};
    };
    auto is_str = [&](const exprt &v)
    { return python_value_is(v, python_type_tagt::STR); };
    auto ival = [&](const exprt &v) -> exprt
    {
      return if_exprt{
        python_value_is(v, python_type_tagt::BOOL),
        if_exprt{
          typecast_exprt{python_value_bool(v), bool_typet{}},
          from_integer(1, python_int_type()),
          from_integer(0, python_int_type())},
        typecast_exprt::conditional_cast(
          python_value_int(v), python_int_type())};
    };
    auto num = [&](const exprt &v) -> exprt
    {
      return if_exprt{
        python_value_is(v, python_type_tagt::FLOAT),
        python_value_float(v),
        typecast_exprt{ival(v), double_type()}};
    };
    // A number and a str do not compare, nor a number or a str and a
    // builtin container or complex number (TypeError; an instance may
    // define the comparison, its result is left open).
    auto is_other_builtin = [&](const exprt &v)
    {
      return or_exprt{
        or_exprt{
          python_value_is(v, python_type_tagt::LIST),
          python_value_is(v, python_type_tagt::DICT)},
        or_exprt{
          or_exprt{
            python_value_is(v, python_type_tagt::SET),
            python_value_is(v, python_type_tagt::TUPLE)},
          python_value_is(v, python_type_tagt::COMPLEX)}};
    };
    auto is_num_or_str = [&](const exprt &v)
    { return or_exprt{is_num(v), is_str(v)}; };
    emit_conditional_exception(
      or_exprt{
        or_exprt{
          and_exprt{is_num(a), is_str(b)}, and_exprt{is_str(a), is_num(b)}},
        or_exprt{
          and_exprt{is_num_or_str(a), is_other_builtin(b)},
          and_exprt{is_other_builtin(a), is_num_or_str(b)}}},
      "TypeError");
    const auto ints =
      python_order_compare(op, ival(a), ival(b), loc, depth + 1);
    // An int and a float compare exactly (through the int-float case
    // above, not a rounding of the int to a double).
    const auto int_float =
      python_order_compare(op, ival(a), python_value_float(b), loc, depth + 1);
    const auto float_int =
      python_order_compare(op, python_value_float(a), ival(b), loc, depth + 1);
    const exprt is_float_a = python_value_is(a, python_type_tagt::FLOAT);
    const exprt is_float_b = python_value_is(b, python_type_tagt::FLOAT);
    const exprt strs = [&]()
    {
      const exprt c =
        string_compare_to(python_value_str(a), python_value_str(b));
      return exprt{binary_relation_exprt{c, rel, from_integer(0, c.type())}};
    }();
    (void)num;
    return if_exprt{
      and_exprt{is_intlike(a), is_intlike(b)},
      *ints,
      if_exprt{
        and_exprt{is_intlike(a), is_float_b},
        *int_float,
        if_exprt{
          and_exprt{is_float_a, is_intlike(b)},
          *float_int,
          if_exprt{
            and_exprt{is_float_a, is_float_b},
            binary_relation_exprt{
              python_value_float(a), rel, python_value_float(b)},
            if_exprt{
              and_exprt{is_str(a), is_str(b)},
              strs,
              side_effect_expr_nondett{bool_typet{}, loc}}}}}};
  }
  return std::nullopt;
}

std::optional<exprt> python_convertert::python_order_equal(
  const exprt &a,
  const exprt &b,
  unsigned depth)
{
  if(depth > 4)
    return std::nullopt;
  const typet &ta = a.type();
  const typet &tb = b.type();
  if(is_int_like_type(ta) && is_int_like_type(tb))
  {
    const typet wide = ta.id() == ID_integer || tb.id() == ID_integer
                         ? typet{integer_typet{}}
                         : typet{signedbv_typet{128}};
    return equal_exprt{widen_int(a, wide), widen_int(b, wide)};
  }
  if(
    (is_int_like_type(ta) || ta.id() == ID_floatbv) &&
    (is_int_like_type(tb) || tb.id() == ID_floatbv))
  {
    if(ta.id() == ID_floatbv && tb.id() == ID_floatbv)
    {
      const exprt ad = typecast_exprt::conditional_cast(a, double_type());
      const exprt bd = typecast_exprt::conditional_cast(b, double_type());
      // Two NaNs are equal when they are the same object.
      return or_exprt{
        ieee_float_equal_exprt{ad, bd},
        and_exprt{
          isnan_exprt{ad},
          isnan_exprt{bd},
          side_effect_expr_nondett{bool_typet{}, source_locationt{}}}};
    }
    const exprt &i = is_int_like_type(ta) ? a : b;
    const exprt &f = is_int_like_type(ta) ? b : a;
    const exprt fd = typecast_exprt::conditional_cast(f, double_type());
    if(i.type().id() == ID_integer)
      return integer_float_relation(i, ID_equal, fd);
    const signedbv_typet w{128};
    const exprt iw = widen_int(i, w);
    return and_exprt{
      ieee_float_equal_exprt{typecast_exprt{iw, double_type()}, fd},
      equal_exprt{iw, typecast_exprt{fd, w}}};
  }
  if(is_python_string_type(ta) && is_python_string_type(tb))
    return typecast_exprt::conditional_cast(string_equal(a, b), bool_typet{});
  if(is_python_tuple_type(ta) && is_python_tuple_type(tb))
  {
    const auto &ca = to_struct_type(ta).components();
    const auto &cb = to_struct_type(tb).components();
    if(ca.size() != cb.size())
      return exprt{false_exprt{}};
    exprt::operandst conj;
    for(std::size_t k = 0; k < ca.size(); ++k)
    {
      const auto e = python_order_equal(
        member_exprt{a, ca[k].get_name(), ca[k].type()},
        member_exprt{b, cb[k].get_name(), cb[k].type()},
        depth + 1);
      if(!e.has_value())
        return std::nullopt;
      conj.push_back(*e);
    }
    return conjunction(conj);
  }
  if(is_python_value_type(ta) && is_python_value_type(tb))
    return typecast_exprt::conditional_cast(value_equal(a, b), bool_typet{});
  // A tagged value and a list or tuple (an element of a tuple holding a
  // shared list, say), or two lists: compared as tagged values (the boxed
  // list or tuple is compared element by element, value_equal).
  auto boxable = [](const typet &t)
  {
    return is_python_value_type(t) || is_python_list_type(t) ||
           is_python_tuple_type(t);
  };
  if(
    boxable(ta) && boxable(tb) &&
    (is_python_value_type(ta) || is_python_value_type(tb) ||
     (is_python_list_type(ta) && is_python_list_type(tb))))
  {
    const exprt wa = is_python_value_type(ta) ? a : wrap_value(a);
    const exprt wb = is_python_value_type(tb) ? b : wrap_value(b);
    return typecast_exprt::conditional_cast(value_equal(wa, wb), bool_typet{});
  }
  return std::nullopt;
}

exprt python_convertert::bitmap_set_equals_list_set(
  const exprt &bitmap_set,
  const exprt &list_set)
{
  const signedbv_typet i64{64};
  const unsignedbv_typet u64{64};
  const member_exprt bitmap{bitmap_set, "bitmap", u64};
  const member_exprt offset{bitmap_set, "offset", i64};
  const auto &dt =
    to_array_type(to_struct_type(list_set.type()).components()[1].type());
  const member_exprt len{list_set, "length", i64};
  const member_exprt data{list_set, "data", dt};
  // An int v is in the bitmap: offset <= v < offset + 64 and its bit set.
  auto has_int = [&](const exprt &v) -> exprt
  {
    // In the int's own domain (a mathematical int under
    // --python-unbounded-ints), so a large int is not wrapped into range.
    const typet &wt = v.type().id() == ID_integer ? v.type() : typet{i64};
    const exprt w = typecast_exprt::conditional_cast(v, wt);
    const exprt rel =
      minus_exprt{w, typecast_exprt::conditional_cast(offset, wt)};
    return and_exprt{
      binary_relation_exprt{rel, ID_ge, from_integer(0, wt)},
      binary_relation_exprt{rel, ID_lt, from_integer(64, wt)},
      notequal_exprt{
        bitand_exprt{
          lshr_exprt{bitmap, typecast_exprt{rel, u64}}, from_integer(1, u64)},
        from_integer(0, u64)}};
  };
  // Some bool, for an element whose value the bitmap may hold without the
  // comparison being decided here (a float equal to an int).
  auto open = [&]() -> exprt
  {
    static unsigned ctr = 0;
    const std::string nm = "__set_bridge_nd_" + std::to_string(ctr++);
    const irep_idt id{qualify_name(nm)};
    if(symbol_table.lookup(id) == nullptr)
    {
      symbolt s{id, bool_typet{}, "python"};
      s.base_name = nm;
      s.is_lvalue = true;
      s.is_state_var = true;
      symbol_table.add(s);
    }
    const symbol_exprt se = symbol_table.lookup_ref(id).symbol_expr();
    pending_checks.push_back(code_frontend_assignt{
      se, side_effect_expr_nondett{bool_typet{}, source_locationt{}}});
    return se;
  };
  const typet &et = dt.element_type();
  exprt::operandst all{
    equal_exprt{typecast_exprt{popcount_exprt{bitmap, i64}, i64}, len}};
  for(std::size_t i = 0; i < PYTHON_MAX_LIST_LENGTH; i++)
  {
    const exprt idx = from_integer(i, i64);
    const exprt el = index_exprt{data, idx};
    exprt in;
    if(et.id() == ID_signedbv || et.id() == ID_unsignedbv)
      in = has_int(el);
    else if(et.id() == ID_bool)
      in = has_int(typecast_exprt{el, i64});
    else if(is_python_value_type(et))
      in = if_exprt{
        python_value_is(el, python_type_tagt::INT),
        has_int(python_value_int(el)),
        if_exprt{
          python_value_is(el, python_type_tagt::BOOL),
          has_int(typecast_exprt{
            notequal_exprt{
              python_value_bool(el), from_integer(0, signedbv_typet{32})},
            i64}),
          if_exprt{
            python_value_is(el, python_type_tagt::FLOAT),
            open(),
            exprt{false_exprt{}}}}};
    else if(et.id() == ID_floatbv)
      in = open();
    else
      in = false_exprt{};
    all.push_back(or_exprt{binary_relation_exprt{idx, ID_ge, len}, in});
  }
  return conjunction(all);
}
