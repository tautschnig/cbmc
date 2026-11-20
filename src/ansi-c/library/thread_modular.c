// Lock invariants and thread-modular verification of programs with POSIX
// threads (cbmc --thread-modular; src/goto-instrument/thread_modular.cpp
// inserts the calls of these functions). The design is that of the Go
// front-end's --go-modular (doc/architectural/go-verification-roadmap.md,
// item D.4).

/* FUNCTION: __CPROVER_lock_invariant */

#ifndef __CPROVER_LOCK_INVARIANTS_DEFINED
#  define __CPROVER_LOCK_INVARIANTS_DEFINED
// A mutex, its invariant, and the object it protects (or none).
struct __CPROVER_lock_invariantt
{
  void *mutex;
  _Bool (*inv)(void);
  void *object;
  __CPROVER_size_t size;
  // if not null: gives the object an arbitrary value (that keeps the
  // two-state candidates, see thread_modular.cpp)
  void (*havoc)(void);
};
#endif
struct __CPROVER_lock_invariantt __CPROVER_lock_invariants[4];
int __CPROVER_lock_invariant_count;
__CPROVER_thread_local _Bool __CPROVER_lock_invariant_evaluating;

void __CPROVER_lock_invariant(
  void *mutex,
  _Bool (*inv)(void),
  void *object,
  __CPROVER_size_t size)
{
__CPROVER_HIDE:;
  // the owner of an object (at its first byte): 0, or 1 + the number of
  // the lock invariant that protects it
  __CPROVER_field_decl_global("lock-owner", (unsigned char)0);
  __CPROVER_assert(
    __CPROVER_lock_invariant_count < 4, "at most 4 lock invariants");
  __CPROVER_assume(__CPROVER_lock_invariant_count < 4);
  struct __CPROVER_lock_invariantt *entry =
    &__CPROVER_lock_invariants[__CPROVER_lock_invariant_count];
  entry->mutex = mutex;
  entry->inv = inv;
  entry->object = object;
  entry->size = size;
  entry->havoc = 0;
  __CPROVER_lock_invariant_count++;
  if(object)
  {
    __CPROVER_set_field(
      (char *)object - __CPROVER_POINTER_OFFSET(object),
      "lock-owner",
      __CPROVER_lock_invariant_count);
  }
  __CPROVER_lock_invariant_evaluating = 1;
  _Bool holds = inv();
  __CPROVER_lock_invariant_evaluating = 0;
  __CPROVER_assert(holds, "the lock invariant holds where it is declared");
}

/* FUNCTION: __CPROVER_lock_acquired */

#ifndef __CPROVER_LOCK_INVARIANTS_DEFINED
#  define __CPROVER_LOCK_INVARIANTS_DEFINED
struct __CPROVER_lock_invariantt
{
  void *mutex;
  _Bool (*inv)(void);
  void *object;
  __CPROVER_size_t size;
  // if not null: gives the object an arbitrary value (that keeps the
  // two-state candidates, see thread_modular.cpp)
  void (*havoc)(void);
};
#endif
struct __CPROVER_lock_invariantt __CPROVER_lock_invariants[4];
int __CPROVER_lock_invariant_count;
__CPROVER_thread_local _Bool __CPROVER_lock_invariant_evaluating;
__CPROVER_thread_local void *__CPROVER_locks_held[4];

static void __CPROVER_lock_havoc(void *mutex, int i)
{
__CPROVER_HIDE:;
  if(i >= __CPROVER_lock_invariant_count)
    return;
  struct __CPROVER_lock_invariantt *entry = &__CPROVER_lock_invariants[i];
  if(entry->mutex != mutex)
    return;
  // other threads may have changed the object while they held the mutex
  if(entry->havoc)
    entry->havoc();
  else if(entry->object)
    __CPROVER_havoc_slice(entry->object, entry->size);
}

static void __CPROVER_lock_assume(void *mutex, int i)
{
__CPROVER_HIDE:;
  if(i >= __CPROVER_lock_invariant_count)
    return;
  struct __CPROVER_lock_invariantt *entry = &__CPROVER_lock_invariants[i];
  if(entry->mutex != mutex)
    return;
  __CPROVER_lock_invariant_evaluating = 1;
  _Bool holds = entry->inv();
  __CPROVER_lock_invariant_evaluating = 0;
  __CPROVER_assume(holds);
}

