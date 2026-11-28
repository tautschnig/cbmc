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
///   fields reachable from parameters, or unknown) and the fields whose
///   value it increases;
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

#include "perf_function_pointers.h"
#include "perf_library.h"
#include "perf_path.h"

#include <map>
#include <optional>
#include <string>
#include <vector>

class goto_functiont;
class goto_functionst;
class messaget;
class namespacet;

/// Functions with more instructions than this are not analysed: the memory
/// needed by local_may_aliast grows with the product of the number of
/// instructions and the number of pointer-valued objects. Their effects are
/// taken to be unknown.
static const std::size_t perf_max_function_instructions = 10000;

/// \param goto_function: a function of the model
/// \return true if \p goto_function is analysed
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
  std::set<perf_patht> bounded_fields;
  /// Identifies the code the summary was computed from: file, line, and
  /// size of the body.
  std::string fingerprint;
  /// Source file of the function.
  irep_idt file;
  /// True if the summary was read from a summary file.
  bool from_file = false;
};

using summariest = std::map<irep_idt, function_summaryt>;

/// \param function_id: a function
/// \param goto_function: its body
/// \return the fingerprint of \p goto_function
std::string perf_fingerprint(
  const irep_idt &function_id,
  const goto_functiont &goto_function);

/// Summaries read from summary files.
class perf_summary_databaset
{
public:
  /// Read the summaries in \p file and add them.
  /// \return false if the file cannot be read or is malformed
  bool load(const std::string &file, messaget &log);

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

  std::size_t size() const
  {
    return summaries.size();
  }

private:
  std::multimap<irep_idt, function_summaryt> summaries;
};

/// Write \p summaries and \p type_facts to \p file (standard output if
/// \p file is "-"). Summaries that were read from summary files are not
/// written.
/// \return false if the file cannot be written
bool perf_write_summaries(
  const std::string &file,
  const summariest &summaries,
  const perf_type_factst &type_facts);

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
