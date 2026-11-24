#include <assert.h>

#ifdef __GNUC__
// The check_ifunc_available probe of binutils' ld/testsuite/lib/ld-lib.exp:
// the resolver foo is defined with the assembler name of the indirect function
// library_func2, which top-level assembler code makes a GNU indirect function.
extern int library_func2(void);

static int library_func1(void)
{
  return 2;
}

void *foo(void) __asm__("library_func2");
void *foo(void)
{
  return library_func1;
}
__asm__(".type library_func2, %gnu_indirect_function");

// ld/testsuite/ld-ifunc/ifunc-common-1b.c: declarations before the .type
// directive, the resolver defined afterwards
static int called;

static void alt(void)
{
  called = 1;
}

void bar(void);
void *bar_ifunc(void) __asm__("bar");
__asm__(".type bar, @gnu_indirect_function");

void *bar_ifunc(void)
{
  return alt;
}
#endif

int main(void)
{
#ifdef __GNUC__
  assert(library_func2() == 2);
  bar();
  assert(called);
#endif
  return 0;
}
