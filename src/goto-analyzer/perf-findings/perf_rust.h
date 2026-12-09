/*******************************************************************\

Module: Performance findings: Rust standard collections

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings: Rust standard collections.
///
/// Kani compiles Rust to goto programs with the bodies of std, monomorphised.
/// The detectors cannot see the collections in that code: a Vec's length is
/// read through accessor calls (`Vec::len`), slices and strings are fat
/// pointers `{data, len}` passed by value, searches walk pointer pairs inside
/// std (`slice::contains` through `chunks_exact` and `Iterator::fold`), and
/// the length is set by `set_len(self, n)` from a value the caller computed.
///
/// This module describes the std operations by a table keyed on their
/// demangled paths (the symbols' pretty names without generic arguments):
/// what each costs in terms of the collection's length, and whether it grows
/// or shrinks it. It then
/// - rewrites calls of length accessors into reads of the length member
///   (`n = Vec::len(&v)` becomes `n = v.len`), so that index loops are
///   counted loops;
/// - follows views (`Deref::deref`, `as_slice`, `iter`, `chars`, ...) back
///   to the collection they view, and redirects searches of a view
///   (`v.contains(&x)`, `v.iter().position(..)`, `s.find(..)`) to a function
///   without a body whose summary walks the collection's length;
/// - gives the std functions in the table summaries from the table instead
///   of their bodies (`Vec::insert` walks and grows the length by 1,
///   `Vec::push` grows it by 1 at amortised constant cost, `Vec::remove`
///   walks and shrinks it, `HashMap::insert` costs a constant).
/// The rewritten model is only used by the detectors; it is not a faithful
/// program (searches return unconstrained values).

#ifndef CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_RUST_H
#define CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_RUST_H

#include <util/irep.h>

#include <cstddef>
#include <optional>
#include <string>

class goto_modelt;
class message_handlert;
class namespacet;
class perf_summary_databaset;
class typet;
struct perf_findingt;

/// What a std operation does to the collection its receiver points to.
enum class perf_rust_opt
{
  /// Returns the length (`Vec::len`, `str::len`).
  LEN,
  /// Returns whether the length is 0.
  IS_EMPTY,
  /// Returns a view or an iterator of the collection (`Deref::deref`,
  /// `as_slice`, `iter`, `chars`): what is searched through the result is
  /// the collection.
  VIEW,
  /// Walks the collection, in time linear in its length, without changing
  /// it (`contains`, `Iterator::position`, `str::find`, `to_vec`).
  WALK,
  /// Grows the length by one item at amortised constant cost (`push`).
  PUSH,
  /// Grows the length by a variable amount at a cost linear in what is
  /// added (`push_str`, `extend_from_slice`).
  APPEND,
  /// Walks (shifts) and grows by one (`Vec::insert`, `String::insert`).
  INSERT,
  /// Walks (shifts) and shrinks (`Vec::remove`, `drain`, `retain`).
  REMOVE,
  /// Shrinks at constant cost (`pop`, `swap_remove`, `VecDeque::pop_front`).
  POP,
  /// Sets the length to 0 or a smaller value (`clear`, `truncate`).
  CLEAR,
  /// Constant (expected) cost, may modify the receiver: hash map and set
  /// operations, `VecDeque::push_front`.
  CONSTANT
};

/// A row of the table.
struct perf_rust_operationt
{
  perf_rust_opt kind;
  /// For INSERT and REMOVE: the index of the argument that is the position
  /// (0 for `remove(0)`, a range for `drain`), if any.
  std::optional<std::size_t> position;
  /// True for collections where an operation at the front costs a constant
  /// (VecDeque): front operations are not shifts.
  bool deque = false;
  /// The index of the parameter that points to the collection: 0 (the
  /// receiver), or the buffer argument of `io::Read::read_to_end(&mut self,
  /// buf)`.
  std::size_t collection = 0;
};

/// \param pretty_name: the pretty name of a function symbol of a Kani
///   model, e.g. `std::vec::Vec::<u32>::insert` or
///   `<std::vec::Vec<u32> as std::ops::Deref>::deref`
/// \return the name without generic arguments and without the std, core
///   or alloc crate prefix, e.g. `vec::Vec::insert` or
///   `<vec::Vec as ops::Deref>::deref`
std::string perf_rust_std_name(const std::string &pretty_name);

/// \param function: a function of the model
/// \param ns: the namespace
/// \return the table row for \p function, if it is a std operation that the
///   table describes
std::optional<perf_rust_operationt>
perf_rust_operation(const irep_idt &function, const namespacet &ns);

/// How a std function computes its integer result from its arguments
/// (perf_rust_value_function).
enum class perf_rust_valuet
{
  /// The result is one of the arguments, converted or wrapped, or derived
  /// from one without shrinking it: `Option::expect`, `Result::unwrap`,
  /// `TryFrom::try_from`, `From::from`, `Ord::max`, `Ord::min`,
  /// `next_multiple_of`.
  PASS,
  /// The product of the two arguments: `checked_mul`, `saturating_mul`,
  /// `wrapping_mul`, `strict_mul`, `unchecked_mul` (also returning an
  /// Option).
  MULTIPLY,
  /// The sum of the two arguments (`checked_add` and the like).
  ADD,
  /// The first argument shifted left by the second (`checked_shl` and the
  /// like).
  SHIFT_LEFT,
  /// The smallest power of two not below the argument
  /// (`next_power_of_two`, `checked_next_power_of_two`).
  POWER_OF_TWO
};

/// \param function: a function of the model
/// \param ns: the namespace
/// \return how \p function computes its result, if it is one of the std
///   functions of perf_rust_valuet: the body facts follow a capacity
///   through them (`self.cap = u32::try_from((self.cap as
///   usize).checked_mul(2).expect(..).max(min_cap)).expect(..)` doubles
///   the capacity)
std::optional<perf_rust_valuet>
perf_rust_value_function(const irep_idt &function, const namespacet &ns);

/// \param function: a function of the model
/// \param ns: the namespace
/// \return true if \p function is `Option::is_none`, false if it is
///   `Option::is_some`, nothing otherwise
std::optional<bool>
perf_rust_option_test(const irep_idt &function, const namespacet &ns);

/// \return true if \p type is a Rust `Option` (a struct tag whose pretty
///   name is `std::option::Option<..>`)
bool perf_rust_option_type(const typet &type, const namespacet &ns);

/// \return true if the model was compiled from Rust by Kani (it has
///   v0-mangled functions with std pretty names)
bool perf_is_rust_model(const goto_modelt &goto_model);

/// Statistics of perf_rust_lower.
struct perf_rust_statisticst
{
  std::size_t accessors = 0;
  std::size_t views = 0;
  std::size_t searches = 0;
  /// Searches of suffix views (perf_tail.h) and the functions that return
  /// suffix views.
  std::size_t tail_searches = 0;
  std::size_t tail_accessors = 0;
  /// Calls of dispatchers specialised to a constant variant.
  std::size_t specialised_calls = 0;
  std::size_t table_functions = 0;
  /// Functions that return a view or iterator of their parameters'
  /// collections (`fn items(&self) -> impl Iterator + '_`).
  std::size_t view_accessors = 0;
  /// Iterator consumers whose closures are called in a loop added after
  /// the call, and the closure calls added.
  std::size_t closure_loops = 0;
  std::size_t closure_calls = 0;
  /// `for` loops over views whose `next` calls were counted against the
  /// collection's length.
  std::size_t counted_loops = 0;
  /// Calls through trait-object vtables replaced by direct calls of the
  /// functions the model stores in the vtable member.
  std::size_t devirtualised_calls = 0;
  /// Integer constants whose value does not fit their type, reduced modulo
  /// 2^width (Kani 0.68 writes the niche value of an uninhabited enum
  /// variant without wrapping it around the niche's type).
  std::size_t wide_constants = 0;
};

/// Rewrite the calls of std accessors and searches of views (see the file
/// comment) and add the summaries of the std functions in the table, and of
/// the functions without a body that the searches are redirected to, to
/// \p database.
perf_rust_statisticst
perf_rust_lower(goto_modelt &goto_model, perf_summary_databaset &database);

/// Replace the v0-mangled names of Rust functions (`_RNv...`) in the texts
/// of \p finding by their pretty names, for reports.
void perf_rust_demangle(perf_findingt &finding, const namespacet &ns);

#endif // CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_RUST_H
