// Lock invariants and thread-modular verification of programs with POSIX
// threads (cbmc --thread-modular; src/goto-instrument/thread_modular.cpp
// inserts the calls of these functions). The design is that of the Go
// front-end's --go-modular (doc/architectural/go-verification-roadmap.md,
// item D.4). At most 8 lock invariants (objects) and 8 held mutexes per
// thread.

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
  // if not 0: the object is one that threads reach through pointers (at
  // its anchor), whose protected fields __CPROVER_thread_modular_heap_havoc
  // of this kind gives arbitrary values (see thread_modular_heap.cpp; no
  // function pointer, which the calls of havoc, whose entry may be any,
  // would call too, with any object)
  int heap_kind;
};
// (unrolled: the loops of the program are bounded by --unwind)
#  define __CPROVER_TM_EACH(F) F(0) F(1) F(2) F(3) F(4) F(5) F(6) F(7)
#endif
struct __CPROVER_lock_invariantt __CPROVER_lock_invariants[8];
int __CPROVER_lock_invariant_count;
// the object of the lock invariant that the runtime evaluates or havocs
// (for the invariants of objects that threads reach through pointers;
// thread-local, so that symex knows its value)
__CPROVER_thread_local void *__CPROVER_lock_invariant_object;
// whether the program declares lock invariants of its own, without havoc
// functions, and whether the atomic sections have lock invariants (set by
// thread_modular.cpp; thread-local, so that symex knows their values and
// leaves out the cases that cannot happen)
__CPROVER_thread_local _Bool __CPROVER_thread_modular_user_invariants;
__CPROVER_thread_local _Bool __CPROVER_thread_modular_atomics_used;
__CPROVER_thread_local _Bool __CPROVER_lock_invariant_evaluating;
// the mutexes that the thread holds, and those it holds for reading
__CPROVER_thread_local void *__CPROVER_locks_held[8];
__CPROVER_thread_local void *__CPROVER_locks_read_held[8];
__CPROVER_thread_local _Bool __CPROVER_thread_modular_child;
__CPROVER_thread_local unsigned __CPROVER_thread_modular_children;
signed char __CPROVER_thread_modular_atomic_section;
void __CPROVER_lock_invariant(
  void *mutex,
  _Bool (*inv)(void),
  void *object,
  __CPROVER_size_t size)
{
__CPROVER_HIDE:;
  // the owner of a protected region (at its first byte): 0, or 1 + the
  // number of the lock invariant that protects it
  __CPROVER_field_decl_global("lock-owner", (unsigned char)0);
  __CPROVER_assert(
    __CPROVER_lock_invariant_count < 8, "at most 8 lock invariants");
  __CPROVER_assume(__CPROVER_lock_invariant_count < 8);
  // (writes of the table, not through a pointer, which DFCC would check
  // against the write set of a loop that declares lock invariants, see
  // thread_modular.cpp's declarations at the first pthread_create)
  int i = __CPROVER_lock_invariant_count;
  __CPROVER_lock_invariants[i].mutex = mutex;
  __CPROVER_lock_invariants[i].inv = inv;
  __CPROVER_lock_invariants[i].object = object;
  __CPROVER_lock_invariants[i].size = size;
  __CPROVER_lock_invariants[i].havoc = 0;
  __CPROVER_lock_invariants[i].heap_kind = 0;
  __CPROVER_lock_invariant_count++;
  if(object)
    __CPROVER_set_field(
      (char *)object, "lock-owner", __CPROVER_lock_invariant_count);
  __CPROVER_lock_invariant_evaluating = 1;
  _Bool holds = (__CPROVER_lock_invariant_object = object, inv());
  __CPROVER_lock_invariant_evaluating = 0;
  __CPROVER_assert(holds, "the lock invariant holds where it is declared");
}

/* FUNCTION: __CPROVER_lock_acquired */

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
  // if not 0: the object is one that threads reach through pointers (at
  // its anchor), whose protected fields __CPROVER_thread_modular_heap_havoc
  // of this kind gives arbitrary values (see thread_modular_heap.cpp; no
  // function pointer, which the calls of havoc, whose entry may be any,
  // would call too, with any object)
  int heap_kind;
};
// (unrolled: the loops of the program are bounded by --unwind)
#  define __CPROVER_TM_EACH(F) F(0) F(1) F(2) F(3) F(4) F(5) F(6) F(7)
#endif
struct __CPROVER_lock_invariantt __CPROVER_lock_invariants[8];
int __CPROVER_lock_invariant_count;
// the object of the lock invariant that the runtime evaluates or havocs
// (for the invariants of objects that threads reach through pointers;
// thread-local, so that symex knows its value)
__CPROVER_thread_local void *__CPROVER_lock_invariant_object;
// whether the program declares lock invariants of its own, without havoc
// functions, and whether the atomic sections have lock invariants (set by
// thread_modular.cpp; thread-local, so that symex knows their values and
// leaves out the cases that cannot happen)
__CPROVER_thread_local _Bool __CPROVER_thread_modular_user_invariants;
__CPROVER_thread_local _Bool __CPROVER_thread_modular_atomics_used;
__CPROVER_thread_local _Bool __CPROVER_lock_invariant_evaluating;
// the mutexes that the thread holds, and those it holds for reading
__CPROVER_thread_local void *__CPROVER_locks_held[8];
__CPROVER_thread_local void *__CPROVER_locks_read_held[8];
__CPROVER_thread_local _Bool __CPROVER_thread_modular_child;
__CPROVER_thread_local unsigned __CPROVER_thread_modular_children;
// the mutex whose acquisition gives its objects new values, if any
__CPROVER_thread_local void *__CPROVER_thread_modular_acquiring;
signed char __CPROVER_thread_modular_atomic_section;
// the havoc of the protected fields of the object at anchor, of kind (a
// lock invariant's heap_kind), which thread_modular_heap.cpp generates
void __CPROVER_thread_modular_heap_havoc(void *anchor, int kind);
// whether there are such objects (set by thread_modular_heap.cpp;
// thread-local, so that symex knows its value and leaves out their cases)
__CPROVER_thread_local _Bool __CPROVER_thread_modular_heap_used;
static void __CPROVER_lock_havoc(void *mutex, int i)
{
__CPROVER_HIDE:;
  if(i >= __CPROVER_lock_invariant_count)
    return;
  struct __CPROVER_lock_invariantt *entry = &__CPROVER_lock_invariants[i];
  if(entry->mutex != mutex)
    return;
  // other threads may have changed the object while they held the mutex
  if(__CPROVER_thread_modular_heap_used && entry->heap_kind)
    __CPROVER_thread_modular_heap_havoc(entry->object, entry->heap_kind);
  else if(!__CPROVER_thread_modular_user_invariants || entry->havoc)
  {
    __CPROVER_lock_invariant_object = entry->object;
    entry->havoc();
  }
  else if(entry->object)
  {
    // (the size of the array of new values that havoc_slice declares
    // must not read shared memory, which symex renames in expressions
    // only, not in types: a local copy)
    __CPROVER_size_t object_size = entry->size;
    __CPROVER_havoc_slice(entry->object, object_size);
  }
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
  _Bool holds = (__CPROVER_lock_invariant_object = entry->object, entry->inv());
  __CPROVER_lock_invariant_evaluating = 0;
  __CPROVER_assume(holds);
}

