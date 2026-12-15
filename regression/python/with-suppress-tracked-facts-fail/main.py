class Quiet:
    def __enter__(self):
        return self

    def __exit__(self, exc_type, exc, tb):
        return True


s = "a"
with Quiet():
    raise ValueError()
    s = "b"
assert s == "b"
t = "a"
with Quiet():
    t = "b"
assert t == "b"
