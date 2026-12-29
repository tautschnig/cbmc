/// Python to GOTO converter — BinOp (PLR §6.7 / §6.8 / §6.9),
/// UnaryOp (PLR §6.6), and BoolOp (PLR §6.11) implementation.
///
/// Extracted from python_converter.cpp to reduce the main file size.
/// All logic and class-member state remains unchanged — this file is
/// a pure source-split.

#include <util/arith_tools.h>
#include <util/bitvector_expr.h>
#include <util/bitvector_types.h>
#include <util/c_types.h>
#include <util/expr_util.h>
#include <util/floatbv_expr.h>
#include <util/ieee_float.h>
#include <util/json.h>
#include <util/mathematical_expr.h>
#include <util/mathematical_types.h>
#include <util/namespace.h>
#include <util/pointer_expr.h>
#include <util/simplify_expr.h>
#include <util/std_code.h>
#include <util/std_expr.h>
#include <util/std_types.h>
#include <util/symbol.h>

#include "python_converter.h"
#include "python_converter_helpers.h"
#include "python_types.h"
#include "python_value_type.h"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>

// PLR §6.7: Binary arithmetic operations
// PLR §6.8: Shifting operations
// PLR §6.9: Binary bitwise operations

// PLR §6.7: the operand-type verdict for a binary/augmented operator, SHARED by
// convert_bin_op and binop_operand_type_error so the rule lives in ONE place.
// `ok` = compatible; `nondet` = incompatible but AMBIGUOUS in our model (return
// nondet, don't flag — e.g. set-vs-int bitwise, where a "set" may be a
// nondet-int-backed value); `error` = a PROVABLE TypeError (emit).
// Any/`python_value` operands are never `error`.
namespace
{
enum class binop_verdict
{
  ok,
  nondet,
  error
};

binop_verdict compute_binop_verdict(
  const std::string &op,
  const exprt &left,
  const exprt &right,
  bool ref_mutables)
{
  const bool l_is_list = is_python_list_type(left.type());
  const bool r_is_list = is_python_list_type(right.type());
  const bool l_is_tuple = is_python_tuple_type(left.type());
  const bool r_is_tuple = is_python_tuple_type(right.type());
  const bool l_is_dict = is_python_dict_type(left.type());
  const bool r_is_dict = is_python_dict_type(right.type());
  const bool l_is_set = is_python_set_type(left.type());
  const bool r_is_set = is_python_set_type(right.type());
  const bool l_is_str = is_python_string_type(left.type());
  const bool r_is_str = is_python_string_type(right.type());
  const bool l_is_complex =
    left.type().id() == ID_struct &&
    to_struct_type(left.type()).get_tag() == "python_complex";
  const bool r_is_complex =
    right.type().id() == ID_struct &&
    to_struct_type(right.type()).get_tag() == "python_complex";
  // PLR §3.2: a PROVABLE None operand (constant None) supports no arithmetic /
  // bitwise operator. A python_value that only MIGHT be None at runtime is not
  // flagged (is_python_none_constant is false for a non-constant).
  const bool l_is_none = is_python_none_constant(left);
  const bool r_is_none = is_python_none_constant(right);
  const bool l_is_num =
    left.type().id() == ID_signedbv || left.type().id() == ID_integer ||
    left.type().id() == ID_floatbv || left.type().id() == ID_bool;
  const bool r_is_num =
    right.type().id() == ID_signedbv || right.type().id() == ID_integer ||
    right.type().id() == ID_floatbv || right.type().id() == ID_bool;
  const bool l_is_float = left.type().id() == ID_floatbv;
  const bool r_is_float = right.type().id() == ID_floatbv;
  const bool l_is_intlike = left.type().id() == ID_signedbv ||
                            left.type().id() == ID_integer ||
                            left.type().id() == ID_bool;
  const bool r_is_intlike = right.type().id() == ID_signedbv ||
                            right.type().id() == ID_integer ||
                            right.type().id() == ID_bool;
  const bool bitwise_op = op == "BitAnd" || op == "BitOr" || op == "BitXor" ||
                          op == "LShift" || op == "RShift";
  const bool l_is_value = is_python_value_type(left.type());
  const bool r_is_value = is_python_value_type(right.type());
  bool incompatible = false;
  // PLR 6.7: a tagged operand may be a list (or a str) at run time:
  // tagged_arithmetic decides by its tag.
  (void)ref_mutables;
  if(l_is_list && !r_is_list)
    if(
      !(op == "Mult" && (r_is_intlike || r_is_value)) &&
      !(op == "Add" && r_is_value))
      incompatible = true;
  if(r_is_list && !l_is_list)
    if(
      !(op == "Mult" && (l_is_intlike || l_is_value)) &&
      !(op == "Add" && l_is_value))
      incompatible = true;
  // PLR §6.3: a tuple mixed with a concrete non-tuple is a TypeError for + (and
  // only tuple*int repetition is valid for *). tuple+tuple concat is handled
  // before this verdict; python_value stays dynamic (may hold a tuple). This
  // also prevents the mistyped `tuple(iterable)` nondet (currently a python_int)
  // from reaching the arithmetic builder as `int + tuple` and tripping the
  // CBMC-core "add/sub with mixed types" invariant (a crash).
  if(l_is_tuple != r_is_tuple && !l_is_value && !r_is_value)
    if(!(op == "Mult" && (l_is_tuple ? r_is_intlike : l_is_intlike)))
      incompatible = true;
  if(l_is_dict != r_is_dict)
    incompatible = true;
  if(l_is_set != r_is_set && (l_is_num || r_is_num))
    incompatible = true;
  if(l_is_str && !r_is_str)
    if(
      !(op == "Mult" && (r_is_intlike || r_is_value)) &&
      !(op == "Add" && r_is_value))
      incompatible = true;
  if(r_is_str && !l_is_str)
    if(
      !(op == "Mult" && (l_is_intlike || l_is_value)) &&
      !(op == "Add" && l_is_value))
      incompatible = true;
  if(l_is_str && r_is_str && op == "Mult")
    incompatible = true;
  if(l_is_complex && (r_is_str || r_is_list || r_is_dict))
    incompatible = true;
  if(r_is_complex && (l_is_str || l_is_list || l_is_dict))
    incompatible = true;
  if(bitwise_op && (l_is_float || r_is_float))
    incompatible = true;
  if(l_is_none || r_is_none) // None supports no arithmetic/bitwise operator
    incompatible = true;
  // str % values is str.__mod__: defined for every right operand.
  if(l_is_str && op == "Mod")
    incompatible = false;
  if(!incompatible)
    return binop_verdict::ok;
  const bool arith = op == "Add" || op == "Sub" || op == "Mult" ||
                     op == "Div" || op == "FloorDiv" || op == "Mod" ||
                     op == "Pow";
  // A bitwise/shift operator with a CONCRETE operand that is definitely NOT a
  // set is an unambiguous TypeError: float / str / None / dict / complex.
  const bool l_bad_bitwise =
    l_is_float || l_is_str || l_is_dict || l_is_none || l_is_complex;
  const bool r_bad_bitwise =
    r_is_float || r_is_str || r_is_dict || r_is_none || r_is_complex;
  // PLR §6.10.1 / §3.2: a bitwise/shift op is valid only between two int-likes
  // or (for &|^) two sets. So an int-like operand combined with a REAL `list`
  // is always a TypeError (`1 & [1]`). A non-int set literal is modelled as a
  // python_list, so we EXCLUDE a `list` operand that is set-semantic-tagged
  // (`#python_set_semantic`, set by the set-literal builder): `set|set` (incl.
  // `frozenset(..) | {..}`) must stay nondet. A set stored in a symbol loses the
  // tag but `int & set` is *also* a TypeError, so firing on it is still sound;
  // the only excluded case is a provable set literal, which keeps `set|set`
  // from mis-firing. A concrete BITMAP set operand (`is_python_set_type`) is
  // likewise not treated as a real list.
  const bool l_real_list =
    l_is_list && !l_is_set && !left.get_bool("#python_set_semantic");
  const bool r_real_list =
    r_is_list && !r_is_set && !right.get_bool("#python_set_semantic");
  const bool bitwise_int_vs_real_list =
    bitwise_op &&
    ((l_is_intlike && r_real_list) || (r_is_intlike && l_real_list));
  const bool fire = arith || l_is_none || r_is_none ||
                    (bitwise_op && (l_bad_bitwise || r_bad_bitwise)) ||
                    bitwise_int_vs_real_list;
  return fire ? binop_verdict::error : binop_verdict::nondet;
}
} // namespace

// PLR §6.7: whether `op` on these operand types is a PROVABLE TypeError. Shares
// compute_binop_verdict with convert_bin_op; used by the augmented-assign path.
bool python_convertert::binop_operand_type_error(
  const std::string &op,
  const exprt &left,
  const exprt &right) const
{
  // (an immutable left operand: `x op= y` is `x = x op y`, so the table of
  // the binary operators decides; a list, set or dict has in-place forms)
  using K = builtin_kindt;
  const K lk = builtin_operand_kind(left), rk = builtin_operand_kind(right);
  const bool immutable = lk == K::BOOL || lk == K::INT || lk == K::FLOAT ||
                         lk == K::COMPLEX || lk == K::STR || lk == K::TUPLE ||
                         lk == K::NONE;
  if(immutable && rk != K::UNKNOWN && !builtin_binop_defined(op, lk, rk))
    return true;
  return compute_binop_verdict(op, left, right, ref_mutables) ==
         binop_verdict::error;
}

python_convertert::builtin_kindt
python_convertert::builtin_operand_kind(const exprt &e) const
{
  using K = builtin_kindt;
  const typet &t = e.type();
  if(is_python_none_constant(e))
    return K::NONE;
  if(is_python_value_type(t) || is_python_string_handle_type(t))
    return K::UNKNOWN;
  if(t.id() == ID_bool)
    return K::BOOL;
  if(t.id() == ID_signedbv || t.id() == ID_integer)
    return K::INT;
  if(t.id() == ID_floatbv)
    return K::FLOAT;
  if(t.id() == ID_struct && to_struct_type(t).get_tag() == "python_complex")
    return K::COMPLEX;
  if(is_python_string_type(t))
    return K::STR;
  if(is_python_tuple_type(t))
    return K::TUPLE;
  if(is_python_dict_type(t))
    return K::DICT;
  if(is_python_set_type(t))
    return K::SET;
  if(is_python_list_type(t))
  {
    // a list, a set held in a list, or bytes: by what the converter knows of
    // the value (a display, a variable's tracked kind)
    const std::string k = container_kind_through_pointer(e);
    return k == "list"                      ? K::LIST
           : k == "set" || k == "frozenset" ? K::SET
           : k == "tuple"                   ? K::TUPLE
                                            : K::UNKNOWN;
  }
  return K::UNKNOWN;
}

bool python_convertert::builtin_binop_defined(
  const std::string &op,
  builtin_kindt l,
  builtin_kindt r)
{
  using K = builtin_kindt;
  const auto intl = [](K k) { return k == K::BOOL || k == K::INT; };
  const auto real = [&](K k) { return intl(k) || k == K::FLOAT; };
  const auto num = [&](K k) { return real(k) || k == K::COMPLEX; };
  const auto seq = [](K k)
  { return k == K::STR || k == K::TUPLE || k == K::LIST; };
  const bool sets = l == K::SET && r == K::SET;
  if(op == "Add")
    return (num(l) && num(r)) || (seq(l) && l == r);
  if(op == "Sub")
    return (num(l) && num(r)) || sets;
  if(op == "Mult")
    return (num(l) && num(r)) || (seq(l) && intl(r)) || (intl(l) && seq(r));
  if(op == "Div" || op == "Pow")
    return num(l) && num(r);
  if(op == "FloorDiv")
    return real(l) && real(r);
  if(op == "Mod")
    return (real(l) && real(r)) || l == K::STR;
  if(op == "LShift" || op == "RShift")
    return intl(l) && intl(r);
  if(op == "BitAnd" || op == "BitXor")
    return (intl(l) && intl(r)) || sets;
  if(op == "BitOr")
    return (intl(l) && intl(r)) || sets || (l == K::DICT && r == K::DICT);
  // `@`: no built-in type has it
  return false;
}

exprt python_convertert::convert_bin_op(const jsont &expr)
{
  // An operand is evaluated once (PLR 6.16), but the lowerings of several
  // operators (%, //, **, the bitwise ones) use an operand more than once.
  // A nondet in it would be a fresh value at each use (`nondet_int() % 10`
  // could be 18), so such an operand is bound to a temporary first.
  auto bind_nondet = [&](exprt &e)
  {
    if(
      e.is_nil() || e.id() == ID_symbol ||
      !has_subexpr(
        e,
        [](const exprt &n)
        {
          return n.id() == ID_side_effect &&
                 to_side_effect_expr(n).get_statement() == ID_nondet;
        }))
      return;
    static unsigned ctr = 0;
    const std::string nm = "__binop_operand_" + std::to_string(ctr++);
    const irep_idt tid{qualify_name(nm)};
    if(symbol_table.lookup(tid) == nullptr)
    {
      symbolt ts{tid, e.type(), "python"};
      ts.base_name = nm;
      ts.is_lvalue = true;
      ts.is_state_var = true;
      ts.is_static_lifetime = current_function.empty();
      symbol_table.add(ts);
    }
    const symbol_exprt t = symbol_table.lookup_ref(tid).symbol_expr();
    pending_checks.push_back(code_frontend_assignt{t, e});
    e = t;
  };
  exprt left = convert_expression(json_member(expr, "left"));
  bind_nondet(left);
  // PLR §6.16 evaluation order: operands are evaluated left-to-right. If the
  // LEFT operand is a side-effecting call AND the RIGHT operand is a READ
  // (Name / Attribute / Subscript) whose value the call could mutate,
  // materialise the left into a temp NOW -- before converting the right -- so
  // the right's read and its tag obligation observe the left's effects. Without
  // this, `e.gm() + e.x` (gm() retags the union field e.x to str) checked e.x's
  // STALE int tag before the call ran (union-use-after-mutation false proof).
  // Gated on the right being a READ so a `f() + g()` (both calls -- e.g.
  // `fib(n-1) + fib(n-2)`) is NOT materialised (the right is freshly computed,
  // not a stale read; and the extra temp hurts recursive-unwinding convergence).
  {
    const std::string rty =
      json_string(json_member(json_member(expr, "right"), "_type"));
    const std::string lty =
      json_string(json_member(json_member(expr, "left"), "_type"));
    const bool right_is_read =
      rty == "Name" || rty == "Attribute" || rty == "Subscript";
    // PLR §6.16: the LEFT operand is evaluated (read) BEFORE the right. If the
    // left is a READ and the right is a side-effecting CALL that could mutate
    // the left's source, the left must be SNAPSHOTTED before the right runs --
    // otherwise the (lazy) symbol reference reads the right's post-mutation
    // value (e.g. `x + g()` where g() rebinds x: r must be the OLD x, not the
    // new one). Covers the direct-call right; an await is treated likewise.
    const bool left_is_read =
      lty == "Name" || lty == "Attribute" || lty == "Subscript";
    const bool right_is_call = rty == "Call" || rty == "Await";
    // Restrict the left-read snapshot to MODULE scope: only a module-level
    // global can be rebound by the right call (a callee cannot rebind a
    // caller's local/param), so snapshotting a function-local left here is
    // unnecessary AND breaks recursive-call unwinding convergence (e.g.
    // `n * fact(n-1)`). At module level the left name IS global -> snapshot.
    const bool left_read_global = left_is_read && current_function.empty();
    if(
      (left.id() == ID_side_effect && right_is_read) ||
      (left_read_global && right_is_call))
    {
      static unsigned binop_lhs_ctr = 0;
      const std::string nm = "__binop_lhs_" + std::to_string(binop_lhs_ctr++);
      const irep_idt tid{qualify_name(nm)};
      if(symbol_table.lookup(tid) == nullptr)
      {
        symbolt s{tid, left.type(), "python"};
        s.base_name = nm;
        s.is_lvalue = true;
        s.is_state_var = true;
        symbol_table.add(s);
      }
      const symbol_exprt lsym = symbol_table.lookup_ref(tid).symbol_expr();
      // Propagate constant tracking from the snapshotted symbol to
      // the temp: the temp holds exactly the PRE-call value the
      // tracking maps describe (the right's side effects may stale
      // the ORIGINAL name's entries, but not this copy). Without
      // this, the snapshot orphaned the trackers and the complex-
      // pow constant fold (and float folds) silently degraded to
      // nondet -- `z ** complex(0, 1)` lost its closed form
      // whenever the exponent was an inline call.
      if(left.id() == ID_symbol)
      {
        const irep_idt src = to_symbol_expr(left).get_identifier();
        auto cli = complex_literals.find(src);
        if(cli != complex_literals.end())
          complex_literals[tid] = cli->second;
        auto fci = float_constants.find(src);
        if(fci != float_constants.end())
          float_constants[tid] = fci->second;
        auto sci = string_constants.find(src);
        if(sci != string_constants.end())
          string_constants[tid] = sci->second;
      }
      // A copy of a set is a set.
      if(may_hold_set(left))
        set_semantic_symbols.insert(tid);
      track_container_kind(tid, left);
      pending_checks.push_back(code_frontend_assignt{lsym, left});
      left = lsym;
    }
  }
  const std::size_t before_right = pending_checks.size();
  exprt right = convert_expression(json_member(expr, "right"));
  keep_earlier_operands({&left}, before_right);
  bind_nondet(right);
  // Instances held by reference dispatch their arithmetic dunders on the
  // objects they point to (see the compare analogue in convert_compare).
  if(left.is_not_nil() && is_instance_pointer(left.type()))
    left = dereference_exprt{left};
  if(right.is_not_nil() && is_instance_pointer(right.type()))
    right = dereference_exprt{right};
  std::string op = json_string(json_member(json_member(expr, "op"), "_type"));

  if(left.is_nil() || right.is_nil())
    return nil_exprt{};
  return convert_bin_op_values(op, std::move(left), std::move(right), expr);
}

