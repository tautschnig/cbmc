// Clang's overloadable functions in C (Clang mode: --os freebsd). With
// __CPROVER_assert defined to print failures, the assertions also hold when
// compiled with clang 21.1.8.

typedef unsigned int mode_t;

// The pattern of glibc 2.43's fortified open for Clang (bits/fcntl2.h): an
// unmarked variadic function and overloadable functions with
// pass_object_size parameters, which forward to it.
int open(const char *path, int flags, ...)
{
  return 1;
}

extern __inline __attribute__((__always_inline__, __gnu_inline__))
__attribute__((__overloadable__)) int
open(const char *const __attribute__((__pass_object_size__(2 > 1))) path,
     int flags)
{
  return 2;
}

extern __inline __attribute__((__always_inline__, __gnu_inline__))
__attribute__((__overloadable__)) int
open(const char *const __attribute__((__pass_object_size__(2 > 1))) path,
     int flags,
     mode_t mode)
{
  return 3;
}

// glibc's open64 adds an unavailable variadic overload, which is chosen for
// more arguments than open64 takes
static __attribute__((__unused__)) __attribute__((__overloadable__)) int
open64(const char *path, int flags, mode_t mode, ...)
  __attribute__((unavailable("open64 takes 2 or 3 arguments")));

extern __inline __attribute__((__always_inline__, __gnu_inline__))
__attribute__((__overloadable__)) int
open64(const char *const __attribute__((__pass_object_size__(1))) path,
       int flags) __attribute__((enable_if(1, "")))
{
  return 642;
}

extern __inline __attribute__((__always_inline__, __gnu_inline__))
__attribute__((__overloadable__)) int
open64(const char *const __attribute__((__pass_object_size__(1))) path,
       int flags,
       mode_t mode)
{
  return 643;
}

// overloads with different numbers and types of parameters
__attribute__((overloadable)) int f(int a)
{
  return a;
}
__attribute__((overloadable)) int f(int a, int b)
{
  return a + b;
}
__attribute__((overloadable)) int m(int a)
{
  return 1;
}
__attribute__((overloadable)) int m(long a)
{
  return 2;
}
static __attribute__((overloadable)) int m(const char *s)
{
  return 3;
}

// names as given by clang 21.1.8 (see names.desc)
struct S
{
  int a;
};
typedef struct
{
  int x;
} T;
__attribute__((overloadable)) int
n(struct S *a, struct S *b, const struct S *c, const struct S *d)
{
  return 1;
}
__attribute__((overloadable)) int n(T t, double d, _Bool b)
{
  return 2;
}
__attribute__((overloadable)) int n(int (*fp)(int, ...), void (*g)(void))
{
  return 3;
}
__attribute__((overloadable)) int n(int a) __attribute__((enable_if(1, "")))
{
  return 4;
}

int main(void)
{
  char path[8] = "file";
  __CPROVER_assert(open(path, 0) == 2, "open with two arguments");
  __CPROVER_assert(open(path, 0, 0644) == 3, "open with three arguments");
  __CPROVER_assert(open(path, 0, 0644, 0) == 1, "only open(...) is viable");
  __CPROVER_assert(open64(path, 0) == 642, "open64 with two arguments");
  __CPROVER_assert(open64(path, 0, 0644) == 643, "open64 with three");

  // the address of the only function without pass_object_size parameters
  int (*open_pointer)(const char *, int, ...) = &open;
  __CPROVER_assert(open_pointer(path, 0) == 1, "address of open");

  __CPROVER_assert(f(1) == 1 && f(1, 2) == 3, "f");
  __CPROVER_assert(m(1) == 1, "m(int)");
  __CPROVER_assert(m(1L) == 2, "m(long)");
  __CPROVER_assert(m(path) == 3, "m(const char *)");

  struct S s;
  T t;
  __CPROVER_assert(n(&s, &s, &s, &s) == 1, "n(struct S *, ...)");
  __CPROVER_assert(n(t, 1.0, 1) == 2, "n(T, double, _Bool)");
  __CPROVER_assert(n(0, 0) == 3, "n(int (*)(int, ...), void (*)(void))");
  __CPROVER_assert(n(1) == 4, "n(int)");
  return 0;
}
