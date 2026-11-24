#include <assert.h>

int util(int x);
int choose(void);

int main(int argc, char *argv[])
{
  (void)argc;
  (void)argv;
  assert(util(1) == 2);
  // the definition of choose() in the first library that defines it
  assert(choose() == CHOICE);
  return choose();
}