exprt python_convertert::convert_bin_op_values(
  const std::string &op,
  exprt left,
  exprt right,
  const jsont &expr)
{
  // PLR 3.3.8: an operand that may be a class instance: its special method
  // (instance_binary_operation; the operands' built-in types below)
  if(auto r = instance_binary_operation(op, left, right, expr))
    return std::move(*r);

  // PLR 3.3.8, 6.7-6.9: operands of known built-in types: the operator is
  // defined for the pairs builtin_binop_defined lists; any other pair raises
  // TypeError
  {
    const builtin_kindt lk = builtin_operand_kind(left),
                        rk = builtin_operand_kind(right);
    if(
      lk != builtin_kindt::UNKNOWN && rk != builtin_kindt::UNKNOWN &&
      !builtin_binop_defined(op, lk, rk))
    {
      emit_conditional_exception(true_exprt{}, "TypeError");
      return side_effect_expr_nondett{python_int_type(), get_location(expr)};
    }
  }

  // Set operators on a set held in a list (sets of strings).
  {
    const exprt set_result = list_set_binary_operation(expr, op, left, right);
    if(set_result.is_not_nil())
      return set_result;
  }

  // PLR §6.3.2: tuple + tuple concatenation. The arithmetic paths below do not
  // handle it -- falling through builds a plus_exprt on tuple STRUCTS, which
  // trips the CBMC-core "add/sub with mixed types" invariant (a crash) when the
  // two tuple types differ (e.g. `tuple(xs) + (3,)`). A tuple's type gives
  // its length and its elements' types: the result's elements are the
  // operands' members (each operand read once). A nondet tuple of the left
  // operand's type was a false proof: `(1,) + (2,) != (1, 2)`.
  const auto tuple_members = [&](const exprt &t) -> exprt::operandst
  {
    if(t.id() == ID_struct)
      return t.operands();
    const exprt b = t.id() == ID_symbol || !has_subexpr(t, ID_side_effect)
                      ? t
                      : evaluate_once(t);
    exprt::operandst ms;
    for(const auto &c : to_struct_type(b.type()).components())
      ms.push_back(member_exprt{b, c.get_name(), c.type()});
    return ms;
  };
  if(
    op == "Add" && is_python_tuple_type(left.type()) &&
    is_python_tuple_type(right.type()))
  {
    left = struct_exprt{tuple_members(left), left.type()};
    right = struct_exprt{tuple_members(right), right.type()};
    {
      struct_typet::componentst comps;
      exprt::operandst vals;
      std::size_t idx = 0;
      const auto append = [&](const exprt &src)
      {
        const auto &st = to_struct_type(src.type());
        for(std::size_t i = 0; i < src.operands().size(); i++)
        {
          comps.push_back(struct_typet::componentt{
            "_" + std::to_string(idx++), st.components()[i].type()});
          vals.push_back(src.operands()[i]);
        }
      };
      append(left);
      append(right);
      struct_typet tt{comps};
      tt.set_tag("python_tuple");
      return struct_exprt{std::move(vals), tt};
    }
  }

  // PLR §6.3.2: tuple * int repetition. Unmodelled, the arithmetic path returned
  // the tuple UNCHANGED, so `t * 0` kept its elements -> len(t*0) != 0 and
  // t.index() found elements when the tuple should be empty (false proofs found
  // by the mutation-oracle). Fold precisely when the tuple is a constant struct
  // and the count is a constant integer (n copies; n<=0 -> the empty tuple);
  // otherwise a sound nondet tuple.
  const auto is_int_like = [](const typet &t) {
    return t.id() == ID_signedbv || t.id() == ID_integer || t.id() == ID_bool;
  };
  if(
    op == "Mult" &&
    ((is_python_tuple_type(left.type()) && is_int_like(right.type())) ||
     (is_python_tuple_type(right.type()) && is_int_like(left.type()))))
  {
    const exprt &tup = is_python_tuple_type(left.type()) ? left : right;
    const exprt &cnt = is_python_tuple_type(left.type()) ? right : left;
    // Resolve a Name to its tracked constant tuple literal.
    const exprt *tval = &tup;
    if(tup.id() == ID_symbol)
    {
      auto it = tuple_literals.find(to_symbol_expr(tup).get_identifier());
      if(it != tuple_literals.end() && it->second.id() == ID_struct)
        tval = &it->second;
    }
    mp_integer n;
    const exprt tmembers = struct_exprt{tuple_members(*tval), tval->type()};
    tval = &tmembers;
    if(cnt.is_constant() && !to_integer(to_constant_expr(cnt), n))
    {
      if(n < 0)
        n = 0;
      const auto &st = to_struct_type(tval->type());
      struct_typet::componentst comps;
      exprt::operandst vals;
      std::size_t idx = 0;
      for(mp_integer k = 0; k < n; ++k)
        for(std::size_t i = 0; i < tval->operands().size(); i++)
        {
          comps.push_back(struct_typet::componentt{
            "_" + std::to_string(idx++), st.components()[i].type()});
          vals.push_back(tval->operands()[i]);
        }
      struct_typet tt{comps};
      tt.set_tag("python_tuple");
      return struct_exprt{std::move(vals), tt};
    }
    // a count known at run time only: a tuple of that length, which a
    // tuple's type cannot hold
    source_locationt nloc = get_location(expr);
    nloc.set_property_class("python-not-encoded");
    nloc.set_comment("a tuple repeated by a count not known statically");
    code_assertt na{false_exprt{}};
    na.add_source_location() = nloc;
    pending_checks.push_back(std::move(na));
    return side_effect_expr_nondett{tup.type(), get_location(expr)};
  }

  // PLR §6.7: type compatibility for binary operators. Python
  // raises TypeError at runtime for mismatched operand types
  // (e.g. int + list). CBMC's solver layers do not tolerate
  // mixed-type arithmetic in GOTO and abort with an invariant.
  // Return a nondet int for obviously incompatible operand
  // combinations so the symex graph stays well-typed; the
  // caller's reasoning continues with an over-approximation.
  {
    // PLR §6.7: shared operand-type verdict (compute_binop_verdict above).
    binop_verdict v = compute_binop_verdict(op, left, right, ref_mutables);
    if(v != binop_verdict::ok)
    {
      // (an operand whose type the representation does not decide: the
      // operator may raise)
      emit_conditional_exception(
        v == binop_verdict::error
          ? exprt{true_exprt{}}
          : exprt{side_effect_expr_nondett{bool_typet{}, get_location(expr)}},
        "TypeError");
      log_overapprox(
        "BinOp " + op + " on incompatible types — returning nondet");
      return side_effect_expr_nondett{python_int_type(), get_location(expr)};
    }
  }

  // PLR §6.7: tag obligation for a tagged-union operand reaching a
  // numeric binary operation. A python_value can hold a str / None /
  // list / dict at runtime; combining such a value with a concrete
  // numeric via +, -, /, //, %, ** raises TypeError under CPython
  // (e.g. None + 1, "x" + 1). The operand-promotion path below would
  // instead read __int_val unconditionally and silently produce a
  // number — a false negative. Emit a CONDITIONAL exception guarded
  // by the operand's RUNTIME tag: it fires exactly when the tag is
  // non-numeric, so there is no false positive when the value happens
  // to be numeric. Mult is excluded (str/list * int is repetition,
  // so a non-numeric tag is legitimate there). The other operand
  // must be a concrete numeric (not itself a union or str) so we do
  // not flag valid str/list concatenation (str-union + str).
  {
    bool arith = op == "Add" || op == "Sub" || op == "Div" ||
                 op == "FloorDiv" || op == "Mod" || op == "Pow";
    // Shift / bitwise ops accept only INT and BOOL operands -- a FLOAT, str,
    // None, etc. behind a tagged union raises TypeError (e.g. `x >> 1` where x
    // is str or float; b3/b5). This is STRICTER than `arith` (which also
    // accepts FLOAT/COMPLEX), so it needs its own int-only obligation.
    bool bitshift = op == "LShift" || op == "RShift" || op == "BitAnd" ||
                    op == "BitOr" || op == "BitXor";
    bool l_val = is_python_value_type(left.type());
    bool r_val = is_python_value_type(right.type());
    bool l_num = left.type().id() == ID_signedbv ||
                 left.type().id() == ID_integer ||
                 left.type().id() == ID_floatbv || left.type().id() == ID_bool;
    bool r_num =
      right.type().id() == ID_signedbv || right.type().id() == ID_integer ||
      right.type().id() == ID_floatbv || right.type().id() == ID_bool;
    bool l_int = left.type().id() == ID_signedbv ||
                 left.type().id() == ID_integer || left.type().id() == ID_bool;
    bool r_int = right.type().id() == ID_signedbv ||
                 right.type().id() == ID_integer ||
                 right.type().id() == ID_bool;
    auto tag_is_numeric = [](const exprt &v) -> exprt
    {
      return or_exprt{
        or_exprt{
          python_value_is(v, python_type_tagt::INT),
          python_value_is(v, python_type_tagt::FLOAT)},
        or_exprt{
          python_value_is(v, python_type_tagt::BOOL),
          python_value_is(v, python_type_tagt::COMPLEX)}};
    };
    auto tag_is_int_like = [](const exprt &v) -> exprt
    {
      return or_exprt{
        python_value_is(v, python_type_tagt::INT),
        python_value_is(v, python_type_tagt::BOOL)};
    };
    exprt non_numeric = nil_exprt{};
    if(arith && l_val && r_num)
      non_numeric = not_exprt{tag_is_numeric(left)};
    else if(arith && r_val && l_num)
      non_numeric = not_exprt{tag_is_numeric(right)};
    else if(bitshift && l_val && r_int)
      non_numeric = not_exprt{tag_is_int_like(left)};
    else if(bitshift && r_val && l_int)
      non_numeric = not_exprt{tag_is_int_like(right)};
    // BOTH operands tagged-union: for the STRICTLY-numeric ops (Sub/Div/
    // FloorDiv/Pow -- where NO non-numeric operand is ever valid, unlike Add
    // (str/list concatenation), Mod (str %-formatting), or bitwise (set ops)),
    // fire if EITHER operand is non-numeric. Closes a12 (`p.a - p.b` where both
    // union fields were retagged to str). Runtime-tag-guarded: both genuinely
    // numeric -> no fire.
    else if(
      (op == "Sub" || op == "Div" || op == "FloorDiv" || op == "Pow") &&
      l_val && r_val)
    {
      non_numeric =
        not_exprt{and_exprt{tag_is_numeric(left), tag_is_numeric(right)}};
      // (the difference of two sets, PLR 3.2)
      if(op == "Sub")
        non_numeric = and_exprt{
          non_numeric,
          not_exprt{and_exprt{
            python_value_is(left, python_type_tagt::SET),
            python_value_is(right, python_type_tagt::SET)}}};
    }
    if(!non_numeric.is_nil())
    {
      const symbolt *exc_sym =
        symbol_table.lookup("python::__exception_active");
      if(exc_sym != nullptr)
      {
        // The first exception raised wins.
        emit_conditional_exception(non_numeric, "TypeError");
      }
    }
  }

  // PLib stdtypes: "str" type, §6.7: binary arithmetic
  // String concatenation: s1 + s2 produces a new string containing the
  // PLR §3.2: Complex number arithmetic
  auto is_complex = [](const typet &t)
  {
    return t.id() == ID_struct &&
           to_struct_type(t).get_tag() == "python_complex";
  };
  // PLR §3.2: Promote int/float to complex for mixed arithmetic
  if(is_complex(left.type()) && !is_complex(right.type()))
  {
    // PLR §6.7: complex + str / complex * str / etc. is a
    // TypeError. Detect non-numeric RHS and emit the
    // exception flag without attempting a numeric promotion.
    if(
      is_python_string_type(right.type()) ||
      is_python_list_type(right.type()) || is_python_tuple_type(right.type()) ||
      is_python_dict_type(right.type()))
    {
      pending_checks.push_back(raise_if(true_exprt{}, "TypeError"));
      return left; // value irrelevant; exception will dominate
    }
    struct_typet ct = to_struct_type(left.type());
    exprt real_part = safe_typecast(right, double_type());
    right = struct_exprt{{real_part, safe_zero(double_type())}, ct};
  }
  if(!is_complex(left.type()) && is_complex(right.type()))
  {
    if(
      is_python_string_type(left.type()) || is_python_list_type(left.type()) ||
      is_python_tuple_type(left.type()) || is_python_dict_type(left.type()))
    {
      pending_checks.push_back(raise_if(true_exprt{}, "TypeError"));
      return right;
    }
    struct_typet ct = to_struct_type(right.type());
    exprt real_part = safe_typecast(left, double_type());
    left = struct_exprt{{real_part, safe_zero(double_type())}, ct};
  }
  if(is_complex(left.type()) && is_complex(right.type()))
  {
    struct_typet ct = to_struct_type(left.type());
    member_exprt lr{left, "real", double_type()};
    member_exprt li{left, "imag", double_type()};
    member_exprt rr{right, "real", double_type()};
    member_exprt ri{right, "imag", double_type()};
    if(op == "Add")
      return struct_exprt{{plus_exprt{lr, rr}, plus_exprt{li, ri}}, ct};
    if(op == "Sub")
      return struct_exprt{{minus_exprt{lr, rr}, minus_exprt{li, ri}}, ct};
    if(op == "Mult")
      return struct_exprt{
        {minus_exprt{mult_exprt{lr, rr}, mult_exprt{li, ri}},
         plus_exprt{mult_exprt{lr, ri}, mult_exprt{li, rr}}},
        ct};
    // PLR §6.7: FloorDiv and Mod on complex raise TypeError
    if(op == "FloorDiv" || op == "Mod")
    {
      pending_checks.push_back(raise_if(true_exprt{}, "TypeError"));
      return from_integer(0, python_int_type());
    }
    if(op == "Div")
    {
      // (a+bi)/(c+di) = ((ac+bd) + (bc-ad)i) / (c²+d²)
      exprt denom = plus_exprt{mult_exprt{rr, rr}, mult_exprt{ri, ri}};
      exprt real_num = plus_exprt{mult_exprt{lr, rr}, mult_exprt{li, ri}};
      exprt imag_num = minus_exprt{mult_exprt{li, rr}, mult_exprt{lr, ri}};
      // PLR §6.7: division by zero on complex raises
      // ZeroDivisionError. The denominator is c²+d²; a zero
      // denominator means c == 0 AND d == 0. Set the
      // exception flag so try/except catches it.
      const symbolt *exc_sym_d =
        symbol_table.lookup("python::__exception_active");

      if(exc_sym_d != nullptr)
      {
        ieee_floatt fz{
          ieee_float_spect::double_precision(),
          ieee_floatt::rounding_modet::ROUND_TO_EVEN};
        fz.make_zero();
        exprt zero = fz.to_expr();
        exprt is_zero_denom = and_exprt{
          ieee_float_equal_exprt{rr, zero}, ieee_float_equal_exprt{ri, zero}};
        emit_conditional_exception(is_zero_denom, "ZeroDivisionError");
      }
      return struct_exprt{
        {div_exprt{real_num, denom}, div_exprt{imag_num, denom}}, ct};
    }
    if(op == "Pow")
    {
      // PLR §6.5: complex-base power. We don't model the value
      // exactly (the exponent may be non-integer or non-constant
      // and cmath's exact semantics are intricate), but we *do*
      // surface ZeroDivisionError when the base is (0+0j) and
      // the exponent has a negative real part with zero imag
      // part (i.e. the exponent looks like a negative real
      // number, the form an int exponent takes after promotion
      // to complex above). Without this guard, the frontend
      // silently produces a nondet result and a downstream
      // assertion validates anything, so the bug is invisible.
      auto is_zero_const = [](const exprt &e)
      {
        // Look through trivial typecasts to find a constant.
        const exprt *p = &e;
        while(p->id() == ID_typecast && p->operands().size() == 1)
          p = &p->operands()[0];
        if(!p->is_constant())
          return false;
        if(p->type().id() == ID_floatbv)
        {
          ieee_floatt v{
            ieee_float_spect::double_precision(),
            ieee_floatt::rounding_modet::ROUND_TO_EVEN};
          v.from_expr(to_constant_expr(*p));
          return v.is_zero();
        }
        if(
          p->type().id() == ID_signedbv || p->type().id() == ID_unsignedbv ||
          p->type().id() == ID_integer)
        {
          mp_integer v;
          if(!to_integer(to_constant_expr(*p), v))
            return v == 0;
        }
        return false;
      };
      auto is_neg_const = [](const exprt &e)
      {
        // Look through typecasts to find the underlying value;
        // unary_minus(constant_pos) and direct negative constants
        // both count as "negative".
        const exprt *p = &e;
        while(p->id() == ID_typecast && p->operands().size() == 1)
          p = &p->operands()[0];
        if(p->id() == ID_unary_minus && p->operands().size() == 1)
        {
          const exprt *inner = &p->operands()[0];
          while(inner->id() == ID_typecast && inner->operands().size() == 1)
            inner = &inner->operands()[0];
          if(inner->is_constant())
          {
            // -<positive> is negative; -0 is zero (not negative).
            if(inner->type().id() == ID_floatbv)
            {
              ieee_floatt v{
                ieee_float_spect::double_precision(),
                ieee_floatt::rounding_modet::ROUND_TO_EVEN};
              v.from_expr(to_constant_expr(*inner));
              return !v.is_zero();
            }
            if(
              inner->type().id() == ID_signedbv ||
              inner->type().id() == ID_unsignedbv ||
              inner->type().id() == ID_integer)
            {
              mp_integer v;
              if(!to_integer(to_constant_expr(*inner), v))
                return v > 0;
            }
          }
          return false;
        }
        if(!p->is_constant())
          return false;
        if(p->type().id() == ID_floatbv)
        {
          ieee_floatt v{
            ieee_float_spect::double_precision(),
            ieee_floatt::rounding_modet::ROUND_TO_EVEN};
          v.from_expr(to_constant_expr(*p));
          return v.get_sign() && !v.is_zero() && !v.is_NaN();
        }
        if(p->type().id() == ID_signedbv || p->type().id() == ID_integer)
        {
          mp_integer v;
          if(!to_integer(to_constant_expr(*p), v))
            return v < 0;
        }
        return false;
      };
      // Look through left/right struct_exprt to find the actual
      // real/imag constant components. The member_exprt forms (lr,
      // li, rr, ri) are NOT constants by themselves.
      bool base_is_zero = false, exp_is_neg = false;
      if(left.id() == ID_struct && left.operands().size() == 2)
        base_is_zero = is_zero_const(left.operands()[0]) &&
                       is_zero_const(left.operands()[1]);
      if(right.id() == ID_struct && right.operands().size() == 2)
        exp_is_neg = is_neg_const(right.operands()[0]) &&
                     is_zero_const(right.operands()[1]);
      if(base_is_zero && exp_is_neg)
      {
        emit_conditional_exception(true_exprt{}, "ZeroDivisionError");
      }
      // PLR §6.5: complex Pow constant-fold via
      //   z**w = exp(w * log(z))
      // when all four components (left.real, left.imag,
      // right.real, right.imag) are compile-time constants.
      // 'left' / 'right' here are struct_exprts after the
      // numeric→complex promotion above; for symbol bases like
      // 'z = complex(4, 0); w = z**0.5' we additionally look
      // through the complex_literals snapshot so the symbol's
      // recorded struct value is recovered.
      auto try_components =
        [&](const exprt &e) -> std::optional<std::pair<double, double>>
      {
        const exprt *p = &e;
        if(p->id() == ID_symbol && is_complex(p->type()))
        {
          auto it = complex_literals.find(to_symbol_expr(*p).get_identifier());
          if(it != complex_literals.end())
            p = &it->second;
        }
        if(
          is_complex(p->type()) && p->id() == ID_struct &&
          p->operands().size() == 2)
        {
          auto rr = try_eval_double(p->operands()[0]);
          auto ii = try_eval_double(p->operands()[1]);
          if(rr.has_value() && ii.has_value())
            return std::make_pair(rr.value(), ii.value());
        }
        return std::nullopt;
      };
      auto bc = try_components(left);
      auto ec = try_components(right);
      // PLR §6.5: exact integer power via repeated multiplication.
      // For an integer exponent n, z**n is exact field-wise
      // arithmetic — unlike the exp(w·log z) form below, which
      // injects floating-point error and so breaks exact result
      // comparisons (e.g. (0+1j)**2 == -1+0j). This also works for
      // a *symbolic* base: only the exponent need be a constant
      // integer (covers z**0/1, bool exponents via 0/1, and
      // negative powers as 1 / z**|n|).
      if(
        ec.has_value() && ec->second == 0.0 &&
        ec->first == std::floor(ec->first) && std::fabs(ec->first) <= 64.0)
      {
        const long n = static_cast<long>(ec->first);
        if(n == 0)
          return struct_exprt{
            {double_to_floatbv(1.0), double_to_floatbv(0.0)}, ct};
        // Materialise each intermediate into a temp to keep the
        // expression size linear in |n| (a bare nested product
        // references the accumulator twice per step → 2^|n|).
        auto fresh_complex = [&](exprt val) -> exprt
        {
          static unsigned cpow_ctr = 0;
          std::string tn = "__cpow_" + std::to_string(cpow_ctr++);
          irep_idt ti{qualify_name(tn)};
          if(symbol_table.lookup(ti) == nullptr)
          {
            symbolt ts{ti, ct, "python"};
            ts.base_name = tn;
            ts.is_lvalue = true;
            ts.is_state_var = true;
            symbol_table.add(ts);
          }
          symbol_exprt s = symbol_table.lookup_ref(ti).symbol_expr();
          pending_checks.push_back(code_frontend_assignt{s, std::move(val)});
          return std::move(s);
        };
        auto cmul = [&](const exprt &x, const exprt &y) -> exprt
        {
          member_exprt xr{x, "real", double_type()};
          member_exprt xi{x, "imag", double_type()};
          member_exprt yr{y, "real", double_type()};
          member_exprt yi{y, "imag", double_type()};
          return struct_exprt{
            {minus_exprt{mult_exprt{xr, yr}, mult_exprt{xi, yi}},
             plus_exprt{mult_exprt{xr, yi}, mult_exprt{xi, yr}}},
            ct};
        };
        const long an = n < 0 ? -n : n;
        exprt base_t = fresh_complex(left);
        exprt acc = base_t;
        for(long i = 1; i < an; ++i)
          acc = fresh_complex(cmul(acc, base_t));
        if(n > 0)
          return acc;
        // Negative exponent: (1+0j) / acc = (ar - ai·j) / |acc|².
        member_exprt ar{acc, "real", double_type()};
        member_exprt ai{acc, "imag", double_type()};
        exprt denom = plus_exprt{mult_exprt{ar, ar}, mult_exprt{ai, ai}};
        // PLR §6.5: (0+0j) ** negative raises ZeroDivisionError
        // (it computes 1 / 0). Raise when the accumulated
        // magnitude is zero, mirroring the complex Div handler.
        {
          const symbolt *exc_sym =
            symbol_table.lookup("python::__exception_active");
          if(exc_sym != nullptr)
          {
            exprt is_zero_denom =
              ieee_float_equal_exprt{denom, safe_zero(double_type())};
            // The first exception raised wins.
            emit_conditional_exception(is_zero_denom, "ZeroDivisionError");
          }
        }
        return struct_exprt{
          {div_exprt{ar, denom}, div_exprt{unary_minus_exprt{ai}, denom}}, ct};
      }
      if(bc.has_value() && ec.has_value())
      {
        const double a = bc->first, b = bc->second;
        const double cc = ec->first, dd = ec->second;
        double rr_v, ii_v;
        if(a == 0.0 && b == 0.0)
        {
          if(dd == 0.0 && cc > 0.0)
          {
            rr_v = 0.0;
            ii_v = 0.0;
          }
          else if(dd == 0.0 && cc == 0.0)
          {
            // (0+0j) ** 0 == (1+0j) per Python.
            rr_v = 1.0;
            ii_v = 0.0;
          }
          else
          {
            // PLR §6.5: (0+0j) ** w raises ZeroDivisionError
            // when w has negative real part (1/(0+0j) is
            // zero division) or any non-zero imaginary part.
            emit_conditional_exception(true_exprt{}, "ZeroDivisionError");
            return side_effect_expr_nondett{ct, source_locationt{}};
          }
        }
        else
        {
          const double mag = std::sqrt(a * a + b * b);
          const double arg_ = std::atan2(b, a);
          const double log_re = std::log(mag);
          const double log_im = arg_;
          const double prod_re = cc * log_re - dd * log_im;
          const double prod_im = cc * log_im + dd * log_re;
          const double exp_re = std::exp(prod_re);
          rr_v = exp_re * std::cos(prod_im);
          ii_v = exp_re * std::sin(prod_im);
        }
        return struct_exprt{
          {double_to_floatbv(rr_v), double_to_floatbv(ii_v)}, ct};
      }
      return side_effect_expr_nondett{ct, source_locationt{}};
    }
    // Other ops: return nondet complex
    return side_effect_expr_nondett{ct, source_locationt{}};
  }

  // PLib stdtypes: "str" type, §6.7: binary arithmetic
  // String concatenation: s1 + s2 produces a new string containing the
  // printf-style formatting (library reference): `str % values` is
  // str.__mod__, defined for every right operand type.
  if(is_python_string_type(left.type()) && op == "Mod")
  {
    std::optional<std::string> fmt = extract_string_value(left);
    if(!fmt.has_value() && left.id() == ID_symbol)
    {
      auto it = string_constants.find(to_symbol_expr(left).get_identifier());
      if(it != string_constants.end())
        fmt = it->second;
    }
    if(fmt.has_value())
      return convert_percent_format(*fmt, right, get_location(expr));
    // A format the converter does not know may not match the arguments
    // (TypeError) or hold an unsupported conversion (ValueError).
    emit_may_raise("TypeError");
    emit_may_raise("ValueError");
    return side_effect_expr_nondett{python_string_type(), get_location(expr)};
  }

  // characters of s1 followed by s2. We track content by copying data
  // arrays element-by-element via pending_checks.
  if(
    is_python_string_type(left.type()) && is_python_string_type(right.type()) &&
    op == "Add")
    return string_concat(left, right, expr);

  // PLR §6.7: string repeat. `s * n` and `n * s` produce a new
  // string consisting of `n` copies of `s`. We constant-fold the
  // common case where both operands are known at conversion time
  // (via extract_string_value + try_eval_double).
  if(
    op == "Mult" &&
    ((is_python_string_type(left.type()) &&
      (right.type().id() == ID_signedbv || right.type().id() == ID_bool)) ||
     (is_python_string_type(right.type()) &&
      (left.type().id() == ID_signedbv || left.type().id() == ID_bool))))
  {
    exprt &str_op = is_python_string_type(left.type()) ? left : right;
    exprt &num_op = is_python_string_type(left.type()) ? right : left;
    auto sv = extract_string_value(str_op);
    if(!sv.has_value() && str_op.id() == ID_symbol)
    {
      auto it = string_constants.find(to_symbol_expr(str_op).get_identifier());
      if(it != string_constants.end())
        sv = it->second;
    }
    auto nv = try_eval_double(num_op);
    if(sv.has_value() && nv.has_value())
    {
      long long n = static_cast<long long>(nv.value());
      if(n <= 0)
        return python_string_literal(std::string{});
      // Bail out (return nondet via fall-through to the rest of the
      // BinOp dispatcher) when the result would exceed
      // PYTHON_MAX_STRING_LENGTH; the runtime path then governs.
      if(
        static_cast<long long>(sv->size()) * n <=
        static_cast<long long>(PYTHON_MAX_STRING_LENGTH))
      {
        std::string result;
        result.reserve(sv->size() * static_cast<std::size_t>(n));
        for(long long i = 0; i < n; ++i)
          result += sv.value();
        return python_string_literal(result);
      }
    }
    // Native SMT-String back-end: a (possibly symbolic) string times a
    // compile-time constant n is n native concats. Symbolic n is nonlinear in
    // length and left to the fall-through nondet.
    if(str_op.type().id() == ID_string && nv.has_value())
    {
      const long long n = static_cast<long long>(nv.value());
      if(n <= 0)
        return constant_exprt{irep_idt{""}, string_typet{}};
      if(n <= static_cast<long long>(PYTHON_MAX_STRING_LENGTH))
      {
        exprt result = str_op;
        for(long long i = 1; i < n; ++i)
          result = string_concat(result, str_op);
        // Exact length hint: len(s * n) == len(s) * n, so a len() relation over
        // the repeated string is decidable (avoids int2bv-over-sum timeouts).
        return bind_string_length_hint(
          result,
          mult_exprt{
            native_or_member_string_length(str_op),
            from_integer(n, signedbv_typet{64})},
          get_location(expr));
      }
    }
  }

  // PLR 6.1, 6.7: arithmetic with a tagged operand dispatches on the
  // operand's runtime type (tagged_arithmetic); the scalar lowering is
  // convert_scalar_bin_op.
  const bool bitwise_or_matmul = op == "LShift" || op == "RShift" ||
                                 op == "BitAnd" || op == "BitOr" ||
                                 op == "BitXor" || op == "MatMult";
  if(
    (op == "Add" || op == "Sub" || op == "Mult" || op == "Div" ||
     op == "FloorDiv" || op == "Mod" || op == "Pow" || bitwise_or_matmul) &&
    (is_python_value_type(left.type()) || is_python_value_type(right.type())))
  {
    // A str or a list operand with a tagged one: + and * (concatenation,
    // repetition; tagged_arithmetic). A tuple is boxed (a tagged tuple).
    const bool seq_op = op == "Add" || op == "Mult";
    if(seq_op && is_python_tuple_type(left.type()))
      left = wrap_value(left);
    if(seq_op && is_python_tuple_type(right.type()))
      right = wrap_value(right);
    auto numeric_or_tagged = [&](const typet &t)
    {
      return is_python_value_type(t) || t.id() == ID_signedbv ||
             t.id() == ID_integer || t.id() == ID_floatbv ||
             t.id() == ID_bool ||
             (seq_op && (is_python_string_type(t) || is_python_list_type(t)));
    };
    if(numeric_or_tagged(left.type()) && numeric_or_tagged(right.type()))
      return tagged_arithmetic(op, left, right, expr);
    // a bitwise operator or `@` of a tagged value and a container: a set
    // or dict operation when the tagged value is one, else TypeError
    if(bitwise_or_matmul)
    {
      source_locationt nloc = get_location(expr);
      nloc.set_property_class("python-not-encoded");
      nloc.set_comment(
        "a bitwise operator of a runtime-typed value and a container");
      code_assertt na{false_exprt{}};
      na.add_source_location() = nloc;
      pending_checks.push_back(std::move(na));
      return side_effect_expr_nondett{python_value_type(), get_location(expr)};
    }
    // `v % x` with a tagged v and x neither a number nor tagged (a tuple, a
    // dict, a str): printf-style formatting when v is a str (a format the
    // converter does not know, as for a str variable), a TypeError for the
    // other built-in types; an instance (its __mod__) and bytes (held as a
    // list) are not encoded.
    if(op == "Mod" && is_python_value_type(left.type()))
    {
      const exprt v = evaluate_once(left);
      const exprt opaque = or_exprt{
        python_value_is(v, python_type_tagt::CLASS),
        python_value_is(v, python_type_tagt::LIST)};
      source_locationt nloc = get_location(expr);
      nloc.set_property_class("python-not-encoded");
      nloc.set_comment(
        "`%` of a tagged instance or bytes value with a non-number");
      code_assertt na{not_exprt{opaque}};
      na.add_source_location() = nloc;
      pending_checks.push_back(std::move(na));
      emit_conditional_exception(
        and_exprt{
          not_exprt{python_value_is(v, python_type_tagt::STR)},
          not_exprt{opaque}},
        "TypeError");
      emit_may_raise("TypeError");
      emit_may_raise("ValueError");
      return side_effect_expr_nondett{python_string_type(), get_location(expr)};
    }
  }

  return convert_scalar_bin_op(op, left, right, expr);
}

