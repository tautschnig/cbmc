typedef enum
{
  OK,
  FAIL
} result_t;

typedef enum
{
  NEG = -1,
  ZERO
} signed_t;

double nondet_double(void);

int main(void)
{
  double d = nondet_double();
  // C11 6.3.1.4p1: undefined unless -1 < d < 2^32 (underlying unsigned int)
  result_t r = d;
  // undefined unless -2^31 - 1 < d < 2^31 (underlying int)
  signed_t s = (signed_t)d;
  (void)r;
  (void)s;
  return 0;
}
