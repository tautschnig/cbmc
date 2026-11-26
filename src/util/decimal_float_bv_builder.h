/*******************************************************************\

Module: Bit-vector expressions for decimal floating-point operations

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Construction of the bit-vector expressions that lower decimal
/// floating-point operations (decimal_float_bv.cpp) and the conversions
/// between _Decimal128 and binary formats with 15 exponent bits
/// (decimal_float_wide_conversion.cpp), with constant folding

#ifndef CPROVER_UTIL_DECIMAL_FLOAT_BV_BUILDER_H
#define CPROVER_UTIL_DECIMAL_FLOAT_BV_BUILDER_H

#include "arith_tools.h"
#include "bitvector_expr.h"
#include "bitvector_types.h"
#include "std_expr.h"

#include <utility>

class namespacet;

/// Builds bit-vector expressions. Nodes all of whose operands are constants
/// are simplified as they are built, so that the result for constant operands
/// is a constant.
class decimal_float_bv_buildert
{
protected:
  explicit decimal_float_bv_buildert(const namespacet &_ns) : ns(_ns)
  {
  }

  const namespacet &ns;

  /// Exponents, digit counts and shift distances are signed bit-vectors of
  /// this width.
  static constexpr std::size_t exponent_width = 24;

  static typet exponent_type()
  {
    return signedbv_typet{exponent_width};
  }

  /// \return \p expr, simplified if all its operands are constants
  exprt fold(exprt expr) const;

  /// \return \p value as an unsigned bit-vector of \p width bits
  exprt u(const mp_integer &value, std::size_t width) const
  {
    return from_integer(value, unsignedbv_typet{width});
  }

  /// \return \p value as a constant of exponent type
  exprt e(const mp_integer &value) const
  {
    return from_integer(value, exponent_type());
  }

  /// \return \p expr, a bit-vector, as an unsigned bit-vector of \p width
  ///   bits: zero extended or truncated
  exprt resize(const exprt &expr, std::size_t width) const;

  /// \return \p expr, an unsigned bit-vector narrower than the exponent
  ///   type, as an expression of exponent type
  exprt to_exponent(const exprt &expr) const;

  /// \return if \p cond then \p t else \p f, simplified if \p cond is
  ///   constant or \p t and \p f are the same constant
  exprt ite(const exprt &cond, const exprt &t, const exprt &f) const;

  /// \return the conjunction of \p a and \p b, simplified if either is
  ///   constant
  exprt land(const exprt &a, const exprt &b) const;

  /// \return the disjunction of \p a and \p b, simplified if either is
  ///   constant
  exprt lor(const exprt &a, const exprt &b) const;

  /// \return the negation of \p a, without double negations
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

  /// \return the \p width bits of \p src from bit \p lowest on, as an
  ///   unsigned bit-vector
  exprt extract(const exprt &src, std::size_t lowest, std::size_t width) const
  {
    return fold(extractbits_exprt{src, lowest, unsignedbv_typet{width}});
  }

  /// \return bit \p index of \p src, a Boolean
  exprt bit(const exprt &src, std::size_t index) const
  {
    return fold(extractbit_exprt{src, index});
  }

  /// \return the number of bits of \p value, an unsigned bit-vector, without
  ///   leading zeros, as an expression of exponent type
  exprt bit_length(const exprt &value) const;

  /// \return the number of trailing zero bits of \p value, an unsigned
  ///   bit-vector, as an expression of exponent type (its width if it is zero)
  exprt trailing_zeros(const exprt &value) const;

  /// \return floor(\p value * \p factor / 2^32), for \p value of exponent
  ///   type, as an expression of exponent type
  exprt floor_scaled(const exprt &value, const mp_integer &factor) const;

  /// Unsigned division of \p dividend by \p divisor, both of the same width,
  /// as a restoring division with \p quotient_bits steps: the quotient must be
  /// less than 2^\p quotient_bits. Unlike that of div_exprt and mod_exprt,
  /// whose bit-blasting constrains a free quotient by a multiplication, the
  /// result of this circuit follows from the operands by propagation, and it
  /// is smaller if the quotient has fewer bits than the operands.
  /// \return the quotient, of \p quotient_bits bits, and the remainder, of
  ///   the width of the operands
  std::pair<exprt, exprt> divide(
    const exprt &dividend,
    const exprt &divisor,
    std::size_t quotient_bits) const;
};

#endif // CPROVER_UTIL_DECIMAL_FLOAT_BV_BUILDER_H
