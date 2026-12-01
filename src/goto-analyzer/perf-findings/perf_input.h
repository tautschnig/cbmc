/*******************************************************************\

Module: Performance findings: input dependence of quantities

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings: whether a quantity (a loop's trip count, the size
/// of an object a loop traverses) can grow with the input of the program.
///
/// This is a simple taint-style analysis, used to gate findings by size
/// (requirement R2 of doc/perf-analysis/plan.md: report large savings only).
/// It is flow-insensitive within a function: the provenance of a variable is
/// the join over all of its definitions in the function, including writes
/// through pointers to it and through pointers it holds (a pointer variable
/// stands for the contents of what it points to, and for the size of that
/// object). The sources are:
/// - input: the results of functions that read from files, streams or
///   sockets (read, fread, fgets, getline, recv, ...) and the data they
///   write; the parameters of exported functions of a model without `main`
///   (a library's API): not file-local, and, if the ELF symbol table of the
///   file the model is read from is known, exported by it
///   (perf_visibility.h);
/// - small: constants, sizes of types, string literals and constant tables,
///   the command line (`argc`, `argv` of `main`) and the environment
///   (getenv), and the options that getopt returns;
/// - unknown: results of functions without a body or table entry,
///   non-deterministic values, global variables that other models may
///   write, and parameters of functions that are only called through
///   function pointers.
/// Parameters of file-local functions (and of all functions of a model with
/// `main`, which is taken to be a closed program) are resolved through the
/// call sites in the model, up to a fixed depth. Global variables are
/// resolved through all their assignments in the model. Call results of
/// functions with a body are resolved through the returned expressions.
///
/// Limitations: aliasing is ignored (a write through a pointer only affects
/// the variable it is written through), so the analysis may miss input
/// dependence (a quantity is then called small or unknown, which hides a
/// finding rather than reporting a false one); `x % k` and `x & k` with a
/// constant k are small; other bounds such as min(x, k) are not seen (the
/// loop bound analysis finds them).

#ifndef CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_INPUT_H
#define CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_INPUT_H

#include <util/irep.h>

#include <goto-programs/goto_program.h>

#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

class goto_modelt;
class namespacet;
class symbolt;

/// What a quantity may depend on.
struct perf_provenancet
{
  /// May depend on input (files, streams, sockets, a library's API).
  bool input = false;
  /// May depend on something whose provenance is not known.
  bool unknown = false;
  /// May depend on these parameters of the function it was computed in
  /// (resolved by perf_input_analysist::resolve).
  std::set<std::size_t> parameters;
  /// May depend on the command line (`argc`, `argv` of `main`, the options
  /// that getopt returns); a small source, but unlike constants one that
  /// can end a sequence of results.
  bool command_line = false;
  /// Why: input sources, unknown sources and small sources (constants, the
  /// command line), a few of each.
  std::vector<std::string> input_evidence;
  std::vector<std::string> unknown_evidence;
  std::vector<std::string> small_evidence;

  /// \return true if the quantity depends only on constants, the command
  ///   line or the environment
  bool is_small() const
  {
    return !input && !unknown && parameters.empty();
  }

  /// Join: the quantity may depend on what this or \p other depends on.
  /// \return true if this changed
  bool join(const perf_provenancet &other);

  static perf_provenancet make_input(const std::string &why);
  static perf_provenancet make_unknown(const std::string &why);
  static perf_provenancet make_small(const std::string &why);
  /// \param why: the evidence, e.g. "the command line (result of `getopt`)"
  /// \return a small provenance that depends on the command line
  static perf_provenancet make_command_line(const std::string &why);
  static perf_provenancet make_parameter(std::size_t index);

  /// \return the evidence as one line, e.g. "input: result of `read`"
  std::string to_string() const;
};

class perf_function_inputt;

/// The input-dependence analysis of a model; see the file documentation.
/// Results are computed on demand and cached per function.
class perf_input_analysist
{
public:
  /// \param goto_model: the model
  /// \param ns: its namespace
  /// \param exported: if given, the functions that the model exports
  ///   (perf_visibility.h); other functions are resolved through their
  ///   callers, as file-local ones
  perf_input_analysist(
    const goto_modelt &goto_model,
    const namespacet &ns,
    const std::set<irep_idt> *exported = nullptr);
  ~perf_input_analysist();

  /// \param function: a function with a body in the model
  /// \param expr: an expression of \p function, evaluated anywhere in it
  /// \return what \p expr may depend on, with the parameters of \p function
  ///   unresolved
  perf_provenancet evaluate(const irep_idt &function, const exprt &expr);

  /// \param function: a function with a body in the model
  /// \param provenance: a provenance computed in \p function
  /// \return \p provenance with the parameters of \p function replaced by
  ///   what they may be (see the file documentation)
  perf_provenancet
  resolve(const irep_idt &function, const perf_provenancet &provenance);

  /// \return evaluate followed by resolve
  perf_provenancet
  evaluate_resolved(const irep_idt &function, const exprt &expr)
  {
    return resolve(function, evaluate(function, expr));
  }

  /// \return the provenance of what \p function returns, with its own
  ///   parameters unresolved
  perf_provenancet return_value(const irep_idt &function);

  /// \return the provenance of global variable \p identifier: the join over
  ///   its initial value and its assignments in the model
  perf_provenancet global(const irep_idt &identifier);

  /// \param name: a function name
  /// \return true if \p name reads input and returns how much it read or
  ///   the data read (read, fread, fgets, getline, getc, recv, ...)
  static bool is_input_function(const irep_idt &name);

  const goto_modelt &goto_model;
  const namespacet &ns;
  const std::set<irep_idt> *exported;

private:
  friend class perf_function_inputt;

  perf_function_inputt &function_input(const irep_idt &function);
  /// \return true if the facts of \p function are being computed
  bool under_construction(const irep_idt &function) const;
  /// \return true if the facts of \p function are available or can be
  ///   computed now (not under construction, and not too many nested
  ///   computations)
  bool available(const irep_idt &function) const;
  perf_provenancet resolve(
    const irep_idt &function,
    const perf_provenancet &provenance,
    std::size_t depth);
  perf_provenancet
  parameter(const irep_idt &function, std::size_t index, std::size_t depth);

  bool has_main = false;
  /// The number of perf_function_inputt being constructed.
  std::size_t construction_depth = 0;
  /// Call sites of each function with a body.
  std::map<
    irep_idt,
    std::vector<std::pair<irep_idt, goto_programt::const_targett>>>
    callers;
  /// Functions whose address is taken.
  std::set<irep_idt> address_taken;
  /// Assignments to global variables: function and instruction.
  std::map<
    irep_idt,
    std::vector<std::pair<irep_idt, goto_programt::const_targett>>>
    global_writes;
  std::map<irep_idt, std::unique_ptr<perf_function_inputt>> functions;
  std::map<irep_idt, perf_provenancet> globals;
  std::set<irep_idt> globals_in_progress;
  std::map<irep_idt, perf_provenancet> returns;
  std::set<irep_idt> returns_in_progress;
  std::map<std::pair<irep_idt, std::size_t>, perf_provenancet> parameters;
};

#endif // CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_INPUT_H
