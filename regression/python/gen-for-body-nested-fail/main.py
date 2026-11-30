def inner(n: int):
    for i in range(n):
        yield i


def outer(n: int):
    for j in inner(n):
        yield j * 2


def each(xs: list):
    for x in xs:
        yield x
    xs.append(9)


r = []
for v in outer(3):
    for w in range(5):
        if w == 1:
            break
        r.append(w)
    if v == 2:
        continue
    r.append(10 + v)
assert r == [0, 10, 0, 0, 14]

ys = [1, 2]
for v in each(ys):
    ys.append(v)
    if len(ys) > 4:
        break
assert ys == [1, 2, 1, 2, 1]
assert ys[-1] == 9
