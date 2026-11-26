err = ValueError("bad")
caught = 0
try:
    raise err
except ValueError as e:
    caught = 1 if isinstance(e, ValueError) and isinstance(err, Exception) else 2
assert caught == 1
