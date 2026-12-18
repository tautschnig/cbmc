import math

assert not (float(100000000000000000001) == 1e20)
assert float(9223372036854775809) == 9.223372036854776e18
k = 0
try:
    r = 0.0 ** -1
except ZeroDivisionError:
    k = 1
assert k == 1
k = 0
try:
    r = 10.0 ** 400
except OverflowError:
    k = 1
assert k == 1
