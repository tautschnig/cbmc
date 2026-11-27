__assert_k = nondet_int()
import math
# Library "Built-in Functions", round(): ties go to the even neighbour, on the
# exact binary value of a float; the result is an int without ndigits and has
# the type of the number with it.
assert __assert_k != 0 or not (round(2.5) == 2 and round(-2.5) == -2 and round(3.5) == 4)
assert __assert_k != 1 or not (round(0.5) == 0 and round(-0.5) == 0)
assert __assert_k != 2 or not (isinstance(round(2.5), int))
assert __assert_k != 3 or not (round(0.125, 2) == 0.12 and round(0.375, 2) == 0.38)
assert __assert_k != 4 or not (round(2.675, 2) == 2.67)
assert __assert_k != 5 or not (round(2.5, 0) == 2.0 and isinstance(round(2.5, 0), float))
assert __assert_k != 6 or not (math.copysign(1.0, round(-0.4, 0)) == -1.0)
assert __assert_k != 7 or not (round(123.456, -1) == 120.0)
assert __assert_k != 8 or not (round(1250, -2) == 1200 and round(1350, -2) == 1400)
assert __assert_k != 9 or not (round(-1250, -2) == -1200 and round(25, -1) == 20)
assert __assert_k != 10 or not (isinstance(round(1250, -2), int))
assert __assert_k != 11 or not (round(True) == 1 and round(2.5, None) == 2)
assert __assert_k != 12 or not (round(5e-324, 323) == 0.0 and round(5e-324, 324) == 5e-324)
assert __assert_k != 13 or not (round(1.5, -400) == 0.0)
x = nondet_float()
__CPROVER_assume(x == 2.5 or x == -3.5 or x == 7.25)
r = round(x)
assert __assert_k != 14 or not (isinstance(r, int))
assert __assert_k != 15 or not ((r == 2) == (x == 2.5))
assert __assert_k != 16 or not (r == 2 or r == -4 or r == 7)
k = nondet_int()
assert __assert_k != 17 or not (round(k) == k and round(k, 3) == k)
z = nondet_float()
caught = False
try:
    round(z)
except (ValueError, OverflowError):
    caught = True
assert __assert_k != 18 or not (caught == (math.isnan(z) or math.isinf(z)))
