union u
{
  int n;
  unsigned char s[8];
};

union fam
{
  int n;
  unsigned char s[];
};

int main(int argc, char *argv[])
{
  (void)argv;
  union u l;
  l.n = argc;
  int i = argc;
  if(i < 0 || i >= 8)
    return 0;
  int r = l.s[i];
  if(l.n < 100)
    r += l.n + 1;
  if(l.n != 0)
    r += 100 / l.n;
  union fam f;
  f.n = 0;
  r += f.s[i % 4];
  return r;
}