// (two functions, not one with the array as a parameter: DFCC knows the
// arrays as ghost state, but not a pointer to them)
static void __CPROVER_lock_hold(void *mutex)
{
__CPROVER_HIDE:;
#define __CPROVER_TM_HOLD(i)                                                   \
  if(!__CPROVER_locks_held[i])                                                 \
  {                                                                            \
    __CPROVER_locks_held[i] = mutex;                                           \
    return;                                                                    \
  }
  __CPROVER_TM_EACH(__CPROVER_TM_HOLD)
  __CPROVER_assert(0, "a thread holds at most 8 mutexes");
  __CPROVER_assume(0);
}

static void __CPROVER_lock_read_hold(void *mutex)
{
__CPROVER_HIDE:;
#define __CPROVER_TM_READ_HOLD(i)                                              \
  if(!__CPROVER_locks_read_held[i])                                            \
  {                                                                            \
    __CPROVER_locks_read_held[i] = mutex;                                      \
    return;                                                                    \
  }
  __CPROVER_TM_EACH(__CPROVER_TM_READ_HOLD)
  __CPROVER_assert(0, "a thread holds at most 8 mutexes for reading");
  __CPROVER_assume(0);
}

// After the program's pthread_mutex_lock(mutex) (or the acquisition of a
// read-write lock, for reading if read): the thread holds it, and the
// invariants of mutex hold (with modular, for arbitrary values of the
// objects it protects, all of which get them before any invariant is
// assumed, as an invariant may read several).
void __CPROVER_lock_acquired(void *mutex, _Bool modular, _Bool read)
{
__CPROVER_HIDE:;
  if(read)
    __CPROVER_lock_read_hold(mutex);
  else
    __CPROVER_lock_hold(mutex);
#define __CPROVER_TM_HAVOC(i) __CPROVER_lock_havoc(mutex, i);
#define __CPROVER_TM_ASSUME(i) __CPROVER_lock_assume(mutex, i);
  // (with --thread-modular, while no other thread runs, none changed the
  // objects: they keep the thread's values, which need not satisfy the
  // invariants, as the thread may have written them without the mutex)
  const _Bool others =
    __CPROVER_thread_modular_child || __CPROVER_thread_modular_children != 0;
  if(modular && others)
  {
    // (the thread holds mutex, but other threads changed its objects
    // until now, see __CPROVER_thread_modular_kept)
    __CPROVER_thread_modular_acquiring = mutex;
    __CPROVER_TM_EACH(__CPROVER_TM_HAVOC)
    __CPROVER_thread_modular_acquiring = 0;
  }
  if(!modular || others)
  {
    __CPROVER_TM_EACH(__CPROVER_TM_ASSUME)
  }
}

/* FUNCTION: __CPROVER_lock_static */

__CPROVER_thread_local void *__CPROVER_locks_held[8];
__CPROVER_thread_local void *__CPROVER_locks_read_held[8];
__CPROVER_thread_local _Bool __CPROVER_thread_modular_child;
__CPROVER_thread_local unsigned __CPROVER_thread_modular_children;
__CPROVER_thread_local void *__CPROVER_thread_modular_acquiring;
#ifndef __CPROVER_TM_EACH
// (unrolled: the loops of the program are bounded by --unwind)
#  define __CPROVER_TM_EACH(F) F(0) F(1) F(2) F(3) F(4) F(5) F(6) F(7)
#endif

// The bookkeeping of a lock whose invariants thread_modular.cpp havocs
// and assumes (and asserts) itself, with calls of the functions of the
// lock's own (rather than through the table of all invariants, which
// symex would look at whole), by \p operation:
// 0 (1): after the acquisition of mutex (for reading): the thread holds
// it; \return whether other threads may have changed its objects (then
// mutex is being acquired, see __CPROVER_thread_modular_kept, until 2);
// 2: the havocs are done; 3: before the release of mutex: the thread no
// longer holds it.
_Bool __CPROVER_lock_static(void *mutex, int operation)
{
__CPROVER_HIDE:;
  if(operation == 2)
  {
    __CPROVER_thread_modular_acquiring = 0;
    return 1;
  }
  if(operation == 3)
  {
#define __CPROVER_TM_STATIC_RELEASE(i)                                         \
  if(__CPROVER_locks_held[i] == mutex)                                         \
    __CPROVER_locks_held[i] = 0;                                               \
  else if(__CPROVER_locks_read_held[i] == mutex)                               \
    __CPROVER_locks_read_held[i] = 0;
    __CPROVER_TM_EACH(__CPROVER_TM_STATIC_RELEASE)
    return 1;
  }
  _Bool done = 0;
#define __CPROVER_TM_STATIC_HOLD(i)                                            \
  if(!done && operation == 0 && !__CPROVER_locks_held[i])                      \
  {                                                                            \
    __CPROVER_locks_held[i] = mutex;                                           \
    done = 1;                                                                  \
  }                                                                            \
  if(!done && operation == 1 && !__CPROVER_locks_read_held[i])                 \
  {                                                                            \
    __CPROVER_locks_read_held[i] = mutex;                                      \
    done = 1;                                                                  \
  }
  __CPROVER_TM_EACH(__CPROVER_TM_STATIC_HOLD)
  __CPROVER_assert(done, "a thread holds at most 8 mutexes");
  __CPROVER_assume(done);
  const _Bool others =
    __CPROVER_thread_modular_child || __CPROVER_thread_modular_children != 0;
  if(others)
    __CPROVER_thread_modular_acquiring = mutex;
  return others;
}

