n = 10


def offset():
    yield n


def pair(k: int):
    x = k
    yield x
    x = x + 1
    yield x


def use_offset() -> int:
    n = 3
    s = 0
    for v in offset():
        s += v
    return s + n


def use_pair(k: int) -> int:
    x = 100
    s = 0
    for v in pair(k):
        s += v
    return s + x


assert use_offset() == 13
assert use_pair(1) == 103
assert use_pair(1) == 3
