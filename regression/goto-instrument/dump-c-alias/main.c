#include <assert.h>

// defined in other.c
int alias_function(int);
extern int alias_object;

int run(int argc, char *argv[])
{
  assert(argv[argc] == 0);
  assert(alias_function(1) == 2);
  assert(alias_object == 42);
  return 0;
}

#ifdef __GNUC__
int main(int argc, char *argv[]) __attribute__((alias("run")));
#else
int main(int argc, char *argv[])
{
  return run(argc, argv);
}
#endif
