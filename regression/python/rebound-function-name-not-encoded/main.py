def f():
    return 1


def g():
    return 2


def user():
    return f()


f = g
assert user() == 2
