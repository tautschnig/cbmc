xs = [1, 2, 3, 4, 5]
del xs[1:3]
assert not (xs == [1, 4, 5])
del xs[-1]
assert xs == [1, 4]
k = 0
try:
    del xs[5]
except IndexError:
    k = 1
assert k == 1 and xs == [1, 4]
del xs[1:]
assert xs == [1]
