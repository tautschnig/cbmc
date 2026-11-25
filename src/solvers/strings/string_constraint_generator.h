/*******************************************************************\

Module: Generates string constraints to link results from string functions
        with their arguments. This is inspired by the PASS paper at HVC'13:
        "PASS: String Solving with Parameterized Array and Interval Automaton"
        by Guodong Li and Indradeep Ghosh, which gives examples of constraints
        for several functions.

Author: Romain Brenguier, romain.brenguier@diffblue.com

\*******************************************************************/

/// \file
/// Generates string constraints to link results from string functions with
///   their arguments. This is inspired by the PASS paper at HVC'13: "PASS:
///   String Solving with Parameterized Array and Interval Automaton" by Guodong
///   Li and Indradeep Ghosh, which gives examples of constraints for several
///   functions.

#ifndef CPROVER_SOLVERS_REFINEMENT_STRING_CONSTRAINT_GENERATOR_H
#define CPROVER_SOLVERS_REFINEMENT_STRING_CONSTRAINT_GENERATOR_H

#include <util/constexpr.def>
#include <util/deprecate.h>
#include <util/namespace.h>
#include <util/refined_string_type.h>
#include <util/replace_expr.h>
#include <util/string_expr.h>

#include <solvers/strings/string_constraint.h>

#include "array_pool.h"
#include "string_float_format.h"

#include <functional>
#include <limits>
#include <set>
#include <string>
#include <vector>

class function_application_exprt;

/// Collection of constraints of different types: existential formulas,
/// universal formulas, and "not contains" (universal with one alternation).
struct string_constraintst final
{
  std::vector<exprt> existential;
  std::vector<string_constraintt> universal;
  std::vector<string_not_contains_constraintt> not_contains;
};

void merge(string_constraintst &result, string_constraintst other);

class string_constraint_generatort final
{
public:
  // This module keeps a list of axioms. It has methods which generate
  // string constraints for different string functions and add them
  // to the axiom list.

  string_constraint_generatort(
    const namespacet &ns,
    message_handlert &message_handler);

  std::pair<exprt, string_constraintst>
  add_axioms_for_function_application(const function_application_exprt &expr);

  symbol_generatort fresh_symbol;

  array_poolt array_pool;

  const namespacet ns;

  /// Associate array to pointer, and array to length
  /// \return an expression if the given function application is one of
  ///   associate pointer and associate length
  std::optional<exprt> make_array_pointer_association(
    const exprt &return_code,
    const function_application_exprt &expr);

  /// Warn that the axioms for \p function over-approximate its result, so
  /// that a counterexample may be spurious: \p reason says where. Each
  /// warning is given once.
  void
  approximation_warning(const std::string &function, const std::string &reason);

private:
  message_handlert &message_handler;
  std::set<std::pair<std::string, std::string>> approximation_warnings;

  exprt associate_array_to_pointer(
    const exprt &return_code,
    const function_application_exprt &f);

  exprt associate_length_to_array(
    const exprt &return_code,
    const function_application_exprt &f);

public:
  std::pair<exprt, string_constraintst> add_axioms_for_concat(
    const array_string_exprt &res,
    const array_string_exprt &s1,
    const array_string_exprt &s2);

  std::pair<exprt, string_constraintst> add_axioms_for_concat_substr(
    const array_string_exprt &res,
    const array_string_exprt &s1,
    const array_string_exprt &s2,
    const exprt &start_index,
    const exprt &end_index);
  std::pair<exprt, string_constraintst> add_axioms_for_insert(
    const array_string_exprt &res,
    const array_string_exprt &s1,
    const array_string_exprt &s2,
    const exprt &offset);
  std::pair<exprt, string_constraintst> add_axioms_for_string_of_int_with_radix(
    const array_string_exprt &res,
    const exprt &input_int,
    const exprt &radix,
    size_t max_size);

  string_constraintst add_constraint_on_characters(
    const array_string_exprt &s,
    const exprt &start,
    const exprt &end,
    const std::string &char_set);
  std::pair<exprt, string_constraintst>
  add_axioms_for_constrain_characters(const function_application_exprt &f);

  // The following functions add axioms for the returned value
  // to be equal to the result of the function given as argument.
  // They are not accessed directly from other classes: they call
  // `add_axioms_for_function_application` which determines which of
  // these methods should be called.

  std::pair<exprt, string_constraintst>
  add_axioms_for_char_at(const function_application_exprt &f);
  std::pair<exprt, string_constraintst>
  add_axioms_for_code_point_at(const function_application_exprt &f);

