# A lane scheduler and a reference model of it (see test.desc).
import collections
import dataclasses

LANES = 8
HEAD = 0
BODY = 1
TAIL = 2

lanes = [[] for _ in range(LANES)]


@dataclasses.dataclass
class Packet:
    kind: int
    tag: int
    size: int


def unpack(word: str) -> Packet:
    bits = int(word, 16)
    return Packet(kind=(bits >> 60) & 0x3, tag=(bits >> 8) & 0xff, size=bits & 0xff)


def accept(table) -> bool:
    for i in range(len(table["port"])):
        if table["port"][i] != "LANE":
            continue
        lane = int(table["lane"][i])
        lanes[lane].append(table["word"][i][2:18])
    is_open = [False for _ in range(LANES)]
    while any(lanes):
        tags = []
        for lane in range(LANES):
            while lanes[lane]:
                p = unpack(lanes[lane].pop(0))
                if p.kind == HEAD:
                    if is_open[lane]:
                        return False
                    is_open[lane] = True
                elif p.kind == BODY:
                    if not is_open[lane]:
                        return False
                    tags.append(p.tag)
                else:
                    is_open[lane] = False
                    break
        if len(collections.Counter(tags).keys()) > 1:
            return False
    return True


def reference(ports: list[str], ids: list[int], kinds: list[int], tags: list[int]) -> bool:
    # The packets of each lane in order, as indices into the rows.
    order = []
    for lane in range(LANES):
        mine = []
        for i in range(len(ports)):
            if ports[i] == "LANE" and ids[i] == lane:
                mine.append(i)
        order.append(mine)
    pos = [0 for _ in range(LANES)]
    opened = [False for _ in range(LANES)]
    pending = True
    while pending:
        seen = -1
        for lane in range(LANES):
            done = False
            while not done and pos[lane] < len(order[lane]):
                i = order[lane][pos[lane]]
                pos[lane] += 1
                k = kinds[i]
                if k == HEAD:
                    if opened[lane]:
                        return False
                    opened[lane] = True
                elif k == BODY:
                    if not opened[lane]:
                        return False
                    if seen != -1 and seen != tags[i]:
                        return False
                    seen = tags[i]
                else:
                    opened[lane] = False
                    done = True
        pending = False
        for lane in range(LANES):
            if pos[lane] < len(order[lane]):
                pending = True
    return True


ports = []
ids = []
words = []
kinds = []
tags = []
w0 = nondet_string(16)
for c in w0:
    __CPROVER_assume(c in "0123456789abcdef")
__CPROVER_assume(w0[0] in "0123")
v0 = int(w0, 16)
ports.append("LANE")
ids.append(0)
words.append("0x" + w0)
kinds.append((v0 >> 60) & 0x3)
tags.append((v0 >> 8) & 0xff)
w1 = nondet_string(16)
for c in w1:
    __CPROVER_assume(c in "0123456789abcdef")
__CPROVER_assume(w1[0] in "0123")
v1 = int(w1, 16)
ports.append("LANE")
ids.append(1)
words.append("0x" + w1)
kinds.append((v1 >> 60) & 0x3)
tags.append((v1 >> 8) & 0xff)
w2 = nondet_string(16)
for c in w2:
    __CPROVER_assume(c in "0123456789abcdef")
__CPROVER_assume(w2[0] in "0123")
v2 = int(w2, 16)
ports.append("LANE")
ids.append(2)
words.append("0x" + w2)
kinds.append((v2 >> 60) & 0x3)
tags.append((v2 >> 8) & 0xff)
w3 = nondet_string(16)
for c in w3:
    __CPROVER_assume(c in "0123456789abcdef")
__CPROVER_assume(w3[0] in "0123")
v3 = int(w3, 16)
ports.append("LANE")
ids.append(3)
words.append("0x" + w3)
kinds.append((v3 >> 60) & 0x3)
tags.append((v3 >> 8) & 0xff)
w4 = nondet_string(16)
for c in w4:
    __CPROVER_assume(c in "0123456789abcdef")
__CPROVER_assume(w4[0] in "0123")
v4 = int(w4, 16)
ports.append("LANE")
ids.append(4)
words.append("0x" + w4)
kinds.append((v4 >> 60) & 0x3)
tags.append((v4 >> 8) & 0xff)
w5 = nondet_string(16)
for c in w5:
    __CPROVER_assume(c in "0123456789abcdef")
