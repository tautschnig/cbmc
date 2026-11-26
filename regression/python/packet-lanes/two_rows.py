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
e0 = nondet_int()
__CPROVER_assume(e0 >= 0 and e0 < LANES)
ports.append("LANE")
ids.append(e0)
words.append("0x" + w0)
kinds.append((v0 >> 60) & 0x3)
tags.append((v0 >> 8) & 0xff)
w1 = nondet_string(16)
for c in w1:
    __CPROVER_assume(c in "0123456789abcdef")
__CPROVER_assume(w1[0] in "0123")
v1 = int(w1, 16)
e1 = nondet_int()
__CPROVER_assume(e1 >= 0 and e1 < LANES)
ports.append("LANE")
ids.append(e1)
words.append("0x" + w1)
kinds.append((v1 >> 60) & 0x3)
tags.append((v1 >> 8) & 0xff)
ports.append("OTHER")
ids.append(0)
words.append("0x0000000000000000")
kinds.append(0)
tags.append(0)
ok = accept({"port": ports, "lane": ids, "word": words})
assert ok == reference(ports, ids, kinds, tags)
