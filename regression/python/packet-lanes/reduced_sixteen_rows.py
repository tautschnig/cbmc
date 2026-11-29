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

def accept(table) -> bool:
    for i in range(len(table['port'])):
        if table['port'][i] != 'LANE':
            continue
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
ports.append('LANE')
ids.append(0)
words.append('0x' + w0)
w1 = nondet_string(16)
__CPROVER_assume(w1[0] in '0123')
v1 = int(w1, 16)
ports.append('LANE')
ids.append(1)
words.append('0x' + w1)
w2 = nondet_string(16)
__CPROVER_assume(w2[0] in '0123')
v2 = int(w2, 16)
ports.append('LANE')
ids.append(2)
words.append('0x' + w2)
w3 = nondet_string(16)
__CPROVER_assume(w3[0] in '0123')
v3 = int(w3, 16)
ports.append('LANE')
ids.append(3)
words.append('0x' + w3)
kinds.append(v3 >> 60 & 3)
tags.append(v3 >> 8 & 255)
w4 = nondet_string(16)
for c in w4:
    __CPROVER_assume(c in '0123456789abcdef')
__CPROVER_assume(w4[0] in '0123')
v4 = int(w4, 16)
ports.append('LANE')
ids.append(4)
words.append('0x' + w4)
kinds.append(v4 >> 60 & 3)
tags.append(v4 >> 8 & 255)
w5 = nondet_string(16)
for c in w5:
    __CPROVER_assume(c in '0123456789abcdef')
__CPROVER_assume(w5[0] in '0123')
v5 = int(w5, 16)
ports.append('LANE')
ids.append(5)
words.append('0x' + w5)
kinds.append(v5 >> 60 & 3)
tags.append(v5 >> 8 & 255)
w6 = nondet_string(16)
for c in w6:
    __CPROVER_assume(c in '0123456789abcdef')
__CPROVER_assume(w6[0] in '0123')
v6 = int(w6, 16)
ports.append('LANE')
ids.append(6)
words.append('0x' + w6)
kinds.append(v6 >> 60 & 3)
tags.append(v6 >> 8 & 255)
w7 = nondet_string(16)
for c in w7:
    __CPROVER_assume(c in '0123456789abcdef')
__CPROVER_assume(w7[0] in '0123')
v7 = int(w7, 16)
ports.append('LANE')
ids.append(7)
words.append('0x' + w7)
kinds.append(v7 >> 60 & 3)
tags.append(v7 >> 8 & 255)
w8 = nondet_string(16)
for c in w8:
    __CPROVER_assume(c in '0123456789abcdef')
__CPROVER_assume(w8[0] in '0123')
v8 = int(w8, 16)
ports.append('LANE')
ids.append(0)
words.append('0x' + w8)
kinds.append(v8 >> 60 & 3)
tags.append(v8 >> 8 & 255)
w9 = nondet_string(16)
for c in w9:
    __CPROVER_assume(c in '0123456789abcdef')
__CPROVER_assume(w9[0] in '0123')
v9 = int(w9, 16)
ports.append('LANE')
ids.append(1)
words.append('0x' + w9)
kinds.append(v9 >> 60 & 3)
tags.append(v9 >> 8 & 255)
w10 = nondet_string(16)
for c in w10:
    __CPROVER_assume(c in '0123456789abcdef')
__CPROVER_assume(w10[0] in '0123')
v10 = int(w10, 16)
ports.append('LANE')
ids.append(2)
words.append('0x' + w10)
kinds.append(v10 >> 60 & 3)
tags.append(v10 >> 8 & 255)
w11 = nondet_string(16)
for c in w11:
    __CPROVER_assume(c in '0123456789abcdef')
__CPROVER_assume(w11[0] in '0123')
v11 = int(w11, 16)
ports.append('LANE')
ids.append(3)
words.append('0x' + w11)
kinds.append(v11 >> 60 & 3)
tags.append(v11 >> 8 & 255)
w12 = nondet_string(16)
for c in w12:
    __CPROVER_assume(c in '0123456789abcdef')
__CPROVER_assume(w12[0] in '0123')
v12 = int(w12, 16)
ports.append('LANE')
ids.append(4)
words.append('0x' + w12)
kinds.append(v12 >> 60 & 3)
tags.append(v12 >> 8 & 255)
w13 = nondet_string(16)
for c in w13:
    __CPROVER_assume(c in '0123456789abcdef')
__CPROVER_assume(w13[0] in '0123')
v13 = int(w13, 16)
ports.append('LANE')
ids.append(5)
words.append('0x' + w13)
kinds.append(v13 >> 60 & 3)
tags.append(v13 >> 8 & 255)
w14 = nondet_string(16)
for c in w14:
    __CPROVER_assume(c in '0123456789abcdef')
__CPROVER_assume(w14[0] in '0123')
v14 = int(w14, 16)
ports.append('LANE')
ids.append(6)
words.append('0x' + w14)
kinds.append(v14 >> 60 & 3)
tags.append(v14 >> 8 & 255)
w15 = nondet_string(16)
for c in w15:
    __CPROVER_assume(c in '0123456789abcdef')
__CPROVER_assume(w15[0] in '0123')
v15 = int(w15, 16)
ports.append('LANE')
ids.append(7)
words.append('0x' + w15)
kinds.append(v15 >> 60 & 3)
tags.append(v15 >> 8 & 255)
ports.append('OTHER')
ids.append(0)
words.append('0x0000000000000000')
kinds.append(0)
tags.append(0)
ok = accept({'port': ports, 'lane': ids, 'word': words})
