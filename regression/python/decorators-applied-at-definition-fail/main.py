log = []


def noting(fn):
    log.append(1)
    return fn


@noting
def b():
    return 2


def outer():
    @noting
    def inner():
        return 3

    return inner()


class C:
    @noting
    def m(self):
        return 4


assert b() == 2
assert not (log == [1, 1])
assert outer() == 3
assert log == [1, 1, 1]
assert C().m() == 4
