/*******************************************************************\

Module: Python front end: the math module

Author: Kiro <kiro-agent@users.noreply.github.com>

\*******************************************************************/

/// \file
/// Python front end: the functions of the math module (CPython 3.12,
/// Modules/mathmodule.c), lowered in one place for both call forms,
/// `math.f(x)` and `f(x)` after `from math import f`: their values for
/// constant arguments, their errors, and the facts known of their
/// results for symbolic arguments.

#include <util/arith_tools.h>
#include <util/bitvector_expr.h>
#include <util/byte_operators.h>
#include <util/c_types.h>
#include <util/expr_util.h>
#include <util/floatbv_expr.h>
#include <util/ieee_float.h>
#include <util/simplify_expr.h>
#include <util/std_code.h>
#include <util/std_expr.h>

#include "python_converter.h"
#include "python_converter_helpers.h"

#include <cmath>
#include <limits>
#include <map>
#include <set>

const std::set<std::string> &python_convertert::math_module_names()
{
  // dir(math) of CPython 3.12
  static const std::set<std::string> names{
    "acos",  "acosh",   "asin",     "asinh",     "atan",      "atan2",
    "atanh", "cbrt",    "ceil",     "comb",      "copysign",  "cos",
    "cosh",  "degrees", "dist",     "e",         "erf",       "erfc",
    "exp",   "exp2",    "expm1",    "fabs",      "factorial", "floor",
    "fmod",  "frexp",   "fsum",     "gamma",     "gcd",       "hypot",
    "inf",   "isclose", "isfinite", "isinf",     "isnan",     "isqrt",
    "lcm",   "ldexp",   "lgamma",   "log",       "log10",     "log1p",
    "log2",  "modf",    "nan",      "nextafter", "perm",      "pi",
    "pow",   "prod",    "radians",  "remainder", "sin",       "sinh",
    "sqrt",  "sumprod", "tan",      "tanh",      "tau",       "trunc",
    "ulp"};
  return names;
}

/// The C function behind the math_1 function \p fn of CPython (the
/// functions whose value CPython takes from the platform libm), and
/// whether an infinite result of a finite argument is an overflow
/// (FUNC1's can_overflow) rather than a domain error.
struct math_1_functiont
{
  double (*f)(double);
  bool can_overflow;
};

static const math_1_functiont *math_1_function(const std::string &fn)
{
  static const std::map<std::string, math_1_functiont> table{
    {"acos", {[](double x) { return std::acos(x); }, false}},
    {"acosh", {[](double x) { return std::acosh(x); }, false}},
    {"asin", {[](double x) { return std::asin(x); }, false}},
    {"asinh", {[](double x) { return std::asinh(x); }, false}},
    {"atan", {[](double x) { return std::atan(x); }, false}},
    {"atanh", {[](double x) { return std::atanh(x); }, false}},
    {"cbrt", {[](double x) { return std::cbrt(x); }, false}},
    {"cos", {[](double x) { return std::cos(x); }, false}},
    {"cosh", {[](double x) { return std::cosh(x); }, true}},
    {"erf", {[](double x) { return std::erf(x); }, false}},
    {"erfc", {[](double x) { return std::erfc(x); }, false}},
    {"exp", {[](double x) { return std::exp(x); }, true}},
    {"exp2", {[](double x) { return std::exp2(x); }, true}},
    {"expm1", {[](double x) { return std::expm1(x); }, true}},
    {"log", {[](double x) { return std::log(x); }, false}},
    {"log10", {[](double x) { return std::log10(x); }, false}},
    {"log1p", {[](double x) { return std::log1p(x); }, false}},
    {"log2", {[](double x) { return std::log2(x); }, false}},
    {"sin", {[](double x) { return std::sin(x); }, false}},
    {"sinh", {[](double x) { return std::sinh(x); }, true}},
    {"sqrt", {[](double x) { return std::sqrt(x); }, false}},
    {"tan", {[](double x) { return std::tan(x); }, false}},
    {"tanh", {[](double x) { return std::tanh(x); }, false}}};
  const auto it = table.find(fn);
  return it == table.end() ? nullptr : &it->second;
}

/// The domain of the math function \p fn (the arguments without a
/// domain error, apart from nan), as a domain kind of
/// emit_math_intrinsic_nondet.
static std::string math_domain_kind(const std::string &fn)
{
  if(fn == "sqrt")
    return "nonneg";
  if(fn == "log" || fn == "log2" || fn == "log10")
    return "positive";
  if(fn == "log1p")
    return "gt_neg_one";
  if(fn == "asin" || fn == "acos")
    return "abs_le_1";
  if(fn == "atanh")
    return "abs_lt_1";
  if(fn == "acosh")
    return "ge_1";
  return {};
}

namespace
{
/// The parts of a finite double for rounding it to an integer, from its
/// bits: the magnitude of its integer part (a mathematical integer),
/// whether it has a fraction, the bit of value 1/2 below its integer part
/// and whether any lower bit is set, the lowest bit of its integer part,
/// and its sign.
struct double_partst
{
  exprt magnitude, has_fraction, half, sticky, odd, negative;
  /// the magnitude of the integer part modulo 2^64 (the 64-bit int model)
  exprt magnitude64;
};

double_partst double_parts(const exprt &f)
{
  if(f.is_constant())
  {
    // a constant: the parts computed here
    ieee_floatt v{
      ieee_float_spect::double_precision(),
      ieee_floatt::rounding_modet::ROUND_TO_EVEN};
    v.from_expr(to_constant_expr(f));
    const double d = v.to_double();
    if(std::isfinite(d))
    {
      const double t = std::trunc(d);
      const double fr = std::fabs(d - t);
      ieee_floatt tv = v;
      tv.from_double(std::fabs(t));
      auto b = [](bool x)
      { return x ? exprt{true_exprt{}} : exprt{false_exprt{}}; };
      double_partst p;
      p.magnitude = from_integer(tv.to_integer(), integer_typet{});
      p.magnitude64 =
        from_integer(tv.to_integer() % power(2, 64), unsignedbv_typet{64});
      p.has_fraction = b(fr != 0);
      p.half = b(fr >= 0.5);
      p.sticky = b(fr != 0 && fr != 0.5);
      p.odd = b(std::fmod(std::fabs(t), 2.0) == 1.0);
      p.negative = b(std::signbit(d));
      return p;
    }
  }
  const unsignedbv_typet u64{64};
  const exprt bits =
    make_byte_extract(f, from_integer(0, signedbv_typet{64}), u64);
  const exprt e64 =
    typecast_exprt{extractbits_exprt{bits, 52, unsignedbv_typet{11}}, u64};
  const exprt fraction =
    typecast_exprt{extractbits_exprt{bits, 0, unsignedbv_typet{52}}, u64};
  // the significand, with the hidden bit unless subnormal (or zero)
  const exprt subnormal = equal_exprt{e64, from_integer(0, u64)};
  const exprt significand = if_exprt{
    subnormal,
    fraction,
    bitor_exprt{fraction, from_integer(power(2, 52), u64)}};
  // |f| = significand * 2 ** (e - 1075), e at least 1 (a subnormal is
  // significand * 2 ** -1074)
  const exprt e = if_exprt{subnormal, from_integer(1, u64), e64};
  const exprt below = binary_relation_exprt{e, ID_lt, from_integer(1075, u64)};
  // below: k = 1075 - e bits of the significand are a fraction (a shift of
  // 64 or more gives 0)
  const exprt k = minus_exprt{from_integer(1075, u64), e};
  const exprt one = from_integer(1, u64);
  const exprt zero = from_integer(0, u64);
  const exprt int_bits = lshr_exprt{significand, k};
  const exprt low_mask = minus_exprt{shl_exprt{one, k}, one};
  const exprt frac_bits = bitand_exprt{significand, low_mask};
  const exprt km1 = minus_exprt{k, one};
  const exprt half_bit = bitand_exprt{lshr_exprt{significand, km1}, one};
  const exprt sticky_bits =
    bitand_exprt{significand, minus_exprt{shl_exprt{one, km1}, one}};
  // at or above: the value is significand * 2 ** t, t = e - 1075 < 1024
  const exprt t = minus_exprt{e, from_integer(1075, u64)};
  exprt big = typecast_exprt{significand, integer_typet{}};
  for(std::size_t j = 0; j < 10; ++j)
    big = if_exprt{
      extractbit_exprt{t, j},
      mult_exprt{big, from_integer(power(2, power(2, j)), integer_typet{})},
      big};
  double_partst p;
  p.magnitude = if_exprt{below, typecast_exprt{int_bits, integer_typet{}}, big};
  p.magnitude64 = if_exprt{below, int_bits, shl_exprt{significand, t}};
  p.has_fraction = and_exprt{below, not_exprt{equal_exprt{frac_bits, zero}}};
  p.half = and_exprt{below, equal_exprt{half_bit, one}};
  p.sticky = and_exprt{below, not_exprt{equal_exprt{sticky_bits, zero}}};
  p.odd = and_exprt{below, equal_exprt{bitand_exprt{int_bits, one}, one}};
  p.negative = extractbit_exprt{bits, 63};
  return p;
}
} // namespace

