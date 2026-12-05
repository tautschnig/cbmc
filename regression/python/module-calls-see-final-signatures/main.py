rows = [[0], [1]]


def get(i: int):
    return rows[i]


def length(i: int) -> int:
    return len(get(i))


r = get(1)
assert r == [1]
assert len(r) == 1
assert length(0) == 1
