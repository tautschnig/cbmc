def f(a: int, b: int) -> None:
    if a == 3 and b == 5:
        xs = [9]
        xs = [(i, j) for i in range(a, b) for j in range(i)]
        assert len(xs) == 1
