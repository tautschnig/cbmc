def sign(positive: bool) -> int:
    return (-1, 1)[positive]


def name(i: int) -> str:
    return ("MO", "TU", "WE")[i]


def pick(i):
    return ("a", 2)[i]


assert sign(True) == 1 and sign(False) == -1
assert name(1) == "TU" and name(-1) == "WE"
assert pick(1) == 2 and pick(False) == "a"
try:
    pick("x")
    r = 0
except TypeError:
    r = 1
assert r == 1