exprt python_convertert::string_concat(
  exprt left,
  exprt right,
  const jsont &expr)
{
  // Constant-string optimization for concat
  {
    auto lv = extract_string_value(left);
    if(!lv.has_value() && left.id() == ID_symbol)
    {
      auto it = string_constants.find(to_symbol_expr(left).get_identifier());
      if(it != string_constants.end())
        lv = it->second;
    }
    auto rv = extract_string_value(right);
    if(!rv.has_value() && right.id() == ID_symbol)
    {
      auto it = string_constants.find(to_symbol_expr(right).get_identifier());
      if(it != string_constants.end())
        rv = it->second;
    }
    if(lv.has_value() && rv.has_value())
      return python_string_literal(lv.value() + rv.value());
  }
  if(use_smt_string_native)
  {
    // Native SMT-String back-end (Plan A): s + t is a native str.++; the
    // result is an SMT String carrying its own length (no truncation). Wrap
    // it with an exact length hint (len(left)+len(right)) so that an exact
    // len() relation over the result is decidable -- without the hint the
    // solver must reason across the int2bv(str.len ...) boundary, which
    // times out (`len(s + t) == len(s) + len(t)` would not discharge).
    const exprt concat = string_concat(left, right);
    return bind_string_length_hint(
      concat,
      plus_exprt{
        native_or_member_string_length(left),
        native_or_member_string_length(right)},
      get_location(expr));
  }
  // Fallback: use string solver for non-constant concat
  {
    // Decompose symbols into struct_exprt so the solver can process them.
    // The solver requires struct_exprt (not symbol_exprt) for source strings.
    auto to_string_struct = [](const exprt &s) -> exprt
    {
      if(s.id() == ID_struct && s.operands().size() == 2)
        return s; // already a struct
      return struct_exprt(
        {member_exprt(s, "length", signedbv_typet{64}),
         member_exprt(s, "data", pointer_typet(unsignedbv_typet{8}, 64))},
        s.type());
    };
    return emit_string_function(
      ID_cprover_string_concat_func,
      {to_string_struct(left), to_string_struct(right)},
      symbol_table,
      pending_checks,
      loop_depth > 0,
      current_function);
  }
  typet str_type = python_string_type();
  const auto &data_type = array_typet(
    unsignedbv_typet{8},
    from_integer(PYTHON_MAX_STRING_LENGTH, signedbv_typet{64}));
  member_exprt left_len{left, "length", signedbv_typet{64}};
  member_exprt right_len{right, "length", signedbv_typet{64}};
  member_exprt left_data{left, "data", data_type};
  member_exprt right_data{right, "data", data_type};

  // Create temporary for result
  static unsigned str_concat_counter = 0;
  std::string tmp_name = "__str_concat_" + std::to_string(str_concat_counter++);
  std::string tmp_qname = qualify_name(tmp_name);
  irep_idt tmp_id{tmp_qname};

  if(symbol_table.lookup(tmp_id) == nullptr)
  {
    symbolt tmp_sym{tmp_id, str_type, "python"};
    tmp_sym.base_name = tmp_name;
    tmp_sym.is_lvalue = true;
    tmp_sym.is_state_var = true;
    symbol_table.add(tmp_sym);
  }

  const symbolt &tmp_sym = symbol_table.lookup_ref(tmp_id);
  symbol_exprt tmp = tmp_sym.symbol_expr();

  // Set length
  pending_checks.push_back(code_frontend_assignt{
    member_exprt{tmp, "length", signedbv_typet{64}},
    plus_exprt{left_len, right_len}});

  // Copy data: for each index i, tmp.data[i] =
  //   i < left.length ? left.data[i] : right.data[i - left.length]
  member_exprt tmp_data{tmp, "data", data_type};
  for(std::size_t i = 0; i < PYTHON_MAX_STRING_LENGTH; i++)
  {
    exprt idx = from_integer(i, signedbv_typet{64});
    exprt from_left = index_exprt{left_data, idx};
    exprt from_right = index_exprt{right_data, minus_exprt{idx, left_len}};
    exprt val = if_exprt{
      binary_relation_exprt{idx, ID_lt, left_len}, from_left, from_right};
    pending_checks.push_back(
      code_frontend_assignt{index_exprt{tmp_data, idx}, val});
  }

  return std::move(tmp);
}