/* FUNCTION: __CPROVER_lock_release_check */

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
  // if not 0: the object is one that threads reach through pointers (at
  // its anchor), whose protected fields __CPROVER_thread_modular_heap_havoc
  // of this kind gives arbitrary values (see thread_modular_heap.cpp; no
  // function pointer, which the calls of havoc, whose entry may be any,
  // would call too, with any object)
  int heap_kind;
};
// (unrolled: the loops of the program are bounded by --unwind)
#  define __CPROVER_TM_EACH(F) F(0) F(1) F(2) F(3) F(4) F(5) F(6) F(7)
#endif
struct __CPROVER_lock_invariantt __CPROVER_lock_invariants[8];
int __CPROVER_lock_invariant_count;
// the object of the lock invariant that the runtime evaluates or havocs
// (for the invariants of objects that threads reach through pointers;
// thread-local, so that symex knows its value)
__CPROVER_thread_local void *__CPROVER_lock_invariant_object;
// whether the program declares lock invariants of its own, without havoc
// functions, and whether the atomic sections have lock invariants (set by
// thread_modular.cpp; thread-local, so that symex knows their values and
// leaves out the cases that cannot happen)
__CPROVER_thread_local _Bool __CPROVER_thread_modular_user_invariants;
__CPROVER_thread_local _Bool __CPROVER_thread_modular_atomics_used;
__CPROVER_thread_local _Bool __CPROVER_lock_invariant_evaluating;
// the mutexes that the thread holds, and those it holds for reading
__CPROVER_thread_local void *__CPROVER_locks_held[8];
__CPROVER_thread_local void *__CPROVER_locks_read_held[8];
__CPROVER_thread_local _Bool __CPROVER_thread_modular_child;
__CPROVER_thread_local unsigned __CPROVER_thread_modular_children;
signed char __CPROVER_thread_modular_atomic_section;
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
  _Bool holds =
    (__CPROVER_lock_invariant_object = __CPROVER_lock_invariants[i].object,
     __CPROVER_lock_invariants[i].inv());
  __CPROVER_lock_invariant_evaluating = 0;
  return holds;
}

// Before the program's release of mutex (pthread_mutex_unlock, the unlock
// of a read-write lock, pthread_cond_wait): whether the invariants of
// mutex hold (the caller asserts it); the thread then no longer holds
// mutex.
_Bool __CPROVER_lock_release_check(void *mutex)
{
__CPROVER_HIDE:;
  _Bool holds = 1;
#define __CPROVER_TM_HOLDS(i) holds = holds && __CPROVER_lock_holds(mutex, i);
  __CPROVER_TM_EACH(__CPROVER_TM_HOLDS)
#define __CPROVER_TM_RELEASE(i)                                                \
  if(__CPROVER_locks_held[i] == mutex)                                         \
    __CPROVER_locks_held[i] = 0;                                               \
  else if(__CPROVER_locks_read_held[i] == mutex)                               \
    __CPROVER_locks_read_held[i] = 0;
  __CPROVER_TM_EACH(__CPROVER_TM_RELEASE)
  return holds;
}

/* FUNCTION: __CPROVER_thread_modular_fork */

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
  // if not 0: the object is one that threads reach through pointers (at
  // its anchor), whose protected fields __CPROVER_thread_modular_heap_havoc
  // of this kind gives arbitrary values (see thread_modular_heap.cpp; no
  // function pointer, which the calls of havoc, whose entry may be any,
  // would call too, with any object)
  int heap_kind;
};
// (unrolled: the loops of the program are bounded by --unwind)
#  define __CPROVER_TM_EACH(F) F(0) F(1) F(2) F(3) F(4) F(5) F(6) F(7)
#endif
struct __CPROVER_lock_invariantt __CPROVER_lock_invariants[8];
int __CPROVER_lock_invariant_count;
// the object of the lock invariant that the runtime evaluates or havocs
// (for the invariants of objects that threads reach through pointers;
// thread-local, so that symex knows its value)
__CPROVER_thread_local void *__CPROVER_lock_invariant_object;
// whether the program declares lock invariants of its own, without havoc
// functions, and whether the atomic sections have lock invariants (set by
// thread_modular.cpp; thread-local, so that symex knows their values and
// leaves out the cases that cannot happen)
__CPROVER_thread_local _Bool __CPROVER_thread_modular_user_invariants;
__CPROVER_thread_local _Bool __CPROVER_thread_modular_atomics_used;
__CPROVER_thread_local _Bool __CPROVER_lock_invariant_evaluating;
// the mutexes that the thread holds, and those it holds for reading
__CPROVER_thread_local void *__CPROVER_locks_held[8];
__CPROVER_thread_local void *__CPROVER_locks_read_held[8];
__CPROVER_thread_local _Bool __CPROVER_thread_modular_child;
__CPROVER_thread_local unsigned __CPROVER_thread_modular_children;
signed char __CPROVER_thread_modular_atomic_section;
__CPROVER_thread_local unsigned long __CPROVER_thread_id = 0;
unsigned long __CPROVER_next_thread_id;

// At the start of the branch of a thread that pthread_create starts (with
// --thread-modular): a fresh identity, and the initial thread-local state.
void __CPROVER_thread_modular_fork(void)
{
__CPROVER_HIDE:;
  __CPROVER_atomic_begin();
  __CPROVER_thread_id = ++__CPROVER_next_thread_id;
  __CPROVER_atomic_end();
  __CPROVER_lock_invariant_evaluating = 0;
#define __CPROVER_TM_FREE(i)                                                   \
  __CPROVER_locks_held[i] = 0;                                                 \
  __CPROVER_locks_read_held[i] = 0;
  __CPROVER_TM_EACH(__CPROVER_TM_FREE)
  __CPROVER_thread_modular_child = 1;
  __CPROVER_thread_modular_children = 0;
}

/* FUNCTION: __CPROVER_thread_modular_create */

unsigned long __CPROVER_next_thread_id;
__CPROVER_thread_local unsigned __CPROVER_thread_modular_children;

// pthread_create(thread, ...) in the creating thread (with
// --thread-modular; the new thread runs in a branch of its own): \return
// the new thread's identity, which the caller writes into *thread (in the
// program's function, where the loops' contracts see the write).
unsigned long __CPROVER_thread_modular_create(void)
{
__CPROVER_HIDE:;
  unsigned long id;
  __CPROVER_atomic_begin();
  id = ++__CPROVER_next_thread_id;
  __CPROVER_atomic_end();
  __CPROVER_thread_modular_children++;
  return id;
}

