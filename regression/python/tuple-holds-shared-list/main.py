def pair(l: list) -> tuple:
    return (l, 1)


a = [0]
t = (a, 1)
t[0].append(2)
assert a == [0, 2]
a.append(3)
assert t[0] == [0, 2, 3]
x, y = t
x.append(4)
assert a == [0, 2, 3, 4]
b = [5]
for u, v in [(b, 1)]:
    u.append(6)
assert b == [5, 6]
for w in (b,):
    w.append(7)
assert b == [5, 6, 7]
c = [8]
ps = [(c, 1)]
for m, n in ps:
    m.append(9)
assert c == [8, 9]
d = [0]
p, q = pair(d)
p.append(1)
assert d == [0, 1]
