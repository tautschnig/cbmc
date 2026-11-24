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

#endif // CPROVER_ANSI_C_C_TYPECAST_H