exprt python_convertert::double_rounded_to_integer(
  const exprt &f,
  ieee_floatt::rounding_modet mode) const
{
  const double_partst p = double_parts(simplify_expr(
    typecast_exprt::conditional_cast(f, double_type()),
    namespacet{symbol_table}));
  const integer_typet z;
  const exprt one = from_integer(1, z), zero = from_integer(0, z);
  // the magnitude rounded: up (away from zero) or not
  exprt away;
  if(mode == ieee_floatt::rounding_modet::ROUND_TO_ZERO)
    away = false_exprt{};
  else if(mode == ieee_floatt::rounding_modet::ROUND_TO_MINUS_INF)
    away = and_exprt{p.has_fraction, p.negative};
  else if(mode == ieee_floatt::rounding_modet::ROUND_TO_PLUS_INF)
    away = and_exprt{p.has_fraction, not_exprt{p.negative}};
  else
    away = and_exprt{p.half, or_exprt{p.sticky, p.odd}};
  const exprt mag = plus_exprt{p.magnitude, if_exprt{away, one, zero}};
  return if_exprt{p.negative, unary_minus_exprt{mag}, mag};
}

exprt python_convertert::integer_float_relation(
  const exprt &i_in,
  const irep_idt &rel,
  const exprt &f) const
{
  const namespacet ns{symbol_table};
  const exprt fd =
    simplify_expr(typecast_exprt::conditional_cast(f, double_type()), ns);
  const exprt i = simplify_expr(i_in, ns);
  mp_integer iv;
  if(i.is_constant() && !to_integer(to_constant_expr(i), iv))
  {
    // a constant int: its roundings down and up to doubles; it is a double
    // when they agree, a double above it is at least the upper one
    auto rounded = [&](ieee_floatt::rounding_modet m)
    {
      ieee_floatt v{ieee_float_spect::double_precision(), m};
      v.from_integer(iv);
      return v;
    };
    const ieee_floatt down = rounded(ieee_floatt::ROUND_TO_MINUS_INF);
    const ieee_floatt up = rounded(ieee_floatt::ROUND_TO_PLUS_INF);
    const bool exact = down == up;
    const exprt d = down.to_expr(), u = up.to_expr();
    const exprt eq =
      exact ? exprt{ieee_float_equal_exprt{fd, u}} : exprt{false_exprt{}};
    const exprt lt = or_exprt{
      binary_relation_exprt{fd, ID_gt, u},
      exact ? exprt{false_exprt{}} : exprt{ieee_float_equal_exprt{fd, u}}};
    const exprt gt = or_exprt{
      binary_relation_exprt{fd, ID_lt, d},
      exact ? exprt{false_exprt{}} : exprt{ieee_float_equal_exprt{fd, d}}};
    if(rel == ID_equal)
      return eq;
    if(rel == ID_lt)
      return lt;
    if(rel == ID_gt)
      return gt;
    if(rel == ID_le)
      return or_exprt{lt, eq};
    PRECONDITION(rel == ID_ge);
    return or_exprt{gt, eq};
  }
  const double_partst p = double_parts(fd);
  const integer_typet z;
  const exprt n =
    if_exprt{p.negative, unary_minus_exprt{p.magnitude}, p.magnitude};
  const exprt fzero = from_integer(0, double_type());
  const exprt finite =
    and_exprt{not_exprt{isnan_exprt{fd}}, not_exprt{isinf_exprt{fd}}};
  const exprt pos_inf =
    and_exprt{isinf_exprt{fd}, binary_relation_exprt{fd, ID_gt, fzero}};
  const exprt neg_inf =
    and_exprt{isinf_exprt{fd}, binary_relation_exprt{fd, ID_lt, fzero}};
  const exprt ic = typecast_exprt::conditional_cast(i, z);
  // f = n + a fraction of f's sign
  const exprt same = equal_exprt{ic, n};
  const exprt eq = and_exprt{finite, same, not_exprt{p.has_fraction}};
  const exprt lt = or_exprt{
    pos_inf,
    and_exprt{
      finite,
      or_exprt{
        binary_relation_exprt{ic, ID_lt, n},
        and_exprt{same, p.has_fraction, not_exprt{p.negative}}}}};
  const exprt gt = or_exprt{
    neg_inf,
    and_exprt{
      finite,
      or_exprt{
        binary_relation_exprt{ic, ID_gt, n},
        and_exprt{same, p.has_fraction, p.negative}}}};
  if(rel == ID_equal)
    return eq;
  if(rel == ID_lt)
    return lt;
  if(rel == ID_gt)
    return gt;
  if(rel == ID_le)
    return or_exprt{lt, eq};
  PRECONDITION(rel == ID_ge);
  return or_exprt{gt, eq};
}

exprt python_convertert::fmod_value(
  const exprt &x_in,
  const exprt &y_in,
  const source_locationt &loc)
{
  const exprt x =
    evaluate_once(typecast_exprt::conditional_cast(x_in, double_type()));
  const exprt y =
    evaluate_once(typecast_exprt::conditional_cast(y_in, double_type()));
  const auto cx = try_eval_double(x), cy = try_eval_double(y);
  if(cx.has_value() && cy.has_value())
    return double_to_floatbv(std::fmod(*cx, *cy));
  const exprt zero = double_to_floatbv(0.0);
  auto fabs_of = [](const exprt &a)
  { return if_exprt{sign_exprt{a}, unary_minus_exprt{a}, a}; };
  auto finite = [](const exprt &a)
  { return and_exprt{not_exprt{isnan_exprt{a}}, not_exprt{isinf_exprt{a}}}; };
  auto rel = [](const exprt &a, const irep_idt &op, const exprt &b)
  { return binary_relation_exprt{a, op, b}; };
  static unsigned ctr = 0;
  const std::string nm = "__fmod_" + std::to_string(ctr++);
  const irep_idt id{qualify_name(nm)};
  symbolt ts{id, double_type(), "python"};
  ts.base_name = nm;
  ts.is_lvalue = true;
  ts.is_state_var = true;
  ts.is_static_lifetime = current_function.empty();
  symbol_table.add(ts);
  const symbol_exprt r = symbol_table.lookup_ref(id).symbol_expr();
  pending_checks.push_back(
    code_frontend_assignt{r, side_effect_expr_nondett{double_type(), loc}});
  auto assume_when = [&](const exprt &cond, const exprt &fact)
  { pending_checks.push_back(code_assumet{or_exprt{not_exprt{cond}, fact}}); };
  // nan for a nan argument, an infinite x or a zero y; x for a finite x
  // and an infinite y
  assume_when(
    or_exprt{
      isnan_exprt{x},
      isnan_exprt{y},
      isinf_exprt{x},
      ieee_float_equal_exprt{y, zero}},
    isnan_exprt{r});
  assume_when(and_exprt{finite(x), isinf_exprt{y}}, equal_exprt{r, x});
  const exprt regular =
    and_exprt{finite(x), finite(y), not_exprt{ieee_float_equal_exprt{y, zero}}};
  // x - n * y for the integer n = trunc(x / y): the sign of x, less than y
  assume_when(
    regular,
    and_exprt{
      rel(fabs_of(r), ID_lt, fabs_of(y)),
      equal_exprt{sign_exprt{r}, sign_exprt{x}}});
  assume_when(
    and_exprt{regular, rel(fabs_of(x), ID_lt, fabs_of(y))}, equal_exprt{r, x});
  // the value where x - t * y, t = trunc(x / y), is computed exactly (its
  // products and difference rounded down and up agree) and has those
  // properties (t can be one too large, never too small)
  auto op = [](
              const exprt &a,
              const irep_idt &id_op,
              const exprt &b,
              ieee_floatt::rounding_modet m)
  {
    return ieee_float_op_exprt{
      a, id_op, b, from_integer(static_cast<int>(m), unsigned_int_type())};
  };
  // (rounded to nearest; adjust_float_expressions does not reach into
  // a floatbv_typecast)
  const exprt q = op(x, ID_floatbv_div, y, ieee_floatt::ROUND_TO_EVEN);
  const exprt rtz =
    from_integer(ieee_floatt::ROUND_TO_ZERO, unsigned_int_type());
  const exprt t = floatbv_typecast_exprt{
    floatbv_typecast_exprt{q, rtz, signedbv_typet{64}}, rtz, double_type()};
  const auto dn = ieee_floatt::rounding_modet::ROUND_TO_MINUS_INF;
  const auto up = ieee_floatt::rounding_modet::ROUND_TO_PLUS_INF;
  const exprt p_dn = op(t, ID_floatbv_mult, y, dn);
  const exprt p_up = op(t, ID_floatbv_mult, y, up);
  const exprt c_dn = op(x, ID_floatbv_minus, p_dn, dn);
  const exprt c_up = op(x, ID_floatbv_minus, p_dn, up);
  const exprt c = if_exprt{
    ieee_float_equal_exprt{c_dn, zero},
    if_exprt{sign_exprt{x}, unary_minus_exprt{zero}, zero},
    c_dn};
  assume_when(
    conjunction(
      {regular,
       rel(fabs_of(q), ID_lt, double_to_floatbv(4503599627370496.0)),
       equal_exprt{p_dn, p_up},
       equal_exprt{c_dn, c_up},
       rel(fabs_of(c), ID_lt, fabs_of(y)),
       or_exprt{
         ieee_float_equal_exprt{c, zero},
         equal_exprt{sign_exprt{c}, sign_exprt{x}}}}),
    equal_exprt{r, c});
  return std::move(r);
}

