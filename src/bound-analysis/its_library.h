/*******************************************************************\

Module: Memory effects of C library functions for the ITS translation

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// What C library functions without a body in the goto model may write,
/// as seen by their caller, for the memory abstraction of the GOTO-to-ITS
/// translation (goto_to_its.h). The table describes the C standard and
/// POSIX semantics of the functions, plus a few gnulib and glibc helpers;
/// its premises are listed at its_library_effects.

#ifndef CPROVER_BOUND_ANALYSIS_ITS_LIBRARY_H
#define CPROVER_BOUND_ANALYSIS_ITS_LIBRARY_H

#include <util/irep.h>

#include <cstddef>
#include <optional>
#include <set>

/// The effects of a call to a library function on the memory of its
/// caller. Every library function may also write errno.
struct its_library_effectst
{
  /// Indices of the pointer arguments into whose objects the function may
  /// write (anywhere in the object, e.g. the destination of memcpy).
  std::set<std::size_t> written_arguments;
  /// If set, the function may also write into the objects of all pointer
  /// arguments from this index on (e.g. the variadic arguments of sscanf).
  std::optional<std::size_t> written_arguments_from;
  /// Global variables of the program that the function may write (e.g.
  /// optind and optarg for getopt).
  std::set<irep_idt> written_globals;
  /// The function performs input or output on a stream and may write the
  /// FILE objects it operates on (those passed as FILE * arguments and the
  /// standard streams), but no other memory of the caller.
  bool writes_streams = false;
  /// The function may write any memory reachable by the caller, e.g.
  /// because it calls back into the program (qsort, bsearch).
  bool unknown = false;
  /// The function may keep its pointer arguments beyond the call (strtok,
  /// setvbuf, ...), so the objects they point to escape.
  bool captures_arguments = false;
  /// The function returns a pointer to a fresh object (malloc, strdup) or
  /// a null pointer.
  bool returns_fresh = false;
  /// If set, the function returns a pointer into the object of this
  /// argument, or a null pointer (strchr, memcpy, ...).
  std::optional<std::size_t> returns_into_argument;
  /// The index of the format argument of a printf-like function. If the
  /// format is a string literal without "%n", the function does not write
  /// through its variadic arguments; otherwise it may write through all
  /// arguments after the format.
  std::optional<std::size_t> printf_format;
};

/// Looks up the memory effects of a library function. Names with the
/// prefixes `__builtin_`, `__builtin___`, `__isoc99_`, `__isoc23_` and
/// `rpl_` (gnulib replacements), and the suffix `_chk` (fortified
/// variants), are mapped to the base function. Premises of the table,
/// beyond the C and POSIX specifications:
/// - Input and output functions write only FILE objects and errno. They
///   are described by writes_streams; a memory location of the caller is
///   assumed not to be part of a FILE object unless it is accessed through
///   a FILE pointer.
/// - errno is accessed only through pointers returned by
///   `__errno_location`, which do not alias other objects of the program.
/// - `error` and `error_at_line` (glibc, gnulib) do not call a program
///   supplied `error_print_progname`.
/// \param name: the name of the called function
/// \return the effects, or an empty optional if the function is not known
std::optional<its_library_effectst> its_library_effects(const irep_idt &name);

/// \return true if \p name is a library function whose result points to
///   the errno object (`__errno_location` and its variants)
bool its_library_is_errno_location(const irep_idt &name);

#endif // CPROVER_BOUND_ANALYSIS_ITS_LIBRARY_H
