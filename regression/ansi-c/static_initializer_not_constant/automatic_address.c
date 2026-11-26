int main(void)
{
  int local = 1;
  static int *p = &local;
  return *p;
}