std::pair<exprt, exprt> python_convertert::python_float_divmod(
  const exprt &x_in,
  const exprt &y_in,
  const source_locationt &loc)
{
  const exprt vx =
    evaluate_once(typecast_exprt::conditional_cast(x_in, double_type()));
  const exprt wx =
    evaluate_once(typecast_exprt::conditional_cast(y_in, double_type()));
  const auto cx = try_eval_double(vx), cy = try_eval_double(wx);
  if(cx.has_value() && cy.has_value() && *cy != 0)
  {
    // _float_div_mod
    const double a = *cx, b = *cy;
    double mod = std::fmod(a, b);
    double div = (a - mod) / b;
    if(mod != 0 || std::isnan(mod))
    {
      if((b < 0) != (mod < 0))
      {
        mod += b;
        div -= 1.0;
      }
    }
    else
      mod = std::copysign(0.0, b);
    double floordiv;
    if(div != 0 || std::isnan(div))
    {
      floordiv = std::floor(div);
      if(div - floordiv > 0.5)
        floordiv += 1.0;
    }
    else
      floordiv = std::copysign(0.0, a / b);
    return {double_to_floatbv(floordiv), double_to_floatbv(mod)};
  }
  const exprt zero = double_to_floatbv(0.0), one = double_to_floatbv(1.0);
  auto lt0 = [&](const exprt &a)
  { return binary_relation_exprt{a, ID_lt, zero}; };
  auto copysign_zero = [&](const exprt &s)
  { return if_exprt{sign_exprt{s}, unary_minus_exprt{zero}, zero}; };
  // (the operations rounded to nearest explicitly: the quotient is used
  // inside a floatbv_typecast, where adjust_float_expressions does not
  // reach)
  auto rne = [](const exprt &a, const irep_idt &id_op, const exprt &b)
  {
    return ieee_float_op_exprt{
      a,
      id_op,
      b,
      from_integer(
        static_cast<int>(ieee_floatt::ROUND_TO_EVEN), unsigned_int_type())};
  };
  const exprt m0 = evaluate_once(fmod_value(vx, wx, loc));
  const exprt d0 = rne(rne(vx, ID_floatbv_minus, m0), ID_floatbv_div, wx);
  const exprt m_nonzero = not_exprt{ieee_float_equal_exprt{m0, zero}};
  const exprt adjust = and_exprt{m_nonzero, notequal_exprt{lt0(wx), lt0(m0)}};
  const exprt mod = evaluate_once(if_exprt{
    m_nonzero, if_exprt{adjust, plus_exprt{m0, wx}, m0}, copysign_zero(wx)});
  const exprt div = if_exprt{adjust, rne(d0, ID_floatbv_minus, one), d0};
  // floor(div): an integral double for a magnitude of 2^52 or more
  const exprt rtz =
    from_integer(ieee_floatt::ROUND_TO_ZERO, unsigned_int_type());
  const exprt t = floatbv_typecast_exprt{
    floatbv_typecast_exprt{div, rtz, signedbv_typet{64}}, rtz, double_type()};
  const exprt big = or_exprt{
    not_exprt{
      and_exprt{not_exprt{isnan_exprt{div}}, not_exprt{isinf_exprt{div}}}},
    binary_relation_exprt{
      if_exprt{sign_exprt{div}, unary_minus_exprt{div}, div},
      ID_ge,
      double_to_floatbv(4503599627370496.0)}};
  const exprt fl = evaluate_once(if_exprt{
    big,
    div,
    if_exprt{binary_relation_exprt{t, ID_gt, div}, minus_exprt{t, one}, t}});
  const exprt snapped = if_exprt{
    binary_relation_exprt{minus_exprt{div, fl}, ID_gt, double_to_floatbv(0.5)},
    plus_exprt{fl, one},
    fl};
  const exprt floordiv = if_exprt{
    ieee_float_equal_exprt{div, zero},
    copysign_zero(div_exprt{vx, wx}),
    snapped};
  return {floordiv, mod};
}

exprt python_convertert::math_fsum_of(
  const std::vector<double> &v,
  const source_locationt &loc)
{
  // math_fsum: exact partials (two-sum), special values summed aside
  std::vector<double> p;
  double special_sum = 0.0, inf_sum = 0.0;
  for(double x : v)
  {
    const double xsave = x;
    std::size_t i = 0;
    for(double y : p)
    {
      if(std::fabs(x) < std::fabs(y))
        std::swap(x, y);
      const double hi = x + y;
      const double lo = y - (hi - x);
      if(lo != 0.0)
        p[i++] = lo;
      x = hi;
    }
    p.resize(i);
    if(x != 0.0)
    {
      if(!std::isfinite(x))
      {
        if(std::isfinite(xsave))
        {
          emit_conditional_exception(true_exprt{}, "OverflowError");
          return side_effect_expr_nondett{double_type(), loc};
        }
        if(std::isinf(xsave))
          inf_sum += xsave;
        special_sum += xsave;
        p.clear();
      }
      else
        p.push_back(x);
    }
  }
  if(special_sum != 0.0)
  {
    if(std::isnan(inf_sum))
    {
      emit_conditional_exception(true_exprt{}, "ValueError");
      return side_effect_expr_nondett{double_type(), loc};
    }
    return double_to_floatbv(special_sum);
  }
  double hi = 0.0, lo = 0.0;
  std::size_t n = p.size();
  if(n > 0)
  {
    hi = p[--n];
    // sum the partials from the top, stopping at an inexact step
    while(n > 0)
    {
      const double x = hi, y = p[--n];
      hi = x + y;
      const double yr = hi - x;
      lo = y - yr;
      if(lo != 0.0)
        break;
    }
    // half-even rounding across the remaining partials
    if(n > 0 && ((lo < 0.0 && p[n - 1] < 0.0) || (lo > 0.0 && p[n - 1] > 0.0)))
    {
      const double y = lo * 2.0;
      const double x = hi + y;
      const double yr = x - hi;
      if(y == yr)
        hi = x;
    }
  }
  return double_to_floatbv(hi);
}

