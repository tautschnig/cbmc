/*******************************************************************\

Module: Lock operations of concurrent programs

Author: Kiro

\*******************************************************************/

/// \file
/// The lock operations that the analyses of concurrent programs recognise
/// (the thread-modular pass, thread_modular.h, and the static data-race
/// analysis, static_race_analysis.h): the calls of POSIX threads' lock
/// functions, and the locks that SV-COMP's programs implement themselves
/// (emulated locks). One place, so that the analyses agree on what a lock
/// operation is.

#ifndef CPROVER_GOTO_INSTRUMENT_LOCK_OPERATIONS_H
#define CPROVER_GOTO_INSTRUMENT_LOCK_OPERATIONS_H

#include <util/expr.h>
#include <util/irep.h>

#include <goto-programs/goto_program.h>

#include <functional>
#include <map>
#include <optional>
#include <set>
#include <utility>

class goto_functionst;

/// What a call of a function does with its lock (POSIX threads).
enum class lock_operationt
{
  NONE,
  ACQUIRE,
  ACQUIRE_READ,
  TRY_ACQUIRE,
  TRY_ACQUIRE_READ,
  RELEASE,
  WAIT // pthread_cond_wait: releases its mutex (argument 1), acquires it
};

/// What a call of \p callee does with its lock.
lock_operationt lock_operation(const irep_idt &callee);

/// The kind of lock of a POSIX threads' lock function (a mutex, a spin lock
/// and a read-write lock at one address are different locks).
enum class lock_kindt
{
  NONE,
  MUTEX,
  SPIN,
  RWLOCK
};

/// The kind of the lock of \p callee's lock argument (lock_argument):
/// also of the initialisation and destruction functions, and of
/// pthread_cond_wait's mutex.
lock_kindt lock_kind(const irep_idt &callee);

/// The index of the argument that is the lock of a call with \p operation
/// (pthread_cond_wait's mutex is its second).
std::size_t lock_argument(lock_operationt operation);

/// Whether \p operation acquires its lock (or tries to; a wait acquires it
/// again only after it released it, see is_release).
bool is_acquisition(lock_operationt operation);

/// Whether \p operation tries to acquire its lock, which may fail.
bool is_attempt(lock_operationt operation);

/// Whether \p operation acquires its lock for reading (a read-write lock).
bool is_read_acquisition(lock_operationt operation);

/// Whether \p operation releases its lock (a release, or a wait).
bool is_release(lock_operationt operation);

/// A call of a POSIX threads' lock function, and its lock (the pointer
/// that it passes).
struct lock_callt
{
  lock_operationt operation;
  exprt lock;
};

/// The lock call that \p instruction is, if any (a call of a lock
/// function with its lock argument).
std::optional<lock_callt>
lock_call(const goto_programt::instructiont &instruction);

/// Locks that the program implements itself (SV-COMP's
/// __VERIFIER_atomic_acquire: atomically, assume(m == 0); m = 1; and the
/// release: assume(m == 1); m = 0).
struct emulated_lockst
{
  /// By function: the operation (ACQUIRE or RELEASE) and the variable,
  /// which serves as the mutex.
  std::map<irep_idt, std::pair<lock_operationt, irep_idt>> functions;
  /// By variable: the value that its acquisition stores.
  std::map<irep_idt, exprt> locked_value;
  /// By function: the operation and the parameter (by its index) whose
  /// pointee serves as the mutex (a lock function that takes its lock's
  /// address: atomically, assume(*m == 0); *m = 1).
  std::map<irep_idt, std::pair<lock_operationt, std::size_t>>
    parameter_functions;
  /// By function (of functions and parameter_functions): the type of the
  /// lock variable (operations of different widths on one address are
  /// different locks).
  std::map<irep_idt, typet> lock_types;
  /// The functions (of functions and parameter_functions) that check the
  /// lock variable before they store into it (and so read it).
  std::set<irep_idt> checks;
};

/// The emulated locks of \p functions: the program's functions (no
/// CPROVER ones) that are an atomic section of at most two steps, an
/// optional check `assume(v == a)` (or a call of a function that is
/// exactly `if(c == 0) abort();`, such as assume_abort_if_not, where abort
/// has no body: the C library's) and a store `v = k` of a constant into v,
/// a global variable or `*p` for a pointer parameter p, of an integer or
/// _Bool type: an acquisition if a is 0 and k is not, a release if k is 0
/// and a is not 0 (or absent), with a and k converted to v's type (an
/// acquisition that stores 256 into an unsigned char stores 0), v under
/// casts that keep whether it is 0; releases only of the variables (for
/// p: of the parameter forms) that an acquisition acquires. \p is_global
/// tells the global variables of the program.
emulated_lockst find_emulated_locks(
  const goto_functionst &functions,
  const std::function<bool(const irep_idt &)> &is_global);

#endif // CPROVER_GOTO_INSTRUMENT_LOCK_OPERATIONS_H
