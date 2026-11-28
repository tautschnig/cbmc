import math
x = (1, "a")
y = (1, "b")
assert x < y and x <= y and y > x and y >= x and not (y < x)
assert (1, 2) < (1, 2, 0) and not ((1, 2, 0) <= (1, 2))
k = nondet_int()
__CPROVER_assume(k == 2**53 + 1)
assert k > 2.0**53 and k != 2.0**53 and not (k <= 2.0**53)
assert (k, 0) > (2.0**53, 5)
n = float("nan")
assert not (n < 1) and not (1 < n) and not (n == n)
m = [3.5, 1]
m.append(2)
assert sorted(m) == [1, 2, 3.5]
