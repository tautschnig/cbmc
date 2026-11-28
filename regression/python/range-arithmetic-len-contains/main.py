def f(n: int) -> None:
    if n == 20:
        assert len(range(n)) == 20
        assert 19 in range(n) and 20 not in range(n)
        assert len(range(0, 10**18)) == 10**18
        assert 10**18 - 1 in range(0, 10**18)
        assert 7 in range(10, 0, -3) and 8 not in range(10, 0, -3)
