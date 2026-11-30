def outer():
    def inner():
        return [1]

    inner()


def other():
    def inner():
        return "a"

    return inner() + "b"


assert outer() is None
assert other() == "ab"
assert outer() is not None