// After the program's pthread_mutex_lock(mutex): the thread holds it, and
// the invariants of mutex hold (with modular, for arbitrary values of the
// objects it protects).
void __CPROVER_lock_acquired(void *mutex, _Bool modular)
{
__CPROVER_HIDE:;
  if(!__CPROVER_locks_held[0])
    __CPROVER_locks_held[0] = mutex;
  else if(!__CPROVER_locks_held[1])
    __CPROVER_locks_held[1] = mutex;
  else if(!__CPROVER_locks_held[2])
    __CPROVER_locks_held[2] = mutex;
  else
  {
    __CPROVER_assert(
      !__CPROVER_locks_held[3], "a thread holds at most 4 mutexes");
    __CPROVER_locks_held[3] = mutex;
  }
  // (unrolled, as the loops of the program are bounded by --unwind; all
  // objects of the mutex get their values before any invariant is
  // assumed, as an invariant may read several of them)
  if(modular)
  {
    __CPROVER_lock_havoc(mutex, 0);
    __CPROVER_lock_havoc(mutex, 1);
    __CPROVER_lock_havoc(mutex, 2);
    __CPROVER_lock_havoc(mutex, 3);
  }
  __CPROVER_lock_assume(mutex, 0);
  __CPROVER_lock_assume(mutex, 1);
  __CPROVER_lock_assume(mutex, 2);
  __CPROVER_lock_assume(mutex, 3);
}

/* FUNCTION: __CPROVER_lock_release_check */

#ifndef __CPROVER_LOCK_INVARIANTS_DEFINED
#  define __CPROVER_LOCK_INVARIANTS_DEFINED
struct __CPROVER_lock_invariantt
{
  void *mutex;
  _Bool (*inv)(void);
  void *object;
  __CPROVER_size_t size;
  // if not null: gives the object an arbitrary value (that keeps the
  // two-state candidates, see thread_modular.cpp)
  void (*havoc)(void);
};
#endif
struct __CPROVER_lock_invariantt __CPROVER_lock_invariants[4];
int __CPROVER_lock_invariant_count;
__CPROVER_thread_local _Bool __CPROVER_lock_invariant_evaluating;
__CPROVER_thread_local void *__CPROVER_locks_held[4];

static _Bool __CPROVER_lock_holds(void *mutex, int i)
{
__CPROVER_HIDE:;
  if(
    i >= __CPROVER_lock_invariant_count ||
    __CPROVER_lock_invariants[i].mutex != mutex)
  {
    return 1;
  }
  __CPROVER_lock_invariant_evaluating = 1;
  _Bool holds = __CPROVER_lock_invariants[i].inv();
  __CPROVER_lock_invariant_evaluating = 0;
  return holds;
}

// Before the program's pthread_mutex_unlock(mutex): whether the
// invariants of mutex hold (the caller asserts it); the thread then no
// longer holds mutex.
_Bool __CPROVER_lock_release_check(void *mutex)
{
__CPROVER_HIDE:;
  _Bool holds =
    __CPROVER_lock_holds(mutex, 0) && __CPROVER_lock_holds(mutex, 1) &&
    __CPROVER_lock_holds(mutex, 2) && __CPROVER_lock_holds(mutex, 3);
  if(__CPROVER_locks_held[0] == mutex)
    __CPROVER_locks_held[0] = 0;
  else if(__CPROVER_locks_held[1] == mutex)
    __CPROVER_locks_held[1] = 0;
  else if(__CPROVER_locks_held[2] == mutex)
    __CPROVER_locks_held[2] = 0;
  else if(__CPROVER_locks_held[3] == mutex)
    __CPROVER_locks_held[3] = 0;
  return holds;
}

/* FUNCTION: __CPROVER_thread_modular_fork */

__CPROVER_thread_local unsigned long __CPROVER_thread_id = 0;
unsigned long __CPROVER_next_thread_id;
__CPROVER_thread_local _Bool __CPROVER_lock_invariant_evaluating;
__CPROVER_thread_local void *__CPROVER_locks_held[4];
__CPROVER_thread_local _Bool __CPROVER_thread_modular_child;
__CPROVER_thread_local unsigned __CPROVER_thread_modular_children;

