// C11 6.2.5p17-18: enumerated types are integer types and thus arithmetic
// types, so a floating-point value is converted implicitly where an
// enumerated type is expected (C11 6.5.16.1p1). glib's gtestutils.c has
// `result = largs[G_TEST_CASE_LARGS_RESULT];` with `long double largs[]`.

typedef enum
{
  OK,
  FAIL
} result_t;

struct s
{
  result_t r;
};

result_t ret(double d)
{
  return d;
}

void take(result_t r)
{
  (void)r;
}

int main(void)
{
  long double largs[1] = {1};
  result_t r = largs[0];
  r = 1.0f;
  r += 0.5;
  take(0.0);
  struct s x = {1.0};
  result_t arr[2] = {0.0, 1.0};
  _Complex double c = 1.0;
  r = c;
  (void)x;
  (void)arr;
  return ret(r) != FAIL;
}