exprt python_convertert::math_norm_of(
  const std::vector<double> &v,
  const source_locationt &loc)
{
  // vector_norm: an infinity wins over a nan
  bool any_nan = false;
  for(double x : v)
  {
    if(std::isinf(x))
      return double_to_floatbv(std::numeric_limits<double>::infinity());
    any_nan |= std::isnan(x);
  }
  if(any_nan)
    return double_to_floatbv(std::numeric_limits<double>::quiet_NaN());
  // the exact sum of squares, sum m_i^2 * 2^(2 e_i), over 2^(2 e_min)
  std::vector<std::pair<mp_integer, long>> parts;
  long emin = 0;
  bool first = true;
  for(double x : v)
  {
    if(x == 0)
      continue;
    int e;
    const double m = std::frexp(std::fabs(x), &e);
    const long long mi = static_cast<long long>(std::ldexp(m, 53));
    parts.emplace_back(mp_integer{mi}, static_cast<long>(e) - 53);
    if(first || e - 53 < emin)
      emin = e - 53;
    first = false;
  }
  if(parts.empty())
    return double_to_floatbv(0.0);
  mp_integer s = 0;
  for(const auto &pe : parts)
    s += pe.first * pe.first * power(2, 2 * (pe.second - emin));
  // c^2 compared with s * 2^(2 emin)
  auto cmp = [&](double c) -> int
  {
    int e;
    const double m = std::frexp(c, &e);
    const mp_integer mc{static_cast<long long>(std::ldexp(m, 53))};
    const long ec = static_cast<long>(e) - 53;
    mp_integer lhs = mc * mc, rhs = s;
    if(ec >= emin)
      lhs *= power(2, 2 * (ec - emin));
    else
      rhs *= power(2, 2 * (emin - ec));
    return lhs < rhs ? -1 : lhs == rhs ? 0 : 1;
  };
  const double inf = std::numeric_limits<double>::infinity();
  double c = 0;
  for(double x : v)
    c = std::hypot(c, x);
  if(std::isinf(c))
    c = std::numeric_limits<double>::max();
  while(c > 0 && cmp(c) > 0)
    c = std::nextafter(c, 0.0);
  while(std::isfinite(std::nextafter(c, inf)) &&
        cmp(std::nextafter(c, inf)) <= 0)
    c = std::nextafter(c, inf);
  const double lo = c;
  const double hi = cmp(lo) == 0 ? lo : std::nextafter(lo, inf);
  if(lo == hi)
    return double_to_floatbv(lo);
  // one of the two
  static unsigned ctr = 0;
  const std::string nm = "__norm_" + std::to_string(ctr++);
  const irep_idt id{qualify_name(nm)};
  symbolt ts{id, double_type(), "python"};
  ts.base_name = nm;
  ts.is_lvalue = true;
  ts.is_state_var = true;
  ts.is_static_lifetime = current_function.empty();
  symbol_table.add(ts);
  const symbol_exprt r = symbol_table.lookup_ref(id).symbol_expr();
  pending_checks.push_back(
    code_frontend_assignt{r, side_effect_expr_nondett{double_type(), loc}});
  pending_checks.push_back(code_assumet{or_exprt{
    ieee_float_equal_exprt{r, double_to_floatbv(lo)},
    ieee_float_equal_exprt{r, double_to_floatbv(hi)}}});
  return std::move(r);
}

python_convertert::float_sum_statet
python_convertert::float_sum_state(const source_locationt &loc)
{
  static unsigned ctr = 0;
  const std::string n = std::to_string(ctr++);
  auto fresh = [&](const std::string &base, const typet &t)
  {
    const std::string nm = base + n;
    const irep_idt id{qualify_name(nm)};
    symbolt ts{id, t, "python"};
    ts.base_name = nm;
    ts.is_lvalue = true;
    ts.is_state_var = true;
    ts.is_static_lifetime = current_function.empty();
    ts.location = loc;
    symbol_table.add(ts);
    return symbol_table.lookup_ref(id).symbol_expr();
  };
  float_sum_statet s{
    fresh("__fsum_active_", bool_typet{}),
    fresh("__fsum_hi_", double_type()),
    fresh("__fsum_lo_", double_type())};
  pending_checks.push_back(
    code_frontend_assignt{s.lo, from_integer(0, double_type())});
  return s;
}

codet python_convertert::float_sum_add(
  const float_sum_statet &s,
  const exprt &x_in)
{
  const exprt x = typecast_exprt::conditional_cast(x_in, double_type());
  auto fabs_of = [](const exprt &a)
  { return if_exprt{sign_exprt{a}, unary_minus_exprt{a}, a}; };
  const exprt t = plus_exprt{s.hi, x};
  // lo += |hi| >= |x| ? (hi - t) + x : (x - t) + hi; hi = t
  code_blockt b;
  b.add(code_frontend_assignt{
    s.lo,
    plus_exprt{
      s.lo,
      if_exprt{
        binary_relation_exprt{fabs_of(s.hi), ID_ge, fabs_of(x)},
        plus_exprt{minus_exprt{s.hi, t}, x},
        plus_exprt{minus_exprt{x, t}, s.hi}}}});
  b.add(code_frontend_assignt{s.hi, t});
  return std::move(b);
}

exprt python_convertert::float_sum_result(const float_sum_statet &s)
{
  const exprt lo_used = and_exprt{
    not_exprt{ieee_float_equal_exprt{s.lo, from_integer(0, double_type())}},
    not_exprt{isnan_exprt{s.lo}},
    not_exprt{isinf_exprt{s.lo}}};
  return if_exprt{lo_used, plus_exprt{s.hi, s.lo}, s.hi};
}

std::optional<exprt> python_convertert::lower_float_method(
  const std::string &method,
  const exprt &x_in,
  const source_locationt &loc)
{
  const exprt x =
    evaluate_once(typecast_exprt::conditional_cast(x_in, double_type()));
  const auto cx = try_eval_double(x);
  if(method == "conjugate")
    return x;
  if(method == "__floor__" || method == "__ceil__" || method == "__trunc__")
    return lower_math_function(
      method == "__floor__"  ? "floor"
      : method == "__ceil__" ? "ceil"
                             : "trunc",
      {x},
      loc);
  if(method == "is_integer")
  {
    if(cx.has_value())
      return exprt{
        std::isfinite(*cx) && std::floor(*cx) == *cx ? exprt{true_exprt{}}
                                                     : exprt{false_exprt{}}};
    const double_partst p = double_parts(x);
    return and_exprt{
      not_exprt{isnan_exprt{x}},
      not_exprt{isinf_exprt{x}},
      not_exprt{p.has_fraction}};
  }
  if(method == "hex")
  {
    if(!cx.has_value())
      return bounded_nondet_string(loc);
    // float_hex: 13 hex digits after the point, the exponent in decimal
    const double v = *cx;
    std::string s;
    if(std::isnan(v))
      s = "nan";
    else if(std::isinf(v))
      s = v > 0 ? "inf" : "-inf";
    else if(v == 0)
      s = std::signbit(v) ? "-0x0.0p+0" : "0x0.0p+0";
    else
    {
      int e;
      double m = std::frexp(std::fabs(v), &e);
      const int shift = 1 - std::max(-1021 - e, 0);
      m = std::ldexp(m, shift);
      e -= shift;
      const int lead = static_cast<int>(m);
      m -= lead;
      static const char *hexd = "0123456789abcdef";
      std::string digits;
      for(int i = 0; i < 13; ++i)
      {
        m *= 16.0;
        const int d = static_cast<int>(m);
        digits += hexd[d];
        m -= d;
      }
      s = std::string{v < 0 ? "-" : ""} + "0x" + std::to_string(lead) + "." +
          digits + "p" + (e >= 0 ? "+" : "-") + std::to_string(std::abs(e));
    }
    return python_string_literal(s);
  }
  if(method == "as_integer_ratio")
  {
    // an infinity: OverflowError, a nan: ValueError
    struct_typet::componentst comps{
      struct_typet::componentt{"_0", python_int_type()},
      struct_typet::componentt{"_1", python_int_type()}};
    struct_typet tt{comps};
    tt.set_tag("python_tuple");
    if(cx.has_value())
    {
      const double v = *cx;
      if(std::isinf(v) || std::isnan(v))
      {
        emit_conditional_exception(
          true_exprt{}, std::isinf(v) ? "OverflowError" : "ValueError");
        return side_effect_expr_nondett{tt, loc};
      }
      // v = m * 2^e exactly, reduced
      int e;
      const double fr = std::frexp(v, &e);
      mp_integer num{static_cast<long long>(std::ldexp(fr, 53))};
      long ex = static_cast<long>(e) - 53;
      mp_integer den = 1;
      if(num == 0)
        ex = 0;
      while(ex < 0 && num % 2 == 0)
      {
        num /= 2;
        ++ex;
      }
      if(ex >= 0)
        num *= power(2, ex);
      else
        den = power(2, -ex);
      const typet t = python_int_type();
      if(t.id() == ID_signedbv)
      {
        const mp_integer lim = power(2, 63);
        if(num >= lim || num < -lim || den >= lim)
        {
          emit_int_overflow_guard(false_exprt{}, loc);
          return side_effect_expr_nondett{tt, loc};
        }
      }
      return struct_exprt{{from_integer(num, t), from_integer(den, t)}, tt};
    }
    emit_conditional_exception(isinf_exprt{x}, "OverflowError");
    emit_conditional_exception(isnan_exprt{x}, "ValueError");
    // some ratio: a positive denominator, the numerator of x's sign
    static unsigned ctr = 0;
    const std::string nm = "__ratio_" + std::to_string(ctr++);
    const irep_idt id{qualify_name(nm)};
    symbolt ts{id, tt, "python"};
    ts.base_name = nm;
    ts.is_lvalue = true;
    ts.is_state_var = true;
    ts.is_static_lifetime = current_function.empty();
    symbol_table.add(ts);
    const symbol_exprt r = symbol_table.lookup_ref(id).symbol_expr();
    pending_checks.push_back(
      code_frontend_assignt{r, side_effect_expr_nondett{tt, loc}});
    const exprt zero = from_integer(0, python_int_type());
    const exprt n = member_exprt{r, "_0", python_int_type()};
    const exprt d = member_exprt{r, "_1", python_int_type()};
    const exprt fz = double_to_floatbv(0.0);
    pending_checks.push_back(code_assumet{and_exprt{
      binary_relation_exprt{d, ID_gt, zero},
      equal_exprt{
        binary_relation_exprt{n, ID_gt, zero},
        binary_relation_exprt{x, ID_gt, fz}},
      equal_exprt{
        binary_relation_exprt{n, ID_lt, zero},
        binary_relation_exprt{x, ID_lt, fz}}}});
    return std::move(r);
  }
  return {};
}

