#include <assert.h>

#ifdef __GNUC__
static int add_one(int x)
{
  return x + 1;
}

static int add_two(int x)
{
  return x + 2;
}

static void report(void)
{
}

int use_add_one = 1;

// declared before its resolver, which GCC permits
int add(int) __attribute__((ifunc("resolve_add")));

// the dynamic loader calls the resolver once, after loading the program's
// data and before any constructor runs
static int (*resolve_add(void))(int)
{
  return use_add_one ? add_one : add_two;
}

static void *resolve_notify(void)
{
  return report;
}

void notify(void) __attribute__((__ifunc__("resolve_notify")));

int from_constructor;

__attribute__((constructor)) static void init(void)
{
  from_constructor = add(10);
}
#endif

int main(void)
{
#ifdef __GNUC__
  assert(from_constructor == 11);
  // resolved already: changing what the resolver reads has no effect
  use_add_one = 0;
  assert(add(1) == 2);
  notify();
#endif
  return 0;
}
