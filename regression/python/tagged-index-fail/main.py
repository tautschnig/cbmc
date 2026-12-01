def flag(c: bool):
    return True if c else "s"


def half(c: bool):
    return 0.5 if c else 1


xs = [10, 20]
i = flag(True)
assert xs[i] == 20
s = "ab"
assert s[i] == "b"
xs[i] = 7
assert xs[1] == 7 and xs[0] == 10

f = half(True)
raised = False
try:
    xs[f]
except TypeError:
    raised = True
assert raised
assert xs[i] == 10
