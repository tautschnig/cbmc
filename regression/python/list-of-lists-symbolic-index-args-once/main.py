log = []
bins = [[] for k in range(3)]


def put(slot: int, word: str) -> None:
    bins[slot].append(word[1:3])


put(1, "xabz")
try:
    put(7, "q")
except IndexError:
    log.append("ie")
try:
    d = {"a": 1}
    bins[5].append(d["b"])
except IndexError:
    log.append("index first")
except KeyError:
    log.append("key")
assert bins[1] == ["ab"] and log == ["ie", "index first"]
