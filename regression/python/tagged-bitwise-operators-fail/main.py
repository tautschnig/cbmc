vs = [3, True, "s", 1.5]
a = vs[0]
b = vs[1]
assert not ((a << b) == 6)
assert (b & True) == True
assert isinstance(b & True, bool)
assert (a | 4) == 7
k = 0
try:
    vs[2] | vs[0]
except TypeError:
    k += 1
try:
    vs[3] << 1
except TypeError:
    k += 1
assert k == 2
