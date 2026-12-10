import collections


def put(table, lanes):
    for i in range(len(table["k"])):
        lanes[table["k"][i]].append(table["w"][i][2:6])


lanes = [[], []]
put({"k": [1, 0], "w": ["0xabcd", "0x1234"]}, lanes)
w = lanes[1].pop(0)
assert len(w) == 4
assert w == "1234"
assert lanes[0] == ["1234"]
