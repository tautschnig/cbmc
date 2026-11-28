import dataclasses
LANES = 1
lanes = [[] for _ in range(LANES)]

@dataclasses.dataclass
class Packet:
    pass

def unpack(word: str) -> Packet:
    pass

def accept(table) -> bool:
    for i in range(len(table['port'])):
        lane = int(table[''][i])
        lanes[lane].append(table[''][i][0:0])
    p = unpack(lanes[lane].pop(0))
ports = []
ok = accept({'port': ports})
