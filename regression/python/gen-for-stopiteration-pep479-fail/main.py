def stops():
    yield 1
    raise StopIteration


def pulls(it):
    yield next(it)
    yield next(it)


def one():
    yield 1


converted = False
try:
    for x in stops():
        pass
except RuntimeError:
    converted = True
assert converted

converted = False
try:
    for x in pulls(iter([1])):
        pass
except RuntimeError:
    converted = True
assert converted

kept = False
try:
    for x in one():
        raise StopIteration
except StopIteration:
    kept = True
assert kept
assert not kept
