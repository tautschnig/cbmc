/*******************************************************************\

Module: Performance findings: function summaries

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings: function summaries.
///
/// For every function with a body, the summary describes, in terms of the
/// objects its parameters point to:
/// - its effects on the caller's memory: input/output, allocation, writes
///   through arguments, writes to members of struct types (field-based,
///   see perf_path.h) and to globals, or unknown;
/// - its traversals: loops (or calls) that read an object reachable from a
///   parameter in time linear in its size, as array scans or list walks;
/// - its accumulations: appends to a string or list reachable from a
///   parameter at a cost linear in its size, and reallocations of a block
///   reachable from a parameter that grow it by an additive amount;
/// - a cost class (constant, linear in the size of objects or the value of
///   fields reachable from parameters, or unknown; counted loops are linear
///   in their bound) and the fields whose value it increases;
/// - the lists it links a node into, the collections that one call both
///   walks and grows (steps, also through function pointers), and which of
///   the walked collections are one bucket of an array of collections;
/// - whether it returns (the start of) an argument's object, or fresh
///   memory.
/// Summaries are computed bottom-up over the strongly connected components
/// of the call graph. Library functions are described by the tables in
/// perf_library.cpp instead. Summaries can be written to and read from JSON
/// files, so that a library's summaries are available when analysing its
/// clients, and functions whose code is copied into several models are
/// analysed once.

#ifndef CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_SUMMARY_H
#define CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_SUMMARY_H

#include <util/invariant.h>
#include <util/mp_arith.h>

#include "perf_address_space.h"
#include "perf_function_pointers.h"
#include "perf_library.h"
#include "perf_library_ops.h"
#include "perf_memory_facts.h"
#include "perf_path.h"

#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

class goto_functiont;
class goto_functionst;
class messaget;
class namespacet;

/// Functions with at most this many instructions are always analysed.
static const std::size_t perf_max_function_instructions = 10000;

/// Larger functions, up to this many instructions, are analysed if the
/// estimate of perf_alias_cells is at most perf_max_alias_cells: the memory
/// needed by local_may_aliast grows with the product of the number of
/// instructions and the number of pointer-valued objects (one union-find
/// node of 8 bytes per object and location). The effects of the functions
/// that are not analysed are taken to be unknown.
static const std::size_t perf_max_large_function_instructions = 100000;
static const std::size_t perf_max_alias_cells = 150000000;
/// ... and if the estimate of perf_dominator_cells is at most this: the
/// dominator sets of cfg_dominators_templatet (one tree node of about 48
/// bytes per entry), which natural_loopst computes, grow with the depth of
/// the dominator tree, quadratically in long straight-line code.
static const std::size_t perf_max_dominator_cells = 40000000;

/// \param goto_function: a function of the model
/// \return an estimate of the number of union-find nodes that
///   local_may_aliast allocates for \p goto_function: its instructions times
///   the pointer-typed symbols and address-taken objects it mentions
std::size_t perf_alias_cells(const goto_functiont &goto_function);

/// \param goto_function: a function of the model
/// \return the number of entries of the dominator sets of the instructions
///   of \p goto_function (the sum of their depths in the dominator tree)
std::size_t perf_dominator_cells(const goto_functiont &goto_function);

/// \param goto_function: a function of the model
/// \return true if \p goto_function is analysed: it has a body of at most
///   perf_max_function_instructions instructions, or of at most
///   perf_max_large_function_instructions whose perf_alias_cells and
///   perf_dominator_cells are at most perf_max_alias_cells and
///   perf_max_dominator_cells
bool perf_analysed(const goto_functiont &goto_function);

/// An accumulation that a function performs on an object reachable from one
/// of its parameters, each time it is called.
struct perf_accumulation_factt
{
  /// STRING_APPEND, LIST_APPEND or REALLOC.
  perf_accumulationt kind = perf_accumulationt::STRING_APPEND;
  /// The accumulated object (the string, the first node of the list, the
  /// block), rooted at a parameter, e.g. `p0->content->*`.
  perf_patht object;
  /// LIST_APPEND: the link member that the walk follows.
  perf_fieldt link;
  /// REALLOC: the location of the size that the new size is computed from,
  /// e.g. `p0->nfactors`.
  std::optional<perf_patht> counter;
  /// REALLOC: how much the function increases the counter, as source text;
  /// empty if it does not (the caller may).
  std::string increment;
  /// The function the accumulation happens in, if not this one.
  irep_idt via;

  bool operator<(const perf_accumulation_factt &other) const;
};

/// An append to a string with a cache (text merging, F8): the function
/// appends to `target` by copying it (a call that accumulates into it) only
/// on one edge of a test of members of another object (`cache`, e.g.
/// libxslt's `ctxt->lasttext == target->content`, libxml2's
/// `ctxt->nodemem != 0`); on the other edge it appends in place. Its own
/// code also writes the cache members (it re-establishes the cache after
/// copying).
struct perf_cached_appendt
{
  /// The string, rooted at a parameter, e.g. `*p1->content`.
  perf_patht target;
  /// The tested members (field-based), other than those of the target's
  /// path and of its node type.
  std::set<perf_fieldt> cache;
  /// If the test compares a cache member (`invalid_field`) with a constant
  /// and the copying edge is the one on which they are equal: the constant
  /// (assigning it disables the in-place append).
  std::optional<mp_integer> invalid;
  perf_fieldt invalid_field;
  /// The function with the test, and the copying call as text with its
  /// line, for notes.
  irep_idt function;
  std::string slow;

  bool operator<(const perf_cached_appendt &other) const;
};

/// The cost of a call, as a function of its arguments.
struct perf_costt
{
  enum class classt
  {
    /// Independent of the arguments.
    CONSTANT,
    /// Linear in the size of the objects, or the value of the integer
    /// fields, in `paths`, and in the value of the integer parameters in
    /// `parameters`.
    LINEAR,
    /// Not known (loops that are not traversals, unknown callees).
    UNKNOWN
  };
  classt cost_class = classt::CONSTANT;
  std::set<perf_patht> paths;
  std::set<std::size_t> parameters;

  /// Join: the cost of doing this and \p other.
  void add(const perf_costt &other);
};

/// \return "constant", "linear" or "unknown"
std::string as_string(perf_costt::classt cost_class);

/// A walk of one bucket of an array of collections (a hash table): the
/// collection walked is the element of the array at `array` that a
/// computed index selects.
struct perf_buckett
{
  /// The array (rooted at a parameter): an array member, or a pointer to
  /// the first bucket.
  perf_patht array;
  /// True if the array has a fixed size (an array member or object), false
  /// if it is reached through a pointer (and may be reallocated).
  bool fixed = false;

  bool operator==(const perf_buckett &other) const
  {
    return array == other.array && fixed == other.fixed;
  }
};

/// A limit that a function compares a counter with before it grows a
/// collection (`if(n >= MAX) return; ...; add(c, x);`): the growth only runs
/// while the counter is below the limit.
struct perf_capt
{
  /// The location compared with the limit, rooted at a parameter: the
  /// collection's size, or a counter that the same step increases.
  perf_patht counter;
  /// The limit, if it is a constant.
  std::optional<mp_integer> value;
  /// The limit, if it is read from an integer member (a configuration
  /// value or a fixed capacity), and for an element of an array member at
  /// a constant index, the index.
  std::optional<perf_fieldt> field;
  std::optional<mp_integer> index;
  /// The limit as source text, e.g. `50` or `cscf->max_headers`.
  std::string text;
  /// The function that compares.
  irep_idt function;

  /// Ordered by what the cap means (counter and limit), not by its text.
  bool operator<(const perf_capt &other) const;
};

/// A test of bits of a flag parameter (`if(flags & F)`).
struct perf_flag_conditiont
{
  /// The parameter; none if the condition is not known in terms of the
  /// parameters (an argument computed in another way).
  std::optional<std::size_t> parameter;
  mp_integer mask;
};

/// When a function grows a collection (conditional growth).
struct perf_growth_conditiont
{
  enum class kindt
  {
    /// On every call that returns (paths that end in a call that does not
    /// return, such as `abort()`, do not count), also if it grows it only
    /// after checks of a call's result or of a parameter against NULL
    /// (error checks).
    UNCONDITIONAL,
    /// Only if a search of the same collection (a loop that walks it, or a
    /// call whose cost is linear in it) found no item with the key: an
    /// insertion of a new key (a cache, a set). n calls with D distinct
    /// keys grow it D times, and each growth follows a search of all
    /// earlier items: O(n*D).
    NEW_KEY,
    /// Only under another condition (a member or global tested, such as a
    /// "not yet in the list" flag), or the condition is not known.
    GUARDED
  };
  kindt kind = kindt::GUARDED;
  /// NEW_KEY: the parameters that the key depends on (the arguments of the
  /// search other than the collection, through local copies and the
  /// arguments of calls that compute it).
  std::set<std::size_t> key_parameters;
  /// NEW_KEY: the key also depends on something else (a global, a local
  /// computed in a loop).
  bool key_other = false;
  /// NEW_KEY: the growth also depends on another condition (as GUARDED).
  bool also_guarded = false;
  /// NEW_KEY and GUARDED: the condition as source text, with its function
  /// and line; empty if not known.
  std::string text;
};

/// \return "unconditional", "new key" or "guarded"
std::string as_string(perf_growth_conditiont::kindt kind);

/// Where a function summary comes from.
enum class perf_summary_sourcet
{
  /// Computed from the function's body in this model.
  MODEL,
  /// Read from a summary file (function_summaryt::origin names its
  /// library).
  FILE,
  /// The summary that this model computed for the function's internal
  /// alias (libxml2's `name__internal_alias` for `name`, which has no
  /// body).
  ALIAS,
  /// The table of Rust std operations (perf_rust.h).
  RUST_TABLE,
  /// The table of JVM collection operations and platform methods
  /// (perf_jvm.h).
  JVM_TABLE
};

/// A removal from, or an insertion at a position into, a collection that
/// moves the items after the position or searches the collection first
/// (F9c): a call costs time linear in the collection's size and shrinks it
/// (or grows it, for an insertion), so a loop that does it once per
/// iteration on the same collection is quadratic.
struct perf_removalt
{
  perf_removal_kindt kind = perf_removal_kindt::BY_VALUE;
  /// AT_INDEX and INSERT: the parameter that holds the position, if it is a
  /// parameter (so that a caller can tell a removal of the last item).
  std::optional<std::size_t> position;
  /// The primitive operation (`ArrayList.remove(Object)`, `g_ptr_array_remove`)
  /// for reports.
  std::string operation;
  /// Where the primitive is called: the function and line of the first
  /// function with a body on the way (empty in a table's summary).
  std::string where;
};

/// Summary of a function with a body.
struct function_summaryt
{
  perf_effectst effects;
  perf_traversalt traversal;
  /// If set, the function returns (the start of) the object its argument
  /// with this index points to, or NULL, or a fresh object, but never a
  /// pointer it advanced (such as the end of the string it appended to).
  std::optional<std::size_t> returns_argument;
  /// True if the function only returns fresh memory or NULL.
  bool returns_fresh = false;
  /// If set, the function walks the list that starts at this object (via
  /// the link member) and returns its last element, or NULL.
  std::optional<std::pair<perf_patht, perf_fieldt>> returns_last;
  /// If set, the function is a wrapper of an accumulating library function
  /// (e.g. a realloc that reports errors) and is treated like it.
  std::optional<perf_accumulatort> accumulator;
  std::vector<perf_accumulation_factt> accumulations;
  perf_costt cost;
  /// Integer fields (rooted at parameters) whose value the function may
  /// increase, with the increment as source text. Increases on one-time
  /// paths (perf_body_factst::once) are not included.
  std::map<perf_patht, std::string> grown_fields;
  /// Integer fields (rooted at parameters) that the function may reset (to
  /// a value that does not grow from the old one), decrease, or compare
  /// with a constant; as for grown_fields, not on one-time paths.
  std::set<perf_patht> reset_fields;
  std::set<perf_patht> shrunk_fields;
  /// The fields of shrunk_fields that the function only decreases to a
  /// position it is given (Rust's `truncate(n)`): it keeps a prefix, so a
  /// walk of the collection after it still covers what the prefix holds.
  std::set<perf_patht> truncated_fields;
  /// Fields of grown_fields that are also in reset_fields or shrunk_fields
  /// and that the function may still increase in net: on some path from its
  /// entry to a return, the field grows and nothing resets or decreases it
  /// (a parser that pushes on a start tag and pops on an end tag). A field
  /// whose every growing path also undoes the growth (push, work, pop) is
  /// not included.
  std::set<perf_patht> net_grown_fields;
  /// Fields of reset_fields or shrunk_fields that every path of the
  /// function from its entry to a return sets to a constant, in its own
  /// code or in callees that empty them (Rust's `clear`, `drain(..)`):
  /// after a call, the collection holds at most what the call added after
  /// emptying it.
  std::set<perf_patht> emptied_fields;
  /// The paths of cost.paths that the function walks only on paths that
  /// also empty them (a consuming walk: `v.drain(..)`, or a walk followed
  /// or preceded by `v.clear()`; also in callees). A sequence of calls
  /// walks each item at most once after it was added, so the walk is not
  /// linear per call for F7.
  std::set<perf_patht> consumed_paths;
  /// Integer fields (rooted at parameters) that the function, or a callee,
  /// sets to a geometrically grown value of themselves: a capacity
  /// (`cap = cap * 2`, Rust's `u32::try_from((cap as
  /// usize).checked_mul(2).expect(..).max(min)).expect(..)` in a `grow_to`).
  /// A caller that calls the resize only when a size reaches such a
  /// capacity (`if len == cap { grow_to(len + 1) }`) amortises its cost.
  std::set<perf_patht> scaled_fields;
  std::set<perf_patht> bounded_fields;
  /// The smallest constant that the function compares each field of
  /// bounded_fields with.
  std::map<perf_patht, mp_integer> bounded_values;
  /// Lists (by the path of their first element, the head holder followed
  /// by a dereference, e.g. `*p0->properties`) into which the function may
  /// link one node per call: after the last element of a walk, or at the
  /// head holder. Not on one-time paths.
  std::set<perf_patht> grown_lists;
  /// Lists (by the path of their first element, as for grown_lists) whose
  /// head holder the function may set to NULL: it empties them.
  std::set<perf_patht> reset_lists;
  /// Collections that one call may both walk (in time linear in their
  /// size: a path in cost.paths) and grow by a constant (a path in
  /// grown_fields or grown_lists), with the increment; including those of
  /// the candidates of calls through function pointers.
  std::map<perf_patht, std::string> steps;
  /// Tail walks (perf_tail.h): searches of a collection from the position
  /// held in a cursor location towards its end, by the function or its
  /// callees, that the function does not follow by advancing the cursor by
  /// the search's result; pairs of the collection's path (the object) and
  /// the cursor's path, with the function and line of the search (for
  /// reports).
  std::map<std::pair<perf_patht, perf_patht>, std::string> tail_walks;
  /// The paths of cost.paths and steps that are one bucket of an array of
  /// collections.
  std::map<perf_patht, perf_buckett> buckets;
  /// Collections (by the path of their size, or of the buffer for a front
  /// consumption) from which every call may remove an item at a cost linear
  /// in their size, or insert at a position (perf_removalt), in its own code
  /// or in its callees: the facts of F9c.
  std::map<perf_patht, perf_removalt> removals;
  /// For collections in grown_fields and grown_lists: the limits that the
  /// function compares a counter with before every growth of the
  /// collection (in its own code, or in the callees that grow it).
  std::map<perf_patht, std::set<perf_capt>> caps;
  /// Integer fields of grown_fields that the function increases only when
  /// a bit of a flag parameter is set (`if(flags & F) p->n++;`), on every
  /// path that increases them.
  std::map<perf_patht, perf_flag_conditiont> flag_growth;
  /// Collections of grown_fields and grown_lists that the function only
  /// grows while they are empty (a lazy initialisation): at most once per
  /// emptying.
  std::set<perf_patht> empty_growth;
  /// For collections of grown_fields, grown_lists and steps: when the
  /// function grows them (perf_growth_conditiont). A collection without an
  /// entry may grow only on some paths (the condition is not known).
  std::map<perf_patht, perf_growth_conditiont> growth_conditions;
  /// The appends with a cache in the function's own code (not lifted to
  /// callers: F8 uses them by the type of the cache).
  std::vector<perf_cached_appendt> cached_appends;
  /// If set, the function returns a capacity that grows geometrically from
  /// this integer parameter (`return cap + (cap + 1) / 2;`, as libxml2's
  /// xmlGrowCapacity), or a constant or another parameter (a minimum or a
  /// maximum).
  std::optional<std::size_t> returns_scaled;
  /// Pointer members that the function or its callees store a value other
  /// than NULL in (field-based): a walk that loads such a member may walk
  /// another collection after the call. perf_fieldt::any() if there are
  /// more than perf_effectst::max_written_fields.
  std::set<perf_fieldt> switched_fields;
  /// The members that the function's own code writes (not its callees'),
  /// field-based as effects.written_fields.
  std::set<perf_fieldt> own_written_fields;
  /// If set, the function returns the pointer stored at this location
  /// (rooted at a parameter), e.g. `p0->next` for an accessor
  /// `next(n) { return n->next; }`, or NULL.
  std::optional<perf_patht> returns_load;
  /// The operations on the address space or the descriptor table that a
  /// call may perform (perf_address_space.h); computed only when summaries
  /// are written or for the P1 detector.
  std::vector<perf_aspace_opt> address_space_ops;
  /// The expensive library operations (class X1) that a call may perform
  /// (perf_library_ops.h); computed only when summaries are written.
  std::vector<perf_x1_opt> library_ops;
  /// The memory facts (perf_memory_facts.h): what the function does with
  /// its pointer parameters' objects, the containers it inserts into and
  /// removes from, and whether it returns fresh allocations; computed only
  /// when summaries are written.
  perf_memory_summaryt memory_ops;
  /// Identifies the code the summary was computed from: file, line, and
  /// size of the body.
  std::string fingerprint;
  /// Source file of the function.
  irep_idt file;
  /// Where the summary comes from: summaries that were not computed from
  /// this model's code (from_model() is false) are not written to summary
  /// files, and with --perf-skip-summarised the functions they describe are
  /// not analysed.
  perf_summary_sourcet source = perf_summary_sourcet::MODEL;
  /// \return whether the summary was computed from the function's body in
  ///   this model
  bool from_model() const
  {
    return source == perf_summary_sourcet::MODEL;
  }
  /// For summaries read from a summary file (source FILE): the library it
  /// describes (its soname, or the file name if the file does not say), for
  /// reports.
  irep_idt origin;
  /// For summaries read from a summary file: true if the file describes an
  /// alternative flavour of its library (a debug, test or installer build
  /// of a library whose regular build has its own file), whose summaries
  /// are used only where no other file has a summary of the name.
  bool alternative = false;
};

using summariest = std::map<irep_idt, function_summaryt>;

/// \param function_id: a function
/// \param goto_function: its body
/// \return the fingerprint of \p goto_function
std::string perf_fingerprint(
  const irep_idt &function_id,
  const goto_functiont &goto_function);

/// What a summary file describes: the `library` member of the file.
struct perf_summary_headert
{
  /// "full": the summaries computed for one model (all its functions with a
  /// body); "interface": those of the functions a shared library exports,
  /// under their exported names, with the type facts of the types its
  /// exported functions and objects can reach.
  std::string kind = "full";
  /// Key-value pairs given by the driver (`--perf-summaries-meta`), such as
  /// `soname`, `source`, `version`, `build` (a fingerprint of the library
  /// file), `flavour` ("canonical" or "alternative") and `converged`
  /// ("false" for a library of a dependency cycle whose summaries had not
  /// converged when the rounds ended: its summaries are read with unknown
  /// effects and cost).
  std::map<std::string, std::string> values;
};

/// Summaries read from summary files.
class perf_summary_databaset
{
public:
  /// Read the summaries in \p file and add them.
  /// \return false if the file cannot be read or is malformed
  bool load(const std::string &file, messaget &log);

  /// How a name is found in the summary files.
  enum class lookupt
  {
    /// No summary file has a summary of the name.
    ABSENT,
    /// One summary, or several of the same code, or several of which only
    /// one is from a file that is not an alternative flavour.
    FOUND,
    /// Several summaries of different code, none preferred: the functions
    /// of that name in different models differ, and the one called is not
    /// known.
    AMBIGUOUS
  };

  /// \return how \p name is found
  lookupt lookup(const irep_idt &name) const;

  /// \return the summary of \p name with fingerprint \p fingerprint, or
  ///   nullptr
  const function_summaryt *
  find(const irep_idt &name, const std::string &fingerprint) const;

  /// \return the summary of \p name if all summaries of that name agree
  ///   (otherwise the functions of that name in different models differ,
  ///   and the one called is not known), else nullptr
  const function_summaryt *find(const irep_idt &name) const;

  /// The type facts of the models the summaries come from.
  perf_type_factst type_facts;
  /// The appends with a cache of all summaries read (F8).
  std::set<perf_cached_appendt> cached_appends;

  std::size_t size() const
  {
    return summaries.size();
  }

  /// The number of files read, their size in bytes, and the time it took.
  std::size_t files = 0;
  std::size_t bytes = 0;
  double seconds = 0;

  /// Add \p summary as the summary of \p name from the built-in table
  /// \p table (the Rust std table of perf_rust.h, the JVM table of
  /// perf_jvm.h): it is used as a summary read from a summary file, but
  /// reports and statistics name the table, not a library.
  void add(
    const irep_idt &name,
    function_summaryt summary,
    perf_summary_sourcet table)
  {
    PRECONDITION(
      table == perf_summary_sourcet::RUST_TABLE ||
      table == perf_summary_sourcet::JVM_TABLE);
    summary.source = table;
    summaries.emplace(name, std::move(summary));
  }

private:
  std::multimap<irep_idt, function_summaryt> summaries;
};

/// Write \p summaries and \p type_facts to \p file (standard output if
/// \p file is "-"). Summaries that were read from summary files are not
/// written.
/// \param file: the file
/// \param summaries: the summaries
/// \param type_facts: the type facts
/// \param header: what the file describes
/// \return false if the file cannot be written
bool perf_write_summaries(
  const std::string &file,
  const summariest &summaries,
  const perf_type_factst &type_facts,
  const perf_summary_headert &header);

/// What an interface summary file contains.
struct perf_interface_statisticst
{
  /// Exported functions, those with a summary (under their own name or
  /// under an alias), and those found under an alias.
  std::size_t exported = 0;
  std::size_t written = 0;
  std::size_t aliased = 0;
  /// Struct and union tags that the exported functions and objects reach.
  std::size_t tags = 0;
};

/// Write the interface summary of a shared library to \p file: the
/// summaries of the functions in \p exported (also those read from
/// summary files), under their exported names (a function whose body the
/// goto program has only under another name at the same address, in
/// \p aliases, gets that summary), and the type facts of \p type_facts
/// about the struct and union types that the exported functions and the
/// objects in \p objects can reach through their types, and that the
/// written summaries refer to.
/// \param file: the file
/// \param summaries: the summaries of the model
/// \param type_facts: the type facts of the model and its summary files
/// \param exported: the exported functions
/// \param objects: the exported data objects
/// \param aliases: other names of the exported functions
/// \param ns: the namespace of the model
/// \param header: what the file describes (kind is set to "interface")
/// \param [out] statistics: what was written
/// \return false if the file cannot be written
bool perf_write_interface_summaries(
  const std::string &file,
  const summariest &summaries,
  const perf_type_factst &type_facts,
  const std::set<irep_idt> &exported,
  const std::set<irep_idt> &objects,
  const std::map<irep_idt, std::set<irep_idt>> &aliases,
  const namespacet &ns,
  perf_summary_headert header,
  perf_interface_statisticst &statistics);

/// Compute the summaries of all functions with a body, bottom-up over the
/// call graph. Functions whose summary (with the same fingerprint) is in
/// \p database are not analysed again; functions without a body get the
/// summary of the same name from \p database, if there is one.
/// \param goto_functions: the functions of the model
/// \param ns: the namespace of the model
/// \param type_facts: field facts of the model and of \p database
/// \param function_pointers: candidates of calls through function pointers
/// \param database: summaries of other models
/// \return the summaries, by function name
summariest perf_compute_summaries(
  const goto_functionst &goto_functions,
  const namespacet &ns,
  const perf_type_factst &type_facts,
  const perf_function_pointerst &function_pointers,
  const perf_summary_databaset &database);

#endif // CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_SUMMARY_H
