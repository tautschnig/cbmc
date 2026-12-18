/*******************************************************************\

Module: Performance findings: whole input held for one forward pass

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings, class M1r (peak memory): a program or library
/// function reads an entire input (a file, a stream, standard input, a
/// socket) into one buffer and then processes the buffer in one pass whose
/// position only moves forward, so that its peak memory is proportional to
/// the input where a bounded buffer would do
/// (doc/perf-analysis/design/memory-efficiency.md section 4.5, branch
/// perf-analysis/docs).
///
/// 1. Read-all operations, in the function that holds the buffer:
///    - a table of read-all primitives: gnulib's `read_file` and
///      `fread_file`, GLib's `g_file_get_contents`, `g_file_load_contents`
///      and `g_file_load_bytes`; Rust's `std::fs::read_to_string`,
///      `std::fs::read`, `std::io::read_to_string` and
///      `Read::read_to_end`/`read_to_string`; the JDK's
///      `Files.readAllBytes`, `readAllLines`, `readString` and
///      `InputStream.readAllBytes`, Apache Commons IO, Guava and Kotlin's
///      `readText`/`readBytes`/`readLines`;
///    - a heap allocation and a read (`fread`, `read`, `pread`, ...) whose
///      size is the size of the file (`st_size` of `fstat`/`stat`, the
///      result of `ftell` or `lseek`, `g_file_info_get_size`): the size
///      comes from the input;
///    - a read loop: a loop that reads (`read`, `fread`, `recv`, `getc`,
///      `fgets`, ...), leaves at the end of the input (a condition on the
///      read's result or `feof`) and appends what it reads to one buffer
///      that it grows (`realloc` and relatives, GString and GByteArray
///      appends);
///    - `mmap` of the file's size and `g_mapped_file_new` (a file mapping:
///      page cache, not anonymous memory, so such findings are small);
///    - calls of functions of the model that return such a buffer, or store
///      it through a pointer parameter (slurp helpers), with the input's
///      provenance mapped to the call's arguments.
/// 2. The input's provenance (as X1 and P1 compute keys and sizes): a file
///    named on the command line (`argv`, `optarg`), standard input, a
///    socket, a name read from the input or a directory, the parameter of
///    an exported function, the environment, a constant path (a
///    configuration or system file), resolved through local definitions,
///    the buffers that calls fill, struct members (by member name over the
///    model), globals and callers.
/// 3. The buffer's uses after the read: the positions derived from it
///    (pointers computed from it by arithmetic, searches such as `strchr`,
///    `memchr`, `strstr`, `strtok`, `strsep`, the end pointer of `strtol`,
///    integer offsets that only grow), and the reads through them. The
///    reads must form one pass: one loop (the outermost loop that contains
///    them and not the read), or one call that consumes the whole buffer;
///    no other loop reads it, no read starts again at the buffer's start in
///    the loop, no access jumps to an offset taken from the data (random
///    access), no pointer into the buffer is stored where it outlives the
///    pass (in memory reached through a pointer, a global or a container),
///    and the buffer is not sorted or searched by `qsort` or `bsearch`.
///    Uses in functions of the model that receive a position are analysed
///    in the callee (up to 4 calls deep); uses by functions without a body
///    and not in the tables are assumed to be one read (the finding is then
///    `assumed`).
/// 4. Size and rank: large if the input can be large (a file named on the
///    command line, standard input, a socket, a name from the input or a
///    directory) and the pass is found; small for constant paths, the
///    environment, names that say configuration (`config`, `rc`, `ini`,
///    ...), a comparison of the size with a constant cap, a pass of a
///    constant number of iterations, and file mappings; unknown otherwise
///    (a library's parameter, an unknown origin). Rank: the input's tier,
///    then whether the read is per request in an event loop (a daemon), in
///    a program (a one-shot tool) or in a library, then words of data
///    (`log`, `archive`, `pdf`, `mbox`, ...), then the evidence.
///
/// The fix is to process the input as it arrives with a bounded buffer. A
/// finding says that the streaming patch must read through a buffered
/// reader (stdio, `BufRead`, `BufferedReader`): unbuffered small reads
/// would make the system calls that class S1 reports.

#ifndef CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_WHOLE_INPUT_H
#define CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_WHOLE_INPUT_H

#include <util/irep.h>

#include <optional>
#include <set>
#include <vector>

class goto_modelt;
class messaget;
class namespacet;
struct perf_findingt;

/// Report the M1r findings of \p goto_model, ranked (each finding gets a
/// `rank:` note and its score).
/// \param goto_model: the model
/// \param ns: its namespace
/// \param exported: the functions the ELF file exports, if known (for the
///   parameters of a library's API)
/// \param jvm_model: the model was converted from JVM bytecode
/// \param rust_model: the model was compiled from Rust by Kani
/// \param [out] findings: the findings
/// \param [out] dropped: the read-all operations whose uses are not one
///   forward pass, with the reason
/// \param log: for status messages
void perf_whole_input_findings(
  const goto_modelt &goto_model,
  const namespacet &ns,
  const std::optional<std::set<irep_idt>> &exported,
  bool jvm_model,
  bool rust_model,
  std::vector<perf_findingt> &findings,
  std::vector<perf_findingt> &dropped,
  messaget &log);

/// Order the M1r findings of \p findings by their score, highest first (ties
/// in source order), after the findings of other classes.
void perf_whole_input_rank(std::vector<perf_findingt> &findings);

#endif // CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_WHOLE_INPUT_H
