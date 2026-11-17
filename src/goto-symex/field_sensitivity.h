/*******************************************************************\

Module: Field-sensitive SSA

Author: Michael Tautschnig

\*******************************************************************/

#ifndef CPROVER_GOTO_SYMEX_FIELD_SENSITIVITY_H
#define CPROVER_GOTO_SYMEX_FIELD_SENSITIVITY_H

#include <util/mp_arith.h>
#include <util/ssa_expr.h>
#include <util/std_types.h>

#include <limits>
#include <optional>
#include <unordered_map>

class byte_extract_exprt;
class namespacet;
class goto_symex_statet;
class symex_targett;
class value_sett;

class field_sensitive_ssa_exprt : public exprt
{
public:
  field_sensitive_ssa_exprt(const ssa_exprt &ssa, exprt::operandst &&fields)
    : exprt(ID_field_sensitive_ssa, ssa.type(), std::move(fields))
  {
    add(ID_expression, ssa);
  }

  const ssa_exprt &get_object_ssa() const
  {
    return static_cast<const ssa_exprt &>(find(ID_expression));
  }
};

template <>
inline bool can_cast_expr<field_sensitive_ssa_exprt>(const exprt &base)
{
  return base.id() == ID_field_sensitive_ssa;
}

inline const field_sensitive_ssa_exprt &
to_field_sensitive_ssa_expr(const exprt &expr)
{
  PRECONDITION(expr.id() == ID_field_sensitive_ssa);
  const field_sensitive_ssa_exprt &ret =
    static_cast<const field_sensitive_ssa_exprt &>(expr);
  return ret;
}

inline field_sensitive_ssa_exprt &to_field_sensitive_ssa_expr(exprt &expr)
{
  PRECONDITION(expr.id() == ID_field_sensitive_ssa);
  field_sensitive_ssa_exprt &ret =
    static_cast<field_sensitive_ssa_exprt &>(expr);
  return ret;
}

/// Control granularity of object accesses
///
/// [Field sensitivity](\ref field_sensitivityt) is a transformation of the
/// instructions goto-program which mainly replaces some expressions by symbols
/// but can also add assignments to the target equations produced by symbolic
/// execution.
/// The main goal of this transformation is to allow more constants to be
/// propagated during symbolic execution.
/// Note that field sensitivity is not applied as a single pass over the
/// whole goto program but instead applied as the symbolic execution unfolds.
///
/// On a high level, field sensitivity replaces member operators, and array
/// accesses with atomic symbols representing a field when possible.
/// In cases where this is not immediately possible, like struct assignments,
/// some things need to be added.
/// The possible cases are described below.
///
/// ### Member access
/// A member expression `struct_expr.field_name` is replaced by the
/// symbol `struct_expr..field_name`; note the use of `..` to visually
/// distinguish the symbol from the member expression. This is valid for
/// both lvalues and rvalues. See \ref field_sensitivityt::apply.
///
/// ### Symbols representing structs
/// In an rvalue, a symbol struct_expr which has a struct type with fields
/// field1, field2, etc, will be replaced by
/// `{struct_expr..field_name1; struct_expr..field_name2; …}`.
/// See \ref field_sensitivityt::get_fields.
///
/// ### Assignment to a struct
/// When the symbol is on the left-hand-side, for instance for an assignment
/// `struct_expr = other_struct`, the assignment is replaced by a sequence
/// of assignments:
/// `struct_expr..field_name1 = other_struct..field_name1;`
/// `struct_expr..field_name2 = other_struct..field_name2;` etc.
/// See \ref field_sensitivityt::field_assignments.
///
/// ### Array access
/// An index expression `array[index]` when index is constant and array has
/// constant size is replaced by the symbol `array[[index]]`; note the use
/// of `[[` and `]]` to visually distinguish the symbol from the index
/// expression.
/// When `index` is not a constant, `array[index]` is replaced by
///  `{array[[0]]; array[[1]]; …index]`.
/// Note that this process does not apply to arrays whose size is not constant
/// or whose size exceed the bound \c max_field_sensitivity_array_size, nor to
/// arrays whose elements would together have more than the square of that
/// bound of fields (as nested arrays, each of them small, multiply).
/// See \ref field_sensitivityt::apply.
///
/// ### Constant objects
/// Neither member access nor array access divides an object of static
/// lifetime that is declared as a const-qualified struct or as an array of
/// const-qualified elements. These are typically tables that are initialised
/// with constants and never written, whose constant value is propagated as a
/// whole, which is as precise as propagating the values of their fields or
/// elements and saves an assignment per field or element. Writes to them,
/// which casting away const permits in C, remain sound: they update the
/// object as a whole, as for arrays that are too large. The decision rests
/// on the declaration in the symbol table, not on the type of an expression,
/// as the qualifiers of the latter may differ between uses of the same
/// object, while all uses must agree on whether the object is divided.
///
/// ### Symbols representing arrays
/// In an rvalue, a symbol `array` which has array type will be replaced by
/// `{array[[0]]; array[[1]]; …}[index]`.
/// See \ref field_sensitivityt::get_fields.
///
/// ### Assignment to an array
/// When the array symbol is on the left-hand-side, for instance for
/// an assignment `array = other_array`, the assignment is replaced by a
/// sequence of assignments:
/// `array[[0]] = other_array[[0]]`;
/// `array[[1]] = other_array[[1]]`; etc.
/// See \ref field_sensitivityt::field_assignments.
///
/// ### Arrays of structs
/// An array of structs that is not divided into its elements (its size is
/// not constant, or it is too large) is divided by member instead: each
/// member `m` of the struct has an array of its own, the SSA symbol
/// `array..m`, whose element `i` is member `m` of element `i` of the array.
/// `array[i].m` is replaced by `array..m[i]`, the array in an rvalue by
/// `[{array..m1[j], array..m2[j], …} | j]`, and an assignment to the array
/// by an assignment to each member's array. A wide member (such as an array
/// of pointers) then costs only the elements that are read rather than all
/// its bits for each element, and accesses of different members are
/// accesses of different objects.
/// See \ref field_sensitivityt::is_divided_by_member.
class field_sensitivityt
{
public:
  /// \param max_array_size: maximum size for which field sensitivity will be
  ///   applied to array cells
  /// \param should_simplify: simplify expressions
  /// \param language_mode: mode of the language that expressions belong to.
  field_sensitivityt(
    std::size_t max_array_size,
    bool should_simplify,
    const irep_idt &language_mode)
    : max_field_sensitivity_array_size(max_array_size),
      should_simplify(should_simplify),
      language_mode(language_mode)
  {
  }

