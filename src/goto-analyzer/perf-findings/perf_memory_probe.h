/*******************************************************************\

Module: Performance findings: memory-inefficiency probe

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings: a probe that counts candidates of five classes of
/// memory inefficiency in a model, to estimate the yield of detectors for
/// them. It is not a detector: each class has one simple syntactic rule,
/// and every candidate is printed as a JSON line with its evidence.
///
/// - R representation: struct members and globals of type `char[N]` or
///   `char *` that receive the output of a formatter of a fixed-width value
///   (`inet_ntop`, `inet_ntoa`, `ether_ntoa`, `uuid_unparse`, `strftime`,
///   the printf family with only integer conversions, and the model's own
///   functions that return such a string or write it into a parameter),
///   with their uses as arguments of the matching parsers (`inet_pton`,
///   `inet_addr`, `strtol`, `sscanf`, `uuid_parse`, `strptime`, ...) and of
///   string comparisons; and "string enums", members only assigned string
///   literals (two or more distinct ones) and compared with strcmp and its
///   relatives.
/// - L layout: struct types with padding (the `$pad` members that the C
///   front end inserted for the build's ABI), the bytes of padding, the
///   size after sorting the members by alignment, and the glibc chunk
///   sizes of both.
/// - G granularity: heap allocations of a constant size of at most 32 bytes
///   (glibc's smallest chunk is 32 bytes on 64-bit targets).
/// - RT retention: insertions into containers rooted at globals (GLib,
///   APR, `tsearch`, and lists of nodes linked through a member that points
///   to the same struct type) with no removal from the same container.
/// - D duplication: `strdup` and its relatives, and an allocation followed
///   by a copy, of a string literal, a global or a struct member, when the
///   copy is not written to afterwards.
///
/// Allocation sites, insertions and copies carry their frequency evidence:
/// the innermost loop around them, or the first loop a caller (up to five
/// calls up, through function pointers) makes the call in, an event loop if
/// that loop waits for events, else a callback (a function whose address is
/// taken) or an exported function of a library, else none (or init, if
/// only initialisation functions call it). Allocation wrappers (functions
/// that pass a parameter as the size to an allocator and return a pointer)
/// are found by a fixpoint, as are the model's formatting helpers.

#ifndef CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_MEMORY_PROBE_H
#define CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_MEMORY_PROBE_H

#include <util/irep.h>

#include <iosfwd>
#include <optional>
#include <set>
#include <string>
#include <vector>

class goto_modelt;
class messaget;
class namespacet;
class perf_function_pointerst;

/// Print the candidates of the memory-inefficiency probe of \p goto_model
/// to \p out, one JSON object per line (fields `class`, `sub` and the
/// evidence), and a last line of class `summary` with the counts.
/// \param goto_model: the model
/// \param ns: its namespace
/// \param function_pointers: the candidates of calls through pointers
/// \param exported: the functions the ELF file exports, if known
/// \param out: where the lines go
/// \param log: for status messages
void perf_memory_probe(
  const goto_modelt &goto_model,
  const namespacet &ns,
  const perf_function_pointerst &function_pointers,
  const std::optional<std::set<irep_idt>> &exported,
  std::ostream &out,
  messaget &log);

/// A string member or global of the probe's class R (representation).
struct perf_string_representationt
{
  /// The struct tag of a member; empty for a global.
  irep_idt tag;
  /// The member's name, or the global's identifier.
  std::string name;
  /// `char[N]` or `char*`.
  std::string type;
  /// `roundtrip` (formatted from a fixed-width value, then parsed or
  /// compared), `store-only` (formatted, not parsed) or `string-enum`
  /// (only string literals stored, compared with literals).
  std::string sub;
  /// The kinds of the formatted values (`ip`, `number`, `time`, ...).
  std::set<std::string> kinds;
  /// The parsers it is passed to.
  std::set<std::string> parsers;
  /// For string enumerations: distinct literals stored (at most 12).
  std::vector<std::string> literals;
  /// The first formatting store or comparison: `function file:line`.
  std::string where;
};

/// \return the string members and globals of \p goto_model that the
///   probe's class R reports (the same rules as perf_memory_probe), for
///   the notes of other detectors
/// \param goto_model: the model
/// \param ns: its namespace
/// \param function_pointers: the candidates of calls through pointers
/// \param exported: the functions the ELF file exports, if known
std::vector<perf_string_representationt> perf_memory_string_representations(
  const goto_modelt &goto_model,
  const namespacet &ns,
  const perf_function_pointerst &function_pointers,
  const std::optional<std::set<irep_idt>> &exported);

#endif // CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_MEMORY_PROBE_H
