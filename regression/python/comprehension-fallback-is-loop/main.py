def g() -> tuple[int, int]:
    return (3, 4)


def f(t: tuple[int, int]) -> list:
    return [x for x in t]


assert [x for x in g()] == [3, 4]
assert f((1, 2)) == [1, 2]
