from typing import Dict


def bump(d: Dict[str, int]) -> int:
    d["a"] += 5
    d["z"] = 9
    return len(d)


def plus(d: Dict[str, int]) -> int:
    return d["a"] + 1


v = [{"a": 1, "b": 2}, 2]
assert v[0] == {"a": 1, "b": 2}
assert v[0] != {"a": 1}
assert plus(v[0]) == 2
x: Dict[str, int] = v[0]
assert x["b"] == 2
assert bump(v[0]) == 3
assert v[0]["a"] == 6
assert v[0]["z"] == 9
w = [{1: "x"}, 2]
assert w[0] == {1: "x"}
