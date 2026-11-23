class Throttled(Exception):
    pass


def f(k: int) -> int:
    if k > 0:
        raise Throttled("t")
    raise KeyError("k")


hit = 0
try:
    f(nondet_int())
except Throttled:
    hit = 1
except KeyError:
    hit = 2
assert hit == 2