/* FUNCTION: __CPROVER_thread_modular_join */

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
  // if not 0: the object is one that threads reach through pointers (at
  // its anchor), whose protected fields __CPROVER_thread_modular_heap_havoc
  // of this kind gives arbitrary values (see thread_modular_heap.cpp; no
  // function pointer, which the calls of havoc, whose entry may be any,
  // would call too, with any object)
  int heap_kind;
};
// (unrolled: the loops of the program are bounded by --unwind)
#  define __CPROVER_TM_EACH(F) F(0) F(1) F(2) F(3) F(4) F(5) F(6) F(7)
#endif
struct __CPROVER_lock_invariantt __CPROVER_lock_invariants[8];
int __CPROVER_lock_invariant_count;
// the object of the lock invariant that the runtime evaluates or havocs
// (for the invariants of objects that threads reach through pointers;
// thread-local, so that symex knows its value)
__CPROVER_thread_local void *__CPROVER_lock_invariant_object;
// whether the program declares lock invariants of its own, without havoc
// functions, and whether the atomic sections have lock invariants (set by
// thread_modular.cpp; thread-local, so that symex knows their values and
// leaves out the cases that cannot happen)
__CPROVER_thread_local _Bool __CPROVER_thread_modular_user_invariants;
__CPROVER_thread_local _Bool __CPROVER_thread_modular_atomics_used;
__CPROVER_thread_local _Bool __CPROVER_lock_invariant_evaluating;
// the mutexes that the thread holds, and those it holds for reading
__CPROVER_thread_local void *__CPROVER_locks_held[8];
__CPROVER_thread_local void *__CPROVER_locks_read_held[8];
__CPROVER_thread_local _Bool __CPROVER_thread_modular_child;
__CPROVER_thread_local unsigned __CPROVER_thread_modular_children;
signed char __CPROVER_thread_modular_atomic_section;
// the havoc of the protected fields of the object at anchor, of kind (a
// lock invariant's heap_kind), which thread_modular_heap.cpp generates
void __CPROVER_thread_modular_heap_havoc(void *anchor, int kind);
// whether there are such objects (set by thread_modular_heap.cpp;
// thread-local, so that symex knows its value and leaves out their cases)
__CPROVER_thread_local _Bool __CPROVER_thread_modular_heap_used;
static void __CPROVER_join_havoc(int i)
{
__CPROVER_HIDE:;
  if(i >= __CPROVER_lock_invariant_count)
    return;
  struct __CPROVER_lock_invariantt *entry = &__CPROVER_lock_invariants[i];
  if(__CPROVER_thread_modular_heap_used && entry->heap_kind)
    __CPROVER_thread_modular_heap_havoc(entry->object, entry->heap_kind);
  else if(!__CPROVER_thread_modular_user_invariants || entry->havoc)
  {
    __CPROVER_lock_invariant_object = entry->object;
    entry->havoc();
  }
  else if(entry->object)
  {
    // (the size of the array of new values that havoc_slice declares
    // must not read shared memory, which symex renames in expressions
    // only, not in types: a local copy)
    __CPROVER_size_t object_size = entry->size;
    __CPROVER_havoc_slice(entry->object, object_size);
  }
}

static void __CPROVER_join_assume(int i)
{
__CPROVER_HIDE:;
  if(i >= __CPROVER_lock_invariant_count)
    return;
  struct __CPROVER_lock_invariantt *entry = &__CPROVER_lock_invariants[i];
  __CPROVER_lock_invariant_evaluating = 1;
  _Bool holds = (__CPROVER_lock_invariant_object = entry->object, entry->inv());
  __CPROVER_lock_invariant_evaluating = 0;
  __CPROVER_assume(holds);
}

// pthread_join (with --thread-modular): the thread has ended, after it
// changed the protected objects (keeping the invariants; all objects get
// their values first). The objects that threads write without protection
// the caller havocs.
int __CPROVER_thread_modular_join(void)
{
__CPROVER_HIDE:;
  if(__CPROVER_thread_modular_children > 0)
    __CPROVER_thread_modular_children--;
#define __CPROVER_TM_JOIN_HAVOC(i) __CPROVER_join_havoc(i);
#define __CPROVER_TM_JOIN_ASSUME(i) __CPROVER_join_assume(i);
  __CPROVER_TM_EACH(__CPROVER_TM_JOIN_HAVOC)
  __CPROVER_TM_EACH(__CPROVER_TM_JOIN_ASSUME)
  return 0;
}