exprt python_convertert::tagged_arithmetic(
  const std::string &op,
  exprt left,
  exprt right,
  const jsont &expr)
{
  // PLR 6.1, 6.7: the result of an arithmetic operator depends on the
  // runtime types of its operands. A tagged operand (python_value) is an
  // int, a float or a bool at run time (any other type is rejected by the
  // TypeError obligation of convert_bin_op, which runs first); the
  // operation is computed in the view of each combination of runtime
  // types the operands may have, by the scalar lowering, and the result
  // is the view's result for the operands' actual tags, tagged. The
  // scalar lowering's checks (ZeroDivisionError, overflow, ...) are
  // guarded by the view's condition, so only the taken view raises.
  // An operand is read once per view: one with side effects or a nondet is
  // bound to a temporary first (PLR 6.16: evaluated once). A pure operand
  // is not (it may be the element of a closed-form comprehension, whose
  // bound variable a temporary assigned before it would not see).
  auto bind = [&](exprt &e)
  {
    if(!has_subexpr(e, ID_side_effect))
      return;
    static unsigned ctr = 0;
    const std::string nm = "__tagged_operand_" + std::to_string(ctr++);
    const irep_idt tid{qualify_name(nm)};
    symbolt ts{tid, e.type(), "python"};
    ts.base_name = nm;
    ts.is_lvalue = true;
    ts.is_state_var = true;
    ts.is_static_lifetime = current_function.empty();
    symbol_table.add(ts);
    const symbol_exprt t = symbol_table.lookup_ref(tid).symbol_expr();
    pending_checks.push_back(code_frontend_assignt{t, e});
    e = t;
  };
  bind(left);
  bind(right);

  // The views of one operand: (condition, scalar value).
  struct viewt
  {
    exprt cond;
    exprt value;
  };
  // PLR 3.2: bool is a subtype of int, and the arithmetic operators treat
  // a bool as the int 0 or 1 (True + True is the int 2): one int view for
  // INT and BOOL operands, one float view.
  auto views_of = [&](const exprt &e) -> std::vector<viewt>
  {
    if(!is_python_value_type(e.type()))
      return {{true_exprt{}, e}};
    const exprt is_bool = python_value_is(e, python_type_tagt::BOOL);
    const exprt bool_as_int = typecast_exprt{
      notequal_exprt{
        python_value_bool(e), from_integer(0, python_value_bool(e).type())},
      python_int_type()};
    return {
      {python_value_is(e, python_type_tagt::FLOAT), python_value_float(e)},
      {or_exprt{python_value_is(e, python_type_tagt::INT), is_bool},
       if_exprt{
         is_bool,
         bool_as_int,
         typecast_exprt::conditional_cast(
           python_value_int(e), python_int_type())}}};
  };
  const auto lv = views_of(left), rv = views_of(right);
  // The result of each combination, tagged.
  std::vector<std::pair<exprt, exprt>> results;
  // (and unboxed: all of one type, as a shift's ints, they are returned as
  // they are)
  std::vector<std::pair<exprt, exprt>> raw_numeric;
  auto is_seq = [](const typet &t)
  { return is_python_string_type(t) || is_python_list_type(t); };
  // PLR 6.8, 6.9: the shifts and bitwise operators of numbers take ints
  // (a bool is one); & | ^ of two bools is a bool; `@` has no number type
  const bool bitwise = op == "LShift" || op == "RShift" || op == "BitAnd" ||
                       op == "BitOr" || op == "BitXor";
  const bool bool_logical = op == "BitAnd" || op == "BitOr" || op == "BitXor";
  if(bool_logical)
  {
    auto bool_view = [&](const exprt &e) -> std::optional<viewt>
    {
      if(e.type().id() == ID_bool)
        return viewt{true_exprt{}, e};
      if(!is_python_value_type(e.type()))
        return std::nullopt;
      return viewt{
        python_value_is(e, python_type_tagt::BOOL),
        notequal_exprt{
          python_value_bool(e), from_integer(0, python_value_bool(e).type())}};
    };
    const auto lb = bool_view(left), rb = bool_view(right);
    if(lb.has_value() && rb.has_value())
    {
      const irep_idt bid = op == "BitAnd"  ? ID_and
                           : op == "BitOr" ? ID_or
                                           : ID_xor;
      exprt v{bid, bool_typet{}, {lb->value, rb->value}};
      results.emplace_back(
        simplify_expr(and_exprt{lb->cond, rb->cond}, namespacet{symbol_table}),
        wrap_value(v));
    }
  }
  for(const auto &l : lv)
    for(const auto &r : rv)
    {
      // a str or a list operand: below
      if(is_seq(l.value.type()) || is_seq(r.value.type()))
        continue;
      if(
        op == "MatMult" || (bitwise && (l.value.type().id() == ID_floatbv ||
                                        r.value.type().id() == ID_floatbv)))
        continue;
      const exprt cond = and_exprt{l.cond, r.cond};
      const std::size_t before = pending_checks.size();
      // Two int operands of different representations (a 64-bit int and a
      // mathematical one under --python-unbounded-ints): both the Python
      // int type.
      exprt lval = l.value, rval = r.value;
      auto int_like = [](const typet &t)
      { return t.id() == ID_signedbv || t.id() == ID_integer; };
      if(
        int_like(lval.type()) && int_like(rval.type()) &&
        lval.type() != rval.type())
      {
        lval = typecast_exprt::conditional_cast(lval, python_int_type());
        rval = typecast_exprt::conditional_cast(rval, python_int_type());
      }
      exprt v = convert_scalar_bin_op(op, lval, rval, expr);
      guard_pending_checks(before, cond);
      if(v.is_nil())
        continue;
      const exprt simple = simplify_expr(cond, namespacet{symbol_table});
      raw_numeric.emplace_back(simple, v);
      results.emplace_back(simple, wrap_value(v));
    }
  // The combinations above (numbers) are valid.
  exprt valid = false_exprt{};
  for(const auto &r : results)
    valid = or_exprt{valid, r.first};
  const bool numeric_results = !results.empty();
  // The sequence results unboxed: returned as they are when they are all
  // of one type and there is no numeric one (`[0] + row` of a tagged row).
  std::vector<std::pair<exprt, exprt>> raw_results;
  // PLR 6.7: `+` of two strs or two lists concatenates them, `*` of a str
  // or a list and an int (a bool is one) repeats it; a tagged operand may
  // be a str or a list at run time (an element of a list of several
  // kinds).
  if(op == "Add" || op == "Mult")
  {
    auto seq_views = [&](const exprt &e) -> std::vector<viewt>
    {
      if(!is_python_value_type(e.type()))
        return {};
      return {
        {python_value_is(e, python_type_tagt::STR), python_value_str(e)},
        {python_value_is(e, python_type_tagt::LIST), python_value_list(e)},
        // a tuple's box has the layout of a list (box_tuple)
        {python_value_is(e, python_type_tagt::TUPLE), python_value_list(e)}};
    };
    // whether a view is a tuple's: its condition is the TUPLE tag test
    auto tuple_view = [&](const viewt &v)
    {
      return v.cond.id() == ID_equal &&
             to_equal_expr(v.cond).rhs() ==
               from_integer(
                 static_cast<int>(python_type_tagt::TUPLE),
                 to_equal_expr(v.cond).rhs().type());
    };
    const auto ls = seq_views(left), rs = seq_views(right);
    auto all_l = lv, all_r = rv;
    all_l.insert(all_l.end(), ls.begin(), ls.end());
    all_r.insert(all_r.end(), rs.begin(), rs.end());
    for(const auto &l : all_l)
      for(const auto &r : all_r)
      {
        const bool l_str = is_python_string_type(l.value.type());
        const bool r_str = is_python_string_type(r.value.type());
        const bool l_list = is_python_list_type(l.value.type());
        const bool r_list = is_python_list_type(r.value.type());
        if(!(l_str || r_str || l_list || r_list))
          continue;
        auto is_int = [](const exprt &x)
        {
          return x.type().id() == ID_signedbv || x.type().id() == ID_integer ||
                 x.type().id() == ID_bool;
        };
        const bool l_tuple = l_list && tuple_view(l);
        const bool r_tuple = r_list && tuple_view(r);
        const bool ok = op == "Add" ? ((l_str && r_str) ||
                                       (l_list && r_list && l_tuple == r_tuple))
                                    : (((l_str || l_list) && is_int(r.value)) ||
                                       ((r_str || r_list) && is_int(l.value)));
        if(!ok)
          continue;
        const exprt cond = and_exprt{l.cond, r.cond};
        const std::size_t before = pending_checks.size();
        exprt lval = l.value, rval = r.value;
        // two lists of different element types: both as lists of tagged
        // values (copies; the concatenation is a new list)
        if(l_list && r_list && lval.type() != rval.type())
        {
          if(!is_python_value_type(
               to_array_type(to_struct_type(lval.type()).components()[1].type())
                 .element_type()))
            lval = python_value_list(wrap_value(lval));
          if(!is_python_value_type(
               to_array_type(to_struct_type(rval.type()).components()[1].type())
                 .element_type()))
            rval = python_value_list(wrap_value(rval));
        }
        exprt v = op == "Add" && l_str
                    ? string_concat(lval, rval, expr)
                    : convert_scalar_bin_op(op, lval, rval, expr);
        if(v.is_nil())
        {
          guard_pending_checks(before, cond);
          continue;
        }
        const exprt simple_cond = simplify_expr(cond, namespacet{symbol_table});
        if(l_tuple || r_tuple)
        {
          // a tuple's concatenation or repetition is a tuple: the list's
          // box, tagged TUPLE
          static unsigned tctr = 0;
          const std::string nm = "__tuple_op_" + std::to_string(tctr++);
          const irep_idt tid{qualify_name(nm)};
          symbolt ts{tid, python_value_type(), "python"};
          ts.base_name = nm;
          ts.is_lvalue = true;
          ts.is_state_var = true;
          ts.is_static_lifetime = current_function.empty();
          symbol_table.add(ts);
          const symbol_exprt t = symbol_table.lookup_ref(tid).symbol_expr();
          pending_checks.push_back(code_frontend_assignt{t, wrap_value(v)});
          pending_checks.push_back(code_frontend_assignt{
            python_value_tag(t),
            from_integer(
              static_cast<int>(python_type_tagt::TUPLE),
              python_value_tag(t).type())});
          guard_pending_checks(before, cond);
          valid = or_exprt{valid, cond};
          results.emplace_back(simple_cond, t);
          continue;
        }
        raw_results.emplace_back(simple_cond, v);
        v = wrap_value(v);
        guard_pending_checks(before, cond);
        valid = or_exprt{valid, cond};
        results.emplace_back(simple_cond, v);
      }
  }
  // A complex number or an instance (its __add__, __radd__, ...), and the
  // formatting `str % x`, are not encoded here: fail closed. Any
  // other combination of the operands' types raises TypeError (PLR 6.7:
  // None + 1, [1] + "a", "a" * 1.5).
  {
    // A typed number with a tagged operand: convert_bin_op's obligation
    // raises TypeError for a non-numeric tag already (but for *), and a
    // complex number is numeric there.
    const bool both_tagged =
      is_python_value_type(left.type()) && is_python_value_type(right.type());
    const bool own_obligation = both_tagged || op == "Mult" || bitwise ||
                                op == "MatMult" || is_seq(left.type()) ||
                                is_seq(right.type());
    auto opaque = [&](const exprt &e) -> exprt
    {
      if(!is_python_value_type(e.type()))
        return false_exprt{};
      if(!own_obligation)
        return python_value_is(e, python_type_tagt::COMPLEX);
      // (a tuple: + and * above; any other operator raises TypeError)
      return or_exprt{
        python_value_is(e, python_type_tagt::COMPLEX),
        python_value_is(e, python_type_tagt::CLASS)};
    };
    exprt not_encoded = or_exprt{opaque(left), opaque(right)};
    // PLR 3.2: - & | ^ of two sets, | of two dicts (not encoded here)
    auto both_are = [&](python_type_tagt t) -> exprt
    {
      if(
        !is_python_value_type(left.type()) ||
        !is_python_value_type(right.type()))
        return false_exprt{};
      return and_exprt{python_value_is(left, t), python_value_is(right, t)};
    };
    if(op == "Sub" || bool_logical)
      not_encoded = or_exprt{not_encoded, both_are(python_type_tagt::SET)};
    if(op == "BitOr")
      not_encoded = or_exprt{not_encoded, both_are(python_type_tagt::DICT)};
    if(op == "Mod" && is_python_value_type(left.type()))
      not_encoded =
        or_exprt{not_encoded, python_value_is(left, python_type_tagt::STR)};
    if(op == "Mod" && is_python_string_type(left.type()))
      not_encoded = true_exprt{};
    source_locationt nloc = get_location(expr);
    nloc.set_property_class("python-not-encoded");
    nloc.set_comment(
      "arithmetic on a tagged complex number or instance, str formatting "
      "of a tagged value, or an operator of two tagged sets or dicts");
    code_assertt na{not_exprt{not_encoded}};
    na.add_source_location() = nloc;
    pending_checks.push_back(std::move(na));
    if(own_obligation)
      emit_conditional_exception(
        and_exprt{not_exprt{valid}, not_exprt{not_encoded}}, "TypeError");
  }
  {
    bool numeric_one_type = !raw_numeric.empty() && raw_results.empty() &&
                            raw_numeric.size() == results.size();
    for(const auto &r : raw_numeric)
      numeric_one_type = numeric_one_type &&
                         r.second.type() == raw_numeric.front().second.type();
    if(numeric_one_type)
    {
      exprt raw = raw_numeric.back().second;
      for(std::size_t i = raw_numeric.size() - 1; i-- > 0;)
        raw = if_exprt{raw_numeric[i].first, raw_numeric[i].second, raw};
      return raw;
    }
  }
  bool one_type = !numeric_results && !raw_results.empty();
  for(const auto &r : raw_results)
    one_type = one_type && r.second.type() == raw_results.front().second.type();
  if(one_type)
  {
    exprt raw = raw_results.back().second;
    for(std::size_t i = raw_results.size() - 1; i-- > 0;)
      raw = if_exprt{raw_results[i].first, raw_results[i].second, raw};
    return raw;
  }
  if(results.empty())
    return side_effect_expr_nondett{python_value_type(), get_location(expr)};
  // Select by the operands' tags (the last view is the default: some view
  // holds whenever no TypeError was raised).
  exprt result = results.back().second;
  for(std::size_t i = results.size() - 1; i-- > 0;)
    result = if_exprt{results[i].first, results[i].second, result};
  return result;
}

