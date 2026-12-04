def count(t: tuple[int, int, int]) -> int:
    n = 0
    for x in t:
        n += 1
    return n


assert count((1, 2, 3)) <= 1