/* FUNCTION: __CPROVER_thread_modular_check */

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
  // if not 0: the object is one that threads reach through pointers (at
  // its anchor), whose protected fields __CPROVER_thread_modular_heap_havoc
  // of this kind gives arbitrary values (see thread_modular_heap.cpp; no
  // function pointer, which the calls of havoc, whose entry may be any,
  // would call too, with any object)
  int heap_kind;
};
// (unrolled: the loops of the program are bounded by --unwind)
#  define __CPROVER_TM_EACH(F) F(0) F(1) F(2) F(3) F(4) F(5) F(6) F(7)
#endif
struct __CPROVER_lock_invariantt __CPROVER_lock_invariants[8];
int __CPROVER_lock_invariant_count;
// the object of the lock invariant that the runtime evaluates or havocs
// (for the invariants of objects that threads reach through pointers;
// thread-local, so that symex knows its value)
__CPROVER_thread_local void *__CPROVER_lock_invariant_object;
// whether the program declares lock invariants of its own, without havoc
// functions, and whether the atomic sections have lock invariants (set by
// thread_modular.cpp; thread-local, so that symex knows their values and
// leaves out the cases that cannot happen)
__CPROVER_thread_local _Bool __CPROVER_thread_modular_user_invariants;
__CPROVER_thread_local _Bool __CPROVER_thread_modular_atomics_used;
__CPROVER_thread_local _Bool __CPROVER_lock_invariant_evaluating;
// the mutexes that the thread holds, and those it holds for reading
__CPROVER_thread_local void *__CPROVER_locks_held[8];
__CPROVER_thread_local void *__CPROVER_locks_read_held[8];
__CPROVER_thread_local _Bool __CPROVER_thread_modular_child;
__CPROVER_thread_local unsigned __CPROVER_thread_modular_children;
__CPROVER_thread_local unsigned long __CPROVER_thread_id;
// whether the havoc of a lock invariant is for a read without its mutex
// (the havocs of thread_modular_heap.cpp then give the lists' roots
// pointers that the thread cannot dereference, rather than fresh nodes)
__CPROVER_thread_local _Bool __CPROVER_thread_modular_race_mode;
__CPROVER_thread_local _Bool __CPROVER_thread_modular_racy_read;
signed char __CPROVER_thread_modular_atomic_section;
// the havoc of the protected fields of the object at anchor, of kind (a
// lock invariant's heap_kind), which thread_modular_heap.cpp generates
void __CPROVER_thread_modular_heap_havoc(void *anchor, int kind);
// whether there are such objects (set by thread_modular_heap.cpp;
// thread-local, so that symex knows its value and leaves out their cases)
__CPROVER_thread_local _Bool __CPROVER_thread_modular_heap_used;
static void __CPROVER_thread_modular_read_havoc(void *mutex, int i)
{
__CPROVER_HIDE:;
  if(i >= __CPROVER_lock_invariant_count)
    return;
  struct __CPROVER_lock_invariantt *entry = &__CPROVER_lock_invariants[i];
  if(entry->mutex != mutex)
    return;
  if(__CPROVER_thread_modular_heap_used && entry->heap_kind)
    __CPROVER_thread_modular_heap_havoc(entry->object, entry->heap_kind);
  else if(!__CPROVER_thread_modular_user_invariants || entry->havoc)
  {
    __CPROVER_lock_invariant_object = entry->object;
    entry->havoc();
  }
  else if(entry->object)
  {
    // (the size of the array of new values that havoc_slice declares
    // must not read shared memory, which symex renames in expressions
    // only, not in types: a local copy)
    __CPROVER_size_t object_size = entry->size;
    __CPROVER_havoc_slice(entry->object, object_size);
  }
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
  _Bool holds = (__CPROVER_lock_invariant_object = entry->object, entry->inv());
  __CPROVER_lock_invariant_evaluating = 0;
  __CPROVER_assume(holds);
}

