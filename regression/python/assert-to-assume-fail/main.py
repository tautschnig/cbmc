def check_range(level: int) -> None:
    assert level > 0
    assert level < 10


def check_index(xs: list) -> None:
    assert xs[3] > 0


level = nondet_int()
check_range(level)
if not (2 <= level <= 9):
    raise ValueError("outside")
caught = 0
try:
    check_index([1])
except IndexError:
    caught = 1
if caught != 1:
    raise ValueError("evaluating the condition raises")
