s = {"a", "b"}
t = {(1, 2)}
xs = ["a"]
assert not hasattr(s, "add")
assert hasattr(t, "discard") and not hasattr(t, "sort")
assert hasattr(xs, "append") and not hasattr(xs, "add")
