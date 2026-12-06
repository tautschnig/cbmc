def f(c: int):
    if c == 0:
        return (1, [2])
    return (1, (2, 3))


assert f(0)[1] != [2]
