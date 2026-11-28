from itertools import count, islice
assert list(islice(count(5), 3)) == [5, 6, 7]
