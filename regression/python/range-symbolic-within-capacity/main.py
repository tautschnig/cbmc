def f(n: int, a: int, b: int, c: int) -> None:
    if n == 12 and a == 3 and b == 10 and c == -2:
        assert len(range(n)) == 12
        assert 11 in range(n) and 12 not in range(n) and -1 not in range(n)
        assert len(range(b, a, c)) == 4 and 4 in range(b, a, c) and 5 not in range(b, a, c)
        assert 9 in range(a, 20, 3) and 10 not in range(a, 20, 3)
        xs = [i for i in range(a, b)]
        assert len(xs) == 7 and xs[0] == 3 and xs[6] == 9
        ys = [i * i for i in range(b, a, c)]
        assert ys == [100, 64, 36, 16]
        zs = [i for i in range(n) if i % 3 == 0]
        assert zs == [0, 3, 6, 9]
        assert sum(range(a, b)) == 42
        assert list(range(a, b, 2)) == [3, 5, 7, 9]
        assert len(range(n, a)) == 0 and list(range(n, a)) == []
        assert len(range(-(2**62), 2**62, 2**61)) == 4
        assert len(range(0, 10**18)) == 10**18
        assert 10**18 - 1 in range(0, 10**18)
