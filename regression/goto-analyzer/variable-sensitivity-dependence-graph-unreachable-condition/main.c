int main(void)
{
  unsigned long len;
  int r = 0;
  if(len >= 16)
  {
    // unreachable
    if(len < 16)
    {
      if(len < 5)
        r = 1;
    }
  }
  return r;
}