exprt python_convertert::float_to_python_int(
  const exprt &x_in,
  ieee_floatt::rounding_modet mode,
  const source_locationt &loc)
{
  const exprt x = typecast_exprt::conditional_cast(x_in, double_type());
  if(const auto cx = try_eval_double(x))
  {
    const double v = *cx;
    const double r =
      mode == ieee_floatt::rounding_modet::ROUND_TO_MINUS_INF  ? std::floor(v)
      : mode == ieee_floatt::rounding_modet::ROUND_TO_PLUS_INF ? std::ceil(v)
      : mode == ieee_floatt::rounding_modet::ROUND_TO_ZERO     ? std::trunc(v)
                                                           : std::nearbyint(v);
    if(std::isfinite(r))
    {
      ieee_floatt f{
        ieee_float_spect::double_precision(),
        ieee_floatt::rounding_modet::ROUND_TO_EVEN};
      f.from_double(r);
      const mp_integer n = f.to_integer();
      const typet t = python_int_type();
      if(t.id() == ID_signedbv)
      {
        const mp_integer lim = power(2, to_signedbv_type(t).get_width() - 1);
        if(n >= lim || n < -lim)
        {
          emit_int_overflow_guard(false_exprt{}, loc);
          return side_effect_expr_nondett{t, loc};
        }
      }
      return from_integer(n, t);
    }
  }
  if(python_int_type().id() == ID_integer)
    return double_rounded_to_integer(evaluate_once(x), mode);
  // the 64-bit model: the same rounding of the magnitude, modulo 2^64
  const typet t = python_int_type();
  const double_partst p = double_parts(evaluate_once(x));
  exprt away;
  if(mode == ieee_floatt::rounding_modet::ROUND_TO_ZERO)
    away = false_exprt{};
  else if(mode == ieee_floatt::rounding_modet::ROUND_TO_MINUS_INF)
    away = and_exprt{p.has_fraction, p.negative};
  else if(mode == ieee_floatt::rounding_modet::ROUND_TO_PLUS_INF)
    away = and_exprt{p.has_fraction, not_exprt{p.negative}};
  else
    away = and_exprt{p.half, or_exprt{p.sticky, p.odd}};
  const exprt mag = typecast_exprt{
    plus_exprt{
      p.magnitude64,
      if_exprt{
        away,
        from_integer(1, unsignedbv_typet{64}),
        from_integer(0, unsignedbv_typet{64})}},
    t};
  return if_exprt{p.negative, unary_minus_exprt{mag}, mag};
}

std::optional<exprt> python_convertert::lower_math_function(
  const std::string &fn,
  const std::vector<exprt> &args,
  const source_locationt &loc)
{
  if(args.size() == 2)
    return math_two_arguments(fn, args[0], args[1], loc);
  if(args.size() != 1)
    return {};
  const bool rounding = fn == "floor" || fn == "ceil" || fn == "trunc";
  const bool known = rounding || math_1_function(fn) != nullptr ||
                     fn == "fabs" || fn == "degrees" || fn == "radians" ||
                     fn == "gamma" || fn == "lgamma" || fn == "ulp" ||
                     fn == "isnan" || fn == "isinf" || fn == "isfinite";
  if(!known)
    return {};

  exprt a = args[0];
  // floor, ceil and trunc of an int are the int itself (int.__floor__,
  // ...), however large
  if(rounding)
  {
    exprt i = a;
    if(
      i.id() == ID_typecast &&
      (to_typecast_expr(i).op().type().id() == ID_signedbv ||
       to_typecast_expr(i).op().type().id() == ID_integer ||
       to_typecast_expr(i).op().type().id() == ID_bool))
      i = to_typecast_expr(i).op();
    if(
      i.type().id() == ID_signedbv || i.type().id() == ID_integer ||
      i.type().id() == ID_bool)
      return typecast_exprt::conditional_cast(i, python_int_type());
  }
  if(a.type().id() != ID_floatbv)
    a = safe_typecast(a, double_type());

  auto raise = [&](const char *e, const typet &t) -> exprt
  {
    emit_conditional_exception(true_exprt{}, e);
    return side_effect_expr_nondett{t, loc};
  };
  const ieee_floatt::rounding_modet round_mode =
    fn == "floor"  ? ieee_floatt::rounding_modet::ROUND_TO_MINUS_INF
    : fn == "ceil" ? ieee_floatt::rounding_modet::ROUND_TO_PLUS_INF
                   : ieee_floatt::rounding_modet::ROUND_TO_ZERO;
  // degrees and radians multiply by the rounded constants radToDeg =
  // 180 / pi and degToRad = pi / 180 (math_degrees_impl)
  const double rad_to_deg = 180.0 / M_PI;
  const double deg_to_rad = M_PI / 180.0;

  if(const auto cx = try_eval_double(a))
  {
    const double x = *cx;
    if(fn == "isnan")
      return constant_exprt{std::isnan(x) ? ID_true : ID_false, bool_typet{}};
    if(fn == "isinf")
      return constant_exprt{std::isinf(x) ? ID_true : ID_false, bool_typet{}};
    if(fn == "isfinite")
      return constant_exprt{
        std::isfinite(x) ? ID_true : ID_false, bool_typet{}};
    if(rounding)
    {
      if(std::isnan(x))
        return raise("ValueError", python_int_type());
      if(std::isinf(x))
        return raise("OverflowError", python_int_type());
      return float_to_python_int(a, round_mode, loc);
    }
    if(fn == "fabs")
      return double_to_floatbv(std::fabs(x));
    if(fn == "degrees")
      return double_to_floatbv(x * rad_to_deg);
    if(fn == "radians")
      return double_to_floatbv(x * deg_to_rad);
    if(fn == "ulp")
    {
      // math_ulp_impl
      if(std::isnan(x) || std::isinf(x))
        return double_to_floatbv(std::fabs(x));
      const double ax = std::fabs(x);
      const double up =
        std::nextafter(ax, std::numeric_limits<double>::infinity());
      if(std::isinf(up))
        return double_to_floatbv(ax - std::nextafter(ax, 0.0));
      return double_to_floatbv(up - ax);
    }
    if(fn == "gamma")
    {
      // m_tgamma's exact cases; other values are CPython's own Lanczos
      // approximation, which glibc's tgamma does not reproduce
      if(std::isnan(x) || (std::isinf(x) && x > 0))
        return double_to_floatbv(x);
      if(std::isinf(x) || x == 0 || (x < 0 && x == std::floor(x)))
        return raise("ValueError", double_type());
      if(x == std::floor(x) && x <= 23)
      {
        mp_integer f{1};
        for(int k = 2; k < static_cast<int>(x); ++k)
          f *= k;
        ieee_floatt v{
          ieee_float_spect::double_precision(),
          ieee_floatt::rounding_modet::ROUND_TO_EVEN};
        v.from_integer(f);
        return v.to_expr();
      }
      if(std::fabs(x) < 1e-20)
      {
        const double r = 1.0 / x;
        if(std::isinf(r))
          return raise("OverflowError", double_type());
        return double_to_floatbv(r);
      }
      if(x > 200)
        return raise("OverflowError", double_type());
    }
    else if(fn == "lgamma")
    {
      if(std::isnan(x) || std::isinf(x))
        return double_to_floatbv(std::fabs(x));
      if(x == std::floor(x) && x <= 2)
      {
        if(x <= 0)
          return raise("ValueError", double_type());
        return double_to_floatbv(0.0);
      }
      if(std::fabs(x) < 1e-20)
        return double_to_floatbv(-std::log(std::fabs(x)));
    }
    else if(const math_1_functiont *m1 = math_1_function(fn))
    {
      // math_1: a nan result of a non-nan argument is a domain error, an
      // infinite result of a finite argument an overflow or a domain
      // error
      const double r = m1->f(x);
      if(std::isnan(r) && !std::isnan(x))
        return raise("ValueError", double_type());
      if(std::isinf(r) && std::isfinite(x))
        return raise(
          m1->can_overflow ? "OverflowError" : "ValueError", double_type());
      return double_to_floatbv(r);
    }
  }

  if(fn == "isnan")
    return isnan_exprt{a};
  if(fn == "isinf")
    return isinf_exprt{a};
  if(fn == "isfinite")
    return and_exprt{not_exprt{isnan_exprt{a}}, not_exprt{isinf_exprt{a}}};
  if(rounding)
  {
    const exprt x = evaluate_once(a);
    emit_conditional_exception(isnan_exprt{x}, "ValueError");
    emit_conditional_exception(isinf_exprt{x}, "OverflowError");
    return float_to_python_int(x, round_mode, loc);
  }
  if(fn == "fabs")
  {
    // the sign bit cleared (fabs(-0.0) is 0.0)
    const exprt x = evaluate_once(a);
    return if_exprt{sign_exprt{x}, unary_minus_exprt{x}, x};
  }
  if(fn == "degrees")
    return mult_exprt{a, double_to_floatbv(rad_to_deg)};
  if(fn == "radians")
    return mult_exprt{a, double_to_floatbv(deg_to_rad)};
  if(fn == "sqrt")
    return math_sqrt(a, loc);
  return emit_math_intrinsic_nondet(math_domain_kind(fn), "", a, loc, fn);
}

