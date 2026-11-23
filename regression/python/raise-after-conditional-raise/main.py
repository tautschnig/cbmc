class Throttled(Exception):
    pass


def f(k: int) -> int:
    if k > 0:
        raise Throttled("t")
    raise KeyError("k")


n = nondet_int()
hit = 0
try:
    f(n)
except Throttled:
    hit = 1
except KeyError:
    hit = 2
assert hit != 0 and (hit == 1) == (n > 0)
