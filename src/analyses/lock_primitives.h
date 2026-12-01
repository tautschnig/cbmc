/*******************************************************************\

Module: Lock primitives

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Lock primitives: a table of the functions that acquire, release or wait
/// on a lock, for analyses that work on goto programs before the C library
/// models are linked (calls of these functions are then calls of functions
/// without a body, or of the program's own implementation).
///
/// The operations are those of `lock_operation()` of the thread-modular
/// pass on branch tautschnig/go (`7ffbebdba3`, POSIX threads only); this
/// table adds C11 threads, semaphores, stdio's FILE locks, GLib, OpenSSL,
/// SQLite, PostgreSQL, APR, libuv, curl and the Linux kernel.

#ifndef CPROVER_ANALYSES_LOCK_PRIMITIVES_H
#define CPROVER_ANALYSES_LOCK_PRIMITIVES_H

#include <util/irep.h>
#include <util/mp_arith.h>

#include <cstddef>
#include <optional>
#include <string>

/// What a call of a lock primitive does with its lock.
enum class lock_operationt
{
  NONE,
  /// Acquire for exclusive use (a mutex, a write lock, a spin lock).
  ACQUIRE,
  /// Acquire for shared use (a read lock, an RCU read-side section).
  ACQUIRE_READ,
  /// Try to acquire for exclusive use: acquired only if the call returns
  /// lock_primitivet::success.
  TRY_ACQUIRE,
  /// Try to acquire for shared use.
  TRY_ACQUIRE_READ,
  RELEASE,
  /// Wait on a condition variable: release the lock, block, and acquire it
  /// again before returning (pthread_cond_wait).
  WAIT,
  /// Pass the held lock to an asynchronous completion, which releases it:
  /// the kernel's bh_submit() of a locked buffer, whose I/O completion
  /// unlocks the buffer. The lock stays held, by the I/O, after the call.
  HAND_OFF,
  /// Block until the lock is released (by someone else, e.g. the I/O
  /// completion after a hand-off): the kernel's wait_on_buffer().
  WAIT_RELEASE
};

/// \return the name of \p operation as used in reports, e.g. "acquire"
std::string as_string(lock_operationt operation);

/// \return true if \p operation acquires (or tries to acquire) a lock
bool is_acquire(lock_operationt operation);

/// \return true if \p operation only tries to acquire a lock
bool is_try_acquire(lock_operationt operation);

/// \return true if \p operation acquires a lock for shared use
bool is_shared_acquire(lock_operationt operation);

/// The kind of lock a primitive operates on.
enum class lock_kindt
{
  /// Mutex: a waiter blocks (sleeps) until the lock is free.
  MUTEX,
  /// Read-write lock or read-write semaphore.
  RWLOCK,
  /// Spin lock: a waiter spins.
  SPINLOCK,
  /// Counting semaphore, used as a lock if acquisition and release pair.
  SEMAPHORE,
  /// A lock bit inside a word (GLib's g_bit_lock, the kernel's buffer lock).
  BIT_LOCK,
  /// The lock of a stdio FILE (flockfile).
  FILE_LOCK,
  /// An RCU read-side critical section: no exclusion of readers.
  RCU
};

/// \return the name of \p kind as used in reports, e.g. "mutex"
std::string as_string(lock_kindt kind);

/// A function that operates on a lock.
struct lock_primitivet
{
  lock_operationt operation = lock_operationt::NONE;
  lock_kindt kind = lock_kindt::MUTEX;
  /// The index of the argument that denotes the lock (a pointer to it, or
  /// for curl's share locks the kind of data). Empty if the lock is
  /// implicit (rcu_read_lock: one per system).
  std::optional<std::size_t> lock_argument;
  /// The value that the call returns when it acquired the lock, for those
  /// that report it (the try variants, and pthread_mutex_lock, which
  /// returns an error number on failure). Empty if the call cannot fail or
  /// returns nothing.
  std::optional<mp_integer> success;
  /// True if the call may block the calling thread (sleep) while it waits
  /// for the lock, false if it spins or never waits.
  bool may_sleep = true;
  /// The library or system that the function belongs to, e.g. "POSIX".
  const char *domain = "";
  /// True for names that programs also use for unrelated functions (the
  /// kernel's semaphore operations `down` and `up`): such a function is the
  /// primitive only if the model has no body for it.
  bool only_without_body = false;
};

/// \param function: the name of a function, as it appears in goto programs
///   (a suffix `$linkN` that goto-cc's linker adds to clashing definitions,
///   and a prefix `.section$$` of functions with a section attribute, as
///   the Linux kernel's `.sched$$mutex_lock`, are ignored)
/// \return the lock primitive \p function is, or nullptr if it is none
const lock_primitivet *lock_primitive(const irep_idt &function);

/// \return \p function without the suffix `$linkN` that goto-cc's linker
///   adds to clashing definitions and without the prefix `.section$$` that
///   goto-cc adds to the names of functions with a section attribute
irep_idt lock_primitive_base_name(const irep_idt &function);

/// \return the section of \p function if its name has the prefix
///   `.section$$` (e.g. ".sched" for the kernel's `__sched` functions),
///   else the empty string
std::string function_section(const irep_idt &function);

#endif // CPROVER_ANALYSES_LOCK_PRIMITIVES_H
