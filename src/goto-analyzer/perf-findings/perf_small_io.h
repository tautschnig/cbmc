/*******************************************************************\

Module: Performance findings: small input/output system calls per element

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings, class S1: a system call that moves a few bytes,
/// or that syncs or flushes, once per iteration of a loop over data.
///
/// Each `read`, `write`, `send` or `recv` enters the kernel (about a
/// microsecond), where a buffered copy of the same bytes takes nanoseconds,
/// so a loop that moves one element per system call is 100 to 1,000 times
/// slower than one that fills a buffer; an `fsync` or `fdatasync` per
/// record waits for the device; an `fflush` per item forces a `write` per
/// item and defeats stdio's buffer.
///
/// The operations (perf_s1_opt) are:
/// - `read`, `pread`, `recv` and `write`, `pwrite`, `send` (and their
///   fortified and 64-bit variants) whose size is a constant of at most
///   perf_s1_short_bytes bytes, or is not a constant but the buffer moved
///   is an object of at most that many bytes (a local array, a struct, a
///   string literal; ranked down by 0.5, the size is only an upper bound);
/// - `fsync`, `fdatasync`, `fflush`;
/// - per-byte stdio output (`fputc`, `putc`, `putchar`, `fwrite` of at most
///   perf_s1_tiny_bytes bytes, `fputs` of a buffer of at most
///   perf_s1_short_bytes bytes) to a stream without a buffer: `stderr`, or a
///   stream that the model gives no buffer (`setvbuf(f, 0, _IONBF, 0)`,
///   `setbuf(f, 0)`).
///
/// They are lifted through callees (up to perf_s1_max_chain calls, and
/// through the candidates of calls through function pointers), with the
/// size and the descriptor or stream mapped from the callee's parameters to
/// the arguments: `put_u32(fd, v)`, which writes 4 bytes, is an operation of
/// 4 bytes on the caller's descriptor. A callee's operation is lifted only
/// if it runs once per call: not in a loop of the callee over data (that
/// loop is where it is reported), except in a loop that completes a partial
/// transfer (the size is a parameter), retries after `EINTR` (a retry
/// loop), or discards what it reads into a character buffer (it only
/// compares the data: a loop that drains a descriptor or waits for the
/// expected reply of a device; perf_small_iot::retry_loop). Operations in
/// blocks that end the program (`abort`, `exit`, ...) are not operations.
/// A wrapper that buffers passes its buffered length, not a constant, to
/// the system call, so it has no operation.
///
/// The descriptor or stream of each operation is classified
/// (perf_s1_channelt) from its definitions in the function (`open`,
/// `socket`, `accept`, `eventfd`, `pipe`, `fopen`, `fileno`, `fdopen`,
/// `popen`, constants 0 to 2, `stdin`, `stdout`, `stderr`), from the
/// assignments of the same member or global anywhere in the model, and,
/// for a parameter, from the arguments of the calls of the function.
/// Wake-ups (an `eventfd`, or a pipe or socket pair written a few bytes at a
/// time, or a descriptor named for waking or notifying) and terminals (a
/// descriptor opened from `/dev/tty`, or a standard descriptor in a
/// function that asks `isatty` or sets terminal attributes, or on a path
/// through a function named for a terminal or a passphrase) are not
/// findings.
///
/// The detector (perf_detectort::detect_s1, perf_detect_s1.cpp) reports an
/// operation at the innermost loop that repeats it over data (not a counting
/// loop of a few iterations, not a retry loop), if the call continues the
/// loop's iterations (not an error path that leaves the loop); the size
/// gating classifies the loop's trip count (perf_workt::kindt::SYSTEM_CALLS).
/// perf_small_io_rank then ranks the findings: data streams (files, standard
/// streams, descriptors of unknown origin) with a trip count that grows with
/// the input first, then sockets, then the rest; with factors for set-up
/// paths (by name), syncs (durability may be intended) and interactive
/// output (the loop also reads standard input); and groups the findings of
/// one system call site.
///
/// A call that runs once per K items only, guarded by `i % K == 0`,
/// `(i & (K - 1)) == 0` or a counter that the guarded code resets every K
/// items (in the loop, or in a function on the path: a static counter), is
/// not a finding when K is at least perf_small_trip_count, and ranks down
/// by K otherwise (perf_s1_batcht); output through a function named for
/// progress ranks down (progress bars and dots are updated once per percent
/// or per star in most programs). A loop that moves a chunk of more than
/// perf_s1_short_bytes bytes on every iteration (a block read or write of a
/// constant size) runs its other operations once per chunk: they are not
/// findings (perf_small_iot::chunk_transfer).

#ifndef CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_SMALL_IO_H
#define CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_SMALL_IO_H

#include <util/irep.h>
#include <util/mp_arith.h>

#include <goto-programs/goto_program.h>

#include <analyses/natural_loops.h>

#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

class goto_modelt;
class namespacet;
class perf_function_pointerst;
class perf_small_io_implt;
struct perf_findingt;

/// A system call that moves at most this many bytes is a byte-sized
/// transfer, the core of class S1.
static const std::size_t perf_s1_tiny_bytes = 16;
/// A system call that moves at most this many bytes (a record, or a short
/// buffer) is still dominated by the cost of entering the kernel; larger
/// constant sizes are buffers, not candidates.
static const std::size_t perf_s1_short_bytes = 512;
/// Operations are lifted through at most this many calls.
static const std::size_t perf_s1_max_chain = 4;

/// The kinds of operation of class S1.
enum class perf_s1_kindt
{
  /// read, pread, recv.
  READ,
  /// write, pwrite, send.
  WRITE,
  /// fsync, fdatasync.
  SYNC,
  /// fflush.
  FLUSH,
  /// fputc, putc, putchar, fwrite to a stream without a buffer.
  STDIO_WRITE
};

/// \return the name of \p kind in reports: `read`, `write`, `sync`,
///   `flush`, `stdio-write`
std::string as_string(perf_s1_kindt kind);

/// What a descriptor or stream is connected to.
enum class perf_s1_channelt
{
  /// Not known.
  UNKNOWN,
  /// A file opened by name (open, creat, fopen, mkstemp, ...).
  FILE,
  /// Standard input, output or error (descriptors 0 to 2, stdin, stdout,
  /// stderr): a terminal, a pipe or a file at run time.
  STANDARD,
  /// A socket (socket, accept, or a descriptor that send and recv use).
  SOCKET,
  /// A pipe or socket pair (pipe, pipe2, socketpair).
  PIPE,
  /// A descriptor whose only purpose is a wake-up (eventfd, signalfd,
  /// timerfd, or a pipe written a few bytes at a time).
  WAKEUP,
  /// A terminal (/dev/tty, a pseudo-terminal).
  TERMINAL,
  /// A pipe to or from another process (popen).
  PROCESS,
  /// A stream in memory (fmemopen, open_memstream): no system calls.
  MEMORY
};

/// \return the name of \p channel in reports: `unknown`, `file`,
///   `standard`, `socket`, `pipe`, `wake-up`, `terminal`, `process`,
///   `memory`
std::string as_string(perf_s1_channelt channel);

/// The descriptor or stream of an operation, in terms of a function.
struct perf_s1_descriptort
{
  perf_s1_channelt channel = perf_s1_channelt::UNKNOWN;
  /// If set, the descriptor is the value of this parameter of the function
  /// (not assigned in it).
  std::optional<std::size_t> parameter;
  /// For streams: true if the stream has no buffer (stderr, setvbuf with
  /// _IONBF, setbuf with a null buffer).
  bool unbuffered = false;
  /// The descriptor as source text, e.g. `q->wake[1]`.
  std::string text;
  /// Where the channel comes from, e.g. `open at copy.c:12`.
  std::string evidence;
  /// The identifiers in the descriptor's expression (variables, members),
  /// for the name rules.
  std::vector<std::string> names;
};

/// One call on the way from a function to a primitive operation.
struct perf_s1_stept
{
  /// The function that makes the call.
  irep_idt function;
  /// The function called.
  irep_idt callee;
  /// Where: file and line.
  std::string location;
  /// True if the call is through a function pointer.
  bool through_pointer = false;
};

/// A guard that lets an operation run once per K iterations or
/// calls only: a condition `x % K == r` or `(x & (K - 1)) == r`, or a
/// counter compared with K that the guarded code resets (`if(++n == K) {
/// fflush(f); n = 0; }`).
struct perf_s1_batcht
{
  /// K: the iterations or calls per operation.
  mp_integer per;
  /// The guard as text, with its location.
  std::string text;
};

/// \return \p a and \p b nested: the product of their periods; nothing if
///   neither is set
std::optional<perf_s1_batcht> combine_batches(
  const std::optional<perf_s1_batcht> &a,
  const std::optional<perf_s1_batcht> &b);

/// An operation of class S1 that a call may perform, in terms of the
/// function that makes the call.
struct perf_s1_opt
{
  perf_s1_kindt kind = perf_s1_kindt::WRITE;
  /// The primitive (`write`, `fsync`, ...).
  irep_idt primitive;
  /// The calls from the function to the primitive, the last one calling
  /// it.
  std::vector<perf_s1_stept> chain;
  /// The bytes moved per call, if constant (READ, WRITE, STDIO_WRITE).
  std::optional<mp_integer> bytes;
  /// If set, the bytes moved are at most the value of this parameter of
  /// the function on entry.
  std::optional<std::size_t> size_parameter;
  /// True if the size is a `sizeof` (an element or a record).
  bool size_of = false;
  perf_s1_descriptort descriptor;
  /// If set, a function on the chain makes the call only once per so many
  /// calls of it (`static int n; if(++n % 100 == 0) fflush(f);`).
  std::optional<perf_s1_batcht> batch;
  /// If set, the size is not a constant, and bytes is the size of the
  /// buffer moved, an upper bound: this text says which (`the buffer
  /// \`line\` has 256 bytes`, `a string literal`).
  std::optional<std::string> bounded_by;
  /// If set (and bytes is not), the size is not a constant and the
  /// buffer moved is the value of this parameter of the function on entry:
  /// the callers' arguments may bound it.
  std::optional<std::size_t> buffer_parameter;
  /// True if the size is neither a constant nor bounded by a buffer of
  /// known size: not a finding (recorded as dropped).
  bool variable = false;
};

/// What the rules of class S1 say about an operation in a loop.
struct perf_s1_judgementt
{
  /// If set, the operation is not a finding, for this reason (a wake-up, a
  /// terminal, a stream in memory).
  std::optional<std::string> drop;
  /// If set, the finding is not a large-saving candidate, for this reason
  /// (a flush of a standard stream, interactive output).
  std::optional<std::string> not_large;
  /// Notes for the finding.
  std::vector<std::string> notes;
  /// Factors of the rank: what, and the factor (set-up 0.3, durability
  /// 0.5, interactive 0.1).
  std::vector<std::pair<std::string, double>> factors;
};

/// The model-wide part of class S1: the operations of the functions and
/// the facts about descriptors and streams.
class perf_small_iot
{
public:
  perf_small_iot(
    const goto_modelt &goto_model,
    const namespacet &ns,
    const perf_function_pointerst &function_pointers);
  ~perf_small_iot();

  /// \param function: a function with a body
  /// \param call: a call instruction of \p function
  /// \return the operations that \p call performs once per execution of
  ///   the call (of the primitive called, or lifted from its callees), with
  ///   sizes and descriptors in terms of \p function; only those that may
  ///   move at most perf_s1_short_bytes bytes, and syncs and flushes
  std::vector<perf_s1_opt>
  call_ops(const irep_idt &function, goto_programt::const_targett call) const;

  /// \return true if some call of \p function has operations
  bool has_candidates(const irep_idt &function) const;

  /// \param function: a function with a body
  /// \param header: the header of a natural loop of \p function
  /// \param call: a call in that loop
  /// \return a description if the loop does not repeat \p call per item:
  ///   it only retries its system calls (it reads errno, and assigns
  ///   nothing but the results of its calls), or it discards what it reads
  ///   (it reads more than perf_s1_tiny_bytes bytes per call into
  ///   character buffers, compares the data and stores nothing else), or
  ///   it cannot reach its header again after \p call returns success (the
  ///   size of a read or write, 0 for a sync or flush): a retry, drain or
  ///   poll loop
  std::optional<std::string> retry_loop(
    const irep_idt &function,
    goto_programt::const_targett header,
    goto_programt::const_targett call) const;

  /// \param function: a function with a body
  /// \return the call in \p function, if any, that asks whether a
  ///   descriptor is a terminal or sets terminal attributes (isatty,
  ///   tcgetattr, tcsetattr, cfmakeraw, ttyname, getpass), as text
  std::optional<std::string> terminal_evidence(const irep_idt &function) const;

  /// \param function: a function with a body
  /// \param call: a call instruction of \p function
  /// \return true if \p call reads standard input as an interactive
  ///   program does: by lines, characters or formatted items (getchar,
  ///   fgets or getline from stdin, readline, scanf, ...), not by blocks
  ///   (read, fread), as filters do
  bool reads_standard_input(
    const irep_idt &function,
    goto_programt::const_targett call) const;

  /// Apply the rules for wake-ups, terminals, memory streams, interactive
  /// output, standard streams, durability and set-up paths.
  /// \param function: the function with the loop
  /// \param loop: the loop that repeats \p op
  /// \param op: an operation of a call in \p loop (call_ops)
  /// \return what the rules say
  perf_s1_judgementt judge(
    const irep_idt &function,
    const natural_loopst::loopt &loop,
    const perf_s1_opt &op) const;

  /// \param function: a function with a body
  /// \param header: the header of \p loop, a natural loop of \p function
  /// \param loop: the loop
  /// \param call: a call in \p loop
  /// \return the guard, if every path from \p header to \p call in \p loop
  ///   passes a condition that holds once per K iterations only
  ///   (perf_s1_batcht)
  std::optional<perf_s1_batcht> batch_guard(
    const irep_idt &function,
    goto_programt::const_targett header,
    const natural_loopst::loopt &loop,
    goto_programt::const_targett call) const;

  /// \param function: a function with a body
  /// \param header: the header of \p loop, a natural loop of \p function
  /// \param loop: the loop
  /// \param call: a call in \p loop
  /// \return a description if \p loop moves a chunk of more than
  ///   perf_s1_short_bytes bytes per iteration: a direct call of a block
  ///   read or write of a constant size (read, recv, fread, write, fwrite,
  ///   ...) on every path from \p header to \p call or from \p call back
  ///   to \p header; \p call then runs once per chunk, not per element
  std::optional<std::string> chunk_transfer(
    const irep_idt &function,
    goto_programt::const_targett header,
    const natural_loopst::loopt &loop,
    goto_programt::const_targett call) const;

private:
  std::unique_ptr<perf_small_io_implt> impl;
};

/// Rank the S1 findings of \p findings (from their size gating and the
/// facts that detect_s1 records in their details), add the note `rank:`,
/// order them by rank (after the findings of the other classes, whose
/// order does not change), and keep one finding per system call site,
/// kind and size category, naming the other loops that reach it in a note
/// `group:`.
void perf_small_io_rank(std::vector<perf_findingt> &findings);

#endif // CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_SMALL_IO_H
