/*******************************************************************\

Module: Performance findings: layout with instance counts (L)

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings: class L, bytes of frequently instantiated structs
/// that carry no information (doc/perf-analysis/design/memory-efficiency.md
/// section 4.2), with the instance evidence of the memory facts
/// (perf_memory_facts.h). Four sub-rules, reported as the finding's
/// pattern:
///
/// - **L-pad**: padding holes and tail padding that sorting the members by
///   decreasing alignment removes, when that saves bytes in the
///   allocator's chunks (heap objects) or in the elements of arrays.
/// - **L-chunk**: the struct's allocation crosses an allocator size class
///   that a reorder avoids (the chunk saving is larger than the bytes of
///   padding removed), or that narrowing members by at most 8 bytes
///   avoids where the classes are coarse (PostgreSQL's AllocSet rounds to
///   powers of two: a saving of at least four times the narrowing).
/// - **L-cap**: inline character buffers of at least 256 bytes per instance
///   (`char path[4096]`), sized for the worst case, with what writes them
///   (string copies of variable strings, formatters, input). Buffers used
///   at their full size are not counted (F-FULL of the L triage): a buffer
///   given to a read, receive, decompress or stream-read call, or to a
///   write, with its size (`sizeof` the member or its sizing constant,
///   less the bytes it holds), a chunk written at `p->buf + p->fill` whose
///   allocation follows a test of `fill` against the capacity, and a table
///   whose only writers are element stores of values (not characters
///   copied from another object in a loop of variable bound), memset,
///   copies of the whole buffer and calls that only read it; a struct
///   whose buffers are all used at their full size is a dropped candidate;
///   **reserve to maximum**: a heap buffer of at least 1,024 bytes, or of a
///   configured maximum, allocated per instance for a string member that
///   string copies fill.
/// - **P-max**: allocations sized by `RLIMIT_NOFILE`, `_SC_OPEN_MAX`,
///   `getdtablesize()` or a configured maximum (in the count of an array,
///   a product in the size, or the bound of the loop that allocates one
///   slot per iteration), per process, thread or backend: memory for every
///   possible descriptor or connection, used or not. The sites of one
///   function with the same maximum are one finding. A variable named for
///   a maximum is a configured maximum only if it has a constant default
///   (an initial value, a constant assigned, or a constant that the callers
///   pass to the parameter it is set from) or is set from the command line,
///   the environment or a configuration table; pointers, retry counts, byte
///   limits and capacities that grow by a factor are not maxima.
///
/// Ranking (the finding's score): the bytes saved per instance from the
/// allocator model (perf_allocated_bytes) times a nominal instance count
/// from the instance evidence: P-max's configured maximum (the default
/// assigned in the model, else 1,024 for descriptor limits and 1,000 for
/// other maxima), the elements of static arrays, 10,000 per element of a
/// container filled in a loop with a large or unknown trip count, 10,000
/// for a loop whose trip count grows with the input, 1,000 per request or
/// connection (event loops, per-request roots), for loops of unknown trip
/// count and for client loops, 100 for callbacks and exported functions,
/// 10 for small loops and set-up loops, 1 for one-off allocations; a
/// hundredth of that for objects freed in the allocating function; ten
/// elements per array of a non-constant count. The counts are a ranking
/// heuristic, not measurements. The score is divided by 10 for a struct
/// in an installed public header (the fix needs an ABI change), for a
/// struct read or written as raw bytes or declared in a generated or
/// protocol header (its order may be a wire or file format), and for
/// L-cap buffers without a writer in the model.
///
/// Size categories: large if the instance evidence grows with the input
/// or a configuration value (P-max, per request or connection, a loop
/// with a large trip count, per element, static arrays of at least 1,000)
/// and the saving is material (at least 1,024 bytes per instance, or at
/// least 8 bytes and 10% of the instance's allocated bytes), or if one
/// instance that is not freed where it is allocated saves at least 1 MiB;
/// small for few instances (one-off,
/// set-up, small loops, freed in place) or a saving that is not material;
/// unknown otherwise.
///
/// Dropped candidates: reorders whose saving the allocator's size class
/// absorbs (the memory probe's false cause), structs aligned to 64 bytes
/// or more (the padding is probably deliberate).
///
/// Notes: the ABI status, generated and wire-order structs, the string
/// members of class R (addresses and numbers kept as text, string
/// enumerations; perf_memory_string_representations) of the struct.

#ifndef CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_LAYOUT_H
#define CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_LAYOUT_H

#include <util/irep.h>

#include <optional>
#include <set>
#include <string>
#include <vector>

class goto_modelt;
class messaget;
class namespacet;
class perf_function_pointerst;
class perf_summary_databaset;
struct perf_findingt;

/// Options of the L detector.
struct perf_layout_optionst
{
  /// The headers the package installs (perf_installed_headerst::load).
  std::string installed_headers;
  /// The client packages that call each function in a loop.
  std::string client_loops_file;
  /// The time budget (seconds) of the trip counts of the candidates' loops.
  double trip_count_seconds = 30;
};

/// The smallest inline character buffer that L-cap reports (bytes).
static const std::size_t perf_layout_cap_bytes = 256;
/// The smallest constant heap buffer for a string member that L-cap's
/// reserve-to-maximum rule reports (bytes).
static const std::size_t perf_layout_reserve_bytes = 1024;

/// Find the L findings of \p goto_model (L-pad, L-chunk, L-cap and P-max,
/// the class `L` with the sub-rule as the pattern) and append them to
/// \p findings, and the dropped candidates to \p dropped.
/// \param goto_model: the model
/// \param ns: its namespace
/// \param function_pointers: the candidates of calls through pointers
/// \param database: the summaries read from summary files
/// \param exported: the functions the ELF file exports, if known
/// \param options: the options
/// \param [out] findings: the findings
/// \param [out] dropped: the dropped candidates
/// \param log: for status messages
void perf_layout_findings(
  const goto_modelt &goto_model,
  const namespacet &ns,
  const perf_function_pointerst &function_pointers,
  const perf_summary_databaset &database,
  const std::optional<std::set<irep_idt>> &exported,
  const perf_layout_optionst &options,
  std::vector<perf_findingt> &findings,
  std::vector<perf_findingt> &dropped,
  messaget &log);

/// Order the L findings of \p findings by decreasing score (after the
/// findings of other classes, whose order is kept).
void perf_layout_rank(std::vector<perf_findingt> &findings);

#endif // CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_LAYOUT_H