__CPROVER_assume(w5[0] in "0123")
v5 = int(w5, 16)
ports.append("LANE")
ids.append(5)
words.append("0x" + w5)
kinds.append((v5 >> 60) & 0x3)
tags.append((v5 >> 8) & 0xff)
w6 = nondet_string(16)
for c in w6:
    __CPROVER_assume(c in "0123456789abcdef")
__CPROVER_assume(w6[0] in "0123")
v6 = int(w6, 16)
ports.append("LANE")
ids.append(6)
words.append("0x" + w6)
kinds.append((v6 >> 60) & 0x3)
tags.append((v6 >> 8) & 0xff)
w7 = nondet_string(16)
for c in w7:
    __CPROVER_assume(c in "0123456789abcdef")
__CPROVER_assume(w7[0] in "0123")
v7 = int(w7, 16)
ports.append("LANE")
ids.append(7)
words.append("0x" + w7)
kinds.append((v7 >> 60) & 0x3)
tags.append((v7 >> 8) & 0xff)
w8 = nondet_string(16)
for c in w8:
    __CPROVER_assume(c in "0123456789abcdef")
__CPROVER_assume(w8[0] in "0123")
v8 = int(w8, 16)
ports.append("LANE")
ids.append(0)
words.append("0x" + w8)
kinds.append((v8 >> 60) & 0x3)
tags.append((v8 >> 8) & 0xff)
w9 = nondet_string(16)
for c in w9:
    __CPROVER_assume(c in "0123456789abcdef")
__CPROVER_assume(w9[0] in "0123")
v9 = int(w9, 16)
ports.append("LANE")
ids.append(1)
words.append("0x" + w9)
kinds.append((v9 >> 60) & 0x3)
tags.append((v9 >> 8) & 0xff)
w10 = nondet_string(16)
for c in w10:
    __CPROVER_assume(c in "0123456789abcdef")
__CPROVER_assume(w10[0] in "0123")
v10 = int(w10, 16)
ports.append("LANE")
ids.append(2)
words.append("0x" + w10)
kinds.append((v10 >> 60) & 0x3)
tags.append((v10 >> 8) & 0xff)
w11 = nondet_string(16)
for c in w11:
    __CPROVER_assume(c in "0123456789abcdef")
__CPROVER_assume(w11[0] in "0123")
v11 = int(w11, 16)
ports.append("LANE")
ids.append(3)
words.append("0x" + w11)
kinds.append((v11 >> 60) & 0x3)
tags.append((v11 >> 8) & 0xff)
w12 = nondet_string(16)
for c in w12:
    __CPROVER_assume(c in "0123456789abcdef")
__CPROVER_assume(w12[0] in "0123")
v12 = int(w12, 16)
ports.append("LANE")
ids.append(4)
words.append("0x" + w12)
kinds.append((v12 >> 60) & 0x3)
tags.append((v12 >> 8) & 0xff)
w13 = nondet_string(16)
for c in w13:
    __CPROVER_assume(c in "0123456789abcdef")
__CPROVER_assume(w13[0] in "0123")
v13 = int(w13, 16)
ports.append("LANE")
ids.append(5)
words.append("0x" + w13)
kinds.append((v13 >> 60) & 0x3)
tags.append((v13 >> 8) & 0xff)
w14 = nondet_string(16)
for c in w14:
    __CPROVER_assume(c in "0123456789abcdef")
__CPROVER_assume(w14[0] in "0123")
v14 = int(w14, 16)
ports.append("LANE")
ids.append(6)
words.append("0x" + w14)
kinds.append((v14 >> 60) & 0x3)
tags.append((v14 >> 8) & 0xff)
w15 = nondet_string(16)
for c in w15:
    __CPROVER_assume(c in "0123456789abcdef")
__CPROVER_assume(w15[0] in "0123")
v15 = int(w15, 16)
ports.append("LANE")
ids.append(7)
words.append("0x" + w15)
kinds.append((v15 >> 60) & 0x3)
tags.append((v15 >> 8) & 0xff)
ports.append("OTHER")
ids.append(0)
words.append("0x0000000000000000")
kinds.append(0)
tags.append(0)
ok = accept({"port": ports, "lane": ids, "word": words})
assert ok == reference(ports, ids, kinds, tags)
