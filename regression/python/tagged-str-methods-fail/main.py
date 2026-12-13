class U:
    def upper(self):
        return "U"


def raises(f):
    try:
        f()
        return False
    except AttributeError:
        return True


v = [{"a": 1}, "sx", [1], U()]
assert v[1].upper() == "sx"
assert v[1].startswith("s")
assert v[1].replace("x", "y") == "sy"
assert raises(lambda: v[2].upper())
assert raises(lambda: v[0].startswith("a"))
assert v[3].upper() == "U"
