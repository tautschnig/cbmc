// F6 does not report an inner loop over a table of fixed size, also when
// its bound is a constant expression (breadth triage B,
// "const-bound-expr").
#define CHAR_BIT 8
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))

static const char *const names[] = {"char", "short", "int", "long"};

int strcmp(const char *, const char *);

// Negative: `sizeof` quotient (libbpf's determine_ptr_size).
int known_names(const char **words, int n)
{
  int c = 0;
  for(int i = 0; i < n; i++)
    for(unsigned j = 0; j < ARRAY_SIZE(names); j++)
      if(strcmp(names[j], words[i]) == 0)
      {
        c++;
        break;
      }
  return c;
}

// Negative: a product with `sizeof` (iptables' xtables_options_fcheck).
int bits(const unsigned *ids, int n, const unsigned *masks)
{
  int c = 0;
  for(int i = 0; i < n; i++)
    for(unsigned j = 0; j < CHAR_BIT * sizeof(unsigned); j++)
      if(masks[j] == ids[i])
      {
        c++;
        break;
      }
  return c;
}

// Negative: arithmetic and a shift of constants (slang2, cdrkit).
int cells(const int *chars, int n, const int *combining)
{
  int c = 0;
  for(int i = 0; i < n; i++)
  {
    for(int j = 0; j < 5 - 1; j++)
      if(combining[j] == chars[i])
      {
        c++;
        break;
      }
    for(int j = 0; j < (1 << 15); j++)
      if(combining[j] == chars[i])
      {
        c++;
        break;
      }
  }
  return c;
}

// Positive: a bound that is not constant.
int known(const int *keys, int n, const int *items, int m)
{
  int c = 0;
  for(int i = 0; i < n; i++)
    for(int j = 0; j < m; j++)
      if(items[j] == keys[i])
      {
        c++;
        break;
      }
  return c;
}

int main(void)
{
  return 0;
}