exprt python_convertert::emit_math_intrinsic_nondet(
  const std::string &domain_kind,
  const std::string &range_kind,
  const exprt &arg,
  const source_locationt &loc,
  const std::string &fn)
{
  const ieee_float_spect spec = ieee_float_spect::double_precision();
  auto fconst = [&](double d)
  {
    ieee_floatt f{spec, ieee_floatt::rounding_modet::ROUND_TO_EVEN};
    f.from_double(d);
    return f.to_expr();
  };
  const exprt pinf = ieee_floatt::plus_infinity(spec).to_expr();
  const exprt ninf = ieee_floatt::minus_infinity(spec).to_expr();
  exprt farg = arg;
  if(farg.type().id() != ID_floatbv)
    farg = safe_typecast(farg, double_type());
  farg = evaluate_once(farg);
  const exprt x_nan = isnan_exprt{farg};
  const exprt x_inf = isinf_exprt{farg};
  const exprt x_finite = and_exprt{not_exprt{x_nan}, not_exprt{x_inf}};
  const exprt x_pos = binary_relation_exprt{farg, ID_gt, fconst(0.0)};
  auto ge = [&](double d)
  { return binary_relation_exprt{farg, ID_ge, fconst(d)}; };
  auto gt = [&](double d)
  { return binary_relation_exprt{farg, ID_gt, fconst(d)}; };
  auto le = [&](double d)
  { return binary_relation_exprt{farg, ID_le, fconst(d)}; };
  auto lt = [&](double d)
  { return binary_relation_exprt{farg, ID_lt, fconst(d)}; };

  // the domain (ValueError outside it; a nan argument is never outside)
  exprt in_domain = true_exprt{};
  if(domain_kind == "nonneg")
    in_domain = ge(0.0);
  else if(domain_kind == "positive")
    in_domain = gt(0.0);
  else if(domain_kind == "gt_neg_one")
    in_domain = gt(-1.0);
  else if(domain_kind == "abs_le_1")
    in_domain = and_exprt{ge(-1.0), le(1.0)};
  else if(domain_kind == "abs_lt_1")
    in_domain = and_exprt{gt(-1.0), lt(1.0)};
  else if(domain_kind == "ge_1")
    in_domain = ge(1.0);
  // sin, cos and tan of an infinity are nan: a domain error
  if(fn == "sin" || fn == "cos" || fn == "tan")
    in_domain = and_exprt{in_domain, not_exprt{x_inf}};
  if(!in_domain.is_true())
    emit_conditional_exception(
      and_exprt{not_exprt{x_nan}, not_exprt{in_domain}}, "ValueError");

  // an infinite result of a finite argument: OverflowError; the boundary
  // is known to within the given band (a call in it may raise)
  auto overflow = [&](const exprt &certain, const exprt &possible)
  {
    emit_conditional_exception(and_exprt{x_finite, certain}, "OverflowError");
    emit_conditional_exception(
      and_exprt{
        x_finite,
        possible,
        evaluate_once(side_effect_expr_nondett{bool_typet{}, loc})},
      "OverflowError");
  };
  // (for a finite argument; by the bits: the SMT back end rounds a float
  // to an integral one only with FPA)
  const exprt x_integral = not_exprt{double_parts(farg).has_fraction};
  if(fn == "gamma")
  {
    // m_tgamma: -inf, 0 and the negative integers are domain errors; an
    // argument above about 171.62 overflows, as does one so small that
    // 1 / x does
    emit_conditional_exception(
      and_exprt{
        not_exprt{x_nan},
        or_exprt{
          and_exprt{x_inf, not_exprt{x_pos}},
          and_exprt{x_finite, x_integral, le(0.0)}}},
      "ValueError");
    const exprt not_domain =
      not_exprt{and_exprt{x_finite, x_integral, le(0.0)}};
    overflow(
      and_exprt{
        not_domain,
        or_exprt{gt(171.63), and_exprt{lt(5.5e-309), gt(-5.5e-309)}}},
      and_exprt{
        not_domain,
        or_exprt{
          and_exprt{gt(171.62), le(171.63)},
          and_exprt{lt(5.6e-309), ge(5.5e-309)},
          and_exprt{gt(-5.6e-309), le(-5.5e-309)}}});
  }
  else if(fn == "lgamma")
  {
    // m_lgamma: 0 and the negative integers are domain errors; an
    // argument above about 2.55e305 overflows
    emit_conditional_exception(
      and_exprt{x_finite, x_integral, le(0.0)}, "ValueError");
    overflow(gt(2.6e305), and_exprt{ge(2.5e305), le(2.6e305)});
  }
  else if(fn == "exp" || fn == "expm1")
    overflow(gt(709.79), and_exprt{gt(709.78), le(709.79)});
  else if(fn == "exp2")
    overflow(ge(1024.0), and_exprt{gt(1023.999), lt(1024.0)});
  else if(fn == "cosh" || fn == "sinh")
    overflow(
      or_exprt{gt(710.48), lt(-710.48)},
      or_exprt{
        and_exprt{gt(710.47), le(710.48)},
        and_exprt{lt(-710.47), ge(-710.48)}});

  // the result
  static unsigned math_nondet_ctr = 0;
  const std::string tmp_name =
    "__math_nondet_" + std::to_string(math_nondet_ctr++);
  const irep_idt tmp_id{qualify_name(tmp_name)};
  if(symbol_table.lookup(tmp_id) == nullptr)
  {
    symbolt tmp_sym{tmp_id, double_type(), "python"};
    tmp_sym.base_name = tmp_name;
    tmp_sym.is_lvalue = true;
    tmp_sym.is_state_var = true;
    tmp_sym.is_static_lifetime = current_function.empty();
    symbol_table.add(tmp_sym);
  }
  const symbol_exprt r = symbol_table.lookup_ref(tmp_id).symbol_expr();
  pending_checks.push_back(
    code_frontend_assignt{r, side_effect_expr_nondett{double_type(), loc}});
  auto assume_when = [&](const exprt &cond, const exprt &fact)
  { pending_checks.push_back(code_assumet{or_exprt{not_exprt{cond}, fact}}); };
  auto r_in = [&](double lo, double hi)
  {
    return and_exprt{
      binary_relation_exprt{r, ID_ge, fconst(lo)},
      binary_relation_exprt{r, ID_le, fconst(hi)}};
  };
  // a nan argument: a nan result (of a function of one argument:
  // pow(nan, 0) is 1)
  if(!fn.empty())
    assume_when(x_nan, isnan_exprt{r});
  // a finite argument: the function's range (a finite or infinite float)
  std::optional<exprt> finite_range;
  if(fn == "sin" || fn == "cos" || fn == "tanh")
    finite_range = r_in(-1.0, 1.0);
  else if(fn == "exp" || fn == "exp2")
    finite_range = binary_relation_exprt{r, ID_ge, fconst(0.0)};
  else if(fn == "expm1")
    finite_range = binary_relation_exprt{r, ID_ge, fconst(-1.0)};
  else if(fn == "cosh")
    finite_range = binary_relation_exprt{r, ID_ge, fconst(1.0)};
  else if(fn == "atan" || fn == "asin")
    finite_range = r_in(-1.5707963267948966, 1.5707963267948966);
  else if(fn == "acos")
    finite_range = r_in(0.0, 3.141592653589793);
  else if(fn == "erf")
    finite_range = r_in(-1.0, 1.0);
  else if(fn == "erfc")
    finite_range = r_in(0.0, 2.0);
  else if(fn == "ulp")
    finite_range = binary_relation_exprt{r, ID_gt, fconst(0.0)};
  else if(fn == "gamma")
    finite_range =
      or_exprt{not_exprt{x_pos}, binary_relation_exprt{r, ID_gt, fconst(0.0)}};
  else if(fn.empty() && range_kind == "bound_pm_1")
    finite_range = r_in(-1.0, 1.0);
  else if(fn.empty() && range_kind == "nonneg")
    finite_range = binary_relation_exprt{r, ID_ge, fconst(0.0)};
  if(finite_range.has_value())
    assume_when(x_finite, *finite_range);
  // math_1 (and m_tgamma, m_lgamma) raise for a nan or infinite result
  // of a finite argument: a result of a finite argument that is used is
  // finite (ulp of a finite float is finite)
  static const std::set<std::string> finite_of_finite{
    "acos",  "acosh",  "asin", "asinh", "atan",  "atanh", "cbrt",
    "cos",   "cosh",   "erf",  "erfc",  "exp",   "exp2",  "expm1",
    "gamma", "lgamma", "log",  "log10", "log1p", "log2",  "sin",
    "sinh",  "tan",    "tanh", "ulp"};
  if(finite_of_finite.count(fn) != 0)
    assume_when(
      x_finite,
      and_exprt{not_exprt{isnan_exprt{r}}, not_exprt{isinf_exprt{r}}});
  // the sign of the result of a finite argument: f(x) has the sign of x
  // (of x - 1 for log, log2, log10 and acosh), as f is increasing and
  // f(0) = 0 (f(1) = 0) and no rounding takes a result of a non-zero
  // argument to zero
  const exprt rz = fconst(0.0);
  auto same_sign = [&](const exprt &a, const exprt &zero)
  {
    return and_exprt{
      or_exprt{
        not_exprt{binary_relation_exprt{a, ID_gt, zero}},
        binary_relation_exprt{r, ID_gt, rz}},
      or_exprt{
        not_exprt{binary_relation_exprt{a, ID_lt, zero}},
        binary_relation_exprt{r, ID_lt, rz}},
      or_exprt{
        not_exprt{ieee_float_equal_exprt{a, zero}},
        ieee_float_equal_exprt{r, rz}}};
  };
  if(
    fn == "sinh" || fn == "tanh" || fn == "atan" || fn == "asinh" ||
    fn == "cbrt" || fn == "expm1" || fn == "asin" || fn == "atanh" ||
    fn == "log1p")
    assume_when(x_finite, same_sign(farg, rz));
  else if(fn == "log" || fn == "log2" || fn == "log10" || fn == "acosh")
    assume_when(x_finite, same_sign(farg, fconst(1.0)));
  else if(fn == "exp" || fn == "exp2")
  {
    // (exp of a tiny argument rounds to 1; exp(-745.0) and
    // exp2(-1074.0) are the smallest subnormal, below them the result
    // may round to 0)
    assume_when(
      and_exprt{x_finite, ge(0.0)},
      binary_relation_exprt{r, ID_ge, fconst(1.0)});
    assume_when(
      and_exprt{x_finite, le(0.0)},
      binary_relation_exprt{r, ID_le, fconst(1.0)});
    assume_when(
      and_exprt{x_finite, ge(fn == "exp" ? -745.0 : -1074.0)},
      binary_relation_exprt{r, ID_gt, fconst(0.0)});
  }
  else if(fn == "expm1")
  {
    // (expm1(-36.0) is above -1; below about -37.5 it rounds to -1)
    assume_when(
      and_exprt{x_finite, ge(-36.0)},
      binary_relation_exprt{r, ID_gt, fconst(-1.0)});
  }
  // an infinite argument: the limit
  std::optional<exprt> at_inf;
  if(fn == "exp" || fn == "exp2")
    at_inf = if_exprt{x_pos, pinf, fconst(0.0)};
  else if(fn == "expm1")
    at_inf = if_exprt{x_pos, pinf, fconst(-1.0)};
  else if(fn == "cosh")
    at_inf = pinf;
  else if(fn == "sinh" || fn == "asinh" || fn == "cbrt")
    at_inf = if_exprt{x_pos, pinf, ninf};
  else if(fn == "tanh")
    at_inf = if_exprt{x_pos, fconst(1.0), fconst(-1.0)};
  else if(fn == "atan")
    at_inf =
      if_exprt{x_pos, fconst(1.5707963267948966), fconst(-1.5707963267948966)};
  else if(
    fn == "log" || fn == "log2" || fn == "log10" || fn == "log1p" ||
    fn == "acosh" || fn == "lgamma" || fn == "ulp")
    at_inf = pinf; // (for +inf; -inf is outside the domain of the logs)
  else if(fn == "gamma")
    at_inf = pinf; // (for +inf; -inf is a domain error)
  else if(fn == "erf")
    at_inf = if_exprt{x_pos, fconst(1.0), fconst(-1.0)};
  else if(fn == "erfc")
    at_inf = if_exprt{x_pos, fconst(0.0), fconst(2.0)};
  if(at_inf.has_value())
    assume_when(x_inf, ieee_float_equal_exprt{r, *at_inf});
  // m_tgamma's table: gamma(n) = (n - 1)! for 1 <= n <= 23; lgamma of 1
  // and 2 is 0
  if(fn == "gamma")
  {
    mp_integer f{1};
    for(int n = 1; n <= 23; ++n)
    {
      if(n > 2)
        f *= n - 1;
      ieee_floatt v{spec, ieee_floatt::rounding_modet::ROUND_TO_EVEN};
      v.from_integer(f);
      assume_when(
        ieee_float_equal_exprt{farg, fconst(n)},
        ieee_float_equal_exprt{r, v.to_expr()});
    }
  }
  else if(fn == "lgamma")
    assume_when(
      or_exprt{
        ieee_float_equal_exprt{farg, fconst(1.0)},
        ieee_float_equal_exprt{farg, fconst(2.0)}},
      ieee_float_equal_exprt{r, fconst(0.0)});
  return std::move(r);
}

