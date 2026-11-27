int main(void)
{
  char a[1000];
  unsigned i = 0;
  unsigned c = 0;
  while(i < 1000 && a[i] != 0 && c <= 1500)
  {
    ++i;
    c += 2;
  }
  __CPROVER_assert(c <= 1502 && i <= 751, "bounded");
  return 0;
}
