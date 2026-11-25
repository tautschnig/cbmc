def total(xs: list[int]) -> int:
    n = 0
    for i in range(len(xs)):
        n += xs[i]
    i = 100
    return n + i


def pairs(rows: list[int]) -> int:
    n = 0
    for k in range(len(rows)):
        a, b = rows[k], k
        n += a + b
    a = 0
    b = 0
    return n + a + b


def guarded(v: int) -> int:
    try:
        r = 10 // v
    except ZeroDivisionError as err:
        r = -1
    err = None
    if (w := v + 1) > 0:
        pass
    w = w * 2
    return r + w


assert total([1, 2]) == 103
assert pairs([5, 6]) == 12
assert guarded(2) == 11


def unbound(flag: bool) -> int:
    if flag:
        y = 1
    for j in range(2):
        pass
    j = 0
    return y + j


assert unbound(nondet_bool()) == 1
