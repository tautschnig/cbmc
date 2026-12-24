class A:
    def __init__(self, x):
        self.x = x

    def __iadd__(self, o):
        self.x += 10
        return self


class B:
    def __init__(self, x):
        self.x = x

    def __iadd__(self, o):
        return NotImplemented

    def __add__(self, o):
        return B(self.x + 2)


a = A(1)
al = a
a += 5
assert a.x == 11 and al.x == 11
b = B(1)
bl = b
b += 5
assert not (b.x == 3 and bl.x == 1)
xs = [1]
ys = xs
xs += (2,)
assert ys == [1, 2]
xs *= 2
assert ys == [1, 2, 1, 2]
s = {1}
u = s
s |= {2}
assert u == {1, 2}
d = {1: 2}
e = d
d |= {3: 4}
assert e == {1: 2, 3: 4}
k = 0
try:
    xs += 1
except TypeError:
    k += 1
try:
    d |= 5
except TypeError:
    k += 1
assert k == 2
t = (1,)
t += (2,)
assert t == (1, 2)
