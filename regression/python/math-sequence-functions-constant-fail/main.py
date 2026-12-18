import math

assert not (math.fsum([0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1]) == 1.0)
assert math.fsum([1e100, 1.0, -1e100]) == 1.0
k = 0
try:
    math.fsum([1e308, 1e308])
except OverflowError:
    k = 1
assert k == 1
assert str(math.prod([2.0, 3.0])) == "6.0" and math.prod([2, 3]) == 6
assert math.prod([1.5, 9007199254740993]) == 1.3510798882111488e16
r = math.hypot(-138.6607194174627, -212.93635958925722)
assert r == 254.10369604650336 or r == 254.1036960465034
assert math.hypot(3.0, 4.0) == 5.0
assert math.dist((1.0,), (-2.0,)) == 3.0
assert math.dist((0.0, 0.0), (3.0, 4.0)) == 5.0
assert math.sumprod([1.0, 2.0], [3.0, 4.0]) == 11.0
