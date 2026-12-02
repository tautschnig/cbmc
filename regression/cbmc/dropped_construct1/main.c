int x;

__asm__(".globl set_x_asm");

void done(int *p)
{
  x = *p;
}

int main()
{
  {
    int v __attribute__((cleanup(done))) = 1;
  }
#pragma omp parallel
  x = x + 1;
  return 0;
}
