import m2
from m2 import COUNT as C2

COUNT = 9
assert m2.scale(1) == 3
assert m2.COUNT == 3
assert COUNT == 9
assert C2 == 3
m2.COUNT = 4
assert m2.scale(1) == 4
assert C2 == 3
