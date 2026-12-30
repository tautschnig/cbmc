class P:
    def __init__(self):
        self.v = 9


n = [0]


def f():
    n[0] += 1
    return "z"


assert "{:>5}".format("a") == "    a"
assert "{:<5}|{:^5}".format("b", "c") == "b    |  c  "
assert "{0}{1}{0}".format("x", "y") == "xyx"
assert "{!r}".format("a") == "'a'"
assert "{0!r:>5}".format("a") == "  'a'"
assert "{a}{b}".format(a=1, b="q") == "1q"
assert "{{x}}{}".format(1) == "{x}1"
assert "{0[1]}{0[0]}".format([5, 6]) == "65"
assert "{a[k]}".format(a={"k": "v"}) == "v"
assert "{}".format(None) == "None"
assert "{:.1}".format("éa") == "é"
assert "{0}{0}".format(f()) == "zz"
assert n[0] == 1
ok = False
try:
    "{0}{}".format(1, 2)
except ValueError:
    ok = True
assert ok
ok = False
try:
    "{2}".format(1, 2)
except IndexError:
    ok = True
assert ok
ok = False
try:
    "{k}".format(j=1)
except KeyError:
    ok = True
assert ok
ok = False
xs = [1]
try:
    "{0}".format(1, xs[3])
except IndexError:
    ok = True
assert ok
