s = {"a", "b"}
t = {(1, 2)}
xs = ["a"]
assert hasattr(s, "add") and not hasattr(s, "append")
assert hasattr(t, "discard") and not hasattr(t, "sort")
assert hasattr(xs, "append") and not hasattr(xs, "add")