// Whether an access of a protected region (at p, its first byte; of size
// bytes) that threads share is allowed (with --thread-modular; the caller
// asserts it): while other threads may run, a lock invariant must protect
// it, and the thread must hold its mutex (for writing, to write), or
// evaluate its invariant (which only reads). A read without the mutex sees
// an arbitrary value, as others may write the object meanwhile (one that
// satisfies the invariants if the mutex is the atomic sections', whose
// changes others see whole).
_Bool __CPROVER_thread_modular_check(
  void *p,
  _Bool write,
  __CPROVER_size_t size)
{
__CPROVER_HIDE:;
// (the program's accesses check the pointers themselves)
#pragma CPROVER check push
#pragma CPROVER check disable "pointer"
#pragma CPROVER check disable "pointer-primitive"
  if(!__CPROVER_thread_modular_child && __CPROVER_thread_modular_children == 0)
    return 1;
  __CPROVER_field_decl_global("lock-owner", (unsigned char)0);
  // (a region at p, such as a field, else the whole object)
  unsigned char owner = __CPROVER_get_field((char *)p, "lock-owner");
  if(owner == 0)
  {
    owner = __CPROVER_get_field(
      (char *)p - __CPROVER_POINTER_OFFSET(p), "lock-owner");
  }
  if(owner == 0)
    return 0;
  // (a field that the threads only read: see __CPROVER_thread_modular_owns)
  if(owner == 127)
    return !write;
  // (a region that a thread owns: see __CPROVER_thread_modular_own_region)
  if(owner >= 128)
    return owner == 128 + __CPROVER_thread_id;
  if(__CPROVER_lock_invariant_evaluating)
    return !write;
  if(owner > __CPROVER_lock_invariant_count || owner > 8)
    return 0;
  struct __CPROVER_lock_invariantt *entry =
    &__CPROVER_lock_invariants[owner - 1];
  void *mutex = entry->mutex;
  _Bool held = 0, read_held = 0;
#define __CPROVER_TM_HELD(i)                                                   \
  held = held || __CPROVER_locks_held[i] == mutex;                             \
  read_held = read_held || __CPROVER_locks_read_held[i] == mutex;
  __CPROVER_TM_EACH(__CPROVER_TM_HELD)
  if(held || (read_held && !write))
    return 1;
  if(write || __CPROVER_thread_modular_race_mode)
    return 0;
  // (the atomic sections' case only if they protect objects: symex then
  // leaves it out)
  if(
    !__CPROVER_thread_modular_atomics_used ||
    mutex != &__CPROVER_thread_modular_atomic_section)
  {
    // (of an object that threads reach through a pointer: the bytes
    // read, as the entry, which symex need not know, may be any, and so
    // would the object of its havoc be, which writes all its fields)
    if(__CPROVER_thread_modular_heap_used && entry->heap_kind)
      __CPROVER_havoc_slice(p, size);
    else if(!__CPROVER_thread_modular_user_invariants || entry->havoc)
    {
      __CPROVER_lock_invariant_object = entry->object;
      __CPROVER_thread_modular_racy_read = 1;
      entry->havoc();
      __CPROVER_thread_modular_racy_read = 0;
    }
    else
    {
      // (a local copy of the size, see __CPROVER_lock_havoc)
      __CPROVER_size_t object_size = entry->size;
      __CPROVER_havoc_slice(entry->object, object_size);
    }
    return 1;
  }
  // (the atomic sections' changes are whole: all their objects get values
  // that satisfy their invariants together)
#define __CPROVER_TM_READ_HAVOC(i)                                             \
  __CPROVER_thread_modular_read_havoc(mutex, i);
#define __CPROVER_TM_READ_ASSUME(i)                                            \
  __CPROVER_thread_modular_read_assume(mutex, i);
  __CPROVER_TM_EACH(__CPROVER_TM_READ_HAVOC)
  __CPROVER_TM_EACH(__CPROVER_TM_READ_ASSUME)
  return 1;
#pragma CPROVER check pop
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

/* FUNCTION: __CPROVER_thread_modular_holds */

__CPROVER_thread_local void *__CPROVER_locks_held[8];
#ifndef __CPROVER_TM_EACH
// (unrolled: the loops of the program are bounded by --unwind)
#  define __CPROVER_TM_EACH(F) F(0) F(1) F(2) F(3) F(4) F(5) F(6) F(7)
#endif

// Whether the thread holds mutex (for writing, with --thread-modular).
_Bool __CPROVER_thread_modular_holds(void *mutex)
{
__CPROVER_HIDE:;
  _Bool held = 0;
#define __CPROVER_TM_HOLDS_MUTEX(i)                                            \
  held = held || __CPROVER_locks_held[i] == mutex;
  __CPROVER_TM_EACH(__CPROVER_TM_HOLDS_MUTEX)
  return held;
}

/* FUNCTION: __CPROVER_thread_modular_guard */

__CPROVER_thread_local void *__CPROVER_locks_held[8];
#ifndef __CPROVER_TM_EACH
// (unrolled: the loops of the program are bounded by --unwind)
#  define __CPROVER_TM_EACH(F) F(0) F(1) F(2) F(3) F(4) F(5) F(6) F(7)
#endif

// Race mode (--data-race-check with --thread-modular): whether the thread
// holds guard, so that its read of the object at p races with no write:
// guard is a mutex that every write of the object holds, and then, with
// havoc, the size bytes at p get arbitrary values (others may have changed
// them since the thread last saw them, under the object's own mutex); or
// guard is an emulated lock whose own variable is at p, which only the
// holder writes (it releases the lock), so that the thread's own view is
// the value (no havoc).
_Bool __CPROVER_thread_modular_guard(
  void *p,
  __CPROVER_size_t size,
  void *guard,
  _Bool havoc)
{
__CPROVER_HIDE:;
  _Bool held = 0;
#define __CPROVER_TM_HOLDS_GUARD(i)                                            \
  held = held || __CPROVER_locks_held[i] == guard;
  __CPROVER_TM_EACH(__CPROVER_TM_HOLDS_GUARD)
  if(held && havoc)
  {
    // (a local copy of the size, see __CPROVER_lock_havoc)
    __CPROVER_size_t object_size = size;
    __CPROVER_havoc_slice(p, object_size);
  }
  return held;
}

/* FUNCTION: __CPROVER_thread_modular_kept */

__CPROVER_thread_local void *__CPROVER_locks_held[8];
__CPROVER_thread_local void *__CPROVER_thread_modular_acquiring;
#ifndef __CPROVER_TM_EACH
// (unrolled: the loops of the program are bounded by --unwind)
#  define __CPROVER_TM_EACH(F) F(0) F(1) F(2) F(3) F(4) F(5) F(6) F(7)
#endif

// Whether no other thread changed the objects of mutex since the thread
// last saw them (with --thread-modular): the thread holds mutex, and
// does not acquire it now.
_Bool __CPROVER_thread_modular_kept(void *mutex)
{
__CPROVER_HIDE:;
  _Bool held = 0;
#define __CPROVER_TM_KEPT_MUTEX(i)                                             \
  held = held || __CPROVER_locks_held[i] == mutex;
  __CPROVER_TM_EACH(__CPROVER_TM_KEPT_MUTEX)
  return held && __CPROVER_thread_modular_acquiring != mutex;
}

/* FUNCTION: __CPROVER_lock_invariants_hold */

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
  // if not 0: the object is one that threads reach through pointers (at
  // its anchor), whose protected fields __CPROVER_thread_modular_heap_havoc
  // of this kind gives arbitrary values (see thread_modular_heap.cpp; no
  // function pointer, which the calls of havoc, whose entry may be any,
  // would call too, with any object)
  int heap_kind;
};
// (unrolled: the loops of the program are bounded by --unwind)
#  define __CPROVER_TM_EACH(F) F(0) F(1) F(2) F(3) F(4) F(5) F(6) F(7)
#endif
struct __CPROVER_lock_invariantt __CPROVER_lock_invariants[8];
int __CPROVER_lock_invariant_count;
// the object of the lock invariant that the runtime evaluates or havocs
// (for the invariants of objects that threads reach through pointers;
// thread-local, so that symex knows its value)
__CPROVER_thread_local void *__CPROVER_lock_invariant_object;
// whether the program declares lock invariants of its own, without havoc
// functions, and whether the atomic sections have lock invariants (set by
// thread_modular.cpp; thread-local, so that symex knows their values and
// leaves out the cases that cannot happen)
__CPROVER_thread_local _Bool __CPROVER_thread_modular_user_invariants;
__CPROVER_thread_local _Bool __CPROVER_thread_modular_atomics_used;
__CPROVER_thread_local _Bool __CPROVER_lock_invariant_evaluating;
// the mutexes that the thread holds, and those it holds for reading
__CPROVER_thread_local void *__CPROVER_locks_held[8];
__CPROVER_thread_local void *__CPROVER_locks_read_held[8];
__CPROVER_thread_local _Bool __CPROVER_thread_modular_child;
__CPROVER_thread_local unsigned __CPROVER_thread_modular_children;
signed char __CPROVER_thread_modular_atomic_section;
static _Bool __CPROVER_lock_invariant_holds(int i)
{
__CPROVER_HIDE:;
  if(i >= __CPROVER_lock_invariant_count)
    return 1;
  void *mutex = __CPROVER_lock_invariants[i].mutex;
  // (the thread may break the invariants of the mutexes it holds)
  _Bool held = 0;
#define __CPROVER_TM_HELD_BY(j) held = held || __CPROVER_locks_held[j] == mutex;
  __CPROVER_TM_EACH(__CPROVER_TM_HELD_BY)
  if(held)
    return 1;
  __CPROVER_lock_invariant_evaluating = 1;
  _Bool holds =
    (__CPROVER_lock_invariant_object = __CPROVER_lock_invariants[i].object,
     __CPROVER_lock_invariants[i].inv());
  __CPROVER_lock_invariant_evaluating = 0;
  return holds;
}

// Whether the invariants of the mutexes that the thread does not hold
// hold (with --thread-modular, the caller asserts it where a thread
// starts: the thread assumes them when it locks the mutexes).
_Bool __CPROVER_lock_invariants_hold(void)
{
__CPROVER_HIDE:;
  _Bool holds = 1;
#define __CPROVER_TM_ALL_HOLD(i)                                               \
  holds = holds && __CPROVER_lock_invariant_holds(i);
  __CPROVER_TM_EACH(__CPROVER_TM_ALL_HOLD)
  return holds;
}

