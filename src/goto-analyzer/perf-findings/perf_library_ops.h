/*******************************************************************\

Module: Performance findings: expensive library operations per item

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings, class X1: a library operation whose cost is not
/// in the analysed code (an NSS user or group lookup, a name resolution, a
/// regular-expression compilation, a named locale load, `dlopen`, `popen`
/// or `system`), performed once per item of a loop or once per request,
/// with a key (the arguments that decide its result) that does not change
/// between the items, so that one call before the loop or a cache by key
/// would give the same results. Class X1b: system calls on constant paths
/// (`stat`, `readlink`, `open` of a string literal or of a constant global
/// path, `sysconf(_SC_NPROCESSORS_ONLN)`) made on every call of a library
/// function that its clients call in loops (GLib's
/// `g_time_zone_new_local()`).
///
/// The detector follows the address-space detector (perf_address_space.h)
/// with another operation table:
/// 1. Operation summaries, bottom-up over the call graph (with the
///    candidates of calls through function pointers): the operations a call
///    of a function may perform, with the call chain, the cost tier and the
///    key, written to the summary files (`libraryOps`), so that a client
///    sees a library's operations.
/// 2. Keys: the provenance of the key arguments, as the parameters, global
///    variables, string literals and inputs that they are computed from
///    (flow-insensitively within a function, through assignments, calls and
///    the buffers that calls fill); when an operation is lifted into a
///    caller, the parameters are replaced by the arguments of the call. At
///    a loop, the key is constant (literals and globals that no function
///    writes outside initialisation), invariant (nothing it depends on is
///    assigned in the loop), or variant (it depends on the current item);
///    at an exported function or a callback it may depend on the client's
///    arguments.
/// 3. Frequency, as P1: loops (event loops), callbacks, exported functions
///    (with the client packages that call them in loops, from
///    `--perf-client-loops`), with P1's init-only rule; retry loops (the
///    loop exits or repeats depending on the operation's result, `errno` or
///    a doubled buffer size) are not frequency evidence.
/// 4. Ranking: cost tier (the table measured in
///    doc/perf-analysis/design/next-detectors.md section 3.3), then
///    frequency, then key class, then the trip count of the loop (the size
///    gating, perf_gating.h); a cache test before the call on the path
///    (perf_cache_tests.h), a set-up path, an error path (every path from
///    the call reaches a call that does not return) or a tier C operation
///    make the finding small.
///
/// One finding is reported per call site that the evidence's function makes
/// on the path (the call in the loop), with all the operations it reaches
/// there; each operation is reported at its best three evidence sites.

#ifndef CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_LIBRARY_OPS_H
#define CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_LIBRARY_OPS_H

#include <util/irep.h>

#include "perf_address_space.h"

#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

class goto_modelt;
class messaget;
class namespacet;
class perf_function_pointerst;
class perf_summary_databaset;
struct function_summaryt;
struct perf_findingt;

/// The operation families of class X1.
enum class perf_x1_familyt
{
  /// User and group lookups through NSS (getpwnam, getgrnam, ...).
  NSS,
  /// Host, service and protocol lookups (getaddrinfo, gethostbyname, ...).
  RESOLVER,
  /// Regular-expression compilation (regcomp, pcre2_compile, ...).
  REGEX,
  /// Locale changes and loads (setlocale, newlocale).
  LOCALE,
  /// Loading a shared object (dlopen, g_module_open).
  DLOPEN,
  /// Starting a process (popen, system).
  PROCESS,
  /// A system call on a file path (stat, open, readlink, ...): only an
  /// operation of class X1b when the path is constant.
  PATH,
  /// A system information read from /proc or /sys (sysconf of the number
  /// of processors or pages, get_nprocs).
  SYSTEM_INFO
};

/// \return the name of \p family in reports and summary files: `nss`,
///   `resolver`, `regex`, `locale`, `dlopen`, `process`, `path`,
///   `system-info`
std::string as_string(perf_x1_familyt family);

/// \return the family named \p name, or nothing
std::optional<perf_x1_familyt> perf_x1_family_of(const std::string &name);

/// What the key of an operation (the arguments that decide its result) is
/// computed from, in terms of the function in which the operation is seen.
struct perf_x1_keyt
{
  /// Parameters of the function.
  std::set<std::size_t> parameters;
  /// Global (static lifetime) variables.
  std::set<irep_idt> globals;
  /// Local variables of the function (only while the key is evaluated in
  /// the function; resolved before the operation is lifted or summarised).
  std::set<irep_idt> locals;
  /// String literals (at most a few, for reports and argument conditions).
  std::set<std::string> literals;
  /// Data read from input (fgets, read, recv, ...): new in every call.
  bool input = false;
  /// Something whose provenance is not known (a result of a call through
  /// a function pointer, a non-deterministic value, a buffer filled through
  /// an alias).
  bool unknown = false;
  /// For setlocale: the locale is one that setlocale returned (a saved
  /// locale being restored).
  bool restore = false;
  /// The key as source text where the primitive is called.
  std::string text;

  /// \return true if the key is only made of string literals
  bool only_literals() const;
  /// Add what \p other depends on.
  void join(const perf_x1_keyt &other);
  bool operator<(const perf_x1_keyt &other) const;
};

/// The cost tiers of the table of next-detectors.md section 3.3: A tens to
/// hundreds of microseconds per call, B a few microseconds, C below one
/// microsecond.
enum class perf_x1_tiert
{
  C = 1,
  B = 2,
  A = 3
};

/// \return `A`, `B` or `C`
std::string as_string(perf_x1_tiert tier);

/// An operation of class X1 that a call of a function may perform.
struct perf_x1_opt
{
  perf_x1_familyt family = perf_x1_familyt::NSS;
  perf_x1_tiert tier = perf_x1_tiert::B;
  /// The primitive (`getpwnam`, `regcomp`, ...).
  irep_idt primitive;
  /// The calls from the function to the primitive, the last one calling it.
  std::vector<perf_aspace_stept> chain;
  /// The key.
  perf_x1_keyt key;
  /// Facts about the arguments (a numeric host, a locale name, ...).
  std::vector<std::string> notes;

  /// The key for duplicates: the primitive, its call site and the key.
  bool operator<(const perf_x1_opt &other) const;
};

/// Compute the X1 operations of every function of \p goto_model with a
/// body and store them in \p summaries (which must have an entry for the
/// function, otherwise one is not created). Functions without a body take
/// the operations of their summary in \p database.
/// \param goto_model: the model
/// \param ns: its namespace
/// \param function_pointers: the candidates of calls through pointers
/// \param database: the summaries read from summary files
/// \param [in,out] summaries: the summaries of the model
void perf_library_ops_summaries(
  const goto_modelt &goto_model,
  const namespacet &ns,
  const perf_function_pointerst &function_pointers,
  const perf_summary_databaset &database,
  std::map<irep_idt, function_summaryt> &summaries);

/// Report the X1 and X1b findings of \p goto_model.
/// \param goto_model: the model
/// \param ns: its namespace
/// \param function_pointers: the candidates of calls through pointers
/// \param database: the summaries read from summary files
/// \param exported: the functions the ELF file exports, if known
/// \param client_loops_file: if not empty, a file with the client packages
///   that call each function in a loop (lines
///   `function<TAB>count<TAB>package,package,...`, as for the census)
/// \param [out] findings: the findings
/// \param [out] dropped: the candidates dropped, with the reason
/// \param log: for status messages
void perf_library_ops_findings(
  const goto_modelt &goto_model,
  const namespacet &ns,
  const perf_function_pointerst &function_pointers,
  const perf_summary_databaset &database,
  const std::optional<std::set<irep_idt>> &exported,
  const std::string &client_loops_file,
  std::vector<perf_findingt> &findings,
  std::vector<perf_findingt> &dropped,
  messaget &log);

#endif // CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_LIBRARY_OPS_H
