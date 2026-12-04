def items(d: dict) -> list:
    return [k + str(v) for k, v in d.items() if v > 1]


x = 10
ps = [(1, 2), (3, 4)]
t = (3, 1, 2)
assert [a + b for a, b in ps] == [3, 7]
assert [x for x, y in ps] == [1, 3]
assert x == 10
assert [v for v in t] == [3, 1, 2]
assert [w * 2 for w in (1, 2)] == [2, 4]
assert [i + y for i, y in enumerate([5, 6])] == [5, 7]
assert [p * q for p, q in zip([1, 2], [3, 4])] == [3, 8]
assert {v: k for k, v in {"a": 1}.items()} == {1: "a"}
assert {e for e in t} == {1, 2, 3}
assert items({"a": 1, "b": 2}) == ["b2"]
assert [[j for j in range(i)] for i in range(3)] == [[], [0], [0, 1]]
