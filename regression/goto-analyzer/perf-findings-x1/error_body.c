#include <stdlib.h>

// a failure report that ends the process, with a body
static void assert_failed(const char *expression)
{
  system("echo assertion failed");
  (void)expression;
  abort();
}

int walk(const int *items, int n)
{
  int sum = 0;
  for(int i = 0; i < n; i++)
  {
    if(items[i] < 0)
      assert_failed("items[i] >= 0");
    sum += items[i];
  }
  return sum;
}
