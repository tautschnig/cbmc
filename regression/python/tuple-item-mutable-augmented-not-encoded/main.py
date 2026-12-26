x = [1]
t = (x, 2)
k = 0
try:
    t[0] += [3]
except TypeError:
    k = 1
assert k == 1 and x == [1, 3]
