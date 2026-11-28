__assert_k = nondet_int()
def f(n: int) -> None:
    if n == 20:
        assert __assert_k != 0 or not (len(range(n)) == 20)
        assert __assert_k != 1 or not (19 in range(n) and 20 not in range(n))
        assert __assert_k != 2 or not (len(range(0, 10**18)) == 10**18)
        assert __assert_k != 3 or not (10**18 - 1 in range(0, 10**18))
        assert __assert_k != 4 or not (7 in range(10, 0, -3) and 8 not in range(10, 0, -3))
f(20)
