from itertools import count
import itertools
c = count()
assert next(c) == 0
assert next(c) == 1
d = itertools.count(5, 2)
assert next(d) == 5 and next(d) == 7
n = 0
for x in count():
    if x == 3:
        break
    n += 1
assert n == 3
