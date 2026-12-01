def total(xs: list[float]) -> float:
    t = 0
    for v in xs:
        t += v
    return t


def half(n: int):
    r = n
    r = r / 2
    return r


c = nondet_bool()
x = 1 if c else 2.5
assert c or x == 2.5
assert not c or isinstance(x, int)

y = 1
y = 2.5
assert y == 2.5

t = 0
t += 0.5
assert t == 0.5

assert total([0.25, 0.5]) == 0.75
assert half(3) == 1.5
assert half(3) == 1

xs = [1]
xs.append(1.5)
assert xs[1] == 1.5 and isinstance(xs[0], int)

b = [1]
b.append(True)
assert b[1] is True
