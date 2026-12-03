#include <stddef.h>
#include <stdint.h>

#ifndef __GNUC__
_Bool __atomic_always_lock_free(size_t, void *);
#endif

// GCC folds __atomic_always_lock_free to a constant when its first argument
// is constant, so it can be used in constant expressions, as liburcu's and
// BIND 9's static assertions do.
_Static_assert(
  __atomic_always_lock_free(sizeof(uint8_t), NULL) != 0,
  "bytes are lock free");
_Static_assert(__atomic_always_lock_free(2, 0), "2 bytes");
_Static_assert(__atomic_always_lock_free(4, 0), "4 bytes");
_Static_assert(__atomic_always_lock_free(8, 0), "8 bytes");
_Static_assert(!__atomic_always_lock_free(3, 0), "not a power of two");
#ifndef __clang__
// Clang differs: it considers 0 bytes lock free, and 16 bytes on AArch64
_Static_assert(!__atomic_always_lock_free(0, 0), "no object");
_Static_assert(!__atomic_always_lock_free(16, 0), "16 bytes use libatomic");
#endif

// a constant other than 0 gives the alignment by its least significant bit
_Static_assert(__atomic_always_lock_free(4, (void *)4), "aligned");
_Static_assert(__atomic_always_lock_free(4, (void *)12), "aligned");
_Static_assert(!__atomic_always_lock_free(4, (void *)2), "under-aligned");

// otherwise the type that the pointer points to gives the alignment
char c;
int32_t i;
struct packed
{
  char c;
  int32_t i;
} __attribute__((packed)) p;

_Static_assert(__atomic_always_lock_free(1, &c), "a char");
_Static_assert(!__atomic_always_lock_free(4, &c), "char is under-aligned");
_Static_assert(__atomic_always_lock_free(4, &i), "an int32_t");
#ifndef __clang__
// GCC also looks past an explicit conversion to void *, Clang does not
_Static_assert(__atomic_always_lock_free(4, (void *)&i), "an int32_t");
#endif
_Static_assert(!__atomic_always_lock_free(4, &p), "packed");

enum
{
  LOCK_FREE = __atomic_always_lock_free(sizeof(int), 0)
};

int main(void)
{
  switch(LOCK_FREE)
  {
  case __atomic_always_lock_free(sizeof(long long), 0):
    break;
  default:
    return 1;
  }
  return 0;
}