  /// Assign to the individual fields of a non-expanded symbol \p lhs. This is
  /// required whenever prior steps have updated the full object rather than
  /// individual fields, e.g., in case of assignments to an array at an unknown
  /// index.
  /// \param ns: a namespace to resolve type symbols/tag types
  /// \param state: symbolic execution state
  /// \param lhs: non-expanded symbol
  /// \param rhs: right-hand-side value that was used in the preceding update of
  ///   the full object
  /// \param target: symbolic execution equation store
  /// \param allow_pointer_unsoundness: allow pointer unsoundness
  /// \param updated_bytes: if set, the assignment only changes these bytes
  ///   of \p lhs (offset and size), e.g., when it writes a byte of a union
  ///   through a cast pointer: fields outside them are not assigned (they
  ///   keep their values, and are neither read nor written).
  void field_assignments(
    const namespacet &ns,
    goto_symex_statet &state,
    const ssa_exprt &lhs,
    const exprt &rhs,
    symex_targett &target,
    bool allow_pointer_unsoundness,
    const std::optional<std::pair<mp_integer, mp_integer>> &updated_bytes = {})
    const;

  /// Turn an expression \p expr into a field-sensitive SSA expression.
  /// Field-sensitive SSA expressions have individual symbols for each
  /// component. While the exact granularity is an implementation detail,
  /// possible implementations translate a struct-typed symbol into a struct of
  /// member expressions, or an array-typed symbol into an array of index
  /// expressions. Such expansions are not possible when the symbol is to be
  /// written to (i.e., \p write is true); in such a case only translations from
  /// existing member or index expressions into symbols are performed.
  /// \param ns: a namespace to resolve type symbols/tag types
  /// \param [in,out] state: symbolic execution state
  /// \param expr: an expression to be (recursively) transformed.
  /// \param write: set to true if the expression is to be used as an lvalue.
  /// \return the transformed expression
  [[nodiscard]] exprt
  apply(const namespacet &ns, goto_symex_statet &state, exprt expr, bool write)
    const;
  /// \copydoc apply(const namespacet&,goto_symex_statet&,exprt,bool) const
  [[nodiscard]] exprt apply(
    const namespacet &ns,
    goto_symex_statet &state,
    ssa_exprt expr,
    bool write) const;

  /// Compute an expression representing the individual components of a
  /// field-sensitive SSA representation of \p ssa_expr. When
  /// \p disjoined_fields_only is false, the resulting expression must be
  /// handled with care as it will have multiple operands but empty `id()`.
  /// \param ns: a namespace to resolve type symbols/tag types
  /// \param [in,out] state: symbolic execution state
  /// \param ssa_expr: the expression to evaluate
  /// \param disjoined_fields_only: whether to expand unions (`false`) or not
  ///   (`true`)
  /// \return Expanded expression; for example, for a \p ssa_expr of some struct
  ///   type, a `struct_exprt` with each component now being an SSA expression
  ///   is built.
  [[nodiscard]] exprt get_fields(
    const namespacet &ns,
    goto_symex_statet &state,
    const ssa_exprt &ssa_expr,
    bool disjoined_fields_only) const;

