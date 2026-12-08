class Foo:
    def bar(self, n: int) -> int:
        return n + 1


ok = False
try:
    Foo().bar("oops")
except TypeError:
    ok = True
assert ok
assert Foo().bar(2) == 3
