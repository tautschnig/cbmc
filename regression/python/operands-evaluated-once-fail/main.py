log = []


def f(x):
    log.append(x)
    return x


xs = [0, 1, 2, 3]
r = int(f("5"), base=f(10))
assert r == 5 and log == ["5", 10]
log.clear()
print(f(1), sep=f(""))
assert not (len(log) == 2)
log.clear()
v = round(f(2.5), ndigits=f(0))
assert len(log) == 2
log.clear()
w = f(xs)[f(2)]
assert len(log) == 2
log.clear()
s = len(f"{f(1)}{f(2)}")
assert log == [1, 2]
