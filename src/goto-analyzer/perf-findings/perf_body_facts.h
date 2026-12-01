/*******************************************************************\

Module: Performance findings: facts about function bodies

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings: the facts about one function body that its
/// summary is computed from (perf_summary.cpp): its own writes, loops,
/// accumulating calls and return values, and its calls with their arguments
/// as access paths.

#ifndef CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_BODY_FACTS_H
#define CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_BODY_FACTS_H

#include <goto-programs/goto_program.h>

#include <analyses/natural_loops.h>

#include "perf_summary.h"

#include <map>
#include <optional>
#include <set>
#include <vector>

class function_contextt;

/// The integer parameters and the fields reachable from parameters that an
/// integer expression depends on.
struct perf_value_termst
{
  std::set<perf_patht> paths;
  std::set<std::size_t> parameters;
  /// Depends on something else (a local computed in a loop, a global).
  bool other = false;
};

/// A call in a function body, with its arguments in terms of the caller's
/// parameters.
struct perf_call_sitet
{
  goto_programt::const_targett instruction;
  irep_idt callee;
  /// The functions the call may call: the callee, or the candidates of a
  /// call through a function pointer; empty if not known.
  std::vector<irep_idt> targets;
  /// The effect of an untyped write through each argument.
  std::vector<perf_effectst> argument_writes;
  /// For each argument, the parameter whose object it points into, if it
  /// is exactly one.
  std::vector<std::optional<std::size_t>> pointer_parameter;
  /// For each argument, the parameter it is, if it is one.
  std::vector<std::optional<std::size_t>> value_parameter;
  /// For each pointer argument, the path of the object it points to.
  std::vector<std::optional<perf_patht>> object;
  /// For each integer argument, what its value depends on.
  std::vector<perf_value_termst> value;
  /// True if the call is on a one-time path of the function: guarded by a
  /// flag that the function sets (perf_body_factst::once).
  bool once = false;
  /// True if the call only runs when the function compares a size with a
  /// capacity (it resizes a growable array or a hash table): its cost is
  /// amortised over the additions.
  bool amortised = false;
};

/// Where a returned pointer comes from.
struct perf_return_sourcet
{
  enum class kindt
  {
    /// The unmodified value of a parameter.
    PARAMETER,
    /// A fresh allocation, or NULL.
    FRESH,
    /// The result of a call that is passed a parameter.
    CALL,
    /// The result of a call that may return fresh memory.
    CALL_FRESH,
    /// Anything else.
    OTHER
  };
  kindt kind = kindt::OTHER;
  /// PARAMETER and CALL: the parameter.
  std::size_t parameter = 0;
  /// CALL and CALL_FRESH: the callee; CALL: the index of the argument the
  /// parameter is passed as.
  irep_idt callee;
  std::size_t argument = 0;
  /// CALL: the call.
  std::optional<goto_programt::const_targett> call;
};

/// Facts about one function body used to compute its summary.
struct perf_body_factst
{
  perf_effectst own_effects;
  std::vector<perf_return_sourcet> return_sources;
  std::vector<perf_call_sitet> calls;
  /// Traversals by loops of the function itself.
  perf_traversalt own_traversal;
  std::vector<perf_accumulation_factt> own_accumulations;
  /// Cursors of the list walks of the function's loops: where the walk
  /// starts (rooted at a parameter) and the link it follows.
  std::map<irep_idt, std::pair<perf_patht, perf_fieldt>> cursors;
  /// The list walk whose cursor the function returns (the last element).
  std::optional<std::pair<perf_patht, perf_fieldt>> returns_last;
  perf_costt own_cost;
  std::map<perf_patht, std::string> grown_fields;
  /// Integer fields that the function assigns a value that does not grow
  /// from the old one (a constant, another value, or the old value wrapped
  /// by `%` or `&`), that it decreases, and that it compares with a
  /// constant (a capacity check).
  std::set<perf_patht> reset_fields;
  std::set<perf_patht> shrunk_fields;
  std::set<perf_patht> bounded_fields;
  /// The location numbers of the instructions on one-time paths: those
  /// that run only while a flag is unset, where the path sets the flag
  /// (`if(done) return; ...; done = 1;`). Growth, resets and cost on such
  /// paths happen once, not per call.
  std::set<unsigned> once;
  /// Integer fields that the function assigns a multiple of a value (a
  /// capacity that grows geometrically).
  std::set<perf_patht> scaled_fields;
  /// For each realloc-like call (index in `calls`): the block's path, the
  /// size terms, whether the size grows geometrically, and whether the
  /// result is stored back to the block's holder.
  struct reallocationt
  {
    std::size_t call;
    perf_patht block;
    perf_value_termst size;
    bool geometric = false;
    bool stored_back = false;
  };
  std::vector<reallocationt> reallocations;
  /// For each call to a STRING_APPEND or LIST_APPEND function (index in
  /// `calls`): whether its result is stored back to the target's holder.
  std::map<std::size_t, bool> stored_back;
  /// Lists into which the function links a node (function_summaryt::
  /// grown_lists), from its own code.
  std::set<perf_patht> grown_lists;
  /// Lists whose head holder the function's own code sets to NULL.
  std::set<perf_patht> reset_lists;
  /// The paths of own_cost.paths that are one bucket of an array of
  /// collections.
  std::map<perf_patht, perf_buckett> buckets;
  /// function_summaryt::returns_load, from the function's own code.
  std::optional<perf_patht> returns_load;
  /// Integer fields that the function saves and restores (`old = P; ...;
  /// P = old;`): it leaves them as they were, also if its callees reset
  /// them.
  std::set<perf_patht> restored_fields;
  /// The smallest constant (of at least 16) that the function compares each
  /// field of bounded_fields with.
  std::map<perf_patht, mp_integer> bounded_values;
  /// A comparison of a counter with a limit (perf_limit_testt), and the
  /// growth sites and calls of the function that only run on its edge where
  /// the counter is below the limit.
  struct guardt
  {
    perf_capt cap;
    std::set<unsigned> guarded;
  };
  std::vector<guardt> guards;
  /// A test of bits of a flag parameter, and the growth sites and calls that
  /// only run when one of the bits is set.
  struct flag_guardt
  {
    perf_flag_conditiont condition;
    std::set<unsigned> guarded;
  };
  std::vector<flag_guardt> flag_guards;
  /// The instructions of the function's own code that grow each location
  /// of grown_fields and each list of grown_lists (by location number).
  std::map<perf_patht, std::set<unsigned>> growth_sites;
  /// Tests whether a collection is empty (its head holder is NULL, or its
  /// size is 0), with the growth sites and calls that only run when it is
  /// (a lazy initialisation): the collection (a list, by its first
  /// element, or a size) and the location numbers.
  std::vector<std::pair<perf_patht, std::set<unsigned>>> empty_guards;
  /// Pointer members that the function's own code stores a value other
  /// than NULL in.
  std::set<perf_fieldt> switched_fields;
  /// function_summaryt::returns_scaled, from the function's own code.
  std::optional<std::size_t> returns_scaled;
};

/// A comparison of a counter with a limit in the condition of a branch:
/// on one edge of the branch, the counter is below the limit.
struct perf_limit_testt
{
  /// The counter as read, looking through local variables with a single
  /// definition and constant offsets (`n = p->count++; if(n >= max)` reads
  /// `p->count`): an integer member, dereference or array element, or a
  /// local variable.
  exprt counter;
  /// The limit: a constant of at least 2, an integer member, or an element
  /// of an array member at a constant index.
  exprt limit;
  /// The edge (the target or the next instruction) on which the counter is
  /// below the limit.
  goto_programt::const_targett below;
};

/// \param context: a function
/// \param g: a goto of the function with a condition
/// \return the comparisons of a counter with a limit that the condition of
///   \p g makes, each with the edge on which the counter is below the limit
std::vector<perf_limit_testt> perf_limit_tests(
  const function_contextt &context,
  goto_programt::const_targett g);

/// \param body: a function body
/// \param from: a goto of \p body
/// \param to: one of its successors
/// \return the location numbers of the instructions of \p body that are
///   reachable from its entry without the edge from \p from to \p to
std::set<unsigned> perf_reachable_without(
  const goto_programt &body,
  goto_programt::const_targett from,
  goto_programt::const_targett to);

/// \param context: a function
/// \param test: a comparison of a counter with a limit in the function
/// \return the cap that \p test checks, without its counter: the limit's
///   value or member, its text and the function; nothing if the limit is
///   neither a constant nor a member
std::optional<perf_capt>
perf_cap_of(const function_contextt &context, const perf_limit_testt &test);

/// \param argument: the argument passed for a flag parameter
/// \param mask: the bits that the callee tests
/// \return true if \p argument has one of the bits of \p mask set (a
///   constant, or an `|` of terms one of which is a constant with such a
///   bit, `F | secure`), false if it has none, nothing if not known
std::optional<bool>
perf_flag_set(const exprt &argument, const mp_integer &mask);

/// \param context: a function
/// \param local_flags: whether flags may be local variables (a local flag
///   makes a path one-time per call of the function, not across calls)
/// \param within: if given, only branches in this loop count
/// \return the location numbers of the instructions of \p context's
///   function on one-time paths: those reachable only through the edge of a
///   branch on a flag (a global or a member, or a local if \p local_flags)
///   taken while the flag is unset, on paths that set the flag to a
///   non-zero constant (`if(done) return; ...; done = 1;` or
///   `if(!done) { done = 1; ... }`)
std::set<unsigned> perf_once_region(
  const function_contextt &context,
  bool local_flags,
  const natural_loopst::loopt *within = nullptr);

/// The bound of a counted loop: a local counter that the loop only
/// increases (or only decreases) by constants, and an exit condition that
/// compares it with a bound.
struct perf_counted_boundt
{
  /// The counter.
  irep_idt counter;
  /// The expressions that the trip count is linear in: the bound of a loop
  /// that counts up (`i < e`), or the initial values of the counter of a
  /// loop that counts down to a constant (`i = e; while(i--)`).
  std::vector<exprt> bounds;
};

/// \param context: a function
/// \param loop: a loop of the function
/// \return the bound of \p loop, if it is a counted loop
std::optional<perf_counted_boundt> perf_counted_bound(
  const function_contextt &context,
  const natural_loopst::loopt &loop);

/// \param context: a function
/// \param expr: an expression of the function (an integer bound or a
///   pointer)
/// \return the bucket array, if \p expr reads (through local variables with
///   a single definition) an element of an array selected by an index that
///   is not a constant: `t->buckets[h % t->size]`, `&t->ht[i]`
std::optional<perf_buckett>
perf_bucket_of(const function_contextt &context, const exprt &expr);

/// Compute the facts about the body of \p context's function, using the
/// summaries of its callees that \p context has.
/// \param context: the function
/// \return the facts
perf_body_factst perf_body_facts(const function_contextt &context);

#endif // CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_BODY_FACTS_H
