vs = [[1], (1,), {1: 2}, "ab", 3, None]
k = 0
try:
    vs[0] < vs[1]
except TypeError:
    k += 1
try:
    vs[2] < vs[2]
except TypeError:
    k += 1
try:
    vs[4] in vs[5]
except TypeError:
    k += 1
try:
    vs[0] in vs[2]
except TypeError:
    k += 1
assert not (k == 4)
assert "a" in vs[3]
assert vs[4] < 5
