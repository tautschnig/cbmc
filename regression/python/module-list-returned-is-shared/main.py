xs = [0]


def f() -> list:
    return xs


def g() -> None:
    f().append(1)


g()
assert xs == [0, 1]
ys = f()
ys.append(2)
assert xs == [0, 1, 2]
xs.append(3)
assert f() == [0, 1, 2, 3]
