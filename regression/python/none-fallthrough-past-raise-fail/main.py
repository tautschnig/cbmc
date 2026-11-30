class Quiet:
    def __enter__(self):
        return self

    def __exit__(self, *a):
        return True


def swallowed() -> int:
    with Quiet():
        raise ValueError("x")


def checked(c: bool) -> int:
    if c:
        raise ValueError("x")


assert swallowed() is None
assert checked(False) is None
assert swallowed() == 0
