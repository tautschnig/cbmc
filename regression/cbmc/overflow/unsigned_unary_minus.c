#include <assert.h>
#include <limits.h>

unsigned nondet_unsigned(void);
unsigned long long nondet_unsigned_long_long(void);

int main(void)
{
  volatile unsigned zero = 0;
  volatile unsigned one = 1;
  unsigned neg_zero = -zero;
  unsigned neg_one = -one;

  assert(neg_zero == 0);
  assert(neg_one == UINT_MAX);

  // -x must be reported exactly when 0u - x is
  unsigned sub_zero = 0u - zero;
  unsigned sub_one = 0u - one;

  // symbolic operands: the overflow condition reaches the solver
  unsigned u = nondet_unsigned();
  unsigned r;
  if(u == 0)
    r = -u; // no overflow
  else
    r = -u; // overflow for every non-zero operand
  assert(r == 0u - u);

  unsigned long long w = nondet_unsigned_long_long();
  unsigned long long neg_w = -w; // overflow unless w == 0

  // constant operand, simplified to "false" at instrumentation time
  unsigned all_ones = -1u;

  // operands narrower than int are promoted to (signed) int
  volatile unsigned char narrow = 1;
  int promoted = -narrow;

#pragma CPROVER check push
#pragma CPROVER check disable "unsigned-overflow"
  unsigned unchecked = -one;
#pragma CPROVER check pop
}
