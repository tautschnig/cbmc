#include <assert.h>
#include <stdbool.h>

// Scope-based locking in the style of the Linux kernel's
// include/linux/cleanup.h (v7.4): guard(), scoped_guard(), CLASS() and
// DEFINE_LOCK_GUARD_1()

#define __cleanup(func) __attribute__((__cleanup__(func)))
#define ___PASTE(a, b) a##b
#define __PASTE(a, b) ___PASTE(a, b)
#define __UNIQUE_ID(prefix) __PASTE(__PASTE(__UNIQUE_ID_, prefix), __COUNTER__)

#define DEFINE_CLASS(_name, _type, _exit, _init, _init_args...)                \
  typedef _type class_##_name##_t;                                             \
  static inline void class_##_name##_destructor(_type *p)                      \
  {                                                                            \
    _type _T = *p;                                                             \
    _exit;                                                                     \
  }                                                                            \
  static inline _type class_##_name##_constructor(_init_args)                  \
  {                                                                            \
    _type t = _init;                                                           \
    return t;                                                                  \
  }

#define CLASS(_name, var)                                                      \
  class_##_name##_t var __cleanup(class_##_name##_destructor) =                \
    class_##_name##_constructor

#define DEFINE_GUARD(_name, _type, _lock, _unlock)                             \
  DEFINE_CLASS(                                                                \
    _name,                                                                     \
    _type,                                                                     \
    if(_T) { _unlock; },                                                       \
    ({                                                                         \
      _lock;                                                                   \
      _T;                                                                      \
    }),                                                                        \
    _type _T);                                                                 \
  static const bool class_##_name##_is_conditional = false;                    \
  static inline void *class_##_name##_lock_ptr(class_##_name##_t *_T)          \
  {                                                                            \
    return (void *)(unsigned long)*_T;                                         \
  }

#define guard(_name) CLASS(_name, __UNIQUE_ID(guard))

#define __guard_ptr(_name) class_##_name##_lock_ptr
#define __is_cond_ptr(_name) class_##_name##_is_conditional

#define __scoped_guard(_name, _label, args...)                                 \
  for(CLASS(_name, scope)(args);                                               \
      __guard_ptr(_name)(&scope) || !__is_cond_ptr(_name);                     \
      ({ goto _label; }))                                                      \
    if(0)                                                                      \
    {                                                                          \
    _label:                                                                    \
      break;                                                                   \
    }                                                                          \
    else

#define scoped_guard(_name, args...)                                           \
  __scoped_guard(_name, __UNIQUE_ID(label), args)

#define DEFINE_LOCK_GUARD_1(_name, _type, _lock, _unlock, ...)                 \
  typedef struct                                                               \
  {                                                                            \
    _type *lock;                                                               \
    __VA_ARGS__;                                                               \
  } class_##_name##_t;                                                         \
  static inline void class_##_name##_destructor(class_##_name##_t *_T)         \
  {                                                                            \
    if(_T->lock)                                                               \
    {                                                                          \
      _unlock;                                                                 \
    }                                                                          \
  }                                                                            \
  static inline class_##_name##_t class_##_name##_constructor(_type *l)        \
  {                                                                            \
    class_##_name##_t _t = {.lock = l}, *_T = &_t;                             \
    _lock;                                                                     \
    return _t;                                                                 \
  }                                                                            \
  static const bool class_##_name##_is_conditional = false;                    \
  static inline void *class_##_name##_lock_ptr(class_##_name##_t *_T)          \
  {                                                                            \
    return (void *)_T->lock;                                                   \
  }

// a lock and the number of locks held
struct mutex
{
  bool locked;
};

static int held;

static void mutex_lock(struct mutex *m)
{
  assert(!m->locked);
  m->locked = true;
  ++held;
}

static void mutex_unlock(struct mutex *m)
{
  assert(m->locked);
  m->locked = false;
  --held;
}

DEFINE_GUARD(mutex, struct mutex *, mutex_lock(_T), mutex_unlock(_T))

static unsigned long saved_flags;
DEFINE_LOCK_GUARD_1(
  mutex_irqsave,
  struct mutex,
  (mutex_lock(_T->lock), _T->flags = 42),
  (saved_flags = _T->flags, mutex_unlock(_T->lock)),
  unsigned long flags)

static struct mutex m1, m2;
static int data;

static int with_guard(int x)
{
  guard(mutex)(&m1);
  assert(m1.locked && held == 1);
  if(x < 0)
    return -1;

  for(int i = 0; i < 3; i++)
  {
    guard(mutex)(&m2);
    assert(held == 2);
    if(i == x)
      break;
    if(i == 1)
      continue;
    data++;
  }
  assert(!m2.locked && held == 1);

  switch(x)
  {
  case 2:
  {
    guard(mutex)(&m2);
    break;
  }
  default:
    return x;
  }

  assert(held == 1);
  return 0;
}

static int with_scoped_guard(int x)
{
  scoped_guard(mutex, &m1)
  {
    assert(m1.locked && held == 1);
    if(x == 1)
      return 1;
    if(x == 2)
      goto out;
    scoped_guard(mutex_irqsave, &m2)
    {
      assert(held == 2);
      if(x == 3)
        return 3;
      data++;
    }
    assert(held == 1 && saved_flags == 42);
  }
  assert(held == 0);
out:
  assert(held == 0);
  return 0;
}

int main(void)
{
  int x;
  __CPROVER_assume(x >= -1 && x <= 4);

  with_guard(x);
  // the lock must have been released on every path out of with_guard
  assert(held == 0 && !m1.locked && !m2.locked);

  with_scoped_guard(x);
  assert(held == 0 && !m1.locked && !m2.locked);

  // locking again must not fail
  with_guard(x);
  assert(held == 0);

  return 0;
}
