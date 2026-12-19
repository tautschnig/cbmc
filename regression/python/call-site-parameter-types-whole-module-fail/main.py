log = []


def f(x):
    log.append(x)
    return x


def g(y):
    return y


f("s")
a = [f(10)]
b = {"k": f(11)}
c = [f(12) for _ in range(1)]
d = f"{f(13)}"
e = (lambda: f(14))()
h = [*[f(15)]]
assert not (log[1] == 10)
assert log[2] == 11
assert log[3] == 12
assert log[4] == 13
assert log[5] == 14
assert log[6] == 15
n = 1
n, m = "t", 2
assert g(n) == "t"
p = q = "u"
p2 = 1
p2 = q
assert g(p2) == "u"
