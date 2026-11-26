int counter = 41;
int initialized;

__attribute__((constructor)) static void initialize(void)
{
  initialized = 1;
}

int next(void)
{
  return counter + 2;
}
