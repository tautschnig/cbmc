xs = [0]


def f() -> list:
    return xs


f().append(1)
assert xs == [0]
