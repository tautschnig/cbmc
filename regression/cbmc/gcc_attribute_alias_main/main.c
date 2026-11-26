#include <assert.h>

int run(int argc, char *argv[])
{
  // as for main, argv[argc] is a null pointer
  assert(argv[argc] == 0);
  return 0;
}

// systemd's src/core/executor.c declares main as an alias of another function
int main(int argc, char *argv[]) __attribute__((alias("run")));
