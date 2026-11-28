def acc(iterable):
    total = 0
    for x in iterable:
        total += x
        yield total
a = acc([1, 2, 3])
assert next(a) == 2