/// The exception CPython raises for the math function \p op of \p x and
/// \p y whose C result is \p r, or nullptr.
static const char *
math_two_argument_error(const std::string &op, double x, double y, double r)
{
  const bool finite = std::isfinite(x) && std::isfinite(y);
  const bool any_nan = std::isnan(x) || std::isnan(y);
  if(op == "pow")
  {
    // (a non-finite argument is a special case without an error)
    if(!finite)
      return nullptr;
    if(std::isnan(r))
      return "ValueError";
    if(std::isinf(r))
      return x == 0 ? "ValueError" : "OverflowError";
    return nullptr;
  }
  if(op == "fmod")
    return std::isnan(r) && !any_nan ? "ValueError" : nullptr;
  if(op == "remainder" || op == "atan2" || op == "copysign")
  {
    // math_2
    if(std::isnan(r))
      return any_nan ? nullptr : "ValueError";
    return std::isinf(r) && finite ? "OverflowError" : nullptr;
  }
  if(op == "ldexp")
    return std::isinf(r) && std::isfinite(x) ? "OverflowError" : nullptr;
  if(op == "log")
  {
    // log(x) / log(base), each by math_1 (a non-positive argument is a
    // domain error), and ZeroDivisionError for a base of 1
    if(!std::isnan(x) && x <= 0)
      return "ValueError";
    if(!std::isnan(y) && y <= 0)
      return "ValueError";
    return y == 1 ? "ZeroDivisionError" : nullptr;
  }
  return nullptr; // hypot, nextafter
}