  std::pair<exprt, string_constraintst>
  add_axioms_for_code_point_before(const function_application_exprt &f);
  std::pair<exprt, string_constraintst>
  add_axioms_for_contains(const function_application_exprt &f);
  std::pair<exprt, string_constraintst>
  add_axioms_for_equals(const function_application_exprt &f);
  std::pair<exprt, string_constraintst>
  add_axioms_for_equals_ignore_case(const function_application_exprt &f);

  std::pair<exprt, string_constraintst>
  add_axioms_for_is_empty(const function_application_exprt &f);
  std::pair<exprt, string_constraintst> add_axioms_for_is_prefix(
    const array_string_exprt &prefix,
    const array_string_exprt &str,
    const exprt &offset);
  std::pair<exprt, string_constraintst> add_axioms_for_is_prefix(
    const function_application_exprt &f,
    bool swap_arguments);

  std::pair<exprt, string_constraintst> add_axioms_for_is_suffix(
    const function_application_exprt &f,
    bool swap_arguments);
  std::pair<exprt, string_constraintst>
  add_axioms_for_length(const function_application_exprt &f);
  std::pair<exprt, string_constraintst>
  add_axioms_for_empty_string(const function_application_exprt &f);

  std::pair<exprt, string_constraintst>
  add_axioms_for_copy(const function_application_exprt &f);

  std::pair<exprt, string_constraintst>
  add_axioms_for_concat_code_point(const function_application_exprt &f);
  std::pair<exprt, string_constraintst> add_axioms_for_constant(
    const array_string_exprt &res,
    irep_idt sval,
    const exprt &guard = true_exprt());

  std::pair<exprt, string_constraintst> add_axioms_for_delete(
    const array_string_exprt &res,
    const array_string_exprt &str,
    const exprt &start,
    const exprt &end);
  std::pair<exprt, string_constraintst>
  add_axioms_for_delete(const function_application_exprt &f);
  std::pair<exprt, string_constraintst>
  add_axioms_for_delete_char_at(const function_application_exprt &expr);

  std::pair<exprt, string_constraintst> add_axioms_for_cprover_string(
    const array_string_exprt &res,
    const exprt &arg,
    const exprt &guard);
  std::pair<exprt, string_constraintst>
  add_axioms_from_literal(const function_application_exprt &f);

  std::pair<exprt, string_constraintst> add_axioms_for_string_of_int(
    const array_string_exprt &res,
    const exprt &input_int,
    size_t max_size);
  std::pair<exprt, string_constraintst>
  add_axioms_from_int_hex(const array_string_exprt &res, const exprt &i);
  std::pair<exprt, string_constraintst>
  add_axioms_from_int_hex(const function_application_exprt &f);
  std::pair<exprt, string_constraintst>
  add_axioms_from_long(const function_application_exprt &f);
  std::pair<exprt, string_constraintst>
  add_axioms_from_bool(const function_application_exprt &f);
  std::pair<exprt, string_constraintst>
  add_axioms_from_bool(const array_string_exprt &res, const exprt &b);
  std::pair<exprt, string_constraintst>
  add_axioms_from_char(const function_application_exprt &f);
  std::pair<exprt, string_constraintst>
  add_axioms_from_char(const array_string_exprt &res, const exprt &c);
  std::pair<exprt, string_constraintst> add_axioms_for_index_of(
    const array_string_exprt &str,
    const exprt &c,
    const exprt &from_index);
  std::pair<exprt, string_constraintst> add_axioms_for_index_of(
    const array_string_exprt &str,
    const std::function<exprt(const exprt &)> &matches,
    const exprt &from_index);
  std::pair<exprt, string_constraintst>
  add_axioms_for_index_of_set(const function_application_exprt &f);
  std::pair<exprt, string_constraintst>
  add_axioms_for_last_index_of_set(const function_application_exprt &f);
  std::pair<exprt, string_constraintst> add_axioms_for_index_of_string(
    const array_string_exprt &haystack,
    const array_string_exprt &needle,
    const exprt &from_index);
  std::pair<exprt, string_constraintst>
  add_axioms_for_index_of(const function_application_exprt &f);
  std::pair<exprt, string_constraintst> add_axioms_for_last_index_of_string(
    const array_string_exprt &haystack,
    const array_string_exprt &needle,
    const exprt &from_index);
  std::pair<exprt, string_constraintst> add_axioms_for_last_index_of(
    const array_string_exprt &str,
    const exprt &c,
    const exprt &from_index);
  std::pair<exprt, string_constraintst> add_axioms_for_last_index_of(
    const array_string_exprt &str,
    const std::function<exprt(const exprt &)> &matches,
    const exprt &from_index);

