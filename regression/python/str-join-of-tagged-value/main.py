def type_error(f):
    try:
        f()
        return False
    except TypeError:
        return True


vs = [["a", "b"], ("c", "d"), [1, 2], None, 7]
assert "-".join(vs[0]) == "a-b"
assert "".join(vs[1]) == "cd"
assert type_error(lambda: "-".join(vs[2]))
assert type_error(lambda: "-".join(vs[3]))
assert type_error(lambda: "-".join(vs[4]))
