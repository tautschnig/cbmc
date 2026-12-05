// Clang's <stdatomic.h> implements C11's atomic operations with Clang's
// __c11_atomic_* built-ins.
#include <stdatomic.h>
#include <stdbool.h>

typedef struct
{
  unsigned long low, high;
} pair;

// the pattern of WebKit's libpas (pas_utils.h)
static inline pair load_pair_relaxed(void *raw_ptr)
{
  return __c11_atomic_load((_Atomic pair *)raw_ptr, __ATOMIC_RELAXED);
}

int main(void)
{
  atomic_int counter;
  atomic_init(&counter, 1);
  int old = atomic_fetch_add_explicit(&counter, 2, memory_order_relaxed);
  atomic_thread_fence(memory_order_seq_cst);
  atomic_signal_fence(memory_order_seq_cst);
  bool lock_free = atomic_is_lock_free(&counter);
  bool exchanged = atomic_compare_exchange_strong(&counter, &old, 5);

  atomic_flag flag = ATOMIC_FLAG_INIT;
  bool was_set = atomic_flag_test_and_set(&flag);
  atomic_flag_clear(&flag);

  pair p = {1, 2};
  pair q = load_pair_relaxed(&p);

#ifdef NOT_ATOMIC
  // Clang: "address argument to atomic operation must be a pointer to
  // _Atomic type ('int *' invalid)"
  __c11_atomic_load(&old, __ATOMIC_RELAXED);
#endif
#ifdef CONST_ATOMIC
  // Clang: "address argument to atomic operation must be a pointer to
  // non-const _Atomic type ('const _Atomic(int) *' invalid)"
  const atomic_int *const_counter = &counter;
  __c11_atomic_store(const_counter, 1, __ATOMIC_RELAXED);
#endif
#ifdef BITWISE_FLOAT
  // Clang: "address argument to atomic operation must be a pointer to atomic
  // integer ('_Atomic(float) *' invalid)"
  _Atomic float f = 1.0f;
  __c11_atomic_fetch_and(&f, 1, __ATOMIC_RELAXED);
#endif

  return lock_free && exchanged && !was_set && q.low == 1 ? 0 : 1;
}
