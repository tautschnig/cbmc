from itertools import accumulate, cycle
a = accumulate([1, 2, 3])
assert next(a) == 1
y = cycle([7, 8])
assert next(y) == 7