/* FUNCTION: __CPROVER_lock_invariant_havoc */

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
  // if not 0: the object is one that threads reach through pointers (at
  // its anchor), whose protected fields __CPROVER_thread_modular_heap_havoc
  // of this kind gives arbitrary values (see thread_modular_heap.cpp; no
  // function pointer, which the calls of havoc, whose entry may be any,
  // would call too, with any object)
  int heap_kind;
};
// (unrolled: the loops of the program are bounded by --unwind)
#  define __CPROVER_TM_EACH(F) F(0) F(1) F(2) F(3) F(4) F(5) F(6) F(7)
#endif
struct __CPROVER_lock_invariantt __CPROVER_lock_invariants[8];
int __CPROVER_lock_invariant_count;
// the object of the lock invariant that the runtime evaluates or havocs
// (for the invariants of objects that threads reach through pointers;
// thread-local, so that symex knows its value)
__CPROVER_thread_local void *__CPROVER_lock_invariant_object;
// whether the program declares lock invariants of its own, without havoc
// functions, and whether the atomic sections have lock invariants (set by
// thread_modular.cpp; thread-local, so that symex knows their values and
// leaves out the cases that cannot happen)
__CPROVER_thread_local _Bool __CPROVER_thread_modular_user_invariants;
__CPROVER_thread_local _Bool __CPROVER_thread_modular_atomics_used;
__CPROVER_thread_local _Bool __CPROVER_lock_invariant_evaluating;
// the mutexes that the thread holds, and those it holds for reading
__CPROVER_thread_local void *__CPROVER_locks_held[8];
__CPROVER_thread_local void *__CPROVER_locks_read_held[8];
__CPROVER_thread_local _Bool __CPROVER_thread_modular_child;
__CPROVER_thread_local unsigned __CPROVER_thread_modular_children;
signed char __CPROVER_thread_modular_atomic_section;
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
#define __CPROVER_TM_SET_HAVOC(i)                                              \
  __CPROVER_lock_invariant_set_havoc(i, object, havoc);
  __CPROVER_TM_EACH(__CPROVER_TM_SET_HAVOC)
}

/* FUNCTION: __CPROVER_lock_invariant_heap_havoc */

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
  // if not 0: the object is one that threads reach through pointers (at
  // its anchor), whose protected fields __CPROVER_thread_modular_heap_havoc
  // of this kind gives arbitrary values (see thread_modular_heap.cpp; no
  // function pointer, which the calls of havoc, whose entry may be any,
  // would call too, with any object)
  int heap_kind;
};
// (unrolled: the loops of the program are bounded by --unwind)
#  define __CPROVER_TM_EACH(F) F(0) F(1) F(2) F(3) F(4) F(5) F(6) F(7)
#endif
struct __CPROVER_lock_invariantt __CPROVER_lock_invariants[8];
int __CPROVER_lock_invariant_count;
static void
__CPROVER_lock_invariant_set_heap_havoc(int i, void *object, int kind)
{
__CPROVER_HIDE:;
  if(
    i < __CPROVER_lock_invariant_count &&
    __CPROVER_lock_invariants[i].object == object)
  {
    __CPROVER_lock_invariants[i].heap_kind = kind;
  }
}

// Sets the kind of the havoc of the lock invariant of object (an object
// that threads reach through pointers, at its anchor, see
// __CPROVER_thread_modular_heap_havoc).
void __CPROVER_lock_invariant_heap_havoc(void *object, int kind)
{
__CPROVER_HIDE:;
#define __CPROVER_TM_SET_HEAP_HAVOC(i)                                         \
  __CPROVER_lock_invariant_set_heap_havoc(i, object, kind);
  __CPROVER_TM_EACH(__CPROVER_TM_SET_HEAP_HAVOC)
}

/* FUNCTION: __CPROVER_thread_modular_own */

__CPROVER_thread_local unsigned long __CPROVER_thread_id;

// After an allocation of the program (with --thread-modular): the thread
// owns the object (its owner, 128 + the thread's number, is at its first
// byte).
void __CPROVER_thread_modular_own(void *p)
{
__CPROVER_HIDE:;
// (the program's accesses check the pointers themselves)
#pragma CPROVER check push
#pragma CPROVER check disable "pointer"
#pragma CPROVER check disable "pointer-primitive"
  if(!p)
    return;
  __CPROVER_field_decl_global("lock-owner", (unsigned char)0);
  __CPROVER_assert(
    __CPROVER_thread_id < 127,
    "at most 127 threads own objects (--thread-modular)");
  __CPROVER_set_field(
    (char *)p - __CPROVER_POINTER_OFFSET(p),
    "lock-owner",
    128 + __CPROVER_thread_id);
#pragma CPROVER check pop
}

/* FUNCTION: __CPROVER_thread_modular_own_region */

__CPROVER_thread_local unsigned long __CPROVER_thread_id;

// The thread owns the region at p (its owner, 128 + the thread's number,
// is at its first byte): a part of an array that the thread took from a
// counter that hands out such parts once each (with --thread-modular).
void __CPROVER_thread_modular_own_region(void *p)
{
__CPROVER_HIDE:;
// (the program's accesses check the pointers themselves)
#pragma CPROVER check push
#pragma CPROVER check disable "pointer"
#pragma CPROVER check disable "pointer-primitive"
  __CPROVER_field_decl_global("lock-owner", (unsigned char)0);
  __CPROVER_assert(
    __CPROVER_thread_id < 127,
    "at most 127 threads own objects (--thread-modular)");
  __CPROVER_set_field((char *)p, "lock-owner", 128 + __CPROVER_thread_id);
#pragma CPROVER check pop
}

/* FUNCTION: __CPROVER_thread_modular_owns */

__CPROVER_thread_local unsigned long __CPROVER_thread_id;

// Whether the thread owns the field at p, which it has not published yet
// (with --thread-modular-infer): the owner at p, or else of the whole
// object, is the thread. Publication (thread_modular_heap.cpp) gives the
// fields of an object that the thread gives to other threads their own
// owners: 1 + the number of the lock invariant that protects them, 127 if
// the threads only read them, or the thread.
_Bool __CPROVER_thread_modular_owns(void *p)
{
__CPROVER_HIDE:;
// (the program's accesses check the pointers themselves)
#pragma CPROVER check push
#pragma CPROVER check disable "pointer"
#pragma CPROVER check disable "pointer-primitive"
  if(!p)
    return 0;
  __CPROVER_field_decl_global("lock-owner", (unsigned char)0);
  unsigned char owner = __CPROVER_get_field((char *)p, "lock-owner");
  if(owner == 0)
    owner = __CPROVER_get_field(
      (char *)p - __CPROVER_POINTER_OFFSET(p), "lock-owner");
  return owner == 128 + __CPROVER_thread_id;
#pragma CPROVER check pop
}

