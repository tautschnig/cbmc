def concat(xs):
    out = []
    for x in xs:
        out = out + [x]
    return out


def last(xs):
    s = "a"
    for x in xs:
        s = "b"
        if x == 2:
            break
    else:
        s = "c"
    return s


out = []
for x in [1, 2, 3]:
    out = out + [x]
assert out == [1, 2, 3]
assert concat([1, 2]) == [1, 2]
d = {"k": 1}
v = 0
for i in [1, 2]:
    v = d["k"]
    d["k"] = 5
assert v == 5
assert last([]) == "c" and last([1]) == "c" and last([2, 3]) == "b"
s = ""
for c in "ab":
    s = s + c
assert s == "ab"
