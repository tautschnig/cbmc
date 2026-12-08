import m2

assert m2.scale(1) == 3
m2.COUNT = 4
assert m2.COUNT == 4
assert m2.scale(1) == 4
