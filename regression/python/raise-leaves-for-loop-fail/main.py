def f(xs):
    n = 0
    for x in xs:
        n += 1
        if x == 0:
            raise ValueError("zero")
    return n


try:
    f([0, 1, 2, 3, 4, 5])
    k = 0
except ValueError:
    k = 1
assert k == 0
