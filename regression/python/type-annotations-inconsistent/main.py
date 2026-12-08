def f(x):
    return x


v = f(1) if len("ab") > 5 else f("s")
assert v == "s"