std::optional<exprt> python_convertert::math_two_arguments(
  const std::string &fn,
  const exprt &x_in,
  const exprt &y_in,
  const source_locationt &loc)
{
  static const std::set<std::string> known{
    "log",
    "pow",
    "fmod",
    "remainder",
    "atan2",
    "hypot",
    "copysign",
    "ldexp",
    "nextafter"};
  if(known.count(fn) == 0)
    return {};
  auto as_double = [&](exprt e)
  {
    if(e.type().id() != ID_floatbv)
      e = safe_typecast(e, double_type());
    return e;
  };
  const exprt x = evaluate_once(as_double(x_in));
  const exprt y = evaluate_once(as_double(y_in));

  // constant arguments: the C function and CPython's error
  const auto cx = try_eval_double(x), cy = try_eval_double(y);
  if(cx.has_value() && cy.has_value())
  {
    const double v1 = *cx, v2 = *cy;
    double r = 0;
    if(fn == "log")
      r = std::log(v1) / std::log(v2);
    else if(fn == "pow")
      r = std::pow(v1, v2);
    else if(fn == "fmod")
      r = std::fmod(v1, v2);
    else if(fn == "remainder")
      r = std::remainder(v1, v2);
    else if(fn == "atan2")
      r = std::atan2(v1, v2);
    else if(fn == "hypot")
      return math_norm_of({v1, v2}, loc);
    else if(fn == "copysign")
      r = std::copysign(v1, v2);
    else if(fn == "ldexp")
      r = std::ldexp(v1, static_cast<int>(v2));
    else
      r = std::nextafter(v1, v2);
    if(const char *e = math_two_argument_error(fn, v1, v2, r))
    {
      emit_conditional_exception(true_exprt{}, e);
      return side_effect_expr_nondett{double_type(), loc};
    }
    return double_to_floatbv(r);
  }

  const ieee_float_spect spec = ieee_float_spect::double_precision();
  auto fconst = [&](double d)
  {
    ieee_floatt f{spec, ieee_floatt::rounding_modet::ROUND_TO_EVEN};
    f.from_double(d);
    return f.to_expr();
  };
  const exprt zero = fconst(0.0);
  auto feq = [](const exprt &a, const exprt &b)
  { return ieee_float_equal_exprt{a, b}; };
  auto rel = [](const exprt &a, const irep_idt &op, const exprt &b)
  { return binary_relation_exprt{a, op, b}; };
  auto finite = [](const exprt &a)
  { return and_exprt{not_exprt{isnan_exprt{a}}, not_exprt{isinf_exprt{a}}}; };
  auto fabs_of = [&](const exprt &a)
  { return if_exprt{sign_exprt{a}, unary_minus_exprt{a}, a}; };

  if(fn == "copysign")
    return if_exprt{sign_exprt{y}, unary_minus_exprt{fabs_of(x)}, fabs_of(x)};
  if(fn == "log")
  {
    // log(x) / log(base) (math_log_impl): the logarithm of x is taken
    // first; log(base) is 0 for a base of 1
    const exprt num = emit_math_intrinsic_nondet("positive", "", x, loc, "log");
    const exprt den = emit_math_intrinsic_nondet("positive", "", y, loc, "log");
    emit_conditional_exception(feq(den, zero), "ZeroDivisionError");
    return div_exprt{num, den};
  }
  if(fn == "ldexp" || fn == "nextafter")
    return {};

  static unsigned math2_ctr = 0;
  const std::string nm = "__math2_nondet_" + std::to_string(math2_ctr++);
  const irep_idt id{qualify_name(nm)};
  symbolt ts{id, double_type(), "python"};
  ts.base_name = nm;
  ts.is_lvalue = true;
  ts.is_state_var = true;
  ts.is_static_lifetime = current_function.empty();
  symbol_table.add(ts);
  const symbol_exprt r = symbol_table.lookup_ref(id).symbol_expr();
  pending_checks.push_back(
    code_frontend_assignt{r, side_effect_expr_nondett{double_type(), loc}});
  auto assume_when = [&](const exprt &cond, const exprt &fact)
  { pending_checks.push_back(code_assumet{or_exprt{not_exprt{cond}, fact}}); };
  const exprt any_nan = or_exprt{isnan_exprt{x}, isnan_exprt{y}};
  const exprt both_finite = and_exprt{finite(x), finite(y)};

  if(fn == "fmod" || fn == "remainder")
  {
    // nan for a nan argument; a domain error for an infinite x or a zero
    // y; x for a finite x and an infinite y; else |r| < |y| (remainder:
    // <= |y| / 2), r with the sign of x for fmod, r = x for fmod of an x
    // smaller than y
    assume_when(any_nan, isnan_exprt{r});
    emit_conditional_exception(
      and_exprt{not_exprt{any_nan}, or_exprt{isinf_exprt{x}, feq(y, zero)}},
      "ValueError");
    assume_when(and_exprt{finite(x), isinf_exprt{y}}, feq(r, x));
    const exprt regular = and_exprt{both_finite, not_exprt{feq(y, zero)}};
    if(fn == "fmod")
    {
      // (the C function's value, also of float %)
      pending_checks.push_back(code_frontend_assignt{r, fmod_value(x, y, loc)});
    }
    else
      assume_when(
        regular, rel(fabs_of(r), ID_le, mult_exprt{fabs_of(y), fconst(0.5)}));
    return std::move(r);
  }
  if(fn == "atan2")
  {
    assume_when(any_nan, isnan_exprt{r});
    assume_when(
      not_exprt{any_nan},
      and_exprt{
        rel(r, ID_ge, fconst(-3.141592653589793)),
        rel(r, ID_le, fconst(3.141592653589793))});
    return std::move(r);
  }
  if(fn == "hypot")
  {
    // an infinity wins over a nan; the result is at least either |x|
    // or |y| (and may overflow to inf without an error)
    const exprt any_inf = or_exprt{isinf_exprt{x}, isinf_exprt{y}};
    assume_when(any_inf, isinf_exprt{r});
    assume_when(and_exprt{not_exprt{any_inf}, any_nan}, isnan_exprt{r});
    assume_when(
      both_finite,
      and_exprt{
        not_exprt{isnan_exprt{r}},
        rel(r, ID_ge, fabs_of(x)),
        rel(r, ID_ge, fabs_of(y))});
    return std::move(r);
  }
  // pow (math_pow_impl): x ** 0 and 1 ** y are 1 (also for a nan). For
  // finite arguments the errors are decided by the arguments, since the
  // result is not modelled: ValueError for 0 ** negative and for a
  // negative x with a non-integral y; OverflowError where |x| ** y is
  // beyond the largest float, certain or excluded by bounds of |x| and
  // |y|, either outcome in between.
  const exprt one = fconst(1.0);
  const exprt ax = fabs_of(x), ay = fabs_of(y);
  const exprt y_integral = not_exprt{double_parts(y).has_fraction};
  const exprt domain_error = and_exprt{
    both_finite,
    or_exprt{
      and_exprt{feq(x, zero), rel(y, ID_lt, zero)},
      and_exprt{rel(x, ID_lt, zero), not_exprt{y_integral}}}};
  // |x| in [1/b, b] and |y| <= l: |x| ** y is within [1e-300, 1e300]
  auto bounded = [&](double b, double l)
  {
    return and_exprt{
      rel(ax, ID_ge, fconst(1.0 / b)),
      rel(ax, ID_le, fconst(b)),
      rel(ay, ID_le, fconst(l))};
  };
  const exprt no_overflow = disjunction(
    {bounded(2.0, 1000.0),
     bounded(10.0, 300.0),
     bounded(1e10, 30.0),
     bounded(1e100, 3.0),
     and_exprt{rel(ax, ID_le, one), rel(y, ID_ge, zero)},
     and_exprt{rel(ax, ID_ge, one), rel(y, ID_le, zero)}});
  const exprt x_nonzero = rel(ax, ID_gt, zero);
  const exprt certain_overflow = disjunction(
    {and_exprt{rel(ax, ID_ge, fconst(2.0)), rel(y, ID_ge, fconst(1025.0))},
     and_exprt{rel(ax, ID_ge, fconst(10.0)), rel(y, ID_ge, fconst(309.0))},
     and_exprt{
       x_nonzero, rel(ax, ID_le, fconst(0.5)), rel(y, ID_le, fconst(-1025.0))},
     and_exprt{
       x_nonzero, rel(ax, ID_le, fconst(0.1)), rel(y, ID_le, fconst(-309.0))}});
  const exprt overflow = evaluate_once(and_exprt{
    both_finite,
    not_exprt{domain_error},
    or_exprt{
      certain_overflow,
      and_exprt{
        not_exprt{no_overflow}, side_effect_expr_nondett{bool_typet{}, loc}}}});
  emit_conditional_exception(domain_error, "ValueError");
  emit_conditional_exception(overflow, "OverflowError");
  assume_when(or_exprt{feq(y, zero), feq(x, one)}, feq(r, one));
  // a used result of finite arguments is finite; of a positive x not
  // negative; of 0 ** positive zero
  assume_when(
    and_exprt{both_finite, not_exprt{domain_error}, not_exprt{overflow}},
    finite(r));
  assume_when(and_exprt{both_finite, rel(x, ID_gt, zero)}, rel(r, ID_ge, zero));
  assume_when(
    and_exprt{both_finite, feq(x, zero), rel(y, ID_gt, zero)}, feq(r, zero));
  return std::move(r);
}
