// GCC and Clang accept alignof and __alignof__ applied to an expression.
struct S
{
  char c;
  int i;
};

S s;
int x;
int a[2];
char buffer[3];

static_assert(__alignof__(x) == __alignof__(int), "object");
static_assert(alignof(x) == alignof(int), "object");
static_assert(__alignof__(s) == __alignof__(S), "struct object");
static_assert(__alignof__(s.c) == 1, "member");
static_assert(__alignof__(a[1]) == __alignof__(int), "array element");
static_assert(__alignof__(buffer) == 1, "array");
static_assert(__alignof__(x + 1) == __alignof__(int), "expression");
static_assert(__alignof__(S) == __alignof__(int), "type");

int main()
{
  return 0;
}
