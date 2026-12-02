/*******************************************************************\

Module: The C library functions that the static data-race analysis knows

Author: Kiro

\*******************************************************************/

/// \file
/// The C library and POSIX functions that the static data-race analysis
/// (static_race_analysis.h) knows, with a summary of each: the memory that
/// it reads or writes through its pointer arguments (and how much of it),
/// what it does to the pointers stored there, the pointer it returns, and
/// its synchronisation (locks, threads). The summaries describe the
/// functions as POSIX (IEEE Std 1003.1-2017) and C11 specify them, not
/// CBMC's models of them (src/ansi-c/library), which the analysis never
/// reads. A call of a function that the program does not define and that
/// this table does not list makes the analysis answer "unknown". See
/// doc/architectural/static-race-prepass.md, section 4.

#ifndef CPROVER_GOTO_INSTRUMENT_STATIC_RACE_LIBRARY_H
#define CPROVER_GOTO_INSTRUMENT_STATIC_RACE_LIBRARY_H

#include <util/irep.h>

#include <cstddef>
#include <vector>

/// What a function does for synchronisation.
enum class static_race_synct
{
  /// none
  NONE,
  /// acquires the lock that argument 0 points to, exclusively
  ACQUIRE,
  /// acquires the lock that argument 0 points to for reading
  ACQUIRE_SHARED,
  /// releases the lock that argument 0 points to
  RELEASE,
  /// may acquire the lock that argument 0 points to (trylock, timedlock:
  /// the analysis takes it as acquiring nothing)
  TRY_ACQUIRE,
  /// pthread_cond_wait: releases the mutex that argument 1 points to and
  /// acquires it again before it returns
  WAIT,
  /// initialises the lock that argument 0 points to
  LOCK_INIT,
  /// destroys the lock that argument 0 points to
  LOCK_DESTROY,
  /// pthread_create: starts argument 2 with argument 3 in a new thread
  CREATE,
  /// pthread_join: waits for the end of the thread that argument 0 names
  JOIN,
  /// pthread_exit: ends the calling thread
  EXIT_THREAD,
  /// pthread_detach, pthread_attr_setdetachstate: joins may then fail
  DETACH,
  /// does not return (abort, _Exit, __assert_fail)
  NORETURN,
  /// exit: runs the atexit handlers and destructors, does not return
  EXIT,
  /// allocates the object it returns (malloc, calloc, realloc, strdup)
  ALLOCATE,
};

/// The kind of lock of a lock operation (a mutex and a spin lock at one
/// address are different locks).
enum class static_race_lock_kindt
{
  NONE,
  MUTEX,
  SPIN,
  RWLOCK,
};

/// How many bytes of the object an argument points to an access covers,
/// from the pointer's offset.
enum class static_race_extentt
{
  /// the size of the parameter's declared pointee type
  POINTEE,
  /// the value of the argument size_argument (times that of size_factor,
  /// if set), if constant
  BYTES,
  /// the rest of the object (a string, or an unknown length)
  OBJECT,
};

/// What a write stores into an object, as far as pointers are concerned.
enum class static_race_contentt
{
  /// no pointer (a lock's state, an integer that the type says)
  NONE,
  /// data from elsewhere, which may make up a pointer that the points-to
  /// analysis does not follow: an object that may hold pointers then
  /// holds unknown ones
  DATA,
  /// the value of argument value_argument, converted to bytes: no pointer
  /// if it is the constant 0, else as DATA (memset)
  FILL,
  /// a copy of what argument value_argument points to (memcpy)
  COPY,
  /// a pointer into the object that argument value_argument points to
  /// (strtol's end pointer)
  POINTER_INTO,
  /// a pointer to an object that the call allocates (posix_memalign)
  FRESH,
  /// the value that a joined thread returned (pthread_join)
  THREAD_RESULT,
};

/// An access of the object that an argument points to.
struct static_race_argumentt
{
  /// the argument whose pointee is accessed
  std::size_t index = 0;
  bool read = false;
  bool write = false;
  /// atomic (a synchronisation operation's access of its own object)
  bool atomic = false;
  static_race_extentt extent = static_race_extentt::POINTEE;
  std::size_t size_argument = 0;
  /// size_argument's value times this argument's (calloc's n * m)
  bool has_size_factor = false;
  std::size_t size_factor = 0;
  /// what a write stores
  static_race_contentt content = static_race_contentt::NONE;
  std::size_t value_argument = 0;
};

/// What the variadic arguments are used for.
enum class static_race_varargst
{
  /// no variadic arguments
  NONE,
  /// read: printf reads everything that its arguments point to
  READ,
  /// written: scanf writes the objects that its arguments point to (as
  /// data, see static_race_contentt::DATA)
  WRITE,
};

/// What a function returns, as far as pointers are concerned.
enum class static_race_returnt
{
  /// no pointer
  NONE,
  /// a pointer into the object that argument returned_argument points to
  ARGUMENT,
  /// a pointer to the object that the call allocates (ALLOCATE)
  FRESH,
  /// a pointer to the calling thread's errno (__errno_location)
  ERRNO,
  /// a pointer the analysis cannot follow
  UNKNOWN,
};

/// The summary of a C library function.
struct static_race_summaryt
{
  static_race_synct sync = static_race_synct::NONE;
  static_race_lock_kindt lock_kind = static_race_lock_kindt::NONE;
  /// the accesses of the objects that the arguments point to
  std::vector<static_race_argumentt> arguments;
  static_race_varargst varargs = static_race_varargst::NONE;
  /// printf: the format argument (a format that is not a string literal
  /// whose conversions only read makes the analysis answer "unknown")
  bool has_format = false;
  std::size_t format_argument = 0;
  static_race_returnt returns = static_race_returnt::NONE;
  std::size_t returned_argument = 0;
  /// ALLOCATE: the size of the object (argument size_argument, times
  /// size_factor's value if has_size_factor), if constant; and whether it
  /// copies the object that argument 0 points to (realloc)
  std::size_t size_argument = 0;
  bool has_size_factor = false;
  std::size_t size_factor = 0;
  bool copies_argument = false;
  /// may write the calling thread's errno (thread-local, so an access of
  /// another thread only if the program published the address of errno)
  bool sets_errno = true;
  /// the C library's global variables that it reads (printf reads stdout)
  std::vector<irep_idt> reads_globals;
};

/// The summary of the C library function \p name, or nullptr if the
/// table does not list it.
const static_race_summaryt *static_race_library_summary(const irep_idt &name);

/// The names that the table lists (for documentation and tests).
std::vector<irep_idt> static_race_library_functions();

#endif // CPROVER_GOTO_INSTRUMENT_STATIC_RACE_LIBRARY_H
