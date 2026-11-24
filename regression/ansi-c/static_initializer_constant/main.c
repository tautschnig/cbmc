// Initializers of objects with static storage duration that GCC accepts as
// constant: arithmetic constant expressions, address constants (C11 6.6p7,
// p9) and the extensions that C11 6.6p10 permits and GCC implements.
#include <stddef.h>
#include <stdint.h>

struct S
{
  int a;
  int b;
  char c[4];
  int *p;
};
struct S s;
int x, arr[10];
static const int ci = 3;
static const int carr[3] = {1, 2, 3};
static const char *const cstr = "abc";
extern int ext;
void f(void);

int i1 = 1 + 2 * 3;
int *p2 = &x;
int *p3 = arr + 3;
int *p4 = &arr[3] - 1;
// an address in an integer that is as wide as a pointer
intptr_t i5 = (intptr_t)&x;
intptr_t i6 = (intptr_t)&x + 4;
// differences of addresses within one object
ptrdiff_t d7 = &arr[5] - &arr[1];
intptr_t d8 = (intptr_t)&arr[2] - (intptr_t)arr;
size_t o9 = (char *)&((struct S *)0)->c - (char *)0;
size_t o10 = offsetof(struct S, c[2]);
// values of const objects with constant initializers
int c11 = ci + 1;
int c12 = carr[1];
const char *c13 = cstr + 1;
const char *c14 = &cstr[1];
void (*f15)(void) = f;
const char *s16 = "abc" + 1;
char s17 = "abc"[1];
// a compound literal at file scope has static storage duration
int *l18 = (int[]){1, 2, 3};
int *e19 = &ext;
_Bool b20 = &x;
struct S s21 = {.p = &s.a, .c = "ab"};
int c22 = 1 ? 2 : x;
int *a23[] = {&x, &arr[1], 0};

#ifdef __GNUC__
// built-in functions with constant arguments
double n24 = __builtin_nan("");
float n25 = __builtin_inff();
int o26 = __builtin_add_overflow_p(1, 2, (int)0);

int g(void)
{
  static void *labels[] = {&&l0, &&l1};
  static int label_difference = &&l1 - &&l0;
  static const int *pc = &ci;
  static int v = *&ci;
  static double n = __builtin_nanf("");
  static struct S st = {.a = 1, .p = &x};
l0:
l1:
  return labels[0] != 0 && label_difference != 0 && pc && v && n != n && st.a;
}
#endif

int main(void)
{
  return 0;
}
