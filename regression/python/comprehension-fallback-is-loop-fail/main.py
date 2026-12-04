def f(t: tuple[int, int]) -> list:
    return [x for x in t]


assert f((1, 2)) != [1, 2]