  std::pair<exprt, string_constraintst>
  add_axioms_for_last_index_of(const function_application_exprt &f);

  /// The string of a floating-point value (see format_float): for a constant
  /// value, axioms make it exact; otherwise it is recorded in
  /// float_conversions, for the refinement to check in each model.
  std::pair<exprt, string_constraintst> add_axioms_for_string_of_float(
    const function_application_exprt &f,
    float_formatt format);

  string_constraintst float_string_axioms(
    const array_string_exprt &res,
    const exprt &value,
    float_formatt format);

  /// A conversion of a floating-point value to a string whose result the
  /// axioms leave open.
  struct float_conversiont
  {
    exprt value;
    array_string_exprt result;
    float_formatt format;
    /// Where the conversion happens (see string_dependenciest).
    exprt guard = true_exprt{};
    /// For a conversion of java.util.Formatter, its conversion ('e', 'f',
    /// 'g' or 'a', see java_format_float) rather than \ref format, and its
    /// precision.
    char java_conversion = 0;
    int java_precision = -1;
  };
  std::vector<float_conversiont> float_conversions;

  /// A conversion of an integer to a string with a known radix
  /// (add_axioms_for_string_of_int_with_radix): two of them of the same
  /// radix with equal strings have equal integers (see there).
  struct string_of_integert
  {
    array_string_exprt string;
    exprt integer;
    unsigned long radix;
    std::size_t max_size;
    /// Where the conversion happens (see string_dependenciest).
    exprt guard = true_exprt{};
  };
  std::vector<string_of_integert> strings_of_integers;

  /// What java.util.Formatter prints for the double \p value with the
  /// conversion \p conversion and the precision \p precision (see
  /// java_format_float): exact for a constant value, and otherwise recorded
  /// in float_conversions for the refinement.
  string_constraintst add_axioms_for_java_format_float(
    const array_string_exprt &res,
    const exprt &value,
    char conversion,
    int precision);

  std::pair<exprt, string_constraintst>
  add_axioms_for_replace(const function_application_exprt &f);
  std::pair<exprt, string_constraintst>
  add_axioms_for_set_length(const function_application_exprt &f);

  /// \todo The specification may not be correct for the case where the
  /// string is shorter than end. An actual java program should throw an
  /// exception in that case.
  std::pair<exprt, string_constraintst> add_axioms_for_substring(
    const array_string_exprt &res,
    const array_string_exprt &str,
    const exprt &start,
    const exprt &end);
  std::pair<exprt, string_constraintst>
  add_axioms_for_substring(const function_application_exprt &f);

  std::pair<exprt, string_constraintst>
  add_axioms_for_trim(const function_application_exprt &f);

  std::pair<exprt, string_constraintst>
  add_axioms_for_python_strip(const function_application_exprt &f);

  /// Generic strip: remove a maximal run of \p is_strippable characters from
  /// the front (if \p strip_front) and/or back (if \p strip_back) of \p str,
  /// producing \p res. Parameterised over the strippable-character predicate
  /// and the two sides, this subsumes Java `trim` (predicate c <= ' ', both
  /// sides) and Python `strip`/`lstrip`/`rstrip` (a whitespace predicate and a
  /// side mode). \p is_strippable maps a character expression to a bool
  /// expression that holds iff the character may be stripped.
  std::pair<exprt, string_constraintst> add_axioms_for_strip(
    const array_string_exprt &str,
    const array_string_exprt &res,
    const std::function<exprt(const exprt &)> &is_strippable,
    bool strip_front,
    bool strip_back,
    const typet &result_type);

  std::pair<exprt, string_constraintst> add_axioms_for_code_point(
    const array_string_exprt &res,
    const exprt &code_point);
  std::pair<exprt, string_constraintst>
  add_axioms_for_char_literal(const function_application_exprt &f);

  /// Add axioms corresponding the String.codePointCount java function
  /// \todo This function is underspecified, we do not compute the exact value
  /// but over approximate it.
  /// \deprecated This is Java specific and should be implemented in Java.
  DEPRECATED(SINCE(2017, 10, 5, "Java specific, should be implemented in Java"))
  std::pair<exprt, string_constraintst>
  add_axioms_for_code_point_count(const function_application_exprt &f);
  std::pair<exprt, string_constraintst>
  add_axioms_for_is_ascii(const function_application_exprt &f);
  std::pair<exprt, string_constraintst>
  add_axioms_for_format_error(const function_application_exprt &f);
  std::pair<exprt, string_constraintst>
  add_axioms_for_format_uses(const function_application_exprt &f);
  std::pair<exprt, string_constraintst>
  add_axioms_for_format_calls(const function_application_exprt &f);
  std::pair<exprt, string_constraintst>
  add_axioms_for_format_numbers(const function_application_exprt &f);

