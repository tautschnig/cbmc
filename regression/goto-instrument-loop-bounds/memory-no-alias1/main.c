// The write through dst may modify *count unless distinct parameters are
// assumed not to alias.
void zero(int *count, int *dst)
{
  for(int i = 0; i < *count; i++)
    dst[i] = 0;
}

int main()
{
  return 0;
}
