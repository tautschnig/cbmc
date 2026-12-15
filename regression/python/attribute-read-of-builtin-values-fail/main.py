def raises(f):
    try:
        f()
    except AttributeError:
        return True
    return False


n = 0
for v in ([1], (1,), {1: 2}, "s", {1}, 1.5):
    try:
        v.foo
    except AttributeError:
        n += 1
assert n == 6
r = 0
try:
    [1].foo
except AttributeError:
    r = 1
assert r == 0
