a = [1]
b = [2]
s = {1}
t = {2}
d = {1: 2}
e = {3: 4}
k = 0
try:
    a | b
except TypeError:
    k += 1
try:
    a - b
except TypeError:
    k += 1
try:
    a * b
except TypeError:
    k += 1
try:
    s + t
except TypeError:
    k += 1
try:
    d + e
except TypeError:
    k += 1
try:
    "s" | "t"
except TypeError:
    k += 1
try:
    (1,) - (2,)
except TypeError:
    k += 1
try:
    3 | (2,)
except TypeError:
    k += 1
try:
    3 @ 4
except TypeError:
    k += 1
assert not (k == 9)
assert (s | t) == {1, 2}
assert 3 * (2,) == (2, 2, 2)
