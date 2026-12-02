#include <stddef.h>

struct s
{
  char c;
  int i;
} [[gnu::packed]];

[[gnu::constructor]] static void init(void)
{
}

static void (*hook)(void) __attribute__((section(".init_array"), used)) = init;

int f(int) __attribute__((target_clones("default", "avx2")));

[[deprecated]] int g(void);
int h(void) __attribute__((nothrow, leaf, nonnull, warn_unused_result));

int main()
{
  return 0;
}
