typedef int T;

int x;

void parameter(T *const T)
{
  T = &x;
}

int main(void)
{
  parameter(&x);
  return 0;
}
