class O:
    a = 1


d = {"k": 1}
xs = [1]
o = O()


def h():
    match 1:
        case 1:
            d["k"] = 2


def p():
    return xs.pop()


h()
assert not (d["k"] == 2)
assert p() == 1
assert len(xs) == 0
print("x", end=str(setattr(o, "a", 7)))
assert o.a == 7
for _ in []:
    pass
else:
    xs.append(3)
assert xs == [3]