exprt python_convertert::symbolic_power(
  const exprt &base,
  const exprt &exponent,
  const jsont &expr)
{
  const source_locationt loc = get_location(expr);
  const typet ft = double_type();
  auto bind = [&](const exprt &v) -> symbol_exprt
  {
    static unsigned ctr = 0;
    const std::string nm = "__pow_" + std::to_string(ctr++);
    const irep_idt tid{qualify_name(nm)};
    symbolt ts{tid, v.type(), "python"};
    ts.base_name = nm;
    ts.is_lvalue = true;
    ts.is_state_var = true;
    ts.is_static_lifetime = current_function.empty();
    symbol_table.add(ts);
    const symbol_exprt sym = symbol_table.lookup_ref(tid).symbol_expr();
    pending_checks.push_back(code_frontend_assignt{sym, v});
    return sym;
  };
  auto bound = [&](const exprt &holds, const char *comment)
  {
    source_locationt aloc = loc;
    aloc.set_property_class("python-model-bound");
    aloc.set_comment(comment);
    code_assertt a{holds};
    a.add_source_location() = aloc;
    pending_checks.push_back(std::move(a));
    code_assumet c{holds};
    c.add_source_location() = loc;
    pending_checks.push_back(std::move(c));
  };
  // The float power of the doubles b and e (PLR 6.5; CPython calls the
  // platform's pow). Its value is not computed: the result is some double,
  // equal to the exact result where that is fixed for every IEEE 754 /
  // C11 Annex F pow (e == 0 or b == 1 give 1; e == 1 gives b; b == 0 with
  // e > 0 gives 0). 0.0 ** negative raises ZeroDivisionError; a negative
  // base with a non-integral exponent gives a complex number in CPython,
  // and a result beyond the float range raises OverflowError: neither is
  // modelled, so each is reported as a model bound where it is possible
  // (overflow is excluded for 0 <= e <= 1, and for |b| in [2^-15, 2^15]
  // with |e| <= 64).
  // A constant integer exponent of the float power below, when known.
  std::optional<long> const_exponent;
  {
    exprt ex = exponent;
    while(ex.id() == ID_typecast)
      ex = to_typecast_expr(ex).op();
    mp_integer ev;
    if(
      ex.is_constant() &&
      (ex.type().id() == ID_signedbv || ex.type().id() == ID_integer) &&
      !to_integer(to_constant_expr(ex), ev) && ev >= -1000 && ev <= 1000)
      const_exponent = ev.to_long();
    // An int exponent already converted to a double.
    else if(ex.is_constant() && ex.type().id() == ID_floatbv)
    {
      ieee_floatt f{
        ieee_float_spect::double_precision(),
        ieee_floatt::rounding_modet::ROUND_TO_EVEN};
      f.from_expr(to_constant_expr(ex));
      const double d = f.to_double();
      if(d == std::floor(d) && d >= -1000 && d <= 1000)
        const_exponent = static_cast<long>(d);
    }
  }
  auto float_power = [&](const exprt &b, const exprt &e) -> exprt
  {
    auto fconst = [&](double d) { return double_to_floatbv(d); };
    const exprt fzero = fconst(0.0), fone = fconst(1.0);
    auto feq = [](const exprt &x, const exprt &y)
    { return ieee_float_equal_exprt{x, y}; };
    auto fabs_of = [&](const exprt &x)
    {
      return if_exprt{
        binary_relation_exprt{x, ID_lt, fzero}, unary_minus_exprt{x}, x};
    };
    emit_conditional_exception(
      and_exprt{feq(b, fzero), binary_relation_exprt{e, ID_lt, fzero}},
      "ZeroDivisionError");
    // e is integral: every double of magnitude 2^53 or more is; below
    // that, e survives the round trip through a 64-bit int.
    const exprt rtz =
      from_integer(ieee_floatt::ROUND_TO_ZERO, unsigned_int_type());
    const exprt integral = or_exprt{
      binary_relation_exprt{fabs_of(e), ID_ge, fconst(9007199254740992.0)},
      feq(
        e,
        floatbv_typecast_exprt{
          floatbv_typecast_exprt{e, rtz, signedbv_typet{64}}, rtz, ft})};
    const exprt exact_case =
      or_exprt{feq(e, fzero), feq(b, fone), feq(e, fone), feq(b, fzero)};
    bound(
      not_exprt{and_exprt{
        binary_relation_exprt{b, ID_lt, fzero},
        not_exprt{integral},
        not_exprt{isinf_exprt{e}}}},
      "complex result of ** (verifier model bound)");
    const exprt ab = fabs_of(b), ae = fabs_of(e);
    const exprt no_overflow = or_exprt{
      exact_case,
      and_exprt{
        binary_relation_exprt{e, ID_ge, fzero},
        binary_relation_exprt{e, ID_le, fone},
        not_exprt{isinf_exprt{b}}},
      and_exprt{
        binary_relation_exprt{ab, ID_ge, fconst(1.0 / 32768.0)},
        binary_relation_exprt{ab, ID_le, fconst(32768.0)},
        binary_relation_exprt{ae, ID_le, fconst(64.0)}}};
    bound(
      no_overflow,
      "** of floats beyond the modelled range (verifier model bound)");
    const symbol_exprt r = bind(side_effect_expr_nondett{ft, loc});
    auto fix = [&](const exprt &cond, const exprt &val) {
      pending_checks.push_back(code_assumet{implies_exprt{cond, feq(r, val)}});
    };
    fix(or_exprt{feq(e, fzero), feq(b, fone)}, fone);
    fix(and_exprt{feq(e, fone), not_exprt{feq(b, fone)}}, b);
    fix(
      and_exprt{feq(b, fzero), binary_relation_exprt{e, ID_gt, fzero}}, fzero);
    // Within the range above, the result is a finite double.
    pending_checks.push_back(
      code_assumet{implies_exprt{no_overflow, not_exprt{isinf_exprt{r}}}});
    // A constant integer exponent 2 <= n <= 64 (PLR 6.5: CPython calls the
    // platform's pow). Model assumption: pow's error is below one unit in
    // the last place (glibc documents 0.54 ULP), so its result is one of the
    // two doubles around the exact |b|**n. The products |b| * ... * |b|
    // rounded downward and upward at every step are doubles below and above
    // the exact value, hence below and above those two: the result lies
    // between them, and is the exact value when they coincide. The sign is
    // that of b for an odd n. Repeated multiplication rounded to nearest
    // (the previous lowering) differs from pow in the last bit for most
    // operands: `x ** 9 != pow(x, 9)` verified.
    if(
      const_exponent.has_value() && *const_exponent >= 2 &&
      *const_exponent <= 64)
    {
      const long n = *const_exponent;
      const exprt ab_s = bind(fabs_of(b));
      auto mul = [&](const exprt &x, ieee_floatt::rounding_modet m)
      {
        return ieee_float_op_exprt{
          x,
          ID_floatbv_mult,
          ab_s,
          from_integer(static_cast<int>(m), unsigned_int_type())};
      };
      exprt lo = ab_s, hi = ab_s;
      for(long i = 1; i < n; ++i)
      {
        lo = bind(mul(lo, ieee_floatt::rounding_modet::ROUND_TO_MINUS_INF));
        hi = bind(mul(hi, ieee_floatt::rounding_modet::ROUND_TO_PLUS_INF));
      }
      const exprt mag =
        (n % 2 == 1)
          ? exprt{if_exprt{
              binary_relation_exprt{b, ID_lt, fzero}, unary_minus_exprt{r}, r}}
          : exprt{r};
      // Only when the products are finite (in range): beyond it the
      // overflow bound above applies.
      pending_checks.push_back(code_assumet{implies_exprt{
        and_exprt{not_exprt{isinf_exprt{hi}}, not_exprt{isnan_exprt{b}}},
        and_exprt{
          binary_relation_exprt{lo, ID_le, mag},
          binary_relation_exprt{mag, ID_le, hi}}}});
    }
    return r;
  };
  // An int converted to a double (rounding to nearest, PLR 6.1).
  auto to_double = [&](const exprt &v) -> exprt
  {
    if(v.type().id() == ID_floatbv)
      return v;
    return floatbv_typecast_exprt{
      v.type().id() == ID_bool ? typecast_exprt{v, python_int_type()} : v,
      from_integer(ieee_floatt::ROUND_TO_EVEN, unsigned_int_type()),
      ft};
  };
  auto is_int = [](const typet &t) {
    return t.id() == ID_signedbv || t.id() == ID_integer || t.id() == ID_bool;
  };
  if(base.type().id() == ID_floatbv || exponent.type().id() == ID_floatbv)
  {
    const symbol_exprt b = bind(to_double(base));
    const symbol_exprt e = bind(to_double(exponent));
    return float_power(b, e);
  }
  if(!is_int(base.type()) || !is_int(exponent.type()))
    return side_effect_expr_nondett{base.type(), loc};

  // int ** int (PLR 6.5): an int for a non-negative exponent, a float
  // (both operands converted to float) for a negative one; the result is
  // tagged when the exponent's sign is not known.
  const typet it =
    base.type().id() == ID_bool ? python_int_type() : base.type();
  const symbol_exprt b = bind(safe_typecast(base, it));
  const symbol_exprt e = bind(safe_typecast(exponent, it));
  const exprt zero = from_integer(0, it), one = from_integer(1, it);
  const exprt two = from_integer(2, it);
  // |b| <= 1 gives 0 (e > 0) or 1 or +-1 for any exponent; otherwise an
  // exponent of 64 or more overflows 64 bits (and is not modelled under
  // --python-unbounded-ints either: the model bound).
  const exprt small_base = and_exprt{
    binary_relation_exprt{b, ID_ge, unary_minus_exprt{one}},
    binary_relation_exprt{b, ID_le, one}};
  const exprt e_big = or_exprt{
    binary_relation_exprt{e, ID_ge, from_integer(64, it)},
    binary_relation_exprt{e, ID_le, from_integer(-64, it)}};
  if(it.id() == ID_signedbv)
    emit_int_overflow_guard(
      not_exprt{and_exprt{e_big, not_exprt{small_base}}}, loc);
  else
    bound(
      not_exprt{and_exprt{e_big, not_exprt{small_base}}},
      "exponent of ** beyond 63 (verifier model bound)");
  // Square-and-multiply over the low 6 bits of e (e in [0, 63] here).
  const symbol_exprt acc = bind(one);
  const symbol_exprt sq = bind(b);
  const exprt neg = binary_relation_exprt{e, ID_lt, zero};
  const symbol_exprt rest = bind(if_exprt{neg, unary_minus_exprt{e}, e});
  for(int k = 0; k < 6; ++k)
  {
    const exprt bit = notequal_exprt{mod_exprt{rest, two}, zero};
    code_blockt mul;
    if(it.id() == ID_signedbv)
    {
      const std::size_t mark = pending_checks.size();
      emit_int_overflow_guard(
        not_exprt{binary_overflow_exprt{acc, ID_overflow_mult, sq}}, loc);
      for(std::size_t j = mark; j < pending_checks.size(); ++j)
        mul.add(std::move(pending_checks[j]));
      pending_checks.erase(pending_checks.begin() + mark, pending_checks.end());
    }
    mul.add(code_frontend_assignt{acc, mult_exprt{acc, sq}});
    pending_checks.push_back(
      code_ifthenelset{and_exprt{bit, not_exprt{small_base}}, std::move(mul)});
    pending_checks.push_back(code_frontend_assignt{rest, div_exprt{rest, two}});
    if(k < 5)
    {
      code_blockt square;
      if(it.id() == ID_signedbv)
      {
        const std::size_t mark = pending_checks.size();
        emit_int_overflow_guard(
          not_exprt{binary_overflow_exprt{sq, ID_overflow_mult, sq}}, loc);
        for(std::size_t j = mark; j < pending_checks.size(); ++j)
          square.add(std::move(pending_checks[j]));
        pending_checks.erase(
          pending_checks.begin() + mark, pending_checks.end());
      }
      square.add(code_frontend_assignt{sq, mult_exprt{sq, sq}});
      pending_checks.push_back(code_ifthenelset{
        and_exprt{notequal_exprt{rest, zero}, not_exprt{small_base}},
        std::move(square)});
    }
  }
  // |b| <= 1: 1 for e == 0 or b == 1; 0 for b == 0; (-1) ** e by parity.
  const exprt small_result = if_exprt{
    equal_exprt{e, zero},
    one,
    if_exprt{
      equal_exprt{b, zero},
      zero,
      if_exprt{
        equal_exprt{b, one},
        one,
        if_exprt{
          equal_exprt{mod_exprt{e, two}, zero}, one, unary_minus_exprt{one}}}}};
  const exprt int_result = if_exprt{small_base, small_result, acc};
  // A negative exponent: float(b) ** float(e), whose exact value is
  // 1 / b ** -e. That is a double (the result, exactly) when b ** -e is
  // +-1 or +-2^k: computed as 1.0 / float(b ** -e). Otherwise some double
  // (float_power). b == 0 raises ZeroDivisionError.
  const std::size_t mark = pending_checks.size();
  const exprt float_any = float_power(to_double(b), to_double(e));
  guard_pending_checks(mark, neg);
  const exprt mag_acc = if_exprt{
    binary_relation_exprt{int_result, ID_lt, zero},
    unary_minus_exprt{int_result},
    int_result};
  const exprt power_of_two =
    it.id() == ID_signedbv
      ? exprt{and_exprt{
          binary_relation_exprt{mag_acc, ID_gt, zero},
          equal_exprt{bitand_exprt{mag_acc, minus_exprt{mag_acc, one}}, zero}}}
      : exprt{or_exprt{equal_exprt{mag_acc, one}, equal_exprt{mag_acc, two}}};
  const exprt float_result = if_exprt{
    power_of_two,
    exprt{div_exprt{double_to_floatbv(1.0), to_double(int_result)}},
    float_any};
  return if_exprt{
    neg,
    make_python_value(python_type_tagt::FLOAT, float_result),
    wrap_value(int_result)};
}

