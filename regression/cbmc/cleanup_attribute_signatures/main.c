#include <assert.h>
#include <stdbool.h>

// Cleanup functions that GCC accepts, as the call f(&v) is valid for each of
// them (Clang rejects some: those that differ in signedness, the transparent
// union and the unprototyped function).

static int calls;

static void void_pointer(void *p)
{
  ++calls;
}

static void const_volatile(const volatile int *p)
{
  ++calls;
}

static void sign(unsigned *p)
{
  ++calls;
}

static void char_sign(char *p)
{
  ++calls;
}

enum E
{
  A,
  B
};

static void enum_underlying(unsigned *p)
{
  ++calls;
}

static void unprototyped();
static void unprototyped(int *p)
{
  ++calls;
}

static void variadic(int *p, ...)
{
  ++calls;
}

static void boolean(bool b)
{
  assert(b);
  ++calls;
}

typedef union
{
  int *i;
  long *l;
} __attribute__((transparent_union)) U;

static void transparent(U u)
{
  ++calls;
}

static void incomplete_array(int (*p)[])
{
  ++calls;
}

static void const_pointer(int *const *p)
{
  ++calls;
}

struct S
{
  int a;
};

static void structure(struct S *p)
{
  ++calls;
}

static int return_value(int *p)
{
  ++calls;
  return 1;
}

static void cleanups(void)
{
  __attribute__((cleanup(void_pointer))) int a;
  __attribute__((cleanup(const_volatile))) int b;
  __attribute__((cleanup(sign))) int c;
  __attribute__((cleanup(char_sign))) unsigned char d;
  __attribute__((cleanup(enum_underlying))) enum E e;
  __attribute__((cleanup(unprototyped))) int f;
  __attribute__((cleanup(variadic))) int g;
  __attribute__((cleanup(boolean))) long double h;
  __attribute__((cleanup(transparent))) int i;
  __attribute__((cleanup(incomplete_array))) int j[3];
  __attribute__((cleanup(const_pointer))) int *k;
  __attribute__((cleanup(structure))) struct S l;
  __attribute__((cleanup(return_value))) int m;
  void block_scope(int *);
  __attribute__((cleanup(block_scope))) int n;
  __attribute__((cleanup(void_pointer))) const int o = 1;
}

void block_scope(int *p)
{
  ++calls;
}

int main(void)
{
  cleanups();
  assert(calls == 15);
  return 0;
}
