def f(a, b):
    if isinstance(a, str) and a == "x":
        assert a in ("x", "y")
        assert a not in ("y", 3)
    if isinstance(a, int) and a == 3:
        assert a in (1.0, 3.0)
    if a is None and b is None:
        assert a in (None, 1)
        assert a == b
    assert [1] in ([1], 2)
