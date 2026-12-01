def pick(c: bool):
    return 0.5 if c else 3


a = pick(True)
b = pick(False)
assert a + 4 == 4.5 and b + 4 == 7
assert isinstance(b + 4, int) and isinstance(a + 4, float)
assert b * 2 == 6 and a * 2 == 1.0
assert b / 2 == 1.5 and b // 2 == 1 and b % 2 == 1
assert a - b == -2.5
assert 2 ** b == 8 and b ** 2 == 9
assert a ** 1 == 0.5 and a ** 0 == 1.0
assert float(b) == 3.0
assert not (a in [0, 1]) and b in (2, 3)
assert -a == -0.5 and -b == -3 and ~b == -4
assert a + 4 == 4
