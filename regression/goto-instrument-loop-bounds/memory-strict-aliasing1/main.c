// A write of a long does not modify an int under the strict-aliasing rule
// (C11 6.5p7), but it may if the rule is not assumed.
void zero_long(int *count, long *dst)
{
  for(int i = 0; i < *count; i++)
    dst[i] = 0;
}

void zero(int *count, int *dst)
{
  for(int i = 0; i < *count; i++)
    dst[i] = 0;
}

int main()
{
  return 0;
}
