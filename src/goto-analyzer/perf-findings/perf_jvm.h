/*******************************************************************\

Module: Performance findings: Java collections and strings

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings: JVM bytecode (Java, Kotlin) compiled by janalyzer.
///
/// `janalyzer --write-goto-binary` or `janalyzer --perf-findings` converts the
/// classes of a JAR without the JDK: the classes of java.util and java.lang
/// that the code calls are stubs without bodies (JBMC's models only cover
/// parts of java.lang, and are not loaded by janalyzer). Calls stay virtual
/// (`virtual_function identifier="java::java.util.List.contains:..."`) and
/// keep their left-hand sides.
///
/// This module describes the JDK and Kotlin standard library operations by a
/// table keyed on the receiver's class kind (array list, linked list, deque,
/// hash set or map, string, string builder) and the method's name and
/// parameter descriptor: what each costs in terms of the collection's size,
/// and whether it grows or shrinks it. The kind of a receiver whose static
/// type is an interface (`List`, `Collection`) is taken from the allocations
/// that flow into it, where they are visible (locals, and fields of which
/// all assignments in the model store allocations of one kind). It then
/// - rewrites calls of `size()` and `length()` into reads of a member `size`
///   of a synthetic struct type `java::perf$collection` (through a cast of
///   the receiver), and `isEmpty()` into a comparison of that member with
///   0, so that index loops are counted loops;
/// - redirects the other operations in the table to functions without a
///   body, `perf_jvm::<kind>.<method>:<descriptor>`, whose summaries walk,
///   grow or shrink that member (`ArrayList.contains` walks it,
///   `ArrayList.add` grows it by 1, `ArrayList.remove(int)` walks and
///   shrinks it, `HashSet.contains` costs a constant);
/// - turns loops over an iterator (`it = c.iterator()`, `it.hasNext()`,
///   `it.next()`, as `for (x : c)` compiles) into loops counted against the
///   size of `c`;
/// - rewrites `s = s + t` (StringConcatFactory, StringBuilder chains whose
///   first operand is `s`, String.concat, Kotlin's `plus` on collections),
///   where the result is assigned back to its first operand, into a call that
///   walks and grows the object `s` points to (the copy per append of F4);
/// - resolves the remaining virtual calls by the class hierarchy of the
///   model (calls with more than 16 implementations become calls of a
///   function without a body: unknown cost);
/// - gives the methods of the platform (JDK, Kotlin and Scala standard
///   libraries) that the table does not describe an unknown cost and writes
///   through their arguments only: they cannot write the fields of the
///   library's objects they are not given, unless through callbacks, which
///   are not followed.
/// The rewritten model is only used by the detectors.

#ifndef CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_JVM_H
#define CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_JVM_H

#include <util/irep.h>

#include "perf_rust.h"

#include <cstddef>
#include <map>
#include <optional>
#include <set>
#include <vector>

class goto_modelt;
class namespacet;
class perf_summary_databaset;
struct function_summaryt;
struct perf_findingt;

/// \return true if the model was converted from JVM bytecode (it has
///   functions of mode java)
bool perf_is_jvm_model(const goto_modelt &goto_model);

/// \param function: a function of the model
/// \param ns: the namespace
/// \return the table row for \p function, if it is one of the functions
///   without a body that perf_jvm_lower redirects table operations to
///   (`perf_jvm::ArrayList.remove:(I)`)
std::optional<perf_rust_operationt>
perf_jvm_operation(const irep_idt &function, const namespacet &ns);

/// Statistics of perf_jvm_lower.
struct perf_jvm_statisticst
{
  /// Calls of size(), length() and isEmpty() rewritten into member reads.
  std::size_t accessors = 0;
  /// Calls redirected to table functions.
  std::size_t table_calls = 0;
  /// Distinct table functions.
  std::size_t table_functions = 0;
  /// Receivers of interface type whose kind was resolved from allocations.
  std::size_t resolved_receivers = 0;
  /// Calls of table methods left alone because the receiver's kind is not
  /// known (`Collection.contains` on a parameter).
  std::size_t unresolved_receivers = 0;
  /// Iterator loops counted against a collection's size.
  std::size_t iterator_loops = 0;
  /// Concatenations assigned back to their first operand.
  std::size_t concatenations = 0;
  /// Virtual calls resolved to one function, to a dispatch over a few, or
  /// left as calls of a function without a body (too many targets).
  std::size_t direct_calls = 0;
  std::size_t dispatched_calls = 0;
  std::size_t opaque_calls = 0;
  /// Platform methods without a model given an unknown cost and writes
  /// through their arguments only.
  std::size_t platform_functions = 0;
};

/// Rewrite the model as described in the file comment and add the
/// summaries of the table functions to \p database.
/// \param [out] exported: the public and protected methods of the model,
///   the entry points for the size gating
/// \param recall: give receivers of type Collection or List whose
///   implementation is not known the costs of an ArrayList (the findings
///   that depend on it are reported with low confidence)
/// \param [out] bulk_calls: J1 findings (class F6, pattern J1): calls of
///   `removeAll` and `retainAll` with a list argument and of `containsAll`
///   on a list, whose JDK implementations search the list once per item
///   (with \p recall also for arguments of unknown implementation, with
///   low confidence)
perf_jvm_statisticst perf_jvm_lower(
  goto_modelt &goto_model,
  perf_summary_databaset &database,
  std::set<irep_idt> &exported,
  bool recall,
  std::vector<perf_findingt> &bulk_calls);

/// J1: the classes of the model that inherit a bulk operation of the JDK's
/// abstract collections whose implementation is quadratic for them:
/// - `containsAll` of a class derived from `AbstractCollection` that does
///   not override `contains` (nor `containsAll`): the inherited `contains`
///   walks the iterator, once per item of the argument;
/// - `removeIf`, `removeAll`, `retainAll`, `clear` and `removeRange` of a
///   class derived from `AbstractList` whose `remove(int)` moves the items
///   after the index (its summary has such a removal) and that does not
///   override its iterators: the inherited implementations remove one item
///   at a time through the iterator.
/// \param goto_model: the lowered model (perf_jvm_lower)
/// \param summaries: the function summaries of the model
/// \return one finding (class F6, pattern J1) per class and rule; the
///   finding's function is the inherited method, as a member of the class
std::vector<perf_findingt> perf_jvm_inherited_bulk(
  const goto_modelt &goto_model,
  const std::map<irep_idt, function_summaryt> &summaries);

/// \return true if \p finding depends on a receiver whose implementation
///   perf_jvm_lower assumed to be an ArrayList
bool perf_jvm_assumed_list(const perf_findingt &finding);

/// \return true if \p function is a method of the Java platform or of the
///   Kotlin and Scala standard libraries, other than a constructor, that the
///   table does not describe (`java::java.util.Iterator.remove:()V`):
///   perf_jvm_lower gives it writes through its arguments, an assumption
bool perf_jvm_platform_method(const irep_idt &function);

/// Replace the identifiers of Java methods (`java::p.C.m:(I)V`) in the texts
/// of \p finding by their pretty names (`p.C.m(int)`), for reports.
void perf_jvm_demangle(perf_findingt &finding, const namespacet &ns);

#endif // CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_JVM_H
