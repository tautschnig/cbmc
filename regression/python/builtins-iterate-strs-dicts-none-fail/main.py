vs = [3, None, ["b", "a"], "q"]
k = 0
try:
    len(vs[0])
except TypeError:
    k += 1
try:
    len(vs[1])
except TypeError:
    k += 1
try:
    list(vs[1])
except TypeError:
    k += 1
try:
    sum("ab")
except TypeError:
    k += 1
try:
    min("")
except ValueError:
    k += 1
assert not (k == 5)
assert min("ba") == "a" and max({1: 2, 3: 4}) == 3
assert sum("") == 0 and sum({}) == 0
assert min(vs[2]) == "a" and max(vs[2]) == "b"
