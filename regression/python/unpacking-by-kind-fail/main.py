def lst(n: int) -> list:
    return [1] * n


k = 0
try:
    x, y = lst(1)
except ValueError:
    k += 1
try:
    x, *y = []
except ValueError:
    k += 1
try:
    x, *y = None
except TypeError:
    k += 1
try:
    x, = {1: 2, 3: 4}
except ValueError:
    k += 1
try:
    for x, in [(1, 2)]:
        pass
except ValueError:
    k += 1
assert not (k == 5)
p, q = {5: 6, 7: 8}
assert (p, q) == (5, 7)
r = []
for a, b in [(1, 2), (3, 4)]:
    r.append(a + b)
assert r == [3, 7]
