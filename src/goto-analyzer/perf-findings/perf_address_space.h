/*******************************************************************\

Module: Performance findings: per-request address-space operations

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings, class P1: operations that change the process's
/// address space or its file descriptor table, run once per request or per
/// item in a multi-threaded program.
///
/// `mmap`, `munmap`, `mremap`, `mprotect`, `madvise(MADV_DONTNEED)` and
/// `brk` take the kernel's address space lock (`mmap_lock`) for writing (or,
/// for `madvise`, for reading, followed by TLB shoot-downs on every CPU that
/// runs a thread of the process), so threads that map and unmap per request
/// serialise on it, and page faults on other mappings wait for it. glibc
/// serves allocations of at least its mmap threshold (128 KiB by default,
/// raised dynamically up to 32 MiB by frees of mapped chunks) with `mmap`
/// and frees them with `munmap`. Opening and closing files per request takes
/// the descriptor table's lock. None of these locks is visible to a census
/// of user-space locks.
///
/// The detector has three parts:
/// 1. Operation summaries, bottom-up over the call graph (including the
///    candidates of calls through function pointers): the primitive
///    operations a call may perform, the call chain to them, and the size
///    of the mapping or allocation as a parameter of the function and the
///    constant bounds that the guards on the way establish (a forward
///    must-analysis of the branch conditions, perf_size_boundst). The
///    summaries are part of function_summaryt, so that a library's
///    operations (APR's `apr_mmap_create`) are known in its clients.
/// 2. Frequency: from each function that performs an operation (itself, or
///    through a function without a body), the callers a few levels up are
///    searched for a per-request entry: a call in a loop (an event loop if
///    the loop also waits for events), a thread's start routine, a callback
///    (a function stored in an operation table or passed to a registration
///    function), or a function the library exports. Functions that only
///    initialisation or `main` outside its loops calls are not per request.
/// 3. Gating: the program must create threads (a library is conditional on
///    its clients); a mapping is a large-saving candidate if it may be
///    small (its lower bound is below perf_aspace_small_mapping), an
///    allocation only counts if it is at least the mmap threshold. The
///    finding records the cheaper alternative if the code has one (a read
///    of the same data, a pool, a free in the same call).
///
/// Findings are ranked by kind, size category, frequency and whether the
/// model is a program (the note `rank:`), with factors: a mapping that a
/// function on the path from the evidence down to it also unmaps is made
/// and released per call (transient) and ranks twice as high; one that a
/// function on that path only reaches on the miss side of a cache test
/// (perf_cache_tests.h) or when a flag or predicate named for a change is
/// set is made once per object or change (lazy) and ranks at 0.3, as does
/// one on a path through a function that opens, loads, creates, registers
/// or attaches an object (set-up), or through an allocator's management of
/// a segment cache, pool, arena or collected heap (allocator). A library's
/// finding needs threads: the
/// library starts threads, or a client package that starts threads calls
/// an exported function on a path to the operation (from a file of such
/// clients, \p threaded_clients_file of perf_address_space_findings); if
/// the file is given and neither holds, the finding is dropped; without
/// the file a note says that the library starts no threads.

#ifndef CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_ADDRESS_SPACE_H
#define CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_ADDRESS_SPACE_H

#include <util/irep.h>
#include <util/mp_arith.h>

#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

class goto_modelt;
class messaget;
class namespacet;
class source_locationt;
class perf_function_pointerst;
class perf_summary_databaset;
struct function_summaryt;
struct perf_findingt;

/// The kinds of operation of class P1.
enum class perf_aspace_kindt
{
  /// mmap, mmap64, shmat: a new mapping.
  MAP,
  /// munmap, shmdt.
  UNMAP,
  /// mremap.
  REMAP,
  /// mprotect, pkey_mprotect.
  PROTECT,
  /// madvise with MADV_DONTNEED, MADV_FREE or MADV_REMOVE.
  ADVISE,
  /// brk, sbrk.
  BRK,
  /// malloc and its relatives: an allocation, served by mmap if it is at
  /// least the mmap threshold.
  ALLOC,
  /// open, openat, creat, fopen, opendir, dup: a new descriptor.
  FD_OPEN
};

/// \return the name of \p kind in reports: `map`, `unmap`, `remap`,
///   `protect`, `advise`, `brk`, `alloc`, `fd-open`
std::string as_string(perf_aspace_kindt kind);

/// \return the kind of the name \p name, or nothing
std::optional<perf_aspace_kindt> perf_aspace_kind_of(const std::string &name);

/// One call on the way from a function to a primitive operation.
struct perf_aspace_stept
{
  /// The function that makes the call.
  irep_idt function;
  /// The function called.
  irep_idt callee;
  /// Where: file and line.
  std::string location;
  /// True if the call is through a function pointer (the callee is one of
  /// its candidates).
  bool through_pointer = false;

  bool operator<(const perf_aspace_stept &other) const;
  bool operator==(const perf_aspace_stept &other) const;
};

/// An operation of class P1 that a call of a function may perform.
struct perf_aspace_opt
{
  perf_aspace_kindt kind = perf_aspace_kindt::MAP;
  /// The primitive (`mmap`, `malloc`, ...).
  irep_idt primitive;
  /// The calls from the function to the primitive, the last one calling it.
  std::vector<perf_aspace_stept> chain;
  /// If set, the size of the mapping or allocation is the value of this
  /// parameter on entry to the function.
  std::optional<std::size_t> size_parameter;
  /// Bounds on the size that the guards on the way establish.
  std::optional<mp_integer> lower;
  std::optional<mp_integer> upper;
  /// The size as source text, in the function where it is computed.
  std::string size_text;
  /// The conditions that establish the bounds, with their location.
  std::vector<std::string> guards;
  /// For MAP: true if the mapping is of a file (the descriptor is not a
  /// constant -1 and MAP_ANONYMOUS is not set).
  bool file_backed = false;
  /// Other facts: which function releases the mapping, ...
  std::vector<std::string> notes;

  /// The key for duplicates: kind, primitive, the primitive's call site,
  /// size parameter and bounds.
  bool operator<(const perf_aspace_opt &other) const;
};

/// A mapping whose size may be below this many bytes is a large-saving
/// candidate: the mapping costs more than a read of the data.
static const std::size_t perf_aspace_small_mapping = 64 * 1024;
/// A mapping that is always at least this many bytes is small: the
/// per-call cost is amortised over the data.
static const std::size_t perf_aspace_large_mapping = 1024 * 1024;
/// glibc's default mmap threshold, and the largest value that its dynamic
/// adjustment raises it to on 64-bit targets.
static const std::size_t perf_aspace_mmap_threshold = 128 * 1024;
static const std::size_t perf_aspace_mmap_threshold_max = 32 * 1024 * 1024;

/// Compute the address-space operations of every function of \p goto_model
/// with a body and store them in \p summaries (which must have an entry for
/// the function, otherwise one is not created). Functions without a body
/// take the operations of their summary in \p database.
/// \param goto_model: the model
/// \param ns: its namespace
/// \param function_pointers: the candidates of calls through pointers
/// \param database: the summaries read from summary files
/// \param [in,out] summaries: the summaries of the model
void perf_address_space_summaries(
  const goto_modelt &goto_model,
  const namespacet &ns,
  const perf_function_pointerst &function_pointers,
  const perf_summary_databaset &database,
  std::map<irep_idt, function_summaryt> &summaries);

/// Report the P1 findings of \p goto_model.
/// \param goto_model: the model
/// \param ns: its namespace
/// \param function_pointers: the candidates of calls through pointers
/// \param database: the summaries read from summary files
/// \param exported: the functions the ELF file exports, if known
/// \param threaded_clients_file: if not empty, a file with the client
///   packages that start threads and call each function (lines
///   `function<TAB>count<TAB>package,package,...`)
/// \param [out] findings: the findings
/// \param [out] dropped: the candidates dropped, with the reason
/// \param log: for status messages
void perf_address_space_findings(
  const goto_modelt &goto_model,
  const namespacet &ns,
  const perf_function_pointerst &function_pointers,
  const perf_summary_databaset &database,
  const std::optional<std::set<irep_idt>> &exported,
  const std::string &threaded_clients_file,
  std::vector<perf_findingt> &findings,
  std::vector<perf_findingt> &dropped,
  messaget &log);

// The name rules and tables of the frequency search, shared with the
// detector of expensive library operations (perf_library_ops.h).

/// \return \p id without goto-cc's `$link<n>` suffix of renamed file-local
///   functions
std::string perf_aspace_display_name(const irep_idt &id);

/// \return the file name (without directories) and line of \p location
std::string perf_aspace_location_text(const source_locationt &location);

/// \return the words of \p name, split at underscores, other punctuation
///   and lower-to-upper case changes, in lower case
std::vector<std::string> perf_aspace_name_words(const std::string &name);

/// \return true if the name of \p function says that it initialises or
///   finalises (init, term, shutdown, teardown, constructor, ...)
bool perf_aspace_is_init_name(const irep_idt &function);

/// \return true if the name of \p function says that it sets an object up
///   (an initialisation word, or a last word open, load, new, create,
///   register, attach, setup, install or require)
bool perf_aspace_is_setup_name(const irep_idt &function);

/// \return true if a callback registered with \p registrar runs at
///   start-up or configuration time
bool perf_aspace_is_init_registrar(const irep_idt &registrar);

/// \return true if \p name waits for events (the loop that calls it is an
///   event loop)
bool perf_aspace_is_event_wait(const irep_idt &name);

/// \return the argument that is the start routine if \p name starts a
///   thread
std::optional<std::size_t>
perf_aspace_thread_start_argument(const irep_idt &name);

#endif // CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_ADDRESS_SPACE_H
