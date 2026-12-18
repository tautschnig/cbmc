/*******************************************************************\

Module: Performance findings: growth and retention with per-request roots

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings, class RT (memory growth and retention,
/// doc/perf-analysis/design/memory-efficiency.md section 4.4, branch
/// perf-analysis/docs): memory that grows with the number of requests or
/// events rather than with the live working set. The detector works on the
/// shared memory facts (perf_memory_facts.h) and reports four sub-rules:
///
/// - **RT-ins**: an insertion per request (an event loop, a per-request
///   root such as a callback registered with an event library or server
///   framework, a loop, a function that clients call in loops) into a
///   container that lives longer than the request (a global, or a member of
///   an object reached from a long-lived per-connection or server object,
///   also a container of a generic list type held in such a member), when
///   no removal, cap or eviction bounds it. Removals are classified: a
///   removal of elements at request frequency (unlinking, popping, removal
///   by key, also in a cleanup function registered per request) bounds the
///   container; one at set-up or shutdown (one-off, or a destroy function
///   that only exported functions or nobody calls) does not; removals of
///   expired entries (guarded by a time or expiry test), replacements of an
///   entry with the same key (in a function named for replacing) and
///   clearing functions that only clients can call (exported) bound it
///   only partly: the finding is kept, with a lower rank and a note. A
///   removal guarded by a count compared with a limit, or a cap before the
///   insertion (in the inserting function or in every caller of it), bounds
///   it. Insertions into keyed tables with a constant key (a registry of
///   names) are bounded by the names.
/// - **RT-cache**: as RT-ins for a keyed table (GLib and APR hash tables,
///   trees, tsearch, OpenSSL lhash, AVL trees) that is also searched by key
///   (lookups): a cache keyed by request data without a bound.
/// - **RT-pool**: an allocation per request from a pool that lives longer
///   than the request (APR, nginx and talloc pools whose provenance is a
///   connection, server or process pool, `perf_pool_classt`); for
///   connection pools only when the evidence is per request within the
///   connection (a loop, or a request hook or filter rather than a
///   connection hook). Also an APR allocator created per connection or
///   request whose free limit is unlimited (APR's default) or large
///   (`apr_allocator_max_free_set`, httpd's MaxMemFree of 2 MiB): each
///   connection's pools keep the peak of its last request.
/// - **RT-cap**: a buffer reallocated (realloc and relatives) per request
///   and stored into a member of a long-lived object, which no function
///   frees or reallocates to a fixed size at request frequency: its
///   capacity grows to the largest message seen and never shrinks.
///
/// Programs without an event loop or per-request roots (command-line tools
/// that exit after their input) are small: their containers live as long
/// as one run. Findings are ranked by the frequency of the insertions, the
/// removals that exist (none, only at the end of life, or partial), the
/// container's root, the bytes per insertion from the allocator model
/// (perf_allocated_bytes) and the kind of model (daemon, library, tool).

#ifndef CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_RETENTION_H
#define CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_RETENTION_H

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

/// Report the RT findings of \p goto_model (sub-rules RT-ins, RT-cache,
/// RT-pool and RT-cap as the pattern), each with a `rank:` note, its score
/// and its details.
/// \param goto_model: the model
/// \param ns: its namespace
/// \param function_pointers: the candidates of calls through pointers
/// \param database: the summaries read from summary files (library
///   containers and their removals)
/// \param exported: the functions the ELF file exports, if known
/// \param client_loops_file: if not empty, a file with the client packages
///   that call each function in a loop (as for X1 and the census)
/// \param [out] findings: the findings
/// \param [out] dropped: the candidates that a removal, a cap, a constant
///   key, a short-lived root or pool, or the frequency rules out, with the
///   reason
/// \param log: for status messages
void perf_retention_findings(
  const goto_modelt &goto_model,
  const namespacet &ns,
  const perf_function_pointerst &function_pointers,
  const perf_summary_databaset &database,
  const std::optional<std::set<irep_idt>> &exported,
  const std::string &client_loops_file,
  std::vector<perf_findingt> &findings,
  std::vector<perf_findingt> &dropped,
  messaget &log);

/// Order the RT findings of \p findings by size category (large, unknown,
/// small) and score, highest first (ties in source order), after the
/// findings of other classes.
void perf_retention_rank(std::vector<perf_findingt> &findings);

#endif // CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_RETENTION_H
