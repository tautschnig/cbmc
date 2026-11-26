/*******************************************************************\

Module: Bit-vector expressions for decimal floating-point operations

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Bit-vector expressions for decimal floating-point operations

#include "decimal_float_bv_builder.h"

#include "invariant.h"
#include "simplify_expr.h"

#include <algorithm>

exprt decimal_float_bv_buildert::fold(exprt expr) const
{
  for(const auto &op : expr.operands())
  {
    if(!op.is_constant())
      return expr;
  }

  return simplify_expr(std::move(expr), ns);
}

exprt decimal_float_bv_buildert::resize(const exprt &expr, std::size_t width)
  const
{
  const std::size_t old_width = to_bitvector_type(expr.type()).get_width();
  if(expr.type().id() == ID_unsignedbv && old_width == width)
    return expr;
  // zero extension or truncation
  return fold(typecast_exprt{expr, unsignedbv_typet{width}});
}

exprt decimal_float_bv_buildert::to_exponent(const exprt &expr) const
{
  PRECONDITION(expr.type().id() == ID_unsignedbv);
  PRECONDITION(to_unsignedbv_type(expr.type()).get_width() < exponent_width);
  return fold(typecast_exprt{expr, exponent_type()});
}

exprt decimal_float_bv_buildert::ite(
  const exprt &cond,
  const exprt &t,
  const exprt &f) const
{
  if(cond.is_true())
    return t;
  else if(cond.is_false())
    return f;
  else if(t.is_constant() && f.is_constant() && t == f)
    return t;
  else if(t.is_true() && f.is_false())
    return cond;
  else
    return if_exprt{cond, t, f};
}

exprt decimal_float_bv_buildert::land(const exprt &a, const exprt &b) const
{
  if(a.is_false() || b.is_false())
    return false_exprt{};
  else if(a.is_true())
    return b;
  else if(b.is_true())
    return a;
  else
    return and_exprt{a, b};
}

exprt decimal_float_bv_buildert::lor(const exprt &a, const exprt &b) const
{
  if(a.is_true() || b.is_true())
    return true_exprt{};
  else if(a.is_false())
    return b;
  else if(b.is_false())
    return a;
  else
    return or_exprt{a, b};
}

exprt decimal_float_bv_buildert::lnot(const exprt &a) const
{
  if(a.is_true())
    return false_exprt{};
  else if(a.is_false())
    return true_exprt{};
  else if(a.id() == ID_not)
    return to_not_expr(a).op();
  else
    return not_exprt{a};
}

exprt decimal_float_bv_buildert::bit_length(const exprt &value) const
{
  const std::size_t width = to_unsignedbv_type(value.type()).get_width();
  exprt result = e(0);
  for(std::size_t i = 0; i < width; ++i)
    result = ite(bit(value, i), e(i + 1), result);
  return result;
}

exprt decimal_float_bv_buildert::trailing_zeros(const exprt &value) const
{
  const std::size_t width = to_unsignedbv_type(value.type()).get_width();
  exprt result = e(width);
  for(std::size_t i = width; i-- > 0;)
    result = ite(bit(value, i), e(i), result);
  return result;
}

exprt decimal_float_bv_buildert::floor_scaled(
  const exprt &value,
  const mp_integer &factor) const
{
  const signedbv_typet wide{64};
  const exprt product =
    mult(fold(typecast_exprt{value, wide}), from_integer(factor, wide));
  return fold(typecast_exprt{fold(ashr_exprt{product, 32}), exponent_type()});
}

std::pair<exprt, exprt> decimal_float_bv_buildert::divide(
  const exprt &dividend,
  const exprt &divisor,
  std::size_t quotient_bits) const
{
  const std::size_t width = to_unsignedbv_type(dividend.type()).get_width();
  PRECONDITION(to_unsignedbv_type(divisor.type()).get_width() == width);
  quotient_bits = std::min(quotient_bits, width);

  if(dividend.is_constant() && divisor.is_constant())
  {
    return {
      resize(div(dividend, divisor), quotient_bits), mod(dividend, divisor)};
  }

  // the partial remainder is less than twice the divisor
  const unsignedbv_typet wide_type{width + 1};
  const exprt d = resize(divisor, width + 1);
  exprt remainder =
    resize(fold(lshr_exprt{dividend, quotient_bits}), width + 1);
  exprt::operandst quotient;
  for(std::size_t i = quotient_bits; i-- > 0;)
  {
    remainder = fold(concatenation_exprt{
      {extract(remainder, 0, width),
       fold(typecast_exprt{bit(dividend, i), unsignedbv_typet{1}})},
      wide_type});
    const exprt fits = rel(remainder, ID_ge, d);
    quotient.push_back(fold(typecast_exprt{fits, unsignedbv_typet{1}}));
    remainder = ite(fits, minus(remainder, d), remainder);
  }

  return {
    quotient_bits == 1
      ? quotient.front()
      : fold(concatenation_exprt{
          std::move(quotient), unsignedbv_typet{quotient_bits}}),
    resize(remainder, width)};
}
