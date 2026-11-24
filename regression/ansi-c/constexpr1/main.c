typedef __typeof__(nullptr) nullptr_t;

// C23 6.7.2: constexpr objects, whose values are constant expressions
// (C23 6.6p7)
constexpr int N = 4;
constexpr long L = N * 2L;
constexpr unsigned char UC = 255;
constexpr double D = 0.5;
constexpr float F = 3;
constexpr bool B = true;
constexpr int I = (int)2.5; // an explicit conversion may change the value
constexpr unsigned U = -1U;
constexpr int *NP = nullptr;
constexpr char *CP = 0;
constexpr nullptr_t null_pointer = nullptr;

struct S
{
  int a, b;
  int *p;
};
constexpr struct S s = {1, 2, nullptr};
constexpr struct S s2 = s;
constexpr int K = s.b;
constexpr int arr[3] = {10, 20, 30};
constexpr char str[] = "abc";

// array sizes
int glob_arr[N];
_Static_assert(sizeof(glob_arr) == 4 * sizeof(int), "array size");

// enumeration constants and bit-field widths
enum E
{
  e1 = N,
  e2 = s.a
};
_Static_assert(e1 == 4 && e2 == 1, "enumeration constants");
struct T
{
  unsigned bits : N;
};

// static initializers
static int *ptr = &glob_arr[N - 1];
static int elem = arr[2] + N;
static const int *cptr = &N;

// _Static_assert, also without a message
_Static_assert(N == 4, "N");
_Static_assert(L == 8);
_Static_assert(K == 2 && s2.b == 2);
_Static_assert((int)D == 0);
_Static_assert(UC == 255 && U == 4294967295u && I == 2 && B);
_Static_assert(sizeof(str) == 4, "array of unknown size");

// the type is const-qualified (C23 6.7.2p16)
_Static_assert(_Generic(&N, const int *: 1, default: 0), "const int");
_Static_assert(_Generic(&arr[0], const int *: 1, default: 0), "const int");

int f(int x)
{
  constexpr int M = N + 1;
  static int local_static = M;
  int not_vla[M];
  static constexpr int SC = M * 2;
  constexpr register int R = SC;
  _Static_assert(sizeof(not_vla) == 5 * sizeof(int), "local constexpr");
  switch(x)
  {
  case M:
    return local_static;
  case SC:
    return R;
  }
  return 0;
}

// as used by Autoconf 2.73's C23 test program
int main(int, char **)
{
  int ok = 0;
  ok |= !null_pointer;
  ok |= f(5) != 5;
  return ok;
}
