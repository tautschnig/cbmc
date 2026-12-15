class A:
    k = 1

    def __init__(self):
        self.x = 1

    def m(self):
        return 1


class B(A):
    pass


def has_m(o):
    return hasattr(o, "m")


def has_encode(o):
    return hasattr(o, "encode")


assert hasattr("s", "encode") and hasattr([1], "append") and hasattr({}, "get")
assert hasattr((1,), "count") and hasattr({1}, "add") and hasattr(1.5, "is_integer")
assert not hasattr("s", "append") and not hasattr([1], "upper")
assert hasattr(B(), "m") and hasattr(B(), "k") and hasattr(A(), "x")
assert hasattr(A(), "__dict__") and hasattr(A(), "__class__")
assert not hasattr(A(), "zz") and hasattr(A, "m") and not hasattr(A, "zz")
assert has_encode("s") and not has_encode([1]) and has_m(B())
assert not has_m(None) and not has_m({1: 2}) and has_m(A)
assert getattr(A(), "zz", 7) == 7 and getattr(A(), "x", 7) == 1
assert getattr([1], "append", None) is not None
assert callable(A) and callable(A().m) and not callable(3)
