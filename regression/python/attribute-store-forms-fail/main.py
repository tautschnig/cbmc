class A:
    pass


a = A()
a.y, a.z = 5, 6
for a.k in [3]:
    pass
setattr(a, "w", 7)
assert a.z == 0
