class Busy(Exception):
    pass


class Slow(Busy):
    pass


calls = [0]


def make(k: int) -> Busy:
    calls[0] += 1
    if k > 0:
        return Slow("s")
    return Busy("b")


n = nondet_int()
reached = 0
try:
    raise make(n)
except Slow:
    reached = 1
except Busy:
    reached = 2
assert (reached == 1) == (n > 0) and reached != 0
assert calls[0] == 1
b = Busy("y")
try:
    raise b
except Slow:
    reached = 10
except Busy:
    reached = 20
assert reached == 20
def factory(k: int) -> Busy:
    if k > 5:
        raise KeyError("no")
    if k > 0:
        return Slow("s")
    return Busy("b")


def run(k: int) -> int:
    try:
        raise factory(k)
    except Slow:
        return 1
    except Busy:
        return 2
    except KeyError:
        return 3


m = nondet_int()
r = run(m)
assert r == (3 if m > 5 else (1 if m > 0 else 2))
e = Slow("x")
hit = 0
try:
    raise e from KeyError("k")
except Busy as caught:
    hit = 1 if isinstance(caught.__cause__, KeyError) else 5
assert hit == 1