  /// Determine whether \p expr would translate to an atomic SSA expression
  /// (returns false) or a composite object made of several SSA expressions as
  /// components (such as a struct with each member becoming an individual SSA
  /// expression, return true in this case).
  /// \param ns: a namespace, to look up the object that \p expr is part of
  /// \param expr: the expression to evaluate
  /// \param disjoined_fields_only: whether to expand unions (`false`) or not
  ///   (`true`)
  /// \return False, if and only if, \p expr would be a single field-sensitive
  /// SSA expression.
  [[nodiscard]] bool is_divisible(
    const namespacet &ns,
    const ssa_exprt &expr,
    bool disjoined_fields_only) const;

  /// Whether an array of \p type is divided by member: its elements are
  /// structs, and it is not divided into its elements (its size is not
  /// constant, or too large). Each member of the struct then has an array
  /// of its own, the array of that member of all elements, whose SSA
  /// symbol is named `array..member` (see \ref field_sensitivityt).
  [[nodiscard]] bool
  is_divided_by_member(const namespacet &ns, const typet &type) const;

  /// If \p expr is a member of an element of an array that is divided by
  /// member (`array[i].m1.m2`, see \ref is_divided_by_member), the element
  /// of the array of that member: `array..m1..m2[i]`, where the symbol of
  /// that array is renamed to L2 if \p rename_to_l2 holds. Otherwise
  /// nothing.
  [[nodiscard]] std::optional<exprt> member_of_element(
    const namespacet &ns,
    goto_symex_statet &state,
    const exprt &expr,
    bool rename_to_l2) const;

private:
  const std::size_t max_field_sensitivity_array_size;

  const bool should_simplify;
  const irep_idt &language_mode;

  /// The number of fields of types, see fields_of.
  mutable std::unordered_map<typet, std::size_t, irep_hash> fields_cache;

  /// The number of fields (individual SSA expressions) that an object of
  /// \p type divides into, at most max_divided_fields() + 1.
  std::size_t fields_of(const namespacet &ns, const typet &type) const;

  /// The maximal number of fields that an array divides into.
  std::size_t max_divided_fields() const
  {
    const std::size_t n = max_field_sensitivity_array_size;
    return n != 0 && n > std::numeric_limits<std::size_t>::max() / n
             ? std::numeric_limits<std::size_t>::max() - 1
             : n * n;
  }

  /// Whether an array of \p size elements of type \p element_type is
  /// divided into fields: \p size is at most
  /// max_field_sensitivity_array_size, and the elements have at most
  /// max_divided_fields() fields.
  bool is_divisible_array(
    const namespacet &ns,
    const mp_integer &size,
    const typet &element_type) const;

  /// \p updated_bytes: see field_assignments; \p offset: the byte offset
  /// of \p lhs_fs within the assigned object, if known.
  void field_assignments_rec(
    const namespacet &ns,
    goto_symex_statet &state,
    const exprt &lhs_fs,
    const exprt &ssa_rhs,
    symex_targett &target,
    bool allow_pointer_unsoundness,
    const std::optional<std::pair<mp_integer, mp_integer>> &updated_bytes,
    const std::optional<mp_integer> &offset) const;

  [[nodiscard]] exprt simplify_opt(
    exprt e,
    const value_sett &value_set,
    const namespacet &ns) const;

  /// \copydoc apply(const namespacet&,goto_symex_statet&,exprt,bool) const
  [[nodiscard]] exprt apply_byte_extract(
    const namespacet &ns,
    goto_symex_statet &state,
    const byte_extract_exprt &expr,
    bool write) const;

  /// The arrays of the members of \p array (an array divided by member, see
  /// \ref is_divided_by_member), as a field_sensitive_ssa_exprt whose
  /// operands are those of get_fields (with \p disjoined_fields_only) for
  /// each member's array, or recursively the same for those that are
  /// divided by member; renamed to L2 if \p array is or \p rename_to_l2.
  [[nodiscard]] exprt get_member_arrays(
    const namespacet &ns,
    goto_symex_statet &state,
    const ssa_exprt &array,
    bool disjoined_fields_only,
    bool rename_to_l2 = false) const;

  /// The value of \p array, an array divided by member, at \p index, given
  /// the arrays of its members \p member_arrays (see get_member_arrays).
  [[nodiscard]] exprt element_of_member_arrays(
    const namespacet &ns,
    const exprt &member_arrays,
    const exprt &index) const;

  /// The array of member \p component of the elements of \p value, an array
  /// that is divided by member.
  [[nodiscard]] exprt member_array_of(
    const namespacet &ns,
    goto_symex_statet &state,
    const exprt &value,
    const struct_typet::componentt &component) const;
};

#endif // CPROVER_GOTO_SYMEX_FIELD_SENSITIVITY_H
