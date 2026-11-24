// A single pair of underscores is only stripped when it surrounds the name:
// GCC rejects __QI as an unknown mode.
typedef int qi_t __attribute__((mode(__QI)));

int main(void)
{
  return 0;
}
