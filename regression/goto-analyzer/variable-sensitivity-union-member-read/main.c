typedef unsigned short ush;

// As zlib's ct_data (deflate.h)
typedef struct
{
  union
  {
    ush freq;
    ush code;
  } fc;
} ct_data;

int main(void)
{
  ct_data tree[2];
  tree[1].fc.freq = 1;
  // Reading a union member yields a value of the member's type
  ush f = tree[1].fc.freq;
  __CPROVER_assert(f == 1, "f == 1");

  union
  {
    ush a;
    unsigned char b;
  } u;
  u.a = 2;
  unsigned char c = u.b;
  __CPROVER_assert(c == 2, "c == 2");

  return 0;
}
