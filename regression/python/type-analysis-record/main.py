def count(r):
    n = 0
    for i in range(len(r)):
        if r["name"][i] == "a":
            n += r["id"][i] + r["w"]
    return n


def tail(r):
    q = r
    return q["name"][-1]


def grow(r):
    r["id"].append(7)


names = []
ids = []
d = {"name": names, "id": ids, "w": 10, "s": "z"}
names.append("a")
ids.append(1)
names.append("b")
ids.append(2)
names.append("a")
ids.append(3)
names.append("c")
ids.append(4)
grow(d)
assert count(d) == 24
assert tail(d) == "c"
assert ids[-1] == 7
assert d["s"] == "z"