exprt python_convertert::convert_scalar_bin_op(
  const std::string &op,
  exprt left,
  exprt right,
  const jsont &expr)
{
  auto is_complex = [](const typet &t)
  {
    return t.id() == ID_struct &&
           to_struct_type(t).get_tag() == "python_complex";
  };
  // Unwrap tagged-union values to concrete types for operations.
  // Special case: 'list * value' / 'value * list' is a repeat, so
  // a tagged-union 'value' must be unwrapped to int (NOT to the
  // other operand's list type via __list_ptr — that breaks the
  // repeat semantics).
  if(is_python_value_type(left.type()))
  {
    typet target =
      right.type().id() != ID_struct && right.type().id() != ID_struct_tag
        ? right.type()
        : python_int_type();
    if(is_python_list_type(right.type()) && op == "Mult")
      target = python_int_type();
    left = unwrap_value(left, target);
  }
  if(is_python_value_type(right.type()))
  {
    typet target = left.type();
    if(is_python_list_type(left.type()) && op == "Mult")
      target = python_int_type();
    right = unwrap_value(right, target);
  }

  // Guard: if types are incompatible after unwrapping, cast to match
  if(
    left.type() != right.type() && op == "Add" &&
    (is_python_string_type(left.type()) ||
     is_python_string_type(right.type())) &&
    !(is_python_string_type(left.type()) &&
      is_python_string_type(right.type())))
  {
    // String + non-string: TypeError in Python
    pending_checks.push_back(raise_if(true_exprt{}, "TypeError"));
    return side_effect_expr_nondett{python_string_type(), source_locationt{}};
  }

  // PLR §6.7: String repetition: "ab" * 3 → "ababab"
  if(
    op == "Mult" &&
    (is_python_string_type(left.type()) || is_python_string_type(right.type())))
  {
    exprt str_op = is_python_string_type(left.type()) ? left : right;
    exprt num_op = is_python_string_type(left.type()) ? right : left;
    num_op = safe_typecast(num_op, signedbv_typet{64});

    // Constant-string optimization for repetition
    {
      auto sv = extract_string_value(str_op);
      if(!sv.has_value() && str_op.id() == ID_symbol)
      {
        auto it =
          string_constants.find(to_symbol_expr(str_op).get_identifier());
        if(it != string_constants.end())
          sv = it->second;
      }
      auto nv = try_eval_double(num_op);
      if(sv.has_value() && nv.has_value() && nv.value() >= 0)
      {
        std::string result;
        for(int i = 0; i < static_cast<int>(nv.value()); i++)
          result += sv.value();
        return python_string_literal(result);
      }
    }
    return side_effect_expr_nondett{python_string_type(), source_locationt{}};
    typet str_type = python_string_type();
    const auto &data_type = array_typet(
      unsignedbv_typet{8},
      from_integer(PYTHON_MAX_STRING_LENGTH, signedbv_typet{64}));
    member_exprt old_len{str_op, "length", signedbv_typet{64}};
    member_exprt old_data{str_op, "data", data_type};

    static unsigned str_rep_counter = 0;
    std::string tmp_name = "__str_rep_" + std::to_string(str_rep_counter++);
    std::string tmp_qname = qualify_name(tmp_name);
    irep_idt tmp_id{tmp_qname};
    if(symbol_table.lookup(tmp_id) == nullptr)
    {
      symbolt tmp_sym{tmp_id, str_type, "python"};
      tmp_sym.base_name = tmp_name;
      tmp_sym.is_lvalue = true;
      tmp_sym.is_state_var = true;
      symbol_table.add(tmp_sym);
    }
    symbol_exprt tmp = symbol_table.lookup_ref(tmp_id).symbol_expr();
    exprt new_len = mult_exprt{old_len, num_op};
    pending_checks.push_back(code_frontend_assignt{
      member_exprt{tmp, "length", signedbv_typet{64}}, new_len});
    member_exprt tmp_data{tmp, "data", data_type};
    for(std::size_t i = 0; i < PYTHON_MAX_STRING_LENGTH; i++)
    {
      exprt idx = from_integer(i, signedbv_typet{64});
      exprt src_idx = mod_exprt{idx, old_len};
      exprt val = if_exprt{
        binary_relation_exprt{idx, ID_lt, new_len},
        index_exprt{old_data, src_idx},
        from_integer(0, unsignedbv_typet{8})};
      pending_checks.push_back(
        code_frontend_assignt{index_exprt{tmp_data, idx}, val});
    }
    return std::move(tmp);
  }

  // Set operations: bitmap-based
  if(is_python_set_type(left.type()) && is_python_set_type(right.type()))
  {
    member_exprt lb{left, "bitmap", unsignedbv_typet{64}};
    member_exprt rb{right, "bitmap", unsignedbv_typet{64}};
    member_exprt lo{left, "offset", signedbv_typet{64}};
    exprt result_bitmap;
    if(op == "Sub")
      result_bitmap = bitand_exprt{lb, bitnot_exprt{rb}};
    else if(op == "BitOr") // a | b (union)
      result_bitmap = bitor_exprt{lb, rb};
    else if(op == "BitAnd") // a & b (intersection)
      result_bitmap = bitand_exprt{lb, rb};
    else if(op == "BitXor") // a ^ b (symmetric difference)
      result_bitmap = bitxor_exprt{lb, rb};
    else
      return minus_exprt{left, right}; // fallback for non-set ops
    return struct_exprt{{result_bitmap, lo}, python_set_type()};
  }

  // List concatenation: [1,2] + [3,4] → [1,2,3,4]
  // List concatenation: [1,2] + [3,4] → [1,2,3,4].
  // Under reference semantics an operand may be a python_value LIST reference
  // (e.g. `[1] + r` where r iterates a list[python_value]); deref it to the
  // concrete list first. If the two element types differ (e.g. list[int] +
  // list[python_value]), promote both to list[python_value] so the merged
  // data array is type-uniform.
  {
    exprt cl = left;
    exprt cr = right;
    if(ref_mutables && op == "Add" && is_python_value_type(cl.type()))
      cl = python_value_list(cl);
    if(ref_mutables && op == "Add" && is_python_value_type(cr.type()))
      cr = python_value_list(cr);
    if(
      ref_mutables && is_python_list_type(cl.type()) &&
      is_python_list_type(cr.type()) && op == "Add")
    {
      if(cl.type() != cr.type())
      {
        cl = rebuild_list_as_pv(cl);
        cr = rebuild_list_as_pv(cr);
      }
      left = cl;
      right = cr;
    }
  }
  // Constant-fold list concatenation when BOTH operands resolve to constant
  // list literals (directly, or a Name via list_literals). Concatenation always
  // produces a FRESH list in Python, so folding to a new constant struct is
  // sound regardless of operand aliasing, and it keeps length/content trackable
  // (via list_literals on the assign) -- closing sorted/min/max-over-concat
  // (mixed-category KNOWNBUG), len(), and index folding through `a + b`.
  // Requirements learned from an earlier reverted spike: resolve Names to their
  // literal, and PROMOTE mismatched element types to python_value (via
  // rebuild_list_as_pv) so the merged data array is type-uniform (else a
  // list[int] + list[str] merge is malformed).
  if(op == "Add")
  {
    auto resolve_const_list = [&](const exprt &e) -> std::optional<exprt>
    {
      if(e.id() == ID_struct && is_python_list_type(e.type()))
        return e;
      if(e.id() == ID_symbol)
      {
        auto it = list_literals.find(to_symbol_expr(e).get_identifier());
        if(
          it != list_literals.end() && it->second.id() == ID_struct &&
          is_python_list_type(it->second.type()))
          return it->second;
      }
      return std::nullopt;
    };
    std::optional<exprt> lco = resolve_const_list(left);
    std::optional<exprt> rco = resolve_const_list(right);
    if(lco && rco)
    {
      exprt lc = *lco, rc = *rco;
      // Promote to a common element type when they differ.
      if(lc.type() != rc.type())
      {
        lc = rebuild_list_as_pv(lc);
        rc = rebuild_list_as_pv(rc);
      }
      if(lc.type() == rc.type())
      {
        // Decode both literals shape-agnostically (bounded array
        // literal or the flag's store-chain).
        auto lel = list_literal_leading(lc);
        auto rel = list_literal_leading(rc);
        if(
          lel.has_value() && rel.has_value() &&
          (python_smt_containers_flag() ||
           lel->size() + rel->size() <=
             static_cast<std::size_t>(PYTHON_MAX_LIST_LENGTH)))
        {
          const auto &mdt =
            to_array_type(to_struct_type(lc.type()).components()[1].type());
          const std::size_t n = lel->size() + rel->size();
          exprt::operandst merged = std::move(*lel);
          for(auto &e : *rel)
            merged.push_back(std::move(e));
          exprt merged_data = build_list_data(std::move(merged), mdt);
          return struct_exprt{
            {from_integer(n, signedbv_typet{64}), merged_data}, lc.type()};
        }
      }
    }
  }

  if(
    is_python_list_type(left.type()) && is_python_list_type(right.type()) &&
    op == "Add")
  {
    // The general concat below reads BOTH operands' data with the LEFT
    // operand's element type. When the element types DIFFER (e.g.
    // `list(zip(..))` [list of tuples] + `[5]` [list of int]) that reads the
    // right operand's elements at the wrong type -> a definite WRONG value,
    // which lets `!=` be wrongly PROVED (a false proof found by the mutation-
    // oracle). Constant different-type concat was already promoted+folded
    // above; a non-constant different-type concat cannot be soundly merged
    // (python_value has no TUPLE tag to unify tuple elements), so
    // over-approximate soundly with a nondet list.
    if(left.type() != right.type())
      return side_effect_expr_nondett{
        python_list_type(python_value_type()), get_location(expr)};
    const auto &list_st = to_struct_type(left.type());
    const auto &data_type = to_array_type(list_st.components()[1].type());
    typet elem_type = data_type.element_type();

    member_exprt left_len{left, "length", signedbv_typet{64}};
    member_exprt right_len{right, "length", signedbv_typet{64}};
    member_exprt left_data{left, "data", data_type};
    member_exprt right_data{right, "data", data_type};

    exprt new_len = plus_exprt{left_len, right_len};
    // The result holds at most PYTHON_MAX_LIST_LENGTH elements; a longer
    // concatenation is reported (python-model-bound) and cut, not silently
    // truncated (which would leave length > modelled data).
    emit_count_capacity_guard(
      pending_checks, new_len, PYTHON_MAX_LIST_LENGTH, get_location(expr));
    exprt::operandst elems;
    for(std::size_t i = 0; i < PYTHON_MAX_LIST_LENGTH; i++)
    {
      exprt idx = from_integer(i, signedbv_typet{64});
      // If i < left_len, take from left; else take from right at i-left_len
      elems.push_back(if_exprt{
        binary_relation_exprt{idx, ID_lt, left_len},
        index_exprt{left_data, idx},
        index_exprt{right_data, minus_exprt{idx, left_len}}});
    }
    array_exprt new_data{std::move(elems), data_type};
    return struct_exprt{{new_len, new_data}, left.type()};
  }

  // List repetition with content tracking: lst * n or n * lst
  if(
    op == "Mult" && is_python_list_type(right.type()) &&
    !is_python_list_type(left.type()))
  {
    std::swap(left, right); // normalize to lst * n
  }
  if(is_python_list_type(left.type()) && op == "Mult")
  {
    // Constant-fold `xs * n` over a CONSTANT list with a CONSTANT n -> a
    // CONSTANT struct (keeps list_literals trackable, enables chained
    // `(xs*n)[::-k]` folding; same root as the concat/slice folds).
    {
      const exprt *cl = nullptr;
      if(left.id() == ID_struct)
        cl = &left;
      else if(left.id() == ID_symbol)
      {
        auto it = list_literals.find(to_symbol_expr(left).get_identifier());
        if(it != list_literals.end() && it->second.id() == ID_struct)
          cl = &it->second;
      }
      auto nv = try_eval_double(right);
      if(
        cl != nullptr && cl->operands().size() >= 2 &&
        cl->operands()[0].is_constant() && cl->operands()[1].id() == ID_array &&
        nv.has_value() && *nv == std::floor(*nv))
      {
        mp_integer src_len;
        if(
          !to_integer(to_constant_expr(cl->operands()[0]), src_len) &&
          src_len > 0)
        {
          const long long sl = src_len.to_long();
          long long nn = (long long)*nv;
          if(nn < 0)
            nn = 0;
          const long long total = sl * nn;
          if(total >= 0 && total <= (long long)PYTHON_MAX_LIST_LENGTH)
          {
            const exprt &cdata = cl->operands()[1];
            const auto &dt =
              to_array_type(to_struct_type(cl->type()).components()[1].type());
            exprt::operandst el;
            el.reserve(PYTHON_MAX_LIST_LENGTH);
            for(std::size_t i = 0; i < PYTHON_MAX_LIST_LENGTH; i++)
            {
              if((long long)i < total)
                el.push_back(cdata.operands()[(long long)i % sl]);
              else
                el.push_back(safe_zero(dt.element_type()));
            }
            return struct_exprt{
              {from_integer(total, signedbv_typet{64}),
               array_exprt{std::move(el), dt}},
              cl->type()};
          }
        }
      }
    }
    struct_typet list_type = to_struct_type(left.type());
    const auto &data_type = to_array_type(list_type.components()[1].type());
    member_exprt old_len{left, "length", signedbv_typet{64}};
    member_exprt old_data{left, "data", data_type};
    // PLR §3.2: unwrap python_value to int when needed (the
    // right-hand side could be a tagged union holding an int).
    // The Mult-aware unwrap path above already handles this for
    // python_value-typed operands; the cast here also handles
    // any other numeric operand (signedbv, floatbv, bool).
    exprt n = safe_typecast(right, signedbv_typet{64});

    static unsigned list_repeat_counter = 0;
    std::string tmp_name =
      "__list_repeat_" + std::to_string(list_repeat_counter++);
    std::string tmp_qname = qualify_name(tmp_name);
    irep_idt tmp_id{tmp_qname};

    if(symbol_table.lookup(tmp_id) == nullptr)
    {
      symbolt tmp_sym{tmp_id, list_type, "python"};
      tmp_sym.base_name = tmp_name;
      tmp_sym.is_lvalue = true;
      tmp_sym.is_state_var = true;
      symbol_table.add(tmp_sym);
    }

    const symbolt &tmp_sym = symbol_table.lookup_ref(tmp_id);
    symbol_exprt tmp = tmp_sym.symbol_expr();

    pending_checks.push_back(code_frontend_assignt{
      member_exprt{tmp, "length", signedbv_typet{64}}, mult_exprt{old_len, n}});

    // Copy data: tmp.data[i] = i < new_len ? old.data[i % old.length] : 0
    member_exprt tmp_data{tmp, "data", data_type};
    exprt new_len = mult_exprt{old_len, n};
    // Report (python-model-bound) + cut a repetition whose result exceeds
    // PYTHON_MAX_LIST_LENGTH, rather than silently filling only `cap` slots
    // while the length field claims more.
    emit_count_capacity_guard(
      pending_checks, new_len, PYTHON_MAX_LIST_LENGTH, get_location(expr));
    for(std::size_t i = 0; i < PYTHON_MAX_LIST_LENGTH; i++)
    {
      exprt idx = from_integer(i, signedbv_typet{64});
      exprt src_idx = mod_exprt{idx, old_len};
      exprt val = if_exprt{
        binary_relation_exprt{idx, ID_lt, new_len},
        index_exprt{old_data, src_idx},
        safe_zero(data_type.element_type())};
      pending_checks.push_back(
        code_frontend_assignt{index_exprt{tmp_data, idx}, val});
    }

    return std::move(tmp);
  }

  // Type promotion: Python promotes bool → int → float. For
  // BinOp we widen to whichever side is more numerically
  // general.
  if(left.type() != right.type())
  {
    if(left.type().id() == ID_floatbv)
      right = safe_typecast(right, left.type());
    else if(right.type().id() == ID_floatbv)
      left = safe_typecast(left, right.type());
    else if(left.type().id() == ID_bool && right.type().id() == ID_signedbv)
      left = safe_typecast(left, right.type());
    else if(right.type().id() == ID_bool && left.type().id() == ID_signedbv)
      right = safe_typecast(right, left.type());
    else if(
      left.type().id() == ID_signedbv && right.type().id() == ID_signedbv &&
      to_signedbv_type(left.type()).get_width() !=
        to_signedbv_type(right.type()).get_width())
    {
      // Mixed-width int: widen to the larger.
      if(
        to_signedbv_type(left.type()).get_width() >
        to_signedbv_type(right.type()).get_width())
        right = safe_typecast(right, left.type());
      else
        left = safe_typecast(left, right.type());
    }
  }

  // PLR §6.7: bool is a numeric subtype of int. For arithmetic
  // operations, coerce bool operands to int so `True + True == 2`
  // rather than `True | True == True`.
  if(
    left.type().id() == ID_bool && right.type().id() == ID_bool &&
    (op == "Add" || op == "Sub" || op == "Mult" || op == "FloorDiv" ||
     op == "Mod" || op == "Pow" || op == "BitAnd" || op == "BitOr" ||
     op == "BitXor" || op == "LShift" || op == "RShift"))
  {
    left = safe_typecast(left, python_int_type());
    right = safe_typecast(right, python_int_type());
  }

  if(op == "Add")
  {
    if(
      (left.type().id() == ID_struct || left.type().id() == ID_struct_tag) &&
      !is_python_string_type(left.type()) && !is_python_list_type(left.type()))
    {
      // Opaque struct + struct (e.g., datetime arithmetic). The
      // SMT2 back-end with use_datatypes can't lower this to a
      // primitive operation. Sound over-approximation: nondet
      // result of the left's type.
      log_overapprox(
        "binary '+' on opaque struct types — returning nondet result");
      return side_effect_expr_nondett{left.type(), source_locationt{}};
    }
    if(left.type().id() == ID_signedbv && right.type().id() == ID_signedbv)
      emit_int_overflow_guard(
        not_exprt{binary_overflow_exprt{left, ID_overflow_plus, right}},
        get_location(expr));
    return plus_exprt{left, right};
  }
  else if(op == "Sub")
  {
    if(
      (left.type().id() == ID_struct || left.type().id() == ID_struct_tag) &&
      !is_python_string_type(left.type()) && !is_python_list_type(left.type()))
    {
      log_overapprox(
        "binary '-' on opaque struct types — returning nondet result");
      return side_effect_expr_nondett{left.type(), source_locationt{}};
    }
    if(left.type().id() == ID_signedbv && right.type().id() == ID_signedbv)
      emit_int_overflow_guard(
        not_exprt{binary_overflow_exprt{left, ID_overflow_minus, right}},
        get_location(expr));
    return minus_exprt{left, right};
  }
  else if(op == "Mult")
  {
    if(
      (left.type().id() == ID_struct || left.type().id() == ID_struct_tag) &&
      !is_python_string_type(left.type()) && !is_python_list_type(left.type()))
    {
      log_overapprox(
        "binary '*' on opaque struct types — returning nondet result");
      return side_effect_expr_nondett{left.type(), source_locationt{}};
    }
    if(left.type().id() == ID_signedbv && right.type().id() == ID_signedbv)
      emit_int_overflow_guard(
        not_exprt{binary_overflow_exprt{left, ID_overflow_mult, right}},
        get_location(expr));
    return mult_exprt{left, right};
  }
  else if(op == "FloorDiv")
  {
    // PLR §6.7: Complex // anything raises TypeError
    if(is_complex(left.type()) || is_complex(right.type()))
    {
      pending_checks.push_back(raise_if(true_exprt{}, "TypeError"));
      return from_integer(0, python_int_type());
    }
    // Python handles division by zero as ZeroDivisionError exception,
    // not as a property check. Set the exception flag instead.
    // (only when no exception is active: the first one raised wins; a
    // float zero is also -0.0)
    emit_conditional_exception(
      right.type().id() == ID_floatbv
        ? exprt{ieee_float_equal_exprt{right, safe_zero(right.type())}}
        : exprt{equal_exprt{right, safe_zero(right.type())}},
      "ZeroDivisionError");
    // PLR §6.7: Floor division rounds toward negative infinity
    // Constant evaluation
    if(
      left.is_constant() && right.is_constant() &&
      left.type().id() == ID_signedbv && right.type().id() == ID_signedbv)
    {
      mp_integer a, b;
      if(
        !to_integer(to_constant_expr(left), a) &&
        !to_integer(to_constant_expr(right), b) && b != 0)
      {
        mp_integer q = a / b;
        mp_integer r = a % b;
        if(r != 0 && ((a < 0) != (b < 0)))
          q -= 1;
        return from_integer(q, left.type());
      }
    }
    // C division truncates toward zero. Adjust for negative results:
    // floor_div(a, b) = a/b - (1 if (a%b != 0 and sign(a) != sign(b)) else 0)
    if(left.type().id() == ID_signedbv || left.type().id() == ID_unsignedbv)
    {
      exprt quotient = div_exprt{left, right};
      exprt remainder = mod_exprt{left, right};
      exprt has_remainder =
        notequal_exprt{remainder, from_integer(0, left.type())};
      // Signs differ; bitwise xor is not defined on unbounded ints.
      exprt diff_sign = notequal_exprt{
        binary_relation_exprt{left, ID_lt, from_integer(0, left.type())},
        binary_relation_exprt{right, ID_lt, from_integer(0, right.type())}};
      return minus_exprt{
        quotient,
        if_exprt{
          and_exprt{has_remainder, diff_sign},
          from_integer(1, left.type()),
          from_integer(0, left.type())}};
    }
    // Mathematical integers (--python-unbounded-ints): SMT-LIB Int
    // division is EUCLIDEAN (remainder always >= 0), Python floor
    // division rounds toward -infinity (PLR §6.7); they differ for a
    // NEGATIVE divisor with a nonzero remainder (7 // -2: Euclidean -3,
    // Python -4) -- falling through to div_exprt was a value
    // miscomputation (a latent false-proof vector). Construct the
    // floored quotient from the floored remainder via EXACT division
    // (b divides a - r_f, and all division semantics agree on exact
    // division): r_f = (b < 0 && r_e != 0) ? r_e + b : r_e;
    // q_f = (a - r_f) / b.
    if(left.type().id() == ID_integer && right.type().id() == ID_integer)
    {
      const exprt r_e = euclidean_mod_exprt{left, right};
      const exprt zero = from_integer(0, integer_typet{});
      exprt r_f = if_exprt{
        and_exprt{
          binary_relation_exprt{right, ID_lt, zero}, notequal_exprt{r_e, zero}},
        plus_exprt{r_e, right},
        r_e};
      return div_exprt{minus_exprt{left, std::move(r_f)}, right};
    }
    // PLR §6.7: float floor division is floor(left / right) (the result is a
    // float). Without the floor this returned plain true division
    // (`7.0 // 2.0 == 3.5` instead of `3.0`) -- a correctness false proof.
    // Same float-floor encoding as the float Mod branch below: truncate toward
    // zero via an int64 round-trip, then subtract 1 when the quotient is below
    // the truncation (i.e. it was negative and non-integral).
    if(left.type().id() == ID_floatbv || right.type().id() == ID_floatbv)
      return python_float_divmod(
               safe_typecast(left, double_type()),
               safe_typecast(right, double_type()),
               get_location(expr))
        .first;
    return div_exprt{left, right};
  }
  else if(op == "Mod")
  {
    // Constant evaluation: compute at conversion time
    if(
      left.is_constant() && right.is_constant() &&
      left.type().id() == ID_signedbv && right.type().id() == ID_signedbv)
    {
      mp_integer a, b;
      if(
        !to_integer(to_constant_expr(left), a) &&
        !to_integer(to_constant_expr(right), b) && b != 0)
      {
        // Python modulo: result has same sign as divisor
        mp_integer r = a % b;
        if(r != 0 && ((a < 0) != (b < 0)))
          r += b;
        return from_integer(r, left.type());
      }
    }
    // PLR §6.7: Complex % anything raises TypeError
    if(is_complex(left.type()) || is_complex(right.type()))
    {
      pending_checks.push_back(raise_if(true_exprt{}, "TypeError"));
      return from_integer(0, python_int_type());
    }
    // Python handles modulo by zero as ZeroDivisionError exception
    // (only when no exception is active: the first one raised wins; a
    // float zero is also -0.0)
    emit_conditional_exception(
      right.type().id() == ID_floatbv
        ? exprt{ieee_float_equal_exprt{right, safe_zero(right.type())}}
        : exprt{equal_exprt{right, safe_zero(right.type())}},
      "ZeroDivisionError");
    // PLR §6.7: Python modulo: result has same sign as divisor
    if(left.type().id() == ID_signedbv || left.type().id() == ID_unsignedbv)
    {
      exprt c_mod = mod_exprt{left, right};
      exprt has_rem = notequal_exprt{c_mod, from_integer(0, left.type())};
      // Signs differ; bitwise xor is not defined on unbounded ints.
      exprt diff_sign = notequal_exprt{
        binary_relation_exprt{left, ID_lt, from_integer(0, left.type())},
        binary_relation_exprt{right, ID_lt, from_integer(0, right.type())}};
      return if_exprt{
        and_exprt{has_rem, diff_sign}, plus_exprt{c_mod, right}, c_mod};
    }
    // Float modulo: CPython's float_rem (fmod, then the divisor's sign)
    if(left.type().id() == ID_floatbv || right.type().id() == ID_floatbv)
      return python_float_divmod(
               safe_typecast(left, double_type()),
               safe_typecast(right, double_type()),
               get_location(expr))
        .second;
    // Mathematical integers (--python-unbounded-ints): Python modulo
    // takes the DIVISOR's sign (PLR §6.7); SMT-LIB's Int mod is
    // Euclidean (always >= 0). Correct for a negative divisor:
    // r_f = (b < 0 && r_e != 0) ? r_e + b : r_e. Falling through to
    // nondet made every `a % b` unconstrained under the flag (spurious
    // failures AND both-ways branching).
    if(left.type().id() == ID_integer && right.type().id() == ID_integer)
    {
      const exprt r_e = euclidean_mod_exprt{left, right};
      const exprt zero = from_integer(0, integer_typet{});
      return if_exprt{
        and_exprt{
          binary_relation_exprt{right, ID_lt, zero}, notequal_exprt{r_e, zero}},
        plus_exprt{r_e, right},
        r_e};
    }
    // Non-integer types: return nondet
    return side_effect_expr_nondett{python_int_type(), source_locationt{}};
  }
  else if(op == "Pow")
  {
    // PLR §6.5: The power operator
    // For constant integer exponents, unroll the multiplication.
    // For negative exponents, return 1.0 / (base ** abs(exp)).
    mp_integer exp_val;
    bool exp_known = false;
    if(
      right.is_constant() &&
      (right.type().id() == ID_signedbv || right.type().id() == ID_integer))
      exp_known = !to_integer(to_constant_expr(right), exp_val);
    // Handle -N (UnaryOp USub on constant)
    if(
      !exp_known && right.id() == ID_unary_minus &&
      right.operands().size() == 1 && right.operands()[0].is_constant())
    {
      mp_integer pos_val;
      if(!to_integer(to_constant_expr(right.operands()[0]), pos_val))
      {
        exp_val = -pos_val;
        exp_known = true;
      }
    }
    // PLR §6.5: Complex power is handled in the
    // is_complex(left) && is_complex(right) block above. If
    // the early block didn't fold, fall through to nondet.
    if(is_complex(left.type()))
      return side_effect_expr_nondett{left.type(), source_locationt{}};

    // Constant base and exponent: compute pow() at conversion time
    // Handle typecast(constant) as constant (from int→float promotion)
    auto ev_base = try_eval_double(left);
    auto ev_exp = try_eval_double(right);
    if(ev_base.has_value() && ev_exp.has_value())
    {
      double base_d = ev_base.value(), exp_d = ev_exp.value();
      double result_d = std::pow(base_d, exp_d);
      if(
        right.type().id() == ID_floatbv || exp_d < 0 ||
        exp_d != std::floor(exp_d))
      {
        // float_pow: 0.0 to a negative power is ZeroDivisionError, an
        // infinite result of finite operands OverflowError; a negative
        // base to a fractional power is complex (not modelled)
        if(base_d == 0 && exp_d < 0)
        {
          emit_conditional_exception(true_exprt{}, "ZeroDivisionError");
          return side_effect_expr_nondett{double_type(), get_location(expr)};
        }
        if(
          std::isfinite(base_d) && std::isfinite(exp_d) && base_d < 0 &&
          exp_d != std::floor(exp_d))
        {
          source_locationt aloc = get_location(expr);
          aloc.set_property_class("python-model-bound");
          aloc.set_comment("complex result of ** (verifier model bound)");
          code_assertt a{false_exprt{}};
          a.add_source_location() = aloc;
          pending_checks.push_back(std::move(a));
          pending_checks.push_back(code_assumet{false_exprt{}});
          return side_effect_expr_nondett{double_type(), get_location(expr)};
        }
        if(
          std::isinf(result_d) && std::isfinite(base_d) && std::isfinite(exp_d))
        {
          emit_conditional_exception(true_exprt{}, "OverflowError");
          return side_effect_expr_nondett{double_type(), get_location(expr)};
        }
        return double_to_floatbv(result_d);
      }
      // Integer result. Compute EXACTLY with mp_integer when the base and
      // exponent are exact integer constants -- std::pow + cast-to-long-long
      // both loses precision above 2**53 AND truncates beyond 64-bit (a silent
      // false proof, e.g. 10**19). Strip int->float promotion typecasts to
      // recover the integer constants.
      auto strip_cast = [](exprt e) -> exprt
      {
        while(e.id() == ID_typecast && e.operands().size() == 1)
          e = to_typecast_expr(e).op();
        return e;
      };
      const exprt lb = strip_cast(left), rb = strip_cast(right);
      mp_integer base_i, exp_i;
      if(
        lb.is_constant() && rb.is_constant() &&
        !to_integer(to_constant_expr(lb), base_i) &&
        !to_integer(to_constant_expr(rb), exp_i) && exp_i >= 0)
      {
        // PLR §6.5: x ** 0 == 1 for every x (including 0 ** 0); avoid calling
        // power(base, 0) (whose result for 0**0 is convention-dependent).
        if(exp_i == 0)
          return from_integer(1, left.type());
        const mp_integer res = power(base_i, exp_i);
        if(left.type().id() == ID_integer)
          return from_integer(res, integer_typet{}); // unbounded: exact
        // DEFAULT 64-bit model: report+cut if the exact result exceeds the
        // signedbv[64] range, instead of silently wrapping.
        const mp_integer hi = power(2, 63) - 1;
        const mp_integer lo = -power(2, 63);
        if(res < lo || res > hi)
        {
          emit_int_overflow_guard(false_exprt{}, get_location(expr));
          return from_integer(0, left.type()); // path cut by the assume
        }
        return from_integer(res, left.type());
      }
      return from_integer(
        mp_integer{static_cast<long long>(result_d)}, left.type());
    }

    if(exp_known)
    {
      bool negative = exp_val < 0;
      if(negative)
        exp_val = -exp_val;

      if(exp_val == 0)
        return from_integer(1, left.type());

      // Constant base and exponent: compute at conversion time
      if(
        left.is_constant() &&
        (left.type().id() == ID_signedbv || left.type().id() == ID_integer))
      {
        mp_integer base_val;
        if(!to_integer(to_constant_expr(left), base_val))
        {
          mp_integer result_val{1};
          for(mp_integer i = 0; i < exp_val; ++i)
            result_val *= base_val;
          if(negative)
          {
            ieee_floatt fv{
              ieee_float_spect::double_precision(),
              ieee_floatt::rounding_modet::ROUND_TO_EVEN};
            fv.from_integer(result_val);
            ieee_floatt one{
              ieee_float_spect::double_precision(),
              ieee_floatt::rounding_modet::ROUND_TO_EVEN};
            one.from_integer(1);
            return div_exprt{one.to_expr(), fv.to_expr()};
          }
          return from_integer(result_val, left.type());
        }
      }

      // A float base: the platform's pow (symbolic_power), not a product
      // rounded at every step (which differs from pow in the last bit).
      if(left.type().id() == ID_floatbv)
        return symbolic_power(left, right, expr);
      // Unroll: base * base * ... (up to reasonable limit)
      if(exp_val <= 16)
      {
        exprt result = left;
        for(mp_integer i = 1; i < exp_val; ++i)
          result = mult_exprt{result, left};
        if(negative)
        {
          typet ft = double_type();
          ieee_floatt one{
            ieee_float_spect::double_precision(),
            ieee_floatt::rounding_modet::ROUND_TO_EVEN};
          one.from_integer(1);
          // Use ieee_floatt for exact base conversion
          exprt float_result = result;
          if(result.is_constant() && result.type().id() == ID_signedbv)
          {
            mp_integer rv;
            if(!to_integer(to_constant_expr(result), rv))
            {
              ieee_floatt fv{
                ieee_float_spect::double_precision(),
                ieee_floatt::rounding_modet::ROUND_TO_EVEN};
              fv.from_integer(rv);
              float_result = fv.to_expr();
            }
            else
              float_result = typecast_exprt{result, ft};
          }
          else
            float_result = typecast_exprt{result, ft};
          return div_exprt{one.to_expr(), float_result};
        }
        return result;
      }
    }
    // Variable exponent: build if-then-else chain for b=-16..16
    // (only for scalar types — complex handled above). The
    // negative-exponent branch produces a float (1.0 / base**|n|);
    // positive branches produce the same type as the base.
    return symbolic_power(left, right, expr);
  }
  else if(op == "Div")
  {
    // PLR §6.7: True division always returns float.
    // For constant integer operands, compute exactly with ieee_floatt
    if(
      left.is_constant() && right.is_constant() &&
      left.type().id() == ID_signedbv && right.type().id() == ID_signedbv)
    {
      mp_integer lv, rv;
      if(
        !to_integer(to_constant_expr(left), lv) &&
        !to_integer(to_constant_expr(right), rv) && rv != 0)
      {
        ieee_floatt fl{
          ieee_float_spect::double_precision(),
          ieee_floatt::rounding_modet::ROUND_TO_EVEN};
        fl.from_integer(lv);
        ieee_floatt fr{
          ieee_float_spect::double_precision(),
          ieee_floatt::rounding_modet::ROUND_TO_EVEN};
        fr.from_integer(rv);
        fl /= fr;
        return fl.to_expr();
      }
    }
    typet float_type = double_type();
    // Set ZeroDivisionError for division by zero
    // (only when no exception is active: the first one raised wins; a
    // float zero is also -0.0)
    emit_conditional_exception(
      right.type().id() == ID_floatbv
        ? exprt{ieee_float_equal_exprt{right, safe_zero(right.type())}}
        : exprt{equal_exprt{right, safe_zero(right.type())}},
      "ZeroDivisionError");
    exprt fl = safe_typecast(left, float_type);
    exprt fr = safe_typecast(right, float_type);
    return if_exprt{
      equal_exprt{right, safe_zero(right.type())},
      safe_zero(float_type),
      div_exprt{fl, fr}};
  }
  else if(op == "BitOr" || op == "BitAnd" || op == "BitXor")
  {
    // PLR §6.9: bitwise ops require integer-like operands. For
    // set/list-of-string operands (and mixed-type operands that the
    // set-handling block above did not pick up), a bitvector bit-op
    // is ill-typed and would trip solver invariants; return a typed
    // nondet instead. Visible with --python-strict-warnings.
    const bool left_int =
      left.type().id() == ID_signedbv || left.type().id() == ID_unsignedbv ||
      left.type().id() == ID_integer || left.type().id() == ID_bool;
    const bool right_int =
      right.type().id() == ID_signedbv || right.type().id() == ID_unsignedbv ||
      right.type().id() == ID_integer || right.type().id() == ID_bool;
    if(!left_int || !right_int)
    {
      log_overapprox(
        std::string{"bitwise "} + op +
        " on non-integer operand: using nondet over-approximation");
      // Pick a result type: prefer left's type if it's a struct,
      // else python_int_type().
      const typet &rt =
        (left.type().id() == ID_struct || left.type().id() == ID_struct_tag)
          ? left.type()
          : python_int_type();
      return side_effect_expr_nondett{rt, source_locationt{}};
    }
    // Bitwise ops require bitvectors — cast if using unbounded ints
    if(left.type().id() == ID_integer)
    {
      // Unbounded ints (--python-unbounded-ints, the SOUND mode): a 64-bit
      // bitwise is exact ONLY when both operands fit signedbv[64]. The old
      // unconditional cast TRUNCATED and wrapped (a leak: `(2**70) & (2**70)`
      // proved == 0). Fold constants exactly (arbitrary precision); for
      // symbolic operands select the 64-bit result when both fit, else a sound
      // nondet (the solver has no arbitrary-precision bitwise). In-range
      // bitwise (the common flags/masks case) stays precise; out-of-range is
      // over-approximated, never wrapped.
      mp_integer lv, rv;
      if(
        left.is_constant() && right.is_constant() &&
        !to_integer(to_constant_expr(left), lv) &&
        !to_integer(to_constant_expr(right), rv))
      {
        const mp_integer res = op == "BitOr"    ? bitwise_or(lv, rv)
                               : op == "BitAnd" ? bitwise_and(lv, rv)
                                                : bitwise_xor(lv, rv);
        return from_integer(res, integer_typet{});
      }
      // PLR 6.9: bitwise operations act on the infinite two's complement
      // representation. With a constant mask m >= 0 of K bits, x & m only
      // sees the low K bits of x, which are x % 2**K (Euclidean, as
      // Python's %): exact for every x and free of 64-bit range guards. For
      // m = 2**K - 1 that is the result, otherwise a K-bit and of it. With
      // m < 0 whose bits K and up are all set, x & m == x - x % 2**K +
      // x & (m + 2**K).
      if(op == "BitAnd")
      {
        const namespacet sns{symbol_table};
        const exprt ls = simplify_expr(left, sns);
        const exprt rs = simplify_expr(right, sns);
        const bool lc =
          ls.is_constant() && !to_integer(to_constant_expr(ls), lv);
        const bool rc =
          rs.is_constant() && !to_integer(to_constant_expr(rs), rv);
        if(lc != rc)
        {
          mp_integer m = lc ? lv : rv;
          const exprt &x = lc ? right : left;
          const integer_typet z;
          auto low_bits = [&](std::size_t k) -> exprt {
            return euclidean_mod_exprt{x, from_integer(power(2, k), z)};
          };
          exprt high = nil_exprt{};
          if(m < 0)
          {
            std::size_t k = 0;
            while(-power(2, k) > m)
              ++k;
            high = minus_exprt{x, low_bits(k)};
            m += power(2, k);
          }
          std::size_t k = 0;
          while(power(2, k) <= m)
            ++k;
          exprt low;
          if(m == 0)
            low = from_integer(0, z);
          else if(m == power(2, k) - 1)
            low = low_bits(k);
          else
          {
            const unsignedbv_typet bv{k};
            low = typecast_exprt{
              bitand_exprt{
                typecast_exprt{low_bits(k), bv}, from_integer(m, bv)},
              z};
          }
          if(high.is_nil())
            return low;
          return simplify_expr(plus_exprt{high, low}, sns);
        }
      }
      const exprt l64 = typecast_exprt{left, signedbv_typet{64}};
      const exprt r64 = typecast_exprt{right, signedbv_typet{64}};
      exprt bw64;
      if(op == "BitOr")
        bw64 = bitor_exprt{l64, r64};
      else if(op == "BitAnd")
        bw64 = bitand_exprt{l64, r64};
      else
        bw64 = bitxor_exprt{l64, r64};
      const exprt lo = from_integer(-power(2, 63), integer_typet{});
      const exprt hi = from_integer(power(2, 63) - 1, integer_typet{});
      auto in64 = [&](const exprt &e) -> exprt
      {
        return and_exprt{
          binary_relation_exprt{e, ID_ge, lo},
          binary_relation_exprt{e, ID_le, hi}};
      };
      static unsigned bw_nd_ctr = 0;
      const irep_idt nd_id{
        qualify_name("__bitw_nd_" + std::to_string(bw_nd_ctr++))};
      if(symbol_table.lookup(nd_id) == nullptr)
      {
        symbolt s{nd_id, integer_typet{}, "python"};
        s.base_name = id2string(nd_id);
        s.is_lvalue = true;
        s.is_state_var = true;
        symbol_table.add(s);
      }
      const exprt nd = symbol_table.lookup_ref(nd_id).symbol_expr();
      return if_exprt{
        and_exprt{in64(left), in64(right)},
        typecast_exprt{bw64, integer_typet{}},
        nd};
    }
    if(op == "BitOr")
      return bitor_exprt{left, right};
    if(op == "BitAnd")
      return bitand_exprt{left, right};
    return bitxor_exprt{left, right};
  }
  else if(op == "LShift")
  {
    // Negative shift raises ValueError (both int widths).
    auto emit_neg_shift_check = [&]()
    {
      emit_conditional_exception(
        binary_relation_exprt{right, ID_lt, from_integer(0, right.type())},
        "ValueError");
    };
    if(left.type().id() == ID_integer)
    {
      // Unbounded int (--python-unbounded-ints): x << n == x * 2**n in the
      // mathematical-integer domain. The old code truncated to signedbv64 and
      // WRAPPED (so `1 << 70` false-proved == 0 even in the sound mode). For a
      // constant non-negative shift, multiply by the exact 2**n; for a
      // symbolic/negative shift, over-approximate soundly with a nondet integer
      // rather than truncate-and-wrap.
      emit_neg_shift_check();
      mp_integer n;
      if(
        right.is_constant() && !to_integer(to_constant_expr(right), n) &&
        n >= 0)
        return mult_exprt{left, from_integer(power(2, n), integer_typet{})};
      return side_effect_expr_nondett{integer_typet{}, source_locationt{}};
    }
    emit_neg_shift_check();
    {
      // Overflow guard only for a non-negative constant shift amount: a
      // negative shift is a ValueError (handled above), and `overflow_shl`
      // with a negative shift trips a power() precondition in the simplifier.
      mp_integer sh;
      if(
        left.type().id() == ID_signedbv && right.is_constant() &&
        !to_integer(to_constant_expr(right), sh) && sh >= 0)
        emit_int_overflow_guard(
          not_exprt{binary_overflow_exprt{left, ID_overflow_shl, right}},
          get_location(expr));
    }
    return shl_exprt{left, right};
  }
  else if(op == "RShift")
  {
    auto emit_neg_shift_check = [&]()
    {
      emit_conditional_exception(
        binary_relation_exprt{right, ID_lt, from_integer(0, right.type())},
        "ValueError");
    };
    if(left.type().id() == ID_integer)
    {
      // Unbounded int (--python-unbounded-ints): x >> n == floor(x / 2**n)
      // (PLR 6.8) in the mathematical-integer domain. For a constant
      // non-negative shift, x minus its Euclidean remainder (Python's
      // x % 2**n) is a multiple of 2**n, so the division is exact for every
      // x, negative ones included. A symbolic/negative shift is a sound
      // nondet.
      emit_neg_shift_check();
      mp_integer n;
      if(
        right.is_constant() && !to_integer(to_constant_expr(right), n) &&
        n >= 0)
      {
        const exprt d = from_integer(power(2, n), integer_typet{});
        return div_exprt{minus_exprt{left, euclidean_mod_exprt{left, d}}, d};
      }
      return side_effect_expr_nondett{integer_typet{}, source_locationt{}};
    }
    emit_neg_shift_check();
    return ashr_exprt{left, right};
  }
  else if(op == "MatMult")
  {
    // PLR §6.7: matrix multiplication '@'. The Python semantics are
    // defined only in terms of the operands' __matmul__ methods; for
    // primitive types 'x @ y' is not defined. We do not model matrix
    // objects, so we route MatMult through Mult (scalar product),
    // which gives the correct result for scalar operands and a sound
    // over-approximation for anything else.
    if(left.type() == right.type() && left.type().id() != ID_struct)
      return mult_exprt{left, right};
    return side_effect_expr_nondett{left.type(), source_locationt{}};
  }
  else
  {
    log.warning() << "Unsupported binary operator: " << op << messaget::eom;
    return side_effect_expr_nondett{python_int_type(), source_locationt{}};
  }
}