// At the start of the branch of a thread that pthread_create starts (with
// --thread-modular): a fresh identity, and the initial thread-local state.
void __CPROVER_thread_modular_fork(void)
{
__CPROVER_HIDE:;
  __CPROVER_atomic_begin();
  __CPROVER_thread_id = ++__CPROVER_next_thread_id;
  __CPROVER_atomic_end();
  __CPROVER_lock_invariant_evaluating = 0;
  __CPROVER_locks_held[0] = 0;
  __CPROVER_locks_held[1] = 0;
  __CPROVER_locks_held[2] = 0;
  __CPROVER_locks_held[3] = 0;
  __CPROVER_thread_modular_child = 1;
  __CPROVER_thread_modular_children = 0;
}

/* FUNCTION: __CPROVER_thread_modular_create */

#ifndef __CPROVER_PTHREAD_H_INCLUDED
#  include <pthread.h>
#  define __CPROVER_PTHREAD_H_INCLUDED
#endif

unsigned long __CPROVER_next_thread_id;
__CPROVER_thread_local unsigned __CPROVER_thread_modular_children;

// pthread_create(thread, ...) in the creating thread (with
// --thread-modular; the new thread runs in a branch of its own).
int __CPROVER_thread_modular_create(void *thread)
{
__CPROVER_HIDE:;
  unsigned long id;
  __CPROVER_atomic_begin();
  id = ++__CPROVER_next_thread_id;
  __CPROVER_atomic_end();
  *(pthread_t *)thread = (pthread_t)id;
  __CPROVER_thread_modular_children++;
  return 0;
}

/* FUNCTION: __CPROVER_thread_modular_join */

#ifndef __CPROVER_LOCK_INVARIANTS_DEFINED
#  define __CPROVER_LOCK_INVARIANTS_DEFINED
struct __CPROVER_lock_invariantt
{
  void *mutex;
  _Bool (*inv)(void);
  void *object;
  __CPROVER_size_t size;
  // if not null: gives the object an arbitrary value (that keeps the
  // two-state candidates, see thread_modular.cpp)
  void (*havoc)(void);
};
#endif
struct __CPROVER_lock_invariantt __CPROVER_lock_invariants[4];
int __CPROVER_lock_invariant_count;
__CPROVER_thread_local _Bool __CPROVER_lock_invariant_evaluating;
__CPROVER_thread_local unsigned __CPROVER_thread_modular_children;

static void __CPROVER_join_havoc(int i)
{
__CPROVER_HIDE:;
  if(i >= __CPROVER_lock_invariant_count)
    return;
  struct __CPROVER_lock_invariantt *entry = &__CPROVER_lock_invariants[i];
  if(entry->havoc)
    entry->havoc();
  else if(entry->object)
    __CPROVER_havoc_slice(entry->object, entry->size);
}

static void __CPROVER_join_assume(int i)
{
__CPROVER_HIDE:;
  if(i >= __CPROVER_lock_invariant_count)
    return;
  struct __CPROVER_lock_invariantt *entry = &__CPROVER_lock_invariants[i];
  __CPROVER_lock_invariant_evaluating = 1;
  _Bool holds = entry->inv();
  __CPROVER_lock_invariant_evaluating = 0;
  __CPROVER_assume(holds);
}

// pthread_join (with --thread-modular): the thread has ended, after it
// changed the protected objects (keeping the invariants). The objects
// that threads write without protection the caller havocs.
int __CPROVER_thread_modular_join(void)
{
__CPROVER_HIDE:;
  if(__CPROVER_thread_modular_children > 0)
    __CPROVER_thread_modular_children--;
  // (all objects first: an invariant may read several)
  __CPROVER_join_havoc(0);
  __CPROVER_join_havoc(1);
  __CPROVER_join_havoc(2);
  __CPROVER_join_havoc(3);
  __CPROVER_join_assume(0);
  __CPROVER_join_assume(1);
  __CPROVER_join_assume(2);
  __CPROVER_join_assume(3);
  return 0;
}

/* FUNCTION: __CPROVER_thread_modular_check */

