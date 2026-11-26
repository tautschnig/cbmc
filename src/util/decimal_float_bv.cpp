/*******************************************************************\

Module: Decimal floating-point arithmetic on bit-vectors

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Decimal floating-point arithmetic on bit-vectors

#include "decimal_float_bv.h"

#include "arith_tools.h"
#include "bitvector_expr.h"
#include "bitvector_types.h"
#include "c_types.h"
#include "decimal_float_wide_conversion.h"
#include "exception_utils.h"
#include "floatbv_expr.h"
#include "ieee_float.h"
#include "invariant.h"
#include "namespace.h"
#include "simplify_expr.h"
#include "std_expr.h"

#include <algorithm>

bool is_decimal_floating_point_type(const typet &type)
{
  if(type.id() != ID_bv)
    return false;

  const irep_idt &c_type = type.get(ID_C_c_type);
  const std::size_t width = to_bv_type(type).get_width();
  return (c_type == ID_gcc_decimal32 && width == 32) ||
         (c_type == ID_gcc_decimal64 && width == 64) ||
         (c_type == ID_gcc_decimal128 && width == 128);
}

bool is_decimal_floating_point_operand_type(const typet &type)
{
  if(type.id() != ID_bv)
    return false;

  const std::size_t width = to_bv_type(type).get_width();
  return width == 32 || width == 64 || width == 128;
}

bool is_decimal_floating_point_operation(const exprt &expr)
{
  const irep_idt &id = expr.id();

  if(
    id == ID_floatbv_plus || id == ID_floatbv_minus || id == ID_floatbv_mult ||
    id == ID_floatbv_div)
  {
    return expr.operands().size() == 3 &&
           is_decimal_floating_point_operand_type(expr.type());
  }
  else if(id == ID_floatbv_typecast)
  {
    return expr.operands().size() == 2 &&
           (is_decimal_floating_point_operand_type(expr.type()) ||
            is_decimal_floating_point_operand_type(
              to_binary_expr(expr).op0().type()));
  }
  else if(
    id == ID_ieee_float_equal || id == ID_ieee_float_notequal || id == ID_lt ||
    id == ID_le || id == ID_gt || id == ID_ge)
  {
    return expr.operands().size() == 2 &&
           is_decimal_floating_point_operand_type(
             to_binary_expr(expr).op0().type());
  }
  else if(
    id == ID_isnan || id == ID_isinf || id == ID_isfinite || id == ID_isnormal)
  {
    return expr.operands().size() == 1 &&
           is_decimal_floating_point_operand_type(
             to_unary_expr(expr).op().type());
  }

  return false;
}

/// \return the number of bits needed to represent \p value, which is
///   non-negative
static std::size_t bits_for(const mp_integer &value)
{
  PRECONDITION(value >= 0);
  std::size_t bits = 1;
  while(power(2, bits) <= value)
    ++bits;
  return bits;
}

/// \return the number of decimal digits of the largest unsigned integer of
///   \p width bits
static std::size_t max_digits(std::size_t width)
{
  return integer2string(power(2, width) - 1).size();
}

namespace
{
/// The parameters of a decimal interchange format (IEEE 754-2008 3.5.2,
/// table 3.6) and of its BID encoding (3.5.2).
struct decimal_formatt
{
  explicit decimal_formatt(std::size_t _width) : width(_width)
  {
    PRECONDITION(width == 32 || width == 64 || width == 128);
    precision = width == 32 ? 7 : width == 64 ? 16 : 34;
    emax = width == 32 ? 96 : width == 64 ? 384 : 6144;
    exponent_bits = width == 32 ? 8 : width == 64 ? 10 : 14;
    bias = emax + precision - 2;
    q_min = -bias;
    q_max = emax - precision + 1;
    small_coefficient_bits = width - 1 - exponent_bits;
    payload_bits = width - exponent_bits - 4;
    coefficient_width =
      std::max(bits_for(power(10, precision)), small_coefficient_bits + 1);
  }

  explicit decimal_formatt(const typet &type)
    : decimal_formatt(to_bv_type(type).get_width())
  {
    PRECONDITION(is_decimal_floating_point_operand_type(type));
  }

  std::size_t width;
  std::size_t precision;
  mp_integer emax;
  std::size_t exponent_bits;
  mp_integer bias;
  /// the exponent q of the integer coefficient: q_min <= q <= q_max
  mp_integer q_min, q_max;
  /// the bits of the coefficient in the encoding when the two bits after the
  /// sign are not 11
  std::size_t small_coefficient_bits;
  /// the bits of the trailing significand field, the payload of a NaN
  std::size_t payload_bits;
  /// the width of the unsigned bit-vectors that hold a decoded coefficient
  std::size_t coefficient_width;
};

/// Builds bit-vector expressions for decimal floating-point operations.
/// Nodes all of whose operands are constants are simplified as they are
/// built, so that the result for constant operands is a constant.
class decimal_float_bvt
{
public:
  explicit decimal_float_bvt(const namespacet &_ns) : ns(_ns)
  {
  }

  exprt convert(const exprt &expr);

private:
  const namespacet &ns;

  /// Exponents, digit counts and shift distances are signed bit-vectors of
  /// this width.
  static constexpr std::size_t exponent_width = 24;

  /// A decoded decimal floating-point number.
  struct unpackedt
  {
    exprt sign, is_nan, is_snan, is_infinity;
    /// the coefficient, zero if not canonical; meaningless for NaNs and
    /// infinities
    exprt coefficient;
    /// the exponent q; meaningless for NaNs and infinities
    exprt exponent;
    /// the payload of a NaN, zero if not canonical
    exprt payload;
    /// finite and the coefficient is zero
    exprt is_zero;
  };

  /// The decoded rounding-mode operand.
  struct rounding_modet
  {
    exprt to_even, to_away, upward, downward, toward_zero;
  };

  /// A decoded binary floating-point number, of an IEEE 754 binary format or
  /// of the x87 extended format.
  struct binary_unpackedt
  {
    exprt sign, is_nan, is_infinity, is_zero;
    /// the integer significand m, an unsigned bit-vector of f + 1 bits, and
    /// the exponent t, of exponent type, of the value m * 2^t; meaningless for
    /// NaNs and infinities
    exprt significand, exponent;
    /// the payload of a NaN: the f - 1 bits of the trailing significand below
    /// the quiet bit
    exprt payload;
  };

  // expression construction, with constant folding
  exprt fold(exprt expr) const;
  static typet exponent_type()
  {
    return signedbv_typet{exponent_width};
  }
  exprt u(const mp_integer &value, std::size_t width) const
  {
    return from_integer(value, unsignedbv_typet{width});
  }
  exprt e(const mp_integer &value) const
  {
    return from_integer(value, exponent_type());
  }
  exprt resize(const exprt &expr, std::size_t width) const;
  exprt to_exponent(const exprt &expr) const;
  exprt ite(const exprt &cond, const exprt &t, const exprt &f) const;
  exprt land(const exprt &a, const exprt &b) const;
  exprt lor(const exprt &a, const exprt &b) const;
  exprt lnot(const exprt &a) const;
  exprt equal(const exprt &a, const exprt &b) const
  {
    return fold(equal_exprt{a, b});
  }
  exprt rel(const exprt &a, const irep_idt &id, const exprt &b) const
  {
    return fold(binary_relation_exprt{a, id, b});
  }
  exprt plus(const exprt &a, const exprt &b) const
  {
    return fold(plus_exprt{a, b});
  }
  exprt minus(const exprt &a, const exprt &b) const
  {
    return fold(minus_exprt{a, b});
  }
  exprt mult(const exprt &a, const exprt &b) const
  {
    return fold(mult_exprt{a, b});
  }
  exprt div(const exprt &a, const exprt &b) const
  {
    return fold(div_exprt{a, b});
  }
  exprt mod(const exprt &a, const exprt &b) const
  {
    return fold(mod_exprt{a, b});
  }
  exprt max(const exprt &a, const exprt &b) const
  {
    return ite(rel(a, ID_ge, b), a, b);
  }
  exprt min(const exprt &a, const exprt &b) const
  {
    return ite(rel(a, ID_le, b), a, b);
  }
  exprt extract(const exprt &src, std::size_t lowest, std::size_t width) const
  {
    return fold(extractbits_exprt{src, lowest, unsignedbv_typet{width}});
  }
  exprt bit(const exprt &src, std::size_t index) const
  {
    return fold(extractbit_exprt{src, index});
  }
  exprt
  pow10(const exprt &index, std::size_t max_index, std::size_t width) const;
  std::pair<exprt, exprt> divide(
    const exprt &dividend,
    const exprt &divisor,
    std::size_t quotient_bits) const;
  exprt digits(const exprt &value) const;
  exprt
  pow5(const exprt &index, std::size_t max_index, std::size_t width) const;
  exprt bit_length(const exprt &value) const;
  exprt trailing_zeros(const exprt &value) const;
  exprt floor_scaled(const exprt &value, const mp_integer &factor) const;
  exprt shift_left(const exprt &value, const exprt &distance) const;
  std::pair<exprt, exprt>
  shift_right(const exprt &value, const exprt &distance) const;

  // the encoding
  unpackedt unpack(const exprt &src, const decimal_formatt &format) const;
  exprt pack(
    const exprt &sign,
    const exprt &coefficient,
    const exprt &exponent,
    const decimal_formatt &format,
    const typet &type) const;
  exprt infinity(const exprt &sign, const typet &type) const;
  exprt
  quiet_nan(const exprt &sign, const exprt &payload, const typet &type) const;
  exprt default_nan(const typet &type) const
  {
    return quiet_nan(false_exprt{}, u(0, 1), type);
  }
  exprt propagate_nan(
    const unpackedt &a,
    const unpackedt &b,
    const decimal_formatt &format,
    const typet &type) const;
  rounding_modet decode_rounding_mode(const exprt &rm) const;
  exprt round_and_pack(
    const exprt &sign,
    const exprt &coefficient,
    const exprt &exponent,
    const rounding_modet &rm,
    const exprt &min_drop,
    bool clamp,
    const typet &type) const;

  // the operations
  exprt add_sub(const ieee_float_op_exprt &expr) const;
  exprt multiply(const ieee_float_op_exprt &expr) const;
  exprt divide(const ieee_float_op_exprt &expr) const;
  exprt relation(const exprt &a, const irep_idt &id, const exprt &b) const;
  exprt classify(const unary_exprt &expr) const;
  exprt typecast(const floatbv_typecast_exprt &expr) const;
  exprt decimal_to_decimal(
    const exprt &src,
    const typet &dest_type,
    const rounding_modet &rm) const;
  exprt integer_to_decimal(
    const exprt &src,
    const typet &dest_type,
    const rounding_modet &rm) const;
  exprt decimal_to_integer(const exprt &src, const typet &dest_type) const;
  exprt decimal_to_integer_libgcc(
    const exprt &src,
    std::size_t width,
    bool is_signed) const;
  exprt binary_to_decimal_constant(
    const constant_exprt &src,
    const typet &dest_type,
    const exprt &rm) const;
  exprt decimal_to_binary_constant(
    const constant_exprt &src,
    const floatbv_typet &dest_type,
    const exprt &rm) const;
  binary_unpackedt
  unpack_binary(const exprt &src, const ieee_float_spect &spec) const;
  exprt pack_binary(
    const exprt &sign,
    const exprt &biased_exponent,
    const exprt &significand,
    const ieee_float_spect &spec,
    const floatbv_typet &type) const;
  exprt binary_to_decimal(
    const exprt &src,
    const typet &dest_type,
    const rounding_modet &rm) const;
  exprt decimal_to_binary(
    const exprt &src,
    const floatbv_typet &dest_type,
    const rounding_modet &rm) const;
};

exprt decimal_float_bvt::fold(exprt expr) const
{
  for(const auto &op : expr.operands())
  {
    if(!op.is_constant())
      return expr;
  }

  return simplify_expr(std::move(expr), ns);
}

exprt decimal_float_bvt::resize(const exprt &expr, std::size_t width) const
{
  const std::size_t old_width = to_bitvector_type(expr.type()).get_width();
  if(expr.type().id() == ID_unsignedbv && old_width == width)
    return expr;
  // zero extension or truncation
  return fold(typecast_exprt{expr, unsignedbv_typet{width}});
}

exprt decimal_float_bvt::to_exponent(const exprt &expr) const
{
  PRECONDITION(expr.type().id() == ID_unsignedbv);
  PRECONDITION(to_unsignedbv_type(expr.type()).get_width() < exponent_width);
  return fold(typecast_exprt{expr, exponent_type()});
}

exprt decimal_float_bvt::ite(const exprt &cond, const exprt &t, const exprt &f)
  const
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

exprt decimal_float_bvt::land(const exprt &a, const exprt &b) const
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

exprt decimal_float_bvt::lor(const exprt &a, const exprt &b) const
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

exprt decimal_float_bvt::lnot(const exprt &a) const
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

/// \return 10^\p index as an unsigned bit-vector of \p width bits, where
///   \p index is of exponent type and at most \p max_index (or larger, which
///   gives 10^\p max_index)
exprt decimal_float_bvt::pow10(
  const exprt &index,
  std::size_t max_index,
  std::size_t width) const
{
  PRECONDITION(bits_for(power(10, max_index)) <= width);

  exprt result = u(power(10, max_index), width);
  for(std::size_t i = max_index; i-- > 0;)
    result = ite(equal(index, e(i)), u(power(10, i), width), result);
  return result;
}

/// \return 5^\p index as an unsigned bit-vector of \p width bits, where
///   \p index is of exponent type and at most \p max_index (or larger, which
///   gives 5^\p max_index)
exprt decimal_float_bvt::pow5(
  const exprt &index,
  std::size_t max_index,
  std::size_t width) const
{
  PRECONDITION(bits_for(power(5, max_index)) <= width);

  exprt result = u(power(5, max_index), width);
  for(std::size_t i = max_index; i-- > 0;)
    result = ite(equal(index, e(i)), u(power(5, i), width), result);
  return result;
}

/// \return the number of bits of \p value, an unsigned bit-vector, without
///   leading zeros, as an expression of exponent type
exprt decimal_float_bvt::bit_length(const exprt &value) const
{
  const std::size_t width = to_unsignedbv_type(value.type()).get_width();
  exprt result = e(0);
  for(std::size_t i = 0; i < width; ++i)
    result = ite(bit(value, i), e(i + 1), result);
  return result;
}

/// \return the number of trailing zero bits of \p value, an unsigned
///   bit-vector, as an expression of exponent type (its width if it is zero)
exprt decimal_float_bvt::trailing_zeros(const exprt &value) const
{
  const std::size_t width = to_unsignedbv_type(value.type()).get_width();
  exprt result = e(width);
  for(std::size_t i = width; i-- > 0;)
    result = ite(bit(value, i), e(i), result);
  return result;
}

/// \return floor(\p value * \p factor / 2^32), for \p value of exponent
///   type, as an expression of exponent type
exprt decimal_float_bvt::floor_scaled(
  const exprt &value,
  const mp_integer &factor) const
{
  const signedbv_typet wide{64};
  const exprt product =
    mult(fold(typecast_exprt{value, wide}), from_integer(factor, wide));
  return fold(typecast_exprt{fold(ashr_exprt{product, 32}), exponent_type()});
}

/// \return \p value, an unsigned bit-vector, shifted left by \p distance
///   bits, a non-negative value of exponent type
exprt decimal_float_bvt::shift_left(const exprt &value, const exprt &distance)
  const
{
  return fold(shl_exprt{
    value, fold(typecast_exprt{distance, unsignedbv_typet{exponent_width}})});
}

/// \return \p value, an unsigned bit-vector, shifted right by \p distance
///   bits, a non-negative value of exponent type, and whether any of the bits
///   shifted out is set
std::pair<exprt, exprt>
decimal_float_bvt::shift_right(const exprt &value, const exprt &distance) const
{
  const exprt d =
    fold(typecast_exprt{distance, unsignedbv_typet{exponent_width}});
  const exprt shifted = fold(lshr_exprt{value, d});
  const exprt back = fold(shl_exprt{shifted, d});
  return {shifted, lnot(equal(back, value))};
}

/// Unsigned division of \p dividend by \p divisor, both of the same width, as
/// a restoring division with \p quotient_bits steps: the quotient must be
/// less than 2^\p quotient_bits. Unlike that of div_exprt and mod_exprt,
/// whose bit-blasting constrains a free quotient by a multiplication, the
/// result of this circuit follows from the operands by propagation, and it
/// is smaller if the quotient has fewer bits than the operands.
/// \return the quotient, of \p quotient_bits bits, and the remainder, of the
///   width of the operands
std::pair<exprt, exprt> decimal_float_bvt::divide(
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

/// \return the number of decimal digits of \p value, an unsigned
///   bit-vector, as an expression of exponent type; zero has no digits
exprt decimal_float_bvt::digits(const exprt &value) const
{
  const std::size_t width = to_unsignedbv_type(value.type()).get_width();
  const std::size_t n = max_digits(width);

  exprt result = e(0);
  for(std::size_t i = 1; i <= n; ++i)
    result = ite(rel(value, ID_ge, u(power(10, i - 1), width)), e(i), result);
  return result;
}

decimal_float_bvt::unpackedt
decimal_float_bvt::unpack(const exprt &src, const decimal_formatt &f) const
{
  const exprt bits = fold(typecast_exprt{src, unsignedbv_typet{f.width}});
  const std::size_t cb = f.small_coefficient_bits;
  const std::size_t cw = f.coefficient_width;

  unpackedt result;
  result.sign = bit(bits, f.width - 1);
  const exprt combination = extract(bits, f.width - 6, 5);
  result.is_nan = equal(combination, u(0x1f, 5));
  result.is_infinity = equal(combination, u(0x1e, 5));
  result.is_snan = land(result.is_nan, bit(bits, f.width - 7));

  // the two bits after the sign are 11: the exponent follows, and the
  // coefficient is 100 followed by the remaining bits
  const exprt large = equal(extract(bits, f.width - 3, 2), u(3, 2));
  const exprt biased_exponent = ite(
    large,
    extract(bits, cb - 2, f.exponent_bits),
    extract(bits, cb, f.exponent_bits));
  const exprt coefficient = ite(
    large,
    plus(u(power(2, cb), cw), resize(extract(bits, 0, cb - 2), cw)),
    resize(extract(bits, 0, cb), cw));

  // non-canonical coefficients denote zero (IEEE 754-2008 3.5.2)
  result.coefficient = ite(
    rel(coefficient, ID_lt, u(power(10, f.precision), cw)),
    coefficient,
    u(0, cw));
  result.exponent = minus(to_exponent(biased_exponent), e(f.bias));

  const exprt payload = extract(bits, 0, f.payload_bits);
  result.payload = ite(
    rel(payload, ID_lt, u(power(10, f.precision - 1), f.payload_bits)),
    payload,
    u(0, f.payload_bits));

  result.is_zero = land(
    lnot(lor(result.is_nan, result.is_infinity)),
    equal(result.coefficient, u(0, cw)));

  return result;
}

/// \return the encoding of a finite number with the given \p sign,
///   \p coefficient (less than 10^precision) and \p exponent (between q_min
///   and q_max)
exprt decimal_float_bvt::pack(
  const exprt &sign,
  const exprt &coefficient,
  const exprt &exponent,
  const decimal_formatt &f,
  const typet &type) const
{
  const std::size_t cb = f.small_coefficient_bits;
  const exprt c = resize(coefficient, f.coefficient_width);
  const exprt sign_bit = fold(typecast_exprt{sign, unsignedbv_typet{1}});
  const exprt biased_exponent = fold(typecast_exprt{
    plus(exponent, e(f.bias)), unsignedbv_typet{f.exponent_bits}});

  const unsignedbv_typet bits_type{f.width};
  const exprt small = fold(concatenation_exprt{
    {sign_bit, biased_exponent, extract(c, 0, cb)}, bits_type});

  exprt bits;
  if(bits_for(power(10, f.precision) - 1) <= cb)
    bits = small;
  else
  {
    const exprt large = fold(concatenation_exprt{
      {sign_bit, u(3, 2), biased_exponent, extract(c, 0, cb - 2)}, bits_type});
    bits =
      ite(rel(c, ID_lt, u(power(2, cb), f.coefficient_width)), small, large);
  }

  return fold(typecast_exprt{bits, type});
}

exprt decimal_float_bvt::infinity(const exprt &sign, const typet &type) const
{
  const std::size_t width = to_bv_type(type).get_width();
  return fold(typecast_exprt{
    fold(concatenation_exprt{
      {fold(typecast_exprt{sign, unsignedbv_typet{1}}),
       u(0x1e, 5),
       u(0, width - 6)},
      unsignedbv_typet{width}}),
    type});
}

exprt decimal_float_bvt::quiet_nan(
  const exprt &sign,
  const exprt &payload,
  const typet &type) const
{
  const decimal_formatt f{type};
  return fold(typecast_exprt{
    fold(concatenation_exprt{
      {fold(typecast_exprt{sign, unsignedbv_typet{1}}),
       u(0x3e, 6),
       u(0, f.width - 7 - f.payload_bits),
       resize(payload, f.payload_bits)},
      unsignedbv_typet{f.width}}),
    type});
}

/// \return the result of an operation with NaN operands: the first NaN
///   operand, quieted
exprt decimal_float_bvt::propagate_nan(
  const unpackedt &a,
  const unpackedt &b,
  const decimal_formatt &,
  const typet &type) const
{
  return ite(
    a.is_nan,
    quiet_nan(a.sign, a.payload, type),
    quiet_nan(b.sign, b.payload, type));
}

decimal_float_bvt::rounding_modet
decimal_float_bvt::decode_rounding_mode(const exprt &rm) const
{
  auto is = [this, &rm](ieee_floatt::rounding_modet mode)
  { return equal(rm, from_integer(mode, rm.type())); };

  rounding_modet result;
  result.downward = is(ieee_floatt::ROUND_TO_MINUS_INF);
  result.upward = is(ieee_floatt::ROUND_TO_PLUS_INF);
  result.toward_zero = is(ieee_floatt::ROUND_TO_ZERO);
  result.to_away = is(ieee_floatt::ROUND_TO_AWAY);
  result.to_even = lnot(lor(
    lor(result.downward, result.upward),
    lor(result.toward_zero, result.to_away)));
  return result;
}

/// Round the number (-1)^\p sign * \p coefficient * 10^\p exponent to the
/// format of \p type and encode it.
///
/// Digits are removed from \p coefficient if it has more than the precision,
/// if the exponent is below q_min, or to remove \p min_drop (trailing zero)
/// digits. If the number is not exact (not representable with the digits of
/// \p coefficient), \p coefficient must have more digits than the precision,
/// and its last digit must not be zero, so that rounding is decided
/// correctly.
/// \param sign: Boolean
/// \param coefficient: unsigned bit-vector
/// \param exponent: of exponent type
/// \param rm: rounding mode
/// \param min_drop: of exponent type, the number of trailing zeros of
///   \p coefficient to remove at least
/// \param clamp: if the exponent after rounding exceeds q_max, pad the
///   coefficient with zeros where the precision allows, rather than report
///   an overflow; not needed when the result can only exceed q_max if the
///   coefficient has the full precision
/// \param type: the decimal floating-point type of the result
exprt decimal_float_bvt::round_and_pack(
  const exprt &sign,
  const exprt &coefficient,
  const exprt &exponent,
  const rounding_modet &rm,
  const exprt &min_drop,
  bool clamp,
  const typet &type) const
{
  const decimal_formatt f{type};
  const std::size_t width = to_unsignedbv_type(coefficient.type()).get_width();
  const std::size_t n_max = max_digits(width);
  const std::size_t cw = f.coefficient_width;

  // the number of digits to remove
  const exprt n = digits(coefficient);
  const exprt drop = max(
    max(minus(n, e(f.precision)), minus(e(f.q_min), exponent)),
    max(min_drop, e(0)));
  // removing more digits than there are gives the same result
  const exprt drop_capped = min(drop, e(n_max + 1));

  const std::size_t wide = std::max(width, bits_for(power(10, n_max + 1)));
  const exprt c = resize(coefficient, wide);
  const exprt divisor = pow10(drop_capped, n_max + 1, wide);
  // the quotient has at most precision digits
  const auto [quotient, remainder] =
    divide(c, divisor, bits_for(power(10, f.precision) - 1));
  const exprt half = fold(lshr_exprt{divisor, 1});

  const exprt inexact = lnot(equal(remainder, u(0, wide)));
  const exprt above_half = rel(remainder, ID_gt, half);
  const exprt at_half = land(inexact, equal(remainder, half));
  const exprt odd = bit(quotient, 0);
  const exprt round_up = lor(
    lor(
      land(rm.to_even, lor(above_half, land(at_half, odd))),
      land(rm.to_away, lor(above_half, at_half))),
    lor(
      land(rm.upward, land(inexact, lnot(sign))),
      land(rm.downward, land(inexact, sign))));

  // the quotient has at most precision digits
  const exprt rounded =
    plus(resize(quotient, cw), ite(round_up, u(1, cw), u(0, cw)));
  const exprt rounded_exponent = plus(exponent, drop);

  // rounding up 99...9 gives 10^precision
  const exprt carry = equal(rounded, u(power(10, f.precision), cw));
  const exprt result_coefficient =
    ite(carry, u(power(10, f.precision - 1), cw), rounded);
  const exprt result_exponent =
    ite(carry, plus(rounded_exponent, e(1)), rounded_exponent);

  const exprt is_zero = equal(result_coefficient, u(0, cw));
  const exprt too_large = rel(result_exponent, ID_gt, e(f.q_max));

  exprt clamped_coefficient = u(0, cw);
  exprt overflow = land(too_large, lnot(is_zero));
  if(clamp)
  {
    // pad with zeros if the precision allows
    const exprt padding = minus(result_exponent, e(f.q_max));
    const exprt can_pad =
      rel(plus(digits(result_coefficient), padding), ID_le, e(f.precision));
    const exprt padded = mult(
      result_coefficient,
      pow10(min(padding, e(f.precision - 1)), f.precision - 1, cw));
    clamped_coefficient = ite(is_zero, u(0, cw), padded);
    overflow = land(overflow, lnot(can_pad));
  }

  const exprt finite = pack(
    sign,
    ite(too_large, clamped_coefficient, result_coefficient),
    ite(too_large, e(f.q_max), result_exponent),
    f,
    type);

  // overflow gives infinity or the largest finite number, by rounding mode
  const exprt to_infinity = lor(
    lor(rm.to_even, rm.to_away),
    lor(land(rm.upward, lnot(sign)), land(rm.downward, sign)));
  const exprt largest =
    pack(sign, u(power(10, f.precision) - 1, cw), e(f.q_max), f, type);

  return ite(overflow, ite(to_infinity, infinity(sign, type), largest), finite);
}

exprt decimal_float_bvt::add_sub(const ieee_float_op_exprt &expr) const
{
  const typet &type = expr.type();
  const decimal_formatt f{type};
  const std::size_t p = f.precision;
  const std::size_t cw = f.coefficient_width;
  const rounding_modet rm = decode_rounding_mode(expr.rounding_mode());

  const unpackedt a = unpack(expr.lhs(), f);
  // a NaN operand keeps its sign
  const unpackedt b_operand = unpack(expr.rhs(), f);
  unpackedt b = b_operand;
  if(expr.id() == ID_floatbv_minus)
    b.sign = lnot(b.sign);

  // align the operand with the larger exponent, x, to the other one, y: shift
  // its coefficient left by k digits, to at most p + 2 digits, and that of y
  // right by the remaining r digits, keeping a sticky digit
  const exprt swap = rel(b.exponent, ID_gt, a.exponent);
  const exprt x_sign = ite(swap, b.sign, a.sign);
  const exprt x_coefficient = ite(swap, b.coefficient, a.coefficient);
  const exprt x_exponent = ite(swap, b.exponent, a.exponent);
  const exprt y_sign = ite(swap, a.sign, b.sign);
  const exprt y_coefficient = ite(swap, a.coefficient, b.coefficient);
  const exprt y_exponent = ite(swap, a.exponent, b.exponent);

  const exprt difference = minus(x_exponent, y_exponent);
  const exprt x_is_zero = equal(x_coefficient, u(0, cw));
  // if x is zero, the result is exactly y, with y's exponent
  const exprt k = ite(
    x_is_zero,
    difference,
    min(difference, minus(e(p + 2), digits(x_coefficient))));
  const exprt r = min(minus(difference, k), e(p + 1));

  // the aligned sum has at most p + 4 digits
  const std::size_t wide = bits_for(power(10, p + 4));
  const exprt x_aligned =
    mult(resize(x_coefficient, wide), pow10(min(k, e(p + 2)), p + 2, wide));
  const std::size_t y_width = std::max(cw, bits_for(power(10, p + 1)));
  const exprt y_divisor = pow10(r, p + 1, y_width);
  const exprt y_wide = resize(y_coefficient, y_width);
  const auto [y_quotient, y_remainder] =
    divide(y_wide, y_divisor, bits_for(power(10, p) - 1));
  const exprt y_aligned = resize(y_quotient, wide);
  const exprt sticky = lnot(equal(y_remainder, u(0, y_width)));
  const exprt sticky_digit = ite(sticky, u(1, wide), u(0, wide));

  // with a sticky digit, x_aligned > y_aligned + 1
  const exprt subtract = lnot(equal(x_sign, y_sign));
  const exprt x_ge_y = rel(x_aligned, ID_ge, y_aligned);
  const exprt sum = ite(
    subtract,
    ite(
      x_ge_y,
      minus(minus(x_aligned, y_aligned), sticky_digit),
      minus(y_aligned, x_aligned)),
    plus(x_aligned, y_aligned));
  const exprt sum_sign = ite(land(subtract, lnot(x_ge_y)), y_sign, x_sign);

  // an exact zero is positive, except when rounding downward, unless both
  // operands are zeros of the same sign
  const exprt exact_zero = land(equal(sum, u(0, wide)), lnot(sticky));
  const exprt sign = ite(land(exact_zero, subtract), rm.downward, sum_sign);

  const exprt coefficient =
    ite(sticky, plus(mult(sum, u(10, wide)), u(1, wide)), sum);
  const exprt exponent =
    ite(sticky, minus(minus(x_exponent, k), e(1)), minus(x_exponent, k));

  const exprt finite =
    round_and_pack(sign, coefficient, exponent, rm, e(0), false, type);

  // infinities and NaNs
  const exprt invalid =
    land(land(a.is_infinity, b.is_infinity), lnot(equal(a.sign, b.sign)));
  return ite(
    lor(a.is_nan, b.is_nan),
    propagate_nan(a, b_operand, f, type),
    ite(
      invalid,
      default_nan(type),
      ite(
        a.is_infinity,
        infinity(a.sign, type),
        ite(b.is_infinity, infinity(b.sign, type), finite))));
}

exprt decimal_float_bvt::multiply(const ieee_float_op_exprt &expr) const
{
  const typet &type = expr.type();
  const decimal_formatt f{type};
  const rounding_modet rm = decode_rounding_mode(expr.rounding_mode());

  const unpackedt a = unpack(expr.lhs(), f);
  const unpackedt b = unpack(expr.rhs(), f);
  const exprt sign = lnot(equal(a.sign, b.sign));

  const std::size_t wide = bits_for(power(10, 2 * f.precision));
  const exprt product =
    mult(resize(a.coefficient, wide), resize(b.coefficient, wide));
  const exprt finite = round_and_pack(
    sign, product, plus(a.exponent, b.exponent), rm, e(0), true, type);

  const exprt invalid =
    lor(land(a.is_infinity, b.is_zero), land(b.is_infinity, a.is_zero));
  return ite(
    lor(a.is_nan, b.is_nan),
    propagate_nan(a, b, f, type),
    ite(
      invalid,
      default_nan(type),
      ite(lor(a.is_infinity, b.is_infinity), infinity(sign, type), finite)));
}

exprt decimal_float_bvt::divide(const ieee_float_op_exprt &expr) const
{
  const typet &type = expr.type();
  const decimal_formatt f{type};
  const std::size_t p = f.precision;
  const std::size_t cw = f.coefficient_width;
  const rounding_modet rm = decode_rounding_mode(expr.rounding_mode());

  const unpackedt a = unpack(expr.lhs(), f);
  const unpackedt b = unpack(expr.rhs(), f);
  const exprt sign = lnot(equal(a.sign, b.sign));
  const exprt preferred_exponent = minus(a.exponent, b.exponent);

  // the quotient of a * 10^j by b, for j such that it has p + 1 or p + 2
  // digits: 2 <= j <= 2p
  const exprt b_is_zero = equal(b.coefficient, u(0, cw));
  const exprt j =
    plus(minus(digits(b.coefficient), digits(a.coefficient)), e(p + 1));
  const exprt j_capped = max(min(j, e(2 * p)), e(0));
  const std::size_t wide = bits_for(power(10, 2 * p + 1));
  const exprt dividend =
    mult(resize(a.coefficient, wide), pow10(j_capped, 2 * p, wide));
  // avoid a division by zero, whose result does not matter
  const exprt divisor = ite(b_is_zero, u(1, wide), resize(b.coefficient, wide));
  // the quotient has p + 1 or p + 2 digits
  const auto [quotient, quotient_remainder] =
    divide(dividend, divisor, bits_for(power(10, p + 2)));
  const exprt exact = equal(quotient_remainder, u(0, wide));

  // An exact quotient has the exponent closest to the preferred one: remove
  // the trailing zeros that a * 10^j has beyond the smallest j' such that b
  // divides a * 10^j'. Find j' from the remainders of a * 10^i by b.
  const std::size_t rw = cw + 4;
  const exprt b_r = resize(ite(b_is_zero, u(1, cw), b.coefficient), rw);
  exprt remainder =
    resize(divide(a.coefficient, resize(b_r, cw), cw).second, rw);
  std::vector<exprt> remainder_is_zero;
  remainder_is_zero.push_back(equal(remainder, u(0, rw)));
  for(std::size_t i = 1; i <= 2 * p; ++i)
  {
    // 10 * remainder < 16 * b
    remainder = mult(remainder, u(10, rw));
    for(std::size_t m : {8, 4, 2, 1})
    {
      const exprt multiple = mult(b_r, u(m, rw));
      remainder = ite(
        rel(remainder, ID_ge, multiple), minus(remainder, multiple), remainder);
    }
    remainder_is_zero.push_back(equal(remainder, u(0, rw)));
  }
  exprt smallest_j = e(2 * p);
  for(std::size_t i = 2 * p; i-- > 0;)
    smallest_j = ite(remainder_is_zero[i], e(i), smallest_j);
  const exprt min_drop = ite(exact, minus(j_capped, smallest_j), e(0));

  // otherwise, append a sticky digit
  const std::size_t narrow = bits_for(power(10, p + 3));
  const exprt q = resize(quotient, narrow);
  const exprt coefficient =
    ite(exact, q, plus(mult(q, u(10, narrow)), u(1, narrow)));
  const exprt exponent = ite(
    exact,
    minus(preferred_exponent, j_capped),
    minus(minus(preferred_exponent, j_capped), e(1)));
  const exprt finite =
    round_and_pack(sign, coefficient, exponent, rm, min_drop, true, type);

  // a zero dividend gives zero with the preferred exponent
  const exprt zero =
    round_and_pack(sign, u(0, cw), preferred_exponent, rm, e(0), true, type);

  const exprt invalid =
    lor(land(a.is_infinity, b.is_infinity), land(a.is_zero, b.is_zero));
  return ite(
    lor(a.is_nan, b.is_nan),
    propagate_nan(a, b, f, type),
    ite(
      invalid,
      default_nan(type),
      ite(
        a.is_infinity,
        infinity(sign, type),
        ite(
          b.is_infinity,
          pack(sign, u(0, cw), e(f.q_min), f, type),
          ite(
            b.is_zero, infinity(sign, type), ite(a.is_zero, zero, finite))))));
}

exprt decimal_float_bvt::relation(
  const exprt &lhs,
  const irep_idt &id,
  const exprt &rhs) const
{
  if(id == ID_gt)
    return relation(rhs, ID_lt, lhs);
  else if(id == ID_ge)
    return relation(rhs, ID_le, lhs);

  const decimal_formatt f{lhs.type()};
  const std::size_t p = f.precision;
  const std::size_t cw = f.coefficient_width;
  const unpackedt a = unpack(lhs, f);
  const unpackedt b = unpack(rhs, f);

  const exprt unordered = lor(a.is_nan, b.is_nan);
  const exprt both_zero = land(a.is_zero, b.is_zero);

  // compare the magnitudes of finite non-zero numbers by their adjusted
  // exponents, and, if these are equal, by their coefficients aligned to the
  // larger exponent, which then have the same number of digits
  const exprt a_digits = digits(a.coefficient);
  const exprt b_digits = digits(b.coefficient);
  const exprt a_adjusted = plus(a.exponent, a_digits);
  const exprt b_adjusted = plus(b.exponent, b_digits);
  const exprt a_larger_exponent = rel(a.exponent, ID_ge, b.exponent);
  const exprt shift = ite(
    a_larger_exponent,
    minus(a.exponent, b.exponent),
    minus(b.exponent, a.exponent));
  const exprt shifted = mult(
    ite(a_larger_exponent, a.coefficient, b.coefficient),
    pow10(min(shift, e(p - 1)), p - 1, cw));
  const exprt a_aligned = ite(a_larger_exponent, shifted, a.coefficient);
  const exprt b_aligned = ite(a_larger_exponent, b.coefficient, shifted);

  const exprt finite_less = ite(
    a.is_zero,
    lnot(b.is_zero),
    land(
      lnot(b.is_zero),
      lor(
        rel(a_adjusted, ID_lt, b_adjusted),
        land(
          equal(a_adjusted, b_adjusted), rel(a_aligned, ID_lt, b_aligned)))));
  const exprt finite_equal = lor(
    both_zero,
    land(
      land(lnot(a.is_zero), lnot(b.is_zero)),
      land(equal(a_adjusted, b_adjusted), equal(a_aligned, b_aligned))));

  const exprt magnitude_less = ite(
    a.is_infinity,
    false_exprt{},
    ite(b.is_infinity, true_exprt{}, finite_less));
  const exprt magnitude_equal = ite(
    lor(a.is_infinity, b.is_infinity),
    land(a.is_infinity, b.is_infinity),
    finite_equal);
  const exprt magnitude_greater = lnot(lor(magnitude_less, magnitude_equal));

  const exprt equal_result = land(
    lnot(unordered),
    lor(both_zero, land(equal(a.sign, b.sign), magnitude_equal)));
  const exprt less_result = land(
    land(lnot(unordered), lnot(both_zero)),
    ite(
      equal(a.sign, b.sign),
      ite(a.sign, magnitude_greater, magnitude_less),
      a.sign));

  if(id == ID_ieee_float_equal)
    return equal_result;
  else if(id == ID_ieee_float_notequal)
    return lnot(equal_result);
  else if(id == ID_lt)
    return less_result;
  else if(id == ID_le)
    return lor(less_result, equal_result);
  else
    UNREACHABLE;
}

exprt decimal_float_bvt::classify(const unary_exprt &expr) const
{
  const decimal_formatt f{expr.op().type()};
  const unpackedt a = unpack(expr.op(), f);
  const exprt finite = lnot(lor(a.is_nan, a.is_infinity));

  if(expr.id() == ID_isnan)
    return a.is_nan;
  else if(expr.id() == ID_isinf)
    return a.is_infinity;
  else if(expr.id() == ID_isfinite)
    return finite;
  else if(expr.id() == ID_isnormal)
  {
    // the adjusted exponent is at least 1 - emax
    return land(
      land(finite, lnot(a.is_zero)),
      rel(plus(a.exponent, digits(a.coefficient)), ID_gt, e(1 - f.emax)));
  }
  else
    UNREACHABLE;
}

exprt decimal_float_bvt::decimal_to_decimal(
  const exprt &src,
  const typet &dest_type,
  const rounding_modet &rm) const
{
  const decimal_formatt from{src.type()};
  const decimal_formatt to{dest_type};
  const unpackedt a = unpack(src, from);

  exprt finite;
  exprt payload;
  if(to.precision >= from.precision)
  {
    // exact
    finite = pack(a.sign, a.coefficient, a.exponent, to, dest_type);
    payload = mult(
      resize(a.payload, to.payload_bits),
      u(power(10, to.precision - from.precision), to.payload_bits));
  }
  else
  {
    finite = round_and_pack(
      a.sign, a.coefficient, a.exponent, rm, e(0), true, dest_type);
    payload = resize(
      divide(
        a.payload,
        u(power(10, from.precision - to.precision), from.payload_bits),
        to.payload_bits)
        .first,
      to.payload_bits);
  }

  return ite(
    a.is_nan,
    quiet_nan(a.sign, payload, dest_type),
    ite(a.is_infinity, infinity(a.sign, dest_type), finite));
}

exprt decimal_float_bvt::integer_to_decimal(
  const exprt &src,
  const typet &dest_type,
  const rounding_modet &rm) const
{
  const decimal_formatt f{dest_type};
  const typet &src_type = src.type();

  if(src_type.id() == ID_bool)
    return integer_to_decimal(
      fold(typecast_exprt{src, unsignedbv_typet{1}}), dest_type, rm);
  else if(src_type.id() == ID_c_bool || src_type.id() == ID_c_bit_field)
  {
    const std::size_t width = to_bitvector_type(src_type).get_width();
    const bool is_signed =
      src_type.id() == ID_c_bit_field &&
      to_c_bit_field_type(src_type).underlying_type().id() == ID_signedbv;
    if(is_signed)
      return integer_to_decimal(
        fold(typecast_exprt{src, signedbv_typet{width}}), dest_type, rm);
    else
      return integer_to_decimal(
        fold(typecast_exprt{src, unsignedbv_typet{width}}), dest_type, rm);
  }

  PRECONDITION(src_type.id() == ID_signedbv || src_type.id() == ID_unsignedbv);
  const std::size_t width = to_bitvector_type(src_type).get_width();
  const bool is_signed = src_type.id() == ID_signedbv;

  // the magnitude, of width + 1 bits to hold -(-2^(width-1))
  const exprt sign = is_signed ? rel(src, ID_lt, from_integer(0, src_type))
                               : static_cast<exprt>(false_exprt{});
  const exprt extended = fold(typecast_exprt{
    src,
    is_signed ? static_cast<typet>(signedbv_typet{width + 1})
              : static_cast<typet>(unsignedbv_typet{width + 1})});
  const exprt magnitude = fold(typecast_exprt{
    ite(sign, fold(unary_minus_exprt{extended}), extended),
    unsignedbv_typet{width + 1}});

  if(max_digits(width + 1) <= f.precision)
    return pack(sign, magnitude, e(0), f, dest_type);
  else
    return round_and_pack(sign, magnitude, e(0), rm, e(0), false, dest_type);
}

/// Convert \p src, of decimal type, to an integer of \p width bits, as
/// libgcc's __bid_fix* functions do: the value is truncated toward zero;
/// NaNs and values out of range give INT_MIN (signed) and 0 (unsigned) for 32
/// and 64 bits, and saturate for 128 bits, also for NaNs, by their sign.
/// libgcc's conversions to 32- and 64-bit unsigned types also give 0 for
/// 2^31 and 2^63, respectively; this function gives the correct value.
exprt decimal_float_bvt::decimal_to_integer_libgcc(
  const exprt &src,
  std::size_t width,
  bool is_signed) const
{
  const decimal_formatt f{src.type()};
  const std::size_t p = f.precision;
  const unpackedt a = unpack(src, f);

  // the magnitude of the truncated value, if it has at most max_digits(width)
  // digits
  const std::size_t n = max_digits(width);
  const std::size_t wide =
    std::max(bits_for(power(10, n)), f.coefficient_width) + 1;
  const exprt c = resize(a.coefficient, wide);
  const exprt n_digits = plus(digits(a.coefficient), a.exponent);
  const exprt too_many_digits =
    land(lnot(a.is_zero), rel(n_digits, ID_gt, e(n)));
  const exprt non_negative = rel(a.exponent, ID_ge, e(0));
  const exprt magnitude = ite(
    non_negative,
    mult(c, pow10(min(a.exponent, e(n)), n, wide)),
    resize(
      divide(
        c,
        pow10(min(minus(e(0), a.exponent), e(p)), p, wide),
        bits_for(power(10, p) - 1))
        .first,
      wide));

  const mp_integer max_magnitude =
    is_signed ? power(2, width - 1) : power(2, width) - 1;
  const exprt in_range = land(
    land(lnot(lor(a.is_nan, a.is_infinity)), lnot(too_many_digits)),
    is_signed ? lor(
                  rel(magnitude, ID_lt, u(max_magnitude, wide)),
                  land(a.sign, equal(magnitude, u(max_magnitude, wide))))
              : land(
                  rel(magnitude, ID_le, u(max_magnitude, wide)),
                  lor(lnot(a.sign), equal(magnitude, u(0, wide)))));

  const typet result_type = is_signed
                              ? static_cast<typet>(signedbv_typet{width})
                              : static_cast<typet>(unsignedbv_typet{width});
  const exprt truncated = fold(typecast_exprt{magnitude, result_type});
  const exprt value =
    ite(a.sign, fold(unary_minus_exprt{truncated}), truncated);

  exprt out_of_range;
  if(width == 128)
  {
    // saturate; NaNs give the maximum or minimum, by their sign
    const exprt maximum = is_signed
                            ? from_integer(power(2, 127) - 1, result_type)
                            : from_integer(power(2, 128) - 1, result_type);
    const exprt minimum = is_signed ? from_integer(-power(2, 127), result_type)
                                    : from_integer(0, result_type);
    out_of_range = ite(a.sign, minimum, maximum);
  }
  else
  {
    out_of_range = is_signed ? from_integer(-power(2, width - 1), result_type)
                             : from_integer(0, result_type);
  }

  return ite(in_range, value, out_of_range);
}

exprt decimal_float_bvt::decimal_to_integer(
  const exprt &src,
  const typet &dest_type) const
{
  if(dest_type.id() == ID_bool)
  {
    const decimal_formatt f{src.type()};
    return lnot(unpack(src, f).is_zero);
  }
  else if(dest_type.id() == ID_c_bool)
  {
    const decimal_formatt f{src.type()};
    return fold(typecast_exprt{lnot(unpack(src, f).is_zero), dest_type});
  }

  const std::size_t width = to_bitvector_type(dest_type).get_width();
  bool is_signed;
  if(dest_type.id() == ID_c_bit_field)
  {
    is_signed =
      to_c_bit_field_type(dest_type).underlying_type().id() == ID_signedbv;
  }
  else
  {
    PRECONDITION(
      dest_type.id() == ID_signedbv || dest_type.id() == ID_unsignedbv);
    is_signed = dest_type.id() == ID_signedbv;
  }

  // GCC converts to 32, 64 or 128 bits with libgcc, and then to the
  // destination type
  const std::size_t libgcc_width = width <= 32 ? 32 : width <= 64 ? 64 : 128;
  const exprt result = decimal_to_integer_libgcc(src, libgcc_width, is_signed);
  return fold(typecast_exprt{result, dest_type});
}

/// \return \p src, a constant of a binary floating-point type, converted to
///   \p dest_type, a decimal type, correctly rounded according to the
///   rounding mode \p rm; \p src is decoded as binary_to_decimal() decodes
///   it
exprt decimal_float_bvt::binary_to_decimal_constant(
  const constant_exprt &src,
  const typet &dest_type,
  const exprt &rm) const
{
  const decimal_formatt f{dest_type};
  const ieee_float_spect spec{to_floatbv_type(src.type())};
  const binary_unpackedt value = unpack_binary(src, spec);
  const rounding_modet rounding = decode_rounding_mode(rm);
  const exprt &sign = value.sign;

  if(value.is_nan.is_true())
  {
    // libgcc keeps the sign and aligns the most significant bits of the
    // payloads (the trailing significand without the quiet bit)
    const std::size_t payload_bits = spec.f - 1;
    const mp_integer payload =
      numeric_cast_v<mp_integer>(to_constant_expr(value.payload));
    mp_integer result = f.payload_bits >= payload_bits
                          ? payload * power(2, f.payload_bits - payload_bits)
                          : payload / power(2, payload_bits - f.payload_bits);
    if(result >= power(10, f.precision - 1))
      result = 0;
    return quiet_nan(sign, u(result, f.payload_bits), dest_type);
  }

  if(value.is_infinity.is_true())
    return infinity(sign, dest_type);
  if(value.is_zero.is_true())
    return pack(sign, u(0, 1), e(0), f, dest_type);

  // the value is fraction * 2^exponent, exactly
  const mp_integer fraction =
    numeric_cast_v<mp_integer>(to_constant_expr(value.significand));
  const mp_integer exponent =
    numeric_cast_v<mp_integer>(to_constant_expr(value.exponent));

  // a decimal coefficient with at least p + 1 digits and a sticky digit
  mp_integer numerator = fraction, denominator = 1;
  if(exponent >= 0)
    numerator *= power(2, exponent);
  else
    denominator *= power(2, -exponent);
  // choose q such that numerator / denominator / 10^q has p + 1 or more
  // digits
  mp_integer q = 0;
  while(numerator / denominator >= power(10, f.precision + 2))
  {
    denominator *= 10;
    ++q;
  }
  while(numerator / denominator < power(10, f.precision + 1))
  {
    numerator *= 10;
    --q;
  }
  mp_integer coefficient = numerator / denominator;
  if(numerator % denominator != 0)
  {
    coefficient = coefficient * 10 + 1;
    --q;
  }
  else
  {
    // an exact result has the exponent closest to 0 (as libgcc does)
    while(q < 0 && coefficient % 10 == 0)
    {
      coefficient /= 10;
      ++q;
    }
  }

  const std::size_t width = bits_for(coefficient);
  return round_and_pack(
    sign, u(coefficient, width), e(q), rounding, e(0), true, dest_type);
}

/// \return \p src, a constant of decimal type, converted to the binary
///   floating-point type \p dest_type, correctly rounded according to the
///   (decimal) rounding mode \p rm, which libgcc uses for these conversions;
///   the result is encoded as decimal_to_binary() encodes it
exprt decimal_float_bvt::decimal_to_binary_constant(
  const constant_exprt &src,
  const floatbv_typet &dest_type,
  const exprt &rm) const
{
  const decimal_formatt f{src.type()};
  const unpackedt a = unpack(src, f);
  const ieee_float_spect spec{dest_type};
  const auto rounding_mode = numeric_cast<mp_integer>(rm);
  CHECK_RETURN(rounding_mode.has_value());
  const ieee_floatt::rounding_modet mode =
    *rounding_mode >= 1 && *rounding_mode <= 4
      ? static_cast<ieee_floatt::rounding_modet>(
          numeric_cast_v<int>(*rounding_mode))
      : ieee_floatt::ROUND_TO_EVEN;
  ieee_floatt result{spec, mode};

  // the significands have P bits, the leading one is the integer bit
  const std::size_t precision = spec.f + 1;
  const mp_integer exponent_ones = power(2, spec.e) - 1;
  auto encode = [&](const mp_integer &biased, const mp_integer &significand)
  {
    return pack_binary(
      a.sign, e(biased), u(significand, precision), spec, dest_type);
  };

  const bool sign = a.sign.is_true();
  if(a.is_nan.is_true())
  {
    // libgcc keeps the sign and aligns the most significant bits of the
    // payloads (the trailing significand without the quiet bit); the integer
    // bit and the quiet bit are set
    const std::size_t payload_bits = spec.f - 1;
    const mp_integer payload =
      numeric_cast_v<mp_integer>(to_constant_expr(a.payload));
    const mp_integer binary_payload =
      payload_bits >= f.payload_bits
        ? payload * power(2, payload_bits - f.payload_bits)
        : payload / power(2, f.payload_bits - payload_bits);
    return encode(
      exponent_ones,
      power(2, precision - 1) + power(2, spec.f - 1) + binary_payload);
  }
  else if(a.is_infinity.is_true())
    return encode(exponent_ones, power(2, precision - 1));

  const mp_integer coefficient =
    numeric_cast_v<mp_integer>(to_constant_expr(a.coefficient));
  const mp_integer exponent =
    numeric_cast_v<mp_integer>(to_constant_expr(a.exponent));

  if(coefficient == 0)
    return encode(0, 0);

  // a binary fraction with at least f + 3 bits and a sticky bit, times a
  // power of two
  mp_integer numerator = coefficient, denominator = 1;
  if(exponent >= 0)
    numerator *= power(10, exponent);
  else
    denominator *= power(10, -exponent);
  mp_integer binary_exponent = 0;
  const mp_integer lower = power(2, spec.f + 3);
  while(numerator / denominator >= 2 * lower)
  {
    denominator *= 2;
    ++binary_exponent;
  }
  while(numerator / denominator < lower)
  {
    numerator *= 2;
    --binary_exponent;
  }
  mp_integer fraction = numerator / denominator;
  if(numerator % denominator != 0)
  {
    fraction = fraction * 2 + 1;
    --binary_exponent;
  }

  result.build(sign ? -fraction : fraction, binary_exponent);
  if(result.is_infinity())
    return encode(exponent_ones, power(2, precision - 1));
  // a normal number has the integer bit, and a subnormal one the biased
  // exponent 0
  const mp_integer &significand = result.get_fraction();
  return encode(
    significand >= power(2, spec.f) ? result.get_exponent() + spec.bias() : 0,
    significand);
}

/// Whether the conversions between the binary format \p spec and the decimal
/// format \p f of non-constant operands have circuits: all but those between
/// _Decimal128 and binary formats with more than 11 exponent bits (binary128,
/// x87 extended), for which the tables of powers of 5 would be too large, and
/// those with binary formats whose exponents do not fit the exponent type.
static bool
has_conversion_circuit(const ieee_float_spect &spec, const decimal_formatt &f)
{
  if(spec.e > 20)
    return false;
  return f.width != 128 || (!spec.x86_extended && spec.e <= 11);
}

/// The largest absolute value of the exponent q of a number of the decimal
/// format \p f that a conversion to the binary format \p spec computes with:
/// the exponents of the format, but no more than those beyond which the
/// result certainly overflows or is less than the smallest subnormal number.
static std::size_t
decimal_to_binary_max_q(const ieee_float_spect &spec, const decimal_formatt &f)
{
  // the binary exponents range over about +-(2^(e-1) + f), which are
  // log10(2) ~ 0.30103 as many decimal ones; add the precision and slack
  const mp_integer binary =
    (power(2, spec.e - 1) + spec.f + 2) * 30103 / 100000 + 2 * f.precision + 4;
  const mp_integer decimal = std::max(-f.q_min, f.q_max);
  return numeric_cast_v<std::size_t>(std::min(binary, decimal));
}

/// \return the decoded number \p src, of the binary floating-point format
///   \p spec: an IEEE 754 binary format, or the x87 extended format, whose
///   integer bit is explicit (and which may be stored with padding above the
///   sign bit). The encodings of the x87 format that IEEE 754 formats do not
///   have are interpreted as libgcc's conversions to decimal types do:
///   pseudo-infinities and pseudo-NaNs (integer bit clear) are infinities and
///   NaNs, and the other encodings with a clear integer bit (pseudo-denormals,
///   unnormals, pseudo-zeros) have the value of their significand.
decimal_float_bvt::binary_unpackedt decimal_float_bvt::unpack_binary(
  const exprt &src,
  const ieee_float_spect &spec) const
{
  const std::size_t width = to_floatbv_type(src.type()).get_width();
  const std::size_t integer_bit = spec.x86_extended ? 1 : 0;
  const mp_integer bias = power(2, spec.e - 1) - 1;
  // the bits of a constant are taken as they are: the simplifier converts
  // floatbv constants to bv ones via ieee_floatt, which loses NaN payloads
  const exprt bits =
    src.is_constant()
      ? static_cast<exprt>(constant_exprt{
          to_constant_expr(src).get_value(), unsignedbv_typet{width}})
      : fold(typecast_exprt{
          fold(typecast_exprt{src, bv_typet{width}}), unsignedbv_typet{width}});
  const exprt biased_exponent = extract(bits, spec.f + integer_bit, spec.e);
  const exprt fraction = extract(bits, 0, spec.f);
  const exprt exponent_zero = equal(biased_exponent, u(0, spec.e));
  const exprt exponent_ones =
    equal(biased_exponent, u(power(2, spec.e) - 1, spec.e));
  const exprt fraction_zero = equal(fraction, u(0, spec.f));

  binary_unpackedt result;
  result.sign = bit(bits, spec.f + integer_bit + spec.e);
  result.is_nan = land(exponent_ones, lnot(fraction_zero));
  result.is_infinity = land(exponent_ones, fraction_zero);

  // the value is m * 2^t
  const std::size_t mw = spec.f + 1;
  if(spec.x86_extended)
    result.significand = extract(bits, 0, mw);
  else
  {
    result.significand = ite(
      exponent_zero,
      resize(fraction, mw),
      plus(resize(fraction, mw), u(power(2, spec.f), mw)));
  }
  result.exponent = minus(
    ite(exponent_zero, e(1), to_exponent(biased_exponent)), e(bias + spec.f));
  result.is_zero =
    land(lnot(exponent_ones), equal(result.significand, u(0, mw)));
  result.payload = extract(bits, 0, spec.f - 1);

  return result;
}

/// \return the number of type \p type, of the binary floating-point format
///   \p spec, with the given \p sign (Boolean), \p biased_exponent (of
///   exponent type) and \p significand (unsigned), of which the f bits of
///   the trailing significand are used, and, for the x87 extended format,
///   also the integer bit; padding bits are zero
exprt decimal_float_bvt::pack_binary(
  const exprt &sign,
  const exprt &biased_exponent,
  const exprt &significand,
  const ieee_float_spect &spec,
  const floatbv_typet &type) const
{
  const std::size_t width = type.get_width();
  const std::size_t significand_bits = spec.f + (spec.x86_extended ? 1 : 0);
  const std::size_t value_width = 1 + spec.e + significand_bits;
  PRECONDITION(width >= value_width);

  exprt::operandst fields;
  if(width > value_width)
    fields.push_back(u(0, width - value_width));
  fields.push_back(fold(typecast_exprt{sign, unsignedbv_typet{1}}));
  fields.push_back(resize(
    fold(typecast_exprt{biased_exponent, unsignedbv_typet{exponent_width}}),
    spec.e));
  fields.push_back(resize(significand, significand_bits));
  const exprt packed =
    fold(concatenation_exprt{std::move(fields), unsignedbv_typet{width}});
  // as in unpack_binary, a constant is built from its bits
  if(packed.is_constant())
    return constant_exprt{to_constant_expr(packed).get_value(), type};
  return fold(
    typecast_exprt{fold(typecast_exprt{packed, bv_typet{width}}), type});
}

/// floor(log10(2) * 2^32) and floor(log2(10) * 2^32)
static const mp_integer log10_2_scaled = 1292913986;
static const mp_integer log2_10_scaled = string2integer("14267572527");

/// \return floor(\p a / \p b), for \p b > 0
static mp_integer floor_div(const mp_integer &a, const mp_integer &b)
{
  PRECONDITION(b > 0);
  mp_integer quotient = a / b;
  if(quotient * b > a)
    --quotient;
  return quotient;
}

/// The parameters of the circuit of a conversion from a binary to a decimal
/// format, see binary_to_decimal_range().
struct binary_to_decimal_ranget
{
  /// the range of the binary exponents L of the numbers x, 2^(L-1) <= |x| <
  /// 2^L, that the circuit computes with
  mp_integer l_min, l_max;
  /// whether the format has non-zero finite numbers with L < l_min or with
  /// L > l_max
  bool clamp_below, clamp_above;
  /// the largest absolute value of the decimal exponents q that the circuit
  /// uses for these numbers
  std::size_t max_q;
};

/// The range of the numbers of the binary format \p spec for which a
/// conversion to the decimal format \p f computes digits. The finite numbers
/// x with 2^(L-1) <= |x| < 2^L for an L >= l_max overflow (|x| >
/// 10^(emax+1)), and those with L <= l_min are less than half the smallest
/// subnormal number (|x| < 10^q_min / 2), whatever the rounding mode: these
/// round to zero or to the smallest subnormal number. Converting a number
/// with the same significand and L clamped to [l_min, l_max] gives the same
/// result. The range includes a margin of some binades beyond these exact
/// bounds, at the cost of a few more powers of 5.
static binary_to_decimal_ranget
binary_to_decimal_range(const ieee_float_spect &spec, const decimal_formatt &f)
{
  const std::size_t margin = 4;
  // 2^(L-1) >= 2^bits_for(10^(emax+1)) > 10^(emax+1) for L >= l_max
  const mp_integer overflow = bits_for(power(10, f.emax + 1)) + 1 + margin;
  // 2^L <= 2^-(bits_for(10^-q_min) + 1) < 10^q_min / 2 for L <= l_min
  const mp_integer underflow =
    -mp_integer{bits_for(power(10, -f.q_min))} - 1 - margin;
  // the binary numbers are less than 2^(bias + 1), and at least the smallest
  // subnormal number 2^(1 - bias - f); the significand of the x87 extended
  // format has f + 1 bits, too
  const mp_integer bias = power(2, spec.e - 1) - 1;
  const mp_integer binary_max = bias + 1;
  const mp_integer binary_min = 2 - bias - spec.f;

  binary_to_decimal_ranget result;
  result.clamp_above = binary_max > overflow;
  result.l_max = std::min(binary_max, overflow);
  result.clamp_below = binary_min < underflow;
  result.l_min = std::max(binary_min, underflow);
  // q = floor((L - 1) * log10(2)) - (p + 1), as binary_to_decimal computes
  // it
  auto q = [&f](const mp_integer &l)
  {
    return floor_div((l - 1) * log10_2_scaled, power(2, 32)) -
           (f.precision + 1);
  };
  result.max_q = numeric_cast_v<std::size_t>(
    std::max(-q(result.l_min), std::max(q(result.l_max), mp_integer{0})));
  return result;
}

/// Convert \p src, of a binary floating-point type, to \p dest_type, a
/// decimal type: exactly, from the integer significand m and exponent t of
/// src, by m * 2^t * 5^-q * 2^-q for a q such that the result has p + 1 to
/// p + 4 digits, and with a sticky digit; an exact result has the exponent
/// closest to 0, as libgcc's conversions have. Numbers that certainly overflow
/// or are less than half the smallest subnormal number take the result of a
/// number of the same kind closer to 1 (see binary_to_decimal_range()), so
/// that the circuit needs powers of 5 up to those of the decimal exponents
/// only.
exprt decimal_float_bvt::binary_to_decimal(
  const exprt &src,
  const typet &dest_type,
  const rounding_modet &rm) const
{
  const decimal_formatt f{dest_type};
  const ieee_float_spect spec{to_floatbv_type(src.type())};
  if(!has_conversion_circuit(spec, f))
  {
    if(is_wide_decimal_conversion(spec, f.width))
    {
      return wide_binary_to_decimal(
        src,
        dest_type,
        {rm.to_even, rm.to_away, rm.upward, rm.downward, rm.toward_zero},
        ns);
    }
    throw unsupported_operation_exceptiont{
      "conversion of a non-constant binary floating-point number wider than "
      "64 bits to _Decimal128 is not supported"};
  }
  const binary_to_decimal_ranget range = binary_to_decimal_range(spec, f);
  const std::size_t max_q = range.max_q;

  const std::size_t p = f.precision;
  const binary_unpackedt b = unpack_binary(src, spec);
  const exprt &sign = b.sign;

  // the value is m * 2^t, 2^(L-1) <= m * 2^t < 2^L
  const std::size_t mw = spec.f + 1;
  const exprt &m = b.significand;
  const exprt length = bit_length(m);
  exprt l = plus(b.exponent, length);
  if(range.clamp_above)
    l = ite(rel(l, ID_gt, e(range.l_max)), e(range.l_max), l);
  if(range.clamp_below)
    l = ite(rel(l, ID_lt, e(range.l_min)), e(range.l_min), l);
  const exprt t =
    range.clamp_above || range.clamp_below ? minus(l, length) : b.exponent;

  // N = m * 2^t / 10^q has p + 1 to p + 4 digits
  const exprt q = minus(floor_scaled(minus(l, e(1)), log10_2_scaled), e(p + 1));
  const std::size_t n_width = bits_for(2 * power(10, p + 3));
  const std::size_t five_width = bits_for(power(5, max_q));
  const exprt q_negative = rel(q, ID_le, e(0));
  const exprt power_of_five =
    pow5(min(ite(q_negative, minus(e(0), q), q), e(max_q)), max_q, five_width);
  const exprt shift = minus(t, q);
  const exprt shift_left_by = ite(rel(shift, ID_ge, e(0)), shift, e(0));
  const exprt shift_right_by =
    ite(rel(shift, ID_ge, e(0)), e(0), minus(e(0), shift));

  // q <= 0: N = m * 5^-q * 2^(t - q)
  const std::size_t x_width = std::max(mw + five_width, n_width) + 1;
  const exprt x = mult(resize(m, x_width), resize(power_of_five, x_width));
  const auto [x_right, x_sticky] = shift_right(x, shift_right_by);
  const exprt n_small = resize(shift_left(x_right, shift_left_by), n_width);

  // q > 0: N = m * 2^(t - q) / 5^q
  const std::size_t y_width = five_width + n_width + 1;
  const auto [y_right, y_sticky] =
    shift_right(resize(m, y_width), shift_right_by);
  const exprt y = shift_left(y_right, shift_left_by);
  const auto [n_large, n_remainder] =
    divide(y, resize(power_of_five, y_width), n_width);

  const exprt n = ite(q_negative, n_small, n_large);
  const exprt sticky = ite(
    q_negative,
    x_sticky,
    lor(y_sticky, lnot(equal(n_remainder, u(0, y_width)))));

  // an exact result has the exponent min(0, t + trailing zeros of m)
  const exprt smallest_exponent = min(plus(t, trailing_zeros(m)), e(0));
  const exprt min_drop =
    ite(sticky, e(0), max(minus(smallest_exponent, q), e(0)));
  const std::size_t c_width = bits_for(2 * power(10, p + 4));
  const exprt coefficient = ite(
    sticky,
    plus(mult(resize(n, c_width), u(10, c_width)), u(1, c_width)),
    resize(n, c_width));
  const exprt finite = round_and_pack(
    sign,
    coefficient,
    ite(sticky, minus(q, e(1)), q),
    rm,
    min_drop,
    true,
    dest_type);

  // NaNs keep their sign and the most significant bits of the payload
  const std::size_t payload_bits = spec.f - 1;
  const exprt &binary_payload = b.payload;
  const exprt aligned_payload =
    f.payload_bits >= payload_bits
      ? shift_left(
          resize(binary_payload, f.payload_bits),
          e(f.payload_bits - payload_bits))
      : resize(
          extract(
            binary_payload, payload_bits - f.payload_bits, f.payload_bits),
          f.payload_bits);
  const exprt payload = ite(
    rel(aligned_payload, ID_lt, u(power(10, p - 1), f.payload_bits)),
    aligned_payload,
    u(0, f.payload_bits));

  return ite(
    b.is_nan,
    quiet_nan(sign, payload, dest_type),
    ite(
      b.is_infinity,
      infinity(sign, dest_type),
      ite(b.is_zero, pack(sign, u(0, 1), e(0), f, dest_type), finite)));
}

/// Convert \p src, of decimal type, to \p dest_type, a binary floating-point
/// type, correctly rounded according to \p rm: from the coefficient C and
/// exponent q of src, exactly, by C * 5^q * 2^q * 2^-t for a t such that the
/// result M has P + 2 to P + 5 bits, with a sticky bit, and IEEE 754 rounding
/// to the precision P, with subnormal results and overflow. The numbers of
/// _Decimal32 and _Decimal64 are within the range of normal numbers of the
/// binary formats with 15 exponent bits (binary128 and x87 extended), which
/// thus need powers of 5 up to those of the decimal exponents only.
exprt decimal_float_bvt::decimal_to_binary(
  const exprt &src,
  const floatbv_typet &dest_type,
  const rounding_modet &rm) const
{
  const decimal_formatt f{src.type()};
  const ieee_float_spect spec{dest_type};
  if(!has_conversion_circuit(spec, f))
  {
    if(is_wide_decimal_conversion(spec, f.width))
    {
      return wide_decimal_to_binary(
        src,
        dest_type,
        {rm.to_even, rm.to_away, rm.upward, rm.downward, rm.toward_zero},
        ns);
    }
    throw unsupported_operation_exceptiont{
      "conversion of a non-constant _Decimal128 number to a binary "
      "floating-point type wider than 64 bits is not supported"};
  }
  const std::size_t max_q = decimal_to_binary_max_q(spec, f);

  const std::size_t precision = spec.f + 1;
  const mp_integer bias = power(2, spec.e - 1) - 1;
  const mp_integer emin = 1 - bias;
  const mp_integer emax = bias;
  const unpackedt a = unpack(src, f);

  // 10^ad <= value < 10^(ad + 1)
  const exprt adjusted = minus(plus(a.exponent, digits(a.coefficient)), e(1));
  // 10^above > 2^(emax + 1), 10^below <= 2^(emin - P - 1); the adjusted
  // exponents of the decimal format are between q_min and emax
  const mp_integer above = (emax + 1) * 30103 / 100000 + 1;
  const mp_integer below = -((precision + 1 - emin) * 30103 / 100000) - 1;
  const exprt too_large =
    f.emax >= above ? rel(adjusted, ID_ge, e(above)) : false_exprt{};
  const exprt too_small = f.q_min + 1 <= below
                            ? rel(plus(adjusted, e(1)), ID_le, e(below))
                            : false_exprt{};

  const exprt q = max(min(a.exponent, e(max_q)), e(-mp_integer{max_q}));
  // M = C * 10^q / 2^t has P + 2 to P + 5 bits
  const exprt t = minus(
    plus(bit_length(a.coefficient), floor_scaled(q, log2_10_scaled)),
    e(precision + 3));
  const std::size_t m_width = precision + 6;
  const std::size_t five_width = bits_for(power(5, max_q));
  const exprt q_negative = rel(q, ID_lt, e(0));
  const exprt power_of_five =
    pow5(min(ite(q_negative, minus(e(0), q), q), e(max_q)), max_q, five_width);
  const exprt shift = minus(q, t);
  const exprt shift_left_by = ite(rel(shift, ID_ge, e(0)), shift, e(0));
  const exprt shift_right_by =
    ite(rel(shift, ID_ge, e(0)), e(0), minus(e(0), shift));
  const std::size_t cw = f.coefficient_width;

  // q >= 0: M = C * 5^q * 2^(q - t)
  const std::size_t x_width = std::max(cw + five_width, m_width) + 1;
  const exprt x =
    mult(resize(a.coefficient, x_width), resize(power_of_five, x_width));
  const auto [x_right, x_sticky] = shift_right(x, shift_right_by);
  const exprt m_large = resize(shift_left(x_right, shift_left_by), m_width);

  // q < 0: M = C * 2^(q - t) / 5^-q
  const std::size_t y_width = five_width + m_width + 1;
  const auto [y_right, y_sticky] =
    shift_right(resize(a.coefficient, y_width), shift_right_by);
  const exprt y = shift_left(y_right, shift_left_by);
  const auto [m_small, m_remainder] =
    divide(y, resize(power_of_five, y_width), m_width);

  const exprt m = ite(q_negative, m_small, m_large);
  const exprt sticky = ite(
    q_negative,
    lor(y_sticky, lnot(equal(m_remainder, u(0, y_width)))),
    x_sticky);

  // remove d bits: down to the precision, and more for subnormal results
  const exprt length = bit_length(m);
  const exprt leading_exponent = minus(plus(t, length), e(1));
  const exprt drop = plus(
    minus(length, e(precision)), max(minus(e(emin), leading_exponent), e(0)));
  const exprt drop_capped = min(drop, e(m_width + 1));
  const std::size_t r_width = m_width + 2;
  const exprt mr = resize(m, r_width);
  const exprt d =
    fold(typecast_exprt{drop_capped, unsignedbv_typet{exponent_width}});
  const exprt kept = fold(lshr_exprt{mr, d});
  const exprt dropped = minus(mr, fold(shl_exprt{kept, d}));
  const exprt half = fold(lshr_exprt{fold(shl_exprt{u(1, r_width), d}), 1});

  const exprt inexact = lor(lnot(equal(dropped, u(0, r_width))), sticky);
  const exprt at_half_bits = equal(dropped, half);
  const exprt above_half =
    lor(rel(dropped, ID_gt, half), land(at_half_bits, sticky));
  const exprt tie = land(at_half_bits, lnot(sticky));
  const exprt round_up = lor(
    lor(
      land(rm.to_even, lor(above_half, land(tie, bit(kept, 0)))),
      land(rm.to_away, lor(above_half, tie))),
    lor(
      land(rm.upward, land(inexact, lnot(a.sign))),
      land(rm.downward, land(inexact, a.sign))));

  const exprt rounded = plus(kept, ite(round_up, u(1, r_width), u(0, r_width)));
  const exprt carry = equal(rounded, u(power(2, precision), r_width));
  const exprt significand =
    ite(carry, u(power(2, precision - 1), r_width), rounded);
  const exprt lowest_exponent =
    plus(plus(t, drop_capped), ite(carry, e(1), e(0)));
  const exprt normal =
    rel(significand, ID_ge, u(power(2, precision - 1), r_width));
  const exprt result_exponent = plus(lowest_exponent, e(precision - 1));
  const exprt overflow =
    lor(too_large, land(normal, rel(result_exponent, ID_gt, e(emax))));
  const exprt biased = ite(normal, plus(result_exponent, e(bias)), e(0));

  const exprt finite =
    pack_binary(a.sign, biased, significand, spec, dest_type);
  // the significands have P bits, the leading one is the integer bit
  const exprt infinite = pack_binary(
    a.sign,
    e(power(2, spec.e) - 1),
    u(power(2, precision - 1), precision),
    spec,
    dest_type);
  const exprt largest = pack_binary(
    a.sign,
    e(power(2, spec.e) - 2),
    u(power(2, precision) - 1, precision),
    spec,
    dest_type);
  const exprt to_infinity = lor(
    lor(rm.to_even, rm.to_away),
    lor(land(rm.upward, lnot(a.sign)), land(rm.downward, a.sign)));
  // a tiny value rounds to zero, or away from zero to the smallest
  // subnormal number
  const exprt away_from_zero =
    lor(land(rm.upward, lnot(a.sign)), land(rm.downward, a.sign));
  const exprt tiny = pack_binary(
    a.sign,
    e(0),
    ite(away_from_zero, u(1, precision), u(0, precision)),
    spec,
    dest_type);

  // NaNs keep their sign and the most significant bits of the payload; the
  // integer bit and the quiet bit are set
  const std::size_t payload_bits = spec.f - 1;
  const exprt aligned_payload =
    payload_bits >= f.payload_bits
      ? shift_left(
          resize(a.payload, payload_bits), e(payload_bits - f.payload_bits))
      : resize(
          extract(a.payload, f.payload_bits - payload_bits, payload_bits),
          payload_bits);
  const exprt nan = pack_binary(
    a.sign,
    e(power(2, spec.e) - 1),
    plus(
      u(power(2, precision - 1) + power(2, spec.f - 1), precision),
      resize(aligned_payload, precision)),
    spec,
    dest_type);

  return ite(
    a.is_nan,
    nan,
    ite(
      a.is_infinity,
      infinite,
      ite(
        a.is_zero,
        pack_binary(a.sign, e(0), u(0, 1), spec, dest_type),
        ite(
          overflow,
          ite(to_infinity, infinite, largest),
          ite(too_small, tiny, finite)))));
}

exprt decimal_float_bvt::typecast(const floatbv_typecast_exprt &expr) const
{
  const exprt &src = expr.op();
  const typet &src_type = src.type();
  const typet &dest_type = expr.type();
  const rounding_modet rm = decode_rounding_mode(expr.rounding_mode());

  const bool src_is_decimal = is_decimal_floating_point_operand_type(src_type);
  const bool dest_is_decimal =
    is_decimal_floating_point_operand_type(dest_type);

  if(src_is_decimal && dest_is_decimal)
  {
    if(to_bv_type(src_type).get_width() == to_bv_type(dest_type).get_width())
      return fold(typecast_exprt{src, dest_type});
    else
      return decimal_to_decimal(src, dest_type, rm);
  }
  else if(dest_is_decimal)
  {
    if(src_type.id() == ID_floatbv)
    {
      if(src.is_constant() && expr.rounding_mode().is_constant())
      {
        return binary_to_decimal_constant(
          to_constant_expr(src), dest_type, expr.rounding_mode());
      }

      return binary_to_decimal(src, dest_type, rm);
    }
    else if(src_type.id() == ID_c_enum_tag)
    {
      const typet &underlying =
        ns.follow_tag(to_c_enum_tag_type(src_type)).underlying_type();
      return integer_to_decimal(
        fold(typecast_exprt{src, underlying}), dest_type, rm);
    }
    else if(src_type.id() == ID_c_enum)
    {
      return integer_to_decimal(
        fold(typecast_exprt{src, to_c_enum_type(src_type).underlying_type()}),
        dest_type,
        rm);
    }
    else
      return integer_to_decimal(src, dest_type, rm);
  }
  else
  {
    PRECONDITION(src_is_decimal);
    if(dest_type.id() == ID_floatbv)
    {
      if(src.is_constant() && expr.rounding_mode().is_constant())
      {
        return decimal_to_binary_constant(
          to_constant_expr(src),
          to_floatbv_type(dest_type),
          expr.rounding_mode());
      }

      return decimal_to_binary(src, to_floatbv_type(dest_type), rm);
    }
    else if(dest_type.id() == ID_c_enum_tag)
    {
      const typet &underlying =
        ns.follow_tag(to_c_enum_tag_type(dest_type)).underlying_type();
      return fold(
        typecast_exprt{decimal_to_integer(src, underlying), dest_type});
    }
    else if(dest_type.id() == ID_c_enum)
    {
      return fold(typecast_exprt{
        decimal_to_integer(src, to_c_enum_type(dest_type).underlying_type()),
        dest_type});
    }
    else
      return decimal_to_integer(src, dest_type);
  }
}

exprt decimal_float_bvt::convert(const exprt &expr)
{
  PRECONDITION(is_decimal_floating_point_operation(expr));
  const irep_idt &id = expr.id();

  if(id == ID_floatbv_plus || id == ID_floatbv_minus)
    return add_sub(to_ieee_float_op_expr(expr));
  else if(id == ID_floatbv_mult)
    return multiply(to_ieee_float_op_expr(expr));
  else if(id == ID_floatbv_div)
    return divide(to_ieee_float_op_expr(expr));
  else if(id == ID_floatbv_typecast)
    return typecast(to_floatbv_typecast_expr(expr));
  else if(
    id == ID_ieee_float_equal || id == ID_ieee_float_notequal || id == ID_lt ||
    id == ID_le || id == ID_gt || id == ID_ge)
  {
    const binary_exprt &binary = to_binary_expr(expr);
    return relation(binary.lhs(), id, binary.rhs());
  }
  else
    return classify(to_unary_expr(expr));
}

} // namespace

exprt lower_decimal_floating_point(const exprt &expr, const namespacet &ns)
{
  return decimal_float_bvt{ns}.convert(expr);
}
