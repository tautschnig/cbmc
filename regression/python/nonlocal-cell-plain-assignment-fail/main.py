def make_counter():
    c = 0

    def inc():
        nonlocal c
        c = c + 1
        return c

    return inc


g = make_counter()
assert not (g() == 1)
assert g() == 2
h = make_counter()
assert h() == 1
