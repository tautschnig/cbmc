/*******************************************************************\

Module: Conversions between _Decimal128 and wide binary floating-point
        formats

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Conversions between _Decimal128 and wide binary floating-point formats

#include "decimal_float_wide_conversion.h"

#include "arith_tools.h"
#include "bitvector_expr.h"
#include "bitvector_types.h"
#include "ieee_float.h"
#include "invariant.h"
#include "simplify_expr.h"
#include "std_expr.h"

#include <algorithm>
#include <limits>
#include <map>
#include <vector>

namespace
{
/// The parameters of the table of powers of ten and of the scaling, which
/// scripts/decimal_float_worst_cases.py proves sufficient for correct
/// rounding: with entries of W = 248 bits (relative error below 2^-247) and
/// g = 128 fraction bits of the scaled value y, the error is below 2^-127 for
/// all scaled values (which are below 2^117.3), and no scaled value that is
/// not an integer is within 2^-127 of an integer (the smallest distance is
/// 2^-125.9, for x87 extended precision).
constexpr std::size_t table_width = 248;
constexpr std::size_t fraction_bits = 128;
constexpr std::size_t threshold_bits = 127;
/// The table is split as 10^k = 10^(k0 + 64 i + j) with 64 = 2^split_bits,
/// with 157 outer entries of 248 bits and 64 inner ones (5^j, up to 147
/// bits), which takes MiniSat the least time: a conversion of one of 10
/// binary128 numbers to _Decimal128 takes 1.5 s with 64 inner entries,
/// 4.1 s with 32, 14 s with 16, 42 s with 8 and 8.8 s with 128; with 2
/// inner (5,001 outer) entries, a conversion back takes 500 s, most of it in
/// MiniSat's simplification of the multiplexers.
constexpr std::size_t split_bits = 6;
/// the range of k for which the table holds 10^k
constexpr long k_min = -5000;
constexpr long k_max = 5000;

constexpr std::size_t decimal_precision = 34;
constexpr long decimal_bias = 6176;
constexpr std::size_t decimal_exponent_bits = 14;
constexpr std::size_t decimal_coefficient_bits = 113;
constexpr std::size_t decimal_payload_bits = 110;

/// floor(log10(2) * 2^32) and floor(log2(10) * 2^32)
constexpr long long log10_2_scaled = 1292913986;
constexpr long long log2_10_scaled = 14267572527;

/// \return floor(\p x * \p factor / 2^32)
long floor_scaled_integer(long x, long long factor)
{
  const long long product = static_cast<long long>(x) * factor;
  const long long divisor = 1ll << 32;
  return static_cast<long>(
    product >= 0 ? product / divisor : -((-product + divisor - 1) / divisor));
}

/// \return the number of bits of \p value, which is non-negative
std::size_t bit_width(const mp_integer &value)
{
  PRECONDITION(value >= 0);
  return value == 0 ? 1 : value.floorPow2() + 1;
}

/// \return floor(log2(10^\p n))
long floor_log2_pow10(long n)
{
  if(n >= 0)
    return static_cast<long>(power(10, n).floorPow2());
  // 10^-n is not a power of two
  return -static_cast<long>(power(10, -n).floorPow2()) - 1;
}

/// The table of powers of ten: 10^k = 10^(k0 + 64 i + j) is approximated by
/// outer[i] * inner[j] * 2^(j - outer_shift[i]), where
/// outer[i] = floor(10^(k0 + 64 i) * 2^outer_shift[i]) has exactly
/// table_width bits and inner[j] = 5^j; the relative error is that of
/// outer[i], below 2^(1 - table_width).
struct power_tablet
{
  long k0;
  std::vector<mp_integer> outer;
  std::vector<long> outer_shift;
  std::vector<mp_integer> inner;
  std::size_t inner_width;

  power_tablet()
  {
    const long split = 1l << split_bits;
    // the largest multiple of split that is at most k_min
    k0 = k_min >= 0 ? k_min / split * split
                    : -((-k_min + split - 1) / split) * split;
    for(long n = k0; n <= k_max; n += split)
    {
      const long shift =
        static_cast<long>(table_width) - 1 - floor_log2_pow10(n);
      mp_integer entry;
      if(n >= 0)
      {
        entry = shift >= 0 ? power(10, n) * power(2, shift)
                           : power(10, n) / power(2, -shift);
      }
      else
      {
        CHECK_RETURN(shift >= 0);
        entry = power(2, shift) / power(10, -n);
      }
      CHECK_RETURN(bit_width(entry) == table_width);
      outer.push_back(entry);
      outer_shift.push_back(shift);
    }
    for(long j = 0; j < split; ++j)
      inner.push_back(power(5, j));
    inner_width = bit_width(inner.back());
  }

  /// \return the right shift of the product of the table entries for 10^k,
  ///   times 2^h, that gives fraction_bits fraction bits
  long shift(long k, long h) const
  {
    const long offset = k - k0;
    const long i = offset >> split_bits;
    const long j = offset & ((1l << split_bits) - 1);
    return outer_shift[static_cast<std::size_t>(i)] - j - h -
           static_cast<long>(fraction_bits);
  }
};

const power_tablet &power_table()
{
  static const power_tablet table;
  return table;
}

/// Builds the conversion circuits. Nodes all of whose operands are constants
/// are simplified as they are built.
class wide_conversiont
{
public:
  wide_conversiont(
    const namespacet &_ns,
    const decimal_rounding_mode_bitst &_rm)
    : ns(_ns), rm(_rm)
  {
  }

  /// \return \p src, of a binary floating-point type, converted to
  ///   \p dest_type, _Decimal128 (see wide_binary_to_decimal())
  exprt binary_to_decimal(const exprt &src, const typet &dest_type) const;
  /// \return \p src, of type _Decimal128, converted to \p dest_type, a
  ///   binary floating-point type (see wide_decimal_to_binary())
  exprt
  decimal_to_binary(const exprt &src, const floatbv_typet &dest_type) const;

private:
  const namespacet &ns;
  const decimal_rounding_mode_bitst &rm;

  /// Exponents and shift distances are signed bit-vectors of this width.
  static constexpr std::size_t exponent_width = 24;

  exprt fold(exprt expr) const
  {
    for(const auto &op : expr.operands())
    {
      if(!op.is_constant())
        return expr;
    }
    return simplify_expr(std::move(expr), ns);
  }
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
  exprt resize(const exprt &expr, std::size_t width) const
  {
    const std::size_t old_width = to_bitvector_type(expr.type()).get_width();
    if(expr.type().id() == ID_unsignedbv && old_width == width)
      return expr;
    return fold(typecast_exprt{expr, unsignedbv_typet{width}});
  }
  exprt to_exponent(const exprt &expr) const
  {
    PRECONDITION(expr.type().id() == ID_unsignedbv);
    PRECONDITION(to_unsignedbv_type(expr.type()).get_width() < exponent_width);
    return fold(typecast_exprt{expr, exponent_type()});
  }
  exprt ite(const exprt &cond, const exprt &t, const exprt &f) const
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
  exprt land(const exprt &a, const exprt &b) const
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
  exprt lor(const exprt &a, const exprt &b) const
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
  exprt lnot(const exprt &a) const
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
  exprt bool_to_bit(const exprt &b) const
  {
    return fold(typecast_exprt{b, unsignedbv_typet{1}});
  }
  /// \return \p expr, of a bit-vector or floating-point type, with its bits
  ///   reinterpreted as \p type, of the same width; constants are
  ///   reinterpreted directly, as the simplifier does not know the encoding
  ///   of x87 extended precision
  exprt reinterpret(const exprt &expr, const typet &type) const
  {
    const std::size_t width = to_bitvector_type(type).get_width();
    PRECONDITION(to_bitvector_type(expr.type()).get_width() == width);
    if(expr.is_constant())
      return constant_exprt{to_constant_expr(expr).get_value(), type};
    return typecast_exprt{typecast_exprt{expr, bv_typet{width}}, type};
  }
  /// \return \p value shifted left (right, if \p right) by \p distance, a
  ///   non-negative value of exponent type that is less than 2^\p bits
  exprt
  shift(const exprt &value, const exprt &distance, std::size_t bits, bool right)
    const
  {
    const exprt d = fold(typecast_exprt{distance, unsignedbv_typet{bits}});
    if(right)
      return fold(lshr_exprt{value, d});
    else
      return fold(shl_exprt{value, d});
  }
  exprt lookup(const exprt &index, const std::vector<exprt> &entries) const;
  exprt lookup(
    const exprt &index,
    const std::vector<exprt> &entries,
    std::size_t base,
    std::size_t level) const;
  exprt bit_length(const exprt &value) const;
  exprt trailing_zeros(const exprt &value) const;
  exprt floor_scaled(const exprt &value, long long factor) const;
  std::pair<exprt, exprt> divide(
    const exprt &dividend,
    const exprt &divisor,
    std::size_t quotient_bits) const;
  exprt round_up(
    const exprt &sign,
    const exprt &odd,
    const exprt &above_half,
    const exprt &tie,
    const exprt &inexact) const;
  exprt to_infinity(const exprt &sign) const;
  std::pair<exprt, exprt> scale(
    const exprt &x,
    const exprt &k,
    const exprt &h,
    std::size_t result_bits,
    long shift_min,
    long shift_max) const;
};

/// \return entries[\p index] for \p index, an unsigned bit-vector; indices
///   beyond the entries give the last one
exprt wide_conversiont::lookup(
  const exprt &index,
  const std::vector<exprt> &entries) const
{
  PRECONDITION(!entries.empty());
  return lookup(
    index, entries, 0, to_unsignedbv_type(index.type()).get_width());
}

/// \return the entry for \p index among entries[\p base] to
///   entries[\p base + 2^\p level - 1], as a tree of if-then-else on the bits
///   of the index below \p level
exprt wide_conversiont::lookup(
  const exprt &index,
  const std::vector<exprt> &entries,
  std::size_t base,
  std::size_t level) const
{
  if(base >= entries.size())
    return entries.back();
  if(level == 0)
    return entries[base];
  const std::size_t half = std::size_t{1} << (level - 1);
  return ite(
    bit(index, level - 1),
    lookup(index, entries, base + half, level - 1),
    lookup(index, entries, base, level - 1));
}

/// \return the number of bits of \p value, an unsigned bit-vector, without
///   leading zeros, as an expression of exponent type
exprt wide_conversiont::bit_length(const exprt &value) const
{
  const std::size_t width = to_unsignedbv_type(value.type()).get_width();
  exprt result = e(0);
  for(std::size_t i = 0; i < width; ++i)
    result = ite(bit(value, i), e(i + 1), result);
  return result;
}

/// \return the number of trailing zero bits of \p value, an unsigned
///   bit-vector, as an expression of exponent type (its width if it is zero)
exprt wide_conversiont::trailing_zeros(const exprt &value) const
{
  const std::size_t width = to_unsignedbv_type(value.type()).get_width();
  exprt result = e(width);
  for(std::size_t i = width; i-- > 0;)
    result = ite(bit(value, i), e(i), result);
  return result;
}

/// \return floor(\p value * \p factor / 2^32), for \p value of exponent
///   type, as an expression of exponent type
exprt wide_conversiont::floor_scaled(const exprt &value, long long factor) const
{
  const signedbv_typet wide{64};
  const exprt product =
    mult(fold(typecast_exprt{value, wide}), from_integer(factor, wide));
  return fold(typecast_exprt{fold(ashr_exprt{product, 32}), exponent_type()});
}

/// Unsigned division of \p dividend by \p divisor, both of the same width, as
/// a restoring division with \p quotient_bits steps (the quotient must be
/// less than 2^\p quotient_bits), as in decimal_float_bv.cpp.
/// \return the quotient, of \p quotient_bits bits, and the remainder, of the
///   width of the operands
std::pair<exprt, exprt> wide_conversiont::divide(
  const exprt &dividend,
  const exprt &divisor,
  std::size_t quotient_bits) const
{
  const std::size_t width = to_unsignedbv_type(dividend.type()).get_width();
  PRECONDITION(to_unsignedbv_type(divisor.type()).get_width() == width);
  PRECONDITION(quotient_bits <= width);

  if(dividend.is_constant() && divisor.is_constant())
  {
    return {
      resize(fold(div_exprt{dividend, divisor}), quotient_bits),
      fold(mod_exprt{dividend, divisor})};
  }

  const unsignedbv_typet wide_type{width + 1};
  const exprt d = resize(divisor, width + 1);
  exprt remainder =
    resize(fold(lshr_exprt{dividend, quotient_bits}), width + 1);
  exprt::operandst quotient;
  for(std::size_t i = quotient_bits; i-- > 0;)
  {
    remainder = fold(concatenation_exprt{
      {extract(remainder, 0, width), bool_to_bit(bit(dividend, i))},
      wide_type});
    const exprt fits = rel(remainder, ID_ge, d);
    quotient.push_back(bool_to_bit(fits));
    remainder = ite(fits, minus(remainder, d), remainder);
  }

  return {
    quotient_bits == 1
      ? quotient.front()
      : fold(concatenation_exprt{
          std::move(quotient), unsignedbv_typet{quotient_bits}}),
    resize(remainder, width)};
}

/// \return whether the magnitude of a number of sign \p sign is rounded up
///   to the next representable one, given whether the kept part is \p odd,
///   and whether the discarded part is above half a unit, exactly half
///   (\p tie), or not zero (\p inexact)
exprt wide_conversiont::round_up(
  const exprt &sign,
  const exprt &odd,
  const exprt &above_half,
  const exprt &tie,
  const exprt &inexact) const
{
  return lor(
    lor(
      land(rm.to_even, lor(above_half, land(tie, odd))),
      land(rm.to_away, lor(above_half, tie))),
    lor(
      land(rm.upward, land(inexact, lnot(sign))),
      land(rm.downward, land(inexact, sign))));
}

/// \return whether an overflow of a number of sign \p sign gives infinity
///   (rather than the largest finite number)
exprt wide_conversiont::to_infinity(const exprt &sign) const
{
  return lor(
    lor(rm.to_even, rm.to_away),
    lor(land(rm.upward, lnot(sign)), land(rm.downward, sign)));
}

/// Scale \p x by a power of ten and of two, using the table of powers of
/// ten: y = \p x * 10^\p k * 2^\p h.
/// \param x: an unsigned bit-vector, the significand, normalised (its most
///   significant bit is set)
/// \param k: of exponent type, in [k_min, k_max]
/// \param h: of exponent type
/// \param result_bits: the bits of floor(y)
/// \param shift_min: the smallest value of power_tablet::shift(k, h) for the
///   possible values of \p k and \p h
/// \param shift_max: the largest value
/// \return floor(y) and whether y is an integer, for any x, k and h for which
///   scripts/decimal_float_worst_cases.py shows that the error of the
///   approximation, below 2^-127, is less than the distance of any y that is
///   not an integer to the integers, and that y < 2^\p result_bits
std::pair<exprt, exprt> wide_conversiont::scale(
  const exprt &x,
  const exprt &k,
  const exprt &h,
  std::size_t result_bits,
  long shift_min,
  long shift_max) const
{
  const power_tablet &table = power_table();
  PRECONDITION(shift_min >= 0 && shift_min <= shift_max);

  // the table indices
  const exprt offset = minus(k, e(table.k0));
  const std::size_t offset_bits = bit_width(k_max - table.k0);
  const exprt offset_bv =
    fold(typecast_exprt{offset, unsignedbv_typet{offset_bits}});
  const exprt i = extract(offset_bv, split_bits, offset_bits - split_bits);
  const exprt j = extract(offset_bv, 0, split_bits);

  std::vector<exprt> outer, shifts, inner;
  for(std::size_t n = 0; n < table.outer.size(); ++n)
  {
    outer.push_back(u(table.outer[n], table_width));
    shifts.push_back(e(table.outer_shift[n]));
  }
  for(const auto &power_of_five : table.inner)
    inner.push_back(u(power_of_five, table.inner_width));

  // the product of x, the inner and the outer entry
  const std::size_t x_bits = to_unsignedbv_type(x.type()).get_width();
  const std::size_t xb_bits = x_bits + table.inner_width;
  const std::size_t product_bits = xb_bits + table_width;
  const exprt xb = mult(resize(x, xb_bits), resize(lookup(j, inner), xb_bits));
  const exprt product =
    mult(resize(xb, product_bits), resize(lookup(i, outer), product_bits));

  // y * 2^fraction_bits ~ product >> shift(k, h)
  const exprt distance = minus(
    minus(minus(lookup(i, shifts), to_exponent(j)), h),
    e(fraction_bits + shift_min));
  const std::size_t distance_bits = bit_width(shift_max - shift_min);
  PRECONDITION(static_cast<std::size_t>(shift_min) < product_bits);
  const exprt shifted = shift(
    extract(
      product,
      static_cast<std::size_t>(shift_min),
      product_bits - static_cast<std::size_t>(shift_min)),
    distance,
    distance_bits,
    true);
  const exprt scaled = resize(shifted, result_bits + fraction_bits);

  // Y = floor(y * 2^fraction_bits) / 2^fraction_bits is in (y - 2^-127, y]:
  // y is an integer if and only if the fraction of Y is 0 or at least
  // 1 - 2^-127, and floor(Y) = floor(y) otherwise
  const exprt integer = extract(scaled, fraction_bits, result_bits);
  const exprt fraction = extract(scaled, 0, fraction_bits);
  const exprt just_below = equal(
    extract(fraction, fraction_bits - threshold_bits, threshold_bits),
    u(power(2, threshold_bits) - 1, threshold_bits));
  const exprt is_integer =
    lor(equal(fraction, u(0, fraction_bits)), just_below);
  return {
    plus(integer, resize(bool_to_bit(just_below), result_bits)), is_integer};
}

/// The exponent range of the binary formats with 15 exponent bits.
constexpr long binary_emin = -16382;
constexpr long binary_emax = 16383;

/// \return the smallest q with 10^q >= 2^(binary_emax + 1): decimal numbers
///   with an exponent of at least q overflow
long overflow_exponent()
{
  static const long q = []
  {
    long result = 0;
    const mp_integer threshold = power(2, binary_emax + 1);
    for(mp_integer v = 1; v < threshold; v *= 10)
      ++result;
    return result;
  }();
  return q;
}

/// The smallest and largest values of power_tablet::shift() for the
/// scaling in both directions, for a binary format of a given precision.
struct shift_rangest
{
  long binary_to_decimal_min, binary_to_decimal_max;
  long decimal_to_binary_min, decimal_to_binary_max;
};

/// \return the binary exponent h of the scaling of a decimal number with
///   exponent \p q to a binary format of precision \p precision:
///   M = C' * 10^q * 2^h with h = precision + 1 - 112 - floor(q * log2(10))
long decimal_to_binary_scale(std::size_t precision, long q)
{
  return static_cast<long>(precision) + 1 -
         static_cast<long>(decimal_coefficient_bits - 1) -
         floor_scaled_integer(q, log2_10_scaled);
}

/// \return the decimal exponent q of the scaling of a binary number m * 2^e
///   (m normalised to \p precision bits) to _Decimal128:
///   y = m * 2^e / 10^q with q = floor((e + precision - 1) * log10(2)) - 34
long binary_to_decimal_exponent(std::size_t precision, long e)
{
  return floor_scaled_integer(
           e + static_cast<long>(precision) - 1, log10_2_scaled) -
         static_cast<long>(decimal_precision);
}

/// \return the ranges of shifts for the binary formats of the given
///   precision (64, 81 or 113 bits), over all exponents of normalised
///   numbers (including subnormal ones) and all decimal exponents in the
///   table
const shift_rangest &shift_ranges(std::size_t precision)
{
  static const std::map<std::size_t, shift_rangest> ranges = []
  {
    const power_tablet &table = power_table();
    std::map<std::size_t, shift_rangest> result;
    for(const std::size_t p : {64, 81, 113})
    {
      const long e_lo = binary_emin - 2 * static_cast<long>(p) + 2;
      const long e_hi = binary_emax - static_cast<long>(p) + 1;
      shift_rangest r;
      r.binary_to_decimal_min = r.decimal_to_binary_min =
        std::numeric_limits<long>::max();
      r.binary_to_decimal_max = r.decimal_to_binary_max =
        std::numeric_limits<long>::min();
      for(long exponent = e_lo; exponent <= e_hi; ++exponent)
      {
        const long k = -binary_to_decimal_exponent(p, exponent);
        INVARIANT(k >= k_min && k <= k_max, "decimal exponent in the table");
        const long s = table.shift(k, exponent);
        r.binary_to_decimal_min = std::min(r.binary_to_decimal_min, s);
        r.binary_to_decimal_max = std::max(r.binary_to_decimal_max, s);
      }
      for(long q = k_min; q < overflow_exponent(); ++q)
      {
        const long s = table.shift(q, decimal_to_binary_scale(p, q));
        r.decimal_to_binary_min = std::min(r.decimal_to_binary_min, s);
        r.decimal_to_binary_max = std::max(r.decimal_to_binary_max, s);
      }
      result.emplace(p, r);
    }
    return result;
  }();
  return ranges.at(precision);
}

/// The binary format of a conversion.
struct binary_formatt
{
  explicit binary_formatt(const floatbv_typet &type) : spec(type)
  {
    explicit_integer_bit = spec.x86_extended;
    // the explicit integer bit of x87 extended precision is not one of the
    // f bits
    precision = spec.f + 1;
    // the bits of the encoding; a type may store it in more bits (x87
    // extended precision in 128 bits), whose upper bits are padding
    value_width = spec.f + spec.e + 1 + (explicit_integer_bit ? 1 : 0);
    width = type.get_width();
    PRECONDITION(width >= value_width);
    bias = power(2, spec.e - 1) - 1;
    emin = 1 - bias;
    emax = bias;
  }

  ieee_float_spect spec;
  bool explicit_integer_bit;
  std::size_t precision;
  std::size_t value_width, width;
  mp_integer bias, emin, emax;
};

/// A decoded binary floating-point number.
struct binary_unpackedt
{
  exprt sign, is_nan, is_infinity, is_zero;
  /// the significand, of precision bits; the value is
  /// significand * 2^exponent
  exprt significand, exponent;
  /// the payload of a NaN: the precision - 2 bits below the quiet bit
  exprt payload;
};
exprt wide_conversiont::binary_to_decimal(
  const exprt &src,
  const typet &dest_type) const
{
  const binary_formatt fmt{to_floatbv_type(src.type())};
  const std::size_t p = fmt.precision;
  const std::size_t f = fmt.spec.f;
  const exprt bits = reinterpret(src, unsignedbv_typet{fmt.width});

  binary_unpackedt a;
  a.sign = bit(bits, fmt.value_width - 1);
  const std::size_t exponent_position = fmt.explicit_integer_bit ? p : f;
  const exprt biased = extract(bits, exponent_position, fmt.spec.e);
  const exprt biased_zero = equal(biased, u(0, fmt.spec.e));
  const exprt biased_ones =
    equal(biased, u(power(2, fmt.spec.e) - 1, fmt.spec.e));
  const exprt fraction = extract(bits, 0, f);
  const exprt fraction_zero = equal(fraction, u(0, f));
  if(fmt.explicit_integer_bit)
  {
    // pseudo-denormals have the value of the denormal formula; the integer
    // bit of infinities and NaNs is ignored (as libgcc does)
    a.significand = extract(bits, 0, p);
    a.is_zero = land(lnot(biased_ones), equal(a.significand, u(0, p)));
  }
  else
  {
    a.significand = ite(
      biased_zero,
      resize(fraction, p),
      plus(resize(fraction, p), u(power(2, f), p)));
    a.is_zero = land(biased_zero, fraction_zero);
  }
  a.is_infinity = land(biased_ones, fraction_zero);
  a.is_nan = land(biased_ones, lnot(fraction_zero));
  a.exponent =
    minus(ite(biased_zero, e(1), to_exponent(biased)), e(fmt.bias + p - 1));
  a.payload = extract(bits, 0, p - 2);

  // normalise: m * 2^en with 2^(p-1) <= m < 2^p
  const exprt leading_zeros = minus(e(p), bit_length(a.significand));
  const std::size_t lz_bits = bit_width(p - 1);
  const exprt m = shift(a.significand, leading_zeros, lz_bits, false);
  const exprt en = minus(a.exponent, leading_zeros);

  // y = m * 2^en / 10^q with 10^34 <= y < 2 * 10^35
  const exprt q = minus(
    floor_scaled(plus(en, e(p - 1)), log10_2_scaled), e(decimal_precision));
  const shift_rangest &shifts = shift_ranges(p);
  const std::size_t n_bits =
    bit_width(2 * power(10, decimal_precision + 1) - 1);
  const auto [n, exact] = scale(
    m,
    minus(e(0), q),
    en,
    n_bits,
    shifts.binary_to_decimal_min,
    shifts.binary_to_decimal_max);

  // an exact result has the exponent closest to 0: min(0, t + trailing zeros
  // of m), with as many digits removed from n (all zeros)
  const exprt smallest_exponent =
    min(plus(a.exponent, trailing_zeros(a.significand)), e(0));
  const exprt min_drop =
    ite(exact, max(minus(smallest_exponent, q), e(0)), e(0));
  const exprt needed =
    ite(rel(n, ID_ge, u(power(10, decimal_precision + 1), n_bits)), e(2), e(1));
  const exprt drop = max(needed, min_drop);

  // n has at least min_drop trailing zeros and at most 36 digits, so at most
  // 35 digits are removed
  std::vector<exprt> powers_of_ten;
  for(std::size_t d = 0; d <= decimal_precision + 1; ++d)
    powers_of_ten.push_back(u(power(10, d), n_bits));
  const exprt divisor =
    lookup(fold(typecast_exprt{drop, unsignedbv_typet{6}}), powers_of_ten);
  const auto [kept, remainder] = divide(n, divisor, decimal_coefficient_bits);
  const exprt half = fold(lshr_exprt{divisor, 1});
  const exprt sticky = lnot(exact);
  const exprt at_half = equal(remainder, half);
  const exprt up = round_up(
    a.sign,
    bit(kept, 0),
    lor(rel(remainder, ID_gt, half), land(at_half, sticky)),
    land(at_half, exact),
    lor(lnot(equal(remainder, u(0, n_bits))), sticky));
  const std::size_t cw = decimal_coefficient_bits;
  const exprt rounded = plus(kept, ite(up, u(1, cw), u(0, cw)));
  const exprt carry = equal(rounded, u(power(10, decimal_precision), cw));
  const exprt coefficient =
    ite(carry, u(power(10, decimal_precision - 1), cw), rounded);
  const exprt exponent = plus(plus(q, drop), ite(carry, e(1), e(0)));

  auto pack = [&](const exprt &biased_exponent, const exprt &c)
  {
    return fold(typecast_exprt{
      fold(concatenation_exprt{
        {bool_to_bit(a.sign), biased_exponent, c}, unsignedbv_typet{128}}),
      dest_type});
  };
  const exprt finite = pack(
    fold(typecast_exprt{
      plus(exponent, e(decimal_bias)),
      unsignedbv_typet{decimal_exponent_bits}}),
    coefficient);
  const exprt zero = pack(u(decimal_bias, decimal_exponent_bits), u(0, cw));

  // NaNs keep the sign and the most significant bits of the payload
  const std::size_t payload_bits = p - 2;
  const exprt aligned =
    payload_bits >= decimal_payload_bits
      ? extract(
          a.payload, payload_bits - decimal_payload_bits, decimal_payload_bits)
      : shift(
          resize(a.payload, decimal_payload_bits),
          e(decimal_payload_bits - payload_bits),
          bit_width(decimal_payload_bits),
          false);
  const exprt payload = ite(
    rel(
      aligned,
      ID_lt,
      u(power(10, decimal_precision - 1), decimal_payload_bits)),
    aligned,
    u(0, decimal_payload_bits));
  const exprt nan = fold(typecast_exprt{
    fold(concatenation_exprt{
      {bool_to_bit(a.sign),
       u(0x3e, 6),
       u(0, 128 - 7 - decimal_payload_bits),
       payload},
      unsignedbv_typet{128}}),
    dest_type});
  const exprt infinity = fold(typecast_exprt{
    fold(concatenation_exprt{
      {bool_to_bit(a.sign), u(0x1e, 5), u(0, 128 - 6)}, unsignedbv_typet{128}}),
    dest_type});

  return ite(
    a.is_nan, nan, ite(a.is_infinity, infinity, ite(a.is_zero, zero, finite)));
}

exprt wide_conversiont::decimal_to_binary(
  const exprt &src,
  const floatbv_typet &dest_type) const
{
  const binary_formatt fmt{dest_type};
  const std::size_t p = fmt.precision;
  const std::size_t f = fmt.spec.f;
  const std::size_t cw = decimal_coefficient_bits;

  // decode the BID encoding
  const exprt bits = fold(typecast_exprt{src, unsignedbv_typet{128}});
  const exprt sign = bit(bits, 127);
  const exprt combination = extract(bits, 122, 5);
  const exprt is_nan = equal(combination, u(0x1f, 5));
  const exprt is_infinity = equal(combination, u(0x1e, 5));
  // the two bits after the sign are 11: the coefficient is at least 2^113,
  // which is not canonical, and denotes zero
  const exprt large = equal(extract(bits, 125, 2), u(3, 2));
  const exprt raw = extract(bits, 0, cw);
  const exprt coefficient = ite(
    lor(large, rel(raw, ID_ge, u(power(10, decimal_precision), cw))),
    u(0, cw),
    raw);
  const exprt q = minus(
    to_exponent(extract(bits, cw, decimal_exponent_bits)), e(decimal_bias));
  const exprt is_zero = equal(coefficient, u(0, cw));

  // normalise: C' = C * 2^lz with 2^112 <= C' < 2^113
  const exprt lz = minus(e(cw), bit_length(coefficient));
  const exprt c = shift(coefficient, lz, bit_width(cw - 1), false);

  // 10^q >= 2^(emax + 1) for q >= q_overflow: overflow; for q < k_min, every
  // value is below half the smallest subnormal number, and the value for k_min
  // is as well (rounding gives the same result)
  const long q_overflow = overflow_exponent();
  const exprt q_table = max(min(q, e(q_overflow - 1)), e(k_min));
  // M = C' * 10^q * 2^h, h = p + 1 - 112 - l, l = floor(q * log2(10)), with
  // 2^(p+1) <= M < 2^(p+3)
  const exprt l = floor_scaled(q_table, log2_10_scaled);
  const exprt h = minus(e(decimal_to_binary_scale(p, 0)), l);
  const std::size_t m_bits = p + 3;
  const shift_rangest &shifts = shift_ranges(p);
  const auto [scaled, exact] = scale(
    c,
    q_table,
    h,
    m_bits,
    shifts.decimal_to_binary_min,
    shifts.decimal_to_binary_max);
  // the value is (M + fraction) * 2^t
  const exprt t = minus(minus(e(0), h), lz);

  // remove bits: down to the precision, and more for subnormal results
  const exprt length =
    ite(rel(scaled, ID_ge, u(power(2, p + 2), m_bits)), e(p + 3), e(p + 2));
  const exprt leading_exponent = minus(plus(t, length), e(1));
  const exprt drop =
    plus(minus(length, e(p)), max(minus(e(fmt.emin), leading_exponent), e(0)));
  const exprt drop_capped = min(drop, e(m_bits + 1));
  const std::size_t r_bits = m_bits + 2;
  const exprt mr = resize(scaled, r_bits);
  const std::size_t drop_bits = bit_width(m_bits + 1);
  const exprt kept = shift(mr, drop_capped, drop_bits, true);
  const exprt dropped = minus(mr, shift(kept, drop_capped, drop_bits, false));
  const exprt half = fold(lshr_exprt{
    shift(u(1, r_bits), drop_capped, drop_bits, false), u(1, r_bits)});
  const exprt sticky = lnot(exact);
  const exprt at_half = equal(dropped, half);
  const exprt up = round_up(
    sign,
    bit(kept, 0),
    lor(rel(dropped, ID_gt, half), land(at_half, sticky)),
    land(at_half, exact),
    lor(lnot(equal(dropped, u(0, r_bits))), sticky));
  const exprt rounded = plus(kept, ite(up, u(1, r_bits), u(0, r_bits)));
  const exprt carry = equal(rounded, u(power(2, p), r_bits));
  const exprt significand = ite(carry, u(power(2, p - 1), r_bits), rounded);
  const exprt normal = rel(significand, ID_ge, u(power(2, p - 1), r_bits));
  const exprt result_exponent =
    plus(plus(plus(t, drop_capped), ite(carry, e(1), e(0))), e(p - 1));
  const exprt overflow = lor(
    rel(q, ID_ge, e(q_overflow)),
    land(normal, rel(result_exponent, ID_gt, e(fmt.emax))));
  const exprt biased = ite(normal, plus(result_exponent, e(fmt.bias)), e(0));

  // the significand field: f bits, with the integer bit for x87
  const std::size_t field_bits = fmt.explicit_integer_bit ? p : f;
  auto pack = [&](const exprt &biased_exponent, const exprt &field)
  {
    const exprt packed = fold(concatenation_exprt{
      {bool_to_bit(sign),
       fold(typecast_exprt{biased_exponent, unsignedbv_typet{fmt.spec.e}}),
       resize(field, field_bits)},
      unsignedbv_typet{fmt.value_width}});
    // zeros in the padding
    return reinterpret(resize(packed, fmt.width), dest_type);
  };
  const mp_integer integer_bit =
    fmt.explicit_integer_bit ? power(2, p - 1) : mp_integer{0};
  const exprt finite = pack(biased, significand);
  const exprt all_ones = e(power(2, fmt.spec.e) - 1);
  const exprt infinite = pack(all_ones, u(integer_bit, field_bits));
  const exprt largest =
    pack(e(power(2, fmt.spec.e) - 2), u(power(2, field_bits) - 1, field_bits));
  const exprt zero = pack(e(0), u(0, field_bits));

  // NaNs keep the sign and the most significant bits of the payload
  const exprt raw_payload = extract(bits, 0, decimal_payload_bits);
  const exprt payload = ite(
    rel(
      raw_payload,
      ID_lt,
      u(power(10, decimal_precision - 1), decimal_payload_bits)),
    raw_payload,
    u(0, decimal_payload_bits));
  const std::size_t payload_bits = p - 2;
  const exprt aligned =
    payload_bits >= decimal_payload_bits
      ? shift(
          resize(payload, payload_bits),
          e(payload_bits - decimal_payload_bits),
          bit_width(payload_bits),
          false)
      : extract(payload, decimal_payload_bits - payload_bits, payload_bits);
  const exprt nan = pack(
    all_ones,
    plus(
      u(integer_bit + power(2, p - 2), field_bits),
      resize(aligned, field_bits)));

  return ite(
    is_nan,
    nan,
    ite(
      is_infinity,
      infinite,
      ite(
        is_zero,
        zero,
        ite(overflow, ite(to_infinity(sign), infinite, largest), finite))));
}

} // namespace

bool is_wide_decimal_conversion(
  const ieee_float_spect &binary,
  std::size_t decimal_width)
{
  // the precisions for which scripts/decimal_float_worst_cases.py proves the
  // parameters sufficient
  const std::size_t precision = binary.f + 1;
  return decimal_width == 128 && binary.e == 15 &&
         (precision == 113 || precision == 81 || precision == 64) &&
         (!binary.x86_extended || precision == 64);
}

exprt wide_binary_to_decimal(
  const exprt &src,
  const typet &dest_type,
  const decimal_rounding_mode_bitst &rm,
  const namespacet &ns)
{
  PRECONDITION(src.type().id() == ID_floatbv);
  PRECONDITION(is_wide_decimal_conversion(
    ieee_float_spect{to_floatbv_type(src.type())},
    to_bitvector_type(dest_type).get_width()));
  return wide_conversiont{ns, rm}.binary_to_decimal(src, dest_type);
}

exprt wide_decimal_to_binary(
  const exprt &src,
  const floatbv_typet &dest_type,
  const decimal_rounding_mode_bitst &rm,
  const namespacet &ns)
{
  PRECONDITION(is_wide_decimal_conversion(
    ieee_float_spect{dest_type}, to_bitvector_type(src.type()).get_width()));
  return wide_conversiont{ns, rm}.decimal_to_binary(src, dest_type);
}
