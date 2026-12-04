def total(t: tuple[int, int, int]) -> int:
    s = 0
    for x in t:
        s += x
    return s


def count_until(t: tuple[int, int, int], stop: int) -> int:
    n = 0
    for x in t:
        if x == stop:
            break
        n += 1
    return n


assert total((1, 2, 3)) == 6
assert count_until((4, 5, 6), 6) == 2