#ifndef __CPROVER_LOCK_INVARIANTS_DEFINED
#  define __CPROVER_LOCK_INVARIANTS_DEFINED
struct __CPROVER_lock_invariantt
{
  void *mutex;
  _Bool (*inv)(void);
  void *object;
  __CPROVER_size_t size;
  // if not null: gives the object an arbitrary value (that keeps the
  // two-state candidates, see thread_modular.cpp)
  void (*havoc)(void);
};
#endif
struct __CPROVER_lock_invariantt __CPROVER_lock_invariants[4];
__CPROVER_thread_local _Bool __CPROVER_lock_invariant_evaluating;
__CPROVER_thread_local void *__CPROVER_locks_held[4];
__CPROVER_thread_local _Bool __CPROVER_thread_modular_child;
__CPROVER_thread_local unsigned __CPROVER_thread_modular_children;
signed char __CPROVER_thread_modular_atomic_section;
int __CPROVER_lock_invariant_count;

static void __CPROVER_thread_modular_read_havoc(void *mutex, int i)
{
__CPROVER_HIDE:;
  if(i >= __CPROVER_lock_invariant_count)
    return;
  struct __CPROVER_lock_invariantt *entry = &__CPROVER_lock_invariants[i];
  if(entry->mutex != mutex)
    return;
  if(entry->havoc)
    entry->havoc();
  else if(entry->object)
    __CPROVER_havoc_slice(entry->object, entry->size);
}

static void __CPROVER_thread_modular_read_assume(void *mutex, int i)
{
__CPROVER_HIDE:;
  if(i >= __CPROVER_lock_invariant_count)
    return;
  struct __CPROVER_lock_invariantt *entry = &__CPROVER_lock_invariants[i];
  if(entry->mutex != mutex)
    return;
  __CPROVER_lock_invariant_evaluating = 1;
  _Bool holds = entry->inv();
  __CPROVER_lock_invariant_evaluating = 0;
  __CPROVER_assume(holds);
}

// Whether an access of an object that threads share is allowed (with
// --thread-modular; the caller asserts it): while other threads may run, a
// lock invariant must protect it, and the thread must hold its mutex (or
// evaluate its invariant, which only reads). A read without the mutex
// sees an arbitrary value, as others may write the object meanwhile (one
// that satisfies the invariant if the mutex is the atomic sections', whose
// changes others see whole).
_Bool __CPROVER_thread_modular_check(void *p, _Bool write)
{
__CPROVER_HIDE:;
  if(!__CPROVER_thread_modular_child && __CPROVER_thread_modular_children == 0)
    return 1;
  __CPROVER_field_decl_global("lock-owner", (unsigned char)0);
  unsigned char owner =
    __CPROVER_get_field((char *)p - __CPROVER_POINTER_OFFSET(p), "lock-owner");
  if(owner == 0)
    return 0;
  if(__CPROVER_lock_invariant_evaluating)
    return !write;
  if(owner > __CPROVER_lock_invariant_count || owner > 4)
    return 0;
  struct __CPROVER_lock_invariantt *entry =
    &__CPROVER_lock_invariants[owner - 1];
  void *mutex = entry->mutex;
  if(
    __CPROVER_locks_held[0] == mutex || __CPROVER_locks_held[1] == mutex ||
    __CPROVER_locks_held[2] == mutex || __CPROVER_locks_held[3] == mutex)
  {
    return 1;
  }
  if(write)
    return 0;
  if(mutex != &__CPROVER_thread_modular_atomic_section)
  {
    if(entry->havoc)
      entry->havoc();
    else
      __CPROVER_havoc_slice(entry->object, entry->size);
    return 1;
  }
  // (the atomic sections' changes are whole: all their objects get values
  // that satisfy their invariants together)
  __CPROVER_thread_modular_read_havoc(mutex, 0);
  __CPROVER_thread_modular_read_havoc(mutex, 1);
  __CPROVER_thread_modular_read_havoc(mutex, 2);
  __CPROVER_thread_modular_read_havoc(mutex, 3);
  __CPROVER_thread_modular_read_assume(mutex, 0);
  __CPROVER_thread_modular_read_assume(mutex, 1);
  __CPROVER_thread_modular_read_assume(mutex, 2);
  __CPROVER_thread_modular_read_assume(mutex, 3);
  return 1;
}

