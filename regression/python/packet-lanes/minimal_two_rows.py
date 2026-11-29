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
    size: int

def unpack(word: str) -> Packet:
    bits = int(word, 16)

def accept(table) -> bool:
    for i in range(len(table['port'])):
        lane = int(table['lane'][i])
        lanes[lane].append(table['word'][i][2:18])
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
                    pass
                else:
                    is_open[lane] = False
                    break
    return True
ports = []
ids = []
words = []
kinds = []
tags = []
w0 = nondet_string(16)
__CPROVER_assume(w0[0] in '0123')
v0 = int(w0, 16)
e0 = nondet_int()
ports.append('LANE')
ids.append(e0)
words.append('0x' + w0)
w1 = nondet_string(16)
__CPROVER_assume(w1[0] in '0123')
v1 = int(w1, 16)
e1 = nondet_int()
ports.append('LANE')
ids.append(e1)
words.append('0x' + w1)
ports.append('OTHER')
ids.append(0)
words.append('0x0000000000000000')
kinds.append(0)
tags.append(0)
ok = accept({'port': ports, 'lane': ids, 'word': words})
