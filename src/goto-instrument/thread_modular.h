/*******************************************************************\

Module: Lock invariants and thread-modular verification of programs
        with POSIX threads

Author: Kiro

\*******************************************************************/

/// \file
/// Lock invariants (__CPROVER_lock_invariant) and thread-modular
/// verification (--thread-modular) of programs with POSIX threads, on the
/// GOTO program before the library is added. See
/// src/ansi-c/library/thread_modular.c for the runtime, and item D.4 of
/// doc/architectural/go-verification-roadmap.md for the design, which is
/// that of the Go front-end's --go-modular.

#ifndef CPROVER_GOTO_INSTRUMENT_THREAD_MODULAR_H
#define CPROVER_GOTO_INSTRUMENT_THREAD_MODULAR_H

class goto_modelt;
class message_handlert;

/// The program's calls of pthread_mutex_lock and pthread_mutex_unlock
/// assume and check the lock invariants of the mutex, if the program
/// declares any. With \p modular, the threads are verified one at a time:
/// each pthread_create runs the thread's function in a branch of its own,
/// which ends in assume(false); after the program's pthread_mutex_lock,
/// the objects that the mutex protects have arbitrary values that satisfy
/// its invariants; while other threads may run, each access of a global
/// variable that threads write (or of one that they read, for a write) is
/// checked to be protected by a lock invariant whose mutex the thread
/// holds; pthread_join gives the variables that threads write arbitrary
/// values (that satisfy the invariants).
/// Must run before the library is linked (link_to_library), whose
/// functions it calls.
/// With \p infer (which implies \p modular), the mutex that protects each
/// global variable that threads share is the one held at all its accesses
/// (a lockset analysis; the atomic sections count as a mutex), and its
/// lock invariant is declared at the start of main, as the conjunction of
/// candidates (comparisons of the variables with their initial values,
/// with constants and with each other), which Houdini (--houdini)
/// decides.
/// With \p loop_contracts (the loops get contracts, as with
/// --loop-invariant-candidates), the ghost counts of the threads that the
/// program starts many times (see go-verification-roadmap.md, E.6 (f)) are
/// left out: the loops' contracts would havoc the threads' contributions,
/// which no loop invariant relates yet.
/// With \p race_check (race mode, --data-race-check with --thread-modular):
/// the accesses' checks have no exceptions (a read without the protecting
/// mutex fails, rather than seeing an arbitrary value; the pass makes no
/// access atomic), and are data-race properties: their success proves the
/// absence of data races (see thread-modular-race-check.md).
void thread_modular(
  goto_modelt &goto_model,
  bool modular,
  bool infer,
  message_handlert &message_handler,
  bool loop_contracts = false,
  bool race_check = false);

#endif // CPROVER_GOTO_INSTRUMENT_THREAD_MODULAR_H
