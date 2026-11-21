int main(void)
{
  unsigned int x = 0;
  char *p = 0;

  while(x < 0x0fffffff)
  {
    // p is updated recursively, but pointers have no polynomial closed form
    p = p ? p : 0;
    x += 2;
  }

  assert(!(x % 2));
}