/* FUNCTION: __CPROVER_thread_modular_untracked */

__CPROVER_thread_local _Bool __CPROVER_thread_modular_child;
__CPROVER_thread_local unsigned __CPROVER_thread_modular_children;

// Whether an access through a pointer to an object that is not a global
// variable is allowed (with --thread-modular, which does not track such
// objects): only while no other thread runs.
_Bool __CPROVER_thread_modular_untracked(void)
{
__CPROVER_HIDE:;
  return !__CPROVER_thread_modular_child &&
         __CPROVER_thread_modular_children == 0;
}

/* FUNCTION: __CPROVER_lock_invariants_hold */

#ifndef __CPROVER_LOCK_INVARIANTS_DEFINED
#  define __CPROVER_LOCK_INVARIANTS_DEFINED
struct __CPROVER_lock_invariantt
{
  void *mutex;
  _Bool (*inv)(void);
  void *object;
  __CPROVER_size_t size;
  // if not null: gives the object an arbitrary value (that keeps the
  // two-state candidates, see thread_modular.cpp)
  void (*havoc)(void);
};
#endif
struct __CPROVER_lock_invariantt __CPROVER_lock_invariants[4];
int __CPROVER_lock_invariant_count;
__CPROVER_thread_local _Bool __CPROVER_lock_invariant_evaluating;
__CPROVER_thread_local void *__CPROVER_locks_held[4];

static _Bool __CPROVER_lock_invariant_holds(int i)
{
__CPROVER_HIDE:;
  if(i >= __CPROVER_lock_invariant_count)
    return 1;
  void *mutex = __CPROVER_lock_invariants[i].mutex;
  // (the thread may break the invariants of the mutexes it holds)
  if(
    __CPROVER_locks_held[0] == mutex || __CPROVER_locks_held[1] == mutex ||
    __CPROVER_locks_held[2] == mutex || __CPROVER_locks_held[3] == mutex)
  {
    return 1;
  }
  __CPROVER_lock_invariant_evaluating = 1;
  _Bool holds = __CPROVER_lock_invariants[i].inv();
  __CPROVER_lock_invariant_evaluating = 0;
  return holds;
}

// Whether the invariants of the mutexes that the thread does not hold
// hold (with --thread-modular, the caller asserts it where a thread
// starts: the thread assumes them when it locks the mutexes).
_Bool __CPROVER_lock_invariants_hold(void)
{
__CPROVER_HIDE:;
  return __CPROVER_lock_invariant_holds(0) &&
         __CPROVER_lock_invariant_holds(1) &&
         __CPROVER_lock_invariant_holds(2) && __CPROVER_lock_invariant_holds(3);
}

/* FUNCTION: __CPROVER_lock_invariant_havoc */

#ifndef __CPROVER_LOCK_INVARIANTS_DEFINED
#  define __CPROVER_LOCK_INVARIANTS_DEFINED
struct __CPROVER_lock_invariantt
{
  void *mutex;
  _Bool (*inv)(void);
  void *object;
  __CPROVER_size_t size;
  // if not null: gives the object an arbitrary value (that keeps the
  // two-state candidates, see thread_modular.cpp)
  void (*havoc)(void);
};
#endif
struct __CPROVER_lock_invariantt __CPROVER_lock_invariants[4];
int __CPROVER_lock_invariant_count;

static void
__CPROVER_lock_invariant_set_havoc(int i, void *object, void (*havoc)(void))
{
__CPROVER_HIDE:;
  if(
    i < __CPROVER_lock_invariant_count &&
    __CPROVER_lock_invariants[i].object == object)
  {
    __CPROVER_lock_invariants[i].havoc = havoc;
  }
}

// The lock invariants of object give it arbitrary values by havoc.
void __CPROVER_lock_invariant_havoc(void *object, void (*havoc)(void))
{
__CPROVER_HIDE:;
  __CPROVER_lock_invariant_set_havoc(0, object, havoc);
  __CPROVER_lock_invariant_set_havoc(1, object, havoc);
  __CPROVER_lock_invariant_set_havoc(2, object, havoc);
  __CPROVER_lock_invariant_set_havoc(3, object, havoc);
}