  /// Add axioms corresponding the String.offsetByCodePointCount java function
  /// \todo This function is underspecified, it should return the index within
  /// this String that is offset from the given first argument by second
  /// argument code points and we approximate this by saying the result is
  /// between index + offset and index + 2 * offset.
  /// \deprecated This is Java specific and should be implemented in Java.
  DEPRECATED(SINCE(2017, 10, 5, "Java specific, should be implemented in Java"))
  std::pair<exprt, string_constraintst>
  add_axioms_for_offset_by_code_point(const function_application_exprt &f);

  /// \param constrained_length: the length up to which the value is
  ///   constrained (0: \p max_string_length)
  string_constraintst add_axioms_for_characters_in_integer_string(
    const exprt &input_int,
    const typet &type,
    const bool strict_formatting,
    const array_string_exprt &str,
    const std::size_t max_string_length,
    const exprt &radix,
    const unsigned long radix_ul,
    std::size_t constrained_length = 0);
  std::vector<exprt> get_conjuncts_for_correct_number_format(
    const array_string_exprt &str,
    const exprt &radix_as_char,
    const unsigned long radix_ul,
    const std::size_t max_size,
    const bool strict_formatting);
  std::pair<exprt, string_constraintst>
  add_axioms_for_parse_int(const function_application_exprt &f);
  std::pair<exprt, string_constraintst>
  add_axioms_for_is_valid_int(const function_application_exprt &f);
  std::pair<exprt, string_constraintst>
  add_axioms_for_compare_to(const function_application_exprt &f);

  std::pair<exprt, string_constraintst> combine_results(
    std::pair<exprt, string_constraintst> result1,
    std::pair<exprt, string_constraintst> result2);

  /// Argument block for parseInt and cousins, common to parseInt itself and
  /// CProverString.isValidInt
  struct parseint_argumentst
  {
    /// String being parsed
    array_string_exprt str;
    /// Radix, as parseInt's result type
    exprt radix;
    /// Radix as an unsigned long (or 0 if unknown)
    unsigned long radix_ul;
    /// Max string length (assuming no leading zeroes) considering the radix
    // (or pessimistic assumption of base-2 if unknown) and result type. For
    // example, the longest possible decimal int64 is 16 characters long in hex.
    std::size_t max_string_length;
    /// The length up to which the value is constrained: max_string_length,
    /// or less when parseInt is given a third argument (strings that are
    /// longer get an unconstrained value).
    std::size_t constrained_length;
  };

  parseint_argumentst unpack_parseint_arguments(
    const function_application_exprt &f,
    const typet &target_int_type);
};

exprt length_constraint_for_concat_char(
  const array_string_exprt &res,
  const array_string_exprt &s1,
  array_poolt &array_pool);
exprt length_constraint_for_concat(
  const array_string_exprt &res,
  const array_string_exprt &s1,
  const array_string_exprt &s2,
  array_poolt &array_pool);
exprt length_constraint_for_concat_substr(
  const array_string_exprt &res,
  const array_string_exprt &s1,
  const array_string_exprt &s2,
  const exprt &start,
  const exprt &end,
  array_poolt &array_pool);

size_t max_printed_string_length(const typet &type, unsigned long ul_radix);

exprt is_positive(const exprt &x);

/// \return expression representing the minimum of two expressions
exprt minimum(const exprt &a, const exprt &b);

/// \return expression representing the maximum of two expressions
exprt maximum(const exprt &a, const exprt &b);

/// \return Boolean true when the sum of the two expressions overflows
exprt sum_overflows(const plus_exprt &sum);

// Type used by primitives to signal errors
signedbv_typet get_return_code_type();

exprt zero_if_negative(const exprt &expr);

/// The character of \p s if it is a constant string of length one.
/// Searching for it as a character needs only universal axioms, where a
/// string needle needs not-contains axioms, which are instantiated over
/// pairs of index terms and are much more expensive.
std::optional<exprt> single_constant_character(const array_string_exprt &s);

exprt is_digit_with_radix(
  const exprt &chr,
  const bool strict_formatting,
  const exprt &radix_as_char,
  const unsigned long radix_ul);

exprt get_numeric_value_from_character(
  const exprt &chr,
  const typet &char_type,
  const typet &type,
  const bool strict_formatting,
  unsigned long radix_ul);

#endif
