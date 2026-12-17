class A:
    pass


a = A()
a.y, a.z = 5, 6
for a.k in [3]:
    pass
setattr(a, "w", 7)
assert a.y == 5 and a.z == 6 and a.k == 3 and a.w == 7