/* FUNCTION: __CPROVER_thread_modular_check_pointer */

__CPROVER_thread_local unsigned long __CPROVER_thread_id;
__CPROVER_thread_local _Bool __CPROVER_thread_modular_child;
__CPROVER_thread_local unsigned __CPROVER_thread_modular_children;
_Bool __CPROVER_thread_modular_check(
  void *p,
  _Bool write,
  __CPROVER_size_t size);

// Whether an access through the pointer p, to a heap object (or, if
// maybe_global, to an object that the analysis does not know) is allowed
// (with --thread-modular; the caller asserts it): while other threads may
// run, the thread must own the object (it allocated it), or a lock
// invariant protect it (see __CPROVER_thread_modular_check); a variable of
// the thread (not on the heap, if not maybe_global) is its own.
_Bool __CPROVER_thread_modular_check_pointer(
  void *p,
  _Bool write,
  _Bool maybe_global,
  __CPROVER_size_t size)
{
__CPROVER_HIDE:;
// (the program's accesses check the pointers themselves)
#pragma CPROVER check push
#pragma CPROVER check disable "pointer"
#pragma CPROVER check disable "pointer-primitive"
  if(!__CPROVER_thread_modular_child && __CPROVER_thread_modular_children == 0)
    return 1;
  __CPROVER_field_decl_global("lock-owner", (unsigned char)0);
  // (at p, such as a field of an object that a thread published, see
  // __CPROVER_thread_modular_owns; else the whole object's)
  unsigned char owner = __CPROVER_get_field((char *)p, "lock-owner");
  if(owner == 0)
    owner = __CPROVER_get_field(
      (char *)p - __CPROVER_POINTER_OFFSET(p), "lock-owner");
  if(owner >= 128)
    return owner == 128 + __CPROVER_thread_id;
  if(owner != 0)
    return __CPROVER_thread_modular_check(p, write, size);
  return !maybe_global && !__CPROVER_DYNAMIC_OBJECT(p);
#pragma CPROVER check pop
}

/* FUNCTION: __CPROVER_thread_modular_check_field */

__CPROVER_thread_local unsigned long __CPROVER_thread_id;
__CPROVER_thread_local _Bool __CPROVER_thread_modular_child;
__CPROVER_thread_local unsigned __CPROVER_thread_modular_children;
__CPROVER_thread_local _Bool __CPROVER_lock_invariant_evaluating;
__CPROVER_thread_local void *__CPROVER_lock_invariant_object;
__CPROVER_thread_local _Bool __CPROVER_thread_modular_race_mode;
__CPROVER_thread_local _Bool __CPROVER_thread_modular_racy_read;
__CPROVER_thread_local void *__CPROVER_locks_held[8];
__CPROVER_thread_local void *__CPROVER_locks_read_held[8];
#ifndef __CPROVER_TM_EACH
// (unrolled: the loops of the program are bounded by --unwind)
#  define __CPROVER_TM_EACH(F) F(0) F(1) F(2) F(3) F(4) F(5) F(6) F(7)
#endif

// the havoc of the protected fields of the object at anchor, of kind (a
// lock invariant's heap_kind), which thread_modular_heap.cpp generates
void __CPROVER_thread_modular_heap_havoc(void *anchor, int kind);
// whether there are such objects (set by thread_modular_heap.cpp;
// thread-local, so that symex knows its value and leaves out their cases)
__CPROVER_thread_local _Bool __CPROVER_thread_modular_heap_used;
// Whether an access of the field at p of an object whose mutex (at mutex)
// protects the field is allowed (with --thread-modular-infer, see
// thread_modular_heap.cpp; the caller asserts it): as
// __CPROVER_thread_modular_check_pointer, but for the owners that the
// field may have. Until the object is published, the field's owner is the
// object's (the thread that allocated it); then the owner of the object's
// anchor (its mutex's lock invariant). A read without the mutex sees
// arbitrary contents, as others may write the object meanwhile: by havoc,
// which the caller knows (symex then calls it rather than the havoc
// functions of all lock invariants).
_Bool __CPROVER_thread_modular_check_field(
  void *p,
  _Bool write,
  _Bool maybe_global,
  void *mutex,
  void *anchor,
  int kind)
{
__CPROVER_HIDE:;
// (the program's accesses check the pointers themselves)
#pragma CPROVER check push
#pragma CPROVER check disable "pointer"
#pragma CPROVER check disable "pointer-primitive"
  if(!__CPROVER_thread_modular_child && __CPROVER_thread_modular_children == 0)
    return 1;
  __CPROVER_field_decl_global("lock-owner", (unsigned char)0);
  unsigned char owner = __CPROVER_get_field((char *)p, "lock-owner");
  if(owner == 0)
    owner = __CPROVER_get_field(
      (char *)p - __CPROVER_POINTER_OFFSET(p), "lock-owner");
  if(owner >= 128)
    return owner == 128 + __CPROVER_thread_id;
  if(owner == 0)
    return !maybe_global && !__CPROVER_DYNAMIC_OBJECT(p);
  if(owner == 127)
    return !write;
  if(__CPROVER_lock_invariant_evaluating)
    return !write;
  // (no other owner: the field is the object's mutex's)
  if(owner != __CPROVER_get_field((char *)anchor, "lock-owner"))
    return 0;
  _Bool held = 0, read_held = 0;
#define __CPROVER_TM_FIELD_HELD(i)                                             \
  held = held || __CPROVER_locks_held[i] == mutex;                             \
  read_held = read_held || __CPROVER_locks_read_held[i] == mutex;
  __CPROVER_TM_EACH(__CPROVER_TM_FIELD_HELD)
  if(held || (read_held && !write))
    return 1;
  if(write || __CPROVER_thread_modular_race_mode)
    return 0;
  __CPROVER_thread_modular_racy_read = 1;
  __CPROVER_thread_modular_heap_havoc(anchor, kind);
  __CPROVER_thread_modular_racy_read = 0;
  return 1;
#pragma CPROVER check pop
}
