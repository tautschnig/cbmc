def ident(d: dict) -> dict:
    return d


def both(x: dict, y: dict) -> int:
    x["n"] = 5
    return len(y)


def put(d, k: str, v: int) -> None:
    d[k] = v


a = {"k": 0}
b = ident(a)
b["j"] = 1
assert len(a) == 1
a["m"] = 2
assert len(b) == 3
assert both(a, a) == 4
put(a, "p", 3)
assert a["p"] == 3
