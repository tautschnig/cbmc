log = []


def numbers(n: int):
    i = 0
    while i < n:
        log.append(i)
        yield i * 10
        i += 1
    log.append(100)


def letters():
    log.append(1)
    yield "a"
    log.append(2)
    yield "b"
    log.append(3)


def upto(n: int):
    for i in range(n):
        if i == 2:
            return
        yield i


for v in numbers(3):
    log.append(v + 1000)
    if v == 10:
        continue
    log.append(-1)
assert log == [0, 1000, -1, 1, 1010, 2, 1020, -1, 100]

log.clear()
seen = []
for s in letters():
    seen.append(s)
    if s == "a":
        break
else:
    seen.append("else")
assert seen == ["a"] and log == [1]
assert log == [1, 2]

r = []
for x in upto(5):
    r.append(x)
else:
    r.append(-1)
assert r == [0, 1, -1]
