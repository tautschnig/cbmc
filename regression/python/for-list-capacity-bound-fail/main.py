def total(xs: list) -> int:
    t = 0
    for x in xs:
        t += x
    return t


ys = [nondet_int() % 10, 4]
if nondet_bool():
    ys.append(3)
assert total(ys) <= 15