// PLR §6.6: Unary arithmetic and bitwise operations
// "All unary arithmetic and bitwise operations have the same priority."
exprt python_convertert::convert_unary_op(const jsont &expr)
{
  exprt operand = convert_expression(json_member(expr, "operand"));
  std::string op = json_string(json_member(json_member(expr, "op"), "_type"));

  if(operand.is_nil())
    return nil_exprt{};

  // PLR §3.3.8: unary-operator dunder dispatch — if the
  // operand is a user-defined class instance with a
  // matching __<op>__ method, dispatch to it.
  {
    static const std::map<std::string, std::string> op_to_dunder = {
      {"USub", "__neg__"}, {"UAdd", "__pos__"}, {"Invert", "__invert__"}};
    auto du = op_to_dunder.find(op);
    if(du != op_to_dunder.end())
    {
      std::string tag;
      if(operand.type().id() == ID_struct)
        tag = id2string(to_struct_type(operand.type()).get_tag());
      else if(operand.type().id() == ID_struct_tag)
        tag = id2string(to_struct_tag_type(operand.type()).get_identifier());
      if(tag.substr(0, 13) == "python_class_")
      {
        std::string bare = tag.substr(13);
        for(const std::string &prefix :
            {std::string{"python::"} + tag + "::" + du->second,
             std::string{"python::"} + bare + "::" + du->second})
        {
          const symbolt *ds = symbol_table.lookup(irep_idt{prefix});
          if(ds != nullptr)
          {
            typet ret_type = operand.type();
            if(ds->type.id() == ID_code)
              ret_type = to_code_type(ds->type).return_type();
            return side_effect_expr_function_callt{
              ds->symbol_expr(),
              {address_of_exprt{operand}},
              ret_type,
              source_locationt{}};
          }
        }
      }
      // PLR §3.3.8: a unary operator on a concrete class whose MRO defines no
      // matching dunder (__neg__/__pos__/__invert__) raises TypeError ('bad
      // operand type for unary ...').
      if(concrete_class_lacks_dunder(operand.type(), du->second.c_str()))
      {
        emit_conditional_exception(true_exprt{}, "TypeError");
        return side_effect_expr_nondett{operand.type(), source_locationt{}};
      }
    }
  }

  // PLR §6.6: `not x` is truth-value negation. Convert the operand to
  // bool via the SAME path that `assert`/`if` conditions use
  // (safe_typecast -> bool), which tag-dispatches a tagged-union
  // operand correctly — do NOT unwrap to int first, which reads the
  // __int_val slot and wrongly makes a present CLASS/STR/LIST/DICT
  // instance (e.g. an Optional[instance] result such as re.match's
  // Match | None) falsy. Using safe_typecast (rather than the heavier
  // python_truthiness disjunction) keeps `not` consistent with, and
  // as cheap as, the positive truth test, avoiding a refinement
  // blow-up on regex Match results.
  if(op == "Not")
    return not_exprt{safe_typecast(operand, bool_typet{})};

  // PLR 6.6: -, + and ~ are defined for numbers (~ for integers): of a
  // str, a container or None they raise TypeError, as ~ of a float or a
  // complex does
  if(!is_python_value_type(operand.type()))
  {
    const typet &t = operand.type();
    const bool complex =
      t.id() == ID_struct && to_struct_type(t).get_tag() == "python_complex";
    const bool builtin_value =
      is_python_string_type(t) || is_python_list_type(t) ||
      is_python_tuple_type(t) || is_python_dict_type(t) ||
      is_python_set_type(t) || is_python_none(operand, symbol_table);
    if(builtin_value || (op == "Invert" && (t.id() == ID_floatbv || complex)))
    {
      emit_conditional_exception(true_exprt{}, "TypeError");
      return side_effect_expr_nondett{python_int_type(), get_location(expr)};
    }
  }
  else if(op == "USub" || op == "UAdd" || op == "Invert")
  {
    // (a tagged value of such a kind: TypeError by its tag)
    using T = python_type_tagt;
    exprt::operandst bad;
    for(T tag :
        {T::NONE,
         T::STR,
         T::LIST,
         T::TUPLE,
         T::DICT,
         T::SET,
         T::CLOSURE,
         T::MODULE,
         T::NOT_IMPLEMENTED})
      bad.push_back(python_value_is(operand, tag));
    if(op == "Invert")
    {
      bad.push_back(python_value_is(operand, T::FLOAT));
      bad.push_back(python_value_is(operand, T::COMPLEX));
    }
    operand = evaluate_once(operand);
    emit_conditional_exception(disjunction(bad), "TypeError");
  }

  // Unwrap tagged-union values
  // PLR 6.6: -x and +x of a tagged number follow its runtime type: 0 - x
  // and 0 + x by the tag-dispatched arithmetic (an int view for int and
  // bool, a float view; -True is the int -1). Unwrapping to int read the
  // int field of a float (`-x == -0.5` failed, its negation verified).
  if(is_python_value_type(operand.type()) && (op == "USub" || op == "UAdd"))
  {
    // A float operand keeps -0.0 and NaN: -x is not 0.0 - x for x == 0.0,
    // so the float view negates directly.
    exprt int_view = tagged_arithmetic(
      op == "USub" ? "Sub" : "Add",
      from_integer(0, python_int_type()),
      operand,
      expr);
    if(op == "UAdd")
      return int_view;
    return if_exprt{
      python_value_is(operand, python_type_tagt::FLOAT),
      make_python_value(
        python_type_tagt::FLOAT,
        unary_minus_exprt{python_value_float(operand)}),
      int_view};
  }
  // ~x needs an int (or bool) at run time: TypeError for a float or other
  // type (PLR 6.6), not the int field of a float.
  if(is_python_value_type(operand.type()) && op == "Invert")
    operand = tagged_int_value(operand);
  if(is_python_value_type(operand.type()))
    operand = unwrap_value(operand, python_int_type());

  if(op == "USub")
  {
    if(
      operand.type().id() == ID_struct &&
      to_struct_type(operand.type()).get_tag() == "python_complex")
    {
      return struct_exprt{
        {unary_minus_exprt{member_exprt{operand, "real", double_type()}},
         unary_minus_exprt{member_exprt{operand, "imag", double_type()}}},
        operand.type()};
    }
    return unary_minus_exprt{operand};
  }
  else if(op == "UAdd")
    return operand;
  else if(op == "Not")
    return not_exprt{python_truthiness(operand)};
  else if(op == "Invert")
  {
    // PLR §6.7: ~x requires an integral operand; a CONCRETE float raises
    // TypeError ("bad operand type for unary ~: 'float'"). Emit it via the
    // shared exception flag (same as the binary operand-type obligations) and
    // return nondet so the GOTO stays well-typed.
    if(operand.type().id() == ID_floatbv)
    {
      pending_checks.push_back(raise_if(true_exprt{}, "TypeError"));
      return side_effect_expr_nondett{python_int_type(), get_location(expr)};
    }
    // PLR §6.7: bitwise ~x. Promote bool to int, then bitnot.
    exprt cast_operand = operand.type().id() == ID_bool
                           ? safe_typecast(operand, python_int_type())
                           : operand;
    return bitnot_exprt{cast_operand};
  }
  else
  {
    log.warning() << "Unsupported unary operator: " << op << messaget::eom;
    return side_effect_expr_nondett{python_int_type(), source_locationt{}};
  }
}

