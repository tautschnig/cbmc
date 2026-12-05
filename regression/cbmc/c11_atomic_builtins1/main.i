// Clang's __c11_atomic_* built-ins (Clang mode: --os freebsd); the memory
// orders are __ATOMIC_RELAXED (0) and __ATOMIC_SEQ_CST (5). _Generic checks
// the types of the results. With __CPROVER_assert defined to print failures,
// and without the bodies of GCC's built-ins below and the assertion that uses
// is_lock_free_size, the assertions also hold when compiled with clang 21.1.8
// (arm64).

typedef struct
{
  unsigned long low, high;
} pair;

int array[4];

// Bodies for GCC's built-ins that the __c11_atomic_* built-ins use, so that
// CBMC's library, which would need to be preprocessed with clang in Clang
// mode, is not used. The fences have no effect in a single thread.
void __atomic_thread_fence(int order)
{
}
void __atomic_signal_fence(int order)
{
}
unsigned long is_lock_free_size;
_Bool __atomic_is_lock_free(unsigned long size, void *ptr)
{
  is_lock_free_size = size;
  return 1;
}

_Static_assert(__c11_atomic_is_lock_free(1), "1 byte");
_Static_assert(__c11_atomic_is_lock_free(8), "8 bytes");
_Static_assert(__c11_atomic_is_lock_free(16), "16 bytes on arm64");

int main(void)
{
  _Atomic int i;
  __c11_atomic_init(&i, 5);
  _Static_assert(
    _Generic(__c11_atomic_load(&i, 0), int: 1, default: 0), "type");
  __CPROVER_assert(__c11_atomic_load(&i, 5) == 5, "init, load");
  __c11_atomic_store(&i, 6, 5);
  const _Atomic int *ci = &i;
  __CPROVER_assert(__c11_atomic_load(ci, 0) == 6, "store, const load");
  __CPROVER_assert(__c11_atomic_exchange(&i, 7, 5) == 6, "exchange");
  __CPROVER_assert(i == 7, "exchanged");

  int expected = 1;
  _Static_assert(
    _Generic(
      __c11_atomic_compare_exchange_strong(&i, &expected, 9, 5, 5),
      _Bool: 1,
      default: 0),
    "type");
  __CPROVER_assert(
    !__c11_atomic_compare_exchange_strong(&i, &expected, 9, 5, 5),
    "compare_exchange fails");
  __CPROVER_assert(expected == 7 && i == 7, "expected updated");
  __CPROVER_assert(
    __c11_atomic_compare_exchange_weak(&i, &expected, 9, 5, 0),
    "compare_exchange succeeds");
  __CPROVER_assert(i == 9, "desired stored");

  _Static_assert(
    _Generic(__c11_atomic_fetch_add(&i, 1, 0), int: 1, default: 0), "type");
  __CPROVER_assert(__c11_atomic_fetch_add(&i, 1, 0) == 9, "fetch_add");
  __CPROVER_assert(__c11_atomic_fetch_sub(&i, 3, 0) == 10, "fetch_sub");
  __CPROVER_assert(__c11_atomic_fetch_and(&i, 6, 0) == 7, "fetch_and");
  __CPROVER_assert(__c11_atomic_fetch_or(&i, 8, 0) == 6, "fetch_or");
  __CPROVER_assert(__c11_atomic_fetch_xor(&i, 3, 0) == 14, "fetch_xor");
  __CPROVER_assert(__c11_atomic_fetch_nand(&i, 6, 0) == 13, "fetch_nand");
  __CPROVER_assert(i == -5, "~(13 & 6)");
  __CPROVER_assert(__c11_atomic_fetch_max(&i, 20, 0) == -5, "fetch_max");
  __CPROVER_assert(__c11_atomic_fetch_min(&i, -3, 0) == 20, "fetch_min");
  __CPROVER_assert(i == -3, "min");

  _Atomic unsigned u = 1;
  __c11_atomic_fetch_min(&u, -1, 0);
  __CPROVER_assert(u == 1, "unsigned comparison");
  _Atomic unsigned char uc = 255;
  __c11_atomic_fetch_add(&uc, 1, 0);
  __CPROVER_assert(uc == 0, "unsigned char wraps");

  // pointer arithmetic is in units of the pointed-to type
  _Atomic(int *) p;
  __c11_atomic_init(&p, array);
  _Static_assert(
    _Generic(__c11_atomic_fetch_add(&p, 1, 0), int *: 1, default: 0), "type");
  __CPROVER_assert(__c11_atomic_fetch_add(&p, 2, 0) == array, "fetch_add");
  __CPROVER_assert(p == &array[2], "scaled");
  __c11_atomic_fetch_sub(&p, 1, 0);
  __CPROVER_assert(p == &array[1], "scaled sub");

  _Atomic float f = 1.5f;
  _Static_assert(
    _Generic(__c11_atomic_fetch_add(&f, 2.0f, 0), float: 1, default: 0),
    "type");
  __CPROVER_assert(__c11_atomic_fetch_add(&f, 2.0f, 0) == 1.5f, "float add");
  __CPROVER_assert(f == 3.5f, "float sum");
  f = 0.0f / 0.0f;
  __c11_atomic_fetch_max(&f, 1.0f, 0);
  __CPROVER_assert(f == 1.0f, "fetch_max(NaN, 1) is 1");
  __c11_atomic_fetch_min(&f, 0.0f / 0.0f, 0);
  __CPROVER_assert(f == 1.0f, "fetch_min(1, NaN) is 1");

  // the pattern of WebKit's libpas (pas_utils.h)
  pair storage = {1, 2};
  _Static_assert(
    _Generic(
      __c11_atomic_load((_Atomic pair *)&storage, 0), pair: 1, default: 0),
    "type");
  pair loaded = __c11_atomic_load((_Atomic pair *)&storage, 0);
  __CPROVER_assert(loaded.low == 1 && loaded.high == 2, "struct load");
  pair desired = {3, 4};
  __CPROVER_assert(
    __c11_atomic_compare_exchange_weak(
      (_Atomic pair *)&storage, &loaded, desired, 5, 0),
    "struct compare_exchange");
  __CPROVER_assert(storage.low == 3 && storage.high == 4, "struct stored");

  __c11_atomic_thread_fence(5);
  __c11_atomic_signal_fence(5);
  _Static_assert(
    _Generic(__c11_atomic_is_lock_free(3), _Bool: 1, default: 0), "type");
  // not a constant: a call of __atomic_is_lock_free(3, NULL)
  __c11_atomic_is_lock_free(3);
  __CPROVER_assert(is_lock_free_size == 3, "3 bytes: library call");

  return 0;
}
