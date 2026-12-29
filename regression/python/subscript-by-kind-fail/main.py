vs = [[1, 2], {1: 2}, "ab", 3]
s = {1, 2}
k = 0
try:
    s[0]
except TypeError:
    k += 1
try:
    vs[0]["k"]
except TypeError:
    k += 1
try:
    vs[1][1:]
except KeyError:
    k += 1
try:
    vs[2][5]
except IndexError:
    k += 1
assert not (k == 4)
assert vs[2][5:] == "" and vs[2][1:] == "b"
assert list(enumerate({2, 1})) == [(0, 1), (1, 2)]
