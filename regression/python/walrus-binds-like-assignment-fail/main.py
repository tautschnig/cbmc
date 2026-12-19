a = 1
if (a := "s"):
    pass
assert not (a == "s")
xs = [1]
if (ys := xs) is xs:
    ys.append(2)
assert xs == [1, 2]
i = 0
out = []
while (j := i) < 3:
    out.append(j)
    i += 1
assert out == [0, 1, 2]
assert j == 3
