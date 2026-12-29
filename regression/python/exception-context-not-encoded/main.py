k = 0
try:
    try:
        raise KeyError("a")
    except KeyError:
        raise ValueError("b")
except ValueError as e:
    k = 1 if isinstance(e.__context__, KeyError) else 2
assert k == 1
