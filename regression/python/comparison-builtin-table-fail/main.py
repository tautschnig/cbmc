k = 0
try:
    [1] in 1
except TypeError:
    k += 1
try:
    1 in "a"
except TypeError:
    k += 1
try:
    [1] in {1}
except TypeError:
    k += 1
try:
    {1} in {1: 2}
except TypeError:
    k += 1
try:
    {1: 2} < {1: 2}
except TypeError:
    k += 1
assert not (k == 5)
assert not (True == (1,))
assert ({1} in {1}) == False
assert (1 == 1.0) and (True == 1)