// PLR §6.11: Boolean operations
// "x or y: if x is true, then x, else y"
// "x and y: if x is false, then x, else y"
exprt python_convertert::convert_bool_op(const jsont &expr)
{
  std::string op = json_string(json_member(json_member(expr, "op"), "_type"));
  const jsont &values = json_member(expr, "values");

  if(!values.is_array() || as_array(values).size() < 2)
  {
    log.error() << "BoolOp requires at least 2 operands" << messaget::eom;
    return nil_exprt{};
  }

  exprt result = convert_expression(*as_array(values).begin());

  // Path-sensitive list-length idiom: when the first operand of
  // a short-circuiting 'and' is `len(L) >= N` or `len(L) > N`
  // (or the reversed `N <= len(L)` / `N < len(L)` / `len(L) ==
  // const N`), every subsequent operand can assume that `L` has
  // at least the corresponding number of elements. Record those
  // lower bounds in list_min_lengths for the duration of the
  // remaining operand conversions, then restore on exit.
  std::vector<irep_idt> length_bounds_added;
  auto record_length_bound = [&](const irep_idt &id, const mp_integer &n)
  {
    auto it = list_min_lengths.find(id);
    if(it == list_min_lengths.end() || it->second < n)
    {
      list_min_lengths[id] = n;
      length_bounds_added.push_back(id);
    }
  };
  auto extract_len_lower_bound = [&](const jsont &node)
  {
    if(!is_node_type(node, "Compare"))
      return;
    const jsont &ops_n = json_member(node, "ops");
    const jsont &cmps_n = json_member(node, "comparators");
    if(!ops_n.is_array() || !cmps_n.is_array())
      return;
    if(as_array(ops_n).size() != 1 || as_array(cmps_n).size() != 1)
      return;
    std::string op_name =
      json_string(json_member(*as_array(ops_n).begin(), "_type"));
    const jsont &left = json_member(node, "left");
    const jsont &right = *as_array(cmps_n).begin();

    auto is_len_call = [&](const jsont &n) -> std::string
    {
      if(!is_node_type(n, "Call"))
        return std::string{};
      const jsont &fn = json_member(n, "func");
      if(!is_node_type(fn, "Name"))
        return std::string{};
      if(json_string(json_member(fn, "id")) != "len")
        return std::string{};
      const jsont &args = json_member(n, "args");
      if(!args.is_array() || as_array(args).size() != 1)
        return std::string{};
      const jsont &a0 = *as_array(args).begin();
      if(!is_node_type(a0, "Name"))
        return std::string{};
      return json_string(json_member(a0, "id"));
    };
    auto extract_const_int = [&](const jsont &n) -> std::optional<mp_integer>
    {
      if(!is_node_type(n, "Constant"))
        return std::nullopt;
      const jsont &v = json_member(n, "value");
      if(!v.is_number())
        return std::nullopt;
      return mp_integer{std::stoll(v.value)};
    };

    // Forms:
    //   len(L) >= N  ⇒ len(L) ≥ N
    //   len(L) >  N  ⇒ len(L) ≥ N+1
    //   len(L) == N  ⇒ len(L) ≥ N
    //   N <= len(L)  ⇒ len(L) ≥ N
    //   N <  len(L)  ⇒ len(L) ≥ N+1
    std::string ln = is_len_call(left);
    if(!ln.empty())
    {
      auto cv = extract_const_int(right);
      if(!cv)
        return;
      mp_integer bound = *cv;
      if(op_name == "Gt")
        bound += 1;
      else if(op_name != "GtE" && op_name != "Eq")
        return;
      record_length_bound(irep_idt{qualify_name(ln)}, bound);
      return;
    }
    std::string rn = is_len_call(right);
    if(!rn.empty())
    {
      auto cv = extract_const_int(left);
      if(!cv)
        return;
      mp_integer bound = *cv;
      if(op_name == "Lt")
        bound += 1;
      else if(op_name != "LtE" && op_name != "Eq")
        return;
      record_length_bound(irep_idt{qualify_name(rn)}, bound);
    }
  };
  if(op == "And")
    extract_len_lower_bound(*as_array(values).begin());

  auto it = std::next(as_array(values).begin());
  // An operand is used more than once below (its truthiness selects it as
  // the result), so one with side effects (a nondet, say) is evaluated once
  // into a temporary first.
  auto evaluate_once = [&](exprt e) -> exprt
  {
    if(!has_subexpr(e, ID_side_effect))
      return e;
    static unsigned boolop_ctr = 0;
    const std::string nm = "__boolop_" + std::to_string(boolop_ctr++);
    const irep_idt id{qualify_name(nm)};
    if(symbol_table.lookup(id) == nullptr)
    {
      symbolt sy{id, e.type(), "python"};
      sy.base_name = nm;
      sy.is_lvalue = true;
      sy.is_state_var = true;
      symbol_table.add(sy);
    }
    const symbol_exprt v = symbol_table.lookup_ref(id).symbol_expr();
    pending_checks.push_back(code_frontend_assignt{v, std::move(e)});
    return v;
  };
  result = evaluate_once(std::move(result));
  for(; it != as_array(values).end(); ++it)
  {
    // PLR §6.11: 'and' / 'or' short-circuit. The right
    // operand is evaluated *only* when the left operand
    // doesn't decide the result. Side-effecting checks
    // emitted while converting the right operand (e.g.
    // KeyError on dict subscript, IndexError on list
    // subscript) must therefore be guarded by the same
    // condition that selects the right operand at runtime.
    //
    // Capture pending_checks before/after the right-operand
    // conversion, then wrap the difference in an
    // if-then-else guarded by:
    //   for 'and': condition = python_truthiness(result)
    //   for 'or' : condition = NOT(python_truthiness(result))
    std::size_t checks_before = pending_checks.size();
    exprt next = convert_expression(*it);
    if(op == "And" || op == "Or")
    {
      exprt left_truthy = python_truthiness(result);
      guard_pending_checks(
        checks_before,
        op == "And" ? left_truthy : exprt{not_exprt{left_truthy}});
    }
    // PLR 6.16: the left operand's value is the one before the right is
    // evaluated
    keep_earlier_operands({&result}, checks_before);
    // Each successive AND-operand can also enrich the bounds
    // for the operands that follow. (e.g. `len(L) >= 3 and
    // len(M) >= 2 and L[2] == M[1]`.)
    if(op == "And" && std::next(it) != as_array(values).end())
      extract_len_lower_bound(*it);
    if(result.is_nil() || next.is_nil())
    {
      for(const auto &id : length_bounds_added)
        list_min_lengths.erase(id);
      return nil_exprt{};
    }

    // PLR §6.11: "x or y" returns x if x is truthy, else y
    // "x and y" returns x if x is falsy, else y
    // The result IS one of the operands (not coerced to bool).
    // When the operand types differ, wrap both into python_value
    // so the resulting expression has a uniform type. Downstream
    // comparisons / arithmetic unwrap via unwrap_value.
    if(op == "And")
    {
      exprt cond = python_truthiness(result);
      // If result is falsy, return result; else return next.
      if(result.type() == next.type())
        result = if_exprt{cond, next, result};
      else
      {
        result = if_exprt{cond, wrap_value(next), wrap_value(result)};
      }
    }
    else if(op == "Or")
    {
      exprt cond = python_truthiness(result);
      // If result is truthy, return result; else return next.
      if(result.type() == next.type())
        result = if_exprt{cond, result, next};
      else
      {
        result = if_exprt{cond, wrap_value(result), wrap_value(next)};
      }
    }
    else
    {
      log.warning() << "Unsupported bool operator: " << op << messaget::eom;
      for(const auto &id : length_bounds_added)
        list_min_lengths.erase(id);
      return side_effect_expr_nondett{bool_typet{}, source_locationt{}};
    }
    if(std::next(it) != as_array(values).end())
      result = evaluate_once(std::move(result));
  }

  for(const auto &id : length_bounds_added)
    list_min_lengths.erase(id);
  return result;
}
