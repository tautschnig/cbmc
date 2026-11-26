/*******************************************************************\

Module:

Author: Daniel Kroening, kroening@kroening.com

\*******************************************************************/


#ifndef CPROVER_ANSI_C_C_TYPECAST_H
#define CPROVER_ANSI_C_C_TYPECAST_H

#include <list>
#include <optional>
#include <string>

class exprt;
class namespacet;
class struct_typet;
class typet;

// try a type cast from expr.type() to type
//
// false: typecast successful, expr modified
// true:  typecast failed

bool check_c_implicit_typecast(
  const typet &src_type,
  const typet &dest_type);

bool check_c_implicit_typecast(
  const typet &src_type,
  const typet &dest_type,
  const namespacet &ns);

bool c_implicit_typecast(
  exprt &expr,
  const typet &dest_type,
  const namespacet &ns);

bool c_implicit_typecast_arithmetic(
  exprt &expr1, exprt &expr2,
  const namespacet &ns);

/// True if converting a value of type \p src_type to \p dest_type needs
/// \ref bitint_typecast, because one of them is a bit-precise integer type
/// with padding (see bitint_type), and they are not the same type.
bool needs_bitint_conversion(const typet &src_type, const typet &dest_type);

/// The conversion of \p expr to \p dest_type (see needs_bitint_conversion):
/// the value of an object of bit-precise integer type is in its bitint_width
/// least significant bits, the others are padding, and a conversion to a
/// bit-precise integer type first converts to the type of the value
/// (bitint_value_type), then sign- or zero-extends to the type of objects.
exprt bitint_typecast(exprt expr, const typet &dest_type);

/// \return true iff \p new_type is \p old_type with a size for its flexible
///   array member, as is the type of an object whose flexible array member is
///   initialized (a GCC extension)
bool is_instantiation_of_flexible_array(
  const struct_typet &old_type,
  const struct_typet &new_type);

/// Check whether \p type1 and \p type2 are equal, except that the sizes of
/// array types, also those nested in array and pointer types, are compared
/// only if both of them are constants. Array types are compatible if their
/// element types are compatible and, if both sizes are integer constant
/// expressions, the sizes are equal (C11 6.7.6.2p6). Each declaration of a
/// variable length array has its own size symbol, so `int (*p)[n]` and
/// `int (*q)[n]` have types that differ as ireps, but are compatible.
/// \param type1: first type
/// \param type2: second type
/// \return true if the types are equal up to the sizes of array types
bool equal_up_to_non_constant_array_sizes(
  const typet &type1,
  const typet &type2);

class c_typecastt
{
public:
  explicit c_typecastt(const namespacet &_ns):ns(_ns)
  {
  }

  virtual ~c_typecastt()
  {
  }

  virtual void implicit_typecast(
    exprt &expr,
    const typet &type);

  virtual void implicit_typecast_arithmetic(
    exprt &expr);

  virtual void implicit_typecast_arithmetic(
    exprt &expr1,
    exprt &expr2);

  std::list<std::string> errors;
  std::list<std::string> warnings;

  /// \return empty when address can be taken,
  /// error message otherwise
  static std::optional<std::string> check_address_can_be_taken(const typet &);

protected:
  const namespacet &ns;

  // these are in promotion order

  enum c_typet
  {
    BOOL,
    CHAR,
    UCHAR,
    SHORT,
    USHORT,
    INT,
    UINT,
    LONG,
    ULONG,
    LONGLONG,
    ULONGLONG,
    LARGE_SIGNED_INT,
    LARGE_UNSIGNED_INT,
    INTEGER, // these are unbounded integers, non-standard
    NATURAL, // these are unbounded natural numbers, non-standard
    FIXEDBV, // fixed-point, non-standard
    SINGLE,
    DOUBLE,
    LONGDOUBLE,
    FLOAT128, // float
    RATIONAL, // infinite precision, non-standard
    REAL,     // infinite precision, non-standard
    COMPLEX,
    VOIDPTR,
    PTR,
    OTHER
  };

  c_typet get_c_type(const typet &type) const;

  void implicit_typecast_arithmetic(
    exprt &expr,
    c_typet c_type);

  typet follow_with_qualifiers(const typet &src);

  // after follow_with_qualifiers
  virtual void implicit_typecast_followed(
    exprt &expr,
    const typet &src_type,
    const typet &orig_dest_type,
    const typet &dest_type);

  void do_typecast(exprt &dest, const typet &type);

  c_typet minimum_promotion(const typet &type) const;
};

/// GCC evaluates arithmetic on __bf16 in float and keeps the result in float
/// until it is converted to __bf16 by an assignment, a cast, or as argument or
/// return value; conversions to other types and further operations use the
/// value in float (excess precision, C11 5.2.4.2.2p9, with float as the
/// evaluation format of __bf16). We represent such a result of type __bf16 as
/// a conversion to __bf16 of the result in float, marked with
/// ID_C_bf16_excess_precision.
/// \param type: a type
/// \return whether \p type is __bf16
bool is_gcc_bf16_type(const typet &type);

/// \param expr: an expression
/// \return whether \p expr is the result of an operation on __bf16 that has
///   excess precision
bool has_gcc_bf16_excess_precision(const exprt &expr);

/// Replace \p expr by its value in float if it has excess precision.
/// \param [in,out] expr: an expression
void use_gcc_bf16_excess_precision(exprt &expr);

/// GCC also uses the value with excess precision in comparisons and in
/// conversions to types other than __bf16, while Clang rounds to __bf16
/// first (and only keeps the excess precision in further arithmetic).
/// \return whether to use the value with excess precision in comparisons and
///   conversions
bool gcc_bf16_excess_precision_in_conversions();

#endif // CPROVER_ANSI_C_C_TYPECAST_H
