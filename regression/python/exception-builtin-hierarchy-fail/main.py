class Gone(KeyError):
    pass


hits = 0
try:
    table = {"a": 1}
    v = table["b"]
except (LookupError, TypeError):
    hits += 1
try:
    raise Gone("x")
except LookupError:
    hits += 10
try:
    raise TimeoutError("t")
except OSError:
    hits += 100
try:
    try:
        raise EOFError("e")
    except OSError:
        hits += 1000
except EOFError:
    hits += 10000
try:
    raise ConnectionResetError("r")
except IOError:
    hits += 100000
assert hits != 110111
