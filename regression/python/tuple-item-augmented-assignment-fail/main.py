t = (1, "a")
k = 0
try:
    t[0] += 5
except TypeError:
    k = 1
assert not (k == 1 and t == (1, "a"))
j = 0
try:
    t[1] += 3
except TypeError:
    j = 1
assert j == 1
