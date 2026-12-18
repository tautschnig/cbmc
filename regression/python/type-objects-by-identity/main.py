class C:
    pass


class D(C):
    pass


xs = [1, "a"]
c = C()
d = D()
assert type(xs[0]) is int
assert type(xs[1]) is not int
assert type(xs[0]) != type(xs[1])
assert type(d) is not C
assert type(c) is not D
assert type(d) in (C, D)
assert type(True) is not int
assert type({1}) is set
assert type(2j) is complex
assert type(c).__name__ == "C"
assert type(xs[1]).__name__ == "str"
assert str(type(1.5)) == "<class 'float'>"
t = type(xs[0])
assert t is int
u = type(C())
assert u is C
