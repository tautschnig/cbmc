int main(void)
{
  unsigned int x = 0;
  __CPROVER_bool b = 0;

  while(x < 0x0fffffff)
  {
    b = 1;
    x += 2;
  }

  assert(b);
}
