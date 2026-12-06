(a, b), [c, d] = ((1, 2), [3, 4])
assert a == 1 and b == 2
assert c == 3 and d == 4
x = [0, 0]
i = 0
(x[i], i), j = (5, 1), 7
assert x == [5, 0]
assert i == 1 and j == 7


def f():
    return (1, [2, 3]), "s"


(p, [q, r]), s = f()
assert p == 1 and q == 2 and r == 3
assert s == "s"
